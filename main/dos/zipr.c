// SPDX-License-Identifier: GPL-3.0-only
// ZIP and gzip reader; the interface and the limits are in zipr.h.
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "zipr.h"

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
// internal RAM is short on the Calypso
#define ZIPR_MALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#else
#define ZIPR_MALLOC(n) malloc(n)
#endif

// fixed parts of the end record, central directory record and local header
#define EOCD_LEN   22
#define CDIR_LEN   46
#define LOCAL_LEN  30
// compressed bytes read from the source at a time
#define IN_BUF_LEN 2048

struct zipr {
    unsigned   count;
    zipr_entry entries[];
};

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// End-of-central-directory record in `buf`, which holds the last `len` bytes
// of the archive. The comment length must reach the end of the file exactly:
// that rejects a signature that is only part of a comment.
static int find_eocd(const uint8_t *buf, uint32_t len)
{
    if (len < EOCD_LEN)
        return -1;
    for (int32_t i = (int32_t)(len - EOCD_LEN); i >= 0; i--) {
        if (buf[i] == 'P' && buf[i + 1] == 'K' && buf[i + 2] == 5 && buf[i + 3] == 6
            && (uint32_t)i + EOCD_LEN + le16(buf + i + 20) == len)
            return i;
    }
    return -1;
}

// Checks a name from the central directory and writes it to `out` (if not
// NULL) with '/' separators and no leading or trailing '/'. Returns its
// length, or -1 for a name that is not listed: empty, with "." or ".."
// parts, with control characters, or more than ZIPR_MAX_DEPTH directories
// deep.
static int clean_name(const uint8_t *in, unsigned len, char *out, bool *is_dir)
{
    unsigned n = 0, part = 0, seps = 0;

    *is_dir = false;
    while (len > 0 && (in[0] == '/' || in[0] == '\\')) {
        in++;
        len--;
    }
    while (len > 0 && (in[len - 1] == '/' || in[len - 1] == '\\')) {
        len--;
        *is_dir = true;
    }
    if (len == 0)
        return -1;

    for (unsigned i = 0; i <= len; i++) {
        uint8_t c = i < len ? in[i] : '/';
        if (c == '\\')
            c = '/';
        if (c == '/') {
            const uint8_t *p = in + i - part;
            if (part == 0 || (part == 1 && p[0] == '.') || (part == 2 && p[0] == '.' && p[1] == '.'))
                return -1;
            if (i < len && ++seps > ZIPR_MAX_DEPTH)
                return -1;
            part = 0;
        } else {
            if (c < 0x20)
                return -1;
            part++;
        }
        if (i < len) {
            if (out != NULL)
                out[n] = (char)c;
            n++;
        }
    }
    return (int)n;
}

// Name order without regard to case and with '/' before every other
// character: a directory and all that is below it are then neighbours.
static int name_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = *a == '/' ? 1 : tolower((unsigned char)*a);
        int cb = *b == '/' ? 1 : tolower((unsigned char)*b);
        if (ca != cb)
            return ca - cb;
        if (ca == 0)
            return 0;
    }
}

static int entry_cmp(const void *a, const void *b)
{
    const zipr_entry *ea = *(const zipr_entry *const *)a, *eb = *(const zipr_entry *const *)b;
    int               r = name_cmp(ea->name, eb->name);

    if (r != 0)
        return r;
    return ea < eb ? -1 : ea > eb;
}

// the number of whole parts that two names have in common at their start
static unsigned shared_parts(const char *a, const char *b)
{
    unsigned n = 0;

    for (;; a++, b++) {
        bool ea = *a == 0 || *a == '/', eb = *b == 0 || *b == '/';
        if (ea && eb) {
            n++;
            if (*a == 0 || *b == 0)
                return n;
        } else if (ea || eb || tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return n;
        }
    }
}

