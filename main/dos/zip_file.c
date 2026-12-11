// SPDX-License-Identifier: GPL-3.0-only
// ZIP and gzip archives as read-only files and directories of the DOS
// device, on the card or behind a URL. The format work is in zipr.c.
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>

#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_log.h>

#include "config.h"
#include "defs.h"
#include "url_name.h"
#include "zip_file.h"
#include "zipr.h"

// most bytes inflated per channel refill
#define ZIP_READ_SIZE 16384
// longest time for one seek
#define ZIP_SEEK_MS 30000

// where the archive's bytes come from
typedef struct {
    bool       is_url;
    cfs_fd     fd;
    urlc_file *conn;
    // a seek must be done by then (esp_timer time), 0 for no limit
    int64_t seek_deadline;
} zip_from;

typedef struct {
    dos_file     file;
    zip_from     from;
    zipr_src     src;
    zipr        *tab;
    zipr_stream *stream;
} dos_zip_file;

typedef struct {
    dos_dir    dir;
    zipr      *tab;
    unsigned   iter;
    cfs_dirent dent;
    char       name[ZIPR_NAME_MAX + 1];
    char       inner[];
} dos_zip_dir;

static bool from_read_at(void *ctx, uint32_t pos, uint8_t *buf, uint32_t len)
{
    zip_from *from = ctx;

    if (from->is_url) {
        if (urlc_seek(from->conn, pos) != URLC_OK)
            return false;
    } else if (cfs_seek(from->fd, pos) != CFS_SUCCESS) {
        return false;
    }
    // each read is bounded; a server that drips bytes is not: 60 s in all
    int64_t deadline = esp_timer_get_time() + 60 * 1000000LL;
    while (len > 0) {
        size_t got = 0;
        if (from->is_url) {
            if (urlc_read(from->conn, buf, len, &got) != URLC_OK || esp_timer_get_time() > deadline)
                return false;
        } else if (cfs_read(from->fd, buf, len, &got) != CFS_SUCCESS) {
            return false;
        }
        if (got == 0)
            return false;
        buf += got;
        len -= (uint32_t)got;
    }
    return true;
}

// A seek forward in a deflated file inflates all that lies before the place,
// and the length in an archive can claim 4 GB.
static bool from_expired(void *ctx)
{
    zip_from *from = ctx;

    return from->seek_deadline != 0 && esp_timer_get_time() > from->seek_deadline;
}

static void from_close(zip_from *from)
{
    if (from->is_url)
        urlc_close(from->conn);
    else
        cfs_close(from->fd);
}

static dos_status zip_status(zipr_err err)
{
    switch (err) {
    case ZIPR_OK:
        return DOS_OK;
    case ZIPR_NOT_FOUND:
        return DOS_ERR(FILE_NOT_FOUND);
    case ZIPR_BAD:
    case ZIPR_UNSUPPORTED:
        return DOS_ERR(FILE_TYPE_MISMATCH);
    default:
        return DOS_ERR(NOT_READY);
    }
}

// The name of the file inside NAME.GZ: the last part of `path` up to `clen`,
// without the ".gz".
static void gzip_inner_name(const char *path, size_t clen, char *out, size_t out_size)
{
    size_t start = clen;

    while (start > 0 && path[start - 1] != '/')
        start--;
    size_t n = clen - start - 3;
    if (n >= out_size)
        n = out_size - 1;
    memcpy(out, path + start, n);
    out[n] = 0;
}

static zipr_err table_open(const zipr_src *src, bool gzip, const char *path, size_t clen, zipr **tab)
{
    char name[ZIPR_NAME_MAX + 1];

    if (!gzip)
        return zipr_open_zip(src, tab);
    gzip_inner_name(path, clen, name, sizeof(name));
    return zipr_open_gzip(src, name, tab);
}

// The URL of an archive without its query and with its escapes decoded: the
// name of the file in a .gz comes from it. For the caller to free.
static char *url_plain_path(const char *url)
{
    size_t n = strcspn(url, "?#");
    char  *out = heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM);

    if (out != NULL) {
        memcpy(out, url, n);
        out[n] = 0;
        url_name_unescape(out);
    }
    return out;
}

// opens the archive file on the card; `path` up to `clen` names it.
// cpath has the size of the DOS path buffer (vdev pathbuf), so it always fits.
static dos_status card_from(const char *volume_id, const char *path, size_t clen, zip_from *from, zipr_src *src)
{
    char    cpath[256];
    size_t  len = 0;
    cfs_err res;

    if (clen >= sizeof(cpath))
        return DOS_ERR(FILE_NOT_FOUND);
    memcpy(cpath, path, clen);
    cpath[clen] = 0;

    res = cfs_open(volume_id, cpath, CFS_OPEN_READ, &len, &from->fd);
    if (res != CFS_SUCCESS)
        return dos_status_from_cfs(res);
    from->is_url = false;
    from->conn = NULL;
    *src = (zipr_src) { .read_at = from_read_at, .expired = from_expired, .ctx = from, .size = (uint32_t)len };
    return DOS_OK;
}

