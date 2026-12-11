// SPDX-License-Identifier: GPL-3.0-only
// Host test for dos/ftplist.c (gcc, ASan, UBSan): make -C tests
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ftplist.h"

static int fails, checks;

static void expect(int line_no, const char *line, const char *want)
{
    char     name[32], got[80];
    bool     is_dir = false;
    uint32_t size = 0;

    if (ftplist_line(line, strlen(line), name, sizeof(name), &is_dir, &size))
        snprintf(got, sizeof(got), "%s%s:%u", name, is_dir ? "/" : "", (unsigned)size);
    else
        strcpy(got, "-");
    checks++;
    if (strcmp(got, want) != 0) {
        fails++;
        printf("FAIL line %d: \"%s\"\n  got \"%s\", want \"%s\"\n", line_no, line, got, want);
    }
}

#define EXPECT(line, want) expect(__LINE__, line, want)

int main(void)
{
    // MLSD
    EXPECT("type=file;size=1234;modify=20250112101100; game.prg\r\n", "game.prg:1234");
    EXPECT("Type=dir;Modify=20250112101100;UNIX.mode=0755; Games", "Games/:0");
    EXPECT("type=cdir;modify=20250112101100; .", "-");
    EXPECT("type=pdir;modify=20250112101100; ..", "-");
    EXPECT("type=file;size=5; My File (1).prg", "My File (1).prg:5");
    EXPECT("type=OS.unix=slink:/x;size=9; link", "link:9");
    EXPECT("size=7;type=file; a", "a:7");
    EXPECT("type=file;size=99999999999; big", "big:4294967295");
    EXPECT("type=file;size=12x; odd", "odd:0");
    EXPECT("type=file;size=1; ", "-");
    EXPECT("type=file;size=1; a/b", "-");
    EXPECT("modify=2025; notype", "-");

    // Unix
    EXPECT("-rw-r--r--   1 ftp      ftp          1234 Jan 12 10:11 game.prg", "game.prg:1234");
    EXPECT("drwxr-xr-x   2 ftp      ftp          4096 Jan 12  2024 Games", "Games/:0");
    EXPECT("-rw-r--r--   1 ftp      ftp             0 Dec  1 00:00 empty", "empty:0");
    EXPECT("-rw-r--r--   1 ftp      ftp           77 Feb  3 09:00 name with  spaces.txt", "name with  spaces.txt:77");
    EXPECT("lrwxrwxrwx   1 ftp      ftp            8 Feb  3 09:00 latest -> hello-2.12", "latest:0");
    // no group column
    EXPECT("-rw-r--r--   1 ftp          1234 Jan 12 10:11 nogroup.prg", "nogroup.prg:1234");
    // ACL mark, and an owner whose name is a month
    EXPECT("-rw-r--r--+  1 may      jun          55 Mar  3 09:00 acl.txt", "acl.txt:55");
    // a file called like a month
    EXPECT("-rw-r--r--   1 ftp      ftp           12 Mar  3 09:00 Jan", "Jan:12");
    // a numeric owner and a group called like a month
    EXPECT("-rw-r--r--   1 1000     may          1234 Jan 12 10:11 game.prg", "game.prg:1234");
    // devices are no files; a line that starts with a NUL
    EXPECT("crw-rw-rw-   1 root     root       1,   3 Jan 12 10:11 null", "-");
    EXPECT("brw-rw----   1 root     disk       8,   0 Jan 12 10:11 sda", "-");
    {
        static const char nul[] = "\0rw-r--r--   1 ftp ftp 1234 Jan 12 10:11 game.prg";
        char     nm[32];
        bool     d;
        uint32_t sz;
        checks++;
        if (ftplist_line(nul, sizeof(nul) - 1, nm, sizeof(nm), &d, &sz)) {
            fails++;
            printf("FAIL NUL line accepted\n");
        }
    }
    EXPECT("total 12", "-");
    EXPECT("drwxr-xr-x   2 ftp      ftp          4096 Jan 12  2024 .", "-");
    EXPECT("drwxr-xr-x   2 ftp      ftp          4096 Jan 12  2024 ..", "-");
    EXPECT("-rw-r--r--   1 ftp      ftp          1234 Jan 12 10:11", "-");
    EXPECT("-rw-r--r--   1 ftp      ftp          1234 Jan 12", "-");
    EXPECT("-rw-r--r--", "-");
    EXPECT("-", "-");

    // MS-DOS
    EXPECT("01-12-25  10:11AM       <DIR>          Games", "Games/:0");
    EXPECT("01-12-2025  10:11AM              12345 game.prg", "game.prg:12345");
    EXPECT("01-12-25  10:11AM                 12 two words.txt", "two words.txt:12");
    EXPECT("01-12-25  10:11AM       junk          x", "-");
    EXPECT("01-12-25  10:11AM", "-");
    EXPECT("226 Transfer complete", "-");

    // other
    EXPECT("", "-");
    EXPECT("\r\n", "-");
    EXPECT("hello", "-");
    // a name that does not fit
    EXPECT("type=file;size=1; 0123456789012345678901234567890123456789", "-");
    EXPECT("type=file;size=1; 0123456789012345678901234567890", "0123456789012345678901234567890:1");

    // every prefix of some lines: must not read out of bounds
    {
        static const char *const lines[] = {
            "type=file;size=1234;modify=20250112101100; game.prg\r\n",
            "-rw-r--r--   1 ftp      ftp          1234 Jan 12 10:11 game.prg",
            "lrwxrwxrwx   1 ftp      ftp            8 Feb  3 09:00 latest -> hello-2.12",
            "01-12-2025  10:11AM              12345 game.prg",
        };
        for (int l = 0; l < 4; l++) {
            size_t full = strlen(lines[l]);
            for (size_t n = 0; n <= full; n++) {
                char    *copy = malloc(n ? n : 1);
                char     name[32];
                bool     is_dir;
                uint32_t size;
                memcpy(copy, lines[l], n);
                ftplist_line(copy, n, name, sizeof(name), &is_dir, &size);
                free(copy);
            }
        }
        checks++;
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