// Sets `first` of every entry. A listing shows a directory once, for the
// first entry below it; asking each entry which earlier ones share its
// directory would take time with the square of the entry count.
static bool mark_first(zipr *z)
{
    const zipr_entry **order;
    uint8_t           *lcp, *parts;

    if (z->count == 0)
        return true;
    order = ZIPR_MALLOC(z->count * (sizeof(*order) + 2));
    if (order == NULL)
        return false;
    lcp = (uint8_t *)(order + z->count);
    parts = lcp + z->count;

    for (unsigned i = 0; i < z->count; i++) {
        unsigned n = 1;
        for (const char *q = z->entries[i].name; *q != 0; q++)
            n += *q == '/';
        parts[i] = (uint8_t)n;
        order[i] = &z->entries[i];
        z->entries[i].first = 0;
    }
    qsort(order, z->count, sizeof(*order), entry_cmp);
    lcp[0] = 0;
    for (unsigned i = 1; i < z->count; i++)
        lcp[i] = (uint8_t)shared_parts(order[i - 1]->name, order[i]->name);

    for (unsigned k = 0; k <= ZIPR_MAX_DEPTH; k++) {
        zipr_entry *best = NULL;

        for (unsigned i = 0; i <= z->count; i++) {
            // the entries that share their first k + 1 parts form a run
            if (i == z->count || lcp[i] < k + 1) {
                if (best != NULL)
                    best->first |= 1u << k;
                best = NULL;
                if (i == z->count)
                    break;
            }
            zipr_entry *e = (zipr_entry *)order[i];
            unsigned    np = parts[e - z->entries];
            // only entries for which part k is a directory count
            if ((np > k + 1 || (np == k + 1 && e->is_dir)) && (best == NULL || e < best))
                best = e;
        }
    }
    free(order);
    return true;
}

