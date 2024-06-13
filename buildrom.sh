#!/bin/bash
64tass -L dos_ext/31.lst -b --m65816 -Wall -D i2c=0 -o x16/dos_ext/31.bin x16/common/spi.asm x16/dos_ext/driver.asm
64tass -L dos_ext/31_i2c.lst -b --m65816 -Wall -D i2c=1 -o x16/dos_ext/31_i2c.bin x16/common/spi.asm x16/dos_ext/i2c.asm x16/dos_ext/driver.asm
truncate --size=507904 $1
cat $1 x16/dos_ext/31.bin > rom.bin
cat $1 x16/dos_ext/31_i2c.bin > rom_i2c.bin
