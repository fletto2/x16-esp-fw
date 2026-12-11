// SPDX-License-Identifier: GPL-3.0-only
// zinf_* (see zipr.h) on the tinfl inflater in the ESP32-S3 ROM.
#include <stdlib.h>
#include <string.h>

#include <esp_heap_caps.h>
#include <miniz.h>

#include "zipr.h"

struct zinf {
    tinfl_decompressor inf;
    size_t             ofs;
    // tinfl's output must be a window of this size that wraps around
    uint8_t dict[TINFL_LZ_DICT_SIZE];
};

zinf *zinf_new(void)
{
    zinf *z = heap_caps_malloc(sizeof(*z), MALLOC_CAP_SPIRAM);

    if (z != NULL)
        zinf_reset(z);
    return z;
}

void zinf_reset(zinf *z)
{
    tinfl_init(&z->inf);
    z->ofs = 0;
    // tinfl does not refuse a match that reaches back before the first byte
    // of output: it would copy whatever the window held before
    memset(z->dict, 0, sizeof(z->dict));
}

void zinf_free(zinf *z)
{
    free(z);
}

zinf_res zinf_run(zinf *z, const uint8_t *in, size_t *in_len, bool more, const uint8_t **out, size_t *out_len)
{
    size_t       produced = TINFL_LZ_DICT_SIZE - z->ofs;
    // Always "more input follows": without the flag tinfl feeds itself zero
    // bytes at the end of the input and makes up data from them. With it, a
    // stream that is cut short asks for input that the caller does not have.
    tinfl_status st = tinfl_decompress(&z->inf, in, in_len, z->dict, z->dict + z->ofs, &produced,
        TINFL_FLAG_HAS_MORE_INPUT);

    (void)more;

    *out = z->dict + z->ofs;
    *out_len = produced;
    z->ofs = (z->ofs + produced) & (TINFL_LZ_DICT_SIZE - 1);
    if (st < TINFL_STATUS_DONE)
        return ZINF_ERR;
    return st == TINFL_STATUS_DONE ? ZINF_DONE : ZINF_OK;
}
