#!/usr/bin/env python3
"""Cree l'image d'un petit disque avec trois partitions FATX, pour arrache.exe.
Usage : petitdisque.py fatxtool image secteur"""
import struct, subprocess, sys
tool, img, sec = sys.argv[1], sys.argv[2], int(sys.argv[3])
parts = [(b"DRIVE C", 2048, 8192, 32768), (b"DRIVE E", 10240, 6144, 4096), (b"DRIVE F", 16384, 16384, 16384)]
with open(img, "wb") as f:
    f.write(b"****PARTINFO****" + bytes(32) + b"".join(struct.pack("<16sIIII", n.ljust(16), 0x80000000, a, l, 0) for n, a, l, _ in parts))
    f.truncate(33000 * 512 // 4096 * 4096)
for _, a, l, c in parts:
    subprocess.run([tool, "-s", str(sec), "-o", str(a * 512), "-l", str(l * 512), img, "format", "fatx", str(max(1, c // sec))], check=True)
