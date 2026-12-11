// SPDX-License-Identifier: GPL-3.0-only
// Minimal HTTP/1.1 GET client on esp-tls for url_client.c: redirects, Range,
// chunked bodies, Basic auth from the URL. Every wait has a deadline.
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_tls.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <mbedtls/base64.h>

#include "config.h"
#include "defs.h"
#include "http_client.h"

// connect, and each wait for data
#define HTTPC_TIMEOUT_MS 8000
// all of httpc_start: requests, headers, redirects. Connects run on their own
// HTTPC_CONNECT_MS, so one started just before this runs out can add that.
#define HTTPC_START_MS 30000
// connect and TLS handshake together
#define HTTPC_CONNECT_MS 15000
#define HTTPC_REDIRECTS 5
#define HTTPC_URL_MAX 1024
// longer header lines are cut, except Location, which fails the reply
#define HTTPC_LINE_MAX 1024
// all the header lines of one reply
#define HTTPC_HEADERS_MAX 32768
// the socket wakes this often so the deadlines are looked at
#define HTTPC_SLICE_MS 1000

enum { BODY_LENGTH, BODY_CHUNK_SIZE, BODY_CHUNK_DATA, BODY_CHUNK_END, BODY_TRAILER, BODY_CLOSE, BODY_DONE };

struct httpc {
    esp_tls_t *tls;
    int        body;
    // bytes left of the body, or of the chunk
    uint64_t left;
    size_t   in_pos, in_len;
    // receive buffer for header and chunk-size lines
    uint8_t  in[2048];
    char     line[HTTPC_LINE_MAX];
    char     url[HTTPC_URL_MAX];
    char     location[HTTPC_URL_MAX];
};

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void conn_end(httpc *h)
{
    if (h->tls != NULL) {
        esp_tls_conn_destroy(h->tls);
        h->tls = NULL;
    }
    h->in_pos = h->in_len = 0;
}

// One read from the connection: bytes, 0 if the server closed it, -1 on an
// error or when `deadline` has passed.
static int conn_recv(httpc *h, uint8_t *buf, size_t len, int64_t deadline)
{
    if (h->tls == NULL)
        return -1;
    for (;;) {
        int n;

        errno = 0;
        n = (int)esp_tls_conn_read(h->tls, buf, len);
        if (n >= 0)
            return n;
        // the socket's own timeout, or a TLS record that held no data
        if (n != ESP_TLS_ERR_SSL_WANT_READ && n != ESP_TLS_ERR_SSL_WANT_WRITE && errno != EAGAIN && errno != EWOULDBLOCK)
            return -1;
        if (now_ms() >= deadline)
            return -1;
    }
}

static bool conn_send(httpc *h, const char *buf, size_t len, int64_t deadline)
{
    size_t sent = 0;

    while (sent < len) {
        int n;

        errno = 0;
        n = (int)esp_tls_conn_write(h->tls, buf + sent, len - sent);
        if (n > 0) {
            sent += (size_t)n;
        } else if (n != ESP_TLS_ERR_SSL_WANT_READ && n != ESP_TLS_ERR_SSL_WANT_WRITE && errno != EAGAIN
            && errno != EWOULDBLOCK) {
            return false;
        }
        if (sent < len && now_ms() >= deadline)
            return false;
    }
    return true;
}

// Body or header bytes, from what is buffered first. As conn_recv.
static int take(httpc *h, uint8_t *buf, size_t len, int64_t deadline)
{
    if (h->in_pos < h->in_len) {
        size_t n = h->in_len - h->in_pos;
        if (n > len)
            n = len;
        memcpy(buf, h->in + h->in_pos, n);
        h->in_pos += n;
        return (int)n;
    }
    return conn_recv(h, buf, len, deadline);
}

// The next line into h->line, without its line end; a longer line is cut.
// Its length, or -1 on an error, a timeout or a closed connection. `*budget`
// counts down the bytes read.
static int get_line(httpc *h, int64_t deadline, size_t *budget)
{
    size_t len = 0;

    for (;;) {
        while (h->in_pos < h->in_len) {
            char c = (char)h->in[h->in_pos++];

            if (*budget == 0)
                return -1;
            (*budget)--;
            if (c == '\n') {
                if (len > 0 && h->line[len - 1] == '\r')
                    len--;
                h->line[len] = 0;
                return (int)len;
            }
            if (len + 1 < sizeof(h->line))
                h->line[len++] = c;
        }
        int n = conn_recv(h, h->in, sizeof(h->in), deadline);
        if (n <= 0)
            return -1;
        h->in_pos = 0;
        h->in_len = (size_t)n;
    }
}

