// SPDX-License-Identifier: GPL-3.0-only
// URL files for DOS: open/read/seek/close on HTTP(S) and FTP, run one at a
// time on a worker task that exists only while a file is open.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "config.h"
#include "defs.h"
#include "ftp_client.h"
#include "http_client.h"
#include "url_client.h"

// longest one urlc_read may take; it returns what it has by then
#define URLC_READ_MS 12000
// least that such a read must bring
#define URLC_MIN_BYTES 1024
// a forward seek up to this far reads and drops the bytes; further away a new
// request with Range is cheaper
#define URLC_SKIP_MAX 65536u
// TLS handshakes need more stack than the DOS task has. lwIP asserts that its
// callers' stacks are in internal RAM, which is short on this board, so the
// worker task only exists while a URL file is open. Measured use: 2.6 KB
// for HTTP, 3.3 KB for a TLS handshake.
#define URLC_STACK 6144

struct urlc_file {
    // the request whose body is being read, for an HTTP file
    httpc *http;
    char  *url;
    size_t len;
    size_t pos;
    // whole body, when the server gave no length
    uint8_t *ram;
    // the login, for an FTP file
    ftpc *ftp;
};

typedef enum {
    OP_OPEN,
    OP_READ,
    OP_SEEK,
    OP_CLOSE,
    OP_QUIT
} urlc_op;

typedef struct {
    urlc_op     op;
    const char *url;
    urlc_file  *file;
    uint8_t    *buf;
    size_t      len;
    size_t      out;
    urlc_err    res;
} urlc_req;

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_done;
static TaskHandle_t      s_task;
static urlc_req         *s_cur;
static int               s_status;
static int               s_open_files;

static void conn_drop(urlc_file *f)
{
    httpc_close(f->http);
    f->http = NULL;
    if (f->ftp != NULL)
        ftpc_stop(f->ftp);
}

// a request is open and its body can be read
static bool conn_live(const urlc_file *f)
{
    return f->http != NULL || (f->ftp != NULL && ftpc_active(f->ftp));
}

// one read of the body: bytes, 0 at its end, -1 on an error
static int conn_recv(urlc_file *f, uint8_t *buf, size_t len)
{
    if (f->ftp != NULL)
        return ftpc_read(f->ftp, buf, len);
    return f->http != NULL ? httpc_read(f->http, buf, len) : -1;
}

// reads until `len` bytes, the end of the body, an error or the deadline
static int conn_read(urlc_file *f, uint8_t *buf, size_t len, int64_t deadline)
{
    size_t got = 0;

    while (got < len) {
        int n = conn_recv(f, buf + got, len - got);
        if (n < 0)
            return got > 0 ? (int)got : -1;
        if (n == 0)
            break;
        got += (size_t)n;
        if (esp_timer_get_time() > deadline)
            break;
    }
    return (int)got;
}

// reads and drops `cnt` bytes, 2 KB at a time, within one URLC_READ_MS
static urlc_err conn_skip(urlc_file *f, size_t cnt)
{
    uint8_t *tmp = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
    int64_t  deadline = esp_timer_get_time() + URLC_READ_MS * 1000LL;
    urlc_err res = URLC_OK;

    if (tmp == NULL)
        return URLC_NO_MEM;
    while (cnt > 0) {
        size_t want = cnt < 2048 ? cnt : 2048;
        int    n = conn_read(f, tmp, want, deadline);
        if (n != (int)want) {
            res = URLC_IO;
            break;
        }
        cnt -= want;
        if (cnt > 0 && esp_timer_get_time() > deadline) {
            res = URLC_IO;
            break;
        }
    }
    free(tmp);
    return res;
}

// body with no Content-Length: all of it goes to RAM, so the length is known
// before the first byte goes to the X16. The buffer starts at 16 KB and
// doubles up to URLC_RAM_MAX; the whole body gets 60 s.
static urlc_err conn_slurp(urlc_file *f)
{
    size_t   cap = 16384, len = 0;
    uint8_t *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    int64_t  deadline = esp_timer_get_time() + 60 * 1000000LL;

    if (buf == NULL)
        return URLC_NO_MEM;
    for (;;) {
        if (len == cap) {
            uint8_t *nb;
            // one byte over the limit, so a body of just the limit ends
            if (cap > URLC_RAM_MAX) {
                free(buf);
                return URLC_NO_MEM;
            }
            cap = cap * 2 > URLC_RAM_MAX ? URLC_RAM_MAX + 1 : cap * 2;
            nb = heap_caps_realloc(buf, cap, MALLOC_CAP_SPIRAM);
            if (nb == NULL) {
                free(buf);
                return URLC_NO_MEM;
            }
            buf = nb;
        }
        int n = conn_recv(f, buf + len, cap - len);
        if (n < 0 || esp_timer_get_time() > deadline) {
            free(buf);
            return URLC_IO;
        }
        if (n == 0)
            break;
        len += (size_t)n;
    }
    f->ram = buf;
    f->len = len;
    conn_drop(f);
    return URLC_OK;
}

