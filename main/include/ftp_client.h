// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "url_client.h"

// FTP for url_client.c: passive mode, binary, read only, no TLS. Called on
// the URL worker task only. Every wait is bounded.

typedef struct ftpc ftpc;

#define FTPC_LEN_UNKNOWN ((size_t)-1)

// Starts sending the file `url` from `pos`, or the listing of a directory if
// the path ends in '/'. `*session` is the login to use again, or NULL; it is
// replaced if it cannot be used. With `want_len`, `*len` is the size of the
// file, or FTPC_LEN_UNKNOWN (always for a listing). `*status` is the reply
// code that refused the request, for URLC_NOT_FOUND.
urlc_err ftpc_start(ftpc **session, const char *url, size_t pos, bool want_len, size_t *len, int *status);

// Bytes read, 0 at the end of the transfer, -1 on an error or a timeout.
// 0 only once the server has confirmed the transfer complete (2xx).
int ftpc_read(ftpc *s, uint8_t *buf, size_t len);

// true while a data connection is open
bool ftpc_active(const ftpc *s);
// Ends the transfer and keeps the login if the server lets it; waits up to
// 2 s for the server's reply to the abort.
void ftpc_stop(ftpc *s);
// Sends QUIT without waiting and frees `s`. NULL is ignored.
void ftpc_close(ftpc *s);
