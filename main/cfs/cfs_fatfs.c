// SPDX-License-Identifier: GPL-3.0-only
#include <diskio_impl.h>
#include <esp_log.h>

#include "cfs.h"
#include "cfs_fatfs.h"
#include "defs.h"
#include "disk.h"
#include "ff.h"

#define CFS_FATFS_PATH_MAX 128

cfs_err     cfs_fatfs_volume_open(cfs_volume *cfs_volume, const char *path, cfs_open_mode mode, size_t *len_out, cfs_handle **handle_out);
cfs_err     cfs_fatfs_volume_opendir(cfs_volume *cfs_volume, const char *name, cfs_handle **handle_out);
const char *cfs_fatfs_volume_device_name(cfs_volume *cfs_ivolume);
const char *cfs_fatfs_volume_name(cfs_volume *cfs_volume);
const char *cfs_fatfs_volume_type(cfs_volume *cfs_volume);
cfs_err     cfs_fatfs_volume_delete(cfs_volume *cfs_volume, const char *name);
cfs_err     cfs_fatfs_volume_stat(cfs_volume *cfs_volume, const char *path, const cfs_dirent **dirent_out);
cfs_err     cfs_fatfs_volume_mkdir(cfs_volume *cfs_volume, const char *path);
cfs_err     cfs_fatfs_volume_rmdir(cfs_volume *cfs_volume, const char *path);
cfs_err     cfs_fatfs_volume_rename(cfs_volume *cfs_volume, const char *orig_path, const char *new_path);
void        cfs_fatfs_volume_unmount(cfs_volume *cfs_volume);
cfs_err     cfs_fatfs_file_close(cfs_handle *cfs_handle);
cfs_err     cfs_fatfs_file_read(cfs_file *cfs_file, uint8_t *buf, size_t len, size_t *len_out);
cfs_err     cfs_fatfs_file_write(cfs_file *cfs_file, const uint8_t *buf, size_t len);
cfs_err     cfs_fatfs_file_seek(cfs_file *cfs_file, size_t pos);
cfs_err     cfs_fatfs_dir_close(cfs_handle *cfs_handle);
cfs_err     cfs_fatfs_dir_next(cfs_dir *cfs_dir, cfs_dirent **dirent_out);

static cfs_err cfs_fatfs_volume_free_space(cfs_volume *cfs_volume, uint64_t *free_bytes, uint64_t *total_bytes);

static void cfs_fatfs_volume_init(
    cfs_fatfs_volume *volume,
    uint8_t           drive,
    FATFS            *ff,
    disk_volume      *disk_volume)
{
    volume->fatfs = ff;
    volume->drive = drive;
    volume->disk_volume = disk_volume;
    volume->cfs_volume = (cfs_volume) {
        .open = cfs_fatfs_volume_open,
        .opendir = cfs_fatfs_volume_opendir,
        .device_name = cfs_fatfs_volume_device_name,
        .name = cfs_fatfs_volume_name,
        .type = cfs_fatfs_volume_type,
        .delete = cfs_fatfs_volume_delete,
        .stat = cfs_fatfs_volume_stat,
        .mkdir = cfs_fatfs_volume_mkdir,
        .rmdir = cfs_fatfs_volume_rmdir,
        .rename = cfs_fatfs_volume_rename,
        .free_space = cfs_fatfs_volume_free_space,
        .unmount = cfs_fatfs_volume_unmount,
    };
    cfs_volume_init((cfs_volume *)volume);
}

cfs_err cfs_fatfs_mount(
    disk_volume      *disk_volume,
    ff_diskio_impl_t *diskio,
    uint8_t           drive)
{
    cfs_fatfs_volume *volume;
    cfs_err           res;
    FRESULT           fat_res;
    FATFS            *ff;
    char              fatfs_name[3] = "0:";
    fatfs_name[0] = disk_volume->drive + '0';

    LOG(cfs_fatfs, "cfs_fatfs_mount");
    ff = malloc(sizeof(FATFS));
    if (ff == NULL) {
        res = CFS_OUT_OF_RESOURCES;
        LOG(cfs_fatfs, "failed to allocate FATFS structure");
        goto fail1;
    }

    volume = malloc(sizeof(cfs_fatfs_volume));
    if (volume == NULL) {
        res = CFS_OUT_OF_RESOURCES;
        LOG(cfs_fatfs, "failed to allocate cfs_fatfs_volume");
        goto fail2;
    }

    cfs_fatfs_volume_init(volume, drive, ff, disk_volume);

    ff_diskio_register(drive, diskio);
    fat_res = f_mount(ff, fatfs_name, 1);
    if (fat_res != FR_OK) {
        res = CFS_OUT_OF_RESOURCES;
        goto fail3;
    }

    cfs_volume_mount((cfs_volume *)volume);
    disk_volume->cfs_volume = (cfs_volume *)volume;

    LOG(cfs_fatfs, "mounted FAT volume");
    return CFS_SUCCESS;

fail3:
    ff_diskio_register(drive, NULL);
    free(volume);
fail2:
    free(ff);
fail1:
    return res;
}

