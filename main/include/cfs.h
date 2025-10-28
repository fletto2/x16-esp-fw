// SPDX-License-Identifier: GPL-3.0-only
#include <stddef.h>
#include <stdint.h>
#include <time.h>

typedef struct cfs_volume cfs_volume;
typedef struct cfs_file   cfs_file;
typedef struct cfs_dir    cfs_dir;
typedef struct cfs_dirent cfs_dirent;
typedef int               cfs_fd;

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
    CFS_GONE
} cfs_err;

typedef enum {
    // Open a file for reading
    CFS_OPEN_READ,

    // Open a file for writing
    CFS_OPEN_WRITE,
} cfs_open_mode;

// A volume, usually a filesystem like FAT32 on a single disk partition
//
// cfs_volume may be accessed from multiple threads
typedef struct cfs_volume {
    // Open a file at the given path with the given mode.
    // Returns the size of the file in `len_out`, and a cfs_file
    // in `file_out`
    cfs_err (*open)(
        cfs_volume   *volume,
        const char   *path,
        cfs_open_mode mode,
        size_t       *len_out,
        cfs_file     *file_out);

    // Opens the directory with the given name. The resulting cfs_dir
    // will be placed in `dir_out`
    cfs_err (*opendir)(
        cfs_volume *volume,
        const char *name,
        cfs_dir   **dir_out);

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
        cfs_volume  *volume,
        const char  *path,
        cfs_dirent **dirent_out);

    // Create a directory at the given path
    cfs_err (*mkdir)(
        cfs_volume *volume,
        const char *path);

    // Delete the directory with the given name
    cfs_err (*rmdir)(
        cfs_volume *volume,
        const char *path);
} cfs_volume;

// An open file
//
// cfs_file may not be accessed from multiple threads
typedef struct cfs_file {
    // Close the file
    cfs_err (*close)(
        cfs_file *file);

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
    // Returns the next directory entry of this directory
    // in `dirent_out`, or NULL if none remain
    cfs_err (*next)(
        cfs_dir    *dir,
        cfs_dirent *dirent_out);

    // Closes the directory
    cfs_err (*close)(
        cfs_dir *dir);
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
    const char   *path,
    cfs_open_mode mode,
    size_t       *len_out,
    cfs_fd       *fd_out);

// Opens the directory with the given name. Returns a file descriptor
// in `fd_out`
cfs_err cfs_opendir(
    const char *path,
    cfs_fd     *fd_out);

// Returns a name suitable for identifying the volume at the given path
// to the user. May not be unique
cfs_err cfs_volume_name(
    const char  *path,
    const char **name);

// Returns the type (e.g., filesystem type such as FAT32) of the
// volume at the given path. May not be unique
cfs_err cfs_volume_type(
    const char  *path,
    const char **type);

// Delete the file at the given path
cfs_err cfs_delete(
    const char *path);

// Returns information about the file or folder at the given path.
// The returned cfs_dirent is owned by the CFS subsystem
// and may not be valid after future cfs_* calls.
cfs_err cfs_stat(
    const char        *path,
    const cfs_dirent **dirent_out);

// Create a directory at the given path
cfs_err cfs_mkdir(
    const char *path);

// Delete the directory at the given path
cfs_err cfs_rmdir(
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
