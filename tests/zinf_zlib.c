// SPDX-License-Identifier: GPL-3.0-only
// zinf_* (see zipr.h) on zlib, for the host tests.
#include <stdlib.h>
#include <string.h>

#include <zlib.h>

#include "zipr.h"

struct zinf {
    z_stream zs;
    bool     ready;
    // output per call; any size works, zlib keeps its own history window
    uint8_t  win[32768];
};

zinf *zinf_new(void)
{
    zinf *z = calloc(1, sizeof(*z));

    if (z != NULL)
        zinf_reset(z);
    return z;
}

void zinf_reset(zinf *z)
{
    if (z->ready)
        inflateEnd(&z->zs);
    memset(&z->zs, 0, sizeof(z->zs));
    // negative window bits: raw deflate, no zlib header
    z->ready = inflateInit2(&z->zs, -15) == Z_OK;
}

void zinf_free(zinf *z)
{
    if (z == NULL)
        return;
    if (z->ready)
        inflateEnd(&z->zs);
    free(z);
}

zinf_res zinf_run(zinf *z, const uint8_t *in, size_t *in_len, bool more, const uint8_t **out, size_t *out_len)
{
    int r;

    (void)more;
    *out = z->win;
    *out_len = 0;
    if (!z->ready)
        return ZINF_ERR;
    z->zs.next_in = (Bytef *)in;
    z->zs.avail_in = (uInt)*in_len;
    z->zs.next_out = z->win;
    z->zs.avail_out = sizeof(z->win);
    r = inflate(&z->zs, Z_NO_FLUSH);
    *in_len -= z->zs.avail_in;
    *out_len = sizeof(z->win) - z->zs.avail_out;
    if (r == Z_STREAM_END)
        return ZINF_DONE;
    return (r == Z_OK || r == Z_BUF_ERROR) ? ZINF_OK : ZINF_ERR;
}