static cfs_err fresult_to_cfs_err(FRESULT fresult)
{
    switch (fresult) {
    case FR_INVALID_NAME:
    case FR_NO_PATH:
    case FR_NO_FILE:
        return CFS_NOT_FOUND;
    case FR_OK:
        return CFS_SUCCESS;
    case FR_DISK_ERR:
        return CFS_IO_ERROR;
    case FR_EXIST:
        return CFS_ALREADY_EXISTS;
    default:
        return CFS_FAIL;
    }
}

static void construct_fatfs_path(
    const char       *path,
    char             *pathbuf,
    cfs_fatfs_volume *volume)
{
    pathbuf[0] = '0' + volume->drive;
    pathbuf[1] = ':';
    pathbuf[2] = '/';
    if (path[0] == '/') {
        path++;
    }
    strncpy(pathbuf + 3, path, CFS_FATFS_PATH_MAX - 4);
    pathbuf[CFS_FATFS_PATH_MAX - 1] = 0;
}

cfs_err cfs_fatfs_volume_open(
    cfs_volume   *cfs_volume,
    const char   *path,
    cfs_open_mode mode,
    size_t       *len_out,
    cfs_handle  **handle_out)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    cfs_fatfs_file   *file = malloc(sizeof(cfs_fatfs_file));
    FRESULT           fatfs_res;
    uint8_t           fatfs_mode = 0;
    cfs_err           res;
    char              pathbuf[CFS_FATFS_PATH_MAX];
    if (file == NULL) {
        return CFS_OUT_OF_RESOURCES;
    }

    construct_fatfs_path(path, pathbuf, volume);

    if (mode & CFS_OPEN_READ)
        fatfs_mode |= FA_READ;
    if (mode & CFS_OPEN_WRITE)
        fatfs_mode |= FA_WRITE | FA_OPEN_ALWAYS;
    if (mode & CFS_OPEN_APPEND)
        fatfs_mode |= FA_OPEN_APPEND;
    if (mode & CFS_OPEN_OVERWRITE)
        fatfs_mode |= FA_CREATE_ALWAYS;

    fatfs_res = f_open(&file->fatfs_file, pathbuf, fatfs_mode);
    if (fatfs_res != FR_OK) {
        res = fresult_to_cfs_err(fatfs_res);
        goto fail1;
    }
    if (len_out != NULL)
        *len_out = f_size(&file->fatfs_file);

    file->cfs_file = (cfs_file) {
        .handle = (cfs_handle) {
            .close = cfs_fatfs_file_close,
            .volume = cfs_volume },
        .read = cfs_fatfs_file_read,
        .write = cfs_fatfs_file_write,
        .seek = cfs_fatfs_file_seek
    };
    cfs_handle_init((cfs_handle *)file);
    *handle_out = (cfs_handle *)file;

    return CFS_SUCCESS;

fail1:
    free(file);
    return res;
}

cfs_err cfs_fatfs_volume_opendir(
    cfs_volume  *cfs_volume,
    const char  *name,
    cfs_handle **handle_out)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    cfs_fatfs_dir    *dir = malloc(sizeof(cfs_fatfs_dir));
    FRESULT           fatfs_res;
    cfs_err           res;
    char              pathbuf[CFS_FATFS_PATH_MAX];
    if (dir == NULL) {
        return CFS_OUT_OF_RESOURCES;
    }

    construct_fatfs_path(name, pathbuf, volume);

    fatfs_res = f_opendir(&dir->fatfs_dir, pathbuf);
    if (fatfs_res != FR_OK) {
        res = fresult_to_cfs_err(fatfs_res);
        goto fail1;
    }

    dir->cfs_dir = (cfs_dir) {
        .handle = (cfs_handle) {
            .close = cfs_fatfs_dir_close,
            .volume = cfs_volume },
        .next = cfs_fatfs_dir_next
    };
    cfs_handle_init((cfs_handle *)dir);
    *handle_out = (cfs_handle *)dir;

    return CFS_SUCCESS;

