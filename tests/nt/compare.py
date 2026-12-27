#!/usr/bin/env python3
"""Compare ce que lit le driver (lire.exe sous Wine) avec les fichiers d'origine et avec fatxtool.
Usage : compare.py fatxtool lire.exe lanceur dossier [nombre] [graine]"""
import os, random, subprocess, sys, zlib
tool, exe, wine, work = sys.argv[1:5]
count = int(sys.argv[5]) if len(sys.argv) > 5 else 10
seed = int(sys.argv[6]) if len(sys.argv) > 6 else 1
CHARS = "abcXYZ019 -_&'()[]{}!#$%@^`~+=,;."

def run(*a, ok=True):
    r = subprocess.run(a, capture_output=True)
    if ok and r.returncode: sys.exit(f"{a} : {r.returncode} {r.stdout[-300:]} {r.stderr[-300:]}")
    return r

for n in range(seed, seed + count):
    rnd = random.Random(n); img = f"{work}/alea.img"; sec = rnd.choice([512, 4096])
    size = rnd.choice([8, 40, 200, 1200, 5000]) << 20; spc = rnd.choice([32, 32, 8, 64, 128] if sec == 512 else [4, 8, 16])
    kind = rnd.choice(["fatx", "xtaf"])
    if os.path.exists(img): os.unlink(img)
    with open(img, "wb") as f: f.truncate(size)
    t = lambda *a, ok=True: run(tool, "-s", str(sec), img, *a, ok=ok)
    t("format", kind, str(spc)); want = {}; dirs = [""]; budget = size // 3
    for k in range(rnd.choice([30, 120, 400])):
        d = rnd.choice(dirs[-3:]); name = "".join(rnd.choice(CHARS) for _ in range(rnd.choice([1, 8, 20, 42]))).strip(" .") or "x"
        if rnd.random() < .1: name = name[:-1] + "é"
        p = f"{d}/{name}"
        if p.upper() in (x.upper() for x in want) or len(p) > 200: continue
        if rnd.random() < .12:
            if t("mkdir", p, ok=False).returncode == 0: want[p] = None; dirs.append(p)
            continue
        data = rnd.randbytes(min(budget, rnd.choice([0, 1, 511, 4096, 16384, 70000, 700000])))
        with open(f"{work}/src", "wb") as f: f.write(data)
        if t("put", f"{work}/src", p, ok=False).returncode == 0: want[p] = (len(data), zlib.crc32(data)); budget -= len(data)
        if want and rnd.random() < .3:                                  # des trous, pour fragmenter la suite
            v = rnd.choice(list(want))
            if want[v] and t("rm", v, ok=False).returncode == 0: budget += want.pop(v)[0]
    r = run(wine, exe, img, str(sec), ok=False); got = {}
    lines = r.stdout.decode("latin-1").splitlines()
    for l in lines:
        if not l.startswith("\\"): continue
        w = l.rsplit(" ", 5)
        q = l.rsplit(" ", 4)
        if q[0].endswith("\\") and q[1] == "0": got[q[0][:-1].replace("\\", "/")] = None
        else: got[w[0].replace("\\", "/")] = (int(w[1]), int(w[5], 16))
    fold = lambda d: {k.encode("latin-1", "replace"): v for k, v in d.items()}
    free = t("info").stdout.decode("latin-1")
    dfree = next((l.split("libres ")[1].split()[0] for l in lines if l.startswith("volume")), "?")
    good = r.returncode == 0 and fold(got) == fold(want) and f" {dfree} libres" in free
    print(n, kind, sec, spc, size >> 20, "Mo", len(want), "entrees", "ok" if good else "ECHEC", flush=True)
    if not good:
        a, b = fold(got), fold(want)
        print([(k, b.get(k), a.get(k)) for k in set(a) | set(b) if a.get(k, 0) != b.get(k, 0)][:6], free, lines[:1], lines[-4:]); sys.exit(1)
