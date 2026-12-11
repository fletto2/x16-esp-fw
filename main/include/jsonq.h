// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>

// Picks one value out of a JSON document, as text for a BASIC program. It
// reads the document in place and allocates nothing. No hardware or ESP-IDF
// in here: it builds on the host for tests/test_jsonq.c.
//
// Path: member names and array indexes joined by '.', as in "MAIN.TEMP" or
// "LIST.0.NAME"; "LIST[0].NAME" is the same. An empty path is the whole
// document. Of two members with the same name the first one is found. A
// last part "#" gives the number of elements of an array or of
// members of an object. A name is matched exactly first, then without regard
// to case.
//
// Result: a string without its quotes and escapes; a number, true, false or
// null as written; an object or array as its JSON text without the white
// space between tokens. A carriage return ends it; a \n inside a string also
// becomes one, so a string can give several lines.
//
// `petscii`: the path is PETSCII (unshifted letters are lower case, shifted
// ones upper case) and so is the result. Otherwise both are ISO 8859-15.

typedef enum {
    JSONQ_OK,
    JSONQ_NOT_FOUND, // no such member or index
    JSONQ_BAD_JSON,  // the document is not JSON as a whole, or nested too deep
    JSONQ_BAD_PATH,  // empty part, trailing '.', unclosed '[', or a part over 127 bytes
    JSONQ_NO_ROOM,   // `out` too small; `*out_len` bytes were written
} jsonq_err;

// deepest nesting that is followed
#define JSONQ_MAX_DEPTH 32

// Writes the result, ended by a CR (0x0D) and not NUL-terminated, to `out`
// and its length to `*out_len`. `out` of `len + 16` bytes is always enough.
jsonq_err jsonq_select(const char *doc, size_t len, const char *path, bool petscii, char *out, size_t out_size,
    size_t *out_len);
