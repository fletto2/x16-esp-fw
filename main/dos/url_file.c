// SPDX-License-Identifier: GPL-3.0-only
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>

#include <esp_heap_caps.h>
#include <esp_log.h>

#include "config.h"
#include "defs.h"
#include "dos.h"
#include "url_client.h"
#include "url_file.h"
#include "url_name.h"
#include "zip_file.h"
#include "zipr.h"

// HTTP, HTTPS and FTP files on the Calypso device, read-only:
//   LOAD"HTTPS://HOST/DIR/GAME.PRG",8
//   OPEN 2,8,2,"HTTP://HOST/DATA.SEQ,S,R"
// A ',' ends the URL (open options follow), so a comma inside one is %2C.
// Errors: 35 no connection, 36 bad URL, 26 on any write, 62 when the server
// refuses, with the HTTP status in the last two fields (62,FILE NOT
// FOUND,04,04).
//
// URLs as file names follow Meatloaf (https://github.com/idolpx/meatloaf,
// James Johnston).

// most bytes fetched per channel refill; the buffer is in PSRAM
#define URL_READ_SIZE 16384

typedef struct {
    dos_file   file;
    urlc_file *conn;
} dos_url_file;

dos_status url_status(urlc_err err)
{
    int http = urlc_last_status();

    switch (err) {
    case URLC_OK:
        return DOS_OK;
    case URLC_NOT_FOUND:
        return (dos_status) { .code = D_FILE_NOT_FOUND, .extra1 = (uint8_t)(http / 100), .extra2 = (uint8_t)(http % 100) };
    case URLC_CONNECT:
        return DOS_ERR(CONNECT_FAIL);
    default:
        return DOS_ERR(NOT_READY);
    }
}

static dos_status url_close(dos_file *file)
{
    dos_url_file *f = (dos_url_file *)file;

    urlc_close(f->conn);
    free(f);
    return DOS_OK;
}

static dos_status url_read(dos_file *file, dos_channel *chan)
{
    dos_url_file *f = (dos_url_file *)file;
    size_t        cnt = MIN(chan->len - chan->pos, URL_READ_SIZE);
    urlc_err      res;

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

    res = urlc_read(f->conn, chan->buf, cnt, &cnt);
    if (res != URLC_OK || cnt == 0) {
        LOG(dos, "url read failed: %d", (int)res);
        chan->buflen = 0;
        chan->len = chan->pos;
        return DOS_ERR(NOT_READY);
    }
    chan->buflen = cnt;
    return DOS_OK;
}

static dos_status url_write(dos_file *file, const uint8_t *buf, size_t len)
{
    return DOS_ERR(WRITE_PROTECT);
}

static dos_status url_seek(dos_file *file, size_t pos)
{
    dos_url_file *f = (dos_url_file *)file;

    return urlc_seek(f->conn, pos) == URLC_OK ? DOS_OK : DOS_ERR(NOT_READY);
}

char *url_split_archive(char *url, bool *gzip, bool allow_root, unsigned skip)
{
    char  *path = strstr(url, "://");
    char  *end, *inner;
    const char *in;
    size_t clen;
    char   saved;

    if (path == NULL || (path = strchr(path + 3, '/')) == NULL)
        return NULL;
    // the query is not part of the path
    end = path + strcspn(path, "?#");
    saved = *end;
    *end = 0;
    clen = zipr_container_split(path, gzip);
    // the names before this one were no archives
    while (clen != 0 && skip > 0 && path[clen] == '/') {
        clen = zipr_container_next(path, clen + 1, gzip);
        skip--;
    }
    if (skip > 0)
        clen = 0;
    if (clen == 0 || (path[clen] == '/' ? (path[clen + 1] == 0 && !allow_root) : !allow_root)) {
        *end = saved;
        return NULL;
    }
    in = path[clen] == '/' ? path + clen + 1 : path + clen;
    inner = heap_caps_malloc(strlen(in) + 1, MALLOC_CAP_SPIRAM);
    if (inner == NULL) {
        *end = saved;
        return NULL;
    }
    strcpy(inner, in);
    url_name_unescape(inner);
    *end = saved;
    // the query belongs to the request for the archive; a fragment is dropped
    if (saved == '?') {
        size_t q = strcspn(end, "#");
        memmove(path + clen, end, q);
        path[clen + q] = 0;
    } else {
        path[clen] = 0;
    }
    return inner;
}

