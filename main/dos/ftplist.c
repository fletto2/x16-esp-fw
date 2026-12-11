// SPDX-License-Identifier: GPL-3.0-only
// FTP listing lines (MLSD, Unix ls -l, MS-DOS/IIS) to name, type and size.
#include <string.h>
#include <strings.h>

#include "ftplist.h"

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

// decimal number in [p, end); false if it holds anything else or is empty
static bool number(const char *p, const char *end, uint32_t *out)
{
    uint64_t v = 0;

    if (p >= end)
        return false;
    for (; p < end; p++) {
        if (!is_digit(*p))
            return false;
        if (v <= 0xFFFFFFFFu)
            v = v * 10 + (uint64_t)(*p - '0');
    }
    *out = v > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)v;
    return true;
}

// copies the name in [p, end); false for one that is not listed
static bool set_name(const char *p, const char *end, char *name, size_t name_size)
{
    size_t n = (size_t)(end - p);

    if (n == 0 || n >= name_size)
        return false;
    if ((n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.'))
        return false;
    for (size_t i = 0; i < n; i++) {
        // a name with '/' would leave the directory
        if ((unsigned char)p[i] < 0x20 || p[i] == '/')
            return false;
    }
    memcpy(name, p, n);
    name[n] = 0;
    return true;
}

// "type=file;size=123;modify=20250112101100; name"
static bool mlsd(const char *p, const char *end, char *name, size_t name_size, bool *is_dir, uint32_t *size)
{
    const char *sp = memchr(p, ' ', (size_t)(end - p));
    bool        typed = false;

    if (sp == NULL)
        return false;
    *is_dir = false;
    *size = 0;
    while (p < sp) {
        const char *semi = memchr(p, ';', (size_t)(sp - p));
        const char *eq;

        if (semi == NULL)
            semi = sp;
        eq = memchr(p, '=', (size_t)(semi - p));
        if (eq != NULL) {
            size_t klen = (size_t)(eq - p), vlen = (size_t)(semi - eq - 1);
            if (klen == 4 && strncasecmp(p, "type", 4) == 0) {
                typed = true;
                if (vlen == 3 && strncasecmp(eq + 1, "dir", 3) == 0)
                    *is_dir = true;
                // the listed directory and its parent
                else if (vlen == 4 && (strncasecmp(eq + 1, "cdir", 4) == 0 || strncasecmp(eq + 1, "pdir", 4) == 0))
                    return false;
            } else if (klen == 4 && strncasecmp(p, "size", 4) == 0) {
                if (!number(eq + 1, semi, size))
                    *size = 0;
            }
        }
        p = semi + 1;
    }
    if (!typed)
        return false;
    if (*is_dir)
        *size = 0;
    return set_name(sp + 1, end, name, name_size);
}

// the next word of [*p, end); false at the end
static bool word(const char **p, const char *end, const char **w, const char **w_end)
{
    const char *q = *p;

    while (q < end && (*q == ' ' || *q == '\t'))
        q++;
    if (q >= end)
        return false;
    *w = q;
    while (q < end && *q != ' ' && *q != '\t')
        q++;
    *w_end = q;
    *p = q;
    return true;
}

static bool is_month(const char *w, const char *w_end)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";

    if (w_end - w != 3)
        return false;
    for (int i = 0; i < 12; i++) {
        if (strncasecmp(w, months + 3 * i, 3) == 0)
            return true;
    }
    return false;
}

// "-rw-r--r--   1 owner group     1234 Jan 12 10:11 name"
// The fields before the size vary (no group, ACL marks), so the month is the
// anchor: the size is the word before it, the name starts after two more.
static bool unix_ls(const char *p, const char *end, char *name, size_t name_size, bool *is_dir, uint32_t *size)
{
    const char *w, *w_end, *prev = NULL, *prev_end = NULL;
    char        type = *p;
    int         n = 0;

    // files, directories and links; devices, pipes and sockets are no files
    if ((type != '-' && type != 'd' && type != 'l') || end - p < 10)
        return false;
    for (;;) {
        if (!word(&p, end, &w, &w_end))
            return false;
        // The month, with a number before it (the size) and a day and a time
        // or year after it. An owner or group may be called "may" or be a
        // number, so all of it is checked, and not on the first words.
        if (n >= 3 && is_month(w, w_end) && prev != NULL && number(prev, prev_end, size)) {
            const char *q = p, *d, *d_end, *t, *t_end;
            uint32_t    day;

            if (word(&q, end, &d, &d_end) && d_end - d <= 2 && number(d, d_end, &day) && word(&q, end, &t, &t_end)
                && t[0] >= '0' && t[0] <= '9' && q < end && *q == ' ') {
                p = q + 1;
                break;
            }
        }
        prev = w;
        prev_end = w_end;
        n++;
    }

    *is_dir = type == 'd';
    if (*is_dir)
        *size = 0;
    if (type == 'l') {
        // "name -> target"
        for (const char *q = p; q + 4 <= end; q++) {
            if (memcmp(q, " -> ", 4) == 0) {
                end = q;
                break;
            }
        }
        *size = 0;
    }
    return set_name(p, end, name, name_size);
}

// "01-12-25  10:11AM       <DIR>          Games"
// "01-12-2025  10:11AM              12345 game.prg"
static bool dos_dir(const char *p, const char *end, char *name, size_t name_size, bool *is_dir, uint32_t *size)
{
    const char *w, *w_end;

    if (!word(&p, end, &w, &w_end) || w_end - w < 8 || !is_digit(w[0]) || w[2] != '-' || w[5] != '-')
        return false;
    if (!word(&p, end, &w, &w_end) || !is_digit(w[0]))
        return false;
    if (!word(&p, end, &w, &w_end))
        return false;
    if (w_end - w == 5 && strncasecmp(w, "<DIR>", 5) == 0) {
        *is_dir = true;
        *size = 0;
    } else if (number(w, w_end, size)) {
        *is_dir = false;
    } else {
        return false;
    }
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    return set_name(p, end, name, name_size);
}

bool ftplist_line(const char *line, size_t len, char *name, size_t name_size, bool *is_dir, uint32_t *size)
{
    const char *end = line + len;
    const char *sp;

    while (end > line && (end[-1] == '\r' || end[-1] == '\n'))
        end--;
    if (end == line)
        return false;

    // MLSD: facts with '=' and ';' up to the first space (which may be the
    // first character, when there are no facts)
    sp = memchr(line, ' ', (size_t)(end - line));
    if (sp != NULL && sp > line && sp[-1] == ';' && memchr(line, '=', (size_t)(sp - line)) != NULL)
        return mlsd(line, end, name, name_size, is_dir, size);
    if (is_digit(line[0]))
        return dos_dir(line, end, name, name_size, is_dir, size);
    return unix_ls(line, end, name, name_size, is_dir, size);
}
