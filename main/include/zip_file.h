// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "cfs.h"
#include "dos.h"
#include "url_client.h"

// ZIP and gzip archives as directories of the DOS device (dos/zip_file.c):
//   LOAD"PACK.ZIP/GAME.PRG",8      DOS"CD:PACK.ZIP"      DOS"$"
//   LOAD"GAME.PRG.GZ/GAME.PRG",8   LOAD"HTTP://HOST/PACK.ZIP/GAME.PRG",8
// Read-only. A .gz file is a directory with one file, named like the .gz
// without that ending.

// True if `path` on the volume goes into an archive: one of its parts ends
// in .zip or .gz and is a file. `*clen` is the length up to the end of that
// part.
bool zip_card_container(const char *volume_id, const char *path, size_t *clen, bool *gzip);

// Opens the file at `path + clen` inside the archive that `path` names up to
// `clen` (from zip_card_container). 62 if missing or a directory, 64 for a
// damaged or unsupported archive.
dos_status zip_card_file_open(const char *volume_id, const char *path, size_t clen, bool gzip, dos_file **file_out);
// the listing of directory `path + clen` in that archive
dos_status zip_card_dir_open(const char *volume_id, const char *path, size_t clen, bool gzip, dos_dir **dir_out);
// OK if the path is the archive itself or a directory in it
dos_status zip_card_dir_check(const char *volume_id, const char *path, size_t clen, bool gzip);

// Opens `inner` from the archive behind the open URL file `conn` of `len`
// bytes. `conn` is closed here, at once on an error and with the file
// otherwise. `name` is the URL of the archive (for the name inside a .gz).
dos_status zip_url_file_open(urlc_file *conn, size_t len, const char *name, const char *inner, bool gzip,
    dos_file **file_out);
// The listing of directory `inner` of that archive. `conn` is closed here.
dos_status zip_url_dir_open(urlc_file *conn, size_t len, const char *name, const char *inner, bool gzip,
    dos_dir **dir_out);
