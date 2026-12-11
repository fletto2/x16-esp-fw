// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Reads the entries of a directory out of the index page a web server makes
// for it (Apache and nginx autoindex, Python's http.server, and anything
// else that links each entry with <a href>). No hardware or ESP-IDF in here:
// it builds on the host for tests/test_htidx.c.

typedef struct {
    const char *html;
    size_t      len;
    size_t      pos;
    // path of the directory on the server, decoded, with the '/' at both ends
    const char *base;
} htidx;

// `html` need not be NUL-terminated. `html` and `base` are not copied and
// must outlive the iterator.
void htidx_init(htidx *it, const char *html, size_t len, const char *base);

// The next entry: its name (decoded, no '/'), whether it is a directory (the
// link ends in '/') and its size, 0 if the page does not give one. Links
// that do not lead to something directly in this directory are skipped, and
// so are names that do not fit `name_size` or hold control characters.
// False at the end of the page.
bool htidx_next(htidx *it, char *name, size_t name_size, bool *is_dir, uint32_t *size);
