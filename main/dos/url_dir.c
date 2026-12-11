// SPDX-License-Identifier: GPL-3.0-only
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "config.h"
#include "defs.h"
#include "ftplist.h"
#include "htidx.h"
#include "url_file.h"
#include "url_name.h"
#include "zip_file.h"

// Directory listings for URLs: `$` and wildcards after DOS"CD:HTTP://HOST/DIR".
// The entries come from the index page the web server makes for the directory,
// or from the listing of an FTP server (MLSD, or LIST on old servers).
// A server that sends its own page, or none, gives an empty listing or 62;
// files can still be opened by name.

// index pages larger than this are refused
#define INDEX_MAX (512u * 1024)
// longest time to read one
#define INDEX_READ_MS 60000

typedef struct {
    dos_dir    dir;
    htidx      it;
    char      *html;
    // an FTP listing: `html` holds its lines, read from `pos`
    bool       ftp;
    size_t     len, pos;
    cfs_dirent dent;
    char       name[256];
    // decoded path of the directory, for links that are full paths
    char base[];
} dos_idx_dir;

static cfs_dirent *idx_next(dos_dir *dir)
{
    dos_idx_dir *d = (dos_idx_dir *)dir;
    bool         is_dir;
    uint32_t     size;

    if (d->ftp) {
        for (;;) {
            const char *line = d->html + d->pos;
            const char *nl;
            size_t      n;

            if (d->pos >= d->len)
                return NULL;
            nl = memchr(line, '\n', d->len - d->pos);
            n = nl != NULL ? (size_t)(nl - line) : d->len - d->pos;
            d->pos += n + 1;
            if (ftplist_line(line, n, d->name, sizeof(d->name), &is_dir, &size))
                break;
        }
    } else if (!htidx_next(&d->it, d->name, sizeof(d->name), &is_dir, &size)) {
        return NULL;
    }
    d->dent = (cfs_dirent) {
        .name = d->name,
        .type = is_dir ? CFS_DIRENT_DIRECTORY : CFS_DIRENT_FILE,
        .sz = size,
    };
    return &d->dent;
}

static void idx_close(dos_dir *dir)
{
    dos_idx_dir *d = (dos_idx_dir *)dir;

    free(d->html);
    free(d);
}

// reads the whole body of the open `conn` and closes it
static dos_status read_all(urlc_file *conn, size_t len, char **out)
{
    char  *buf;
    size_t pos = 0;

    *out = NULL;
    if (len > INDEX_MAX) {
        urlc_close(conn);
        return DOS_ERR(NOT_READY);
    }
    buf = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        urlc_close(conn);
        return DOS_ERR(NOT_READY);
    }
    int64_t deadline = esp_timer_get_time() + INDEX_READ_MS * 1000LL;
    while (pos < len) {
        size_t got = 0;
        // each read is bounded; a server that drips bytes is not
        if (urlc_read(conn, (uint8_t *)buf + pos, len - pos, &got) != URLC_OK || got == 0
            || esp_timer_get_time() > deadline) {
            urlc_close(conn);
            free(buf);
            return DOS_ERR(NOT_READY);
        }
        pos += got;
    }
    urlc_close(conn);
    buf[len] = 0;
    *out = buf;
    return DOS_OK;
}

static dos_status index_open(const char *url, dos_dir **dir_out)
{
    const char  *path = strstr(url, "://");
    urlc_file   *conn;
    dos_idx_dir *d;
    size_t       len = 0, plen;
    urlc_err     res;
    dos_status   status;

    path = path != NULL ? strchr(path + 3, '/') : NULL;
    if (path == NULL)
        return DOS_ERR(INVALID_URL);
    plen = strcspn(path, "?#");

    d = heap_caps_malloc(sizeof(*d) + plen + 1, MALLOC_CAP_SPIRAM);
    if (d == NULL)
        return DOS_ERR(NOT_READY);
    memcpy(d->base, path, plen);
    d->base[plen] = 0;
    url_name_unescape(d->base);

    // plain open: url_open_smart would come back here for its own lookups
    res = urlc_open(url, &conn, &len);
    if (res != URLC_OK) {
        free(d);
        return url_status(res);
    }
    status = read_all(conn, len, &d->html);
    if (status.code != D_OK) {
        free(d);
        return status;
    }
    d->dir = (dos_dir) { .next = idx_next, .close = idx_close };
    d->ftp = strncmp(url, "ftp://", 6) == 0;
    d->len = len;
    d->pos = 0;
    htidx_init(&d->it, d->html, len, d->base);
    *dir_out = &d->dir;
    return DOS_OK;
}

dos_status url_dir_open(char *url, dos_dir **dir_out)
{
    bool       gzip = false;
    char      *inner = NULL;
    urlc_file *conn;
    size_t     len = 0;
    urlc_err   res;
    dos_status status;

    *dir_out = NULL;
    res = url_archive_open(url, true, true, &conn, &len, &gzip, &inner);
    if (res != URLC_OK)
        return url_status(res);
    if (inner == NULL)
        return index_open(url, dir_out);
    status = zip_url_dir_open(conn, len, url, inner, gzip, dir_out);
    free(inner);
    return status;
}

bool url_dir_find(const char *dir_url, const char *name, bool prefix, bool files_only, char *exact,
    size_t exact_size)
{
    char       *url = heap_caps_malloc(URL_MAX, MALLOC_CAP_SPIRAM);
    dos_dir    *dir = NULL;
    cfs_dirent *dent;
    size_t      name_len = strlen(name);
    bool        found = false;

    if (url == NULL || strlen(dir_url) >= URL_MAX) {
        free(url);
        return false;
    }
    strcpy(url, dir_url);
    if (url_dir_open(url, &dir).code != D_OK) {
        free(url);
        return false;
    }
    while (!found && (dent = dir->next(dir)) != NULL) {
        if (files_only && dent->type == CFS_DIRENT_DIRECTORY)
            continue;
        if (strncasecmp(dent->name, name, name_len) == 0 && (prefix || dent->name[name_len] == 0)
            && strlen(dent->name) < exact_size) {
            strcpy(exact, dent->name);
            found = true;
        }
    }
    dir->close(dir);
    free(url);
    return found;
}
