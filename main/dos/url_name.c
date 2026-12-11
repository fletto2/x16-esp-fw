// SPDX-License-Identifier: GPL-3.0-only
// URL file names from the X16: PETSCII/ISO case rules, escaping, dot
// segments, listing filters. The rules are described in url_name.h.
#include <string.h>

#include "url_name.h"

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

// length of the scheme with "://", 0 if there is none we handle; shifted
// PETSCII letters ($C1-$DA) count as their ASCII ones
static size_t scheme_len(const char *name)
{
    static const char *const schemes[] = { "http://", "https://", "ftp://" };

    for (size_t i = 0; i < sizeof(schemes) / sizeof(schemes[0]); i++) {
        size_t n = strlen(schemes[i]);
        size_t j = 0;

        while (j < n) {
            unsigned char c = (unsigned char)name[j];
            if (c >= 0xC1 && c <= 0xDA)
                c -= 0x80;
            if (lower(c) != schemes[i][j])
                break;
            j++;
        }
        if (j == n)
            return n;
    }
    return 0;
}

bool url_name_is_url(const char *name)
{
    return scheme_len(name) != 0;
}

url_name_res url_name_parse(const char *name, char *url, size_t url_size, const char **opts, bool *case_known)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t            slen = scheme_len(name);
    size_t            end = 0, out = 0, user_end = 0, i;
    bool              iso = false, shifted = false, letters = false, in_host = true;

    if (slen == 0)
        return URL_NAME_NONE;

    while (name[end] != 0 && name[end] != ',')
        end++;
    if (opts != NULL)
        *opts = name + end;

    // no host: "HTTP://" or "HTTP:///X"
    if (end <= slen || name[slen] == '/')
        return URL_NAME_BAD;

    for (i = 0; i < end; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c >= 'a' && c <= 'z')
            iso = true;
    }

    // "USER:PASSWORD@" before the host follows the case rules of the path
    for (i = slen; i < end && name[i] != '/' && name[i] != '?' && name[i] != '#'; i++) {
        if (name[i] == '@')
            user_end = i + 1;
    }
    // no host after it
    if (user_end == end || (user_end != 0 && name[user_end] == '/'))
        return URL_NAME_BAD;

    for (i = 0; i < end; i++) {
        unsigned char c = (unsigned char)name[i];
        bool          esc = false;
        bool          in_user = i >= slen && i < user_end;

        if (in_host && i >= slen && (c == '/' || c == '?' || c == '#'))
            in_host = false;

        if (c >= 0xC1 && c <= 0xDA) {
            // shifted letter
            c -= 0x80;
            if (in_host && !in_user)
                c = (unsigned char)lower(c);
            else if (!in_host)
                shifted = true;
        } else if (c >= 'A' && c <= 'Z') {
            if ((in_host && !in_user) || !iso)
                c = (unsigned char)lower(c);
            if (!in_host)
                letters = true;
        } else if (c >= 'a' && c <= 'z') {
            // ISO mode, already what was meant
        } else if (!iso && (c == 0xDD || c == 0xA4)) {
            // what the underscore key sends in PETSCII mode
            c = '_';
        } else if (c <= 0x20 || c >= 0x7F) {
            // a host name takes no escapes
            if (in_host)
                return URL_NAME_BAD;
            esc = true;
        }

        if (out + (esc ? 3 : 1) >= url_size)
            return URL_NAME_BAD;
        if (esc) {
            url[out++] = '%';
            url[out++] = hex[c >> 4];
            url[out++] = hex[c & 15];
        } else {
            url[out++] = (char)c;
        }
    }
    url[out] = 0;

    if (case_known != NULL)
        *case_known = iso || shifted || !letters;
    return URL_NAME_OK;
}

bool url_name_append(char *url, size_t url_size, const char *name, const char **opts, bool *case_known)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t            start = strlen(url), out = start, end = 0, i;
    bool              iso = false, shifted = false, letters = false;

    while (name[end] != 0 && name[end] != ',')
        end++;
    if (opts != NULL)
        *opts = name + end;
    for (i = 0; i < end; i++) {
        if (name[i] >= 'a' && name[i] <= 'z')
            iso = true;
    }

    for (i = 0; i < end; i++) {
        unsigned char c = (unsigned char)name[i];
        bool          esc = false;

        if (c >= 0xC1 && c <= 0xDA) {
            c -= 0x80;
            shifted = true;
        } else if (c >= 'A' && c <= 'Z') {
            if (!iso)
                c = (unsigned char)lower(c);
            letters = true;
        } else if (c >= 'a' && c <= 'z') {
            // ISO mode
        } else if (!iso && (c == 0xDD || c == 0xA4)) {
            c = '_';
        } else if (c <= 0x20 || c >= 0x7F) {
            esc = true;
        }

        if (out + (esc ? 3 : 1) >= url_size) {
            url[start] = 0;
            return false;
        }
        if (esc) {
            url[out++] = '%';
            url[out++] = hex[c >> 4];
            url[out++] = hex[c & 15];
        } else {
            url[out++] = (char)c;
        }
    }
    url[out] = 0;
    if (case_known != NULL)
        *case_known = iso || shifted || !letters;
    return true;
}

