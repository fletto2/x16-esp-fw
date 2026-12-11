// SPDX-License-Identifier: GPL-3.0-only
// One value out of a JSON document by path; see jsonq.h. Recursive descent
// on the document in place, depth bounded by JSONQ_MAX_DEPTH.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "jsonq.h"

// one path part, and the longest member name compared; a longer name
// never matches
#define KEY_MAX 128

typedef struct {
    const char *p, *end;
} cur;

// TEXT_KEY, TEXT_KEY_ISO: a member name, to compare with a part of the path
typedef enum { TEXT_KEY, TEXT_KEY_ISO, TEXT_PETSCII, TEXT_ISO } text_mode;

// stands for a character of a name that the path cannot hold
#define NO_CHAR 0x01

typedef struct {
    char     *buf;
    size_t    size, len;
    bool      full;
    text_mode mode;
} sink;

static void ws(cur *c)
{
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r'))
        c->p++;
}

static void put(sink *s, int b)
{
    if (s->len < s->size)
        s->buf[s->len++] = (char)b;
    else
        s->full = true;
}

// the ISO 8859-15 byte of a character, -1 if it has none
static int iso15(uint32_t cp)
{
    switch (cp) {
    case 0x20AC:
        return 0xA4;
    case 0x0160:
        return 0xA6;
    case 0x0161:
        return 0xA8;
    case 0x017D:
        return 0xB4;
    case 0x017E:
        return 0xB8;
    case 0x0152:
        return 0xBC;
    case 0x0153:
        return 0xBD;
    case 0x0178:
        return 0xBE;
    // where Latin-1 has other characters than 8859-15
    case 0xA4: case 0xA6: case 0xA8: case 0xB4: case 0xB8: case 0xBC: case 0xBD: case 0xBE:
        return -1;
    default:
        return (cp < 0x7F || (cp >= 0xA0 && cp < 0x100)) ? (int)cp : -1;
    }
}

// one character of text, by its Unicode number
static void emit(sink *s, uint32_t cp)
{
    if (s->mode == TEXT_KEY || s->mode == TEXT_KEY_ISO) {
        int b = s->mode == TEXT_KEY_ISO ? iso15(cp) : (cp < 0x80 ? (int)cp : -1);
        put(s, b > 0 ? b : NO_CHAR);
        return;
    }
    // punctuation that web services like and neither character set has
    switch (cp) {
    case 0x2018: case 0x2019:
        cp = '\'';
        break;
    case 0x201C: case 0x201D:
        cp = '"';
        break;
    case 0x2013: case 0x2014:
        cp = '-';
        break;
    case 0x00A0:
        cp = ' ';
        break;
    default:
        break;
    }
    if (cp == '\n') {
        put(s, 0x0D);
    } else if (cp == '\t') {
        put(s, ' ');
    } else if (cp < 0x20) {
        // other control characters would move the cursor or change colours
    } else if (s->mode == TEXT_ISO) {
        int b = iso15(cp);
        put(s, b >= 0 ? b : '?');
    } else if (cp >= 'a' && cp <= 'z') {
        put(s, (int)cp - 0x20);
    } else if (cp >= 'A' && cp <= 'Z') {
        put(s, (int)cp + 0x80);
    } else if (cp == '_') {
        put(s, 0xA4);
    } else {
        put(s, cp < 0x7F ? (int)cp : '?');
    }
}

static int hex_val(int ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    ch |= 0x20;
    return (ch >= 'a' && ch <= 'f') ? ch - 'a' + 10 : -1;
}

// Decodes the UTF-8 sequence whose first byte `ch` was just read, `*p` on
// the next byte. A bad or cut sequence is U+FFFD.
static uint32_t utf8_rest(unsigned char ch, const char **p, const char *end)
{
    int      more = ch >= 0xF0 ? 3 : ch >= 0xE0 ? 2 : ch >= 0xC0 ? 1 : -1;
    uint32_t cp = more < 0 ? 0xFFFD : (uint32_t)(ch & (0x3F >> more));

    for (int i = 0; i < more; i++) {
        if (*p >= end || ((unsigned char)**p & 0xC0) != 0x80)
            return 0xFFFD;
        cp = (cp << 6) | ((unsigned char)*(*p)++ & 0x3F);
    }
    return cp;
}

