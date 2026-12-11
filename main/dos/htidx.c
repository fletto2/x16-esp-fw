// SPDX-License-Identifier: GPL-3.0-only
// Directory entries from a web server's index page, by scanning for href
// attributes; no HTML parser. See htidx.h.
#include <string.h>
#include <strings.h>

#include "htidx.h"
#include "url_name.h"

void htidx_init(htidx *it, const char *html, size_t len, const char *base)
{
    it->html = html;
    it->len = len;
    it->pos = 0;
    it->base = base;
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// how far past a link its "</a>" and its size are looked for
#define SIZE_SCAN 1024

// "1234", "1.2K", "3M", "7GiB"; units are powers of 1024, the result
// saturates at 0xFFFFFFFF
static bool parse_size(const char *word, const char *word_end, uint32_t *out)
{
    uint64_t    val = 0, frac = 0, div = 1, mul = 1;
    bool        digits = false;
    const char *q = word;

    for (; q < word_end && *q >= '0' && *q <= '9'; q++) {
        if (val <= 0xFFFFFFFFu)
            val = val * 10 + (uint64_t)(*q - '0');
        digits = true;
    }
    if (!digits)
        return false;
    if (q < word_end && *q == '.') {
        for (q++; q < word_end && *q >= '0' && *q <= '9'; q++) {
            if (div < 1000) {
                frac = frac * 10 + (uint64_t)(*q - '0');
                div *= 10;
            }
        }
    }
    if (q < word_end) {
        switch (*q) {
        case 'K': case 'k':
            mul = 1024;
            break;
        case 'M': case 'm':
            mul = 1024 * 1024;
            break;
        case 'G': case 'g':
            mul = 1024 * 1024 * 1024;
            break;
        default:
            return false;
        }
        q++;
        if (q < word_end && (*q == 'i' || *q == 'I'))
            q++;
        if (q < word_end && (*q == 'b' || *q == 'B'))
            q++;
    }
    if (q != word_end)
        return false;
    if (val > 0xFFFFFFFFu) {
        *out = 0xFFFFFFFFu;
        return true;
    }
    val = val * mul + frac * mul / div;
    *out = val > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)val;
    return true;
}

// The size a listing prints after the link: the first word in the rest of
// its line that reads as a size (dates and times have '-' and ':' in them).
// Tags between the words are passed over, for listings made as tables. 0 if
// there is none. The search is bounded, or a page without line ends would be
// read from each link to its end.
static uint32_t size_after(const char *p, const char *end)
{
    const char *close = NULL, *q;
    uint32_t    size;

    if (end - p > SIZE_SCAN)
        end = p + SIZE_SCAN;
    for (q = p; q + 4 <= end; q++) {
        if (strncasecmp(q, "</a>", 4) == 0) {
            close = q + 4;
            break;
        }
        if (*q == '\n')
            return 0;
    }
    if (close == NULL)
        return 0;

    q = close;
    while (q < end && *q != '\n') {
        if (is_space(*q)) {
            q++;
        } else if (*q == '<') {
            // the next link is the next entry
            if (end - q >= 2 && (q[1] == 'a' || q[1] == 'A') && (end - q == 2 || is_space(q[2]) || q[2] == '>'))
                return 0;
            while (q < end && *q != '>' && *q != '\n')
                q++;
            if (q < end && *q == '>')
                q++;
        } else {
            const char *word = q;
            while (q < end && !is_space(*q) && *q != '<')
                q++;
            if (parse_size(word, q, &size))
                return size;
        }
    }
    return 0;
}

// "&amp;" to "&", in place
static void unamp(char *s)
{
    char *in, *out;

    for (in = out = s; *in != 0; in++) {
        *out++ = *in;
        if (strncmp(in, "&amp;", 5) == 0)
            in += 4;
    }
    *out = 0;
}

bool htidx_next(htidx *it, char *name, size_t name_size, bool *is_dir, uint32_t *size)
{
    const char *html = it->html;
    const char *end = html + it->len;
    size_t      base_len = strlen(it->base);

    while (it->pos + 5 <= it->len) {
        const char *p = html + it->pos;
        const char *val, *val_end;
        char        quote;
        char       *n;
        size_t      len;

        // an attribute, not text that happens to read "href="
        if (strncasecmp(p, "href", 4) != 0 || it->pos == 0 || !is_space(p[-1])) {
            it->pos++;
            continue;
        }
        p += 4;
        while (p < end && is_space(*p))
            p++;
        if (p >= end || *p != '=') {
            it->pos++;
            continue;
        }
        p++;
        while (p < end && is_space(*p))
            p++;
        quote = (p < end && (*p == '"' || *p == '\'')) ? *p++ : 0;
        val = p;
        while (p < end && (quote ? *p != quote : (!is_space(*p) && *p != '>')))
            p++;
        val_end = p;
        it->pos = (size_t)(p - html);

        // the query and the fragment are not part of the name
        for (const char *q = val; q < val_end; q++) {
            if (*q == '?' || *q == '#') {
                val_end = q;
                break;
            }
        }
        len = (size_t)(val_end - val);
        if (len == 0 || len >= name_size)
            continue;
        memcpy(name, val, len);
        name[len] = 0;
        unamp(name);

        // links to other hosts and other schemes ("mailto:", "//host/")
        if (name[0] == '/' && name[1] == '/')
            continue;
        const char *colon = strchr(name, ':'), *slash = strchr(name, '/');
        if (colon != NULL && (slash == NULL || colon < slash))
            continue;

        url_name_unescape(name);
        n = name;
        if (n[0] == '/') {
            // a full path: it must lie in this directory
            if (strncmp(n, it->base, base_len) != 0)
                continue;
            n += base_len;
        } else {
            while (n[0] == '.' && n[1] == '/')
                n += 2;
        }
        len = strlen(n);
        *is_dir = len > 0 && n[len - 1] == '/';
        if (*is_dir)
            n[--len] = 0;
        if (len == 0 || strcmp(n, ".") == 0 || strcmp(n, "..") == 0 || strchr(n, '/') != NULL)
            continue;
        // unprintable names cannot be typed or listed
        bool ok = true;
        for (size_t i = 0; i < len; i++) {
            if ((unsigned char)n[i] < 0x20)
                ok = false;
        }
        if (!ok)
            continue;

        memmove(name, n, len + 1);
        *size = *is_dir ? 0 : size_after(p, end);
        return true;
    }
    it->pos = it->len;
    return false;
}
