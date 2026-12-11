// SPDX-License-Identifier: GPL-3.0-only
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "config.h"
#include "defs.h"
#include "dos.h"
#include "jsonq.h"
#include "url_file.h"
#include "url_name.h"

// "JSON:NAME?PATH": one value of a JSON document as a small text file, so a
// BASIC program can read a web service with LINPUT#. NAME is any name that
// opens for reading (a URL, a file on the volume, a file in an archive).

// largest document; it is read whole into PSRAM
#define JSON_DOC_MAX (1024u * 1024)
// most bytes per channel refill
#define JSON_READ_SIZE 4096
// longest time to read one
#define JSON_READ_MS 90000

typedef struct {
    dos_file file;
    char     text[];
} dos_json_file;

static dos_status json_close(dos_file *file)
{
    free(file);
    return DOS_OK;
}

static dos_status json_read(dos_file *file, dos_channel *chan)
{
    dos_json_file *f = (dos_json_file *)file;
    size_t         cnt;
    uint8_t       *buf;

    // a seek past the end leaves pos there
    if (chan->pos >= file->len) {
        chan->buflen = 0;
        chan->len = chan->pos;
        return DOS_OK;
    }
    cnt = MIN(file->len - chan->pos, JSON_READ_SIZE);
    buf = heap_caps_realloc(chan->buf, cnt, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        chan->buflen = 0;
        chan->len = chan->pos;
        return DOS_ERR(NOT_READY);
    }
    chan->buf = buf;
    memcpy(buf, f->text + chan->pos, cnt);
    chan->buflen = cnt;
    return DOS_OK;
}

static dos_status json_write(dos_file *file, const uint8_t *buf, size_t len)
{
    (void)file;
    (void)buf;
    (void)len;
    return DOS_ERR(WRITE_PROTECT);
}

static dos_status json_seek(dos_file *file, size_t pos)
{
    return pos <= file->len ? DOS_OK : DOS_ERR(NOT_READY);
}

// reads all of `src` and closes it
static dos_status read_doc(dos_file *src, char **doc_out, size_t *len_out)
{
    dos_channel chan = { .len = (uint32_t)src->len };
    dos_status  status = DOS_OK;
    char       *doc;

    *doc_out = NULL;
    if (src->len > JSON_DOC_MAX) {
        src->close(src);
        return DOS_ERR(NOT_READY);
    }
    doc = heap_caps_malloc(src->len + 1, MALLOC_CAP_SPIRAM);
    if (doc == NULL) {
        src->close(src);
        return DOS_ERR(NOT_READY);
    }
    int64_t deadline = esp_timer_get_time() + JSON_READ_MS * 1000LL;
    while (chan.pos < chan.len) {
        chan.buflen = 0;
        status = src->read(src, &chan);
        // each read is bounded; a server that drips bytes is not
        if (status.code == D_OK
            && (chan.buflen == 0 || chan.buflen > chan.len - chan.pos || esp_timer_get_time() > deadline))
            status = DOS_ERR(NOT_READY);
        if (status.code != D_OK)
            break;
        memcpy(doc + chan.pos, chan.buf, chan.buflen);
        chan.pos += chan.buflen;
    }
    free(chan.buf);
    *len_out = src->len;
    src->close(src);
    if (status.code != D_OK) {
        free(doc);
        return status;
    }
    *doc_out = doc;
    return DOS_OK;
}

static dos_status json_open(struct vdev *vdev, const char *name, dos_file **file_out)
{
    size_t         name_len = strcspn(name, ","), doc_len = 0, out_len = 0;
    char          *src_name, *query, *doc = NULL;
    const char    *path = "";
    bool           iso = false;
    dos_file      *src = NULL;
    dos_json_file *f;
    dos_status     status;
    jsonq_err      res;

    src_name = heap_caps_malloc(name_len + 1, MALLOC_CAP_SPIRAM);
    if (src_name == NULL)
        return DOS_ERR(NOT_READY);
    memcpy(src_name, name, name_len);
    src_name[name_len] = 0;
    // lower-case letter codes only come from ISO mode (see url_name.h)
    for (size_t i = 0; i < name_len; i++) {
        if (src_name[i] >= 'a' && src_name[i] <= 'z')
            iso = true;
    }
    // The path follows the last '?', so a URL keeps its own query. A URL
    // with a query and no path ends in '?'.
    query = strrchr(src_name, '?');
    if (query != NULL) {
        *query = 0;
        path = query + 1;
    }

    status = vdev_source_open(vdev, src_name, &src);
    if (status.code == D_OK)
        status = read_doc(src, &doc, &doc_len);
    if (status.code != D_OK) {
        free(src_name);
        return status;
    }

    // len + 16 is the bound jsonq_select() promises
    f = heap_caps_malloc(sizeof(*f) + doc_len + 16, MALLOC_CAP_SPIRAM);
    if (f == NULL) {
        free(doc);
        free(src_name);
        return DOS_ERR(NOT_READY);
    }
    res = jsonq_select(doc, doc_len, path, !iso, f->text, doc_len + 16, &out_len);
    free(doc);
    free(src_name);
    if (res != JSONQ_OK) {
        free(f);
        return res == JSONQ_NOT_FOUND ? DOS_ERR(FILE_NOT_FOUND)
            : res == JSONQ_BAD_PATH   ? DOS_ERR(SYNTAX_ERR)
                                      : DOS_ERR(FILE_TYPE_MISMATCH);
    }
    f->file = (dos_file) {
        .close = json_close,
        .read = json_read,
        .write = json_write,
        .seek = json_seek,
        .len = out_len
    };
    *file_out = &f->file;
    return DOS_OK;
}

bool json_file_open(struct vdev *vdev, const char *name)
{
    static const char prefix[] = "json:";
    dos_channel      *chan = vdev->cur_chan;
    const char       *opts;
    dos_status        status;

    // this runs for every file open; "JSON:" in any case, shifted PETSCII
    // letters included
    for (size_t i = 0; i < 5; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c >= 0xC1 && c <= 0xDA)
            c -= 0x80;
        if (c >= 'A' && c <= 'Z')
            c += 0x20;
        if (c != (unsigned char)prefix[i])
            return false;
    }
    name += 5;

    opts = name + strcspn(name, ",");
    if (vdev->cur_chan_idx == DOS_CHANNEL_SAVE || url_name_opts_write(opts)) {
        status = DOS_ERR(WRITE_PROTECT);
    } else {
        status = json_open(vdev, name, &chan->file);
        if (status.code == D_OK) {
            chan->mode = DOS_OPEN_READ;
            chan->len = chan->file->len;
        }
    }
    vdev_set_status(vdev, status);
    return true;
}
