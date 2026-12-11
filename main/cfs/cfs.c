// SPDX-License-Identifier: GPL-3.0-only
// The ESP-IDF VFS module is not suitable for use cases where you want
// to do I/O and unmount filesystems from different threads, like
// we need to do. For example, there's no way to know when one thread
// is in the middle of an I/O operation and it is not safe to unmount
// the filesystem yet.
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "cfs.h"
#include "defs.h"

// The state of the CFS subsystem. This tracks devices,
// volumes, and open file descriptors
typedef struct cfs_state {
    // Currently open cfs_handles. Each entry corresponds
    // to a cfs_fd
    cfs_handle *handles[MAX_OPEN_FILES];

    // Currently mounted cfs_volumes
    cfs_volume *volumes[MAX_VOLUMES];

    // Controls access to all cfs_volumes and the files array. When
    // held, no other threads may operate on a cfs_volume or create
    // or destroy cfs_files
    SemaphoreHandle_t lock;
} cfs_state;

static cfs_state s_cfs;

// Initialize CFS functionality
void cfs_init()
{
    memset(s_cfs.handles, 0, sizeof(s_cfs.handles));
    memset(s_cfs.volumes, 0, sizeof(s_cfs.volumes));
    s_cfs.lock = xSemaphoreCreateMutex();
}

// Returns the next available file descriptor, or -1 if none
// are available.
//
// Requires the cfs_state.lock to be held. Before unlocking, the
// cfs_state.files entry corresponding to this cfs_fd
// must be filled in, or the cfs_fd must be released
static cfs_fd cfs_next_fd()
{
    for (cfs_fd fd = 0; fd < MAX_OPEN_FILES; fd++) {
        if (s_cfs.handles[fd] == NULL) {
            return fd;
        }
    }

    return -1;
}

// Release a file descriptor, and allow it to be reused.
//
// Requires the cfs_state.lock to be held
static void cfs_release_fd(cfs_fd fd)
{
    assert(fd != -1);
    assert(fd < MAX_OPEN_FILES);

    s_cfs.handles[fd] = NULL;
}

// Remove access to an object with a cfs_access and make
// the object inaccessible
static void cfs_access_remove(cfs_access_flag *access_flag)
{
    unsigned int not_accessed = 0;
    while (!atomic_compare_exchange_strong_explicit(
        access_flag,
        &not_accessed, 2,
        memory_order_acq_rel,
        memory_order_relaxed)) {
        // We're always running from the low-priority task,
        // so any other task such as DOS or WebDAV should be able
        // to make progress and release this cfs_access_flag
        // at some point
        taskYIELD();
    }
}

static inline void cfs_state_lock()
{
    xSemaphoreTake(s_cfs.lock, portMAX_DELAY);
}

static inline void cfs_state_unlock()
{
    xSemaphoreGive(s_cfs.lock);
}

// Initialize fields of a newly created cfs_volume
void cfs_volume_init(cfs_volume *volume)
{
    volume->owned_fds = 0;
}

// Mount a volume, allowing it to be accessible from
// other modules. Calling this function passes ownership
// of the cfs_volume, so the cfs_volume should not be
// used by the caller after this function
void cfs_volume_mount(cfs_volume *volume)
{
    cfs_state_lock();

    // Add the volume to s_cfs.volumes
    bool added_volume = false;
    for (int i = 0; i < MAX_VOLUMES; i++) {
        if (s_cfs.volumes[i] == NULL) {
            s_cfs.volumes[i] = volume;
            added_volume = true;
            break;
        }
    }

    if (!added_volume) {
        LOG(cfs, "Failed to mount volume: Maximum number of volumes already mounted");
        volume->unmount(volume);
        free(volume);
    }

    cfs_state_unlock();
}

