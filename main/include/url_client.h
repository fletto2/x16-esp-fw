// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdint.h>

// Read-only HTTP, HTTPS and FTP files. Every call is bounded in time and may be
// made from any task: the network work runs on one worker task, so only one
// request is in progress at a time.

typedef struct urlc_file urlc_file;

typedef enum {
    URLC_OK,
    URLC_NOT_FOUND, // the server answered 4xx (FTP: 5xx); see urlc_last_status()
    URLC_CONNECT,   // no network, DNS, connect or TLS failure
    URLC_IO,        // timeout or error after the connection was made, or 5xx
    URLC_NO_MEM,    // no memory, too many open files, or the file is too large
} urlc_err;

// Opens `url` and returns its length. A reply without a length (chunked, or
// an FTP directory, which is a URL that ends in '/') is read into RAM here,
// up to URLC_RAM_MAX.
urlc_err urlc_open(const char *url, urlc_file **file_out, size_t *len_out);

// Reads up to `len` bytes. `*got` is 0 at the end of the file. Returns what
// arrived within 12 s; less than 1 KB in that time is URLC_IO. A dropped
// connection is retried once.
urlc_err urlc_read(urlc_file *file, uint8_t *buf, size_t len, size_t *got);

// Sets the read position. A position past the end is clamped to the length.
// May reconnect (Range request); URLC_IO if the file changed on the server.
urlc_err urlc_seek(urlc_file *file, size_t pos);

// Frees `file`. The worker task ends with the last open file.
void urlc_close(urlc_file *file);

// HTTP status or FTP reply code of the last urlc_open, 0 if there was no
// reply. One value for all callers, not per task.
int urlc_last_status(void);
void urlc_set_last_status(int status);

// largest body kept in RAM (no length given, or a server without Range)
#define URLC_RAM_MAX   (4u * 1024 * 1024)
#define URLC_MAX_FILES 4
