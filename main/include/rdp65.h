// SPDX-License-Identifier: GPL-3.0-only
#include <stdint.h>

void rdp65_init();

struct rdp65_report {
    uint16_t x;
    uint16_t y;
    int8_t   w;
    uint8_t  bt;
    uint8_t  key;
} __attribute__((packed));

#define RDP65_PORT 44444
