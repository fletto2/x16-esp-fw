#### Clone repo
```
git clone --recursive https://codeberg.org/smrobtzz/libsmb2.git
```

#### Build & install with
```
idf.py -p/dev/whatever flash
```

#### Create calypso.ini on SD card containing
```
[wifi]
ssid = something
password = the password
```

You can also specify debug options, which may impact performance
```
[debug]
log = all,dos0,dos1,webdav,flash,i2c,usb,wifi,sd,reset
```

#### Update X16 ROM
[WIP ROM with DOS & HID support (2024-05-21 v2)](https://codeberg.org/smrobtzz/x16-rom/releases/download/3/rom.bin)

USB mice and keyboards can be connected to Calypso and will work the same as PS/2 peripherals. USB hubs are not currently supported.

#### Calypso as a DOS device & WebDAV server
These features are a WIP, and have bugs and missing features.

To use Calypso as a DOS device, open the X16 control panel, navigate to DEVICES, and change one of them to CALYPSO, then reboot.

This will also enable a WebDAV server, accessible at http://calypso.local

If your X16 doesn't power on or gets stuck at the banner after enabling this feature, remove the battery and power cycle it.


#### ESP32 OTA updates
The ESP32 can be updated over WiFi with an HTTP POST to http://calypso.local:8080/esp32.bin

For example, to update the firmware with the file `build/x16_esp_fw.bin`, run:
```
curl -X POST --data-binary @build/x16_esp_fw.bin http://calypso.local:8080/esp32.bin
```

#### Load & run PRG on X16
Uploading a PRG to http://calypso.local:8080/run.prg will load & run that PRG. This feature
(ab)uses the AUTOBOOT.X16 functionality, so your existing AUTOBOOT.X16 will not run.

Requires Calypso as device 8.

For example, to run the program `TEST.PRG`, run:
```
curl -X POST --data-binary @TEST.PRG http://calypso.local:8080/run.prg
```