// how many directories up a name is looked for in other spellings
#define URL_FIX_DEPTH 8

static bool url_fix_from_listing(char *url, unsigned depth);

// url_dir_find in `dir_url`; if that fails, once more after the directory
// itself was looked up in the listing above it (and so on, up the path).
// `dir_url` is left in the spelling that worked.
static bool dir_find_fix(char *dir_url, const char *name, bool prefix, bool files_only, char *exact, unsigned depth)
{
    char *path, *before;
    bool  changed;

    if (url_dir_find(dir_url, name, prefix, files_only, exact, URL_MAX))
        return true;
    path = strstr(dir_url, "://");
    if (path == NULL || (path = strchr(path + 3, '/')) == NULL || path[1] == 0 || depth >= URL_FIX_DEPTH)
        return false;
    before = heap_caps_malloc(strlen(dir_url) + 1, MALLOC_CAP_SPIRAM);
    if (before == NULL)
        return false;
    strcpy(before, dir_url);
    // the same spelling again would give the same answer
    changed = url_fix_from_listing(dir_url, depth + 1) && strcmp(before, dir_url) != 0;
    free(before);
    return changed && url_dir_find(dir_url, name, prefix, files_only, exact, URL_MAX);
}

// The name as the directory listing of the server spells it: cuts the last
// part off the path of `url`, looks it up in the listing of what is left, and
// puts it back in that spelling. The directories above are corrected the
// same way where needed. False, with `url` as it was, if there is no such
// entry.
static bool url_fix_from_listing(char *url, unsigned depth)
{
    char  *path = strstr(url, "://");
    char  *last, *name, *exact, *orig;
    size_t len;
    bool   dir, found;

    if (path == NULL || (path = strchr(path + 3, '/')) == NULL || strpbrk(path, "?#") != NULL)
        return false;
    len = strlen(path);
    if (len <= 1)
        return false;

    name = heap_caps_malloc(3 * URL_MAX, MALLOC_CAP_SPIRAM);
    if (name == NULL)
        return false;
    exact = name + URL_MAX;
    orig = exact + URL_MAX;
    strcpy(orig, url);

    dir = path[len - 1] == '/';
    if (dir)
        path[--len] = 0;
    last = strrchr(path, '/') + 1;
    strcpy(name, last);
    url_name_unescape(name);
    *last = 0;
    found = name[0] != 0 && dir_find_fix(url, name, false, false, exact, depth)
        && url_name_append_escaped(url, URL_MAX, exact, false)
        && (!dir || strlen(url) + 1 < URL_MAX);
    if (found && dir)
        strcat(url, "/");
    if (!found)
        strcpy(url, orig);
    free(name);
    return found;
}

urlc_err url_open_smart(char *url, bool case_known, urlc_file **conn, size_t *len)
{
    urlc_err res = urlc_open(url, conn, len);
    int      status = urlc_last_status();

    // "no such file" is 404 from a web server, 550 from an FTP server
    if (res != URLC_NOT_FOUND || (status != 404 && status != 550))
        return res;
    // typed without shift, the case of the name is a guess: servers that hold
    // GAME.PRG in capitals get a second try
    if (!case_known) {
        char *typed = heap_caps_malloc(strlen(url) + 1, MALLOC_CAP_SPIRAM);

        if (typed == NULL)
            return URLC_NO_MEM;
        strcpy(typed, url);
        url_name_upper_path(url);
        res = urlc_open(url, conn, len);
        if (res != URLC_NOT_FOUND || urlc_last_status() != status) {
            free(typed);
            return res;
        }
        // the lookup below is in the directory as it was typed
        strcpy(url, typed);
        free(typed);
    }
    // mixed case: only the server's listing can tell
    if (url_fix_from_listing(url, 0))
        return urlc_open(url, conn, len);
    // the lookups above replaced it
    urlc_set_last_status(status);
    return URLC_NOT_FOUND;
}

