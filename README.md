# How to setup Calypso
See [here](./doc/how2.md) for information on first-time setup of Calypso.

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

#### ESP32 OTA updates
The ESP32 can be updated over WiFi with an HTTP POST to http://calypso.local:8080/esp32.bin

For example, to update the firmware with the file `build/x16_esp_fw.bin`, run:
```
curl -X POST --data-binary @build/x16_esp_fw.bin http://calypso.local:8080/esp32.bin
```

