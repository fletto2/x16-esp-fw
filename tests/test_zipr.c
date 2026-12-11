// SPDX-License-Identifier: GPL-3.0-only
// Host test for dos/zipr.c (gcc, ASan, UBSan): make -C tests
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zlib.h>

#include "zipr.h"

static int fails, checks;

#define CHECK(c)                                                \
    do {                                                        \
        checks++;                                               \
        if (!(c)) {                                             \
            fails++;                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                       \
    } while (0)

typedef struct {
    uint8_t *data;
    uint32_t size;
    unsigned reads;
} mem;

static bool mem_read(void *ctx, uint32_t pos, uint8_t *buf, uint32_t len)
{
    mem *m = ctx;

    m->reads++;
    if (pos > m->size || len > m->size - pos)
        return false;
    memcpy(buf, m->data + pos, len);
    return true;
}

static mem load(const char *dir, const char *name)
{
    char  path[512];
    mem   m = { 0 };
    FILE *f;
    long  n;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "rb");
    if (f == NULL) {
        printf("cannot open %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    m.data = malloc(n > 0 ? (size_t)n : 1);
    m.size = (uint32_t)n;
    if (fread(m.data, 1, (size_t)n, f) != (size_t)n)
        exit(2);
    fclose(f);
    return m;
}

static zipr_src src_of(mem *m)
{
    return (zipr_src) { .read_at = mem_read, .ctx = m, .size = m->size };
}

// reads a whole entry in pieces of `step`
static uint8_t *slurp(const zipr_src *src, const zipr_entry *e, uint32_t step, zipr_err *err)
{
    zipr_stream *s;
    uint8_t     *out = malloc(e->usize + 1);
    uint32_t     pos = 0, got;

    *err = zipr_stream_open(src, e, &s);
    if (*err != ZIPR_OK) {
        free(out);
        return NULL;
    }
    for (;;) {
        *err = zipr_stream_read(s, out + pos, step < e->usize - pos ? step : e->usize - pos, &got);
        if (*err != ZIPR_OK || got == 0)
            break;
        pos += got;
    }
    zipr_stream_close(s);
    if (*err != ZIPR_OK || pos != e->usize) {
        if (*err == ZIPR_OK)
            *err = ZIPR_BAD;
        free(out);
        return NULL;
    }
    return out;
}

static bool has_child(const zipr *z, const char *dir, const char *want, bool want_dir)
{
    unsigned          it = 0, hits = 0;
    char              name[256];
    const zipr_entry *e;
    bool              is_dir;

    while (zipr_dir_next(z, dir, &it, name, sizeof(name), &e, &is_dir)) {
        if (strcmp(name, want) == 0 && is_dir == want_dir)
            hits++;
    }
    return hits == 1;
}

static unsigned count_children(const zipr *z, const char *dir)
{
    unsigned          it = 0, n = 0;
    char              name[256];
    const zipr_entry *e;
    bool              is_dir;

    while (zipr_dir_next(z, dir, &it, name, sizeof(name), &e, &is_dir))
        n++;
    return n;
}

static void test_basic(const char *dir)
{
    mem               m = load(dir, "basic.zip"), big = load(dir, "big.bin"), two = load(dir, "two.bin");
    zipr_src          src = src_of(&m);
    zipr             *z = NULL;
    const zipr_entry *e;
    bool              is_dir;
    zipr_err          err;
    uint8_t          *d;

    CHECK(zipr_open_zip(&src, &z) == ZIPR_OK);
    if (z == NULL)
        return;
    // "../evil.txt" and "a/./b.txt" are not listed
    CHECK(zipr_count(z) == 8);
    CHECK(zipr_find(z, "evil.txt", &e, &is_dir) == ZIPR_NOT_FOUND);
    CHECK(zipr_find(z, "../evil.txt", &e, &is_dir) == ZIPR_NOT_FOUND);
    CHECK(zipr_find(z, "a", &e, &is_dir) == ZIPR_NOT_FOUND);

    // lookup: case, slashes, root
    CHECK(zipr_find(z, "hello.prg", &e, &is_dir) == ZIPR_OK && e != NULL && !is_dir && e->usize == 7);
    CHECK(zipr_find(z, "/HELLO.PRG", &e, &is_dir) == ZIPR_OK && e != NULL);
    CHECK(zipr_find(z, "", &e, &is_dir) == ZIPR_OK && e == NULL && is_dir);
    CHECK(zipr_find(z, "/", &e, &is_dir) == ZIPR_OK && e == NULL && is_dir);
    CHECK(zipr_find(z, "GAMES", &e, &is_dir) == ZIPR_OK && e != NULL && is_dir);
    CHECK(zipr_find(z, "games/", &e, &is_dir) == ZIPR_OK && is_dir);
    CHECK(zipr_find(z, "DOCS", &e, &is_dir) == ZIPR_OK && e == NULL && is_dir);
    CHECK(zipr_find(z, "docs/deep/er", &e, &is_dir) == ZIPR_OK && e == NULL && is_dir);
    CHECK(zipr_find(z, "doc", &e, &is_dir) == ZIPR_NOT_FOUND);
    CHECK(zipr_find(z, "hello.prgx", &e, &is_dir) == ZIPR_NOT_FOUND);
    CHECK(zipr_find(z, "hello", &e, &is_dir) == ZIPR_NOT_FOUND);
    CHECK(zipr_find(z, "games/sub/two.prg", &e, &is_dir) == ZIPR_OK && e != NULL && e->usize == 70000);

    // listings
    CHECK(count_children(z, "") == 5);
    CHECK(has_child(z, "", "HELLO.PRG", false));
    CHECK(has_child(z, "", "big.bin", false));
    CHECK(has_child(z, "", "empty.txt", false));
    CHECK(has_child(z, "", "Games", true));
    CHECK(has_child(z, "/", "docs", true));
    CHECK(count_children(z, "games") == 2);
    CHECK(has_child(z, "GAMES/", "One.prg", false));
    CHECK(has_child(z, "games", "Sub", true));
    CHECK(count_children(z, "docs") == 2);
    CHECK(has_child(z, "docs", "deep", true));
    CHECK(count_children(z, "docs/deep") == 1);
    CHECK(count_children(z, "docs/deep/er") == 1);
    CHECK(count_children(z, "nothere") == 0);
    CHECK(count_children(z, "hello.prg") == 0);

    // contents, in several read sizes
    CHECK(zipr_find(z, "big.bin", &e, &is_dir) == ZIPR_OK && e != NULL && e->method == ZIPR_DEFLATE);
    if (e != NULL) {
        static const uint32_t steps[] = { 1, 7, 2048, 32768, 100000, 400000 };
        for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            // one byte at a time over 300 KB is slow under ASan: do the start only
            if (steps[i] == 1)
                continue;
            d = slurp(&src, e, steps[i], &err);
            CHECK(d != NULL && e->usize == big.size && memcmp(d, big.data, big.size) == 0);
            free(d);
        }

        // seek: forwards, backwards, to the end, past the end
        zipr_stream *s;
        uint8_t      b[100];
        uint32_t     got;
        static const uint32_t at[] = { 250000, 10, 10, 299990, 0, 150000, 149999, 300000, 5 };
        CHECK(zipr_stream_open(&src, e, &s) == ZIPR_OK);
        for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
            uint32_t want = at[i] + 100 <= big.size ? 100 : big.size - at[i];
            CHECK(zipr_stream_seek(s, at[i]) == ZIPR_OK);
            CHECK(zipr_stream_read(s, b, 100, &got) == ZIPR_OK && got == want);
            CHECK(memcmp(b, big.data + at[i], want) == 0);
        }
        CHECK(zipr_stream_seek(s, 999999) == ZIPR_OK);
        CHECK(zipr_stream_read(s, b, 100, &got) == ZIPR_OK && got == 0);
        // byte by byte across an input-buffer refill
        CHECK(zipr_stream_seek(s, 0) == ZIPR_OK);
        for (uint32_t i = 0; i < 6000; i++) {
            if (zipr_stream_read(s, b, 1, &got) != ZIPR_OK || got != 1 || b[0] != big.data[i]) {
                CHECK(!"byte read");
                break;
            }
        }
        zipr_stream_close(s);
    }

    CHECK(zipr_find(z, "Games/Sub/Two.prg", &e, &is_dir) == ZIPR_OK && e != NULL && e->method == ZIPR_STORED);
    if (e != NULL) {
        zipr_stream *s;
        uint8_t      b[50];
        uint32_t     got;
        d = slurp(&src, e, 4096, &err);
        CHECK(d != NULL && memcmp(d, two.data, two.size) == 0);
        free(d);
        CHECK(zipr_stream_open(&src, e, &s) == ZIPR_OK);
        CHECK(zipr_stream_seek(s, 69990) == ZIPR_OK);
        CHECK(zipr_stream_read(s, b, 50, &got) == ZIPR_OK && got == 10 && memcmp(b, two.data + 69990, 10) == 0);
        CHECK(zipr_stream_seek(s, 3) == ZIPR_OK);
        CHECK(zipr_stream_read(s, b, 50, &got) == ZIPR_OK && got == 50 && memcmp(b, two.data + 3, 50) == 0);
        zipr_stream_close(s);
    }

    CHECK(zipr_find(z, "empty.txt", &e, &is_dir) == ZIPR_OK && e != NULL && e->usize == 0);
    if (e != NULL) {
        d = slurp(&src, e, 100, &err);
        CHECK(d != NULL);
        free(d);
    }
    CHECK(zipr_find(z, "docs/readme.txt", &e, &is_dir) == ZIPR_OK && e != NULL);
    if (e != NULL) {
        d = slurp(&src, e, 3, &err);
        CHECK(d != NULL && memcmp(d, "read me", 7) == 0);
        free(d);
    }
    // a directory has no stream
    CHECK(zipr_find(z, "Games", &e, &is_dir) == ZIPR_OK && e != NULL);
    if (e != NULL) {
        zipr_stream *s;
        CHECK(zipr_stream_open(&src, e, &s) == ZIPR_NOT_FOUND);
    }

    zipr_free(z);
    free(m.data);
    free(big.data);
    free(two.data);
}