zipr_err zipr_open_zip(const zipr_src *src, zipr **out)
{
    uint8_t  tail[1024];
    uint8_t *big = NULL, *cdir = NULL;
    const uint8_t *e;
    uint32_t tail_len, tail_pos, eocd_pos, cd_size, cd_off, pos, names;
    unsigned total, count;
    int      at;
    zipr    *z;
    char    *arena;
    zipr_err res = ZIPR_BAD;

    *out = NULL;
    if (src->size < EOCD_LEN)
        return ZIPR_BAD;

    // most archives have no comment: the record is in the last bytes
    tail_len = src->size < sizeof(tail) ? src->size : (uint32_t)sizeof(tail);
    tail_pos = src->size - tail_len;
    if (!src->read_at(src->ctx, tail_pos, tail, tail_len))
        return ZIPR_IO;
    at = find_eocd(tail, tail_len);
    e = tail;
    // else the comment, at most 65535 bytes, may hide it
    if (at < 0 && src->size > tail_len) {
        tail_len = src->size < 65535u + EOCD_LEN ? src->size : 65535u + EOCD_LEN;
        tail_pos = src->size - tail_len;
        big = ZIPR_MALLOC(tail_len);
        if (big == NULL)
            return ZIPR_NO_MEM;
        if (!src->read_at(src->ctx, tail_pos, big, tail_len)) {
            free(big);
            return ZIPR_IO;
        }
        at = find_eocd(big, tail_len);
        e = big;
    }
    if (at < 0)
        goto out;
    e += at;
    eocd_pos = tail_pos + (uint32_t)at;

    // one disk only; all-ones fields mean ZIP64
    total = le16(e + 10);
    cd_size = le32(e + 12);
    cd_off = le32(e + 16);
    if (le16(e + 4) != 0 || le16(e + 6) != 0 || le16(e + 8) != total) {
        res = ZIPR_UNSUPPORTED;
        goto out;
    }
    if (total == 0xFFFF || cd_size == 0xFFFFFFFFu || cd_off == 0xFFFFFFFFu) {
        res = ZIPR_UNSUPPORTED;
        goto out;
    }
    if (cd_off > eocd_pos || cd_size > eocd_pos - cd_off)
        goto out;
    if (cd_size > ZIPR_MAX_CDIR || total > ZIPR_MAX_ENTRIES) {
        res = ZIPR_UNSUPPORTED;
        goto out;
    }
    free(big);
    big = NULL;

    cdir = ZIPR_MALLOC(cd_size + 1);
    if (cdir == NULL)
        return ZIPR_NO_MEM;
    if (cd_size > 0 && !src->read_at(src->ctx, cd_off, cdir, cd_size)) {
        res = ZIPR_IO;
        goto out;
    }

    // pass 1: check the records, count the usable entries and their names
    pos = 0;
    count = 0;
    names = 0;
    for (unsigned i = 0; i < total; i++) {
        const uint8_t *c = cdir + pos;
        uint32_t       nlen, rec;
        bool           is_dir;
        int            n;

        if (cd_size - pos < CDIR_LEN || c[0] != 'P' || c[1] != 'K' || c[2] != 1 || c[3] != 2)
            goto out;
        nlen = le16(c + 28);
        rec = CDIR_LEN + nlen + le16(c + 30) + le16(c + 32);
        if (rec > cd_size - pos)
            goto out;
        if (nlen <= ZIPR_NAME_MAX && (n = clean_name(c + CDIR_LEN, nlen, NULL, &is_dir)) > 0) {
            count++;
            names += (uint32_t)n + 1;
        }
        pos += rec;
    }

    z = ZIPR_MALLOC(sizeof(*z) + count * sizeof(zipr_entry) + names);
    if (z == NULL) {
        res = ZIPR_NO_MEM;
        goto out;
    }
    arena = (char *)(z->entries + count);
    z->count = 0;

    // pass 2: copy the names into the arena behind the entries
    pos = 0;
    for (unsigned i = 0; i < total; i++) {
        const uint8_t *c = cdir + pos;
        uint32_t       nlen = le16(c + 28);
        uint16_t       flags = le16(c + 8), method = le16(c + 10);
        bool           is_dir;
        int            n;

        pos += CDIR_LEN + nlen + le16(c + 30) + le16(c + 32);
        // check first: a rejected name must not be written, the arena has
        // no room for it
        if (nlen > ZIPR_NAME_MAX || clean_name(c + CDIR_LEN, nlen, NULL, &is_dir) <= 0)
            continue;
        n = clean_name(c + CDIR_LEN, nlen, arena, &is_dir);
        arena[n] = 0;

        zipr_entry *en = &z->entries[z->count++];
        en->name = arena;
        arena += n + 1;
        en->csize = le32(c + 20);
        en->usize = le32(c + 24);
        en->off = le32(c + 42);
        en->is_dir = is_dir;
        en->is_gzip = false;
        if ((flags & 1) || (method != ZIPR_STORED && method != ZIPR_DEFLATE)
            || en->csize == 0xFFFFFFFFu || en->usize == 0xFFFFFFFFu || en->off == 0xFFFFFFFFu)
            en->method = ZIPR_OTHER;
        else
            en->method = (uint8_t)method;
    }
    if (!mark_first(z)) {
        free(z);
        res = ZIPR_NO_MEM;
        goto out;
    }
    *out = z;
    res = ZIPR_OK;

out:
    free(big);
    free(cdir);
    return res;
}

