## Features
### File interface (sa<15, FS mounted)
| Feature   | Syntax          | Description             |
|:----------|:----------------|:------------------------|
| Read      | *file*,?,R      | Open file for reading   |
| Write     | *file*,?,W      | Open file for writing   |
| Append    | *file*,?,A      | Open file for appending |
| Modify    | *file*,?,M      | Open file for modifying |
| Directory | $               | Get directory listing   |
*? = ignored*

### Pseudo-files
These behave like actual files, sometimes

| What       | Syntax (ASCII)           | Description                        |
|:-----------|:-------------------------|:-----------------------------------|
| HTTP file  | http://*address*/*path*  | Download a file using COPY command |
| HTTPS file | https://*address*/*path* | Download a file using COPY command |

### Standard command interface (sa=15)
| Command | Syntax         | Description   |
|:--------|:---------------|:--------------|
| COPY    | C:*DEST*=*SRC* | Copies a file |

### Extended command interface (sa=15)
| Command             | Syntax (ASCII)         | Description           |
|:--------------------|:-----------------------|:----------------------|
| EXT-MOUNT           | X-M:*URI*              | Mount a device        |
| EXT-UNMOUNT         | X-U                    | Unmount a device      |
| EXT-WIFI-CONNECT    | X-WC:*SSID*:*PASSWORD* | Connect to WiFi       |
| EXT-WIFI-DISCONNECT | X-WD                   | Disconnect from WiFi  |

### Supported devices for EXT-MOUNT
| Device            | URI                                 |
|:------------------|:------------------------------------|
| SMB 2.0 Server    | SMB://*user*@*address*/*share name* |
| FAT32 SD card\*   | SD://*partition*                    |
\* *partition* is currently ignored and defaults to the first partition
---
## Examples
These examples work from BASIC and assume you have selected device 31
```
@#31 : REM SELECT DEVICE 31
```
### Connect to WiFi
```
@"X-WC:SSID:PASSWORD"
```
### Download file to SD card
```
@"X-M:SD://1" : REM MOUNT SD CARD PARTITION 1
@"C:DEST.PRG=HTTPS://EXAMPLE.COM/SRC.PRG" : REM DOWNLOAD FILE TO DEST.PRG
```
### Connect to SMB server
```
@"X-M:smb://user@255.255.255.255/share_name"
```