static int hex_val(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c |= 0x20;
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

typedef struct {
    bool        https;
    const char *user, *host, *target;
    size_t      user_len, host_len;
    int         port;
} url_parts;

// Splits an http:// or https:// URL in place (pointers into `url`). False for
// another scheme, a bad port, or a host name over 253 characters (DNS limit).
static bool url_split(const char *url, url_parts *u)
{
    const char *auth, *end, *at = NULL, *colon = NULL;

    memset(u, 0, sizeof(*u));
    if (strncasecmp(url, "https://", 8) == 0) {
        u->https = true;
        auth = url + 8;
    } else if (strncasecmp(url, "http://", 7) == 0) {
        auth = url + 7;
    } else {
        return false;
    }
    end = auth + strcspn(auth, "/?#");
    for (const char *p = auth; p < end; p++) {
        if (*p == '@')
            at = p;
    }
    if (at != NULL) {
        u->user = auth;
        u->user_len = (size_t)(at - auth);
        auth = at + 1;
    }
    for (const char *p = auth; p < end; p++) {
        if (*p == ':')
            colon = p;
    }
    u->host = auth;
    u->host_len = (size_t)((colon != NULL ? colon : end) - auth);
    u->port = u->https ? 443 : 80;
    if (colon != NULL) {
        long port = 0;
        if (colon + 1 == end)
            return false;
        for (const char *p = colon + 1; p < end; p++) {
            if (*p < '0' || *p > '9' || port > 65535)
                return false;
            port = port * 10 + (*p - '0');
        }
        if (port == 0 || port > 65535)
            return false;
        u->port = (int)port;
    }
    u->target = end;
    return u->host_len > 0 && u->host_len < 254;
}

// "user:password" of the URL, %-decoded, as an Authorization header line.
// 128 bytes of credentials encode to 172 base64 characters, which with the
// header name and CRLF fit the caller's 200-byte buffer.
static bool auth_line(const url_parts *u, char *out, size_t out_size)
{
    unsigned char plain[128];
    size_t        n = 0, olen = 0;
    int           len;

    for (size_t i = 0; i < u->user_len; i++) {
        unsigned char c = (unsigned char)u->user[i];
        if (c == '%' && i + 2 < u->user_len + 0 && hex_val((unsigned char)u->user[i + 1]) >= 0
            && hex_val((unsigned char)u->user[i + 2]) >= 0) {
            c = (unsigned char)(hex_val((unsigned char)u->user[i + 1]) * 16 + hex_val((unsigned char)u->user[i + 2]));
            i += 2;
        }
        if (c < 0x20 || n >= sizeof(plain))
            return false;
        plain[n++] = c;
    }
    len = snprintf(out, out_size, "Authorization: Basic ");
    if (mbedtls_base64_encode((unsigned char *)out + len, out_size - (size_t)len - 3, &olen, plain, n) != 0)
        return false;
    memcpy(out + len + olen, "\r\n", 3);
    return true;
}

static urlc_err connect_to(httpc *h, const url_parts *u)
{
    esp_tls_cfg_t cfg = {
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = HTTPC_TIMEOUT_MS,
        .is_plain_tcp = !u->https,
        // TLS not blocking: a blocking handshake waits as long as the server
        // sends a byte now and then, with no way to stop it. Plain TCP stays
        // blocking (esp-tls would report it connected before it is); its
        // connect is one wait of `timeout_ms`.
        .non_block = u->https,
    };
    int64_t deadline = now_ms() + HTTPC_CONNECT_MS;
    int     r;
    struct timeval tv = { .tv_sec = HTTPC_SLICE_MS / 1000, .tv_usec = (HTTPC_SLICE_MS % 1000) * 1000 };
    int            fd = -1;

    conn_end(h);
    h->tls = esp_tls_init();
    if (h->tls == NULL)
        return URLC_NO_MEM;
    while ((r = esp_tls_conn_new_async(u->host, (int)u->host_len, u->port, &cfg, h->tls)) == 0) {
        if (now_ms() >= deadline) {
            r = -1;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
    }
    if (r != 1 || esp_tls_get_conn_sockfd(h->tls, &fd) != ESP_OK || fd < 0) {
        conn_end(h);
        return URLC_CONNECT;
    }
    // blocking, in short slices: the loops above look at their deadline
    // after each one
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return URLC_OK;
}

static bool send_request(httpc *h, const url_parts *u, size_t pos, int64_t deadline)
{
    // 512: the fixed header lines, the port, Range and the auth line
    size_t size = strlen(u->target) + u->host_len + 512;
    char  *req = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    char   auth[200] = "";
    size_t tlen = strcspn(u->target, "#");
    int    len;
    bool   ok;

    if (req == NULL)
        return false;
    if (u->user != NULL && !auth_line(u, auth, sizeof(auth))) {
        free(req);
        return false;
    }
    // "http://host?x=1" has no path
    len = snprintf(req, size, "GET %s%.*s HTTP/1.1\r\nHost: %.*s", u->target[0] == '/' ? "" : "/", (int)tlen, u->target,
        (int)u->host_len, u->host);
    if (u->port != (u->https ? 443 : 80))
        len += snprintf(req + len, size - (size_t)len, ":%d", u->port);
    // identity: a compressed body would make the length and Range meaningless
    len += snprintf(req + len, size - (size_t)len,
        "\r\nUser-Agent: Calypso\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n%s", auth);
    if (pos > 0)
        len += snprintf(req + len, size - (size_t)len, "Range: bytes=%u-\r\n", (unsigned)pos);
    len += snprintf(req + len, size - (size_t)len, "\r\n");
    ok = (size_t)len < size && conn_send(h, req, (size_t)len, deadline);
    free(req);
    return ok;
}

// Reads the status line and the headers. The status, or -1.
static int read_head(httpc *h, int64_t deadline, bool *has_len, uint64_t *clen, bool *chunked)
{
    size_t budget = HTTPC_HEADERS_MAX;
    int    status = 0;

    for (int interim = 0;; interim++) {
        int n = get_line(h, deadline, &budget);

        // "HTTP/1.1 200 OK"; anything else is not a web server
        if (n < 12 || strncmp(h->line, "HTTP/1.", 7) != 0 || h->line[8] != ' ')
            return -1;
        status = 0;
        for (int i = 9; i < 12; i++) {
            if (h->line[i] < '0' || h->line[i] > '9')
                return -1;
            status = status * 10 + (h->line[i] - '0');
        }
        *has_len = *chunked = false;
        *clen = 0;
        h->location[0] = 0;
        for (;;) {
            char *val;

            n = get_line(h, deadline, &budget);
            if (n < 0)
                return -1;
            if (n == 0)
                break;
            val = strchr(h->line, ':');
            if (val == NULL)
                continue;
            *val++ = 0;
            while (*val == ' ' || *val == '\t')
                val++;
            if (strcasecmp(h->line, "content-length") == 0) {
                uint64_t v = 0;
                if (*val == 0)
                    return -1;
                for (; *val != 0 && *val != ' '; val++) {
                    if (*val < '0' || *val > '9' || v > (UINT64_MAX - 9) / 10)
                        return -1;
                    v = v * 10 + (uint64_t)(*val - '0');
                }
                *has_len = true;
                *clen = v;
            } else if (strcasecmp(h->line, "transfer-encoding") == 0) {
                for (char *p = val; *p != 0; p++) {
                    if (strncasecmp(p, "chunked", 7) == 0)
                        *chunked = true;
                }
            } else if (strcasecmp(h->line, "location") == 0) {
                // a cut value would be another address
                if (n + 1 >= (int)sizeof(h->line) || strlen(val) >= sizeof(h->location))
                    return -1;
                strcpy(h->location, val);
            }
        }
        // "100 Continue" and the like come before the real reply; more than
        // three of them is not a server worth waiting for
        if (status < 100 || status >= 200)
            return status;
        if (interim >= 3)
            return -1;
    }
}

// Puts the address that h->location leads to, seen from h->url, in h->url.
static bool follow(httpc *h)
{
    const char *loc = h->location;
    char       *path, *cut;
    size_t      keep;

    if (loc[0] == 0)
        return false;
    if (strncasecmp(loc, "http://", 7) == 0 || strncasecmp(loc, "https://", 8) == 0) {
        keep = 0;
    } else {
        path = strstr(h->url, "://") + 3;
        if (loc[0] == '/' && loc[1] == '/') {
            keep = (size_t)(path - h->url) - 2;
        } else {
            path += strcspn(path, "/?#");
            if (loc[0] == '/') {
                keep = (size_t)(path - h->url);
            } else {
                // relative to the directory of this address
                path[strcspn(path, "?#")] = 0;
                cut = strrchr(path, '/');
                if (cut == NULL) {
                    if (strlen(h->url) + 1 >= sizeof(h->url))
                        return false;
                    strcat(h->url, "/");
                    keep = strlen(h->url);
                } else {
                    keep = (size_t)(cut - h->url) + 1;
                }
            }
        }
    }
    if (keep + strlen(loc) >= sizeof(h->url))
        return false;
    strcpy(h->url + keep, loc);
    return true;
}

urlc_err httpc_start(httpc **out, const char *url, size_t pos, size_t *len, int *status)
{
    httpc   *h = *out;
    int64_t  deadline;
    urlc_err res = URLC_IO;

    *status = 0;
    *len = HTTPC_LEN_UNKNOWN;
    if (strlen(url) >= HTTPC_URL_MAX)
        return URLC_CONNECT;
    if (h == NULL) {
        h = heap_caps_calloc(1, sizeof(*h), MALLOC_CAP_SPIRAM);
        if (h == NULL)
            return URLC_NO_MEM;
    }
    strcpy(h->url, url);
    h->body = BODY_DONE;
    deadline = now_ms() + HTTPC_START_MS;

    for (int hop = 0;; hop++) {
        url_parts u;
        bool      has_len = false, chunked = false;
        uint64_t  clen = 0;
        int       code;

        if (!url_split(h->url, &u)) {
            res = URLC_CONNECT;
            break;
        }
        res = connect_to(h, &u);
        if (res != URLC_OK)
            break;
        res = URLC_IO;
        if (!send_request(h, &u, pos, deadline))
            break;
        code = read_head(h, deadline, &has_len, &clen, &chunked);
        if (code < 0)
            break;
        *status = code;

        if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
            if (hop >= HTTPC_REDIRECTS || !follow(h) || now_ms() >= deadline)
                break;
            continue;
        }
        if (code >= 400 && code < 500) {
            res = URLC_NOT_FOUND;
            break;
        }
        if (code != 200 && code != 206)
            break;
        // a reply to another request than ours
        if (code == 206 && pos == 0)
            break;

        if (chunked) {
            h->body = BODY_CHUNK_SIZE;
        } else if (has_len) {
            // lengths go through int and a 32-bit size_t from here on
            if (clen > 0x7FFFFFFF) {
                res = URLC_NO_MEM;
                break;
            }
            h->body = BODY_LENGTH;
            h->left = clen;
            *len = (size_t)clen;
        } else {
            h->body = BODY_CLOSE;
        }
        *out = h;
        return URLC_OK;
    }

    conn_end(h);
    free(h);
    *out = NULL;
    return res;
}

int httpc_read(httpc *h, uint8_t *buf, size_t len)
{
    int64_t deadline = now_ms() + HTTPC_TIMEOUT_MS;
    // chunk-size, chunk-end and trailer lines one call may read
    size_t  budget = 4096;
    int     n;

    if (len == 0)
        return h->body == BODY_DONE ? 0 : -1;
    for (;;) {
        switch (h->body) {
        case BODY_DONE:
            return 0;

        case BODY_LENGTH:
        case BODY_CHUNK_DATA:
            if (h->left == 0) {
                h->body = h->body == BODY_LENGTH ? BODY_DONE : BODY_CHUNK_END;
                break;
            }
            n = take(h, buf, len < h->left ? len : (size_t)h->left, deadline);
            // the connection must not end before the body does
            if (n <= 0)
                goto fail;
            h->left -= (uint64_t)n;
            return n;

        case BODY_CLOSE:
            n = take(h, buf, len, deadline);
            if (n < 0)
                goto fail;
            if (n == 0) {
                h->body = BODY_DONE;
                conn_end(h);
            }
            return n;

        case BODY_CHUNK_SIZE: {
            uint64_t size = 0;
            int      digits = 0;

            if (get_line(h, deadline, &budget) < 0)
                goto fail;
            // "1a2b;extension"
            for (const char *p = h->line; hex_val((unsigned char)*p) >= 0; p++) {
                if (size > (UINT64_MAX >> 4))
                    goto fail;
                size = (size << 4) | (uint64_t)hex_val((unsigned char)*p);
                digits++;
            }
            if (digits == 0)
                goto fail;
            h->left = size;
            h->body = size == 0 ? BODY_TRAILER : BODY_CHUNK_DATA;
            break;
        }

        case BODY_CHUNK_END:
            if (get_line(h, deadline, &budget) != 0)
                goto fail;
            h->body = BODY_CHUNK_SIZE;
            break;

        case BODY_TRAILER:
            n = get_line(h, deadline, &budget);
            if (n < 0)
                goto fail;
            if (n == 0) {
                h->body = BODY_DONE;
                conn_end(h);
            }
            break;

        default:
            goto fail;
        }
    }

fail:
    conn_end(h);
    // stays an error on the next call
    h->body = -1;
    return -1;
}

void httpc_close(httpc *h)
{
    if (h == NULL)
        return;
    conn_end(h);
    free(h);
}
