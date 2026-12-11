## Network API
### About
A high-level network API is available for X16 programs to access the internet without having to worry about hardware-specific details.

The API is distributed as NET.BIN, which is compiled into the firmware. The API is designed to be replicated by other hardware / emulators, so other implementations may require placing NET.BIN on your SD card.

### Usage
To use the API, load NET.BIN into any RAM bank at $a000. Subroutines are implemented through a jump table at $a000. The current layout of the jump table is:

| Address      | Subroutine                      |
|--------------|---------------------------------|
| $a000        | net_open                        |
| $a003        | net_close                       |
| $a006        | net_send                        |
| $a009        | net_recv                        |
| $a00c        | net_poll                        |
| $a00f        | net_gethostbyname               |
| $a012        | net_caps                        |
| $a015..$a0fd | reserved for future subroutines |
| $a0fe        | capability bits (word, see below) |

Calling one of these functions can be done like:

```
jsr $a000      ; call net_open
```

All arguments are passed through direct page registers r0..r16, and the values of CPU registers after calls to the API should not be relied upon.

To make code easier to read & write, headers are provided for 64tass and prog8 that name these subroutines and their arguments.

- `x16/net/api.asm` - use with 64tass
- `x16/net/net.p8` - use with prog8

#### Capabilities
The word at $a0fe (low byte first) says which sets of features the firmware has.
A bit stands for the features that came out together in a release; the last
official release (9) and older have $0000 there (the area is zero filled). Treat
$0000 as "release 9 or older", and do not call `net_caps` then, its jump table
entry is zeros. Each later set of features gets the next bit.

When NET.BIN is read from the Calypso (`LOAD"NET.BIN"` from its device), the
firmware puts its own bits in the word as it sends the file, so the word
describes the firmware you are talking to. A NET.BIN file from elsewhere (a
card, another implementation) has only bit 0 ($0001); `net_caps` returns the
firmware's bits then.

| Bit   | Name (`x16/net/net_caps.h`) | Set |
|-------|-----------------|-----|
| 0     | NET_CAP_SET1    | set 1, the first after release 9 |
| 1     | NET_CAP_VERA_SD | VERA's SD card usable next to Calypso's (build option `X_VERA_SD`) |
| 2     | NET_CAP_SET2    | set 2: more of the socket API |
| 3..15 | reserved        | 0 |

Test a feature by its own name; several names give the same bit:

| Name               | Bit | Feature |
|--------------------|-----|---------|
| NET_CAP_NET_CAPS   | 0 | `net_caps` |
| NET_CAP_SOCK_ERROR | 0 | `net_poll` error bit 2 with the code in bits 5-7 |
| NET_CAP_TCP_SEND   | 0 | `net_send` takes what fits in the send buffer, 0 when it is full |
| NET_CAP_POLL_SYNC  | 0 | `net_poll` waits for the ESP32 before it reads the status |
| NET_CAP_UDP_BIND   | 0 | UDP `net_open` fails on a port in use |
| NET_CAP_URL        | 0 | `HTTP://`, `HTTPS://`, `FTP://` files, `CD` to a URL |
| NET_CAP_ARCHIVE    | 0 | ZIP and gzip archives as directories |
| NET_CAP_JSON       | 0 | `JSON:`_name_`?`_path_ |
| NET_CAP_SER        | 0 | `SER:` device |
| NET_CAP_BLE        | 0 | Bluetooth LE keyboards and mice |
| NET_CAP_FW_UPDATE  | 0 | `X-F`, `X-R` |
| NET_CAP_JP1        | 0 | `X-J1`, `X-J0` |
| NET_CAP_DIR_FILTER | 0 | `$:PATTERN` and `=P`/`=D`/`=A` filters |
| NET_CAP_DRIVE0     | 0 | `0:NAME`, `@0:NAME`, `S0:NAME` |
| NET_CAP_EOF_ST     | 0 | ST 64 after the last `GET#`, 2 on a timeout |
| NET_CAP_VERA_SD    | 1 | VERA's SD card usable next to Calypso's |
| NET_CAP_TCP_HALF_CLOSE | 2 | `net_poll` bit 3 when the peer closed its side; `net_send` still works until `net_close` |
| NET_CAP_OPEN_STATUS    | 2 | a failed `net_open` shows in `net_poll` at once (`$E4`), also a TCP address of all zeros |
| NET_CAP_REOPEN         | 2 | `net_open` closes a socket that is still open |
| NET_CAP_UDP_SEND       | 2 | `net_send` on a UDP socket |

