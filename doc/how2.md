## How to setup Calypso

### 0. Format your microSD card
The microSD card used in Calypso must use MBR and have a single FAT32 partition. The partition can be any size.

- These are the same requirements as the X16 kernel.
- Do not use exFAT.
- exFAT is not supported.
- NTFS is not supported.
- Any other filesystem is not supported and will not work.
- If you just bought a microSD card it is probably formatted with exFAT.
- Format it with FAT32.

### 1. Connect Calypso to Wifi

Create a file called `calypso.ini` on the root of your microSD card with the contents below and insert it into Calypso:
```
[wifi]
ssid = <ssid>
password = <password>
```
Replace `<ssid>` with the name of the WiFi network you want to connect to and `<password>` with the password.

### 2. Update Calypso
1. Download the latest firmware release from [here](https://codeberg.org/smrobtzz/x16-esp-fw/releases). The file you want is called `x16_esp_fw.bin`. Future updates will be posted here as well, so check back occasionally and follow this procedure again.

![Releases page with x16_esp_fw.bin highlighted](fw.png)

2. Connect Calypso to power using the USB Type-C port. Don't install Calypso on your X16 yet.

3. Using a computer connected to the same network as Calypso, run this command from the directory you downloaded `x16_esp_fw.bin` to:
```
curl -X POST --data-binary @x16_esp_fw.bin http://calypso.local:8080/esp32.bin
```

### 3. Update X16
1. Download the latest ROM release from [here](https://codeberg.org/smrobtzz/x16-rom/releases). The file you want is called `rom.bin`. Future updates will be posted here as well, so check back occasionally and follow this procedure again. Also download the X16 update utility from [here](https://github.com/FlightControl-User/x16-flash/releases/download/r3.0.0/CX16-UPDATE-R3.0.0.PRG). Place both on your X16's SD card.

![Releases page with rom.bin highlighted](rom.png)

2. Ensure Calypso is _not_ installed on your X16 yet and power your X16 on. Run `CX16-UPDATE-R3.0.0.PRG` and follow the prompts to update the ROM.

### 4. Enable Calypso
1. Ensure Calypso is disconnected from power and install it on top of the VERA module on your X16. Calypso should have the microSD card containing `calypso.ini` from earlier. No SD card should be in the integrated SD card on VERA.
2. Turn your X16 and run the MENU command

![X16 startup screen with MENU typed in](x16_1.png)

3. Navigate to `CONTROL PANEL` using the arrow keys and press enter to open it.

![X16 MENU with CONTROL PANEL selected](x16_2.png)

4. Navigate to `DEVICES` and open it.

![X16 CONTROL PANEL with DEVICES selected](x16_3.png)

5. Change `#8` to `CALYPSO` using the left or right arrow key. Then navigate to `EXIT` and press enter to go back.

![CONTROL PANEL DEVICES menu with CALYPSO next to #8](x16_4.png)

6. Navigate to `SAVE SETTINGS` and press enter __three__ times to save your changes.

![X16 CONTROL PANEL with SAVE SETTINGS selected](x16_5.png)

7. Reset your X16 and Calypso is now set up.