// Reads the string at the cursor (on its opening quote) to `s`, or just past
// it if `s` is NULL. False if it is not a complete string.
static bool string(cur *c, sink *s)
{
    c->p++;
    while (c->p < c->end) {
        unsigned char ch = (unsigned char)*c->p++;
        uint32_t      cp;

        if (ch == '"')
            return true;
        if (ch < 0x20)
            return false;
        if (ch == '\\') {
            if (c->p >= c->end)
                return false;
            ch = (unsigned char)*c->p++;
            switch (ch) {
            case 'n':
                cp = '\n';
                break;
            case 't':
                cp = '\t';
                break;
            case 'r': case 'b': case 'f':
                cp = 1; // dropped from text; a key with it never matches
                break;
            case 'u':
                if (c->end - c->p < 4)
                    return false;
                cp = 0;
                for (int i = 0; i < 4; i++) {
                    int v = hex_val((unsigned char)c->p[i]);
                    if (v < 0)
                        return false;
                    cp = cp * 16 + (uint32_t)v;
                }
                c->p += 4;
                if (cp >= 0xD800 && cp < 0xDC00) {
                    // a high surrogate: take its low half along, and the
                    // pair as U+FFFD (neither target set has such characters)
                    if (c->end - c->p >= 6 && c->p[0] == '\\' && c->p[1] == 'u')
                        c->p += 6;
                    cp = 0xFFFD;
                }
                break;
            case '"': case '\\': case '/':
                cp = ch;
                break;
            default:
                return false;
            }
        } else if (ch < 0x80) {
            cp = ch;
        } else {
            cp = utf8_rest(ch, &c->p, c->end);
        }
        if (s != NULL)
            emit(s, cp);
    }
    return false;
}

// moves the cursor past one value
static bool skip(cur *c, int depth)
{
    ws(c);
    if (c->p >= c->end || depth > JSONQ_MAX_DEPTH)
        return false;
    if (*c->p == '"')
        return string(c, NULL);
    if (*c->p == '{' || *c->p == '[') {
        bool obj = *c->p == '{';
        char close = obj ? '}' : ']';

        c->p++;
        ws(c);
        if (c->p < c->end && *c->p == close) {
            c->p++;
            return true;
        }
        for (;;) {
            if (obj) {
                ws(c);
                if (c->p >= c->end || *c->p != '"' || !string(c, NULL))
                    return false;
                ws(c);
                if (c->p >= c->end || *c->p++ != ':')
                    return false;
            }
            if (!skip(c, depth + 1))
                return false;
            ws(c);
            if (c->p >= c->end)
                return false;
            if (*c->p == ',') {
                c->p++;
            } else if (*c->p == close) {
                c->p++;
                return true;
            } else {
                return false;
            }
        }
    }

    static const char *const words[] = { "true", "false", "null" };
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(words[i]);
        if ((size_t)(c->end - c->p) >= n && memcmp(c->p, words[i], n) == 0) {
            c->p += n;
            return true;
        }
    }

    // -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
    const char *p = c->p, *end = c->end, *d;
    if (p < end && *p == '-')
        p++;
    if (p < end && *p == '0') {
        p++;
    } else {
        for (d = p; p < end && *p >= '0' && *p <= '9'; p++) {
        }
        if (p == d)
            return false;
    }
    if (p < end && *p == '.') {
        for (d = ++p; p < end && *p >= '0' && *p <= '9'; p++) {
        }
        if (p == d)
            return false;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-'))
            p++;
        for (d = p; p < end && *p >= '0' && *p <= '9'; p++) {
        }
        if (p == d)
            return false;
    }
    c->p = p;
    return true;
}

// Steps into member `key` of the object at the cursor.
static jsonq_err member(cur *c, const char *key, text_mode key_mode)
{
    const char *loose = NULL;
    char        name[KEY_MAX];

    c->p++;
    ws(c);
    if (c->p < c->end && *c->p == '}')
        return JSONQ_NOT_FOUND;
    for (;;) {
        sink s = { .buf = name, .size = sizeof(name) - 1, .mode = key_mode };

        ws(c);
        if (c->p >= c->end || *c->p != '"' || !string(c, &s))
            return JSONQ_BAD_JSON;
        name[s.len] = 0;
        ws(c);
        if (c->p >= c->end || *c->p++ != ':')
            return JSONQ_BAD_JSON;
        ws(c);
        if (!s.full) {
            if (strcmp(name, key) == 0)
                return JSONQ_OK;
            if (loose == NULL && strcasecmp(name, key) == 0)
                loose = c->p;
        }
        if (!skip(c, 1))
            return JSONQ_BAD_JSON;
        ws(c);
        if (c->p >= c->end)
            return JSONQ_BAD_JSON;
        if (*c->p == ',') {
            c->p++;
        } else if (*c->p == '}') {
            break;
        } else {
            return JSONQ_BAD_JSON;
        }
    }
    if (loose == NULL)
        return JSONQ_NOT_FOUND;
    c->p = loose;
    return JSONQ_OK;
}