zipr_err zipr_open_gzip(const zipr_src *src, const char *name, zipr **out)
{
    uint8_t  hdr[512], trailer[4];
    uint32_t hlen = src->size < sizeof(hdr) ? src->size : (uint32_t)sizeof(hdr);
    uint32_t pos = 10;
    size_t   nlen = strlen(name);
    zipr    *z;
    char    *arena;

    *out = NULL;
    // fixed header 10 bytes, trailer (CRC-32, ISIZE) 8
    if (src->size < 18 || nlen == 0 || nlen > ZIPR_NAME_MAX)
        return ZIPR_BAD;
    if (!src->read_at(src->ctx, 0, hdr, hlen) || !src->read_at(src->ctx, src->size - 4, trailer, 4))
        return ZIPR_IO;
    if (hdr[0] != 0x1F || hdr[1] != 0x8B)
        return ZIPR_BAD;
    if (hdr[2] != 8 || (hdr[3] & 0xE0))
        return ZIPR_UNSUPPORTED;

    if (hdr[3] & 4) { // FEXTRA
        if (pos + 2 > hlen)
            return ZIPR_BAD;
        pos += 2 + le16(hdr + pos);
    }
    for (int bit = 8; bit <= 16; bit <<= 1) { // FNAME, FCOMMENT: zero-terminated
        if (hdr[3] & bit) {
            while (pos < hlen && hdr[pos] != 0)
                pos++;
            pos++;
        }
    }
    if (hdr[3] & 2) // FHCRC
        pos += 2;
    // a header longer than what was read is not handled
    if (pos > hlen && hlen == sizeof(hdr))
        return ZIPR_UNSUPPORTED;
    if (pos > hlen || pos > src->size - 8)
        return ZIPR_BAD;

    z = ZIPR_MALLOC(sizeof(*z) + sizeof(zipr_entry) + nlen + 1);
    if (z == NULL)
        return ZIPR_NO_MEM;
    arena = (char *)(z->entries + 1);
    memcpy(arena, name, nlen + 1);
    z->count = 1;
    z->entries[0] = (zipr_entry) {
        .name = arena,
        .csize = src->size - 8 - pos,
        // ISIZE: the length modulo 2^32, of the last member
        .usize = le32(trailer),
        .off = pos,
        .method = ZIPR_DEFLATE,
        .is_dir = false,
        .is_gzip = true,
        .first = 0
    };
    *out = z;
    return ZIPR_OK;
}

void zipr_free(zipr *z)
{
    free(z);
}

unsigned zipr_count(const zipr *z)
{
    return z->count;
}

// `path` without leading and trailing '/'
static size_t trim_path(const char **path)
{
    const char *p = *path;
    size_t      len;

    while (*p == '/')
        p++;
    len = strlen(p);
    while (len > 0 && p[len - 1] == '/')
        len--;
    *path = p;
    return len;
}

// the part of `name` below directory `dir`, NULL if it is not below it
static const char *below(const char *name, const char *dir, size_t dir_len)
{
    if (dir_len == 0)
        return name;
    if (strncasecmp(name, dir, dir_len) != 0 || name[dir_len] != '/')
        return NULL;
    return name + dir_len + 1;
}

zipr_err zipr_find(const zipr *z, const char *path, const zipr_entry **entry, bool *is_dir)
{
    size_t len = trim_path(&path);

    *entry = NULL;
    *is_dir = true;
    if (len == 0)
        return ZIPR_OK;

    for (unsigned i = 0; i < z->count; i++) {
        const char *n = z->entries[i].name;
        if (strncasecmp(n, path, len) == 0 && n[len] == 0) {
            *entry = &z->entries[i];
            *is_dir = z->entries[i].is_dir;
            return ZIPR_OK;
        }
    }
    for (unsigned i = 0; i < z->count; i++) {
        if (below(z->entries[i].name, path, len) != NULL)
            return ZIPR_OK;
    }
    return ZIPR_NOT_FOUND;
}

bool zipr_dir_next(const zipr *z, const char *dir, unsigned *iter, char *name, size_t name_size,
    const zipr_entry **entry, bool *is_dir)
{
    size_t   dir_len = trim_path(&dir);
    unsigned depth = dir_len > 0;

    for (size_t i = 0; i < dir_len; i++)
        depth += dir[i] == '/';
    // nothing is listed below ZIPR_MAX_DEPTH directories
    if (depth > ZIPR_MAX_DEPTH) {
        *iter = z->count;
        return false;
    }

    for (unsigned i = *iter; i < z->count; i++) {
        const zipr_entry *en = &z->entries[i];
        const char       *rest = below(en->name, dir, dir_len);
        const char       *slash;
        size_t            clen;
        bool              child_dir;

        if (rest == NULL || *rest == 0)
            continue;
        slash = strchr(rest, '/');
        clen = slash != NULL ? (size_t)(slash - rest) : strlen(rest);
        child_dir = slash != NULL || en->is_dir;
        if (clen >= name_size)
            continue;

        // a directory shows once, whatever number of entries are below it
        if (child_dir && !((en->first >> depth) & 1))
            continue;

        memcpy(name, rest, clen);
        name[clen] = 0;
        *entry = slash == NULL ? en : NULL;
        *is_dir = child_dir;
        *iter = i + 1;
        return true;
    }
    *iter = z->count;
    return false;
}