bool zip_card_container(const char *volume_id, const char *path, size_t *clen, bool *gzip)
{
    char              cpath[256];
    const cfs_dirent *dent;
    size_t            from = 0;

    for (;;) {
        *clen = zipr_container_next(path, from, gzip);
        if (*clen == 0 || *clen >= sizeof(cpath))
            return false;
        memcpy(cpath, path, *clen);
        cpath[*clen] = 0;
        if (cfs_stat(volume_id, cpath, &dent) != CFS_SUCCESS)
            return false;
        if (dent->type == CFS_DIRENT_FILE)
            return true;
        // a directory may be called X.ZIP too: an archive can be below it
        if (path[*clen] != '/')
            return false;
        from = *clen + 1;
    }
}

static dos_status zip_close(dos_file *file)
{
    dos_zip_file *f = (dos_zip_file *)file;

    zipr_stream_close(f->stream);
    zipr_free(f->tab);
    from_close(&f->from);
    free(f);
    return DOS_OK;
}

static dos_status zip_read(dos_file *file, dos_channel *chan)
{
    dos_zip_file *f = (dos_zip_file *)file;
    uint32_t      cnt = MIN(chan->len - chan->pos, ZIP_READ_SIZE), got = 0;
    zipr_err      res;

    if (cnt == 0)
        return DOS_OK;

    // Not plain realloc: 16 KB and less would come from the internal RAM.
    // On an error the file ends here (len = pos, buflen = 0) so EOI goes out.
    uint8_t *buf = heap_caps_realloc(chan->buf, cnt, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        chan->buflen = 0;
        chan->len = chan->pos;
        return DOS_ERR(NOT_READY);
    }
    chan->buf = buf;

    res = zipr_stream_read(f->stream, chan->buf, cnt, &got);
    if (res != ZIPR_OK || got == 0) {
        LOG(dos, "zip read failed: %d", (int)res);
        chan->buflen = 0;
        chan->len = chan->pos;
        return (res == ZIPR_BAD || res == ZIPR_UNSUPPORTED) ? DOS_ERR(FILE_TYPE_MISMATCH) : DOS_ERR(NOT_READY);
    }
    chan->buflen = got;
    return DOS_OK;
}

static dos_status zip_write(dos_file *file, const uint8_t *buf, size_t len)
{
    return DOS_ERR(WRITE_PROTECT);
}

static dos_status zip_seek(dos_file *file, size_t pos)
{
    dos_zip_file *f = (dos_zip_file *)file;
    zipr_err      res;

    f->from.seek_deadline = esp_timer_get_time() + ZIP_SEEK_MS * 1000LL;
    res = zipr_stream_seek(f->stream, (uint32_t)pos);
    f->from.seek_deadline = 0;
    return zip_status(res);
}

// `f->from` is open and `f->src` set; takes them over. On an error all is
// closed and freed.
static dos_status zip_file_finish(dos_zip_file *f, bool gzip, const char *path, size_t clen, const char *inner,
    dos_file **file_out)
{
    const zipr_entry *entry;
    bool              is_dir;
    zipr_err          res;

    // the source context moved with the struct
    f->src.ctx = &f->from;
    f->tab = NULL;
    f->stream = NULL;

    res = table_open(&f->src, gzip, path, clen, &f->tab);
    if (res == ZIPR_OK)
        res = zipr_find(f->tab, inner, &entry, &is_dir);
    if (res == ZIPR_OK && (is_dir || entry == NULL))
        res = ZIPR_NOT_FOUND;
    if (res == ZIPR_OK)
        res = zipr_stream_open(&f->src, entry, &f->stream);
    if (res != ZIPR_OK) {
        zipr_free(f->tab);
        from_close(&f->from);
        free(f);
        return zip_status(res);
    }

    f->file = (dos_file) {
        .close = zip_close,
        .read = zip_read,
        .write = zip_write,
        .seek = zip_seek,
        .len = entry->usize
    };
    *file_out = &f->file;
    return DOS_OK;
}

dos_status zip_card_file_open(const char *volume_id, const char *path, size_t clen, bool gzip, dos_file **file_out)
{
    dos_zip_file *f = heap_caps_malloc(sizeof(*f), MALLOC_CAP_SPIRAM);
    dos_status    status;

    *file_out = NULL;
    if (f == NULL)
        return DOS_ERR(NOT_READY);
    status = card_from(volume_id, path, clen, &f->from, &f->src);
    if (status.code != D_OK) {
        free(f);
        return status;
    }
    return zip_file_finish(f, gzip, path, clen, path + clen, file_out);
}

