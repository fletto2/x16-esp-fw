// SPDX-License-Identifier: GPL-3.0-only
// Host test for dos/jsonq.c (gcc, ASan, UBSan): make -C tests
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jsonq.h"

static int fails, checks;

// the result as "text" (without the final CR), or "!<error number>"
static const char *sel(const char *doc, const char *path, bool petscii)
{
    static char out[512];
    size_t      len = strlen(doc), n = 0;
    // exact-size copies so ASan sees any read past the document or the buffer
    char       *d = malloc(len ? len : 1);
    char       *o = malloc(len + 16);
    jsonq_err   res;

    memcpy(d, doc, len);
    res = jsonq_select(d, len, path, petscii, o, len + 16, &n);
    if (res != JSONQ_OK) {
        snprintf(out, sizeof(out), "!%d", (int)res);
    } else if (n == 0 || o[n - 1] != '\r') {
        strcpy(out, "!noCR");
    } else {
        memcpy(out, o, n - 1);
        out[n - 1] = 0;
    }
    free(d);
    free(o);
    return out;
}

static void expect(int line, const char *doc, const char *path, bool petscii, const char *want)
{
    const char *got = sel(doc, path, petscii);

    checks++;
    if (strcmp(got, want) != 0) {
        fails++;
        printf("FAIL line %d: path \"%s\"\n  got  \"%s\"\n  want \"%s\"\n", line, path, got, want);
    }
}

#define ISO(doc, path, want) expect(__LINE__, doc, path, false, want)
#define PET(doc, path, want) expect(__LINE__, doc, path, true, want)

static const char DOC[] =
    "{ \"name\": \"Vera\", \"Name\": \"upper\", \"main\": { \"temp\": -12.5e1, \"ok\": true, \"none\": null },\n"
    "  \"list\": [ 10, \"two\", { \"k\": [ 1, 2, 3 ] }, [] ], \"empty\": {}, \"e\\u0041\\\"k\": \"esc\",\n"
    "  \"text\": \"a\\tb\\nc \\u00e9 \\u20ac \\ud83d\\ude00 caf\xC3\xA9 \xE2\x80\x9Cq\xE2\x80\x9D x_y\", \"0\": \"zero\" }";

