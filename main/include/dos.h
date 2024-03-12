// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include <smb2/libsmb2.h>
#include <smb2/smb2.h>

#define DOS_CMD_TALK   0
#define DOS_CMD_TKSA   1
#define DOS_CMD_UNTLK  2
#define DOS_CMD_LISTN  3
#define DOS_CMD_SECND  4
#define DOS_CMD_UNLSN  5
#define DOS_CMD_CIOUT  6
#define DOS_CMD_ACPTR  7
#define DOS_CMD_MCIOUT 8
#define DOS_CMD_MACPTR 9
#define DOS_CMD_XCHG   10

#define DOS_STATUS_OK            0
#define DOS_STATUS_TIMEOUT_READ  (1 << 0)
#define DOS_STATUS_TIMEOUT_WRITE (1 << 1)
#define DOS_STATUS_EOF           (1 << 6)
#define DOS_STATUS_NOT_PRESENT   (1 << 7)

#define DOS_CHANNEL_CMD 0xF

typedef struct {
    char    *name;
    uint8_t  second;
    uint8_t *data;
    uint64_t len;
    int      fd;
} channel_t;

typedef struct {
    bool talking;
    bool listening;
    bool opening;

    uint8_t  addr;
    uint32_t pos;

    channel_t *chans;
    channel_t *chan;
    uint8_t    nchan;

    uint64_t start_time;
    uint64_t end_time;

    struct smb2_context *smb;
    struct smb2_url     *url;
} dos_t;

dos_t *dos_init(struct smb2_context *smb, struct smb2_url *url);
void   dos_exec(dos_t *dos);
