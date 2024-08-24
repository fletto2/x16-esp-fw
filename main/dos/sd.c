// SPDX-License-Identifier: GPL-3.0-only
#include <esp_log.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/param.h>
#include <unistd.h>

#include "defs.h"
#include "dos.h"

typedef struct {
    file_t file;
    int    fd;
    size_t read;
} sd_file_t;

typedef struct {
    dir_t    dir;
    dirent_t dirent;
    DIR     *d;
    char    *cwd;
} sd_dir_t;

dos_status_t sd_fs_open(fs_t *fs, char *name, uint8_t mode, bool overwrite, file_t **out, uint32_t *len);
dos_status_t sd_fs_opendir(fs_t *fs, char *name, dir_t **out);
dos_status_t sd_fs_err(fs_t *fs);
void         sd_fs_unmount(fs_t *fs);
const char  *sd_fs_name(fs_t *fs);
const char  *sd_fs_type(fs_t *fs);
dos_status_t sd_fs_delete(fs_t *fs, char *name);
dos_status_t sd_fs_stat(fs_t *fs, char *path, dirent_t *out);
dos_status_t sd_fs_mkdir(fs_t *fs, char *path);
dos_status_t sd_fs_rmdir(fs_t *fs, char *path);
dos_status_t sd_file_close(file_t *file);
dos_status_t sd_file_read(file_t *file, channel_t *chan);
dos_status_t sd_file_write(file_t *file, uint8_t *buf, size_t len);
dirent_t    *sd_dir_next(dir_t *dir);
void         sd_dir_close(dir_t *dir);

extern char fat_volume_label[12];

static fs_t s_sd_fs = {
    .open = sd_fs_open,
    .opendir = sd_fs_opendir,
    .unmount = sd_fs_unmount,
    .name = sd_fs_name,
    .type = sd_fs_type,
    .delete = sd_fs_delete,
    .stat = sd_fs_stat,
    .mkdir = sd_fs_mkdir,
    .rmdir = sd_fs_rmdir
};

static char path_tmp[260] = "/sd/";

dos_status_t sd_fs_mount(fs_t **fs)
{
    *fs = &s_sd_fs;
    return DOS_OK;
}

void sd_fs_unmount(fs_t *fs)
{
}

char *sd_get_name(char *name)
{
    size_t name_len = strlen(name);

    assert(name_len <= 255);

    if (name[0] == '/') {
        name_len--;
        name++;
    }

    memcpy(path_tmp + 4, name, name_len + 1);
    return path_tmp;
}

char *sd_get_name2(char *prefix, char *name)
{
    size_t name_len = strlen(name);
    size_t prefix_len = strlen(prefix);

    assert(prefix_len + name_len <= 255);

    if (name[0] == '/') {
        name_len--;
        name++;
    }

    if (prefix[prefix_len - 1] != '/') {
        prefix[prefix_len] = '/';
        prefix_len++;
    }

    memcpy(path_tmp + 4, prefix, prefix_len);
    memcpy(path_tmp + 4 + prefix_len, name, name_len + 1);
    return path_tmp;
}

dos_status_t sd_fs_open(fs_t *fs, char *name, uint8_t mode, bool overwrite, file_t **out, uint32_t *len)
{
    int         res, flags;
    struct stat st;
    char       *sd_name = sd_get_name(name);
    sd_file_t  *file = malloc(sizeof(sd_file_t));

    file->read = 0;
    file->file = (file_t) {
        .close = sd_file_close,
        .read = sd_file_read,
        .write = sd_file_write,
    };
    *out = NULL;

    flags = 0;
    switch (mode) {
    case DOS_OPEN_READ:
        flags = O_RDONLY;
        break;
    case DOS_OPEN_WRITE:
        flags = O_WRONLY | O_CREAT;
        break;
    case DOS_OPEN_APPEND:
        flags = O_WRONLY | O_APPEND;
        break;
    default:
        break;
    }

    res = stat(sd_name, &st);
    if (mode == DOS_OPEN_WRITE && !overwrite) {
        if (res == 0) {
            return DOS_ERR(FILE_EXISTS);
        } else if (errno != ENOENT) {
            return dos_from_errno(errno);
        }
    }
    *len = (uint32_t)st.st_size;

    file->fd = open(sd_name, flags);
    if (file->fd == -1)
        return dos_from_errno(errno);

    if (mode == DOS_OPEN_WRITE) {
        res = ftruncate(file->fd, 0);
        if (res != 0)
            return dos_from_errno(errno);
    }

    *out = (file_t *)file;
    return DOS_OK;
}

