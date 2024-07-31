# How to setup Calypso
See [here](./doc/how2.md) for information on first-time setup of Calypso.

## How to build
Install esp-idf & 64tass, then:
```
git clone --recursive https://codeberg.org/smrobtzz/x16-esp-fw

make -C x16/net
idf.py build
```

## Features
These features are available after setting up Calypso.

#### WebDAV

A WebDAV server is available at http://calypso.local. You can use it to move files to and from your X16's SD card without removing the SD card and even while your X16 is in use.

#### USB keyboard or mouse
USB keyboards and mice can be connected to the built-in USB Type-A port on Calypso and will work just like PS/2 keyboards and mice do. Hubs are not currently supported, and some devices may not work.

#### Load & run PRG on X16
Uploading a PRG to http://calypso.local:8080/run.prg will load & run that PRG. This feature
(ab)uses the AUTOBOOT.X16 functionality, so your existing AUTOBOOT.X16 will not run.

For example, to run the program `TEST.PRG`, run:
```
curl -X POST --data-binary @TEST.PRG http://calypso.local:8080/run.prg
```

You can also use the `runh.prg` endpoint, which performs a hard reset of the X16. This may be needed if your program has used `stp` or has the default IRQ handler disabled:
```
curl -X POST --data-binary @TEST.PRG http://calypso.local:8080/runh.prg
```

#### ESP32 OTA updates
The ESP32 can be updated over WiFi with an HTTP POST to http://calypso.local:8080/esp32.bin

For example, to update the firmware with the file `build/x16_esp_fw.bin`, run:
```
curl -X POST --data-binary @build/x16_esp_fw.bin http://calypso.local:8080/esp32.bin
```

#### VERA updates
VERA can be flashed using the following command (assuming `VERA.BIN` contains the VERA bitstream release you want to install):
```
curl -X POST --data-binary @VERA.BIN http://calypso.local:8080/vera.bin
```

You can also dump the existing VERA firmware using:
```
curl -O http://calypso.local:8080/vera.bin
```

#### Interactive config
Provided on the [Releases page](https://codeberg.org/smrobtzz/x16-esp-fw/releases) is `cfg.prg` program which can be used to configure WiFi, hostname, logging options, etc. `net.bin` must also be placed in the same directory as `cfg.prg`.
