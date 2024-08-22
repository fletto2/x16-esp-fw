## How to build
Install esp-idf, then:
```
git clone --recursive https://codeberg.org/smrobtzz/x16-esp-fw
idf.py build
```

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

#### USB keyboard or mouse
USB keyboards and mice can be connected to the built-in USB Type-A port on Calypso and will work just like PS/2 keyboards and mice do. Hubs are not currently supported, and some devices may not work.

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
