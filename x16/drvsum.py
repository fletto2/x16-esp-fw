#!/usr/bin/env python3
"""Print DRVSUM for drvinst: the Fletcher-16 style sum (imgsum in drvinst.asm)
of the 16 KB driver image at $4000 in the PRG.

Usage: drvsum.py DRV.PRG   (prints $hhll: s2 high, s1 low)
"""
import sys

d = open(sys.argv[1], 'rb').read()
base = d[0] | d[1] << 8
img = d[2 + 0x4000 - base:2 + 0x8000 - base]
assert len(img) == 0x4000, len(img)
s1 = s2 = 0
for b in img:
    s1 = (s1 + b) & 255
    s2 = (s2 + s1) & 255
print(f"${s2:02x}{s1:02x}")
