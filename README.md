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
[WIP ROM with DOS & HID support (2024-05-21 v2)](https://codeberg.org/smrobtzz/x16-rom/releases/download/3/rom.bin)

USB mice and keyboards can be connected to Calypso and will work the same as PS/2 peripherals. USB hubs are not supported.

`I2CPOKE $11, $7F, 0` - Hand over control of the SD card & SPI bus to Calypso, enabling WebDAV @ http://calypso.local

`I2CPOKE $11, $7F, 1` - Return control of the SD card & SPI bus to X16

#### Calypso as a DOS device
This feature is a WIP, and has bugs and missing features. 

To use Calypso as a DOS device, open the X16 control panel, navigate to DEVICES, and change one of them to CALYPSO, then reboot.
This will automatically do the first I2CPOKE above on power on, so accessing the devices labeled "CBDOS/IEC" will not work as expected. 

If your X16 doesn't power on or gets stuck at the banner after enabling this feature, remove the battery and power cycle it.
