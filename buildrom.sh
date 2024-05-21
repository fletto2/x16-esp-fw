#!/bin/bash
64tass -L dos_drv/31.lst -b --m65816 -Wall -o dos_drv/31.bin dos_drv/driver.s dos_drv/i2c.s
truncate --size=507904 $1
cat $1 dos_drv/31.bin > rom.bin
