# Usage : portees.py fichier.sys... ; erreur si un bloc __try commence ou finit a l'adresse de retour d'un appel (voir separer dans build.sh).
import os, re, struct, subprocess, sys


def lire(f):
    d = open(f, 'rb').read(); pe, = struct.unpack_from('<I', d, 60); n, = struct.unpack_from('<H', d, pe + 6); o, = struct.unpack_from('<H', d, pe + 20); opt = pe + 24
    base, = struct.unpack_from('<Q', d, opt + 24); secs = [struct.unpack_from('<IIII', d, opt + o + 40 * k + 8) for k in range(n)]; ex, taille = struct.unpack_from('<II', d, opt + 112 + 3 * 8)

    def place(r): return next(rp + r - va for vs, va, rs, rp in secs if va <= r < va + max(vs, rs))

    retours, avant = {}, None
    for l in subprocess.run([os.environ.get('OBJDUMP', 'llvm-objdump-20'), '-d', '--no-show-raw-insn', f], capture_output=True, text=True, check=True).stdout.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\s+(\S+)(.*)', l)
        if not m: continue
        if avant and avant[0].startswith('call'): retours[int(m[1], 16) - base] = avant[1].strip()
        avant = m[2], m[3]
    total, faux = 0, []
    for k in range(taille // 12):
        debut, fin, u = struct.unpack_from('<III', d, place(ex) + 12 * k); p = place(u)
        if not d[p] >> 3 & 3: continue                       # pas de traitement d'exception
        q = p + 4 + 2 * (d[p + 2] + 1 & ~1); n, = struct.unpack_from('<I', d, q + 4)
        if not 0 < n < 200: continue
        blocs = [struct.unpack_from('<IIII', d, q + 8 + 16 * i) for i in range(n)]
        if not all(debut <= b[0] <= b[1] <= fin + 1 for b in blocs): continue
        total += n; faux += ['fonction %x, bloc %x, apres call %s' % (debut, b[0], retours[b[0]]) for b in blocs if b[0] in retours] + ['fonction %x, fin de bloc %x, apres call %s' % (debut, b[1] - 1, retours[b[1] - 1]) for b in blocs if b[1] - 1 in retours]
    return total, faux


mal = 0
for f in sys.argv[1:]:
    total, faux = lire(f); mal += len(faux); print('%s : %d blocs try, %d limites juste apres un appel' % (f, total, len(faux)))
    for x in faux[:20]: print('  ' + x)
sys.exit(mal != 0)
