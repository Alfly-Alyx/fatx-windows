#!/usr/bin/env python3
"""Nomme les adresses relevees par vm.py (« pile du processeur ») quand Windows se bloque : fonctions de Microsoft, d'apres ses
fichiers de symboles publics, et module dont le nom n'a pas pu etre lu, cherche parmi ceux du disque.
Usage : symboles.py dossier_de_windows dossier_de_travail module+distance... ?+distance+adresse_de_retour"""
import glob, os, re, struct, subprocess, sys, urllib.request
win, work = sys.argv[1:3]
class Pe:
    def __init__(self, path):
        self.path = path; d = self.d = open(path, 'rb').read(); e = struct.unpack_from('<I', d, 60)[0]
        if d[:2] != b'MZ' or d[e:e + 4] != b'PE\0\0' or d[e + 24:e + 26] != b'\x0b\x02': raise ValueError
        n, opt = struct.unpack_from('<H', d, e + 6)[0], struct.unpack_from('<H', d, e + 20)[0]; self.size = struct.unpack_from('<I', d, e + 80)[0]; self.dirs = e + 24 + 112
        self.sec = [struct.unpack_from('<IIII', d, e + 24 + opt + 40 * i + 8) for i in range(n)]; self.pub = None
        self.base = struct.unpack_from('<Q', d, e + 48)[0]
    def at(self, rva, n):
        for vs, va, rs, ro in self.sec:
            if va <= rva < va + rs: return self.d[ro + rva - va:ro + rva - va + n]
        return b''
    def imports(self):
        r = struct.unpack_from('<I', self.d, self.dirs + 8)[0]; out = []
        while r:
            x = self.at(r, 20)
            if len(x) < 20 or not any(x): break
            out.append(self.at(struct.unpack_from('<I', x, 12)[0], 80).split(b'\0')[0].decode('latin1').lower()); r += 20
        return out
    def debug(self):
        r, n = struct.unpack_from('<II', self.d, self.dirs + 48)
        for k in range(0, n, 28):
            x = self.at(r + k, 28)
            if len(x) == 28 and struct.unpack_from('<I', x, 12)[0] == 2:
                c = self.at(struct.unpack_from('<I', x, 20)[0], 300); a, b, s = struct.unpack_from('<IHH', c, 4)
                return c[24:].split(b'\0')[0].decode().replace('\\', '/').split('/')[-1], f'{a:08X}{b:04X}{s:04X}{c[12:20].hex().upper()}{struct.unpack_from("<I", c, 20)[0]:X}'
        return None, None
    def name(self, rva):
        """fonction publique qui precede cette adresse"""
        if self.pub is None:
            self.pub = []; pdb, key = self.debug()
            try:
                p = f'{work}/{key}.pdb'
                if not os.path.exists(p): open(p, 'wb').write(urllib.request.urlopen(f'https://msdl.microsoft.com/download/symbols/{pdb}/{key}/{pdb}', timeout=120).read())
                t = subprocess.run(['llvm-pdbutil', 'dump', '-publics', p], capture_output=True, text=True).stdout
                for n, s, o in re.findall(r'S_PUB32 .*?`(.*?)`\s+flags = .*?, addr = (\d+):(\d+)', t): 
                    if 0 < int(s) <= len(self.sec): self.pub.append((self.sec[int(s) - 1][1] + int(o), n))
                self.pub.sort()
            except Exception as e: print('pas de symboles', pdb, key, repr(e))
        b = [x for x in self.pub if x[0] <= rva]
        return f'{b[-1][1]}+{rva - b[-1][0]:x}' if b else '?'
    def code(self, a, b):
        t = subprocess.run(['llvm-objdump', '-d', '--no-show-raw-insn', f'--start-address={self.base + a:#x}', f'--stop-address={self.base + b:#x}', self.path], capture_output=True, text=True).stdout
        return [l.strip() for l in t.splitlines() if re.match(r'\s*[0-9a-f]+:', l)]
files = glob.glob(f'{win}/System32/drivers/*.sys') + [x for x in glob.glob(f'{win}/System32/*') if re.search(r'(?i)/(hal\.dll|kd.*\.dll|ntoskrnl\.exe|mcupdate.*\.dll|pshed\.dll|bootvid\.dll|ci\.dll|win32k.*\.sys|ext-ms.*\.dll|.*\.sys)$', x)]
pes = []
for f in files:
    try: pes.append(Pe(f))
    except (ValueError, struct.error, OSError): pass
print(len(pes), 'modules')
byname = {}
for p in pes:
    try: byname.setdefault((p.debug()[0] or '?').lower(), p)
    except (struct.error, UnicodeDecodeError): pass
for m in ('storport.pdb', 'storahci.pdb'):
    if m in byname: print(m, 'importe', byname[m].imports())
for a in sys.argv[3:]:
    m, *o = a.split('+'); o = [int(x, 16) for x in o]
    if m != '?':
        p = byname.get(m.lower()); print(a, ':', p.name(o[0]) if p else 'module absent'); continue
    for p in pes:                                            # l'adresse de retour suit un appel
        b = p.at(o[1] - 6, 6)
        if p.size <= max(o) or len(b) < 6 or not (b[1] == 0xe8 or b[:2] == b'\xff\x15'): continue
        if b[1] == 0xe8 and not 0 <= o[0] - (o[1] + struct.unpack('<i', b[2:])[0]) < 0x1000: continue
        c = p.code(o[0] - 48, o[0] + 32)
        if not any(re.match(f'{p.base + o[0]:x}:', l) for l in c): continue
        print('CANDIDAT', os.path.basename(p.path), p.debug()[0], ': en cours', p.name(o[0]), ', retour', p.name(o[1])); print('\n'.join('    ' + l for l in c))
