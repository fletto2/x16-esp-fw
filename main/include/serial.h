// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct vdev;

uint8_t serial_set_params(uint8_t arg0, uint8_t arg1);

// SER: channel (dos/serial_file.c)
bool serial_file_open(struct vdev *vdev, const char *name);
bool serial_kernal_claimed(void);