static void test_others(const char *dir)
{
    mem               m = load(dir, "comment.zip");
    zipr_src          src = src_of(&m);
    zipr             *z = NULL;
    const zipr_entry *e;
    bool              is_dir;
    zipr_err          err;
    uint8_t          *d;

    // end record behind a long comment that holds a fake one
    CHECK(zipr_open_zip(&src, &z) == ZIPR_OK);
    if (z != NULL) {
        CHECK(zipr_count(z) == 1);
        CHECK(zipr_find(z, "A.TXT", &e, &is_dir) == ZIPR_OK && e != NULL);
        if (e != NULL) {
            d = slurp(&src, e, 5, &err);
            CHECK(d != NULL && memcmp(d, "with comment", 12) == 0);
            free(d);
        }
        zipr_free(z);
    }
    free(m.data);

    m = load(dir, "empty.zip");
    src = src_of(&m);
    CHECK(zipr_open_zip(&src, &z) == ZIPR_OK);
    if (z != NULL) {
        CHECK(zipr_count(z) == 0 && count_children(z, "") == 0);
        CHECK(zipr_find(z, "", &e, &is_dir) == ZIPR_OK && is_dir);
        CHECK(zipr_find(z, "x", &e, &is_dir) == ZIPR_NOT_FOUND);
        zipr_free(z);
    }
    free(m.data);

    m = load(dir, "encrypted.zip");
    src = src_of(&m);
    CHECK(zipr_open_zip(&src, &z) == ZIPR_OK);
    if (z != NULL) {
        zipr_stream *s;
        CHECK(zipr_find(z, "a.txt", &e, &is_dir) == ZIPR_OK && e != NULL && e->method == ZIPR_OTHER);
        if (e != NULL)
            CHECK(zipr_stream_open(&src, e, &s) == ZIPR_UNSUPPORTED);
        zipr_free(z);
    }
    free(m.data);

    // not archives
    m = load(dir, "big.bin");
    src = src_of(&m);
    CHECK(zipr_open_zip(&src, &z) == ZIPR_BAD && z == NULL);
    CHECK(zipr_open_gzip(&src, "x", &z) == ZIPR_BAD && z == NULL);
    src.size = 5;
    CHECK(zipr_open_zip(&src, &z) == ZIPR_BAD);
    CHECK(zipr_open_gzip(&src, "x", &z) == ZIPR_BAD);
    src.size = 0;
    CHECK(zipr_open_zip(&src, &z) == ZIPR_BAD);

    mem g = load(dir, "plain.gz");
    src = src_of(&g);
    CHECK(zipr_open_gzip(&src, "PLAIN", &z) == ZIPR_OK);
    if (z != NULL) {
        CHECK(zipr_count(z) == 1 && has_child(z, "", "PLAIN", false));
        CHECK(zipr_find(z, "plain", &e, &is_dir) == ZIPR_OK && e != NULL && e->usize == m.size);
        if (e != NULL) {
            d = slurp(&src, e, 5000, &err);
            CHECK(d != NULL && memcmp(d, m.data, m.size) == 0);
            free(d);
        }
        zipr_free(z);
    }
    CHECK(zipr_open_gzip(&src, "", &z) == ZIPR_BAD);
    free(g.data);
    free(m.data);

    g = load(dir, "noname.gz");
    src = src_of(&g);
    CHECK(zipr_open_gzip(&src, "T", &z) == ZIPR_OK);
    if (z != NULL) {
        CHECK(zipr_find(z, "t", &e, &is_dir) == ZIPR_OK && e != NULL && e->usize == 4);
        if (e != NULL) {
            d = slurp(&src, e, 1, &err);
            CHECK(d != NULL && memcmp(d, "tiny", 4) == 0);
            free(d);
        }
        zipr_free(z);
    }
    free(g.data);
}

