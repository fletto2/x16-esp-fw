// SPDX-License-Identifier: GPL-3.0-only
// Host test for dos/htidx.c (gcc, ASan, UBSan): make -C tests
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "htidx.h"

static int fails, checks;

#define CHECK(c)                                                \
    do {                                                        \
        checks++;                                               \
        if (!(c)) {                                             \
            fails++;                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                       \
    } while (0)

// the entries of `html` as "name[/]:size " joined
static const char *list(const char *html, const char *base)
{
    static char out[1024];
    htidx       it;
    char        name[64];
    bool        is_dir;
    uint32_t    size;

    out[0] = 0;
    htidx_init(&it, html, strlen(html), base);
    while (htidx_next(&it, name, sizeof(name), &is_dir, &size))
        snprintf(out + strlen(out), sizeof(out) - strlen(out), "%s%s:%u ", name, is_dir ? "/" : "", (unsigned)size);
    return out;
}

#define EXPECT(html, base, want)                                          \
    do {                                                                  \
        const char *got_ = list(html, base);                              \
        checks++;                                                         \
        if (strcmp(got_, want) != 0) {                                    \
            fails++;                                                      \
            printf("FAIL line %d:\n  got  \"%s\"\n  want \"%s\"\n", __LINE__, got_, want); \
        }                                                                 \
    } while (0)

static const char NGINX[] =
    "<html>\r\n<head><title>Index of /pub/x16/</title></head>\r\n<body>\r\n"
    "<h1>Index of /pub/x16/</h1><hr><pre><a href=\"../\">../</a>\r\n"
    "<a href=\"Games/\">Games/</a>                                             12-Jan-2025 10:11                   -\r\n"
    "<a href=\"My%20File.prg\">My File.prg</a>                                        03-Feb-2025 09:00               12345\r\n"
    "<a href=\"pack.zip\">pack.zip</a>                                           03-Feb-2025 09:01             1300681\r\n"
    "</pre><hr></body>\r\n</html>\r\n";

static const char APACHE[] =
    "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 3.2 Final//EN\">\n<html>\n <head>\n  <title>Index of /pub/x16</title>\n </head>\n <body>\n"
    "<h1>Index of /pub/x16</h1>\n<pre><img src=\"/icons/blank.gif\" alt=\"Icon \"> <a href=\"?C=N;O=D\">Name</a>"
    "                    <a href=\"?C=M;O=A\">Last modified</a>      <a href=\"?C=S;O=A\">Size</a>  <a href=\"?C=D;O=A\">Description</a><hr>"
    "<img src=\"/icons/back.gif\" alt=\"[PARENTDIR]\"> <a href=\"/pub/\">Parent Directory</a>                             -   \n"
    "<img src=\"/icons/folder.gif\" alt=\"[DIR]\"> <a href=\"Games/\">Games/</a>                  2025-01-12 10:11    -   \n"
    "<img src=\"/icons/unknown.gif\" alt=\"[   ]\"> <a href=\"GAME.PRG\">GAME.PRG</a>                2025-02-03 09:00   12K  \n"
    "<img src=\"/icons/compressed.gif\" alt=\"[   ]\"> <a href=\"pack.zip\">pack.zip</a>                2025-02-03 09:01  1.2M  \n"
    "<img src=\"/icons/text.gif\" alt=\"[TXT]\"> <a href=\"a&amp;b.txt\">a&amp;b.txt</a>             2025-02-03 09:02  512   \n"
    "<hr></pre>\n<address>Apache/2.4 Server at example.com Port 80</address>\n</body></html>\n";

static const char PYTHON[] =
    "<!DOCTYPE HTML>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n<title>Directory listing for /</title>\n</head>\n<body>\n"
    "<h1>Directory listing for /</h1>\n<hr>\n<ul>\n"
    "<li><a href=\"b100k.bin\">b100k.bin</a></li>\n<li><a href=\"sub/\">sub/</a></li>\n<li><a href=\"UPPER.PRG\">UPPER.PRG</a></li>\n"
    "</ul>\n<hr>\n</body>\n</html>\n";

int main(void)
{
    EXPECT(NGINX, "/pub/x16/", "Games/:0 My File.prg:12345 pack.zip:1300681 ");
    EXPECT(APACHE, "/pub/x16/", "Games/:0 GAME.PRG:12288 pack.zip:1258291 a&b.txt:512 ");
    EXPECT(PYTHON, "/", "b100k.bin:0 sub/:0 UPPER.PRG:0 ");

    // full paths: only those in this directory
    EXPECT("<a href=\"/d/a.prg\">a</a> <a href=\"/d/s/\">s</a> <a href=\"/other/b.prg\">b</a> <a href=\"/d/s/deep.prg\">x</a> <a href=\"/d/\">self</a>",
        "/d/", "a.prg:0 s/:0 ");
    // other hosts, other schemes, parents, fragments
    EXPECT("<a href=\"http://x/y.prg\">1</a><a href=\"//x/y.prg\">2</a><a href=\"mailto:a@b\">3</a><a href=\"#top\">4</a>"
           "<a href=\"..\">5</a><a href=\"./\">6</a><a href=\"./ok.prg\">7</a><a href=\"sub/deep.prg\">8</a><a href=\"\">9</a>",
        "/", "ok.prg:0 ");
    // quoting styles and case of the attribute
    EXPECT("<A HREF='one.prg'>1</A>\n<a class=x href = \"two.prg\" >2</a>\n<a href=three.prg>3</a>", "/", "one.prg:0 two.prg:0 three.prg:0 ");
    // not an attribute
    EXPECT("see xhref=\"no.prg\" and text href=", "/", "");
    // sizes: units, junk after the link
    EXPECT("<a href=\"a\">a</a> 1.5K\n<a href=\"b\">b</a> 2G\n<a href=\"c\">c</a> 7GiB\n<a href=\"d\">d</a> size 10MB\n<a href=\"e\">e</a> 12x\n<a href=\"f\">f</a> 99999999999",
        "/", "a:1536 b:2147483648 c:4294967295 d:10485760 e:0 f:4294967295 ");
    // a description after the size, a table, the next link on the same line
    EXPECT("<a href=\"a\">a</a>  2025-02-03 09:00   12K  Demo version 2\n<a href=\"b\">b</a> 2025-02-03 09:00 3K for the X16\n", "/", "a:12288 b:3072 ");
    EXPECT("<tr><td><a href=\"a\">a</a></td><td align=\"right\">2025-02-03 09:00  </td><td align=\"right\"> 12K</td><td>&nbsp;</td></tr>\n", "/", "a:12288 ");
    EXPECT("<a href=\"a\">a</a> <a href=\"7\">7</a> 99\n", "/", "a:0 7:99 ");
    // a name that does not fit is skipped, the next one is found
    EXPECT("<a href=\"0123456789012345678901234567890123456789012345678901234567890123456789.prg\">l</a><a href=\"s.prg\">s</a>", "/", "s.prg:0 ");
    // escapes that decode to a path, and control characters
    EXPECT("<a href=\"a%2Fb.prg\">1</a><a href=\"c%0Ad.prg\">2</a><a href=\"e%20f.prg\">3</a>", "/", "e f.prg:0 ");
    // cut off in the middle of a tag
    EXPECT("<a href=\"cut.pr", "/", "cut.pr:0 ");
    EXPECT("<a href=", "/", "");
    EXPECT("<a href", "/", "");
    EXPECT("", "/", "");

    // every prefix of the real pages: must not read out of bounds
    {
        const char *pages[] = { NGINX, APACHE, PYTHON };
        for (int p = 0; p < 3; p++) {
            size_t full = strlen(pages[p]);
            for (size_t n = 0; n <= full; n++) {
                char    *copy = malloc(n ? n : 1);
                htidx    it;
                char     name[64];
                bool     is_dir;
                uint32_t size;
                memcpy(copy, pages[p], n);
                htidx_init(&it, copy, n, "/pub/x16/");
                while (htidx_next(&it, name, sizeof(name), &is_dir, &size)) {
                }
                free(copy);
            }
        }
        checks++;
    }

    // a large page without line ends or "</a>": every link once, in linear time
    {
        size_t   n = 512 * 1024 / 11, count = 0;
        char    *page = malloc(n * 11);
        htidx    it;
        char     name[64];
        bool     is_dir;
        uint32_t size;
        for (size_t i = 0; i < n; i++)
            memcpy(page + i * 11, "<a href=x> ", 11);
        htidx_init(&it, page, n * 11, "/");
        while (htidx_next(&it, name, sizeof(name), &is_dir, &size))
            count++;
        free(page);
        CHECK(count == n);
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
