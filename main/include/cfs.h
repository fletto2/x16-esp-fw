// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define MAX_VOLUMES    8
#define MAX_OPEN_FILES 32

typedef struct cfs_volume cfs_volume;
typedef struct cfs_file   cfs_file;
typedef struct cfs_dir    cfs_dir;
typedef struct cfs_dirent cfs_dirent;
typedef struct cfs_handle cfs_handle;
typedef int               cfs_fd;

// A cfs_access_flag is a simple mutex used for preventing
// objects from being deleted while they are actively being used
// (e.g., preventing cfs_file deletion while someone is currently
// reading from the file). This should always be 0 under normal operation
// (you are not attempting to access a file on an unmounted volume), so
// a simple atomic_uint is used rather than a FreeRTOS primitive
// for efficiency
// 0 -> The object is not being accessed
// 1 -> The object is being accessed
// 2 -> The object is no longer available, and any attempts
//      to access it must return CFS_GONE
typedef atomic_uint cfs_access_flag;

typedef enum {
    // The operation succeeded with no errors
    CFS_SUCCESS,

    // The requested file or directory was not found.
    CFS_NOT_FOUND,

    // An I/O error occured while accessing the underlying
    // device. Future accesses to the cfs_volume or its
    // objects are likely to fail
    CFS_IO_ERROR,

    // The item that was attempted to be created already exists
    // at the given path
    CFS_ALREADY_EXISTS,

    // The filesystem is no longer available, and future
    // accesses will fail
    CFS_GONE,

    // The volume named is not mounted
    CFS_NOT_MOUNTED,

    // Could not complete operation due to a lack of resources
    // (memory, fds, etc.)
    CFS_OUT_OF_RESOURCES,

    // Generic failure
    CFS_FAIL
} cfs_err;

typedef enum {
    // Open a file for reading
    CFS_OPEN_READ = (1 << 0),

    // Open a file for writing
    CFS_OPEN_WRITE = (1 << 1),

    // Open a file for appending
    CFS_OPEN_APPEND = (1 << 2),

    // If creating a file, overwrite the file
    // if it already exists
    CFS_OPEN_OVERWRITE = (1 << 3)
} cfs_open_mode;

// A volume, usually a filesystem like FAT32 on a single disk partition
//
// cfs_volume may be accessed from multiple threads
typedef struct cfs_volume {
    // A bitmap (where 1 = owned, 0 = not owned) of cfs_fds owned
    // by this volume. The s_cfs.lock must be held to modify
    // this value
    unsigned int owned_fds;

    // Open a file at the given path with the given mode.
    // Returns the size of the file in `len_out`, and a cfs_file
    // in `handle_out`
    cfs_err (*open)(
        cfs_volume   *volume,
        const char   *path,
        cfs_open_mode mode,
        size_t       *len_out,
        cfs_handle  **handle_out);

    // Opens the directory with the given name. The resulting cfs_dir
    // will be placed in `handle_out`
    cfs_err (*opendir)(
        cfs_volume  *volume,
        const char  *name,
        cfs_handle **handle_out);

    // Returns the unique device name for identifying the volume
    const char *(*device_name)(
        cfs_volume *volume);

    // Returns a name suitable for identifying the volume to the
    // user. May not be unique
    const char *(*name)(
        cfs_volume *volume);

    // Returns the type (e.g., filesystem type such as FAT32)
    // of the volume. May not be unique
    const char *(*type)(
        cfs_volume *volume);

    // Delete the file with the given name
    cfs_err (*delete)(
        cfs_volume *volume,
        const char *name);

    // Returns information about the file or folder identified
    // by `path` in `dirent_out`
    cfs_err (*stat)(
        cfs_volume        *volume,
        const char        *path,
        const cfs_dirent **dirent_out);

    // Create a directory at the given path
    cfs_err (*mkdir)(
        cfs_volume *volume,
        const char *path);

    // Delete the directory with the given name
    cfs_err (*rmdir)(
        cfs_volume *volume,
        const char *path);

    // Rename a file or directory
    cfs_err (*rename)(
        cfs_volume *volume,
        const char *orig_path,
        const char *new_path);

    // Free and total space of the volume in bytes. May be NULL.
    cfs_err (*free_space)(
        cfs_volume *volume,
        uint64_t   *free_bytes,
        uint64_t   *total_bytes);

    // Unmount the volume and free all resources. Freeing the cfs_volume
    // will be done by cfs_volume_unmount
    void (*unmount)(
        cfs_volume *volume);
} cfs_volume;

// A generic handle to an object, which has an access flag,
// is tied to a volume, and supports a close operation
typedef struct cfs_handle {
    cfs_access_flag access_flag;

    // The cfs_volume this file belongs to
    cfs_volume *volume;

    // Close the file. This cfs_handle object must still be freed
    cfs_err (*close)(
        cfs_handle *handle);
} cfs_handle;

// An open file
//
// cfs_file may not be accessed from multiple threads
typedef struct cfs_file {
    cfs_handle handle;

    // Reads from the file at most `len` bytes into the given
    // buffer `buf`. The number of bytes read will be returned
    // in `len_out`
    cfs_err (*read)(
        cfs_file *file,
        uint8_t  *buf,
        size_t    len,
        size_t   *len_out);

    // Writes `len` bytes from the given buffer `buf` into the file
    cfs_err (*write)(
        cfs_file      *file,
        const uint8_t *buf,
        size_t         len);

    // Move the current read/write pointer to the given position
    // in the file
    cfs_err (*seek)(
        cfs_file *file,
        size_t    pos);
} cfs_file;

