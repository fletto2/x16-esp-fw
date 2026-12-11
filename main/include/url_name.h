// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>

// File names that are URLs ("HTTP://HOST/PATH", "HTTPS://...", "FTP://..."),
// as the X16 sends them. No hardware or ESP-IDF in here: it builds on the host for
// tests/test_url_name.c.
//
// The idea of taking a URL where a file name goes comes from Meatloaf
// (https://github.com/idolpx/meatloaf, James Johnston). No code is shared.

typedef enum {
    URL_NAME_NONE, // not a URL, handle it as a normal file name
    URL_NAME_OK,
    URL_NAME_BAD // a URL, but no host, or it does not fit
} url_name_res;

// True if `name` starts with a scheme handled here (http, https, ftp; in
// any case, shifted PETSCII letters included).
bool url_name_is_url(const char *name);

// Converts `name` to an ASCII URL in `url`. `name` ends at the first ','
// (open options follow it); `*opts` is set to that ',' or to the end. Bytes
// outside printable ASCII in the path become %XX; in the host they give
// URL_NAME_BAD. `opts` and `case_known` may be NULL.
//
// Case: the X16 sends unshifted letters as $41-$5A in both PETSCII modes and
// shifted ones as $C1-$DA, so $41-$5A becomes lower case and $C1-$DA upper
// case. A name with a byte in $61-$7A was typed in ISO mode and is kept as it
// is. The scheme and the host are always lower case. In PETSCII mode $DD
// and $A4 become '_': the underscore key sends $DD there.
//
// `*case_known` is false when the path had letters but nothing that fixes
// their case (PETSCII, no shifted letter): the caller may then try
// url_name_upper_path() after a 404.
url_name_res url_name_parse(const char *name, char *url, size_t url_size, const char **opts, bool *case_known);

// Appends the file name `name` (to its first ',') to the URL in `url`, with
// the same case and escape rules as the path in url_name_parse. False if it
// does not fit; `url` is then as it was. `*case_known` as in
// url_name_parse, for this name alone.
bool url_name_append(char *url, size_t url_size, const char *name, const char **opts, bool *case_known);

// Appends `text` to `url` with every byte that is not a letter, a digit or
// one of "-._~" as %XX, and '/' as it is if `keep_slash`. False if it does
// not fit.
bool url_name_append_escaped(char *url, size_t url_size, const char *text, bool keep_slash);

// Decodes %XX in place. %00 stays as it is, so the result is never cut
// short.
void url_name_unescape(char *text);

// Resolves the "." and ".." parts of the path in place ("/a/b/../c" is
// "/a/c"); ".." at the top stays at the top. Escaped dots are not touched.
void url_name_normalise(char *url);

// Makes the letters of the path upper case, up to '?' or '#'.
void url_name_upper_path(char *url);

// True if the open options at `opts` (",S,W" etc.) ask for writing.
bool url_name_opts_write(const char *opts);

// The name filter of a directory listing ("$:GA*"): `pat` of `pat_len` bytes
// as typed on the X16 against `name`. '?' is any one character, '*' all that
// follows; letters match without regard to case. An empty pattern matches
// every name.
bool url_name_glob(const char *pat, size_t pat_len, const char *name);
