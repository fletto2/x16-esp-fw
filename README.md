# x16-esp-fw

Firmware for the ESP32-S3 on Calypso, the network and storage expansion for
the Commander X16, and the X16-side driver that talks to it.

This repository is a fork of
[smrobtzz/x16-esp-fw](https://codeberg.org/smrobtzz/x16-esp-fw) by Sam
Roberts, and is built on his work and that of its other contributors. The
full upstream history is kept. The changes made here are summarised under
[Changes in this fork](#changes-in-this-fork).

## Hardware note: the CDONE LED

On the DV1, DV2 and EV2 boards a red LED (D7) hangs on VERA's CDONE line.
While it is lit it holds CDONE at its forward voltage, about 1.6 V, which is
below the ESP32-S3's input-high level (2.5 V guaranteed). Calypso then cannot
see VERA finish its configuration, and it does not take over the SPI bus
reliably: the card and the X16 driver may not work after a reset. Fix the
board in one of these ways:

- Remove D7.
- Replace D7 with a green InGaN LED (forward voltage 2.6 V or more at 0.2 mA).
  A yellow-green GaP LED (about 2.1 V) is not enough.
- Put two diodes (1N4148 or similar) in series with D7. At the LED's
  current (about 0.3 mA) each adds about 0.55 V, so CDONE sits near 2.7 V.
  One diode (about 2.15 V) is not enough.
- Or put a 15-22k resistor in series with D7 (CDONE about 2.9-3.0 V, the LED
  stays dimly lit).

Without the fix the firmware takes CDONE anyway 1 s after VERA's reset
(`X_CDONE_TIMEOUT_MS`), and the configuration menu shows a note when it had
to do that. This is a workaround, not a fix.

## How to build
Install ESP-IDF 5.5.1, then:
```
git clone --recursive https://github.com/fletto2/x16-esp-fw
cd x16-esp-fw
idf.py build
```
The VERA SD build (`X_VERA_SD` on, see below) goes to its own directory:
```
idf.py -B build_vera_sd -D SDKCONFIG=build_vera_sd/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig;sdkconfig.vera_sd" build
```
ESP-IDF 5.5.1 has a crash in the SPI bus lock interrupt (ESP-IDF issue 18527,
fixed upstream in commit a16c003). When the IDF does not have the fix, the
build compiles a fixed copy of `spi_bus_lock.c` in place of the IDF's
(`CMakeLists.txt`); the IDF itself is not changed.
The X16 programs (`DRVINST.PRG`, `CFG.PRG`, `NET.BIN`) are built with
[64tass](https://tass64.sourceforge.net/) by `make -C x16`. The firmware embeds
the files in `x16/build`, so rebuild those first after changing the X16 code.
Capability bits (`x16/net/net_caps.h`, the same values in `api.asm` and
`net.p8`): a release with new features that X16 programs may want to detect
takes the next bit for all of them, and `net_caps()` in `main/net.c` sets it.

Firmware options are under `idf.py menuconfig`, "Calypso":
- `X_VERA_SD` (default off): keep VERA's own SD card usable next to Calypso's.
  VERA's card is only on the SPI bus while CDONE is high, so CDONE is left
  high instead of being driven low once VERA is configured. This needs a ROM
  whose CMDR-DOS takes the SPI lock: with a stock ROM the X16 hangs at boot
  (blue screen, or a part of the boot animation), with or without a card in
  VERA's slot. Off is the upstream behaviour: CDONE driven low, VERA's card
  always off the bus. Releases come in two builds: `x16_esp_fw.bin` (off, for
  any ROM) and `x16_esp_fw_vera_sd.bin` (on; its version string ends in
  "VERA SD").
- `X_CDONE_TIMEOUT_MS` (default 1000): on DV1/DV2/EV2 boards the CDONE LED
  holds the line at about 1.6 V and the ESP32 may never read it high; the
  firmware takes the bus after this delay anyway. 0 waits for ever.

## Features
These features are available after setting up Calypso.

[caly](https://codeberg.org/smrobtzz/caly) is a utility that runs on Windows, macOS, and Linux and provides easy, scriptable access to many of these features.

#### WebDAV

A WebDAV server is available at http://calypso.local. You can use it to move files to and from your X16's SD card without removing the SD card and even while your X16 is in use.

For automating file transfers, `caly` may also be used.

Some examples:

Copy the folder `HANGMAN` to X16:
```
caly upload HANGMAN
```

Copy the folder `SOURCE` from X16:
```
caly download SOURCE
```

Any WebDAV client works: a file manager (`dav://calypso.local/` in GNOME Files,
`webdav://calypso.local/` in Dolphin, "Connect to Server" in the macOS Finder,
"Map network drive" in Windows), `curl`, `rclone`, `cadaver`. A browser shows a
directory as a page of links.

What the server does:

- Methods: `OPTIONS`, `GET`, `HEAD`, `PUT`, `DELETE`, `MKCOL`, `COPY`, `MOVE`,
  `PROPFIND`, `PROPPATCH`, `LOCK`, `UNLOCK`, and `PATCH` (SabreDAV partial update,
  `X-Update-Range: append` or `bytes=A-B`). `POST` gets 405.
- `OPTIONS` answers with `Allow` (the list above), `DAV: 1,2` and
  `MS-Author-Via: DAV`.
- `GET` supports `Range` (one range), and sends `Content-Length`, `Last-Modified`,
  `ETag` and `Accept-Ranges`. If the card fails in the middle of a file the
  connection is closed, so the client sees a short file as an error.
- `PUT` answers 201 for a new file, 204 for a replaced one, 409 if the directory
  does not exist, 507 if the write failed (card full). A file that could not be
  written completely is deleted. Chunked uploads (the macOS Finder) are accepted.
  `Expect: 100-continue` is answered before the body is read (`PUT`, `PATCH`).
- `PATCH` answers 404 for a file that does not exist, 405 on a directory, 400
  when `X-Update-Range` is missing or not one of the two forms.
- `MKCOL` answers 201, 405 if the name exists, 409 if the parent directory does
  not exist, 415 if the request has a body.
- `DELETE` removes a directory with everything in it. `COPY` and `MOVE` follow
  `Overwrite` (412 with `Overwrite: F` on an existing destination) and `Depth: 0`
  on `COPY`; a directory cannot be copied or moved into itself.
  They answer 201 for a new destination, 204 for a replaced one, 400 for a bad
  `Destination` header, 404 if the source does not exist, 403 for a copy or move
  onto itself, onto the root or into itself, 409 if the destination's directory
  does not exist. `DELETE` of the root gets 403.
- `PROPFIND` with `Depth` 0 or 1 (`infinity` is answered like 1): type, size,
  time, ETag, and for a directory the free and used space of the card.
  `PROPPATCH` is accepted, nothing is stored.
- `LOCK` always succeeds and returns a new token; locks are not enforced (one user).
  The lock is reported as an exclusive write lock, depth infinity, timeout
  `Second-3600`. A refresh (`If: (<opaquelocktoken:...>)`) gets the same token
  back. A `LOCK` on a free name creates an empty file, as the standard asks, and
  answers 201 (200 otherwise). `UNLOCK` always answers 204.
- Names: the URL is UTF-8, percent-encoded; on the card names are code page 437.
  A character the card has no code for becomes `_`. A path is at most 119
  characters; longer paths, and paths with `.` or `..` parts, get 400.
- Limits: directories nested deeper than 12 are not followed by `DELETE` and `COPY`;
  request headers up to 1536 bytes, URL up to 768.
- Connections: port 80, no authentication. When all sockets are taken the
  oldest connection is closed. A request whose data stops for 10 seconds, in
  either direction, is dropped.
- Logging: CFG.PRG, Logging, WebDAV logs each `GET`, `HEAD`, `PROPFIND`
  (with its depth), `PUT` (with its length), `PATCH`, `DELETE`, `MKCOL`, `COPY`,
  `MOVE` (with the destination) and `LOCK` with its path (`GET /log` on port 8080).
- The server shows the first mounted volume (the SD card, or the USB drive when
  there is no card). File times come from the card as written (UTC if the clock was
  set over the network).

The X16 can use the card while a client is connected.

#### USB keyboard or mouse
USB keyboards and mice can be connected to the built-in USB Type-A port on Calypso and will work just like PS/2 keyboards and mice do. A hub can be used to connect multiple devices.

#### Load & run PRG on X16
A PRG file can be run remotely from another computer. This feature (ab)uses the AUTOBOOT.X16 functionality, so your existing AUTOBOOT.X16 will not run.

For example, to run the program `TEST.PRG`, run:
```
caly run TEST.PRG
```

You can also specify the `--hard` option, which performs a hard reset of the X16. This may be needed if your program has used `stp` or has the default IRQ handler disabled:
```
caly run --hard TEST.PRG
```

#### ESP32 OTA updates
The ESP32 can be updated over WiFi.

For example, to update the firmware with the file `build/x16_esp_fw.bin`, run:
```
caly update x16_esp_fw.bin
```

#### VERA updates
VERA can be flashed using the following command (assuming `VERA.BIN` contains the VERA bitstream release you want to install):
```
caly vera --flash VERA.BIN
```

You can also dump the existing VERA firmware using:
```
caly vera --download VERA_OUT.BIN
```

#### Remote control mode
You can control your X16's mouse and keyboard remotely from another computer using caly:
```
caly remote
```

#### SMB Shares, USB Mass Storage, and Multiple DOS Devices

If you assign Calypso to multiple device numbers in the X16 control panel,
those devices can each map to a different volume (partition, network share, etc.)

Using the "X-M" and "X-U" commands you can mount and unmount volumes to a device number.

Some examples:
| Syntax | Usage |
|--------|-------|
| `@"X-U"`            | Unmount the current volume |
| `@"X-M:vol:sd0p0"`  | Mount the first partition on the SD card |
| `@"X-M:vol:usb0p0"` | Mount the first partition on a USB mass storage device |
| `@"X-M:vol:usb0p1"` | Mount the second partition on a USB mass storage device |
| `@"X-M:smb://guest@192.168.123.234/guest_share` | As user `guest`, mount the SMB share `guest_share` located at `192.168.123.234` |

#### Files from HTTP and HTTPS servers

A file name that starts with `HTTP://` or `HTTPS://` is fetched from that
server. It works wherever a file can be opened for reading:
```
LOAD"HTTPS://EXAMPLE.COM/DIR/GAME.PRG",8
OPEN 2,8,2,"HTTP://192.168.1.10:8000/DATA.SEQ,S,R"
```
The files are read-only. `SAVE` and the `W`, `A` and `M` open modes return
`26,WRITE PROTECT ON`.

The copy command takes a URL as its source, which downloads a file to the
mounted volume:
```
OPEN 15,8,15,"C:GAME.PRG=HTTPS://EXAMPLE.COM/DIR/GAME.PRG":CLOSE 15
```
The X16 waits until the download is done. As with any copy, the command fails
with `63,FILE EXISTS` if the destination is already there.

Rules for the name:
- The name can be up to 255 characters. A `,` ends the URL, because open
  options follow it. Write a comma that belongs to the URL as `%2C`.
- Letters typed without SHIFT become lower case. In the upper/lower case
  character set, letters typed with SHIFT become upper case. In ISO mode the
  name is used as typed. The host name is always lower case.
- If the name was typed without SHIFT and the server answers 404, the request
  is repeated once with the path in upper case. This finds `GAME.PRG` on a
  server that keeps its files in capitals.
- A space and any character outside ASCII are sent as `%XX`. Characters that
  the keyboard does not have can be typed the same way, for example `%7E` for
  `~`. The underscore key works as `_` (in PETSCII mode it sends `$DD`).

What the firmware does:
- It follows up to 5 redirects.
- HTTPS certificates are checked against the built-in list of common
  certificate authorities. A server with a self-signed or expired certificate
  is refused.
- The `P` (seek) command works. It uses an HTTP range request; if the server
  does not support ranges, the file is read again from the start.
- A reply without a length (chunked) is read into memory first, up to 4 MB.
- Up to 4 URL files can be open at once.
- Every wait has a limit: 8 seconds to connect, 15 seconds for connect and
  TLS handshake together, 8 seconds for each wait for data, and 30 seconds
  in all for the request, the reply headers and the
  redirects. A read that brings less than 1 KB in 12 seconds ends the
  transfer. When a transfer stops, the load ends with what arrived and the
  status is `74,DRIVE NOT READY`.
- The reply must be HTTP/1.x. Its headers can be 32 KB in all. A stream that
  answers `ICY 200 OK` is refused.
- A user name and password in an HTTP URL are sent as Basic authentication,
  also over plain HTTP. They are kept on redirects to the same host only.
- The HTTP client is the firmware's own (`main/http_client.c`) on esp-tls. It
  asks for `Connection: close` and for no content encoding.
- The network task uses 6 KB of internal RAM and exists only while a URL file
  is open. TLS runs with software AES and SHA: the hardware AES driver needs
  internal DMA memory for every record, and there is too little of it.

Status codes on the command channel:
| Status | Meaning |
|--------|---------|
| `26,WRITE PROTECT ON` | A write to a URL |
| `35,CONNECTION FAILED` | No network, unknown host, connection refused, or the certificate check failed |
| `36,INVALID URL` | No host name, or the URL is too long |
| `62,FILE NOT FOUND,04,04` | The server refused. The last two numbers are the HTTP status: `04,04` is 404, `04,03` is 403 |
| `74,DRIVE NOT READY` | Timeout or error during the transfer, server error (5xx), or out of memory |

`make -C tests` runs the host tests of the name conversion.

#### FTP servers

`FTP://` works like `HTTP://` in every place above: file open, `LOAD`, the
source of a copy, `CD`, `$`, wildcards and archives.
```
LOAD"FTP://FTP.EXAMPLE.COM/PUB/GAME.PRG",8
DOS"CD:FTP://FTP.EXAMPLE.COM/PUB/"
DOS"CD:FTP://USER:PASSWORD@192.168.1.5:2121/"
```
Rules:
- Without a user name the login is `anonymous`. The user name and password
  follow the case rules of the path: type them shifted for capitals, or in ISO
  mode. Special characters in them are written as `%XX`.
- A URL that ends in `/` is a directory. `$` shows names and sizes from the
  server's `MLSD` listing, or from `LIST` on servers without it (Unix `ls -l`
  and MS-DOS formats).
- Passive mode only (`EPSV`, then `PASV`), binary transfers, no TLS (`FTPS`
  and `SFTP` are not supported). The data connection always goes to the
  address of the server itself.
- A file that does not exist gives `62,FILE NOT FOUND,05,50` (the server's
  reply 550); a refused login gives `62,FILE NOT FOUND,05,30`.
- The login is kept while a file is open and used again for seeks (`REST`).
  On a server that refuses `REST`, the bytes before the position are read
  and dropped (20 seconds at most). On a server without `SIZE` the file is
  downloaded to memory first (up to 4 MB).
- The server's greeting must come within 8 seconds; more than three `1xx`
  replies before it count as a failure.
- Read only, like HTTP.

#### One value of a JSON document

`JSON:` before a name that can be read, and `?` with a path after it, opens
one value of that JSON document as a small text file:
```
10 U$="JSON:HTTPS://API.EXAMPLE.COM/WEATHER.JSON?"
20 OPEN 1,8,2,U$+"MAIN.TEMP":LINPUT#1,T$:CLOSE 1
30 OPEN 1,8,2,U$+"LIST.#":LINPUT#1,N$:CLOSE 1
40 OPEN 1,8,2,U$+"LIST.0.NAME":LINPUT#1,A$:CLOSE 1
50 PRINT VAL(T$),VAL(N$),A$
```
Rules:
- The name can be a URL (HTTP, HTTPS, FTP), a file on the mounted volume
  (`JSON:/DIR/DATA.JSON?KEY`), or a file in an archive.
- The path is what follows the last `?`, so a URL keeps its own query:
  `JSON:HTTP://HOST/API?CITY=ROME?MAIN.TEMP`. A URL with a query and no path
  ends in `?`.
- Path: member names and array indexes joined by `.`; `LIST[0].NAME` is the
  same as `LIST.0.NAME`. No path gives the whole document. `#` as the last
  part gives the number of elements of an array, or of members of an object.
- A name is matched as typed first (unshifted letters are lower case, shifted
  letters are capitals), then without regard to case. The underscore key
  works as `_`.
- Result: a string without quotes, with its escapes resolved; a number,
  `true`, `false` or `null` as written; an object or array as JSON text
  without spaces or line breaks between its parts. A carriage return ends it.
  A line break (`\n`) inside a string is a carriage return too, so such a
  string is read as several lines (`LINPUT#` until ST is 64). Read it with `LINPUT#`: `INPUT#` stops at commas
  and colons.
- The text is PETSCII: lower-case letters arrive as unshifted letters and
  capitals as shifted ones, so in the default character set capitals show as
  graphics; `PRINT CHR$(14)` switches to the set with both cases. Characters
  outside ASCII become `?`. If the name was typed in ISO mode, the result is
  ISO 8859-15, and so is the path: a member called `Zürich` is found by that
  name. In PETSCII mode a member name with a character outside ASCII cannot
  be selected.
- The whole document must be valid JSON, also the parts that the path does
  not touch. Of two members with the same name the first is used.
- Each open fetches and reads the document again. Largest document: 1 MB.
- Status: `62,FILE NOT FOUND` if the path is not in the document (or the file
  does not exist), `64,FILE TYPE MISMATCH` if it is not JSON, `30,SYNTAX
  ERROR` for a bad path, `74,DRIVE NOT READY` if the document is too large.
  Read only.

#### A web server as the current directory

`CD` takes a URL. After that, plain file names, `$` and wildcards work on the
server:
```
DOS"CD:HTTPS://EXAMPLE.COM/X16/"
DOS"$"
LOAD"GAME.PRG",8
LOAD"GA*",8
DOS"CD:GAMES" : DOS"CD:.." : DOS"CD:/"
DOS"CD:PACK.ZIP" : DOS"$"
OPEN 15,8,15,"C:GAME.PRG=GAME.PRG":CLOSE 15
```
Rules:
- `$` shows the entries of the index page that the server makes for the
  directory (Apache, nginx, Python's `http.server` and similar). Sizes are
  shown where the page prints them as plain text after the link; otherwise
  they are 0. A server that sends no index page gives an empty listing or
  `62,FILE NOT FOUND`; files can still be loaded by name.
- Names are matched against the index page without regard to case, so
  `LOAD"GAME.PRG"` finds `Game.prg`. This also works for a full URL, when the
  directory above the file has an index page. The directories on the way
  are matched the same way, up to 8 levels: `LOAD"GAMES/GAME.PRG"` finds
  `Games/Game.prg`. Each level that needs it costs a request for a listing.
- `$:GA*` lists only the names that match: `?` is any one character, `*` all
  that follows. `=P` (files) and `=D` (directories) can follow the pattern.
  This holds for every listing: volume, server and archive.
- A wildcard takes the first file that matches; directories are passed over.
- `.` and `..` inside a name are resolved before the request is sent.
- The URL of a `CD` cannot have a query (`?`) or a fragment (`#`): that gives
  `36,INVALID URL`. A file URL can have a query.
- `CFG.PRG` and `NET.BIN` always come from the firmware, also while the
  current directory is a URL.
- An index page can be 512 KB and must arrive within 60 seconds.
- `CD:..` (or `CD:` with the left arrow) goes up one directory. At the top of
  the server it goes back to the mounted volume, to the directory that was
  current there before. `CD:/` is the top of the server. `CD://DIR` goes
  to `/DIR` of the mounted volume and `CD://` to its top; if that directory
  does not exist, the current directory stays the URL. Mounting or
  unmounting a volume (`X-M`, `X-U`) also ends it.
- While the current directory is a URL, only reading uses it: file open,
  `LOAD`, `$`, `CD` and the source of a copy. `SAVE` and write modes return
  `26,WRITE PROTECT ON`. The destination of a copy and the commands `S`, `MD`,
  `RD` still work on the mounted volume. So does a name in CMDR-DOS
  path form (`//DIR/:NAME`), and `$=C`.
- Archives on the server are directories too. If the server does not support
  HTTP range requests, an archive under 4 MB is downloaded once per command
  and kept in memory for it.

#### ZIP and gzip archives as directories

A `.ZIP` file works like a directory. This is read-only, and it works on any
mounted volume and behind an HTTP or HTTPS URL:
```
LOAD"PACK.ZIP/GAME.PRG",8
LOAD"PACK.ZIP/GAMES/GA*",8
DOS"CD:PACK.ZIP" : DOS"$" : LOAD"GAME.PRG",8 : DOS"CD:.."
LOAD"HTTPS://EXAMPLE.COM/PACK.ZIP/GAMES/GAME.PRG",8
OPEN 15,8,15,"C:GAME.PRG=PACK.ZIP/GAME.PRG":CLOSE 15
```
A `.GZ` file is a directory with one file in it. That file has the name of
the `.GZ` file without the ending: `LOAD"GAME.PRG.GZ/GAME.PRG",8`, or
`LOAD"GAME.PRG.GZ/*",8`.

Rules:
- Names inside an archive are matched without regard to case. Directories in
  the archive are directories in listings, and `CD` goes into them.
- The archive itself is still a normal file: `PACK.ZIP` alone, with nothing
  after it, opens or copies the ZIP file as it is.
- A directory that is called `SOMETHING.ZIP` stays a directory, on the volume
  and on a server, and an archive below it works: the first name in the path
  that ends in `.ZIP` or `.GZ` and is a file of that kind is the archive.
- Only one archive in a path is opened. A ZIP inside a ZIP is a plain file.
- `$` and `CD` work for archives on a mounted volume, and for archives on a
  server after `CD` to a URL.
- Entries can be stored or deflated. ZIP64 archives, encrypted entries and
  other compression methods are not supported.
- The archive can hold up to 4096 entries and its central directory can be
  1 MB; larger archives give `64,FILE TYPE MISMATCH`. Entries with `..` in
  their name, or more than 16 directories deep, are not listed.
- The `P` (seek) command works. Seeking backwards in a deflated entry starts
  again from the beginning of the entry. A seek forwards inflates all that
  lies before the position and gives up after 30 seconds.
- A `.GZ` file must have one member and a header of 512 bytes or less. A file
  of several members, one that is cut short, or one whose data goes on after
  the length in its trailer ends with `64,FILE TYPE MISMATCH`; what was read
  before that is not the complete file.
- From a URL, only the parts that are needed are fetched, with HTTP range
  requests. Without range support the whole archive is downloaded (see above).

Status codes on the command channel:
| Status | Meaning |
|--------|---------|
| `26,WRITE PROTECT ON` | A write into an archive |
| `62,FILE NOT FOUND` | No such name in the archive |
| `64,FILE TYPE MISMATCH` | Not a ZIP or gzip file, a damaged one, or an unsupported entry |

The inflater is the one in the ESP32-S3 ROM (tinfl). `make -C tests` runs the
host tests of the archive reader, with truncated and damaged archives, and of
the readers of index pages, FTP listings and JSON; they need Python 3 and
zlib.

Taking a URL where a file name goes, and using an archive as a directory in
a path, follow [Meatloaf](https://github.com/idolpx/meatloaf) by James
Johnston (idolpx), which does this for the Commodore serial bus. No Meatloaf
code is used.

#### Bluetooth LE keyboards and mice

Calypso pairs with Bluetooth LE keyboards and mice (HID over GATT). In the
configuration menu (`CFG.PRG`), the "Bluetooth" page scans for devices in
pairing mode; pick one with RETURN. A keyboard that asks for a passkey shows
it on the X16 screen: type it on the keyboard, then RETURN. Paired devices and
their names are kept in flash and reconnect by themselves when they are
switched on. Bluetooth Classic devices cannot pair.

The background scan is passive and runs at a low duty cycle so that Wi-Fi
keeps working. Devices with resolvable private addresses are not reconnected
by the background scan. Up to 3 Bluetooth devices can be connected at once.
Keyboards must send the boot keyboard report layout (most do); a keyboard that
only sends another layout, such as an NKRO bitmap, is misread. "Forget all"
on the Bluetooth page deletes every bond at once, without asking, and leaves
connected devices connected until they disconnect.

#### RS-232 as a file

The serial port can be opened as a file on the Calypso device:
```
OPEN 5,8,5,"SER:9600,8N1,HW"
PRINT#5,"AT"
GET#5,A$
CLOSE 5
```
`SER:[baud][,8N1][,HW|SW|NONE]`: baud rate 300 to 921600, data bits, parity
(`N`, `E`, `O`) and stop bits, then the flow control. A field that is left out
keeps the current setting. Only one channel can have the port; a second open
gives `74,DRIVE NOT READY`. Reads do not wait: when nothing has arrived `GET#`
returns an empty string and ST is 2. There is no end of file. While the file is
open, the `SOCK_SERIAL` socket of `NET.BIN` receives nothing.

#### Firmware update from the card

`X-F:` with a file name writes that file to the inactive firmware slot and
restarts into it:
```
OPEN 15,8,15,"X-F:CALYPSO.BIN":CLOSE 15
```
`X-F` alone returns the progress on the command channel:
`02,UPDATING,<percent>`, then `03,RESTARTING`, or `74,UPDATE FAILED,<step>`.
A file under 64 KB or larger than the slot gives `64,FILE TYPE MISMATCH`.
Only one update runs at a time (from the card, over HTTP, or `X-R`); another
one gives `74,DRIVE NOT READY`.

`X-R` boots the other firmware slot, the one that ran before the last update.
It answers `00,OK` and restarts 3 seconds later. Use it when an update broke
Wi-Fi.

#### Writing VERA's flash without the JP1 jumper

CX16-UPDATE writes VERA's configuration flash through VERA's SPI port, which
on most boards needs the JP1 jumper. `X-J1` routes VERA's SPI select to the
flash from the ESP32 instead (CDONE is held low), so no jumper is needed;
`X-J0` ends it. It only works while VERA is configured, and any reset ends it.
```
OPEN 15,8,15,"X-J1":CLOSE 15
```

#### HTTP endpoints on port 8080

| Request | Purpose |
|---------|---------|
| `POST /esp32.bin` | Firmware update (the body is the `.bin`), then restart |
| `POST /vera.bin`, `GET /vera.bin` | Write or read VERA's configuration flash |
| `POST /run.prg`, `POST /runh.prg` | Run a PRG on the X16 (soft or hard reset) |
| `GET /log` | The last lines of the firmware log |
| `GET /cdone` | CDONE and reset state, SPI counters |
| `POST /i2c` | One X16 I2C register access: 3 bytes, value, register, address (bit 7 set = write) |

There is no authentication on port 8080 (nor on WebDAV): use Calypso on a
network you trust. With Wi-Fi logging on, `/log` can show the Wi-Fi password.

`caly` uses these. Requests that need the X16 (`/vera.bin`, `/i2c`) are
handled one at a time; a second one while the first runs gets 503.

#### Remote keyboard and screen over UDP

UDP port 44444 takes 7-byte packets: absolute mouse X and Y (16 bits each,
low byte first), wheel (signed), buttons, and an X16 key number (bit 7 set
for a release, 0 for no key). `caly remote` sends them.

The 4-byte packet `SCR` + a mode letter asks for the text screen. The X16
driver sends one row per frame; the firmware answers the sender with one
datagram of 60 lines. Mode `U`: screen codes as ASCII in the upper
case/graphics set, `L`: lower/upper case set, `I`: ISO mode, `R`: the raw
4800 screen codes. Graphics characters become `#`. Without an answer from the
driver within 3 seconds the reply is an error line.

#### Network API

X16 programs can open TCP, UDP and raw IP sockets with `NET.BIN`. See
[doc/usage/Network API.md](doc/usage/Network%20API.md).

## Tests

- `make -C tests`: host tests (gcc, ASan and UBSan) of the URL name
  conversion, the ZIP and gzip reader, the index page, FTP listing and JSON
  readers. They need Python 3 and zlib.
- `tests/device/calypso_dav_check.py HOST`: checks the WebDAV server of a
  running Calypso, 129 checks (it creates and deletes files under `/DAVT`).
- `tests/device/nettest`: `NETTEST.PRG` and its PC server
  (`calypso_net_testsrv.py X16_IP`) check the socket API from the X16: DNS,
  TCP echo, a server that closes first, a 200 KB send to a slow reader, and
  the UDP sender address, a UDP port in use, the error bit of a refused
  connect, the capability word, sending after the server closed its side, a
  failed open, reopening an open socket, and UDP send. The server uses TCP
  ports 8790, 8791, 8793 and 8794 and UDP port 8796, and sends to UDP ports
  8792 and 8795 on the X16. The PC's address is compiled in:
  `cl65 -t cx16 -O -DPC_IP=192,168,1,78 -o NETTEST.PRG nettest.c` (the
  included `NETTEST.PRG` uses that one). Load it again before each `RUN`.

## Changes in this fork

Compared with upstream:

- WebDAV server rewritten: class 1 and 2, correct status codes, UTF-8 names,
  file times, recursive `DELETE` and `COPY`, chunked uploads, `Range`.
- Files from HTTP, HTTPS and FTP servers, `CD` to a URL, ZIP and gzip archives
  as directories, `JSON:` values, `$:PATTERN` listings.
- Bluetooth LE keyboards and mice, `SER:` device, `X-F`/`X-R` firmware
  update from the card, `X-J1`/`X-J0`.
- VERA's SD card usable together with Calypso's (`X_VERA_SD`), CDONE and
  reset handling with timeouts, SD card mount retries, VERA flash wake-up.
- DOS names as CMDR-DOS takes them (`0:NAME`, `@0:NAME`, open options by
  first letter), status after `GET#` (ST 64 at end of file, 2 on timeout).
- Socket API fixes, including the bug fixes of upstream pull request #4 by
  gillham, merged here with his commits. Capability bits at `$a0fe` of
  NET.BIN and `net_caps` (`$a012`), defined in `x16/net/net_caps.h`: one bit
  per release's set of new features (release 9 has none), so a program can
  tell this firmware from release 9 and see what it has.
- Every wait in the X16 driver, `CFG.PRG` and `NET.BIN` has a time limit; a
  Calypso that does not answer gives "device not present" instead of a hang.

## License

GPL-3.0-only (`LICENSE`), except the files marked
`SPDX-License-Identifier: MIT` (`LICENSE-MIT`). `components/esp_hid` is a
modified copy of the ESP-IDF component of the same name (Apache-2.0, see
`components/esp_hid/README.md`). `components/libsmb2` is a submodule
([smrobtzz/libsmb2](https://codeberg.org/smrobtzz/libsmb2), LGPL-2.1 or later).