// An open directory
//
// cfs_dir may not be accessed from multiple threads
typedef struct cfs_dir {
    cfs_handle handle;

    // Returns the next directory entry of this directory
    // in `dirent_out`, or NULL if none remain
    cfs_err (*next)(
        cfs_dir     *dir,
        cfs_dirent **dirent_out);
} cfs_dir;

// The type of a directory entry
typedef enum {
    CFS_DIRENT_FILE,
    CFS_DIRENT_DIRECTORY
} cfs_dirent_type;

// Stores information about a directory entry item
typedef struct cfs_dirent {
    // The name of the file. This pointer is owned by
    // the filesystem driver and may not be used outside
    // of this cfs_dirent
    const char *name;

    // The type of item
    cfs_dirent_type type;

    // The item size
    uint32_t sz;

    // The modification time of the item
    struct timespec mtime;
} cfs_dirent;

// These are the main entry points for CFS functionality
// from other modules. Notably, users are not given access
// to cfs_volumes directly and all file access is done through
// file descriptors. This is so that access to the filesystem is
// centralized in one place and when unmounting, we can just delete
// the cfs_volume immediately and cause all cfs_* accesses to the
// filesystem to fail with CFS_GONE.

// Initailize the CFS subsystem. Must be called before any other functions
void cfs_init();

// Open a file at the given path with the given mode.
// Returns the size of the file in `len_out` and a file descriptor
// in `fd_out`.
cfs_err cfs_open(
    const char   *volume_id,
    const char   *path,
    cfs_open_mode mode,
    size_t       *len_out,
    cfs_fd       *fd_out);

// Opens the directory with the given name. Returns a file descriptor
// in `fd_out`
cfs_err cfs_opendir(
    const char *volume_id,
    const char *path,
    cfs_fd     *fd_out);

// Returns a name suitable for identifying the volume at the given path
// to the user. May not be unique
cfs_err cfs_volume_name(
    const char  *volume_id,
    const char **name);

// Returns the type (e.g., filesystem type such as FAT32) of the
// volume at the given path. May not be unique
cfs_err cfs_volume_type(
    const char  *volume_id,
    const char **type);

// Delete the file at the given path
cfs_err cfs_delete(
    const char *volume_id,
    const char *path);

// Returns information about the file or folder at the given path.
// The returned cfs_dirent is owned by the CFS subsystem
// and may not be valid after future cfs_* calls.
cfs_err cfs_stat(
    const char        *volume_id,
    const char        *path,
    const cfs_dirent **dirent_out);

// Create a directory at the given path
cfs_err cfs_mkdir(
    const char *volume_id,
    const char *path);

// Delete the directory at the given path
cfs_err cfs_rmdir(
    const char *volume_id,
    const char *path);

// Close a file
cfs_err cfs_close(
    cfs_fd fd);

// Reads from the file at most `len` bytes into the given buffer
// `buf`. The number of bytes read will be returned in `len_out`
cfs_err cfs_read(
    cfs_fd   fd,
    uint8_t *buf,
    size_t   len,
    size_t  *len_out);

// Writes `len` bytes from the given buffer `buf` into the file
cfs_err cfs_write(
    cfs_fd         fd,
    const uint8_t *buf,
    size_t         len);

// Move the read/write pointer to the given position in the file
cfs_err cfs_seek(
    cfs_fd fd,
    size_t pos);

// Free and total space of the volume in bytes
cfs_err cfs_free_space(
    const char *volume_id,
    uint64_t   *free_bytes,
    uint64_t   *total_bytes);

// Rename a file or folder from `orig_path` to `new_path`
cfs_err cfs_rename(
    const char *volume_id,
    const char *orig_path,
    const char *new_path);

// Returns the next directory entry in dirent_out, or NULL if
// all have been read already
cfs_err cfs_dir_next(
    cfs_fd             fd,
    const cfs_dirent **dirent_out);

// Initialize fields of a newly created cfs_volume
void cfs_volume_init(
    cfs_volume *volume);

// Mount a volume, allowing it to be accessible from
// other modules. Calling this function passes ownership
// of the cfs_volume, so the cfs_volume should not be
// used by the caller after this function
void cfs_volume_mount(
    cfs_volume *volume);

// Unmount the given volume, unlinking all file descriptors,
// and freeing any data used by the volume
void cfs_volume_unmount(
    cfs_volume *volume);

// Initialize fields of a newly created cfs_handle
void cfs_handle_init(
    cfs_handle *handle);

// Attempt to begin access to an object with a cfs_access_flag.
// Returns true if the object may be accessed, or false if it
// is no longer available
static inline bool cfs_access_start(cfs_access_flag *access_flag)
{
    unsigned int not_accessed = 0;
    return atomic_compare_exchange_strong_explicit(
        access_flag,
        &not_accessed, 1,
        memory_order_acq_rel,
        memory_order_relaxed);
}

// End accessing an object with a cfs_access_flag
static inline void cfs_access_end(cfs_access_flag *access_flag)
{
    atomic_store_explicit(access_flag, 0, memory_order_release);
}