// (re)connects and leaves the body positioned at `pos`
static urlc_err conn_open(urlc_file *f, size_t pos, bool first)
{
    size_t   len = 0;
    int      code = 0;
    urlc_err res;

    conn_drop(f);
    if (strncmp(f->url, "ftp://", 6) == 0) {
        res = ftpc_start(&f->ftp, f->url, pos, first, &len, &code);
        if (first)
            s_status = code;
        if (res != URLC_OK)
            return res;
        if (!first) {
            f->pos = pos;
            return URLC_OK;
        }
        // a listing, or a server without SIZE
        if (len == FTPC_LEN_UNKNOWN) {
            res = conn_slurp(f);
            if (res != URLC_OK)
                conn_drop(f);
            return res;
        }
        f->len = len;
        f->pos = 0;
        return URLC_OK;
    }

    res = httpc_start(&f->http, f->url, pos, &len, &code);
    if (first)
        s_status = code;
    if (res != URLC_OK)
        return res;

    if (first) {
        // chunked, or ended by the close of the connection
        if (len == HTTPC_LEN_UNKNOWN) {
            res = conn_slurp(f);
            if (res != URLC_OK)
                goto fail;
            return URLC_OK;
        }
        f->len = len;
        f->pos = 0;
        return URLC_OK;
    }

    if (code == 200) {
        // The server ignored Range and sends from the start. Without ranges
        // every seek backwards would be a new download, and reading an
        // archive seeks a lot: keep the whole file in RAM if it fits.
        if (f->len < URLC_RAM_MAX) {
            size_t want = f->len;
            res = conn_slurp(f);
            if (res == URLC_OK && f->len != want) {
                free(f->ram);
                f->ram = NULL;
                res = URLC_IO;
            }
            f->len = want;
            if (res != URLC_OK)
                goto fail;
            f->pos = pos;
            return URLC_OK;
        }
        res = conn_skip(f, pos);
        if (res != URLC_OK)
            goto fail;
    } else if (len != f->len - pos) {
        // 206 for a file that is no longer the one that was opened
        res = URLC_IO;
        goto fail;
    }
    f->pos = pos;
    return URLC_OK;

fail:
    conn_drop(f);
    return res;
}

static void do_open(urlc_req *r)
{
    urlc_file *f;

    s_status = 0;
    if (s_open_files >= URLC_MAX_FILES) {
        r->res = URLC_NO_MEM;
        return;
    }
    f = heap_caps_calloc(1, sizeof(*f), MALLOC_CAP_SPIRAM);
    if (f == NULL) {
        r->res = URLC_NO_MEM;
        return;
    }
    f->url = heap_caps_malloc(strlen(r->url) + 1, MALLOC_CAP_SPIRAM);
    if (f->url == NULL) {
        free(f);
        r->res = URLC_NO_MEM;
        return;
    }
    strcpy(f->url, r->url);

    r->res = conn_open(f, 0, true);
    if (r->res != URLC_OK) {
        ftpc_close(f->ftp);
        free(f->url);
        free(f);
        return;
    }
    s_open_files++;
    r->file = f;
    r->out = f->len;
}

static void do_read(urlc_req *r)
{
    urlc_file *f = r->file;

    r->out = 0;
    r->res = URLC_OK;
    for (int attempt = 0; attempt < 2; attempt++) {
        size_t left = f->pos < f->len ? f->len - f->pos : 0;
        size_t  want = r->len < left ? r->len : left;
        int64_t start;
        int     n;

        if (want == 0)
            return;
        // No connection (the first read after a seek to the end, an earlier
        // error): one new request from where we are. It may leave the file
        // in RAM, or at its end.
        if (f->ram == NULL && !conn_live(f)) {
            r->res = conn_open(f, f->pos, false);
            if (r->res != URLC_OK)
                return;
            attempt = 1;
        }
        if (f->ram != NULL) {
            memcpy(r->buf, f->ram + f->pos, want);
            f->pos += want;
            r->out = want;
            return;
        }
        if (!conn_live(f))
            break;
        start = esp_timer_get_time();
        n = conn_read(f, r->buf, want, start + URLC_READ_MS * 1000LL);
        // A server that sends a few bytes now and then would keep the X16
        // loading for hours with every single read in time: under
        // URLC_MIN_BYTES in a full URLC_READ_MS the connection counts as dead.
        if (n > 0 && (size_t)n < want && n < URLC_MIN_BYTES
            && esp_timer_get_time() - start >= URLC_READ_MS * 1000LL) {
            conn_drop(f);
            break;
        }
        if (n > 0) {
            f->pos += (size_t)n;
            r->out = (size_t)n;
            return;
        }
        // A server closes a connection that sat idle between two reads of
        // the X16: that gets one new request, anything after it is an error.
        conn_drop(f);
    }
    r->res = URLC_IO;
}