fail1:
    free(dir);
    return res;
}

const char *cfs_fatfs_volume_device_name(cfs_volume *cfs_volume)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    return volume->disk_volume->name;
}

const char *cfs_fatfs_volume_name(cfs_volume *cfs_volume)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    return volume->disk_volume->label;
}

const char *cfs_fatfs_volume_type(cfs_volume *cfs_volume)
{
    return "FAT32";
}

cfs_err cfs_fatfs_volume_delete(cfs_volume *cfs_volume, const char *name)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    FRESULT           fatfs_res;
    char              pathbuf[CFS_FATFS_PATH_MAX];

    construct_fatfs_path(name, pathbuf, volume);

    fatfs_res = f_unlink(pathbuf);
    return fresult_to_cfs_err(fatfs_res);
}

// FAT date and time words as seconds since 1970. The card holds no time
// zone: the time is taken as it was written.
static time_t fat_time(uint16_t fdate, uint16_t ftime)
{
    static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    unsigned year = 1980 + (fdate >> 9), mon = (fdate >> 5) & 15, day = fdate & 31;
    unsigned y = year - 1970;
    uint32_t days;

    // a file without a date
    if (mon < 1 || mon > 12 || day < 1)
        return 0;
    days = y * 365 + (y + 1) / 4 + before[mon - 1] + (day - 1);
    if (mon > 2 && year % 4 == 0)
        days++;
    return (time_t)days * 86400 + (ftime >> 11) * 3600 + ((ftime >> 5) & 63) * 60 + (ftime & 31) * 2;
}

static void dirent_from_filinfo(cfs_dirent *dirent, FILINFO *filinfo)
{
    dirent->name = filinfo->fname;
    dirent->sz = filinfo->fsize;
    dirent->type = ((filinfo->fattrib & AM_DIR) != 0)
        ? CFS_DIRENT_DIRECTORY
        : CFS_DIRENT_FILE;
    dirent->mtime.tv_sec = fat_time(filinfo->fdate, filinfo->ftime);
    dirent->mtime.tv_nsec = 0;
}

cfs_err cfs_fatfs_volume_stat(cfs_volume *cfs_volume, const char *path, const cfs_dirent **dirent_out)
{
    static cfs_dirent dirent;
    static FILINFO    fatfs_file_info;

    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    FRESULT           fatfs_res;
    char              pathbuf[CFS_FATFS_PATH_MAX];

    if (path[0] == '/' && path[1] == 0) {
        // root directory, FATFS can't handle this,
        // so we just make up our own directory entry
        dirent.name = "/";
        dirent.sz = 0;
        dirent.type = CFS_DIRENT_DIRECTORY;
        dirent.mtime = (struct timespec) { 0 };
        *dirent_out = &dirent;
        return CFS_SUCCESS;
    }
    construct_fatfs_path(path, pathbuf, volume);

    fatfs_res = f_stat(pathbuf, &fatfs_file_info);
    if (fatfs_res != FR_OK) {
        *dirent_out = NULL;
        return fresult_to_cfs_err(fatfs_res);
    }

    dirent_from_filinfo(&dirent, &fatfs_file_info);
    *dirent_out = &dirent;

    return CFS_SUCCESS;
}

cfs_err cfs_fatfs_volume_mkdir(cfs_volume *cfs_volume, const char *path)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    FRESULT           fatfs_res;
    char              pathbuf[CFS_FATFS_PATH_MAX];

    construct_fatfs_path(path, pathbuf, volume);

    fatfs_res = f_mkdir(pathbuf);

    return fresult_to_cfs_err(fatfs_res);
}

cfs_err cfs_fatfs_volume_rmdir(cfs_volume *cfs_volume, const char *path)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    FRESULT           fatfs_res;
    char              pathbuf[CFS_FATFS_PATH_MAX];

    construct_fatfs_path(path, pathbuf, volume);

    fatfs_res = f_unlink(pathbuf);

    return fresult_to_cfs_err(fatfs_res);
}

