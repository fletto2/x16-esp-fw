// SPDX-License-Identifier: GPL-3.0-only
// WebDAV server (RFC 4918, class 1 and 2) for the first mounted volume.
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include <time.h>

#include <esp_heap_caps.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_random.h>
// for the request's count of body bytes left: the server does not decode
// chunked request bodies, see body_open()
#include <esp_httpd_priv.h>

#include "cfs.h"
#include "config.h"
#include "defs.h"

#define VOL "auto"
// The FAT driver builds its paths in 128 bytes ("0:/" + path) and cuts what
// is longer: a longer path would name another file.
#define DAV_PATH_MAX 120
#define DAV_BUF_LEN  16384
// directories below each other that DELETE and COPY follow
#define DAV_DEPTH_MAX 12

#define ALLOW "OPTIONS,GET,HEAD,PUT,DELETE,MKCOL,COPY,MOVE,PROPFIND,PROPPATCH,LOCK,UNLOCK,PATCH"

// ---------------------------------------------------------------- names

// The card's names are code page 437 (the FAT driver's setting); the
// protocol is UTF-8. These are the characters of bytes 0x80-0xFF.
static const uint16_t CP437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC,
    0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2,
    0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310,
    0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C,
    0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
    0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580, 0x03B1, 0x00DF,
    0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2,
    0x25A0, 0x00A0
};

