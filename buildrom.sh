#!/bin/bash
64tass -L dos_ext/31.lst -b --m65816 -Wall -D i2c=0 -o x16/dos_ext/31.bin x16/common/spi.asm x16/dos_ext/driver.asm
cp $1 rom.bin
dd if=/dev/zero bs=524288 count=1 | tr '\000' '\377' >> rom.bin
truncate --size=507904 rom.bin
cat x16/dos_ext/31.bin >> rom.bin