dos_status zip_url_file_open(urlc_file *conn, size_t len, const char *name, const char *inner, bool gzip,
    dos_file **file_out)
{
    dos_zip_file *f = heap_caps_malloc(sizeof(*f), MALLOC_CAP_SPIRAM);
    char         *plain;
    dos_status    status;

    *file_out = NULL;
    if (f == NULL) {
        urlc_close(conn);
        return DOS_ERR(NOT_READY);
    }
    f->from = (zip_from) { .is_url = true, .conn = conn };
    f->src = (zipr_src) { .read_at = from_read_at, .expired = from_expired, .size = (uint32_t)len };
    plain = url_plain_path(name);
    if (plain == NULL) {
        urlc_close(conn);
        free(f);
        return DOS_ERR(NOT_READY);
    }
    status = zip_file_finish(f, gzip, plain, strlen(plain), inner, file_out);
    free(plain);
    return status;
}

// the entry table of an archive on the card; the archive is closed again
static dos_status card_table(const char *volume_id, const char *path, size_t clen, bool gzip, zipr **tab)
{
    zip_from   from;
    zipr_src   src;
    dos_status status = card_from(volume_id, path, clen, &from, &src);

    if (status.code != D_OK)
        return status;
    status = zip_status(table_open(&src, gzip, path, clen, tab));
    from_close(&from);
    return status;
}

static cfs_dirent *zip_dir_next(dos_dir *dir)
{
    dos_zip_dir      *d = (dos_zip_dir *)dir;
    const zipr_entry *entry;
    bool              is_dir;

    if (!zipr_dir_next(d->tab, d->inner, &d->iter, d->name, sizeof(d->name), &entry, &is_dir))
        return NULL;
    d->dent = (cfs_dirent) {
        .name = d->name,
        .type = is_dir ? CFS_DIRENT_DIRECTORY : CFS_DIRENT_FILE,
        .sz = (!is_dir && entry != NULL) ? entry->usize : 0,
    };
    return &d->dent;
}

static void zip_dir_close(dos_dir *dir)
{
    dos_zip_dir *d = (dos_zip_dir *)dir;

    zipr_free(d->tab);
    free(d);
}

// a listing of directory `inner` of `tab`; takes `tab` over
static dos_status zip_dir_make(zipr *tab, const char *inner, dos_dir **dir_out)
{
    const zipr_entry *entry;
    bool              is_dir;
    dos_zip_dir      *d;

    *dir_out = NULL;
    if (zipr_find(tab, inner, &entry, &is_dir) != ZIPR_OK || !is_dir) {
        zipr_free(tab);
        return DOS_ERR(FILE_NOT_FOUND);
    }
    d = heap_caps_malloc(sizeof(*d) + strlen(inner) + 1, MALLOC_CAP_SPIRAM);
    if (d == NULL) {
        zipr_free(tab);
        return DOS_ERR(NOT_READY);
    }
    d->dir = (dos_dir) { .next = zip_dir_next, .close = zip_dir_close };
    d->tab = tab;
    d->iter = 0;
    strcpy(d->inner, inner);
    *dir_out = &d->dir;
    return DOS_OK;
}

dos_status zip_card_dir_open(const char *volume_id, const char *path, size_t clen, bool gzip, dos_dir **dir_out)
{
    zipr      *tab;
    dos_status status = card_table(volume_id, path, clen, gzip, &tab);

    *dir_out = NULL;
    if (status.code != D_OK)
        return status;
    return zip_dir_make(tab, path + clen, dir_out);
}

dos_status zip_url_dir_open(urlc_file *conn, size_t len, const char *name, const char *inner, bool gzip,
    dos_dir **dir_out)
{
    zip_from from = { .is_url = true, .conn = conn };
    zipr_src src = { .read_at = from_read_at, .expired = from_expired, .ctx = &from, .size = (uint32_t)len };
    zipr    *tab;
    char    *plain = url_plain_path(name);
    zipr_err res = plain != NULL ? table_open(&src, gzip, plain, strlen(plain), &tab) : ZIPR_NO_MEM;

    free(plain);
    *dir_out = NULL;
    urlc_close(conn);
    if (res != ZIPR_OK)
        return zip_status(res);
    return zip_dir_make(tab, inner, dir_out);
}

dos_status zip_card_dir_check(const char *volume_id, const char *path, size_t clen, bool gzip)
{
    const zipr_entry *entry;
    bool              is_dir;
    zipr             *tab;
    dos_status        status = card_table(volume_id, path, clen, gzip, &tab);

    if (status.code != D_OK)
        return status;
    if (zipr_find(tab, path + clen, &entry, &is_dir) != ZIPR_OK || !is_dir)
        status = DOS_ERR(FILE_NOT_FOUND);
    zipr_free(tab);
    return status;
}
