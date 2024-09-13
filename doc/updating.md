## Updating Calypso ESP32 Firmware and X16 Driver
### 1. Update Calypso ESP32 Firmware
If you're setting up Calypso for the first time, skip this part.

Download the latest `x16_esp_fw.bin` from [here](https://codeberg.org/smrobtzz/x16-esp-fw/releases) and install using [caly](https://codeberg.org/smrobtzz/caly):
```
caly update x16_esp_fw.bin
```
Or `curl`:
```
curl -X POST --data-binary @x16_esp_fw.bin http://calypso.local:8080/esp32.bin
```

### 2. Update X16 ROM & Calypso Driver
1. Download the following files and put them on your X16's SD card:
- The latest ROM release from [here](https://codeberg.org/smrobtzz/x16-rom/releases). The file you want is called `rom.bin`.
- The Calypso driver [here](https://codeberg.org/smrobtzz/x16-esp-fw/releases). The file you want is called `drvinst.prg`.
- X16 update utility from [here](https://github.com/FlightControl-User/x16-flash/releases/download/r3.0.0/CX16-UPDATE-R3.0.0.PRG).

2. Ensure Calypso is _not_ installed on your X16 yet and power your X16 on. Run `CX16-UPDATE-R3.0.0.PRG` and follow the prompts to update the ROM.

3. Run `drvinst.prg` & follow the instructions on screen to install the Calypso driver.