static int hex_val(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c |= 0x20;
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

// One UTF-8 character at `*p` as a card byte; '_' for one the card has no
// byte for. Moves `*p` past it.
static char utf8_to_card(const unsigned char **p)
{
    const unsigned char *s = *p;
    uint32_t             cp = s[0];
    int                  more = 0;

    if (cp < 0x80) {
        *p = s + 1;
        return (char)cp;
    }
    if ((cp & 0xE0) == 0xC0) {
        cp &= 0x1F;
        more = 1;
    } else if ((cp & 0xF0) == 0xE0) {
        cp &= 0x0F;
        more = 2;
    } else if ((cp & 0xF8) == 0xF0) {
        cp &= 0x07;
        more = 3;
    } else {
        *p = s + 1;
        return '_';
    }
    s++;
    for (; more > 0 && (*s & 0xC0) == 0x80; more--, s++)
        cp = (cp << 6) | (*s & 0x3F);
    *p = s;
    if (more != 0)
        return '_';
    for (int i = 0; i < 128; i++) {
        if (CP437[i] == cp)
            return (char)(0x80 + i);
    }
    return '_';
}

// The path on the card that a request URI or a Destination header names:
// scheme and host, query and fragment dropped, escapes decoded, UTF-8 to the
// card's code page, no '/' at the end (the root is "/"). False for a path
// that is too long or has ".", ".." or control characters in it.
static bool dav_path(const char *uri, char *out)
{
    const char *p = uri, *q;
    char        dec[DAV_PATH_MAX * 3 + 4];
    size_t      n = 0, o = 0, part = 0;

    // "http://host/path"
    if ((q = strstr(p, "://")) != NULL && (size_t)(q - p) < 8 && memchr(p, '/', (size_t)(q - p)) == NULL) {
        p = strchr(q + 3, '/');
        if (p == NULL)
            p = "/";
    }
    for (; *p != 0 && *p != '?' && *p != '#'; p++) {
        int c = (unsigned char)*p;
        if (c == '%') {
            int h = hex_val((unsigned char)p[1]), l = h >= 0 ? hex_val((unsigned char)p[2]) : -1;
            if (l < 0)
                return false;
            c = h * 16 + l;
            p += 2;
        }
        if (c < 0x20 || c == 0x7F || c == '\\' || n + 1 >= sizeof(dec))
            return false;
        dec[n++] = (char)c;
    }
    dec[n] = 0;

    out[o++] = '/';
    for (const unsigned char *s = (const unsigned char *)dec; *s != 0;) {
        if (*s == '/') {
            s++;
            continue;
        }
        // one part of the path
        if (o > 1)
            out[o++] = '/';
        part = o;
        while (*s != 0 && *s != '/') {
            if (o + 1 >= DAV_PATH_MAX)
                return false;
            out[o++] = utf8_to_card(&s);
        }
        if ((o - part == 1 && out[part] == '.') || (o - part == 2 && out[part] == '.' && out[part + 1] == '.'))
            return false;
    }
    out[o] = 0;
    return true;
}

// `path` with `name` below it; false if that is too long
static bool dav_join(char *out, const char *path, const char *name)
{
    size_t pl = strlen(path), nl = strlen(name);

    if (pl == 1)
        pl = 0;
    if (pl + 1 + nl >= DAV_PATH_MAX)
        return false;
    memcpy(out, path, pl);
    out[pl] = '/';
    memcpy(out + pl + 1, name, nl + 1);
    return true;
}

// the directory that holds `path`
static void dav_parent(char *out, const char *path)
{
    const char *slash = strrchr(path, '/');
    size_t      n = slash > path ? (size_t)(slash - path) : 1;

    memcpy(out, path, n);
    out[n] = 0;
}

// what a stat says about a path; the entry itself belongs to the driver
typedef struct {
    bool     exists, is_dir;
    uint32_t size;
    time_t   mtime;
} dav_info;

static dav_info dav_stat(const char *path)
{
    const cfs_dirent *d = NULL;
    dav_info          info = { 0 };

    if (cfs_stat(VOL, path, &d) == CFS_SUCCESS && d != NULL) {
        info.exists = true;
        info.is_dir = d->type == CFS_DIRENT_DIRECTORY;
        info.size = d->sz;
        info.mtime = d->mtime.tv_sec;
    }
    return info;
}

// ---------------------------------------------------------------- replies

static bool raw_send(httpd_req_t *req, const char *buf, size_t len)
{
    while (len > 0) {
        int n = httpd_send(req, buf, len);
        if (n <= 0)
            return false;
        buf += n;
        len -= (size_t)n;
    }
    return true;
}

// A complete reply with a body of known length (or none). `headers` is NULL
// or whole header lines, each ending in CR LF.
static esp_err_t dav_reply(httpd_req_t *req, const char *status, const char *headers, const char *body)
{
    char   head[512];
    size_t blen = body != NULL ? strlen(body) : 0;
    int    n = snprintf(head, sizeof(head), "HTTP/1.1 %s\r\n%sContent-Length: %u\r\n%s\r\n", status,
           headers != NULL ? headers : "", (unsigned)blen, blen > 0 ? "Content-Type: text/plain\r\n" : "");

    if (n < 0 || (size_t)n >= sizeof(head))
        return ESP_FAIL;
    if (!raw_send(req, head, (size_t)n) || (blen > 0 && !raw_send(req, body, blen)))
        return ESP_FAIL;
    return ESP_OK;
}

static esp_err_t dav_cfs_error(httpd_req_t *req, cfs_err err)
{
    switch (err) {
    case CFS_NOT_FOUND:
        return dav_reply(req, "404 Not Found", NULL, NULL);
    case CFS_ALREADY_EXISTS:
        return dav_reply(req, "405 Method Not Allowed", NULL, NULL);
    case CFS_NOT_MOUNTED:
    case CFS_GONE:
        return dav_reply(req, "503 Service Unavailable", NULL, "no volume mounted\n");
    case CFS_OUT_OF_RESOURCES:
        return dav_reply(req, "507 Insufficient Storage", NULL, NULL);
    default:
        return dav_reply(req, "500 Internal Server Error", NULL, NULL);
    }
}

// The path of the request; replies and returns false if it is not usable.
static bool dav_req_path(httpd_req_t *req, char *path)
{
    if (dav_path(req->uri, path))
        return true;
    dav_reply(req, "400 Bad Request", NULL, "bad or too long path\n");
    return false;
}

static void http_date(time_t t, char *out, size_t size)
{
    static const char *const MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const char *const DAYS[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    struct tm                tm;

    gmtime_r(&t, &tm);
    snprintf(out, size, "%s, %02d %s %04d %02d:%02d:%02d GMT", DAYS[tm.tm_wday % 7], tm.tm_mday, MONTHS[tm.tm_mon % 12],
        1900 + tm.tm_year, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

// A body sent in pieces (chunked) through one buffer: the server sends each
// piece handed to it as three writes to the socket.
typedef struct {
    httpd_req_t *req;
    size_t       len;
    bool         failed;
    char         buf[1400];
} dav_out;

static void out_flush(dav_out *o)
{
    if (o->len > 0 && !o->failed && httpd_resp_send_chunk(o->req, o->buf, (ssize_t)o->len) != ESP_OK)
        o->failed = true;
    o->len = 0;
}

static void out_put(dav_out *o, const char *s, size_t n)
{
    while (n > 0) {
        size_t c = MIN(n, sizeof(o->buf) - o->len);
        memcpy(o->buf + o->len, s, c);
        o->len += c;
        s += c;
        n -= c;
        if (o->len == sizeof(o->buf))
            out_flush(o);
    }
}

static void out_str(dav_out *o, const char *s)
{
    out_put(o, s, strlen(s));
}

static void out_fmt(dav_out *o, const char *fmt, ...)
{
    char    tmp[400];
    va_list ap;
    int     n;

    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0)
        out_put(o, tmp, MIN((size_t)n, sizeof(tmp) - 1));
}

// A card path as the path of a URL: UTF-8, all but the plain characters
// escaped (which also makes it safe inside XML and HTML).
static void out_href(dav_out *o, const char *path, bool is_dir)
{
    static const char hex[] = "0123456789ABCDEF";

    for (const unsigned char *s = (const unsigned char *)path; *s != 0; s++) {
        unsigned char utf[3];
        int           n = 1;

        if (*s < 0x80) {
            utf[0] = *s;
        } else {
            uint16_t cp = CP437[*s - 0x80];
            if (cp < 0x800) {
                utf[0] = (unsigned char)(0xC0 | (cp >> 6));
                utf[1] = (unsigned char)(0x80 | (cp & 0x3F));
                n = 2;
            } else {
                utf[0] = (unsigned char)(0xE0 | (cp >> 12));
                utf[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
                utf[2] = (unsigned char)(0x80 | (cp & 0x3F));
                n = 3;
            }
        }
        for (int i = 0; i < n; i++) {
            unsigned char c = utf[i];
            if (isalnum(c) || c == '/' || c == '-' || c == '.' || c == '_' || c == '~') {
                out_put(o, (const char *)&c, 1);
            } else {
                char esc[3] = { '%', hex[c >> 4], hex[c & 15] };
                out_put(o, esc, 3);
            }
        }
    }
    if (is_dir && path[strlen(path) - 1] != '/')
        out_str(o, "/");
}

// ---------------------------------------------------------------- request bodies

// The body of a request, with a length or chunked. The server knows no
// chunked request bodies: it reports length 0 and would take the chunks for
// the next request. macOS sends every upload that way.
typedef struct {
    httpd_req_t *req;
    bool         chunked, done, bad;
    size_t       left; // of the body, or of the current chunk
} dav_body;

static int body_recv(dav_body *b, char *buf, size_t len)
{
    struct httpd_req_aux *ra = b->req->aux;
    int                   n, tries = 0;

    // httpd_req_recv() reads no more than the server's count of body bytes
    // left, which is 0 for a chunked body: set it for each read
    if (b->chunked)
        ra->remaining_len = len;
    // a timeout is one quiet recv_wait_timeout (10 s), not the end: up to 6
    while ((n = httpd_req_recv(b->req, buf, len)) == HTTPD_SOCK_ERR_TIMEOUT && ++tries < 6) {
        if (b->chunked)
            ra->remaining_len = len;
    }
    if (b->chunked)
        ra->remaining_len = 0;
    return n;
}

// one line of the chunk framing, without its CR LF
static bool body_line(dav_body *b, char *line, size_t size)
{
    size_t n = 0;
    char   c;

    for (;;) {
        if (body_recv(b, &c, 1) != 1)
            return false;
        if (c == '\n')
            break;
        if (c != '\r' && n + 1 < size)
            line[n++] = c;
    }
    line[n] = 0;
    return true;
}

// The size of the first chunk. The server's parser reads on until the body
// starts, so that line is gone from the connection; it is still in the
// buffer that holds the headers, after them. There the line ends are
// zeroed: two zeros between headers, four after the last.
static bool body_first_chunk(dav_body *b)
{
    struct httpd_req_aux *ra = b->req->aux;
    const char           *p = ra->scratch, *end = p + ra->scratch_cur_size;
    size_t                n = 0;
    int                   h;

    while (p + 3 < end && (p[0] != 0 || p[1] != 0 || p[2] != 0))
        p++;
    while (p < end && *p == 0)
        p++;
    if (p >= end || hex_val((unsigned char)*p) < 0)
        return false;
    for (; p < end && (h = hex_val((unsigned char)*p)) >= 0; p++) {
        if (n > (SIZE_MAX >> 4))
            return false;
        n = n * 16 + (size_t)h;
    }
    if (p >= end || (*p != '\r' && *p != '\n' && *p != ';' && *p != ' '))
        return false;
    // "0", no body at all: then the server has put everything after the
    // headers back, and body_read() finds that line itself
    b->left = n;
    return true;
}

// Starts on the body of `req`. `go_on`: answer "Expect: 100-continue", for
// a client that waits for it before it sends the body.
static void body_open(dav_body *b, httpd_req_t *req, bool go_on)
{
    char te[32];

    *b = (dav_body) { .req = req, .left = req->content_len };
    if (httpd_req_get_hdr_value_str(req, "Transfer-Encoding", te, sizeof(te)) == ESP_OK && strcasestr(te, "chunked") != NULL) {
        b->chunked = true;
        b->left = 0;
        if (!body_first_chunk(b))
            b->bad = true;
    } else if (b->left == 0) {
        b->done = true;
    } else if (go_on && httpd_req_get_hdr_value_str(req, "Expect", te, sizeof(te)) == ESP_OK
        && strcasestr(te, "100-continue") != NULL) {
        raw_send(req, "HTTP/1.1 100 Continue\r\n\r\n", 25);
    }
}

// Up to `len` bytes of the body; 0 at its end, -1 on an error.
static int body_read(dav_body *b, char *buf, size_t len)
{
    char line[64];
    int  n;

    if (b->bad)
        return -1;
    if (b->done)
        return 0;
    if (b->chunked && b->left == 0) {
        if (!body_line(b, line, sizeof(line)) || hex_val((unsigned char)line[0]) < 0) {
            b->bad = true;
            return -1;
        }
        b->left = strtoul(line, NULL, 16);
        if (b->left == 0) {
            // trailers, up to the empty line
            do {
                if (!body_line(b, line, sizeof(line))) {
                    b->bad = true;
                    return -1;
                }
            } while (line[0] != 0);
            b->done = true;
            return 0;
        }
    }
    n = body_recv(b, buf, MIN(len, b->left));
    if (n <= 0) {
        b->bad = true;
        return -1;
    }
    b->left -= (size_t)n;
    if (b->left == 0) {
        if (!b->chunked)
            b->done = true;
        else if (!body_line(b, line, sizeof(line)))
            b->bad = true;
    }
    return n;
}

// Reads away what is left of the body, so that the reply gets through and
// the connection can serve the next request. (What has a length the server
// drops itself, after the handler.)
static esp_err_t body_drain(dav_body *b)
{
    char skip[256];

    if (!b->chunked)
        return b->bad ? ESP_FAIL : ESP_OK;
    while (body_read(b, skip, sizeof(skip)) > 0) { }
    return b->bad ? ESP_FAIL : ESP_OK;
}

static esp_err_t dav_reply(httpd_req_t *req, const char *status, const char *headers, const char *body);

// An error reply to a request whose body has not been read
static esp_err_t dav_refuse(httpd_req_t *req, const char *status, const char *text)
{
    dav_body  b;
    esp_err_t sent;

    body_open(&b, req, false);
    sent = dav_reply(req, status, NULL, text);
    return body_drain(&b) == ESP_OK ? sent : ESP_FAIL;
}

// ---------------------------------------------------------------- tree operations

static cfs_err dav_delete_tree(const char *path, int depth)
{
    dav_info info = dav_stat(path);
    char    *child;
    cfs_err  res = CFS_SUCCESS;

    if (!info.exists)
        return CFS_NOT_FOUND;
    if (!info.is_dir)
        return cfs_delete(VOL, path);
    if (depth >= DAV_DEPTH_MAX)
        return CFS_FAIL;
    child = heap_caps_malloc(DAV_PATH_MAX, MALLOC_CAP_SPIRAM);
    if (child == NULL)
        return CFS_OUT_OF_RESOURCES;
    // The directory is opened again for each entry: it changes under the
    // listing while its entries go.
    for (;;) {
        const cfs_dirent *d = NULL;
        cfs_fd            dir;
        bool              ok = false;

        res = cfs_opendir(VOL, path, &dir);
        if (res != CFS_SUCCESS)
            break;
        cfs_dir_next(dir, &d);
        if (d != NULL)
            ok = dav_join(child, path, d->name);
        cfs_close(dir);
        if (d == NULL)
            break;
        res = ok ? dav_delete_tree(child, depth + 1) : CFS_FAIL;
        if (res != CFS_SUCCESS)
            break;
    }
    free(child);
    if (res == CFS_SUCCESS)
        res = cfs_delete(VOL, path);
    return res;
}

static cfs_err dav_copy_file(const char *from, const char *to)
{
    uint8_t *buf = heap_caps_malloc(DAV_BUF_LEN, MALLOC_CAP_SPIRAM);
    cfs_fd   in, out;
    cfs_err  res;

    if (buf == NULL)
        return CFS_OUT_OF_RESOURCES;
    res = cfs_open(VOL, from, CFS_OPEN_READ, NULL, &in);
    if (res != CFS_SUCCESS) {
        free(buf);
        return res;
    }
    res = cfs_open(VOL, to, CFS_OPEN_WRITE | CFS_OPEN_OVERWRITE, NULL, &out);
    if (res == CFS_SUCCESS) {
        for (;;) {
            size_t n = 0;
            res = cfs_read(in, buf, DAV_BUF_LEN, &n);
            if (res != CFS_SUCCESS || n == 0)
                break;
            res = cfs_write(out, buf, n);
            if (res != CFS_SUCCESS)
                break;
        }
        if (cfs_close(out) != CFS_SUCCESS && res == CFS_SUCCESS)
            res = CFS_IO_ERROR;
        // no half copies
        if (res != CFS_SUCCESS)
            cfs_delete(VOL, to);
    }
    cfs_close(in);
    free(buf);
    return res;
}

static cfs_err dav_copy_tree(const char *from, const char *to, bool deep, int depth)
{
    dav_info info = dav_stat(from);
    char    *names, *a, *b;
    cfs_fd   dir;
    cfs_err  res;

    if (!info.exists)
        return CFS_NOT_FOUND;
    if (!info.is_dir)
        return dav_copy_file(from, to);
    if (depth >= DAV_DEPTH_MAX)
        return CFS_FAIL;
    res = cfs_mkdir(VOL, to);
    if (res != CFS_SUCCESS || !deep)
        return res;
    names = heap_caps_malloc(2 * DAV_PATH_MAX, MALLOC_CAP_SPIRAM);
    if (names == NULL)
        return CFS_OUT_OF_RESOURCES;
    a = names;
    b = names + DAV_PATH_MAX;
    res = cfs_opendir(VOL, from, &dir);
    if (res == CFS_SUCCESS) {
        const cfs_dirent *d;
        while (res == CFS_SUCCESS && (cfs_dir_next(dir, &d), d != NULL)) {
            if (!dav_join(a, from, d->name) || !dav_join(b, to, d->name))
                res = CFS_FAIL;
            else
                res = dav_copy_tree(a, b, true, depth + 1);
        }
        cfs_close(dir);
    }
    free(names);
    return res;
}

// ---------------------------------------------------------------- GET, HEAD

// "bytes=A-B", "bytes=A-", "bytes=-N" of a file of `size` bytes. False: no
// (usable) range, send the whole file.
static bool dav_range(const char *range, uint32_t size, uint32_t *start, uint32_t *end)
{
    char *p;

    if (strncmp(range, "bytes=", 6) != 0 || strchr(range, ',') != NULL)
        return false;
    range += 6;
    if (*range == '-') {
        unsigned long n = strtoul(range + 1, &p, 10);
        if (p == range + 1 || *p != 0 || n == 0)
            return false;
        *start = n >= size ? 0 : size - (uint32_t)n;
        *end = size - 1;
        return true;
    }
    if (!isdigit((unsigned char)*range))
        return false;
    *start = (uint32_t)strtoul(range, &p, 10);
    if (*p != '-')
        return false;
    p++;
    if (*p == 0) {
        *end = size - 1;
    } else {
        char *q;
        *end = (uint32_t)strtoul(p, &q, 10);
        if (*q != 0 || *end < *start)
            return false;
        if (*end >= size)
            *end = size - 1;
    }
    return true;
}

// the page a browser gets for a directory; the firmware's own URL
// directories read it too
static esp_err_t dav_index(httpd_req_t *req, const char *path)
{
    dav_out          *o = heap_caps_malloc(sizeof(*o), MALLOC_CAP_SPIRAM);
    const cfs_dirent *d;
    cfs_fd            dir;
    cfs_err           res;
    char              date[40];

    if (o == NULL)
        return dav_reply(req, "500 Internal Server Error", NULL, NULL);
    res = cfs_opendir(VOL, path, &dir);
    if (res != CFS_SUCCESS) {
        free(o);
        return dav_cfs_error(req, res);
    }
    *o = (dav_out) { .req = req };
    httpd_resp_set_type(req, "text/html;charset=utf-8");
    out_str(o, "<!DOCTYPE html><html><head><title>Index of ");
    out_href(o, path, true);
    out_str(o, "</title></head><body><h1>Index of ");
    out_href(o, path, true);
    out_str(o, "</h1><pre>");
    if (path[1] != 0)
        out_str(o, "<a href=\"../\">../</a>\n");
    while (cfs_dir_next(dir, &d), d != NULL) {
        bool      is_dir = d->type == CFS_DIRENT_DIRECTORY;
        struct tm tm;

        out_str(o, "<a href=\"");
        out_href(o, d->name, is_dir);
        out_str(o, "\">");
        out_href(o, d->name, is_dir);
        out_str(o, "</a>");
        gmtime_r(&d->mtime.tv_sec, &tm);
        strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &tm);
        if (is_dir)
            out_fmt(o, "  %s  -\n", date);
        else
            out_fmt(o, "  %s  %lu\n", date, (unsigned long)d->sz);
    }
    cfs_close(dir);
    out_str(o, "</pre></body></html>\n");
    out_flush(o);
    res = o->failed ? CFS_FAIL : CFS_SUCCESS;
    free(o);
    if (res != CFS_SUCCESS)
        return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t dav_get_head(httpd_req_t *req, bool head)
{
    char     path[DAV_PATH_MAX], range[64], date[40], hdr[320];
    dav_info info;
    uint32_t start = 0, end = 0, left;
    bool     partial = false;
    uint8_t *buf;
    cfs_fd   fd;
    cfs_err  res;
    int      n;

    if (!dav_req_path(req, path))
        return ESP_OK;
    LOG_IF(webdav, "%s \"%s\"", head ? "HEAD" : "GET", path);
    info = dav_stat(path);
    if (!info.exists)
        return dav_reply(req, "404 Not Found", NULL, NULL);
    if (info.is_dir) {
        if (head)
            return dav_reply(req, "200 OK", "Content-Type: text/html;charset=utf-8\r\n", NULL);
        return dav_index(req, path);
    }

    if (info.size > 0) {
        end = info.size - 1;
        if (httpd_req_get_hdr_value_str(req, "Range", range, sizeof(range)) == ESP_OK
            && dav_range(range, info.size, &start, &end)) {
            if (start >= info.size) {
                snprintf(hdr, sizeof(hdr), "Content-Range: bytes */%lu\r\n", (unsigned long)info.size);
                return dav_reply(req, "416 Range Not Satisfiable", hdr, NULL);
            }
            partial = true;
        }
    }
    left = info.size > 0 ? end - start + 1 : 0;

    http_date(info.mtime, date, sizeof(date));
    n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\nContent-Type: application/octet-stream\r\nContent-Length: %lu\r\nAccept-Ranges: bytes\r\n"
        "Last-Modified: %s\r\nETag: \"%lx-%lx\"\r\n",
        partial ? "206 Partial Content" : "200 OK", (unsigned long)left, date, (unsigned long)info.size,
        (unsigned long)info.mtime);
    if (partial)
        n += snprintf(hdr + n, sizeof(hdr) - (size_t)n, "Content-Range: bytes %lu-%lu/%lu\r\n", (unsigned long)start,
            (unsigned long)end, (unsigned long)info.size);
    n += snprintf(hdr + n, sizeof(hdr) - (size_t)n, "\r\n");

    if (head || left == 0)
        return raw_send(req, hdr, (size_t)n) ? ESP_OK : ESP_FAIL;

    // open before the header goes out: after it, an error can only be
    // shown by closing the connection
    res = cfs_open(VOL, path, CFS_OPEN_READ, NULL, &fd);
    if (res != CFS_SUCCESS)
        return dav_cfs_error(req, res);
    buf = heap_caps_malloc(DAV_BUF_LEN, MALLOC_CAP_SPIRAM);
    if (buf == NULL || (start != 0 && cfs_seek(fd, start) != CFS_SUCCESS)) {
        free(buf);
        cfs_close(fd);
        return dav_reply(req, "500 Internal Server Error", NULL, NULL);
    }
    if (!raw_send(req, hdr, (size_t)n))
        left = UINT32_MAX;
    while (left != 0 && left != UINT32_MAX) {
        size_t got = 0;
        if (cfs_read(fd, buf, MIN(left, DAV_BUF_LEN), &got) != CFS_SUCCESS || got == 0
            || !raw_send(req, (char *)buf, got))
            break;
        left -= (uint32_t)got;
    }
    free(buf);
    cfs_close(fd);
    // short: the client must not take what it got for the file
    return left == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t webdav_get(httpd_req_t *req)
{
    return dav_get_head(req, false);
}

static esp_err_t webdav_head(httpd_req_t *req)
{
    return dav_get_head(req, true);
}

// ---------------------------------------------------------------- OPTIONS, PROPFIND, PROPPATCH

static esp_err_t webdav_options(httpd_req_t *req)
{
    return dav_reply(req, "200 OK", "Allow: " ALLOW "\r\nDAV: 1,2\r\nMS-Author-Via: DAV\r\n", NULL);
}

static esp_err_t webdav_unimp(httpd_req_t *req)
{
    return dav_reply(req, "405 Method Not Allowed", "Allow: " ALLOW "\r\n", NULL);
}

static void prop_entry(dav_out *o, const char *path, bool is_dir, uint32_t size, time_t mtime, bool quota)
{
    char      date[40];
    struct tm tm;

    out_str(o, "<D:response><D:href>");
    out_href(o, path, is_dir);
    out_str(o, "</D:href><D:propstat><D:prop>");
    if (is_dir)
        out_str(o, "<D:resourcetype><D:collection/></D:resourcetype>");
    else
        out_fmt(o, "<D:resourcetype/><D:getcontentlength>%lu</D:getcontentlength>"
                   "<D:getcontenttype>application/octet-stream</D:getcontenttype>"
                   "<D:getetag>\"%lx-%lx\"</D:getetag>",
            (unsigned long)size, (unsigned long)size, (unsigned long)mtime);
    http_date(mtime, date, sizeof(date));
    out_fmt(o, "<D:getlastmodified>%s</D:getlastmodified>", date);
    gmtime_r(&mtime, &tm);
    strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%SZ", &tm);
    out_fmt(o, "<D:creationdate>%s</D:creationdate>", date);
    out_str(o, "<D:supportedlock><D:lockentry><D:lockscope><D:exclusive/></D:lockscope>"
               "<D:locktype><D:write/></D:locktype></D:lockentry></D:supportedlock>");
    if (quota) {
        uint64_t free_bytes, total_bytes;
        if (cfs_free_space(VOL, &free_bytes, &total_bytes) == CFS_SUCCESS)
            out_fmt(o, "<D:quota-available-bytes>%llu</D:quota-available-bytes>"
                       "<D:quota-used-bytes>%llu</D:quota-used-bytes>",
                (unsigned long long)free_bytes, (unsigned long long)(total_bytes - free_bytes));
    }
    out_str(o, "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>");
}

static esp_err_t webdav_propfind(httpd_req_t *req)
{
    char     path[DAV_PATH_MAX], depth[12] = "1";
    dav_info info;
    dav_out *o;
    bool     failed;

    if (!dav_req_path(req, path))
        return ESP_OK;
    info = dav_stat(path);
    if (!info.exists)
        return dav_reply(req, "404 Not Found", NULL, NULL);
    httpd_req_get_hdr_value_str(req, "Depth", depth, sizeof(depth));
    LOG_IF(webdav, "PROPFIND \"%s\" depth %s", path, depth);

    o = heap_caps_malloc(sizeof(*o) + DAV_PATH_MAX, MALLOC_CAP_SPIRAM);
    if (o == NULL)
        return dav_reply(req, "500 Internal Server Error", NULL, NULL);
    *o = (dav_out) { .req = req };
    httpd_resp_set_status(req, "207 Multi-Status");
    httpd_resp_set_type(req, "application/xml;charset=utf-8");
    out_str(o, "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\">");
    prop_entry(o, path, info.is_dir, info.size, info.mtime, info.is_dir);

    // "infinity" is answered like 1: the whole card in one reply would be
    // too big and too slow
    if (info.is_dir && depth[0] != '0') {
        char             *child = (char *)(o + 1);
        const cfs_dirent *d;
        cfs_fd            dir;

        if (cfs_opendir(VOL, path, &dir) == CFS_SUCCESS) {
            while (!o->failed && (cfs_dir_next(dir, &d), d != NULL)) {
                if (dav_join(child, path, d->name))
                    prop_entry(o, child, d->type == CFS_DIRENT_DIRECTORY, d->sz, d->mtime.tv_sec, false);
            }
            cfs_close(dir);
        }
    }
    out_str(o, "</D:multistatus>");
    out_flush(o);
    failed = o->failed;
    free(o);
    if (failed)
        return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

// Properties cannot be stored. Clients set file times this way after an
// upload and give up on the file if the answer is an error, so each request
// is answered as done.
static esp_err_t webdav_proppatch(httpd_req_t *req)
{
    char     path[DAV_PATH_MAX];
    dav_info info;
    dav_out *o;
    bool     failed;

    if (!dav_req_path(req, path))
        return ESP_OK;
    info = dav_stat(path);
    if (!info.exists)
        return dav_reply(req, "404 Not Found", NULL, NULL);
    o = heap_caps_malloc(sizeof(*o), MALLOC_CAP_SPIRAM);
    if (o == NULL)
        return dav_reply(req, "500 Internal Server Error", NULL, NULL);
    *o = (dav_out) { .req = req };
    httpd_resp_set_status(req, "207 Multi-Status");
    httpd_resp_set_type(req, "application/xml;charset=utf-8");
    out_str(o, "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\"><D:response><D:href>");
    out_href(o, path, info.is_dir);
    out_str(o, "</D:href><D:propstat><D:prop/><D:status>HTTP/1.1 200 OK</D:status></D:propstat>"
               "</D:response></D:multistatus>");
    out_flush(o);
    failed = o->failed;
    free(o);
    if (failed)
        return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

// ---------------------------------------------------------------- PUT, PATCH, DELETE, MKCOL

// Writes the request body to `fd`.
static cfs_err dav_store(httpd_req_t *req, cfs_fd fd, dav_body *body)
{
    cfs_err res = CFS_SUCCESS;
    char   *buf = heap_caps_malloc(DAV_BUF_LEN, MALLOC_CAP_SPIRAM);
    int     n;

    body_open(body, req, true);
    if (buf == NULL)
        return CFS_OUT_OF_RESOURCES;
    while ((n = body_read(body, buf, DAV_BUF_LEN)) > 0) {
        res = cfs_write(fd, (uint8_t *)buf, (size_t)n);
        if (res != CFS_SUCCESS)
            break;
    }
    if (n < 0 && res == CFS_SUCCESS)
        res = CFS_FAIL;
    free(buf);
    return res;
}

// the reply after a body was (or was not) stored
static esp_err_t dav_stored(httpd_req_t *req, dav_body *body, cfs_err res, bool created)
{
    esp_err_t sent;

    if (res == CFS_SUCCESS)
        return dav_reply(req, created ? "201 Created" : "204 No Content", NULL, NULL);
    // the client went away or sent a broken body
    if (body->bad)
        return ESP_FAIL;
    if (res == CFS_OUT_OF_RESOURCES || res == CFS_IO_ERROR)
        sent = dav_reply(req, "507 Insufficient Storage", NULL, "write failed (card full?)\n");
    else
        sent = dav_cfs_error(req, res);
    return body_drain(body) == ESP_OK ? sent : ESP_FAIL;
}

static esp_err_t webdav_put(httpd_req_t *req)
{
    char     path[DAV_PATH_MAX], parent[DAV_PATH_MAX];
    dav_info info, pinfo;
    cfs_fd   fd;
    cfs_err  res;
    dav_body body;

    if (!dav_req_path(req, path))
        return ESP_OK;
    LOG_IF(webdav, "PUT \"%s\" %u", path, (unsigned)req->content_len);
    info = dav_stat(path);
    dav_parent(parent, path);
    pinfo = dav_stat(parent);
    if (path[1] == 0 || info.is_dir)
        return dav_refuse(req, "405 Method Not Allowed", NULL);
    if (!pinfo.exists || !pinfo.is_dir)
        return dav_refuse(req, "409 Conflict", "no such directory\n");

    res = cfs_open(VOL, path, CFS_OPEN_WRITE | CFS_OPEN_OVERWRITE, NULL, &fd);
    if (res != CFS_SUCCESS)
        return dav_refuse(req, res == CFS_OUT_OF_RESOURCES ? "507 Insufficient Storage" : "403 Forbidden",
            "cannot create the file\n");
    res = dav_store(req, fd, &body);
    if (cfs_close(fd) != CFS_SUCCESS && res == CFS_SUCCESS)
        res = CFS_IO_ERROR;
    // a part of a file is worse than none
    if (res != CFS_SUCCESS)
        cfs_delete(VOL, path);
    return dav_stored(req, &body, res, !info.exists);
}

// Partial update (SabreDAV): "X-Update-Range: append" or "bytes=A-B"
static esp_err_t webdav_patch(httpd_req_t *req)
{
    char     path[DAV_PATH_MAX], range[48];
    dav_info info;
    uint32_t start = 0, end = 0;
    bool     append;
    dav_body body;
    cfs_fd   fd;
    cfs_err  res;

    if (!dav_req_path(req, path))
        return ESP_OK;
    LOG_IF(webdav, "PATCH \"%s\"", path);
    info = dav_stat(path);
    if (!info.exists || info.is_dir)
        return dav_refuse(req, info.exists ? "405 Method Not Allowed" : "404 Not Found", NULL);
    if (httpd_req_get_hdr_value_str(req, "X-Update-Range", range, sizeof(range)) != ESP_OK)
        return dav_refuse(req, "400 Bad Request", "X-Update-Range missing\n");
    append = strncmp(range, "append", 6) == 0;
    if (!append && (strncmp(range, "bytes=", 6) != 0 || !isdigit((unsigned char)range[6])
            || !dav_range(range, UINT32_MAX, &start, &end)))
        return dav_refuse(req, "400 Bad Request", "bad X-Update-Range\n");

    res = cfs_open(VOL, path, append ? (CFS_OPEN_WRITE | CFS_OPEN_APPEND) : CFS_OPEN_WRITE, NULL, &fd);
    if (res == CFS_SUCCESS && !append)
        res = cfs_seek(fd, start);
    if (res != CFS_SUCCESS)
        return dav_refuse(req, "500 Internal Server Error", NULL);
    res = dav_store(req, fd, &body);
    if (cfs_close(fd) != CFS_SUCCESS && res == CFS_SUCCESS)
        res = CFS_IO_ERROR;
    return dav_stored(req, &body, res, false);
}

static esp_err_t webdav_delete(httpd_req_t *req)
{
    char    path[DAV_PATH_MAX];
    cfs_err res;

    if (!dav_req_path(req, path))
        return ESP_OK;
    LOG_IF(webdav, "DELETE \"%s\"", path);
    if (path[1] == 0)
        return dav_reply(req, "403 Forbidden", NULL, NULL);
    res = dav_delete_tree(path, 0);
    if (res != CFS_SUCCESS)
        return dav_cfs_error(req, res);
    return dav_reply(req, "204 No Content", NULL, NULL);
}

static esp_err_t webdav_mkcol(httpd_req_t *req)
{
    char     path[DAV_PATH_MAX], parent[DAV_PATH_MAX];
    dav_info pinfo;
    cfs_err  res;

    if (!dav_req_path(req, path))
        return ESP_OK;
    LOG_IF(webdav, "MKCOL \"%s\"", path);
    if (req->content_len > 0)
        return dav_reply(req, "415 Unsupported Media Type", NULL, NULL);
    if (dav_stat(path).exists)
        return dav_reply(req, "405 Method Not Allowed", NULL, NULL);
    dav_parent(parent, path);
    pinfo = dav_stat(parent);
    if (!pinfo.exists || !pinfo.is_dir)
        return dav_reply(req, "409 Conflict", NULL, NULL);
    res = cfs_mkdir(VOL, path);
    if (res != CFS_SUCCESS)
        return dav_cfs_error(req, res);
    return dav_reply(req, "201 Created", NULL, NULL);
}

// ---------------------------------------------------------------- COPY, MOVE

static esp_err_t dav_copy_move(httpd_req_t *req, bool move)
{
    char     path[DAV_PATH_MAX], dest[DAV_PATH_MAX], parent[DAV_PATH_MAX], str[12];
    char    *hdr;
    dav_info info, dinfo, pinfo;
    bool     overwrite = true, deep = true;
    size_t   pl;
    cfs_err  res;

    if (!dav_req_path(req, path))
        return ESP_OK;
    // the header is a whole URL with every character of the name escaped
    hdr = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
    if (hdr == NULL)
        return dav_reply(req, "500 Internal Server Error", NULL, NULL);
    if (httpd_req_get_hdr_value_str(req, "Destination", hdr, 1024) != ESP_OK || !dav_path(hdr, dest)) {
        free(hdr);
        return dav_reply(req, "400 Bad Request", NULL, "bad Destination\n");
    }
    free(hdr);
    if (httpd_req_get_hdr_value_str(req, "Overwrite", str, sizeof(str)) == ESP_OK && (str[0] == 'F' || str[0] == 'f'))
        overwrite = false;
    if (httpd_req_get_hdr_value_str(req, "Depth", str, sizeof(str)) == ESP_OK && str[0] == '0')
        deep = false;
    LOG_IF(webdav, "%s \"%s\" -> \"%s\"", move ? "MOVE" : "COPY", path, dest);

    info = dav_stat(path);
    if (!info.exists)
        return dav_reply(req, "404 Not Found", NULL, NULL);
    // onto itself, the root, or a directory into itself
    pl = strlen(path);
    if (path[1] == 0 || dest[1] == 0 || strcasecmp(path, dest) == 0
        || (info.is_dir && strncasecmp(dest, path, pl) == 0 && dest[pl] == '/'))
        return dav_reply(req, "403 Forbidden", NULL, NULL);
    dav_parent(parent, dest);
    pinfo = dav_stat(parent);
    if (!pinfo.exists || !pinfo.is_dir)
        return dav_reply(req, "409 Conflict", NULL, NULL);
    dinfo = dav_stat(dest);
    if (dinfo.exists) {
        if (!overwrite)
            return dav_reply(req, "412 Precondition Failed", NULL, NULL);
        res = dav_delete_tree(dest, 0);
        if (res != CFS_SUCCESS)
            return dav_cfs_error(req, res);
    }

    res = move ? cfs_rename(VOL, path, dest) : dav_copy_tree(path, dest, deep, 0);
    if (res != CFS_SUCCESS)
        return dav_cfs_error(req, res);
    return dav_reply(req, dinfo.exists ? "204 No Content" : "201 Created", NULL, NULL);
}

static esp_err_t webdav_copy(httpd_req_t *req)
{
    return dav_copy_move(req, false);
}

static esp_err_t webdav_move(httpd_req_t *req)
{
    return dav_copy_move(req, true);
}

// ---------------------------------------------------------------- LOCK, UNLOCK

// Windows and macOS write only to a server that hands out locks. There is
// one user of this card at a time, so every lock is granted and none is
// kept: the token only has to look like one.
static esp_err_t webdav_lock(httpd_req_t *req)
{
    char     path[DAV_PATH_MAX], parent[DAV_PATH_MAX], token[64], tokhdr[96];
    dav_info info;
    dav_out *o;
    bool     created = false, failed;

    if (!dav_req_path(req, path))
        return ESP_OK;
    LOG_IF(webdav, "LOCK \"%s\"", path);
    info = dav_stat(path);
    if (!info.exists) {
        // a lock on a name that is free makes an empty file there
        dav_info pinfo;
        cfs_fd   fd;

        dav_parent(parent, path);
        pinfo = dav_stat(parent);
        if (!pinfo.exists || !pinfo.is_dir)
            return dav_reply(req, "409 Conflict", NULL, NULL);
        if (cfs_open(VOL, path, CFS_OPEN_WRITE | CFS_OPEN_OVERWRITE, NULL, &fd) != CFS_SUCCESS)
            return dav_reply(req, "500 Internal Server Error", NULL, NULL);
        cfs_close(fd);
        created = true;
    }

    // a refresh names its token in "If"; a new lock gets a new one
    if (httpd_req_get_hdr_value_str(req, "If", tokhdr, sizeof(tokhdr)) == ESP_OK && strstr(tokhdr, "opaquelocktoken:") != NULL) {
        const char *t = strstr(tokhdr, "opaquelocktoken:");
        size_t      n = strcspn(t, ">) ");
        snprintf(token, sizeof(token), "%.*s", (int)MIN(n, sizeof(token) - 1), t);
    } else {
        uint32_t r[4] = { esp_random(), esp_random(), esp_random(), esp_random() };
        snprintf(token, sizeof(token), "opaquelocktoken:%08lx-%04lx-4%03lx-a%03lx-%04lx%08lx", (unsigned long)r[0],
            (unsigned long)(r[1] >> 16), (unsigned long)(r[1] & 0xFFF), (unsigned long)(r[2] >> 20),
            (unsigned long)(r[2] & 0xFFFF), (unsigned long)r[3]);
    }

    o = heap_caps_malloc(sizeof(*o), MALLOC_CAP_SPIRAM);
    if (o == NULL)
        return dav_reply(req, "500 Internal Server Error", NULL, NULL);
    *o = (dav_out) { .req = req };
    snprintf(tokhdr, sizeof(tokhdr), "<%s>", token);
    httpd_resp_set_status(req, created ? "201 Created" : "200 OK");
    httpd_resp_set_type(req, "application/xml;charset=utf-8");
    httpd_resp_set_hdr(req, "Lock-Token", tokhdr);
    out_str(o, "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:prop xmlns:D=\"DAV:\"><D:lockdiscovery><D:activelock>"
               "<D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/></D:lockscope>"
               "<D:depth>infinity</D:depth><D:timeout>Second-3600</D:timeout><D:locktoken><D:href>");
    out_str(o, token);
    out_str(o, "</D:href></D:locktoken><D:lockroot><D:href>");
    out_href(o, path, info.is_dir);
    out_str(o, "</D:href></D:lockroot></D:activelock></D:lockdiscovery></D:prop>");
    out_flush(o);
    failed = o->failed;
    free(o);
    if (failed)
        return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t webdav_unlock(httpd_req_t *req)
{
    return dav_reply(req, "204 No Content", NULL, NULL);
}

// ---------------------------------------------------------------- server

static const struct {
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *r);
    bool body; // reads the request body itself
} HANDLERS[] = {
    { HTTP_GET, webdav_get, false },
    { HTTP_HEAD, webdav_head, false },
    { HTTP_OPTIONS, webdav_options, false },
    { HTTP_PROPFIND, webdav_propfind, false },
    { HTTP_PROPPATCH, webdav_proppatch, false },
    { HTTP_PUT, webdav_put, true },
    { HTTP_PATCH, webdav_patch, true },
    { HTTP_DELETE, webdav_delete, false },
    { HTTP_MKCOL, webdav_mkcol, false },
    { HTTP_COPY, webdav_copy, false },
    { HTTP_MOVE, webdav_move, false },
    { HTTP_LOCK, webdav_lock, false },
    { HTTP_UNLOCK, webdav_unlock, false },
    { HTTP_POST, webdav_unimp, false },
};

static esp_err_t webdav_entry(httpd_req_t *req)
{
    size_t   i = (size_t)(uintptr_t)req->user_ctx;
    dav_body b;

    if (!HANDLERS[i].body) {
        // The body of these requests (the properties asked for, the kind
        // of lock) changes nothing in the answer. With a length the server
        // drops it; chunked it has to be read here, or it would be taken
        // for the next request.
        body_open(&b, req, false);
        if (b.chunked && body_drain(&b) != ESP_OK)
            return ESP_FAIL;
    }
    return HANDLERS[i].handler(req);
}

void webdav_init()
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t server;
    httpd_uri_t    hdlr = { .uri = "*", .handler = webdav_entry };
    int            res;

    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 16;
    // a file manager keeps several connections: when all sockets are taken
    // the oldest goes. No SO_LINGER: with its time of 0 a close is a reset,
    // and the client loses a reply it has not read yet.
    config.lru_purge_enable = true;
    config.stack_size = 16384;
    // seconds; an upload to a slow card must not be cut off between two
    // pieces
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;

    res = httpd_start(&server, &config);
    if (res != ESP_OK) {
        LOG(webdav, "failed to start server: %s", esp_err_to_name(res));
        return;
    }
    for (size_t i = 0; i < sizeof(HANDLERS) / sizeof(HANDLERS[0]); i++) {
        hdlr.method = HANDLERS[i].method;
        hdlr.user_ctx = (void *)(uintptr_t)i;
        httpd_register_uri_handler(server, &hdlr);
    }
}