// Unmount the given volume, unlinking all file descriptors,
// and freeing any data used by the volume
void cfs_volume_unmount(cfs_volume *volume)
{
    assert(volume != NULL);
    cfs_state_lock();

    // 1. Disable all file descriptors pointing to this volume

    // Opening or closing a file which would result in a change to
    // owned_fds requires holding the s_cfs.lock, which we currently
    // hold. So, we only need to fetch owned_fds once.
    unsigned int owned_fds = volume->owned_fds;
    unsigned int bit;
    while ((bit = ffs(owned_fds)) != 0) {
        cfs_handle *handle = s_cfs.handles[bit - 1];
        assert(handle != NULL);

        // Just remove access and close the handle to free
        // up underlying resources owned by the filesystem driver.
        //
        // This cfs_handle will be freed when the handle is closed.
        // When somebody tries to close the handle, they will check
        // if the access_flag is 2, and won't call handle->close
        // in that case.
        cfs_access_remove(&handle->access_flag);
        handle->close(handle);

        owned_fds &= ~(1 << (bit - 1));
    }

    // 2. Unmount the volume
    volume->unmount(volume);

    // 3. Remove the volume from s_cfs.volumes
    for (int i = 0; i < MAX_VOLUMES; i++) {
        if (s_cfs.volumes[i] == volume) {
            s_cfs.volumes[i] = NULL;
        }
    }

    // 4. Free the volume
    free(volume);

    cfs_state_unlock();
}

void cfs_handle_init(cfs_handle *handle)
{
    handle->access_flag = 0;
}

// Lookup a volume from a volume id. Volume ids are path such
// as the following that are used as DOS mount locations:
//    vol:sd0p<n>
//    vol:usb<n>p<m>
//    label:A DRIVE
//    smb://someurl.com
//    auto
//
// Returns NULL if the volume could not be found
static cfs_volume *cfs_lookup_volume(const char *volume_id)
{
    if (strcasecmp(volume_id, "auto") == 0) {
        // 'auto' --> Pick the first volume
        for (int i = 0; i < MAX_VOLUMES; i++) {
            if (s_cfs.volumes[i] != NULL) {
                return s_cfs.volumes[i];
            }
        }

        return NULL;
    } else if (strncasecmp(volume_id, "vol", 3) == 0 && volume_id[3] == ':') {
        // 'vol' --> Named volume
        for (int i = 0; i < MAX_VOLUMES; i++) {
            cfs_volume *volume = s_cfs.volumes[i];
            if (volume != NULL && strcasecmp(volume_id + 4, volume->device_name(volume)) == 0) {
                return volume;
            }
        }
    }
    return NULL;
}

// Returns the volume with the given name, or, if no
// such volume exists, unlocks s_cfs.lock
// and returns from the calling function
//
// s_cfs.lock must be locked before calling
#define CFS_GET_VOLUME_OR_FAIL(volume_id)                    \
    ({                                                       \
        cfs_volume *__volume = cfs_lookup_volume(volume_id); \
        if (__volume == NULL) {                              \
            cfs_state_unlock();                              \
            return CFS_NOT_MOUNTED;                          \
        }                                                    \
        __volume;                                            \
    })

cfs_err cfs_open(
    const char   *volume_id,
    const char   *path,
    cfs_open_mode mode,
    size_t       *len_out,
    cfs_fd       *fd_out)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);
    cfs_handle *handle;
    cfs_err     res;

    cfs_fd fd = cfs_next_fd();
    if (fd == -1) {
        res = CFS_OUT_OF_RESOURCES;
        goto out;
    }

    res = volume->open(volume, path, mode, len_out, &handle);
    if (res != CFS_SUCCESS) {
        cfs_release_fd(fd);
        goto out;
    }
    volume->owned_fds |= (1 << fd);

    s_cfs.handles[fd] = handle;
    *fd_out = fd;

out:
    cfs_state_unlock();
    return res;
}

cfs_err cfs_opendir(
    const char *volume_id,
    const char *path,
    cfs_fd     *fd_out)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);
    cfs_handle *handle;
    cfs_err     res;

    cfs_fd fd = cfs_next_fd();
    if (fd == -1) {
        res = CFS_OUT_OF_RESOURCES;
        goto out;
    }

    res = volume->opendir(volume, path, &handle);
    if (res != CFS_SUCCESS) {
        cfs_release_fd(fd);
        goto out;
    }
    volume->owned_fds |= (1 << fd);

    s_cfs.handles[fd] = handle;
    *fd_out = fd;

out:
    cfs_state_unlock();
    return res;
}

cfs_err cfs_volume_name(
    const char  *volume_id,
    const char **name)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);

    *name = volume->name(volume);

    cfs_state_unlock();
    return CFS_SUCCESS;
}

cfs_err cfs_volume_type(
    const char  *volume_id,
    const char **type)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);

    *type = volume->type(volume);

    cfs_state_unlock();
    return CFS_SUCCESS;
}

