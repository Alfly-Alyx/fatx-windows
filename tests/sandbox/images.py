"""Prepare les images de l'essai. Usage : images.py fatxtool dossier_de_sortie
disque.img : disque entier avec table de partitions, trois volumes FATX ; vhd.pied : pied de 512 octets a ajouter pour en faire un VHD ;
xtaf.img : un volume XTAF seul. attendu.json : taille et SHA-256 de chaque fichier."""
import hashlib, json, os, random, struct, subprocess, sys, tempfile, time
tool, out = os.path.abspath(sys.argv[1]), sys.argv[2]; rnd = random.Random(7); want = {}
PARTS = [(b"DRIVE C", 2048, 65536), (b"DRIVE E", 67584, 65536), (b"DRIVE F", 133120, 128000)]
def run(img, where, *a): subprocess.run([tool, *where, img, *a], check=True, stdout=subprocess.DEVNULL)
def fill(img, where, kind, spc, key):
    run(img, where, "format", kind, str(spc)); files = want[key] = {}
    dirs = ["", "/UDATA", "/UDATA/4d530004", "/UDATA/4d530004/Sauvegarde 1", "/TDATA", "/Jeux", "/vide"]
    for d in dirs[1:]: run(img, where, "mkdir", d)
    sizes = [0, 1, 511, 512, 513, 4095, 4096, 4097, 16384, 65537, 5000001]
    with tempfile.TemporaryDirectory() as t:
        for i in range(150):
            n = sizes[i] if i < len(sizes) else rnd.randrange(60000); data = rnd.randbytes(n)
            d = dirs[i % 6]; name = ["default.xbe", "un nom de quarante-deux caracteres exact.x"][i] if i < 2 else f"Fichier {i}.bin"
            open(f"{t}/s", "wb").write(data); p = f"{d}/{name}"; run(img, where, "put", f"{t}/s", p)
            files[p[1:].replace("/", "\\")] = [n, hashlib.sha256(data).hexdigest().upper()]
    run(img, where, "check")
def blank(p, n):
    with open(p, "wb") as f: f.truncate(n)
disk = f"{out}/disque.img"; blank(disk, 128 << 20)
with open(disk, "r+b") as f: f.write(b"****PARTINFO****" + bytes(32) + b"".join(struct.pack("<16sIIII", n.ljust(16), 0x80000000, a, l, 0) for n, a, l in PARTS))
for i, (n, a, l) in enumerate(PARTS): fill(disk, ["-o", str(a * 512), "-l", str(l * 512)], "fatx", 32, f"disque{i}")
blank(f"{out}/xtaf.img", 64 << 20); fill(f"{out}/xtaf.img", [], "xtaf", 32, "xtaf0")
size = 128 << 20                                    # VHD de taille fixe = l'image suivie d'un pied de 512 octets
cyl = (size // 512) // (16 * 63)
foot = bytearray(struct.pack(">8sIIQI4sI4sQQHBBI", b"conectix", 2, 0x10000, 2**64 - 1, int(time.time()) - 946684800, b"ofx ", 0x10000, b"Wi2k", size, size, cyl, 16, 63, 2) + bytes(4) + rnd.randbytes(16))
foot += bytes(512 - len(foot)); struct.pack_into(">I", foot, 64, ~sum(foot) & 0xFFFFFFFF)
open(f"{out}/vhd.pied", "wb").write(foot)
json.dump(want, open(f"{out}/attendu.json", "w"), indent=0)
