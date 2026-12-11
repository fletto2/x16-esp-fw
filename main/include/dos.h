// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include <smb2/libsmb2.h>
#include <smb2/smb2.h>
#include <time.h>
#include <wchar.h>

#include "cfs.h"
#include "defs.h"
#include "device.h"

typedef struct dos_file dos_file;
typedef struct dos_dir  dos_dir;

// KERNAL ST bits: 0 = write timeout, 1 = read timeout
#define DOS_STATUS_OK            0
#define DOS_STATUS_TIMEOUT_READ  (1 << 1)
#define DOS_STATUS_TIMEOUT_WRITE (1 << 0)
#define DOS_STATUS_EOF           (1 << 6)
#define DOS_STATUS_NOT_PRESENT   (1 << 7)

#define DOS_CHANNEL_LOAD 0
#define DOS_CHANNEL_SAVE 1
#define DOS_CHANNEL_CMD  15

#define DOS_OPEN_READ   (1 << 0)
#define DOS_OPEN_WRITE  (1 << 1)
#define DOS_OPEN_APPEND (1 << 2)
// File is stored entirely in RAM and may
// not exist in any filesystem
#define DOS_OPEN_RAM (1 << 3)
// File is included with the firmware and
// may not exist on any filesystem
#define DOS_OPEN_FW (1 << 4)
// serial stream: no EOF, empty read is a timeout
#define DOS_OPEN_STREAM (1 << 5)

// http://cini.classiccmp.org/pdf/Commodore/CBM%20DOS%20Quick%20Ref.pdf
#define D_OK             0
#define D_WRITE_PROTECT  26
#define D_SYNTAX_ERR     30
#define D_CONNECT_FAIL   35
#define D_INVALID_URL    36
#define D_FILE_NOT_FOUND 62
#define D_FILE_EXISTS    63
#define D_FILE_TYPE_MISMATCH 64
#define D_NO_CHANNEL     70
#define D_NOT_READY      74
#define D_NOT_MOUNTED    75

#define DOS_OK                                 \
    (dos_status) {                             \
        .code = D_OK, .extra1 = 0, .extra2 = 0 \
    }

#define DOS_ERR(e)                              \
    (dos_status) {                              \
        .code = D_##e, .extra1 = 0, .extra2 = 0 \
    }

typedef struct {
    dos_file *file;
    char     *name;

    uint8_t mode;

    uint8_t *buf;
    uint32_t bufpos;
    uint32_t buflen;

    uint32_t pos;
    uint32_t len;
} dos_channel;

typedef struct {
    uint8_t code;
    uint8_t extra1;
    uint8_t extra2;
} dos_status;

// The DOS interface has fake files that are actually
// directory listings, so we can't just use cfs_fd
typedef struct dos_file {
    dos_status (*close)(dos_file *file);
    dos_status (*read)(dos_file *file, dos_channel *chan);
    dos_status (*write)(dos_file *file, const uint8_t *buf, size_t len);
    dos_status (*seek)(dos_file *file, size_t pos);

    size_t len;
} dos_file;

typedef enum {
    LISTING_REG,
    LISTING_TIME,
    LISTING_LONG,
    LISTING_CWD
} dos_listing_kind;

typedef enum {
    FILTER_ANY,
    FILTER_PRG,
    FILTER_DIR
} dos_listing_filter;

// An in-progress directory listing
typedef struct {
    dos_file file;

    // The current directory
    dos_dir *dir;

    // The kind of listing
    dos_listing_kind kind;

    // A file type filter
    dos_listing_filter filter;

    // The name of the directory
    char *name;

    // The volume that is listed, for its free space
    const char *volume_id;

    // A directory entry for '..' should be returned
    bool should_dot_dot;

    // We have read all directory entires from the listing
    bool done;
} dos_listing_file;

// A dos_file backed by a real file using cfs
typedef struct {
    dos_file file;
    cfs_fd   fd;
} dos_cfs_file;

// The DOS interface has fake directories that are actually
// path components of the current directory, so we can't just use
// cfs_fd
typedef struct dos_dir {
    cfs_dirent *(*next)(dos_dir *dir);
    void (*close)(dos_dir *dir);
} dos_dir;

// An imaginary directory containing directories
// corresponding to each component of the
// cwd path. Only used when using the "$=C"
// directory listing form.
//
// `cwd` is a copy of the cwd path that lives until
// the directory is closed.
typedef struct {
    dos_dir    dir;
    cfs_dirent dirent;
    char      *cwd;
    size_t     cwd_pos;
    bool       done;
} dos_cwd_dir;

// A dos_dir backed by a real directory using cfs
typedef struct {
    dos_dir dir;
    cfs_fd  fd;
} dos_cfs_dir;

typedef struct dos_t dos_t;

struct vdev {
    dos_channel *chans;
    dos_channel *cur_chan;
    uint8_t      cur_chan_idx;

    dos_t *dos;

    char             cwd[255];
    // current directory when it is a URL (dos/url_file.c), else NULL; cwd
    // keeps the directory on the volume meanwhile
    char            *url_cwd;
    size_t           cwd_len;
    dos_listing_file listing;
    dos_cwd_dir      cwd_dir;
    char             pathbuf[256];
    char             volume_id[MAX_VOLUME_ID_LENGTH];
};

typedef struct dos_t {
    struct device_iface i;
    uint8_t             talking;
    uint8_t             listening;
    uint8_t             bus_status;  // last ACPTR/CIOUT status, UNTLK/UNLSN repeat it
    bool                opening;
    struct vdev         devices[4];
} dos_t;

struct device_iface *dos_init();
void                 dos_exec(dos_t *dos);
dos_status           dos_from_errno(int errn);
void                 dos_cmd_mount(dos_t *, struct vdev *);
void                 dos_cmd_unmount(dos_t *dos, struct vdev *vdev);
dos_status           dos_status_from_cfs(cfs_err res);

struct vdev vdev_new(dos_t *dos);
void        vdev_start(struct vdev *vdev);
void        vdev_stop(struct vdev *vdev);
void        vdev_chan_open(struct vdev *);
void        vdev_chan_close(struct vdev *vdev);
void        vdev_chan_read(struct vdev *vdev);
void        vdev_set_status(struct vdev *, dos_status);
void        vdev_set_status_cfs(struct vdev *, cfs_err);