int main(void)
{
    ISO(DOC, "name", "Vera");
    ISO(DOC, "Name", "upper");
    ISO(DOC, "NAME", "Vera"); // no exact match: the first one without regard to case
    ISO(DOC, "main.temp", "-12.5e1");
    ISO(DOC, "main.ok", "true");
    ISO(DOC, "main.none", "null");
    ISO(DOC, "main", "{\"temp\":-12.5e1,\"ok\":true,\"none\":null}");
    // white space between tokens goes, also line breaks; inside strings it stays
    ISO("{\"a\": {\n  \"b\": [1,\r\n 2],\t\"c\": \"x  y\"\n}}", "a", "{\"b\":[1,2],\"c\":\"x  y\"}");
    ISO("{\"a\": [\"Z\xC3\xBCrich\", \"\\\" q\"]}", "a", "[\"Z\xFCrich\",\"\\\" q\"]");
    ISO(DOC, "list.0", "10");
    ISO(DOC, "list[1]", "two");
    ISO(DOC, "list.2.k.2", "3");
    ISO(DOC, "list[2].k[0]", "1");
    ISO(DOC, "list[2][k][1]", "2");
    ISO(DOC, "list.#", "4");
    ISO(DOC, "list.2.k.#", "3");
    ISO(DOC, "list.3.#", "0");
    ISO(DOC, "empty.#", "0");
    ISO(DOC, "#", "8");
    ISO(DOC, "0", "zero");
    ISO(DOC, "eA\"k", "esc");
    ISO(DOC, "text", "a b\rc \xE9 \xA4 ? caf\xE9 \"q\" x_y");
    ISO(DOC, "list.4", "!1");
    ISO(DOC, "list.x", "!1");
    ISO(DOC, "nope", "!1");
    ISO(DOC, "name.x", "!1");
    ISO(DOC, "empty.x", "!1");
    ISO(DOC, "list.3.0", "!1");
    ISO(DOC, "main..temp", "!3");
    ISO(DOC, "main.", "!3");
    ISO(DOC, "list[1", "!3");
    ISO(DOC, "list[]", "!3");

    // PETSCII: unshifted letters are lower case, shifted are capitals
    PET(DOC, "NAME", "\xD6" "ERA");
    PET(DOC, "\xCE" "AME", "UPPER");
    PET(DOC, "MAIN.TEMP", "-12.5E1");
    PET(DOC, "MAIN.OK", "TRUE");
    PET(DOC, "LIST.2", "{\"K\":[1,2,3]}");
    PET(DOC, "TEXT", "A B\rC ? ? ? CAF? \"Q\" X\xA4Y");

    PET("{\"a_b\":1,\"c_d\":2}", "A\xDD" "B", "1");
    PET("{\"a_b\":1,\"c_d\":2}", "C\xA4" "D", "2");
    PET("{\"a_b\":1,\"c_d\":2}", "C_D", "2");

    // whole documents
    ISO("42", "", "42");
    ISO("  \"s\"  ", "", "s");
    ISO("\xEF\xBB\xBF[1]", "0", "1");
    ISO("[1,2]", "", "[1,2]");
    ISO("{\"a\":{\"b\":{\"c\":[[[\"deep\"]]]}}}", "a.b.c.0.0.0", "deep");

    // not JSON
    ISO("", "", "!2");
    ISO("   ", "a", "!2");
    ISO("{", "a", "!2");
    ISO("{\"a\"", "a", "!2");
    ISO("{\"a\":", "a", "!2");
    ISO("{\"a\":1", "b", "!2");
    ISO("{\"a\":1,}", "b", "!2");
    ISO("{\"a\" 1}", "a", "!2");
    ISO("{a:1}", "a", "!2");
    ISO("[1 2]", "1", "!2");
    ISO("[1,2", "5", "!2");
    ISO("\"open", "", "!2");
    ISO("\"bad \\x\"", "", "!2");
    ISO("\"bad \\u12\"", "", "!2");
    ISO("\"bad \\u12G4\"", "", "!2");
    ISO("\"ctl \n\"", "", "!2");
    ISO("tru", "", "!2");
    ISO("-", "", "!2");
    ISO("<html>", "", "!2");
    ISO("<html>", "a", "!2");
    ISO("10 REM BASIC", "a", "!2");
    // the whole document must be JSON, wherever the path leads
    ISO("{\"a\":1,\"b\":}", "a", "!2");
    ISO("{\"a\":1} x", "a", "!2");
    ISO("[1,2]]", "0", "!2");
    ISO("{\"a\":1}{\"a\":2}", "a", "!2");
    ISO("truefalse", "", "!2");
    ISO("nullx", "", "!2");
    ISO("[1.2.3]", "0", "!2");
    ISO("[--1]", "0", "!2");
    ISO("[+1]", "0", "!2");
    ISO("[1e]", "0", "!2");
    ISO("[.5]", "0", "!2");
    ISO("[01]", "0", "!2");
    ISO("[-0.5e+10,0,-0,1E5]", "0", "-0.5e+10");
    ISO("{\"a\":1,\"a\":2}", "a", "1");
    {
        // a NUL byte in a number
        static const char nul[] = "[1\0002]";
        char   out[32];
        size_t n;
        checks++;
        if (jsonq_select(nul, sizeof(nul) - 1, "", false, out, sizeof(out), &n) != JSONQ_BAD_JSON) {
            fails++;
            printf("FAIL NUL in number\n");
        }
    }
    // names outside ASCII: by their ISO 8859-15 byte, never by '?'
    ISO("{\"Z\xC3\xBCrich\":\"found\",\"other\":1}", "Z\xFCrich", "found");
    ISO("{\"Z\xC3\xBCrich\":\"found\",\"other\":1}", "Z?rich", "!1");
    ISO("{\"\xE2\x82\xAC\":5}", "\xA4", "5");
    ISO("{\"a\\u0000b\":\"nul\",\"a\":\"plain\"}", "a", "plain");
    PET("{\"Z\xC3\xBCrich\":\"found\",\"other\":1}", "\xDA?RICH", "!1");
    // ISO 8859-15 is not Latin-1 in eight places
    ISO("\"\\u00a4 \\u00bd \\u0152 \\u0161 \\u017e\"", "", "? ? \xBC \xA8 \xB8");
    // a lone surrogate, and broken UTF-8
    ISO("\"\\ud83d\"", "", "?");
    ISO("\"\xC3\"", "", "?");
    ISO("\"\x80\xFFz\"", "", "??z");

    // too deep
    {
        char deep[200];
        memset(deep, '[', 40);
        memset(deep + 40, ']', 40);
        deep[80] = 0;
        ISO(deep, "", "!2");
        memset(deep, '[', 30);
        memset(deep + 30, ']', 30);
        deep[60] = 0;
        ISO(deep, "0.0.#", "1");
    }
    // a key that does not fit the buffer is no match, and no overflow
    {
        char doc[400] = "{\"", path[200];
        memset(doc + 2, 'k', 300);
        strcpy(doc + 302, "\":1,\"z\":2}");
        ISO(doc, "z", "2");
        memset(path, 'k', 150);
        path[150] = 0;
        ISO(doc, path, "!3");
    }
    // a result buffer that is too small
    {
        char   out[4];
        size_t n;
        checks++;
        if (jsonq_select("\"abcdef\"", 8, "", false, out, sizeof(out), &n) != JSONQ_NO_ROOM) {
            fails++;
            printf("FAIL small buffer\n");
        }
    }
    // every prefix of the document, with several paths: no read out of bounds
    {
        static const char *const paths[] = { "", "name", "list.2.k.2", "text", "#", "zz", "list.#" };
        size_t full = strlen(DOC);
        for (size_t n = 0; n <= full; n++) {
            char *d = malloc(n ? n : 1), *o = malloc(n + 16);
            size_t got;
            memcpy(d, DOC, n);
            for (int p = 0; p < 7; p++)
                jsonq_select(d, n, paths[p], p & 1, o, n + 16, &got);
            free(d);
            free(o);
        }
        checks++;
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
