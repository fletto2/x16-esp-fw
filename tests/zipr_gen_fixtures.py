#!/usr/bin/env python3
# Writes the archives for test_zipr.c into the directory given as argument.
import gzip, hashlib, os, struct, sys, zipfile

def blob(n, seed):
    out = bytearray()
    i = 0
    while len(out) < n:
        # half random, half repeats: compresses, but not to nothing
        out += hashlib.sha256(b"%d-%d" % (seed, i)).digest() + b"ABCDEFGH" * 4
        i += 1
    return bytes(out[:n])

d = sys.argv[1]
os.makedirs(d, exist_ok=True)

with zipfile.ZipFile(os.path.join(d, "basic.zip"), "w") as z:
    z.writestr("HELLO.PRG", b"\x01\x08hello", zipfile.ZIP_STORED)
    z.writestr("big.bin", blob(300000, 1), zipfile.ZIP_DEFLATED)
    z.writestr("empty.txt", b"", zipfile.ZIP_STORED)
    z.writestr("Games/", b"")
    z.writestr("Games/One.prg", blob(5000, 2), zipfile.ZIP_DEFLATED)
    z.writestr("Games/Sub/Two.prg", blob(70000, 3), zipfile.ZIP_STORED)
    z.writestr("docs/readme.txt", b"read me", zipfile.ZIP_DEFLATED)
    z.writestr("docs/deep/er/file.txt", b"deep", zipfile.ZIP_STORED)
    z.writestr("../evil.txt", b"x")
    z.writestr("a/./b.txt", b"x")

with zipfile.ZipFile(os.path.join(d, "comment.zip"), "w") as z:
    z.writestr("a.txt", b"with comment", zipfile.ZIP_DEFLATED)
    # the comment holds a fake end record, and is longer than the first look
    z.comment = b"PK\x05\x06" + b"\x00" * 18 + b"c" * 3000

with zipfile.ZipFile(os.path.join(d, "empty.zip"), "w") as z:
    pass

# directories in mixed case and out of order, a file and a directory of one name
with zipfile.ZipFile(os.path.join(d, "dup.zip"), "w") as z:
    for n in ("d/f.txt", "D/g.txt", "d/", "x", "x/y", "p/q/r/s.txt", "P/Q/t.txt", "p/z.txt", "P/q/R/u.txt"):
        z.writestr(n, b"" if n.endswith("/") else b"x")

# long directory names, each one twice, to come close to ZIPR_MAX_CDIR (1 MB)
with zipfile.ZipFile(os.path.join(d, "many.zip"), "w") as z:
    for i in range(3900):
        z.writestr("a" * 200 + "%04d/x" % (i % 1950), b"")

# 16 directories deep is listed, 17 is not
with zipfile.ZipFile(os.path.join(d, "deep.zip"), "w") as z:
    z.writestr("ok.txt", b"x")
    z.writestr("a/" * 16 + "in.txt", b"x")
    z.writestr("b/" * 17 + "out.txt", b"x")

open(os.path.join(d, "big.bin"), "wb").write(blob(300000, 1))
open(os.path.join(d, "two.bin"), "wb").write(blob(70000, 3))

with open(os.path.join(d, "plain.gz"), "wb") as f:
    with gzip.GzipFile(filename="orig-name.bin", mode="wb", fileobj=f, mtime=0) as g:
        g.write(blob(300000, 1))
with open(os.path.join(d, "noname.gz"), "wb") as f:
    with gzip.GzipFile(filename="", mode="wb", fileobj=f, mtime=0) as g:
        g.write(b"tiny")

# the encrypted flag patched into a copy of comment.zip
raw = bytearray(open(os.path.join(d, "comment.zip"), "rb").read())
cd = raw.rfind(b"PK\x01\x02")
struct.pack_into("<H", raw, cd + 8, struct.unpack_from("<H", raw, cd + 8)[0] | 1)
open(os.path.join(d, "encrypted.zip"), "wb").write(raw)