cfs_err cfs_delete(
    const char *volume_id,
    const char *path)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);

    cfs_err res = volume->delete(volume, path);

    cfs_state_unlock();
    return res;
}

cfs_err cfs_stat(
    const char        *volume_id,
    const char        *path,
    const cfs_dirent **dirent_out)
{
    // The drivers return a pointer to one static entry. Each task gets its
    // own copy, taken under the lock: the DOS task and the web server both
    // call this, and one would read the other's result. (The name still
    // points into the driver.)
    static __thread cfs_dirent t_dirent;

    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);

    cfs_err res = volume->stat(volume, path, dirent_out);
    if (res == CFS_SUCCESS && *dirent_out != NULL) {
        t_dirent = **dirent_out;
        *dirent_out = &t_dirent;
    }

    cfs_state_unlock();
    return res;
}

cfs_err cfs_free_space(
    const char *volume_id,
    uint64_t   *free_bytes,
    uint64_t   *total_bytes)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);

    cfs_err res = volume->free_space != NULL ? volume->free_space(volume, free_bytes, total_bytes) : CFS_FAIL;

    cfs_state_unlock();
    return res;
}

cfs_err cfs_mkdir(
    const char *volume_id,
    const char *path)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);

    cfs_err res = volume->mkdir(volume, path);

    cfs_state_unlock();
    return res;
}

cfs_err cfs_rmdir(
    const char *volume_id,
    const char *path)
{
    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);

    cfs_err res = volume->rmdir(volume, path);

    cfs_state_unlock();
    return res;
}

cfs_err cfs_close(
    cfs_fd fd)
{
    cfs_state_lock();

    cfs_handle *handle = s_cfs.handles[fd];
    assert(handle != NULL);

    // If the filesystem was unmounted, the handle was
    // already closed and we don't need to do it here
    if (atomic_load_explicit(&handle->access_flag,
            memory_order_acquire)
        != 2) {
        handle->close(handle);
    }
    free(handle);

    for (int i = 0; i < MAX_VOLUMES; i++) {
        if (s_cfs.volumes[i] != NULL)
            s_cfs.volumes[i]->owned_fds &= ~(1 << fd);
    }
    cfs_release_fd(fd);

    cfs_state_unlock();
    return CFS_SUCCESS;
}

#define cfs_access_start_or_fail(handle)                         \
    if (!cfs_access_start(&((cfs_handle *)handle)->access_flag)) \
        return CFS_GONE;

#define cfs_access_end(handle) \
    cfs_access_end(&((cfs_handle *)handle)->access_flag);

cfs_err cfs_read(
    cfs_fd   fd,
    uint8_t *buf,
    size_t   len,
    size_t  *len_out)
{
    cfs_file *file = (cfs_file *)s_cfs.handles[fd];
    cfs_access_start_or_fail(file);

    cfs_err res = file->read(file, buf, len, len_out);

    cfs_access_end(file);
    return res;
}

cfs_err cfs_write(
    cfs_fd         fd,
    const uint8_t *buf,
    size_t         len)
{
    cfs_file *file = (cfs_file *)s_cfs.handles[fd];
    cfs_access_start_or_fail(file);

    cfs_err res = file->write(file, buf, len);

    cfs_access_end(file);
    return res;
}

cfs_err cfs_seek(
    cfs_fd fd,
    size_t pos)
{
    cfs_file *file = (cfs_file *)s_cfs.handles[fd];
    cfs_access_start_or_fail(file);

    cfs_err res = file->seek(file, pos);

    cfs_access_end(file);
    return res;
}

cfs_err cfs_rename(
    const char *volume_id,
    const char *orig_path,
    const char *new_path)
{

    cfs_state_lock();
    cfs_volume *volume = CFS_GET_VOLUME_OR_FAIL(volume_id);
    cfs_err     res;

    res = volume->rename(volume, orig_path, new_path);

    cfs_state_unlock();
    return res;
}

cfs_err cfs_dir_next(
    cfs_fd             fd,
    const cfs_dirent **dirent_out)
{
    cfs_dir *dir = (cfs_dir *)s_cfs.handles[fd];
    cfs_access_start_or_fail(dir);

    cfs_err res = dir->next(dir, (cfs_dirent **)dirent_out);

    cfs_access_end(dir);
    return res;
}