The same names are in `api.asm` (`net.CAP_URL`, ..., `net.BIN_CAPS` = $a0fe; without the `NET_` prefix)
and `net.p8`.

```
lda $a0fe      ; capability bits, low byte (bank of NET.BIN selected)
ldx $a0ff      ; high byte
```

#### IP addresses
Some subroutines may utilize IP addresses in the `r1` through `r9l` registers. These consist of the bytes of an IPv4 or IPv6 in `r1` through `r8`, and the number `4` or `6` in `r9l`.

#### Sockets
Sockets are numbered from 0. The amount of available sockets is implementation-defined, but guaranteed to be at least 4. Calypso has 4 (0-3).

Types of sockets include:

| Name         | Value |
|--------------|-------|
| SOCK_RAW     | 0     |
| SOCK_TCP     | 1     |
| SOCK_DBG     | 2     |
| SOCK_SERIAL  | 3     |
| SOCK_UDP     | 4     |
| SOCK_INVALID | 5-255 |

##### SOCK_RAW  
`SOCK_RAW` sockets are raw IP sockets. Data sent to a `SOCK_RAW` socket must not include the IP header. Data received from a `SOCK_RAW` socket will include the IP header, however.

##### SOCK_TCP
Bidirectional TCP sockets. Currently, these sockets always behave as if `TCP_NODELAY` was set, but that may become a configurable option in the future.

`net_open` starts the connection and returns at once. Poll the socket until the connected bit is set before sending. When the server closes the connection, the connected bit is cleared and bit 3 is set; data already received can still be read, and data can still be sent until the socket is closed. `net_close` frees the connection on the ESP32, also when the server closed it first. `net_open` on a socket that is still open closes it first.

`net_send` takes what fits in the send buffer (about 5.7 KB) and returns that size. A size of 0 with result 0 means the buffer is full: poll and send the rest later.

##### SOCK_DBG  
`SOCK_DBG` sockets are used to provide simple and extensible formatted output for debugging purposes.

Data sent to a `SOCK_DBG` socket takes consists of a one-byte "tag", followed by extra data specific to that tag.

| Tag            | Value | Data |
|----------------|-------|------|
| DBG_TAG_STR    | 0     | Null-terminated ASCII string with LF line endings |
| DBG_TAG_INT8	| 1     | Base (see below), 8-bit signed integer  |
| DBG_TAG_UINT8	| 2     | Base (see below), 8-bit unsigned integer  |
| DBG_TAG_INT16	| 3     | Base (see below), 16-bit signed integer  |
| DBG_TAG_UINT16	| 4     | Base (see below), 16-bit unsigned integer  |
| DBG_TAG_INT32	| 5     | Base (see below), 32-bit signed integer  |
| DBG_TAG_UINT32	| 6     | Base (see below), 32-bit unsigned integer  |

`DBG_BASE_HEX` = 0
`DBG_BASE_DEC` = 1

##### SOCK_SERIAL
A socket of type `SOCK_SERIAL` controls the RS-232 interface of Calypso.

```
arg0
-----xxx: Baudrate 0-7      9600 / 19200 / 38400 / 57600 / 115200 / 230400 / 460800 / 921600
---xx---: Flow control 0-3  none / SW / HW(CTS_RTS)
-xx-----: Data bits 0-3     5 / 6 / 7 / 8

arg1
------xx: Stop bits 0-3     1 / 1.5 / 2
----xx--: Parity bits 0-3   disable / even / odd
```

Pinout

| Feature   | RS-232 | ESP pin | EV2   | Notes                      |
|-----------|--------|---------|-------|----------------------------|
| TX (out)  | T1     | 10      | USER4 | OK                         |
| DTR (out) | T2     | 23      | SCL2  | Unused. RTSC in schematics |
| RTS (out) | T3     | 7       | USER3 | OK. DTRC in schematics     |
| RX (in)   | R1     | 11      | USER5 | OK                         |
| DSR (in)  | R2     | 6       | USER2 | Unused                     |
| CTS (in)  | R3     | 5       | USER1 | OK                         |
| DCD (in)  | R4     | 24      | SDA2  | Unused                     |
| RI (in)   | R5     | 4       | USER0 | Unused                     |

