/* SPDX-License-Identifier: GPL-3.0-only */
/* Calypso capability bits: the word at $a0fe of NET.BIN, and what net_caps
 * ($a012) returns. A bit stands for a set of features that came out together
 * in a release, so the last official release (9) and older have $0000 there.
 * Each later set of features gets the next bit; bits 3-15 are reserved and
 * read 0. Programs test the feature names below, which give the bit of
 * the set the feature came with. x16/net/api.asm and net.p8 repeat these values.
 *
 * NET.BIN read from the Calypso carries the firmware's bits (the firmware
 * sets the word as it sends the file). A NET.BIN file from elsewhere has only
 * NET_CAPS_NETBIN: call net_caps for the firmware's bits. */
#ifndef NET_CAPS_H
#define NET_CAPS_H

/* the bits: one per set of features */
#define NET_CAP_SET1       0x0001 /* set 1, the first after release 9 */
#define NET_CAP_VERA_SD    0x0002 /* build option X_VERA_SD: VERA's SD card usable
                                     next to Calypso's */
#define NET_CAP_SET2       0x0004 /* set 2: more of the socket API */
/* 0x0008-0x8000 reserved */

/* the features: test the one you need, several share a bit */
#define NET_CAP_NET_CAPS   NET_CAP_SET1 /* net_caps at $a012 */
#define NET_CAP_SOCK_ERROR NET_CAP_SET1 /* net_poll error bit 2, code in bits 5-7 */
#define NET_CAP_TCP_SEND   NET_CAP_SET1 /* net_send takes what fits, 0 when full */
#define NET_CAP_POLL_SYNC  NET_CAP_SET1 /* net_poll waits for the ESP before it reads */
#define NET_CAP_UDP_BIND   NET_CAP_SET1 /* UDP open fails on a port in use */
#define NET_CAP_URL        NET_CAP_SET1 /* HTTP://, HTTPS://, FTP:// files, CD to a URL */
#define NET_CAP_ARCHIVE    NET_CAP_SET1 /* ZIP and gzip archives as directories */
#define NET_CAP_JSON       NET_CAP_SET1 /* JSON:name?path */
#define NET_CAP_SER        NET_CAP_SET1 /* SER: device */
#define NET_CAP_BLE        NET_CAP_SET1 /* Bluetooth LE keyboards and mice */
#define NET_CAP_FW_UPDATE  NET_CAP_SET1 /* X-F, X-R: firmware update from the card */
#define NET_CAP_JP1        NET_CAP_SET1 /* X-J1, X-J0: VERA flash without the JP1 jumper */
#define NET_CAP_DIR_FILTER NET_CAP_SET1 /* $:PATTERN and =P/=D/=A filters */
#define NET_CAP_DRIVE0     NET_CAP_SET1 /* 0:NAME, @0:NAME, S0:NAME */
#define NET_CAP_EOF_ST     NET_CAP_SET1 /* ST 64 after the last GET#, 2 on a timeout */
/* NET_CAP_VERA_SD is a feature and a bit */
#define NET_CAP_TCP_HALF_CLOSE NET_CAP_SET2 /* net_poll bit 3: the peer closed its side,
                                               net_send still works until net_close */
#define NET_CAP_OPEN_STATUS    NET_CAP_SET2 /* a failed net_open shows in net_poll at once
                                               ($e4), also a TCP address of all zeros */
#define NET_CAP_REOPEN         NET_CAP_SET2 /* net_open closes a socket that is still open */
#define NET_CAP_UDP_SEND       NET_CAP_SET2 /* net_send on a UDP socket (19 byte header) */

#define NET_CAPS_ADDR      0xA0FE /* the word in NET.BIN, low byte first */
#define NET_CAPS_CALL      0xA012

/* the bits a NET.BIN file has by itself */
#define NET_CAPS_NETBIN    NET_CAP_SET1

#endif
