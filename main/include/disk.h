// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>

#include <esp_err.h>

#include "cfs.h"

typedef struct disk_volume disk_volume;

typedef struct disk {
    // --- Provided by device driver ---
    char *name;

    uint64_t size;
    uint64_t sector_size;

    esp_err_t (*read)(struct disk *disk, uint8_t *buf, uint32_t sector, uint32_t count);
    esp_err_t (*write)(struct disk *disk, uint8_t *buf, uint32_t sector, uint32_t count);

    // --- Provided by disk subsystem ---
    disk_volume *volumes;
} disk;

typedef struct disk_volume {
    cfs_volume *cfs_volume;

    // The volume label
    char label[17];

    // The name of the volume, such as 'sd0p0'
    char name[17];

    // Partition length, measured in sectors
    uint64_t partition_len;

    // Partition offset, measured in sectors
    uint64_t partition_offset;

    uint8_t fatfs_drive;

    disk        *disk;
    disk_volume *next;
} disk_volume;

void           disk_init();
esp_err_t      disk_register(struct disk *disk);
void           disk_unregister(struct disk *disk);
void           volume_mount(disk_volume *vol);
struct volume *volume_by_name(char *name);
struct volume *volume_by_label(char *name);
