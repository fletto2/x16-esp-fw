// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "dos.h"
#include "url_client.h"

// HTTP, HTTPS and FTP URLs as file names and directories on the DOS device
// (dos/url_file.c, dos/url_dir.c). Read-only.

// longest URL after conversion, escapes included; also the size of every
// URL buffer passed between these functions
#define URL_MAX 512

// --- called from vdev.c ---

// File open. True if `name` is for a URL: it is one, or the device's current
// directory is a URL and `name` is a plain name. The status is set.
bool url_file_open(struct vdev *vdev, const char *name);

// True if `name`, as the source of a copy, is for a URL.
bool url_file_is_url_name(struct vdev *vdev, const char *name);
// Opens such a name for reading.
dos_status url_file_open_name(struct vdev *vdev, const char *name, dos_file **file_out);

// CD. `arg` is what follows "CD". True if it was handled here (the status
// is set): the target is a URL, or the current directory is one.
bool url_cwd_cd(struct vdev *vdev, const char *arg);
// the listing of the current directory, when that is a URL
dos_status url_cwd_dir_open(struct vdev *vdev, dos_dir **dir_out);
// forgets the URL directory (mount, unmount, device restart)
void url_cwd_reset(struct vdev *vdev);
// true for a CD argument that goes back to the mounted volume ("//DIR")
bool url_cwd_leaves(const char *arg);

// dos/json_file.c. True if `name` is "JSON:NAME?PATH": one value of the JSON
// document NAME, as text. The status is set.
bool json_file_open(struct vdev *vdev, const char *name);

// vdev.c. Opens `name` for reading as the copy command does its source: a
// URL, a name in a URL directory, or a path on the mounted volume. `name` is
// changed.
dos_status vdev_source_open(struct vdev *vdev, char *name, dos_file **file_out);

// --- shared between url_file.c and url_dir.c ---

// DOS status for a url_client error. A refusal by the server is 62 with the
// HTTP or FTP status in the two extra fields (404 -> 04,04).
dos_status url_status(urlc_err err);

// Opens `url` (a buffer of URL_MAX, left holding the URL that worked). After
// a 404 (FTP: 550) it tries the path in upper case, if `case_known` is false,
// and then the name as the server's directory listing spells it. Each retry
// is a new request, so a miss costs several round trips.
urlc_err url_open_smart(char *url, bool case_known, urlc_file **conn, size_t *len);

// If the path of `url` goes through a name ending in .zip or .gz: cuts `url`
// after that name (its query stays) and returns what followed it, decoded,
// as the path inside the archive, for the caller to free. NULL otherwise.
// With `allow_root` the archive itself counts (the path inside is then "").
// `skip` passes over that many such names first.
char *url_split_archive(char *url, bool *gzip, bool allow_root, unsigned skip);

// Opens the archive that the path of `url` goes through: the first name
// ending in .zip or .gz that the server delivers as a file of that kind (a
// directory can have such a name too). Then `*inner` is the path inside it,
// for the caller to free, `url` is cut to the archive and `*conn` is open.
// URLC_OK with `*inner` NULL: there is no archive on the way, `url` is
// unchanged and nothing is open.
urlc_err url_archive_open(char *url, bool case_known, bool allow_root, urlc_file **conn, size_t *len, bool *gzip,
    char **inner);

// Lists the directory `url` (a buffer of URL_MAX; ends in '/'): an archive,
// the index page of a web server or an FTP listing. `url` may be cut to the
// archive.
dos_status url_dir_open(char *url, dos_dir **dir_out);

// Finds `name` in directory `dir_url` without regard to case, or the first
// entry that starts with it if `prefix`; directories are passed over if
// `files_only`. Writes the entry's own spelling to `exact`. Fetches and
// parses the whole listing on every call. False if not found or on any error.
bool url_dir_find(const char *dir_url, const char *name, bool prefix, bool files_only, char *exact,
    size_t exact_size);
