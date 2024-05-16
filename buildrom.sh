#!/bin/bash
64tass -L dos_drv/28.lst -b --m65816 -Wall -o dos_drv/28.bin dos_drv/driver.s
truncate --size=458752 $1
cat $1 dos_drv/28.bin > rom.bin
truncate --size=524288 rom.bin