// opens whatever `m` holds and reads everything it lists; must not crash,
// read out of bounds or loop, whatever the bytes are
static void exercise(mem *m, bool gz)
{
    zipr_src src = src_of(m);
    zipr    *z = NULL;
    char     name[256];
    unsigned it = 0;
    const zipr_entry *e;
    bool     is_dir;

    if ((gz ? zipr_open_gzip(&src, "X", &z) : zipr_open_zip(&src, &z)) != ZIPR_OK)
        return;
    while (zipr_dir_next(z, "", &it, name, sizeof(name), &e, &is_dir)) {
        zipr_stream *s;
        uint8_t      buf[4096];
        uint32_t     got, total = 0;

        if (e == NULL || zipr_stream_open(&src, e, &s) != ZIPR_OK)
            continue;
        // damaged sizes can claim gigabytes: stop after a few MB
        while (zipr_stream_read(s, buf, sizeof(buf), &got) == ZIPR_OK && got != 0 && total < 4000000)
            total += got;
        zipr_stream_seek(s, 100);
        zipr_stream_read(s, buf, 10, &got);
        zipr_stream_close(s);
    }
    zipr_free(z);
}

static uint32_t rnd_state = 12345;

static uint32_t rnd(void)
{
    rnd_state = rnd_state * 1664525u + 1013904223u;
    return rnd_state >> 8;
}

