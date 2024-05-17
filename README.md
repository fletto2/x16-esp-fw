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
      no spaces between options  ^^^^^^^^^^^^^^^^^^^^^
```

#### Update X16 ROM
[WIP ROM with DOS & HID support](https://codeberg.org/smrobtzz/x16-rom/releases/download/1/rom.bin)

USB mice and keyboards can be connected to Calypso and will work the same as PS/2 peripherals. USB hubs are not supported.

`I2CPOKE $11, $7F, 0` - Hand over control of the SD card & SPI bus to Calypso, enabling WebDAV @ http://calypso.local

`POKE $2B2, 1` - Change device #8 to Calypso. This is a WIP, and has missing features and bugs.
