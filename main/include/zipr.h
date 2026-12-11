// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Read-only ZIP and gzip reader over any source that can read at an offset
// (a card file, an HTTP file). No hardware or ESP-IDF in here: it builds on
// the host for tests/test_zipr.c. The inflate step is behind zinf_*, with the
// ROM's tinfl on the ESP32 (zinf_tinfl.c) and zlib in the host tests.
//
// gzip: one member only (a file of several gives ZIPR_UNSUPPORTED when it is
// read), header up to 512 bytes. The length comes from the trailer; data that
// goes on after it is an error, the CRC is not checked.
// Limits: no ZIP64, no encryption, methods "stored" and "deflate" only, at
// most ZIPR_MAX_ENTRIES entries, names up to 255 bytes, at most
// ZIPR_MAX_DEPTH directories above a file (deeper entries are not listed).
//
// Treating an archive as a directory in a path follows Meatloaf
// (https://github.com/idolpx/meatloaf, James Johnston). No code is shared.

// The entry table and the central directory it is built from live in PSRAM;
// these bound both for a damaged or hostile archive.
#define ZIPR_MAX_ENTRIES 4096
#define ZIPR_MAX_CDIR    (1024u * 1024)
#define ZIPR_MAX_DEPTH    16
#define ZIPR_NAME_MAX    255

typedef struct {
    // Reads exactly `len` bytes at `pos`. False on an error or a short read.
    bool (*read_at)(void *ctx, uint32_t pos, uint8_t *buf, uint32_t len);
    void    *ctx;
    uint32_t size;
    // Optional. Asked while a seek inflates and drops data to get to its
    // place; true stops the seek with ZIPR_IO.
    bool (*expired)(void *ctx);
} zipr_src;

typedef enum {
    ZIPR_OK,
    ZIPR_IO,          // the source failed
    ZIPR_BAD,         // not an archive, or damaged
    ZIPR_UNSUPPORTED, // ZIP64, encrypted, other compression method
    ZIPR_NO_MEM,
    ZIPR_NOT_FOUND
} zipr_err;

// method numbers as in the ZIP format; ZIPR_OTHER marks an entry that is
// listed but cannot be read (encrypted, ZIP64 fields, unknown method)
#define ZIPR_STORED  0
#define ZIPR_DEFLATE 8
#define ZIPR_OTHER   255

typedef struct {
    // path inside the archive: '/' separated, no leading or trailing '/'
    const char *name;
    uint32_t    csize;
    uint32_t    usize;
    // local file header; for gzip the first byte of the deflate data
    uint32_t off;
    uint8_t  method;
    bool     is_dir;
    bool     is_gzip;
    // for zipr_dir_next: bit k is set if this is the first entry of the
    // archive under its directory k levels down
    uint32_t first;
} zipr_entry;

// the entry table of one archive; it keeps no reference to the source
typedef struct zipr zipr;

// Reads the central directory of a ZIP into a new table at `*out` (NULL on
// an error). Entries with unusable names are left out, not an error.
zipr_err zipr_open_zip(const zipr_src *src, zipr **out);
// a .gz file as an archive with the one entry `name`; only the header and
// the trailer are read here, so a damaged body shows up when it is read
zipr_err zipr_open_gzip(const zipr_src *src, const char *name, zipr **out);
// NULL is allowed
void     zipr_free(zipr *z);
// entries in the table, directories included
unsigned zipr_count(const zipr *z);

// Looks up `path` without regard to case. "" and "/" are the root directory.
// A directory that exists only as part of other names has `*entry` NULL.
zipr_err zipr_find(const zipr *z, const char *path, const zipr_entry **entry, bool *is_dir);

// Lists directory `dir`. Start with `*iter` 0; false at the end. `*entry` is
// NULL for a directory with no entry of its own.
bool zipr_dir_next(const zipr *z, const char *dir, unsigned *iter, char *name, size_t name_size,
    const zipr_entry **entry, bool *is_dir);

// Finds the first part of `path` that names an archive by its ending (".zip",
// ".gz", any case). Returns the length of the path up to the end of that
// part, 0 if there is none. What follows is the path inside the archive.
size_t zipr_container_split(const char *path, bool *gzip);
// the same, looking only at the parts from offset `from` (the start of a
// part) on: for when the first such name turned out to be a directory
size_t zipr_container_next(const char *path, size_t from, bool *gzip);

typedef struct zipr_stream zipr_stream;

// Opens a file entry for reading. ZIPR_NOT_FOUND for a directory,
// ZIPR_UNSUPPORTED for ZIPR_OTHER. `src->ctx` must stay valid until
// zipr_stream_close; `src` itself is copied.
zipr_err zipr_stream_open(const zipr_src *src, const zipr_entry *entry, zipr_stream **out);
// `*got` is 0 at the end of the entry. After an error the next read seeks
// back to the last good position first, so a retry gets the right data.
zipr_err zipr_stream_read(zipr_stream *s, uint8_t *buf, uint32_t len, uint32_t *got);
// A position past the end is clamped to it. Backwards in a compressed entry
// starts again from its beginning; forwards inflates and drops the data.
zipr_err zipr_stream_seek(zipr_stream *s, uint32_t pos);
// NULL is allowed
void     zipr_stream_close(zipr_stream *s);

// --- inflate back end ---

typedef struct zinf zinf;

typedef enum {
    ZINF_OK,
    ZINF_DONE,
    ZINF_ERR
} zinf_res;

// NULL when out of memory
zinf *zinf_new(void);
// back to the start of a new raw deflate stream
void  zinf_reset(zinf *z);
void  zinf_free(zinf *z);
// Takes up to `*in_len` bytes of raw deflate data and sets `*in_len` to the
// number used. `more` says that input exists beyond this buffer. The output
// is `*out_len` bytes at `*out`, valid until the next call. ZINF_DONE at the
// end of the deflate stream, ZINF_ERR for bad data.
zinf_res zinf_run(zinf *z, const uint8_t *in, size_t *in_len, bool more, const uint8_t **out, size_t *out_len);