static void test_damage(const char *dir)
{
    static const char *const files[] = { "comment.zip", "basic.zip", "noname.gz", "plain.gz" };

    for (unsigned f = 0; f < 4; f++) {
        mem  m = load(dir, files[f]);
        bool gz = f >= 2;
        uint32_t full = m.size;

        // every length for the small ones, a spread for the large ones
        for (uint32_t len = 0; len < full; len += (full > 10000 ? 997 : 1)) {
            mem cut = { .data = malloc(len ? len : 1), .size = len };
            memcpy(cut.data, m.data, len);
            exercise(&cut, gz);
            free(cut.data);
        }
        // flipped bytes, mostly near the end where the directory is
        for (int round = 0; round < 1500; round++) {
            mem bad = { .data = malloc(full), .size = full };
            memcpy(bad.data, m.data, full);
            int n = 1 + (int)(rnd() % 4);
            for (int i = 0; i < n; i++) {
                uint32_t span = (round & 1) ? full : (full < 600 ? full : 600);
                uint32_t pos = full - 1 - rnd() % span;
                bad.data[pos] = (uint8_t)rnd();
            }
            exercise(&bad, gz);
            free(bad.data);
        }
        free(m.data);
    }
    checks++;
}

static void test_split(void)
{
    bool gz = true;

    CHECK(zipr_container_split("/GAMES/PACK.ZIP/A.PRG", &gz) == 15 && !gz);
    CHECK(zipr_container_split("/pack.zip", &gz) == 9 && !gz);
    CHECK(zipr_container_split("PACK.Zip/", &gz) == 8 && !gz);
    CHECK(zipr_container_split("/A.PRG.GZ/A.PRG", &gz) == 9 && gz);
    CHECK(zipr_container_split("/x.gz", &gz) == 5 && gz);
    // the first one counts
    CHECK(zipr_container_split("/A.ZIP/B.ZIP/C", &gz) == 6 && !gz);
    CHECK(zipr_container_split("/GAMES/A.PRG", &gz) == 0);
    CHECK(zipr_container_next("/A.ZIP/B.GZ/C", 7, &gz) == 11 && gz);
    CHECK(zipr_container_next("/A.ZIP/B/C", 7, &gz) == 0);
    CHECK(zipr_container_split("", &gz) == 0);
    CHECK(zipr_container_split("/", &gz) == 0);
    // an ending alone is not a name
    CHECK(zipr_container_split("/.zip/A", &gz) == 0);
    CHECK(zipr_container_split("/.gz", &gz) == 0);
    CHECK(zipr_container_split("/ZIP/GZ/A.ZIPX", &gz) == 0);
}

