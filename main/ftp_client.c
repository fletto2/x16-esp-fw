// SPDX-License-Identifier: GPL-3.0-only
// FTP client for url_client.c: one control connection per login, kept between
// files; passive (EPSV, then PASV) data connections, IPv4 only.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <fcntl.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>

#include "config.h"
#include "defs.h"
#include "ftp_client.h"

// connect, and each wait for a reply or for data
#define FTPC_TIMEOUT_MS 8000
// wait for the server's last word on a transfer that was cut short
#define FTPC_ABORT_MS 2000
// decoded path; a command line is this plus 16 for the verb and CRLF
#define FTPC_PATH_MAX 512
// longest time spent dropping the start of a file on a server without REST
#define FTPC_SKIP_MS 20000

struct ftpc {
    int                     ctrl, data;
    struct sockaddr_storage peer;
    socklen_t               peer_len;
    // the reply that ends a RETR or a listing has not been read yet
    bool transfer;
    bool no_epsv, no_mlsd;
    // bytes of the transfer to drop first: the server has no REST
    size_t skip;
    // "user:pass@host:port" of this login, as in the URL
    char  *key;
    // control connection input; a reply line longer than this is cut, and
    // in_over marks the rest of it as to be dropped
    size_t in_len;
    bool   in_over;
    char   in[512];
    // last reply line, cut at 255 characters
    char line[256];
};