// True if what `conn` delivers can be the archive its name promises. A web
// server answers the name of a directory with its index page, and a
// directory may be called PACK.ZIP.
static bool archive_magic(urlc_file *conn, bool gzip)
{
    uint8_t head[16];
    size_t  have = 0, got;

    while (have < sizeof(head)) {
        got = 0;
        if (urlc_read(conn, head + have, sizeof(head) - have, &got) != URLC_OK || got == 0)
            break;
        have += got;
    }
    if (gzip)
        return have >= 2 && head[0] == 0x1F && head[1] == 0x8B;
    // a ZIP may have other data before it, but no page of text
    for (size_t i = 0; i < have; i++) {
        if (head[i] == '<')
            return false;
        if (head[i] != ' ' && head[i] != '\t' && head[i] != '\r' && head[i] != '\n' && head[i] < 0x80)
            break;
    }
    return have > 0;
}

urlc_err url_archive_open(char *url, bool case_known, bool allow_root, urlc_file **conn, size_t *len, bool *gzip,
    char **inner)
{
    char *work = heap_caps_malloc(URL_MAX, MALLOC_CAP_SPIRAM);

    *inner = NULL;
    *conn = NULL;
    if (work == NULL)
        return URLC_NO_MEM;
    // the first name that ends like an archive and is one; each try is a
    // request, so only the first four such names are tried
    for (unsigned skip = 0; skip < 4; skip++) {
        char    *in;
        urlc_err res;

        strcpy(work, url);
        in = url_split_archive(work, gzip, allow_root, skip);
        if (in == NULL)
            break;
        res = url_open_smart(work, case_known, conn, len);
        if (res == URLC_OK) {
            if (archive_magic(*conn, *gzip)) {
                strcpy(url, work);
                *inner = in;
                free(work);
                return URLC_OK;
            }
            urlc_close(*conn);
            *conn = NULL;
        } else if (res != URLC_NOT_FOUND) {
            free(in);
            free(work);
            return res;
        }
        free(in);
    }
    free(work);
    return URLC_OK;
}

static dos_status url_file_open_url(char *url, bool case_known, dos_file **file_out)
{
    dos_url_file *f;
    urlc_err      res;
    size_t        len = 0;
    bool          gzip = false;
    char         *inner = NULL;

    *file_out = NULL;
    f = malloc(sizeof(*f));
    if (f == NULL)
        return DOS_ERR(NOT_READY);

    res = url_archive_open(url, case_known, false, &f->conn, &len, &gzip, &inner);
    if (res == URLC_OK && inner == NULL)
        res = url_open_smart(url, case_known, &f->conn, &len);
    if (res != URLC_OK) {
        free(inner);
        free(f);
        return url_status(res);
    }
    if (inner != NULL) {
        urlc_file *conn = f->conn;
        dos_status status;

        free(f);
        status = zip_url_file_open(conn, len, url, inner, gzip, file_out);
        free(inner);
        return status;
    }

    f->file = (dos_file) {
        .close = url_close,
        .read = url_read,
        .write = url_write,
        .seek = url_seek,
        .len = len
    };
    *file_out = &f->file;
    return DOS_OK;
}

// The URL that `name` means on this device. 1: `url` is set. 0: `name` is
// for the mounted volume. -1: a bad URL.
static int url_compose(struct vdev *vdev, const char *name, char *url, const char **opts, bool *case_known)
{
    const char *p = name;
    size_t      end;

    if (url_name_is_url(name)) {
        if (url_name_parse(name, url, URL_MAX, opts, case_known) != URL_NAME_OK)
            return -1;
        url_name_normalise(url);
        return 1;
    }
    if (vdev->url_cwd == NULL)
        return 0;

    // CMDR-DOS drive prefix: "0:NAME", ":NAME"
    while (*p >= '0' && *p <= '9')
        p++;
    if (*p == ':')
        name = p + 1;
    // "//DIR/:NAME" and "/DIR/:NAME" are CMDR-DOS paths: they stay on the volume
    end = strcspn(name, ",");
    if ((name[0] == '/' && name[1] == '/') || memchr(name, ':', end) != NULL || end == 0)
        return 0;
    // the files built into the firmware: the setup program must load anywhere
    if ((end == 7 && (strncasecmp(name, "CFG.PRG", 7) == 0 || strncasecmp(name, "NET.BIN", 7) == 0)))
        return 0;

    if (name[0] == '/') {
        // from the top of the server
        const char *root = strchr(strstr(vdev->url_cwd, "://") + 3, '/');
        size_t      n = (size_t)(root - vdev->url_cwd) + 1;
        memcpy(url, vdev->url_cwd, n);
        url[n] = 0;
        name++;
    } else {
        strcpy(url, vdev->url_cwd);
    }
    if (!url_name_append(url, URL_MAX, name, opts, case_known))
        return -1;
    url_name_normalise(url);
    return 1;
}

