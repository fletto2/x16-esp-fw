// SPDX-License-Identifier: GPL-3.0-only

#include <esp_log.h>

#include <stdint.h>

#include "config.h"
#include "defs.h"
#include "dos.h"

struct nofs_fs {
    fs_t fs;
};

typedef struct nofs_file {
    file_t file;
} nofs_file_t;

typedef struct {
    dir_t dir;
} nofs_dir_t;

dos_status_t nofs_fs_open(fs_t *fs, char *name, uint8_t mode, bool overwrite, file_t **out, uint32_t *len);
dos_status_t nofs_fs_opendir(fs_t *fs, char *name, dir_t **out);
dos_status_t nofs_fs_err(fs_t *fs);
void         nofs_fs_unmount(fs_t *fs);
const char  *nofs_fs_name(fs_t *fs);
const char  *nofs_fs_type(fs_t *fs);
dos_status_t nofs_fs_delete(fs_t *fs, char *name);
dos_status_t nofs_fs_stat(fs_t *fs, char *path, dirent_t *out);
dos_status_t nofs_fs_mkdir(fs_t *fs, char *path);
dos_status_t nofs_fs_rmdir(fs_t *fs, char *path);
dos_status_t nofs_file_close(file_t *file);
dos_status_t nofs_file_read(file_t *file, channel_t *chan);
dos_status_t nofs_file_write(file_t *file, uint8_t *buf, size_t len);
dos_status_t nofs_file_seek(file_t *file, uint32_t pos);
dirent_t    *nofs_dir_next(dir_t *dir);
void         nofs_dir_close(dir_t *dir);

struct nofs_fs g_nofs_fs = (struct nofs_fs) {
    .fs = {
        .open = nofs_fs_open,
        .opendir = nofs_fs_opendir,
        .unmount = nofs_fs_unmount,
        .name = nofs_fs_name,
        .type = nofs_fs_type,
        .delete = nofs_fs_delete,
        .stat = nofs_fs_stat,
        .mkdir = nofs_fs_mkdir,
        .rmdir = nofs_fs_rmdir },
};

fs_t *nofs = (fs_t *)&g_nofs_fs;

dos_status_t nofs_fs_mount(fs_t **out_fs, char *vfs_name)
{
    *out_fs = (fs_t *)&g_nofs_fs;

    return DOS_OK;
}

dos_status_t nofs_fs_open(fs_t *fs, char *name, uint8_t mode, bool overwrite, file_t **out, uint32_t *len) { return DOS_ERR(NOT_MOUNTED); }
dos_status_t nofs_fs_opendir(fs_t *fs, char *name, dir_t **out) { return DOS_ERR(NOT_MOUNTED); }
dos_status_t nofs_fs_err(fs_t *fs) { return DOS_ERR(NOT_MOUNTED); }
void         nofs_fs_unmount(fs_t *fs) { }
const char  *nofs_fs_name(fs_t *fs) { return ""; }
const char  *nofs_fs_type(fs_t *fs) { return ""; }
dos_status_t nofs_fs_delete(fs_t *fs, char *name) { return DOS_ERR(NOT_MOUNTED); }
dos_status_t nofs_fs_stat(fs_t *fs, char *name, dirent_t *out) { return DOS_ERR(NOT_MOUNTED); }
dos_status_t nofs_fs_mkdir(fs_t *fs, char *name) { return DOS_ERR(NOT_MOUNTED); }
dos_status_t nofs_fs_rmdir(fs_t *fs, char *name) { return DOS_ERR(NOT_MOUNTED); }