size_t zipr_container_split(const char *path, bool *gzip)
{
    return zipr_container_next(path, 0, gzip);
}

size_t zipr_container_next(const char *path, size_t from, bool *gzip)
{
    size_t start = from;

    for (size_t i = from;; i++) {
        if (path[i] == '/' || path[i] == 0) {
            size_t len = i - start;
            if (len > 4 && strncasecmp(path + i - 4, ".zip", 4) == 0) {
                *gzip = false;
                return i;
            }
            if (len > 3 && strncasecmp(path + i - 3, ".gz", 3) == 0) {
                *gzip = true;
                return i;
            }
            if (path[i] == 0)
                return 0;
            start = i + 1;
        }
    }
}

struct zipr_stream {
    zipr_src src;
    uint8_t  method;
    uint32_t data_off;
    uint32_t csize;
    uint32_t usize;
    // position in the uncompressed data
    uint32_t pos;
    // deflate only
    zinf          *inf;
    uint32_t       cin;
    uint32_t       in_pos, in_len;
    const uint8_t *pend;
    size_t         pend_len;
    bool           done;
    bool           gzip;
    // a read failed part way: the inflater is not at `pos` any more
    bool broken;
    uint8_t        in[IN_BUF_LEN];
};

zipr_err zipr_stream_open(const zipr_src *src, const zipr_entry *entry, zipr_stream **out)
{
    zipr_stream *s;
    uint8_t      lh[LOCAL_LEN];
    uint32_t     data_off = entry->off;

    *out = NULL;
    if (entry->is_dir)
        return ZIPR_NOT_FOUND;
    if (entry->method != ZIPR_STORED && entry->method != ZIPR_DEFLATE)
        return ZIPR_UNSUPPORTED;

    if (!entry->is_gzip) {
        if (entry->off > src->size || src->size - entry->off < LOCAL_LEN)
            return ZIPR_BAD;
        if (!src->read_at(src->ctx, entry->off, lh, LOCAL_LEN))
            return ZIPR_IO;
        if (lh[0] != 'P' || lh[1] != 'K' || lh[2] != 3 || lh[3] != 4)
            return ZIPR_BAD;
        // name and extra field; the sum must not wrap
        uint32_t var = (uint32_t)le16(lh + 26) + le16(lh + 28);
        if (var > src->size - entry->off - LOCAL_LEN)
            return ZIPR_BAD;
        data_off = entry->off + LOCAL_LEN + var;
    }
    if (data_off > src->size || entry->csize > src->size - data_off)
        return ZIPR_BAD;
    if (entry->method == ZIPR_STORED && entry->csize != entry->usize)
        return ZIPR_BAD;

    s = ZIPR_MALLOC(sizeof(*s));
    if (s == NULL)
        return ZIPR_NO_MEM;
    memset(s, 0, offsetof(zipr_stream, in));
    s->src = *src;
    s->method = entry->method;
    s->data_off = data_off;
    s->csize = entry->csize;
    s->usize = entry->usize;
    s->gzip = entry->is_gzip;
    if (s->method == ZIPR_DEFLATE) {
        s->inf = zinf_new();
        if (s->inf == NULL) {
            free(s);
            return ZIPR_NO_MEM;
        }
    }
    *out = s;
    return ZIPR_OK;
}

