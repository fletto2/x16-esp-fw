## Updating ESP32 Over WiFi
This method requires having already connected Calypso to WiFi using `cfg.prg`. If this method doesn't work, or you haven't connected to WiFi, you can try [Updating ESP32 Over USB](#updating-esp32-over-usb).

1. Download the latest `x16_esp_fw.bin` from [here](https://codeberg.org/smrobtzz/x16-esp-fw/releases). Make sure you download the `.bin` file, not the `.elf` file. 

2. Install using [caly](https://codeberg.org/smrobtzz/caly):
```
caly update x16_esp_fw.bin
```
Or `curl`:
```
curl -X POST --data-binary @x16_esp_fw.bin http://calypso.local:8080/esp32.bin
```

3. Calypso is now up to date

## Updating ESP32 Over USB
If you haven't connected Calypso to WiFi yet or had trouble updating its firmware over WiFi, you can update the USB Type C port.

1. Download the latest `x16_esp_fw.elf` from [here](https://codeberg.org/smrobtzz/x16-esp-fw/releases). Make sure you download the `.elf` file, not the `.bin` file.

2. Download the lastest version of espflash from [here](https://github.com/esp-rs/espflash/releases). The file you want starts with `espflash-` and ends with the OS type you're going to use to perform the update.

3. Extract `espflash` (or `espflash.exe`), and put the `x16_esp_fw.elf` file from earlier into the same directory.

4. Plug Calypso into your computer and run the following command:
```
espflash flash --baud 460800 --before=default-reset --after=hard-reset --flash-mode dio --flash-freq 80mhz --flash-size 4mb x16_esp_fw.elf
```

5. Calypso is now up to date