// Steps into element `want` of the array at the cursor, or counts the
// elements of the array or object there if `count` is not NULL.
static jsonq_err element(cur *c, size_t want, size_t *count)
{
    bool   obj = *c->p == '{';
    char   close = obj ? '}' : ']';
    size_t n = 0;

    c->p++;
    ws(c);
    if (c->p < c->end && *c->p == close) {
        if (count != NULL)
            *count = 0;
        return count != NULL ? JSONQ_OK : JSONQ_NOT_FOUND;
    }
    for (;;) {
        if (obj) {
            ws(c);
            if (c->p >= c->end || *c->p != '"' || !string(c, NULL))
                return JSONQ_BAD_JSON;
            ws(c);
            if (c->p >= c->end || *c->p++ != ':')
                return JSONQ_BAD_JSON;
        }
        ws(c);
        if (count == NULL && n == want)
            return JSONQ_OK;
        if (!skip(c, 1))
            return JSONQ_BAD_JSON;
        n++;
        ws(c);
        if (c->p >= c->end)
            return JSONQ_BAD_JSON;
        if (*c->p == ',') {
            c->p++;
        } else if (*c->p == close) {
            break;
        } else {
            return JSONQ_BAD_JSON;
        }
    }
    if (count == NULL)
        return JSONQ_NOT_FOUND;
    *count = n;
    return JSONQ_OK;
}

jsonq_err jsonq_select(const char *doc, size_t len, const char *path, bool petscii, char *out, size_t out_size,
    size_t *out_len)
{
    cur  c = { doc, doc + len };
    sink s = { .buf = out, .size = out_size, .mode = petscii ? TEXT_PETSCII : TEXT_ISO };

    *out_len = 0;
    // a byte order mark
    if (len >= 3 && memcmp(doc, "\xEF\xBB\xBF", 3) == 0)
        c.p += 3;

    // The whole document is checked first: what is picked out of it below
    // is then known to come from JSON, wherever in it the path leads.
    {
        cur all = c;
        if (!skip(&all, 0))
            return JSONQ_BAD_JSON;
        ws(&all);
        if (all.p != all.end)
            return JSONQ_BAD_JSON;
    }

    while (*path != 0) {
        char      key[KEY_MAX];
        size_t    n = 0;
        bool      bracket = *path == '[';
        jsonq_err res;

        if (bracket)
            path++;
        while (*path != 0 && (bracket ? *path != ']' : (*path != '.' && *path != '['))) {
            unsigned char ch = (unsigned char)*path++;
            if (petscii) {
                if (ch >= 0xC1 && ch <= 0xDA)
                    ch -= 0x80;
                else if (ch >= 'A' && ch <= 'Z')
                    ch += 0x20;
                else if (ch == 0xA4 || ch == 0xDD)
                    ch = '_'; // the underscore key sends $DD
            }
            if (n + 1 >= sizeof(key))
                return JSONQ_BAD_PATH;
            key[n++] = (char)ch;
        }
        key[n] = 0;
        if (bracket) {
            if (*path != ']')
                return JSONQ_BAD_PATH;
            path++;
        }
        if (n == 0)
            return JSONQ_BAD_PATH;
        if (*path == '.') {
            path++;
            if (*path == 0)
                return JSONQ_BAD_PATH;
        }

        ws(&c);
        if (c.p >= c.end)
            return JSONQ_BAD_JSON;
        if (strcmp(key, "#") == 0 && *path == 0 && (*c.p == '{' || *c.p == '[')) {
            size_t count = 0;
            char   num[16];

            res = element(&c, 0, &count);
            if (res != JSONQ_OK)
                return res;
            snprintf(num, sizeof(num), "%u\r", (unsigned)count);
            for (const char *q = num; *q != 0; q++)
                put(&s, *q);
            *out_len = s.len;
            return s.full ? JSONQ_NO_ROOM : JSONQ_OK;
        }
        if (*c.p == '{') {
            res = member(&c, key, petscii ? TEXT_KEY : TEXT_KEY_ISO);
        } else if (*c.p == '[') {
            size_t idx = 0;
            for (size_t i = 0; i < n; i++) {
                if (key[i] < '0' || key[i] > '9' || idx > 100000000u)
                    return JSONQ_NOT_FOUND;
                idx = idx * 10 + (size_t)(key[i] - '0');
            }
            res = element(&c, idx, NULL);
        } else {
            // a number or a string has nothing inside
            res = JSONQ_NOT_FOUND;
        }
        if (res != JSONQ_OK)
            return res;
    }

    ws(&c);
    if (c.p >= c.end)
        return JSONQ_BAD_JSON;
    if (*c.p == '"') {
        if (!string(&c, &s))
            return JSONQ_BAD_JSON;
    } else {
        const char *start = c.p;
        if (!skip(&c, 0))
            return JSONQ_BAD_JSON;
        // as written, without the white space between tokens (a line break
        // there would end the result early); the strings inside keep their
        // quotes and escapes
        bool in_str = false, esc = false;
        for (const char *q = start; q < c.p;) {
            unsigned char ch = (unsigned char)*q++;
            if (ch >= 0x80) {
                emit(&s, utf8_rest(ch, &q, c.p));
                continue;
            }
            if (in_str) {
                if (esc)
                    esc = false;
                else if (ch == '\\')
                    esc = true;
                else if (ch == '"')
                    in_str = false;
            } else if (ch == '"') {
                in_str = true;
            } else if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                continue;
            }
            emit(&s, ch);
        }
    }
    put(&s, 0x0D);
    *out_len = s.len;
    return s.full ? JSONQ_NO_ROOM : JSONQ_OK;
}