static void test_dirs(const char *dir)
{
    mem      m = load(dir, "dup.zip");
    zipr_src src = src_of(&m);
    zipr    *z = NULL;

    CHECK(zipr_open_zip(&src, &z) == ZIPR_OK);
    if (z != NULL) {
        CHECK(count_children(z, "") == 4);
        CHECK(has_child(z, "", "d", true) && has_child(z, "", "x", true) && has_child(z, "", "x", false));
        CHECK(has_child(z, "", "p", true));
        CHECK(count_children(z, "D") == 2 && count_children(z, "x") == 1);
        CHECK(count_children(z, "p") == 2 && has_child(z, "P", "q", true) && has_child(z, "p", "z.txt", false));
        CHECK(count_children(z, "p/q") == 2 && has_child(z, "p/Q", "r", true) && has_child(z, "p/q", "t.txt", false));
        CHECK(count_children(z, "p/q/r") == 2);
        zipr_free(z);
    }
    free(m.data);

    m = load(dir, "many.zip");
    src = src_of(&m);
    z = NULL;
    CHECK(zipr_open_zip(&src, &z) == ZIPR_OK);
    if (z != NULL) {
        CHECK(zipr_count(z) == 3900 && count_children(z, "") == 1950);
        zipr_free(z);
    }
    free(m.data);

    m = load(dir, "deep.zip");
    src = src_of(&m);
    z = NULL;
    CHECK(zipr_open_zip(&src, &z) == ZIPR_OK);
    if (z != NULL) {
        const zipr_entry *e;
        bool              is_dir;
        CHECK(zipr_count(z) == 2 && count_children(z, "") == 2);
        CHECK(zipr_find(z, "a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/in.txt", &e, &is_dir) == ZIPR_OK && e != NULL);
        CHECK(count_children(z, "a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a") == 1);
        CHECK(zipr_find(z, "b", &e, &is_dir) == ZIPR_NOT_FOUND);
        zipr_free(z);
    }
    free(m.data);
}

