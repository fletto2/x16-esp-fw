// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One line of an FTP directory listing: the reply to MLSD, or to LIST in the
// Unix "ls -l" form or the MS-DOS form. No hardware or ESP-IDF in here: it
// builds on the host for tests/test_ftplist.c.
//
// False for a line that is not an entry of the directory ("total 12", ".",
// "..", the directory itself in MLSD, anything not understood). A symbolic
// link is listed as a file. `name` is NUL-terminated; a name that does not
// fit `name_size` or holds '/' or a control character is refused too. `*size`
// is 0 for a directory and when the line gives none.
bool ftplist_line(const char *line, size_t len, char *name, size_t name_size, bool *is_dir, uint32_t *size);