bool url_name_append_escaped(char *url, size_t url_size, const char *text, bool keep_slash)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t            start = strlen(url), out = start;

    if (start >= url_size)
        return false;
    for (; *text != 0; text++) {
        unsigned char c = (unsigned char)*text;
        bool          plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '-' || c == '.' || c == '_' || c == '~' || (c == '/' && keep_slash);

        if (out + (plain ? 1 : 3) >= url_size) {
            url[start] = 0;
            return false;
        }
        if (plain) {
            url[out++] = (char)c;
        } else {
            url[out++] = '%';
            url[out++] = hex[c >> 4];
            url[out++] = hex[c & 15];
        }
    }
    url[out] = 0;
    return true;
}

static int hex_val(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c |= 0x20;
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

void url_name_unescape(char *text)
{
    char *in, *out;

    for (in = out = text; *in != 0; in++) {
        int v = in[0] == '%' && hex_val((unsigned char)in[1]) >= 0 && hex_val((unsigned char)in[2]) >= 0
            ? hex_val((unsigned char)in[1]) * 16 + hex_val((unsigned char)in[2])
            : -1;

        // %00 would end the string
        if (v > 0) {
            *out++ = (char)v;
            in += 2;
        } else {
            *out++ = *in;
        }
    }
    *out = 0;
}

void url_name_normalise(char *url)
{
    char *path = strstr(url, "://");
    char *end, *in, *out;

    if (path == NULL)
        return;
    path += 3;
    path += strcspn(path, "/?#");
    if (*path != '/')
        return;
    end = path + strcspn(path, "?#");
    in = out = path;
    while (in < end) {
        // `in` is on the '/' that starts a part
        char  *seg = in + 1, *seg_end = seg;
        size_t n;
        bool   last;

        while (seg_end < end && *seg_end != '/')
            seg_end++;
        n = (size_t)(seg_end - seg);
        last = seg_end == end;
        if (n == 1 && seg[0] == '.') {
            if (last)
                *out++ = '/';
        } else if (n == 2 && seg[0] == '.' && seg[1] == '.') {
            // not above the top
            while (out > path && *--out != '/') {
            }
            if (last)
                *out++ = '/';
        } else {
            *out++ = '/';
            memmove(out, seg, n);
            out += n;
        }
        in = seg_end;
    }
    if (out == path)
        *out++ = '/';
    memmove(out, end, strlen(end) + 1);
}

void url_name_upper_path(char *url)
{
    char *p = strstr(url, "://");

    if (p == NULL)
        return;
    p = strchr(p + 3, '/');
    if (p == NULL)
        return;
    for (; *p != 0 && *p != '?' && *p != '#'; p++) {
        if (*p >= 'a' && *p <= 'z')
            *p -= 32;
    }
}

bool url_name_opts_write(const char *opts)
{
    while (*opts == ',') {
        opts++;
        switch (*opts) {
        case 'W': case 'w':
        case 'A': case 'a':
        case 'M': case 'm':
            return true;
        default:
            break;
        }
        while (*opts != ',' && *opts != 0)
            opts++;
    }
    return false;
}

// a letter as typed on the X16 (unshifted, shifted or ISO) in upper case
static int glob_fold(int c)
{
    c &= 0xFF;
    if (c >= 0xC1 && c <= 0xDA)
        c -= 0x80;
    if (c >= 'a' && c <= 'z')
        c -= 0x20;
    return c;
}

bool url_name_glob(const char *pat, size_t pat_len, const char *name)
{
    for (size_t i = 0; i < pat_len; i++, name++) {
        if (pat[i] == '*')
            return true;
        if (*name == 0)
            return false;
        if (pat[i] != '?' && glob_fold(pat[i]) != glob_fold(*name))
            return false;
    }
    return pat_len == 0 || *name == 0;
}