// one gzip member with `n` bytes of text; `name_len` > 0 adds a FNAME field
static size_t gz_member(uint8_t *out, size_t out_size, const uint8_t *data, size_t n, size_t name_len)
{
    z_stream  zs = { 0 };
    gz_header gh = { 0 };
    static Bytef fname[1024];

    deflateInit2(&zs, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY);
    if (name_len > 0) {
        memset(fname, 'n', name_len);
        fname[name_len] = 0;
        gh.name = fname;
        deflateSetHeader(&zs, &gh);
    }
    zs.next_in = (Bytef *)data;
    zs.avail_in = (uInt)n;
    zs.next_out = out;
    zs.avail_out = (uInt)out_size;
    deflate(&zs, Z_FINISH);
    deflateEnd(&zs);
    return out_size - zs.avail_out;
}

typedef struct {
    mem      m;
    int      fail_in;
    unsigned calls;
} flaky;

// fails once, at read number `fail_in`
static bool flaky_read(void *ctx, uint32_t pos, uint8_t *buf, uint32_t len)
{
    flaky *f = ctx;

    if (f->fail_in > 0 && --f->fail_in == 0)
        return false;
    return mem_read(&f->m, pos, buf, len);
}

// a source of almost 4 GB with one local header near its end
static bool far_read(void *ctx, uint32_t pos, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    memset(buf, 0x55, len);
    if (pos == 0xFFFF0000u && len == 30) {
        static const uint8_t lh[30] = { 'P', 'K', 3, 4, [26] = 0xFF, 0xFF, 0xFF, 0xFF };
        memcpy(buf, lh, 30);
    }
    return true;
}

static bool never(void *ctx)
{
    (void)ctx;
    return true;
}

static const zipr_entry *gz_entry(const zipr *z)
{
    const zipr_entry *e = NULL;
    bool              is_dir;

    zipr_find(z, "X", &e, &is_dir);
    return e;
}

