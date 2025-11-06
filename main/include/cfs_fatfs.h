// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <diskio_impl.h>
#include <ff.h>

#include "cfs.h"
#include "disk.h"

// A FATFS volume connected to CFS
typedef struct cfs_fatfs_volume {
    cfs_volume   cfs_volume;
    FATFS       *fatfs;
    uint8_t      drive;
    disk_volume *disk_volume;
} cfs_fatfs_volume;

// A FATFS file
typedef struct cfs_fatfs_file {
    cfs_file cfs_file;
    FIL      fatfs_file;
} cfs_fatfs_file;

// A FATFS directory
typedef struct cfs_fatfs_dir {
    cfs_dir cfs_dir;
    FF_DIR  fatfs_dir;
} cfs_fatfs_dir;

// Mount a FAT volume, and register it with CFS
cfs_err
cfs_fatfs_mount(
    disk_volume      *disk_volume,
    ff_diskio_impl_t *diskio,
    uint8_t           drive);
