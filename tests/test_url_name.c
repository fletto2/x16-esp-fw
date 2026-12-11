// SPDX-License-Identifier: GPL-3.0-only
// Host test for dos/url_name.c (gcc, ASan, UBSan): make -C tests
#include <stdio.h>
#include <string.h>

#include "url_name.h"

static int fails, checks;

#define CHECK(c)                                                 \
    do {                                                         \
        checks++;                                                \
        if (!(c)) {                                              \
            fails++;                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);  \
        }                                                        \
    } while (0)

static void expect(const char *name, url_name_res res, const char *want, int known)
{
    char        url[64];
    const char *opts = NULL;
    bool        ck = false;
    url_name_res r = url_name_parse(name, url, sizeof(url), &opts, &ck);

    checks++;
    if (r != res || (r == URL_NAME_OK && (strcmp(url, want) != 0 || (known >= 0 && ck != (known != 0))))) {
        fails++;
        printf("FAIL \"%s\": res %d url \"%s\" known %d\n", name, (int)r, r == URL_NAME_OK ? url : "", (int)ck);
    }
}

int main(void)
{
    char        url[64], small[20];
    const char *opts;
    bool        ck;

    // not URLs
    expect("GAME.PRG", URL_NAME_NONE, "", -1);
    expect("HTTP", URL_NAME_NONE, "", -1);
    expect("HTTP:/X", URL_NAME_NONE, "", -1);
    expect("GOPHER://HOST/X", URL_NAME_NONE, "", -1);
    expect("", URL_NAME_NONE, "", -1);
    expect("/HTTP://HOST/X", URL_NAME_NONE, "", -1);

    // PETSCII, unshifted: all lower case, case not known
    expect("HTTP://SERVER/DIR/GAME.PRG", URL_NAME_OK, "http://server/dir/game.prg", 0);
    expect("HTTPS://SERVER:8443/A", URL_NAME_OK, "https://server:8443/a", 0);
    // no letters in the path: nothing to retry
    expect("HTTP://SERVER/123", URL_NAME_OK, "http://server/123", 1);
    expect("HTTP://SERVER", URL_NAME_OK, "http://server", 1);
    // PETSCII shifted letters are upper case
    expect("HTTP://SERVER/\xC7" "AME.PRG", URL_NAME_OK, "http://server/Game.prg", 1);
    expect("\xC8\xD4\xD4\xD0://\xD3" "ERVER/X", URL_NAME_OK, "http://server/x", 0);
    // ISO mode: kept, host lower case
    expect("http://Server/Dir/Game.PRG", URL_NAME_OK, "http://server/Dir/Game.PRG", 1);
    // escapes
    expect("HTTP://H/A B", URL_NAME_OK, "http://h/a%20b", 0);
    expect("HTTP://H/A\xB0" "B", URL_NAME_OK, "http://h/a%B0b", 0);
    expect("HTTP://H/A%2CB?X=1&Y=2", URL_NAME_OK, "http://h/a%2cb?x=1&y=2", 0);
    expect("HTTP://H OST/A", URL_NAME_BAD, "", -1);
    // no host
    expect("HTTP://", URL_NAME_BAD, "", -1);
    expect("HTTP:///A", URL_NAME_BAD, "", -1);
    expect("HTTPS://,P,R", URL_NAME_BAD, "", -1);

    CHECK(url_name_is_url("HTTPS://X"));
    CHECK(url_name_is_url("http://"));
    CHECK(!url_name_is_url("HTTPS:/X"));
    CHECK(!url_name_is_url("$"));

    // options
    CHECK(url_name_parse("HTTP://H/A.PRG,P,R", url, sizeof(url), &opts, &ck) == URL_NAME_OK);
    CHECK(strcmp(url, "http://h/a.prg") == 0);
    CHECK(strcmp(opts, ",P,R") == 0);
    CHECK(!url_name_opts_write(opts));
    CHECK(url_name_opts_write(",S,W"));
    CHECK(url_name_opts_write(",A"));
    CHECK(url_name_opts_write(",P,MODIFY"));
    CHECK(!url_name_opts_write(""));
    CHECK(!url_name_opts_write(",SEQ,READ"));

    // size limits: 19 chars + NUL fits in 20, 20 chars do not
    CHECK(url_name_parse("HTTP://H/ABCDEFGHIJ", small, sizeof(small), &opts, &ck) == URL_NAME_OK);
    CHECK(strlen(small) == 19);
    CHECK(url_name_parse("HTTP://H/ABCDEFGHIJK", small, sizeof(small), &opts, &ck) == URL_NAME_BAD);
    // an escape that would run over the end
    CHECK(url_name_parse("HTTP://H/ABCDEFGH I", small, sizeof(small), &opts, &ck) == URL_NAME_BAD);
    CHECK(url_name_parse("HTTP://H/ABCDEFG ", small, sizeof(small), &opts, &ck) == URL_NAME_OK);
    CHECK(url_name_parse("HTTP://H/A", small, 1, &opts, &ck) == URL_NAME_BAD);

    // upper-case retry
    strcpy(url, "https://server:80/dir/game.prg?q=abc");
    url_name_upper_path(url);
    CHECK(strcmp(url, "https://server:80/DIR/GAME.PRG?q=abc") == 0);
    strcpy(url, "http://server");
    url_name_upper_path(url);
    CHECK(strcmp(url, "http://server") == 0);
    strcpy(url, "nonsense");
    url_name_upper_path(url);
    CHECK(strcmp(url, "nonsense") == 0);

    // FTP, and user info
    CHECK(url_name_is_url("FTP://HOST/A"));
    CHECK(url_name_parse("FTP://FTP.EXAMPLE.COM/PUB/GAME.PRG", url, sizeof(url), &opts, &ck) == URL_NAME_OK
        && strcmp(url, "ftp://ftp.example.com/pub/game.prg") == 0 && !ck);
    CHECK(url_name_parse("FTP://JOE:S\xC5" "CRET@HOST:2121/A", url, sizeof(url), &opts, &ck) == URL_NAME_OK
        && strcmp(url, "ftp://joe:sEcret@host:2121/a") == 0);
    CHECK(url_name_parse("ftp://Joe:Pw@Host/a", url, sizeof(url), &opts, &ck) == URL_NAME_OK
        && strcmp(url, "ftp://Joe:Pw@host/a") == 0);
    CHECK(url_name_parse("FTP://JOE@/A", url, sizeof(url), &opts, &ck) == URL_NAME_BAD);
    CHECK(url_name_parse("FTP://JOE@", url, sizeof(url), &opts, &ck) == URL_NAME_BAD);
    CHECK(url_name_parse("HTTP://HOST/A@B", url, sizeof(url), &opts, &ck) == URL_NAME_OK && strcmp(url, "http://host/a@b") == 0);

    // the underscore key in PETSCII mode
    CHECK(url_name_parse("HTTP://HOST/MY\xDD" "FILE\xA4" "1.PRG", url, sizeof(url), &opts, &ck) == URL_NAME_OK
        && strcmp(url, "http://host/my_file_1.prg") == 0);
    CHECK(url_name_parse("http://host/my\xDD" "f", url, sizeof(url), &opts, &ck) == URL_NAME_OK
        && strcmp(url, "http://host/my%DDf") == 0);
    CHECK(url_name_parse("HTTP://HO\xDD" "ST/A", url, sizeof(url), &opts, &ck) == URL_NAME_OK
        && strcmp(url, "http://ho_st/a") == 0);
    strcpy(url, "http://h/");
    CHECK(url_name_append(url, sizeof(url), "A\xDD" "B", &opts, &ck) && strcmp(url, "http://h/a_b") == 0);

    // names appended to a directory URL
    strcpy(url, "http://h/Dir/");
    CHECK(url_name_append(url, sizeof(url), "GAME.PRG,P,R", &opts, &ck) && strcmp(url, "http://h/Dir/game.prg") == 0);
    CHECK(strcmp(opts, ",P,R") == 0 && !ck);
    strcpy(url, "http://h/");
    CHECK(url_name_append(url, sizeof(url), "\xC7" "AME 1.PRG", &opts, &ck) && strcmp(url, "http://h/Game%201.prg") == 0 && ck);
    strcpy(url, "http://h/");
    CHECK(url_name_append(url, sizeof(url), "Mixed/Case", &opts, &ck) && strcmp(url, "http://h/Mixed/Case") == 0 && ck);
    strcpy(url, "http://h/");
    CHECK(url_name_append(url, sizeof(url), "123", &opts, &ck) && ck);
    strcpy(small, "http://h/");
    CHECK(url_name_append(small, sizeof(small), "ABCDEFGHIJ", &opts, &ck) && strlen(small) == 19);
    strcpy(small, "http://h/");
    CHECK(!url_name_append(small, sizeof(small), "ABCDEFGHIJK", &opts, &ck) && strcmp(small, "http://h/") == 0);
    strcpy(small, "http://h/");
    CHECK(!url_name_append(small, sizeof(small), "ABCDEFGHI ", &opts, &ck));

    strcpy(url, "http://h/");
    CHECK(url_name_append_escaped(url, sizeof(url), "My File (1).prg", false) && strcmp(url, "http://h/My%20File%20%281%29.prg") == 0);
    strcpy(url, "http://h/");
    CHECK(url_name_append_escaped(url, sizeof(url), "a/b~c", true) && strcmp(url, "http://h/a/b~c") == 0);
    strcpy(url, "http://h/");
    CHECK(url_name_append_escaped(url, sizeof(url), "a/b", false) && strcmp(url, "http://h/a%2Fb") == 0);
    strcpy(small, "http://h/");
    CHECK(!url_name_append_escaped(small, sizeof(small), "ABCDEFGHI ", false) && strcmp(small, "http://h/") == 0);
    strcpy(small, "http://h/");
    CHECK(url_name_append_escaped(small, sizeof(small), "ABCDEFG ", false) && strlen(small) == 19);

    strcpy(url, "a%20b%2Fc%zz%4");
    url_name_unescape(url);
    CHECK(strcmp(url, "a b/c%zz%4") == 0);
    strcpy(url, "a%00b%01");
    url_name_unescape(url);
    CHECK(strcmp(url, "a%00b\x01") == 0);

    // dot segments
    {
        static const char *const norm[][2] = {
            { "http://h/a/b/../c", "http://h/a/c" },
            { "http://h/a/b/..", "http://h/a/" },
            { "http://h/a/b/../", "http://h/a/" },
            { "http://h/a/./b/.", "http://h/a/b/" },
            { "http://h/..", "http://h/" },
            { "http://h/../../x", "http://h/x" },
            { "http://h/a/../../x?q=../y#../z", "http://h/x?q=../y#../z" },
            { "http://h/a//b/../c", "http://h/a//c" },
            { "http://h/a/...", "http://h/a/..." },
            { "http://h/.a/..b", "http://h/.a/..b" },
            { "http://h", "http://h" },
            { "http://h?x=/../", "http://h?x=/../" },
            { "http://h/", "http://h/" },
            { "ftp://u:p@h:21/x/y/../../", "ftp://u:p@h:21/" },
            { "nothing", "nothing" },
        };
        for (size_t i = 0; i < sizeof(norm) / sizeof(norm[0]); i++) {
            strcpy(url, norm[i][0]);
            url_name_normalise(url);
            checks++;
            if (strcmp(url, norm[i][1]) != 0) {
                fails++;
                printf("FAIL normalise \"%s\": got \"%s\", want \"%s\"\n", norm[i][0], url, norm[i][1]);
            }
        }
    }

    // listing filters
    CHECK(url_name_glob("", 0, "ANY.PRG"));
    CHECK(url_name_glob("*", 1, "ANY.PRG") && url_name_glob("*", 1, ".."));
    CHECK(url_name_glob("GA*", 3, "Game.prg") && !url_name_glob("GA*", 3, "Hello.prg"));
    CHECK(url_name_glob("GAME.PRG", 8, "game.prg") && !url_name_glob("GAME.PRG", 8, "game.prg2"));
    CHECK(!url_name_glob("GAME.PRG", 8, "game.pr"));
    CHECK(url_name_glob("G?ME.*", 6, "Gnme.x") && !url_name_glob("G?ME", 4, "Gme"));
    CHECK(url_name_glob("\xC7\x41*", 3, "game") && url_name_glob("ga*=P", 3, "GAME"));
    CHECK(!url_name_glob("UT2*", 4, "..") && !url_name_glob("A", 1, ""));

    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
