// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "url_client.h"

// HTTP/1.1 GET over esp-tls for url_client.c. Called on the URL worker task
// only. esp_http_client is not used because its header and body loops run
// for as long as the server keeps sending something; here every call has a
// deadline of its own.

typedef struct httpc httpc;

#define HTTPC_LEN_UNKNOWN ((size_t)-1)

// Requests `url` from byte `pos` (a Range request if pos > 0) and reads the
// reply up to the body, following redirects. `*len` is the length of the
// body that follows, or HTTPC_LEN_UNKNOWN (chunked, or ended by the close of
// the connection). `*status` is the status of the last reply, 0 if none.
// URLC_NOT_FOUND for 4xx; URLC_OK only for 200 and 206. `*h` is reused if
// not NULL; on failure it is freed and set to NULL.
urlc_err httpc_start(httpc **h, const char *url, size_t pos, size_t *len, int *status);

// One read from the body: bytes read, 0 at its end, -1 on an error, a
// timeout, or a connection closed before the end.
int httpc_read(httpc *h, uint8_t *buf, size_t len);

// Closes the connection and frees `h`. NULL is ignored.
void httpc_close(httpc *h);
