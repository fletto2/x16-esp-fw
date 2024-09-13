## How to setup Calypso
### 1. Update X16 ROM & Calypso Driver
1. Download the following files and put them on your X16's SD card:
- The latest ROM release from [here](https://codeberg.org/smrobtzz/x16-rom/releases). The file you want is called `rom.bin`.
- The Calypso driver [here](https://codeberg.org/smrobtzz/x16-esp-fw/releases). The file you want is called `drvinst.prg`.
- X16 update utility from [here](https://github.com/FlightControl-User/x16-flash/releases/download/r3.0.0/CX16-UPDATE-R3.0.0.PRG).

2. Ensure Calypso is _not_ installed on your X16 yet and power your X16 on. Run `CX16-UPDATE-R3.0.0.PRG` and follow the prompts to update the ROM.

3. Run `drvinst.prg` & follow the instructions on screen to install the Calypso driver.

### 2. Format your microSD card & insert it into Calypso
The microSD card used in Calypso must use MBR and have a single FAT32 partition. The partition can be any size.

- These are the same requirements as the X16 kernel.
- Do not use exFAT.
- exFAT is not supported.
- NTFS is not supported.
- Any other filesystem is not supported and will not work.
- If you just bought a microSD card it is probably formatted with exFAT.
- Format it with FAT32.

### 3. Install & enable Calypso
1. Turn off your X16
2. Ensure Calypso is disconnected from power and install it on top of the VERA module on your X16. No SD card should be in the integrated SD card on VERA.
3. Turn your X16 on and run the MENU command

![X16 startup screen with MENU typed in](x16_1.png)

4. Navigate to `CONTROL PANEL` using the arrow keys and press enter to open it.

![X16 MENU with CONTROL PANEL selected](x16_2.png)

5. Navigate to `DEVICES` and open it.

![X16 CONTROL PANEL with DEVICES selected](x16_3.png)

6. Change `#8` to `CALYPSO` using the left or right arrow key. Then navigate to `EXIT` and press enter to go back.

![CONTROL PANEL DEVICES menu with CALYPSO next to #8](x16_4.png)

7. Navigate to `SAVE SETTINGS` and press enter __three__ times to save your changes. Then reset your X16.

![X16 CONTROL PANEL with SAVE SETTINGS selected](x16_5.png)

### 4. Configure Calypso

1. LOAD and RUN `cfg.prg`. This program is included with Calypso so you don't need to download anything.

2. Use the `Configure WiFi` option to connect to a WiFi network.

3. Select the `Save settings to flash` option when you are done, then reset your X16.