static void sock_timeout(int fd, int ms)
{
    struct timeval tv = { .tv_sec = ms / 1000, .tv_usec = (ms % 1000) * 1000 };

    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static int sock_connect(const struct sockaddr *addr, socklen_t addr_len)
{
    int            fd = socket(addr->sa_family, SOCK_STREAM, 0);
    struct timeval tv = { .tv_sec = FTPC_TIMEOUT_MS / 1000 };
    fd_set         wset;
    int            err = 0;
    socklen_t      err_len = sizeof(err);

    if (fd < 0)
        return -1;
    // connect() itself has no timeout
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    if (connect(fd, addr, addr_len) != 0) {
        if (errno != EINPROGRESS)
            goto fail;
        FD_ZERO(&wset);
        FD_SET(fd, &wset);
        if (select(fd + 1, NULL, &wset, NULL, &tv) <= 0)
            goto fail;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0)
            goto fail;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
    sock_timeout(fd, FTPC_TIMEOUT_MS);
    return fd;

fail:
    close(fd);
    return -1;
}

static void ctrl_drop(ftpc *s)
{
    if (s->data >= 0)
        close(s->data);
    if (s->ctrl >= 0)
        close(s->ctrl);
    s->data = s->ctrl = -1;
    s->transfer = false;
    s->in_len = 0;
    s->in_over = false;
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

// The code of the next reply, its last line in s->line. -1 on a timeout or
// a closed connection.
static int ctrl_reply(ftpc *s, int timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + timeout_ms * 1000LL;
    int     first = -1;

    if (s->ctrl < 0)
        return -1;
    for (;;) {
        char *nl = memchr(s->in, '\n', s->in_len);

        if (nl != NULL) {
            size_t n = (size_t)(nl - s->in);

            // the head of an overlong line is in s->line already
            if (!s->in_over) {
                size_t c = n < sizeof(s->line) - 1 ? n : sizeof(s->line) - 1;
                memcpy(s->line, s->in, c);
                while (c > 0 && s->line[c - 1] == '\r')
                    c--;
                s->line[c] = 0;
            }
            s->in_over = false;
            s->in_len -= n + 1;
            memmove(s->in, nl + 1, s->in_len);

            if (is_digit(s->line[0]) && is_digit(s->line[1]) && is_digit(s->line[2])) {
                int code = (s->line[0] - '0') * 100 + (s->line[1] - '0') * 10 + (s->line[2] - '0');
                // "123-" opens a reply of several lines that "123 " closes
                if (s->line[3] == '-') {
                    if (first < 0)
                        first = code;
                } else if ((s->line[3] == ' ' || s->line[3] == 0) && (first < 0 || first == code)) {
                    return code;
                }
            }
            continue;
        }
        if (s->in_len == sizeof(s->in)) {
            if (!s->in_over) {
                memcpy(s->line, s->in, sizeof(s->line) - 1);
                s->line[sizeof(s->line) - 1] = 0;
                s->in_over = true;
            }
            s->in_len = 0;
        }

        int64_t left = (deadline - esp_timer_get_time()) / 1000;
        if (left <= 0)
            return -1;
        sock_timeout(s->ctrl, (int)left);
        int n = recv(s->ctrl, s->in + s->in_len, sizeof(s->in) - s->in_len, 0);
        if (n <= 0)
            return -1;
        s->in_len += (size_t)n;
    }
}

// sends "VERB arg" and returns the code of the reply
static int ctrl_cmd(ftpc *s, const char *verb, const char *arg)
{
    char  *buf;
    int    len, sent = 0;
    uint8_t junk[64];

    if (s->ctrl < 0)
        return -1;
    // a late line from an earlier transfer would be taken for this reply
    for (int i = 0; recv(s->ctrl, junk, sizeof(junk), MSG_DONTWAIT) > 0; i++) {
        // a server that talks without being asked (over 2 KB pending)
        if (i >= 32) {
            ctrl_drop(s);
            return -1;
        }
    }
    s->in_len = 0;
    s->in_over = false;

    buf = heap_caps_malloc(FTPC_PATH_MAX + 16, MALLOC_CAP_SPIRAM);
    if (buf == NULL)
        return -1;
    len = snprintf(buf, FTPC_PATH_MAX + 16, arg != NULL ? "%s %s\r\n" : "%s\r\n", verb, arg);
    if (len >= FTPC_PATH_MAX + 16) {
        free(buf);
        return -1;
    }
    sock_timeout(s->ctrl, FTPC_TIMEOUT_MS);
    while (sent < len) {
        int n = send(s->ctrl, buf + sent, (size_t)(len - sent), 0);
        if (n <= 0) {
            free(buf);
            return -1;
        }
        sent += n;
    }
    free(buf);
    return ctrl_reply(s, FTPC_TIMEOUT_MS);
}

static int hex_val(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c |= 0x20;
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

// Copies [p, end) to `out` with %XX decoded. False if it does not fit or
// holds a control character: a line end in it would be a second command.
static bool decode(const char *p, const char *end, char *out, size_t out_size)
{
    size_t o = 0;

    while (p < end) {
        unsigned char c = (unsigned char)*p++;
        if (c == '%' && end - p >= 2 && hex_val((unsigned char)p[0]) >= 0 && hex_val((unsigned char)p[1]) >= 0) {
            c = (unsigned char)(hex_val((unsigned char)p[0]) * 16 + hex_val((unsigned char)p[1]));
            p += 2;
        }
        if (c < 0x20 || c == 0x7F || o + 1 >= out_size)
            return false;
        out[o++] = (char)c;
    }
    out[o] = 0;
    return true;
}

// Resolves and connects to the host in s->key and logs in, anonymously if
// the URL has no user. URLC_NOT_FOUND with `*status` if the login is refused.
static urlc_err login(ftpc *s, int *status)
{
    char            *key = s->key;
    char            *at = strrchr(key, '@');
    const char      *host = at != NULL ? at + 1 : key;
    char             user[64] = "anonymous", pass[64] = "calypso@", name[128], port[8] = "21";
    const char      *colon;
    struct addrinfo  hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo *ai = NULL;
    int              code;

    if (at != NULL) {
        const char *sep = memchr(key, ':', (size_t)(at - key));
        if (!decode(key, sep != NULL ? sep : at, user, sizeof(user)))
            return URLC_CONNECT;
        pass[0] = 0;
        if (sep != NULL && !decode(sep + 1, at, pass, sizeof(pass)))
            return URLC_CONNECT;
    }
    colon = strchr(host, ':');
    if (colon != NULL) {
        if (colon[1] == 0 || strlen(colon + 1) >= sizeof(port) || (size_t)(colon - host) >= sizeof(name))
            return URLC_CONNECT;
        strcpy(port, colon + 1);
        memcpy(name, host, (size_t)(colon - host));
        name[colon - host] = 0;
    } else {
        if (strlen(host) >= sizeof(name))
            return URLC_CONNECT;
        strcpy(name, host);
    }

    if (getaddrinfo(name, port, &hints, &ai) != 0 || ai == NULL)
        return URLC_CONNECT;
    memcpy(&s->peer, ai->ai_addr, ai->ai_addrlen);
    s->peer_len = ai->ai_addrlen;
    freeaddrinfo(ai);

    s->ctrl = sock_connect((struct sockaddr *)&s->peer, s->peer_len);
    if (s->ctrl < 0)
        return URLC_CONNECT;

    // 120 is "ready in a moment"; up to two of them before the 220
    for (int i = 0;; i++) {
        code = ctrl_reply(s, FTPC_TIMEOUT_MS);
        if (code < 100 || code >= 200 || i >= 2)
            break;
    }
    if (code != 220)
        return URLC_CONNECT;
    code = ctrl_cmd(s, "USER", user);
    if (code == 331)
        code = ctrl_cmd(s, "PASS", pass);
    if (code < 0)
        return URLC_IO;
    if (code != 230 && code != 202) {
        LOG(url, "ftp login refused: %s", s->line);
        *status = code;
        return URLC_NOT_FOUND;
    }
    // binary; SIZE is refused in text mode
    if (ctrl_cmd(s, "TYPE", "I") != 200)
        return URLC_IO;
    return URLC_OK;
}

// opens the passive data connection
static bool data_open(ftpc *s)
{
    struct sockaddr_in addr;
    unsigned           port = 0;
    int                code = -1;

    // The address to connect to is always the server's own: the one in a PASV
    // reply is often a private one behind NAT.
    memcpy(&addr, &s->peer, sizeof(addr));

    if (!s->no_epsv) {
        const char *p;
        code = ctrl_cmd(s, "EPSV", NULL);
        // "229 Entering Extended Passive Mode (|||6446|)"
        if (code == 229 && (p = strstr(s->line, "(|||")) != NULL)
            port = (unsigned)strtoul(p + 4, NULL, 10);
        else if (code >= 0)
            s->no_epsv = true;
    }
    if (port == 0 && s->ctrl >= 0 && (s->no_epsv || code >= 0)) {
        unsigned    v[6];
        const char *p;
        code = ctrl_cmd(s, "PASV", NULL);
        // "227 Entering Passive Mode (192,168,1,78,25,46)"
        if (code == 227 && s->line[3] == ' ') {
            for (p = s->line + 4; *p != 0; p++) {
                if (is_digit(*p) && sscanf(p, "%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6) {
                    if (v[4] < 256 && v[5] < 256)
                        port = v[4] * 256 + v[5];
                    break;
                }
            }
        }
    }
    if (port == 0 || port > 65535)
        return false;
    addr.sin_port = htons((uint16_t)port);
    s->data = sock_connect((struct sockaddr *)&addr, sizeof(addr));
    return s->data >= 0;
}

// The reply to RETR or a listing command. URLC_OK: the data is coming.
static urlc_err transfer_reply(ftpc *s, int code, int *status)
{
    if (code >= 100 && code < 200) {
        s->transfer = true;
        return URLC_OK;
    }
    close(s->data);
    s->data = -1;
    if (code >= 500) {
        *status = code;
        return URLC_NOT_FOUND;
    }
    return URLC_IO;
}

static urlc_err transfer(ftpc *s, const char *path, size_t pos, bool want_len, size_t *len, int *status)
{
    size_t plen = strlen(path);
    bool   is_dir = plen == 0 || path[plen - 1] == '/';
    int    code;

    if (is_dir) {
        *len = FTPC_LEN_UNKNOWN;
        code = ctrl_cmd(s, "CWD", plen == 0 ? "/" : path);
        if (code < 0)
            return URLC_IO;
        if (code != 250 && code != 200) {
            *status = code;
            return URLC_NOT_FOUND;
        }
        for (;;) {
            if (!data_open(s))
                return URLC_IO;
            code = ctrl_cmd(s, s->no_mlsd ? "LIST" : "MLSD", NULL);
            if (!s->no_mlsd && code >= 500) {
                // an old server: the listing for people has to do
                s->no_mlsd = true;
                close(s->data);
                s->data = -1;
                continue;
            }
            return transfer_reply(s, code, status);
        }
    }

    if (want_len) {
        *len = FTPC_LEN_UNKNOWN;
        code = ctrl_cmd(s, "SIZE", path);
        if (code < 0)
            return URLC_IO;
        if (code == 213 && s->line[3] == ' ' && is_digit(s->line[4])) {
            unsigned long long v = strtoull(s->line + 4, NULL, 10);
            // lengths go through int and a 32-bit size_t from here on
            if (v > 0x7FFFFFFF)
                return URLC_NO_MEM;
            *len = (size_t)v;
        } else if (code == 550) {
            *status = code;
            return URLC_NOT_FOUND;
        }
        // nothing to send: no transfer
        if (*len == 0)
            return URLC_OK;
    }
    if (!data_open(s))
        return URLC_IO;
    s->skip = 0;
    if (pos > 0) {
        char num[16];
        snprintf(num, sizeof(num), "%u", (unsigned)pos);
        code = ctrl_cmd(s, "REST", num);
        if (code < 0) {
            close(s->data);
            s->data = -1;
            return URLC_IO;
        }
        // no REST: the file comes from its start
        if (code != 350)
            s->skip = pos;
    }
    return transfer_reply(s, ctrl_cmd(s, "RETR", path), status);
}

urlc_err ftpc_start(ftpc **session, const char *url, size_t pos, bool want_len, size_t *len, int *status)
{
    const char *auth = url + 6; // after "ftp://"
    const char *slash = strchr(auth, '/');
    size_t      key_len = slash != NULL ? (size_t)(slash - auth) : strlen(auth);
    ftpc       *s = *session;
    char       *path;
    urlc_err    res = URLC_IO;

    *status = 0;
    path = heap_caps_malloc(FTPC_PATH_MAX, MALLOC_CAP_SPIRAM);
    if (path == NULL)
        return URLC_NO_MEM;
    if (slash == NULL)
        slash = "/";
    if (!decode(slash, slash + strcspn(slash, "?#"), path, FTPC_PATH_MAX)) {
        free(path);
        return URLC_CONNECT;
    }

    if (s != NULL) {
        ftpc_stop(s);
        if (s->ctrl < 0 || strlen(s->key) != key_len || memcmp(s->key, auth, key_len) != 0) {
            ftpc_close(s);
            s = NULL;
        }
    }

    for (int attempt = 0; attempt < 2; attempt++) {
        bool fresh = s == NULL;

        if (fresh) {
            s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_SPIRAM);
            if (s != NULL)
                s->key = heap_caps_malloc(key_len + 1, MALLOC_CAP_SPIRAM);
            if (s == NULL || s->key == NULL) {
                free(s);
                s = NULL;
                res = URLC_NO_MEM;
                break;
            }
            memcpy(s->key, auth, key_len);
            s->key[key_len] = 0;
            s->ctrl = s->data = -1;
            res = login(s, status);
        } else {
            res = URLC_OK;
        }
        if (res == URLC_OK)
            res = transfer(s, path, pos, want_len, len, status);
        if (res == URLC_OK || res == URLC_NOT_FOUND || res == URLC_NO_MEM)
            break;
        // a kept login that the server has closed meanwhile: once more with
        // a new one
        ftpc_close(s);
        s = NULL;
        if (fresh)
            break;
    }
    if (res != URLC_OK && res != URLC_NOT_FOUND && s != NULL) {
        ftpc_close(s);
        s = NULL;
    }
    if (res != URLC_OK)
        LOG(url, "ftp %s: err %d status %d", path, (int)res, *status);
    free(path);
    *session = s;
    return res;
}

int ftpc_read(ftpc *s, uint8_t *buf, size_t len)
{
    int n, code;

    if (s->data < 0)
        return s->transfer ? -1 : 0;
    if (s->skip > 0) {
        int64_t deadline = esp_timer_get_time() + FTPC_SKIP_MS * 1000LL;

        while (s->skip > 0) {
            n = recv(s->data, buf, s->skip < len ? s->skip : len, 0);
            if (n <= 0 || esp_timer_get_time() > deadline) {
                ctrl_drop(s);
                return -1;
            }
            s->skip -= (size_t)n;
        }
    }
    n = recv(s->data, buf, len, 0);
    if (n > 0)
        return n;
    close(s->data);
    s->data = -1;
    if (n < 0) {
        ctrl_drop(s);
        return -1;
    }
    // the end of the data is the end of the file only if the server says so
    s->transfer = false;
    code = ctrl_reply(s, FTPC_TIMEOUT_MS);
    if (code < 200 || code >= 300) {
        ctrl_drop(s);
        return -1;
    }
    return 0;
}

bool ftpc_active(const ftpc *s)
{
    return s->data >= 0;
}

void ftpc_stop(ftpc *s)
{
    if (s->data >= 0) {
        close(s->data);
        s->data = -1;
    }
    if (s->transfer) {
        // closing the data connection ends the transfer; the server reports
        // that (426, or 226 if it had just finished)
        s->transfer = false;
        if (ctrl_reply(s, FTPC_ABORT_MS) < 0)
            ctrl_drop(s);
    }
}

void ftpc_close(ftpc *s)
{
    if (s == NULL)
        return;
    if (s->ctrl >= 0 && !s->transfer && s->data < 0) {
        // no wait for the reply
        send(s->ctrl, "QUIT\r\n", 6, MSG_DONTWAIT);
    }
    ctrl_drop(s);
    free(s->key);
    free(s);
}