// "GA*": the first entry of the directory that starts like that
static bool url_expand_wildcard(char *url)
{
    size_t len = strlen(url);
    char  *last, *prefix, *exact;
    bool   found;

    if (len == 0 || url[len - 1] != '*' || strpbrk(url, "?#") != NULL)
        return true;
    url[len - 1] = 0;
    last = strrchr(url, '/') + 1;

    prefix = heap_caps_malloc(2 * URL_MAX, MALLOC_CAP_SPIRAM);
    if (prefix == NULL)
        return false;
    exact = prefix + URL_MAX;
    strcpy(prefix, last);
    url_name_unescape(prefix);
    *last = 0;
    found = dir_find_fix(url, prefix, true, true, exact, 0) && url_name_append_escaped(url, URL_MAX, exact, false);
    free(prefix);
    return found;
}

bool url_file_is_url_name(struct vdev *vdev, const char *name)
{
    char *url;
    bool  case_known, yes;

    if (url_name_is_url(name))
        return true;
    if (vdev->url_cwd == NULL)
        return false;
    url = heap_caps_malloc(URL_MAX, MALLOC_CAP_SPIRAM);
    if (url == NULL)
        return false;
    yes = url_compose(vdev, name, url, NULL, &case_known) != 0;
    free(url);
    return yes;
}

dos_status url_file_open_name(struct vdev *vdev, const char *name, dos_file **file_out)
{
    bool       case_known = true;
    dos_status status;
    char      *url = heap_caps_malloc(URL_MAX, MALLOC_CAP_SPIRAM);

    *file_out = NULL;
    if (url == NULL)
        return DOS_ERR(NOT_READY);
    if (url_compose(vdev, name, url, NULL, &case_known) != 1)
        status = DOS_ERR(INVALID_URL);
    else if (!url_expand_wildcard(url))
        status = DOS_ERR(FILE_NOT_FOUND);
    else
        status = url_file_open_url(url, case_known, file_out);
    free(url);
    return status;
}

bool url_file_open(struct vdev *vdev, const char *name)
{
    dos_channel *chan = vdev->cur_chan;
    const char  *opts = "";
    bool         case_known = true, overwrite = false;
    char        *url;
    dos_status   status;
    int          kind;

    // this runs for every file open
    if (vdev->url_cwd == NULL && !url_name_is_url(name))
        return false;

    url = heap_caps_malloc(URL_MAX, MALLOC_CAP_SPIRAM);
    if (url == NULL) {
        vdev_set_status(vdev, DOS_ERR(NOT_READY));
        return true;
    }
    // "@:NAME" asks to overwrite
    if (name[0] == '@' && strchr(name, ':') != NULL && !url_name_is_url(name + 1)) {
        overwrite = true;
        name++;
    }
    kind = url_compose(vdev, name, url, &opts, &case_known);
    if (kind == 0) {
        free(url);
        return false;
    }
    if (kind < 0) {
        status = DOS_ERR(INVALID_URL);
    } else if (overwrite || vdev->cur_chan_idx == DOS_CHANNEL_SAVE || url_name_opts_write(opts)) {
        status = DOS_ERR(WRITE_PROTECT);
    } else if (!url_expand_wildcard(url)) {
        status = DOS_ERR(FILE_NOT_FOUND);
    } else {
        status = url_file_open_url(url, case_known, &chan->file);
        if (status.code == D_OK) {
            chan->mode = DOS_OPEN_READ;
            chan->len = chan->file->len;
        }
    }
    free(url);
    vdev_set_status(vdev, status);
    return true;
}

bool url_cwd_leaves(const char *arg)
{
    if (*arg == ':')
        arg++;
    return arg[0] == '/' && arg[1] == '/';
}

void url_cwd_reset(struct vdev *vdev)
{
    free(vdev->url_cwd);
    vdev->url_cwd = NULL;
}

dos_status url_cwd_dir_open(struct vdev *vdev, dos_dir **dir_out)
{
    char      *url = heap_caps_malloc(URL_MAX, MALLOC_CAP_SPIRAM);
    dos_status status;

    *dir_out = NULL;
    if (url == NULL)
        return DOS_ERR(NOT_READY);
    strcpy(url, vdev->url_cwd);
    status = url_dir_open(url, dir_out);
    free(url);
    return status;
}