// One step of the inflater: more output in s->pend, or the end.
static zipr_err stream_step(zipr_stream *s)
{
    size_t   in_avail, out_len = 0;
    zinf_res r;

    if (s->in_pos == s->in_len && s->cin < s->csize) {
        uint32_t n = s->csize - s->cin < IN_BUF_LEN ? s->csize - s->cin : IN_BUF_LEN;
        if (!s->src.read_at(s->src.ctx, s->data_off + s->cin, s->in, n))
            return ZIPR_IO;
        s->cin += n;
        s->in_pos = 0;
        s->in_len = n;
    }

    in_avail = s->in_len - s->in_pos;
    size_t used = in_avail;
    r = zinf_run(s->inf, s->in + s->in_pos, &used, s->cin < s->csize, &s->pend, &out_len);
    if (r == ZINF_ERR || used > in_avail)
        return ZIPR_BAD;
    s->in_pos += (uint32_t)used;
    s->pend_len = out_len;
    if (r == ZINF_DONE) {
        s->done = true;
        // A .gz may hold several members one after the other, and only the
        // first was read here: say so, the data would be the wrong file.
        if (s->gzip && (s->in_len - s->in_pos) + (s->csize - s->cin) > 0)
            return ZIPR_UNSUPPORTED;
    }
    // no input left, nothing produced and not finished: the data is cut short
    else if (out_len == 0 && used == 0 && in_avail == 0 && s->cin >= s->csize)
        return ZIPR_BAD;
    return ZIPR_OK;
}

// `buf` NULL drops the data
static zipr_err stream_take(zipr_stream *s, uint8_t *buf, uint32_t len, uint32_t *got)
{
    uint32_t n = 0;

    if (len > s->usize - s->pos)
        len = s->usize - s->pos;

    if (s->method == ZIPR_STORED) {
        if (len > 0 && buf != NULL && !s->src.read_at(s->src.ctx, s->data_off + s->pos, buf, len))
            return ZIPR_IO;
        s->pos += len;
        *got = len;
        return ZIPR_OK;
    }

    while (n < len) {
        if (s->pend_len == 0) {
            zipr_err res;
            // the stream ended before the length the directory gives
            if (s->done)
                res = ZIPR_BAD;
            else if (buf == NULL && s->src.expired != NULL && s->src.expired(s->src.ctx))
                res = ZIPR_IO;
            else
                res = stream_step(s);
            if (res != ZIPR_OK) {
                // `n` bytes have left the inflater and `pos` does not show it
                s->broken = true;
                return res;
            }
            continue;
        }
        size_t c = s->pend_len < len - n ? s->pend_len : len - n;
        if (buf != NULL)
            memcpy(buf + n, s->pend, c);
        s->pend += c;
        s->pend_len -= c;
        n += (uint32_t)c;
    }
    s->pos += n;
    *got = n;
    // The length of a .gz is the last four bytes of the file, which says
    // little: at that length the data must end too. If it goes on, the
    // length is wrong or the file has more members than one.
    if (s->gzip && s->pos == s->usize) {
        while (!s->done && s->pend_len == 0) {
            zipr_err res = stream_step(s);
            if (res != ZIPR_OK) {
                s->broken = true;
                return res;
            }
        }
        if (s->pend_len > 0) {
            s->broken = true;
            return ZIPR_UNSUPPORTED;
        }
    }
    return ZIPR_OK;
}

// back to the start of the deflate data
static void stream_rewind(zipr_stream *s)
{
    zinf_reset(s->inf);
    s->pos = 0;
    s->cin = 0;
    s->in_pos = s->in_len = 0;
    s->pend_len = 0;
    s->done = false;
    s->broken = false;
}

zipr_err zipr_stream_read(zipr_stream *s, uint8_t *buf, uint32_t len, uint32_t *got)
{
    *got = 0;
    if (s->broken) {
        zipr_err res = zipr_stream_seek(s, s->pos);
        if (res != ZIPR_OK)
            return res;
    }
    return stream_take(s, buf, len, got);
}

zipr_err zipr_stream_seek(zipr_stream *s, uint32_t pos)
{
    uint32_t got;

    if (pos > s->usize)
        pos = s->usize;
    if (s->method == ZIPR_STORED) {
        s->pos = pos;
        return ZIPR_OK;
    }
    if (pos < s->pos || s->broken)
        stream_rewind(s);
    return stream_take(s, NULL, pos - s->pos, &got);
}

void zipr_stream_close(zipr_stream *s)
{
    if (s == NULL)
        return;
    zinf_free(s->inf);
    free(s);
}