##### SOCK_UDP
UDP socket. `net_open` binds it to the local port in arg0 (low byte) and arg1 (high byte); port 0 takes any free port. The IP address is not used.

Every datagram, sent or received, starts with a 19 byte header: the address and port of the other side. `net_send` sends the data after the header to that address and port, and its "size sent" includes the header. Each `net_recv` returns one datagram, prefixed with its sender:

| Offset | Size | Contents |
|--------|------|----------|
| 0      | 16   | IP address of the other side (IPv4 in the first 4 bytes) |
| 16     | 1    | Address type, 4 or 6 |
| 17     | 2    | Port of the other side, low byte first |
| 19     | n    | Payload |

A datagram longer than the buffer is cut to the buffer size; the rest is lost.

#### Result codes
| Value | Meaning |
|-------|---------|
| 0     | Success |
| 1     | Failure: no free connection, a TCP address of all zeros, connect refused at once, UDP port already in use, invalid socket type, send error, or a host name that did not resolve |

Other non-zero values are failures too.

When `net_open` fails, the socket's status shows an error with code 7 (`$E4`: error, SOCK_ERR_OTHER) at once, so a caller that only polls does not wait for a connection that will never come.

## Subroutines

### net_open
Opens a socket.
##### Arguments
```
r1..r9l - IP address (see above)
r9h     - Socket
r10l    - Socket type
r10h    - arg0 / target socket L
r11l    - arg1 / target socket H
```
##### Return values
```
r1l     - Result code (see above)
```

### net_close
Closes a socket.
##### Arguments
```
r1l     - Socket
```
##### Return values
```
None (subject to change)
```

### net_send
Send data to socket. See above regarding specific considerations for `SOCK_RAW` and `SOCK_DBG` sockets.
##### Arguments
```
r1l      - Socket
r1h..r2l - Size of data
r2h..r3l - Address of data
```
##### Return values
```
r1l      - Result code (see above)
r1h..r2l - Size sent successfully
```
At most 16384 bytes per call. For TCP the size sent can be less than the size given (see `SOCK_TCP`).

### net_recv
Receive data from socket. See above regarding specific considerations for `SOCK_RAW` sockets.
##### Arguments
```
r1l      - Socket
r1h..r2l - Size of buffer
r2h..r3l - Address of buffer
```
##### Return values
```
r1l      - Result code (see above)
r1h..r2l - Size received
```
At most 16384 bytes per call. A size of 0 means no data is waiting.

### net_poll
Retrieve the current status of all sockets.
##### Arguments
```
None
```
##### Return values
```
1 byte status value for each socket, starting at r1l

[bit 0] - Data is available for reading (SOCK_STAT_HAS_DATA)
[bit 1] - Connected (SOCK_STAT_CONNECTED)
[bit 2] - An error occurred (SOCK_STAT_ERROR); bits 5-7 are only valid with it
[bit 3] - The peer closed its side of the connection; "Connected" is
          clear, but sending is still possible until the socket is closed
          (SOCK_STAT_PEER_CLOSED)
[bit 4] - Reserved
[bits 5-7] - Error code (if applicable):
    0 - Connection aborted (SOCK_ERR_ABRT)
    1 - Connection reset (SOCK_ERR_RST)
    2 - Connection closed (SOCK_ERR_CLSD)
    7 - Other error occurred (SOCK_ERR_OTHER)
```
A refused or reset TCP connection clears the connected bit and sets bit 2 with the code (a refused connect gives `$24`: error, reset). `net_open` on the socket clears both.

`net_poll` waits until the ESP32 is ready to answer before it reads the status (the ESP32 resets its SPI slave for each queued transfer, and a read during that gives wrong bits). The wait is bounded; after it the status is read anyway.

### net_gethostbyname
Resolve a hostname to an IP address.
##### Arguments
```
r1       - Address of ASCII name
r2l      - Length of name
```
##### Return values
```
r1..r9l  - IP address (see above)
r9h      - Result code (see above)
```
A name that is already an address (`192.168.1.5`) is converted without a DNS query. A name that does not resolve returns 1 and the address 0.

### net_caps
The firmware's capability bits (see "Capabilities"). Only call it when the word
at $a0fe is not $0000. Not needed for a NET.BIN read from the Calypso, whose
word already has the firmware's bits.
##### Arguments
```
None
```
##### Return values
```
r1       - Capability bits, $0000 if the firmware does not have the command or
           does not answer
```
NET_EMU.BIN (for emulators) returns $0000.