// Checks that `url` is a directory that can be entered and leaves it in the
// form to keep: with the spelling that worked and a '/' at the end.
static dos_status url_cwd_check(char *url, bool case_known)
{
    bool       gzip = false;
    urlc_file *conn;
    size_t     len = 0;
    urlc_err   res;
    char      *inner_copy;
    dos_dir   *dir;
    dos_status status;

    // names are appended to the directory: there is no place for a query
    if (strlen(url) + 2 >= URL_MAX || strpbrk(url, "?#") != NULL)
        return DOS_ERR(INVALID_URL);
    // "http://host" has no path yet
    if (strchr(strstr(url, "://") + 3, '/') == NULL)
        strcat(url, "/");

    res = url_archive_open(url, case_known, true, &conn, &len, &gzip, &inner_copy);
    if (res != URLC_OK)
        return url_status(res);
    if (inner_copy == NULL) {
        if (url[strlen(url) - 1] != '/')
            strcat(url, "/");
        res = url_open_smart(url, case_known, &conn, &len);
        if (res != URLC_OK)
            return url_status(res);
        urlc_close(conn);
        return DOS_OK;
    }

    // an archive, or a directory in one
    status = zip_url_dir_open(conn, len, url, inner_copy, gzip, &dir);
    if (status.code == D_OK) {
        size_t il = strlen(inner_copy);
        dir->close(dir);
        while (il > 0 && inner_copy[il - 1] == '/')
            inner_copy[--il] = 0;
        if (strlen(url) + 1 >= URL_MAX
            || !(strcat(url, "/"), url_name_append_escaped(url, URL_MAX, inner_copy, true))
            || (il > 0 && strlen(url) + 1 >= URL_MAX))
            status = DOS_ERR(INVALID_URL);
        else if (il > 0)
            strcat(url, "/");
    }
    free(inner_copy);
    return status;
}

bool url_cwd_cd(struct vdev *vdev, const char *arg)
{
    bool       case_known = true;
    char      *url, *keep;
    dos_status status;
    int        kind;

    if (*arg == ':')
        arg++;
    // the left arrow is the parent directory
    if (strcmp(arg, "\x5f") == 0)
        arg = "..";
    if (vdev->url_cwd == NULL && !url_name_is_url(arg))
        return false;
    // a CMDR-DOS full path goes back to the mounted volume
    // (the URL is given up when that CD has worked: url_cwd_leaves)
    if (arg[0] == '/' && arg[1] == '/')
        return false;

    url = heap_caps_malloc(URL_MAX, MALLOC_CAP_SPIRAM);
    if (url == NULL) {
        vdev_set_status(vdev, DOS_ERR(NOT_READY));
        return true;
    }

    if (strcmp(arg, "..") == 0) {
        char  *path;
        size_t len;

        strcpy(url, vdev->url_cwd);
        path = strchr(strstr(url, "://") + 3, '/');
        len = strlen(path);
        if (len <= 1) {
            // above the top of the server is the mounted volume again
            url_cwd_reset(vdev);
            free(url);
            vdev_set_status(vdev, DOS_OK);
            return true;
        }
        path[len - 1] = 0;
        *(strrchr(path, '/') + 1) = 0;
        // where we came from was checked on the way in
        status = DOS_OK;
    } else if (strcmp(arg, "/") == 0 && vdev->url_cwd != NULL) {
        strcpy(url, vdev->url_cwd);
        *(strchr(strstr(url, "://") + 3, '/') + 1) = 0;
        status = DOS_OK;
    } else {
        kind = url_compose(vdev, arg, url, NULL, &case_known);
        if (kind == 0) {
            // a CMDR-DOS path form: the volume's business
            free(url);
            return false;
        }
        status = kind < 0 ? DOS_ERR(INVALID_URL) : url_cwd_check(url, case_known);
    }

    if (status.code == D_OK) {
        keep = heap_caps_malloc(strlen(url) + 1, MALLOC_CAP_SPIRAM);
        if (keep == NULL) {
            status = DOS_ERR(NOT_READY);
        } else {
            strcpy(keep, url);
            free(vdev->url_cwd);
            vdev->url_cwd = keep;
        }
    }
    free(url);
    vdev_set_status(vdev, status);
    return true;
}
