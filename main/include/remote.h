// SPDX-License-Identifier: GPL-3.0-only
#include <stdint.h>

#include <freertos/FreeRTOS.h>

void remote_init();

struct remote_report {
    uint16_t x;
    uint16_t y;
    int8_t   w;
    uint8_t  bt;
    uint8_t  key;
} __attribute__((packed));

#define REMOTE_PORT 44444

// Screen dump: send "SCR" + mode, get 60x80 text back.
// R = raw screen codes, U/L = PETSCII upper/lower, I = ISO (as ASCII)
#define REMOTE_SCR_ROWS 60
#define REMOTE_SCR_COLS 80
#define SPI_BUF_SCR_REQ 20 // row + 1 to send next, 0 = idle
#define SPI_BUF_SCR_TAG 21 // row | half << 7, $FF = consumed; 40 chars follow
#define SPI_BUF_CAPS    62 // 62-63: driver capabilities ("LF")

void remote_scr_chunk_isr(BaseType_t *awoken);
