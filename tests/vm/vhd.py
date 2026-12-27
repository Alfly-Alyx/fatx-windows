"""Copie une image de disque en VHD de taille fixe. Usage : vhd.py image sortie.vhd"""
import os, struct, sys, time
src, dst = sys.argv[1:]; size = os.path.getsize(src); cyl = min(size // 512 // (16 * 63), 65535)
foot = bytearray(struct.pack(">8sIIQI4sI4sQQHBBI", b"conectix", 2, 0x10000, 2**64 - 1, int(time.time()) - 946684800, b"ofx ", 0x10000, b"Wi2k", size, size, cyl, 16, 63, 2) + bytes(4) + os.urandom(16))
foot += bytes(512 - len(foot)); struct.pack_into(">I", foot, 64, ~sum(foot) & 0xFFFFFFFF)
with open(src, "rb") as f, open(dst, "wb") as g:
    while b := f.read(1 << 20): g.write(b)
    g.write(foot)