static cfs_err cfs_fatfs_volume_free_space(cfs_volume *cfs_volume, uint64_t *free_bytes, uint64_t *total_bytes)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    char              drive[3] = { (char)('0' + volume->drive), ':', 0 };
    FATFS            *fs;
    DWORD             nclst;
    FRESULT           fatfs_res = f_getfree(drive, &nclst, &fs);

    if (fatfs_res != FR_OK)
        return fresult_to_cfs_err(fatfs_res);
    *free_bytes = (uint64_t)nclst * fs->csize * fs->ssize;
    *total_bytes = (uint64_t)(fs->n_fatent - 2) * fs->csize * fs->ssize;
    return CFS_SUCCESS;
}

cfs_err cfs_fatfs_volume_rename(cfs_volume *cfs_volume, const char *orig_path, const char *new_path)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    FRESULT           fatfs_res;
    char              pathbuf_orig[CFS_FATFS_PATH_MAX];
    char              pathbuf_new[CFS_FATFS_PATH_MAX];

    construct_fatfs_path(orig_path, pathbuf_orig, volume);
    construct_fatfs_path(new_path, pathbuf_new, volume);

    fatfs_res = f_rename(pathbuf_orig, pathbuf_new);

    return fresult_to_cfs_err(fatfs_res);
}

void cfs_fatfs_volume_unmount(cfs_volume *cfs_volume)
{
    cfs_fatfs_volume *volume = (cfs_fatfs_volume *)cfs_volume;
    char              fatfs_name[3] = "0:";

    fatfs_name[0] = volume->drive + '0';
    f_mount(NULL, fatfs_name, 1);
    ff_diskio_register(volume->drive, NULL);

    free(volume->fatfs);
}

cfs_err cfs_fatfs_file_close(cfs_handle *cfs_handle)
{
    cfs_fatfs_file *file = (cfs_fatfs_file *)cfs_handle;
    FRESULT         fatfs_res;

    fatfs_res = f_close(&file->fatfs_file);

    return fresult_to_cfs_err(fatfs_res);
}

cfs_err cfs_fatfs_file_read(cfs_file *cfs_file, uint8_t *buf, size_t len, size_t *len_out)
{
    cfs_fatfs_file *file = (cfs_fatfs_file *)cfs_file;
    FRESULT         fatfs_res;

    fatfs_res = f_read(&file->fatfs_file, buf, len, len_out);

    return fresult_to_cfs_err(fatfs_res);
}

cfs_err cfs_fatfs_file_write(cfs_file *cfs_file, const uint8_t *buf, size_t len)
{
    cfs_fatfs_file *file = (cfs_fatfs_file *)cfs_file;
    size_t          len_out;
    FRESULT         fatfs_res;

    fatfs_res = f_write(&file->fatfs_file, buf, len, &len_out);
    // FR_OK with a short count means the disk is full
    if (fatfs_res == FR_OK && len_out != len)
        return CFS_OUT_OF_RESOURCES;

    return fresult_to_cfs_err(fatfs_res);
}

cfs_err cfs_fatfs_file_seek(cfs_file *cfs_file, size_t pos)
{
    cfs_fatfs_file *file = (cfs_fatfs_file *)cfs_file;
    FRESULT         fatfs_res;

    fatfs_res = f_lseek(&file->fatfs_file, pos);

    return fresult_to_cfs_err(fatfs_res);
}

cfs_err cfs_fatfs_dir_close(cfs_handle *cfs_handle)
{
    cfs_fatfs_dir *dir = (cfs_fatfs_dir *)cfs_handle;
    FRESULT        fatfs_res;

    fatfs_res = f_closedir(&dir->fatfs_dir);

    return fresult_to_cfs_err(fatfs_res);
}

cfs_err cfs_fatfs_dir_next(cfs_dir *cfs_dir, cfs_dirent **dirent_out)
{
    cfs_fatfs_dir *dir = (cfs_fatfs_dir *)cfs_dir;
    FRESULT        fatfs_res;

    fatfs_res = f_readdir(&dir->fatfs_dir, &dir->info);
    if (fatfs_res != FR_OK || dir->info.fname[0] == 0) {
        *dirent_out = NULL;
    } else {
        dirent_from_filinfo(&dir->dirent, &dir->info);
        *dirent_out = &dir->dirent;
    }

    return fresult_to_cfs_err(fatfs_res);
}