dos_status_t sd_fs_opendir(fs_t *fs, char *name, dir_t **out)
{
    sd_dir_t *dir = malloc(sizeof(sd_dir_t));
    dir->dir = (dir_t) {
        .next = sd_dir_next,
        .close = sd_dir_close
    };
    dir->d = opendir(sd_get_name(name));
    dir->cwd = name;

    if (dir->d == NULL) {
        free(dir);
        return dos_from_errno(errno);
    }

    *out = (dir_t *)dir;
    return DOS_OK;
}

const char *sd_fs_name(fs_t *fs)
{
    return fat_volume_label;
}

const char *sd_fs_type(fs_t *fs)
{
    return "FAT32";
}

dos_status_t sd_fs_delete(fs_t *fs, char *name)
{
    int res = remove(sd_get_name(name));
    ESP_LOGE("sd", "delete %s", name);
    if (res == -1)
        return dos_from_errno(errno);
    return DOS_OK;
}

dos_status_t sd_fs_stat(fs_t *fs, char *path, dirent_t *out)
{
    struct stat st;
    if (stat(sd_get_name(path), &st) != 0)
        return DOS_ERR(FILE_NOT_FOUND);

    out->sz = st.st_size;
    out->type = (st.st_mode & S_IFDIR) ? DOS_DIRENT_DIR : DOS_DIRENT_FILE;
    out->mtime = st.st_mtim;

    return DOS_OK;
}

dos_status_t sd_fs_mkdir(fs_t *fs, char *path)
{
    if (mkdir(sd_get_name(path), S_IRWXU | S_IRWXG | S_IRWXO) == -1) {
        return dos_from_errno(errno);
    } else {
        return DOS_OK;
    }
}

dos_status_t sd_fs_rmdir(fs_t *fs, char *path)
{
    if (rmdir(sd_get_name(path)) == -1) {
        return dos_from_errno(errno);
    } else {
        return DOS_OK;
    }
}

dos_status_t sd_file_close(file_t *file)
{
    sd_file_t *sd_file = (sd_file_t *)file;
    close(sd_file->fd);
    free(file);
    return DOS_OK;
}

dos_status_t sd_file_read(file_t *file, channel_t *chan)
{
    int        res;
    sd_file_t *sd_file = (sd_file_t *)file;
    size_t     cnt;

    cnt = MIN(chan->len - sd_file->read, 32768);
    if (cnt == 0)
        return DOS_OK;

    chan->buf = realloc(chan->buf, cnt);
    if (chan->buf == NULL) {
        LOG(sd, "failed to alloc channel buf");
        return DOS_ERR(NOT_READY);
    }

    res = read(sd_file->fd, chan->buf, cnt);
    if (res < 0) {
        LOG(sd, "failed to read file: %d", errno);
        return DOS_ERR(NOT_READY);
    }
    sd_file->read += res;
    chan->buflen = res;
    return DOS_OK;
}

dos_status_t sd_file_write(file_t *file, uint8_t *buf, size_t len)
{
    int        res;
    sd_file_t *sd_file = (sd_file_t *)file;

    // FIXME: Can this ever return <len?
    res = write(sd_file->fd, buf, len);
    if (res < 0)
        return dos_from_errno(errno);
    return DOS_OK;
}

dirent_t *sd_dir_next(dir_t *dir)
{
    sd_dir_t      *sd_dir = (sd_dir_t *)dir;
    struct dirent *ent = readdir(sd_dir->d);
    struct stat    st = {
           .st_size = 0,
           .st_mtime = 0
    };

    if (ent == NULL)
        return NULL;

    stat(sd_get_name2(sd_dir->cwd, ent->d_name), &st);

    sd_dir->dirent.name = ent->d_name;
    sd_dir->dirent.sz = st.st_size;
    sd_dir->dirent.type = (ent->d_type == DT_DIR) ? DOS_DIRENT_DIR : DOS_DIRENT_FILE;
    sd_dir->dirent.mtime = st.st_mtim;

    return &sd_dir->dirent;
}

void sd_dir_close(dir_t *dir)
{
    sd_dir_t *sd_dir = (sd_dir_t *)dir;
    closedir(sd_dir->d);
    free(dir);
}