static void do_seek(urlc_req *r)
{
    urlc_file *f = r->file;
    size_t     pos = r->len > f->len ? f->len : r->len;

    r->res = URLC_OK;
    if (f->ram != NULL || pos == f->pos) {
        f->pos = pos;
        return;
    }
    if (conn_live(f) && pos > f->pos && pos - f->pos <= URLC_SKIP_MAX) {
        if (conn_skip(f, pos - f->pos) == URLC_OK) {
            f->pos = pos;
            return;
        }
    }
    if (pos == f->len) {
        conn_drop(f);
        f->pos = pos;
        return;
    }
    r->res = conn_open(f, pos, false);
}

static void do_close(urlc_req *r)
{
    urlc_file *f = r->file;

    conn_drop(f);
    ftpc_close(f->ftp);
    free(f->ram);
    free(f->url);
    free(f);
    s_open_files--;
    r->res = URLC_OK;
}

static void urlc_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        urlc_req *r = s_cur;

        switch (r->op) {
        case OP_OPEN:
            do_open(r);
            break;
        case OP_READ:
            do_read(r);
            break;
        case OP_SEEK:
            do_seek(r);
            break;
        case OP_CLOSE:
            do_close(r);
            break;
        case OP_QUIT:
            LOG_IF(dos1, "url task ends, %u bytes of stack unused", (unsigned)uxTaskGetStackHighWaterMark(NULL));
            // The caller deletes this task. Deleting itself would need a
            // helper task, so two stacks at once and an abort if there is no
            // RAM for it.
            xSemaphoreGive(s_done);
            vTaskSuspend(NULL);
            break;
        }
        xSemaphoreGive(s_done);
    }
}

// Takes s_lock and makes sure the worker runs. False (lock released) if it
// cannot be started.
static bool urlc_begin(void)
{
    static StaticSemaphore_t lock_buf;
    static portMUX_TYPE      mux = portMUX_INITIALIZER_UNLOCKED;
    bool                     ok;

    portENTER_CRITICAL(&mux);
    if (s_lock == NULL)
        s_lock = xSemaphoreCreateMutexStatic(&lock_buf);
    portEXIT_CRITICAL(&mux);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_task == NULL) {
        if (s_done == NULL)
            s_done = xSemaphoreCreateBinary();
        if (s_done != NULL
            // priority 2: below the DOS (Device) task, which waits for it
            && xTaskCreateWithCaps(urlc_task, "URL", URLC_STACK, NULL, 2, &s_task, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS)
            s_task = NULL;
    }
    ok = s_task != NULL;
    if (!ok)
        xSemaphoreGive(s_lock);
    return ok;
}

// Runs one request and releases s_lock. The worker ends every request by
// itself (all its waits are bounded), so this waits without a limit of its
// own. With no file left open the worker is told to end: that frees its stack.
static void urlc_run(urlc_req *r)
{
    s_cur = r;
    xTaskNotifyGive(s_task);
    xSemaphoreTake(s_done, portMAX_DELAY);

    if (s_open_files == 0) {
        urlc_req quit = { .op = OP_QUIT };
        s_cur = &quit;
        xTaskNotifyGive(s_task);
        xSemaphoreTake(s_done, portMAX_DELAY);
        // frees the stack before the next open can ask for a new one
        vTaskDeleteWithCaps(s_task);
        s_task = NULL;
    }
    xSemaphoreGive(s_lock);
}

// for files that are open: the worker exists
static void urlc_call(urlc_req *r)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    urlc_run(r);
}

urlc_err urlc_open(const char *url, urlc_file **file_out, size_t *len_out)
{
    urlc_req r = { .op = OP_OPEN, .url = url };

    *file_out = NULL;
    if (!urlc_begin()) {
        LOG(url, "no worker task; internal free %u, largest %u",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        return URLC_NO_MEM;
    }
    urlc_run(&r);
    if (r.res == URLC_OK) {
        *file_out = r.file;
        *len_out = r.out;
    }
    if (r.res != URLC_OK) {
        // from the host on: the part before it may hold a password
        const char *host = url + strcspn(url, "/?#");
        const char *at = NULL;
        for (const char *p = host[0] == '/' && host[1] == '/' ? host + 2 : host; *p != 0 && *p != '/' && *p != '?' && *p != '#'; p++) {
            if (*p == '@')
                at = p;
        }
        LOG(url, "open \"%s\" failed: %d, status %d; internal free %u, largest %u", at != NULL ? at + 1 : url, (int)r.res, s_status,
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    }
    return r.res;
}

urlc_err urlc_read(urlc_file *file, uint8_t *buf, size_t len, size_t *got)
{
    urlc_req r = { .op = OP_READ, .file = file, .buf = buf, .len = len };

    urlc_call(&r);
    *got = r.out;
    return r.res;
}

urlc_err urlc_seek(urlc_file *file, size_t pos)
{
    urlc_req r = { .op = OP_SEEK, .file = file, .len = pos };

    urlc_call(&r);
    return r.res;
}

void urlc_close(urlc_file *file)
{
    urlc_req r = { .op = OP_CLOSE, .file = file };

    urlc_call(&r);
}

int urlc_last_status(void)
{
    return s_status;
}

void urlc_set_last_status(int status)
{
    s_status = status;
}