static void test_review(void)
{
    static uint8_t text[100000], gz[220000], back[100000];
    zipr          *z;
    zipr_stream   *st;
    uint32_t       got;
    size_t         n;

    for (size_t i = 0; i < sizeof(text); i++)
        text[i] = (uint8_t)((i * 7 + (i >> 8) * 13 + (rnd() & 3)) & 0xFF);

    // a second member after the first: refused, not read as the wrong file
    n = gz_member(gz, sizeof(gz), text, 5000, 0);
    n += gz_member(gz + n, sizeof(gz) - n, text, 300, 0);
    {
        mem      m = { .data = gz, .size = (uint32_t)n };
        zipr_src src = src_of(&m);
        zipr_err res;
        CHECK(zipr_open_gzip(&src, "X", &z) == ZIPR_OK);
        CHECK(zipr_stream_open(&src, gz_entry(z), &st) == ZIPR_OK);
        res = zipr_stream_read(st, back, 300, &got);
        CHECK(res == ZIPR_UNSUPPORTED);
        // and the other way round: the data ends before the length
        zipr_stream_close(st);
        zipr_free(z);
        n = gz_member(gz, sizeof(gz), text, 300, 0);
        n += gz_member(gz + n, sizeof(gz) - n, text, 5000, 0);
        m.size = (uint32_t)n;
        src = src_of(&m);
        CHECK(zipr_open_gzip(&src, "X", &z) == ZIPR_OK);
        CHECK(zipr_stream_open(&src, gz_entry(z), &st) == ZIPR_OK);
        res = zipr_stream_read(st, back, 5000, &got);
        CHECK(res != ZIPR_OK);
        zipr_stream_close(st);
        zipr_free(z);
    }

    // header of 512 bytes is read, of 513 is said to be unsupported
    for (int extra = 0; extra < 2; extra++) {
        n = gz_member(gz, sizeof(gz), text, 4000, 501 + (size_t)extra);
        mem      m = { .data = gz, .size = (uint32_t)n };
        zipr_src src = src_of(&m);
        zipr_err res = zipr_open_gzip(&src, "X", &z);
        CHECK(res == (extra ? ZIPR_UNSUPPORTED : ZIPR_OK));
        if (res == ZIPR_OK) {
            CHECK(zipr_stream_open(&src, gz_entry(z), &st) == ZIPR_OK);
            CHECK(zipr_stream_read(st, back, 4000, &got) == ZIPR_OK && got == 4000 && memcmp(back, text, 4000) == 0);
            zipr_stream_close(st);
            zipr_free(z);
        }
    }

    // a read of the source fails once: what is read after it is the right data
    n = gz_member(gz, sizeof(gz), text, sizeof(text), 0);
    for (int fail_in = 2; fail_in <= 4; fail_in++) {
        flaky    f = { .m = { .data = gz, .size = (uint32_t)n } };
        zipr_src src = { .read_at = flaky_read, .ctx = &f, .size = (uint32_t)n };
        zipr_err res;
        CHECK(zipr_open_gzip(&src, "X", &z) == ZIPR_OK);
        CHECK(zipr_stream_open(&src, gz_entry(z), &st) == ZIPR_OK);
        CHECK(zipr_stream_read(st, back, 1000, &got) == ZIPR_OK && got == 1000);
        f.fail_in = fail_in;
        res = zipr_stream_read(st, back, 60000, &got);
        CHECK(res == ZIPR_IO);
        f.fail_in = 0;
        CHECK(zipr_stream_read(st, back, 5000, &got) == ZIPR_OK && got == 5000 && memcmp(back, text + 1000, 5000) == 0);
        f.fail_in = fail_in;
        res = zipr_stream_read(st, back, 60000, &got);
        f.fail_in = 0;
        CHECK(res == ZIPR_IO && zipr_stream_seek(st, 20000) == ZIPR_OK);
        CHECK(zipr_stream_read(st, back, 5000, &got) == ZIPR_OK && got == 5000 && memcmp(back, text + 20000, 5000) == 0);

        // a seek that runs out of time
        src.expired = never;
        zipr_stream_close(st);
        CHECK(zipr_stream_open(&src, gz_entry(z), &st) == ZIPR_OK);
        CHECK(zipr_stream_seek(st, 90000) == ZIPR_IO);
        CHECK(zipr_stream_seek(st, 0) == ZIPR_OK);
        CHECK(zipr_stream_read(st, back, 5000, &got) == ZIPR_OK && got == 5000 && memcmp(back, text, 5000) == 0);
        zipr_stream_close(st);
        zipr_free(z);
    }

    // name and extra lengths that would wrap the data offset
    {
        zipr_src   src = { .read_at = far_read, .size = 0xFFFFFFF0u };
        zipr_entry e = { .name = "x", .csize = 16, .usize = 16, .off = 0xFFFF0000u, .method = ZIPR_STORED };
        st = NULL;
        CHECK(zipr_stream_open(&src, &e, &st) == ZIPR_BAD && st == NULL);
    }
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "fix";

    test_split();

    test_basic(dir);
    test_others(dir);
    test_damage(dir);
    test_dirs(dir);
    test_review();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
