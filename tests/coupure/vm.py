#!/usr/bin/env python3
"""Vraies coupures pendant l'activation puis le retrait de BitLocker sur un volume FATX rempli : une machine virtuelle Windows
Server 2022 (version d'evaluation de Microsoft, KVM) est tuee n'importe quand, puis redemarree. En mode « perte », les ecritures que
le disque n'avait pas encore videes sont perdues au hasard, comme un cache de disque qui n'a plus de courant.
Usage : vm.py systeme.vhd dossier_des_programmes minutes [temoin]   (machine GitHub Linux seulement)"""
import base64, concurrent.futures, os, random, re, shutil, socket, struct, subprocess, sys, threading, time
vhd, prog, minutes = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), int(sys.argv[3])
temoin = 'temoin' in sys.argv[4:]; seed = int(time.time()); here = os.path.dirname(os.path.abspath(__file__)); W = os.path.dirname(vhd); t0 = time.time(); lock = threading.Lock()
SIZE = 1600 << 20
def say(*a):
    with lock: print(time.strftime('%H:%M:%S'), *a, flush=True)
def run(*a): subprocess.run(a, check=True, stdout=subprocess.DEVNULL)
class Vm:
    def __init__(self, name, system, data, k4=False, work='base;0;', cd=None, log=None):
        self.name = name; self.com = f'{W}/{name}.com'; self.mon = f'{W}/{name}.mon'; self.seen = 0
        for p in (self.com, self.mon):
            if os.path.exists(p): os.remove(p)
        a = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'q35', '-cpu', 'host,pmu=off', '-smp', '2', '-m', '3584', '-vga', 'std', '-display', 'none', '-nic', 'none',
             '-serial', f'file:{self.com}', '-monitor', f'unix:{self.mon},server,nowait', '-drive', f'if=none,id=s,file={system},format=qcow2,cache=unsafe', '-device', 'ide-hd,drive=s,bus=ide.0,bootindex=0']
        if not cd:                                           # le travail de l'agent
            cd = f'{W}/{name}.iso'; os.makedirs(f'{W}/{name}.cd', exist_ok=True); open(f'{W}/{name}.cd/travail.txt', 'w').write(work + '\r\n'); run('genisoimage', '-quiet', '-J', '-r', '-o', cd, f'{W}/{name}.cd')
        if cd: a += ['-drive', f'if=none,id=c,file={cd},format=raw,media=cdrom,readonly=on', '-device', 'ide-cd,drive=c,bus=ide.1']
        if data:
            a += ['-object', 'throttle-group,id=g,x-bps-write=62914560', '-blockdev', f'driver=file,filename={data},node-name=f,discard=unmap', '-blockdev', 'driver=raw,file=f,node-name=r,discard=unmap', '-blockdev', 'driver=throttle,throttle-group=g,file=r,node-name=t,discard=unmap']; top = 't'
            if log: a += ['-blockdev', f'driver=file,filename={log},node-name=l', '-blockdev', 'driver=raw,file=l,node-name=lr', '-blockdev', f'driver=blklogwrites,file=t,log=lr,log-sector-size={4096 if k4 else 512},node-name=b,discard=unmap']; top = 'b'
            a += ['-device', f'nvme,serial=donnees,drive={top},logical_block_size=4096,physical_block_size=4096' if k4 else f'ide-hd,drive={top},bus=ide.2,rotation_rate=1,discard_granularity=512']
        self.p = subprocess.Popen(a, stdout=subprocess.DEVNULL, stderr=open(f'{W}/{name}.err', 'w'))
    def lines(self):
        """lignes nouvelles, completes"""
        try: d = open(self.com, 'rb').read()
        except OSError: return []
        e = d.rfind(b'\n') + 1; n = d[self.seen:e]; self.seen = max(self.seen, e); return [x.strip() for x in n.decode('utf-8', 'replace').split('\n') if x.strip()]
    def photo(self):
        try:
            s = socket.socket(socket.AF_UNIX); s.connect(self.mon); time.sleep(.3); s.sendall(f'screendump {W}/{self.name}.ppm\n'.encode()); time.sleep(2); s.close()
            run('convert', f'{W}/{self.name}.ppm', '-resize', '640x', '-colors', '16', f'{W}/{self.name}.png'); say('IMAGE', self.name, base64.b64encode(open(f'{W}/{self.name}.png', 'rb').read()).decode())
        except Exception as e: say('photo impossible', e)
    def open_monitor(self):
        s = socket.socket(socket.AF_UNIX); s.connect(self.mon); s.settimeout(20); self.sock = s; self.read_monitor()
    def read_monitor(self):
        b = b''
        while not b.endswith(b'(qemu) '):
            d = self.sock.recv(65536)
            if not d: break
            b += d
        return b.decode('latin1')
    def ask(self, text): self.sock.sendall(text.encode() + b'\n'); return self.read_monitor()
    def mem(self, at, n):
        """memoire de la machine, adresse virtuelle du processeur choisi ; rien si elle n'est pas la"""
        f = f'{W}/{self.name}.mem'
        if os.path.exists(f): os.remove(f)
        self.ask(f'memsave {at:#x} {n} "{f}"')
        try: b = open(f, 'rb').read()
        except OSError: return b''
        return b if len(b) == n else b''
    def module(self, at):
        """nom du driver ou du noyau qui contient cette adresse, et distance depuis son debut"""
        for m, size, name in self.mods:
            if m <= at < m + size: return f'{name}+{at - m:x}'
        for page in range(at & ~4095, (at & ~4095) - (24 << 20), -4096):
            h = self.mem(page, 4096)
            if h[:2] != b'MZ': continue
            e = struct.unpack('<I', h[60:64])[0]
            if e > 3000 or h[e:e + 4] != b'PE\0\0': continue
            size = struct.unpack('<I', h[e + 80:e + 84])[0]
            if at >= page + size: return ''
            d, n = struct.unpack('<II', h[e + 24 + 112 + 48:e + 24 + 112 + 56]); name = f'{page:x}'
            for k in range(0, min(n, 280), 28):
                x = self.mem(page + d + k, 28)
                if x and struct.unpack('<I', x[12:16])[0] == 2:
                    l, r = struct.unpack('<II', x[16:24]); c = self.mem(page + r, min(l, 300))
                    if c[:4] == b'RSDS': name = c[24:].split(b'\0')[0].decode('latin1').replace('\\', '/').split('/')[-1]
            self.mods.append((page, size, name)); return f'{name}+{at - page:x}'
        return ''
    def hang(self):
        """ou sont les processeurs, avec leur pile ; puis une interruption non masquable : un Windows vivant s'arrete sur un ecran bleu"""
        try:
            self.open_monitor(); self.mods = []; say(self.name, 'etat :', re.findall(r'VM status: (.*)', self.ask('info status')))
            for turn in range(4): say(self.name, 'processeurs :', ' '.join(re.findall(r'RIP=\w+|RSP=\w+|HLT=\d|CR8=\w+|RFL=\w+', self.ask('info registers -a')))); time.sleep(1)
            self.ask('stop')
            for cpu in (0, 1):
                self.ask(f'cpu {cpu}'); r = self.ask('info registers'); ip, sp = (int(re.search(n + r'=(\w+)', r)[1], 16) for n in ('RIP', 'RSP')); t = [self.module(ip)]; b = b''
                at = sp & ~7
                while len(b) < 24576:
                    n = 4096 - (at & 4095); d = self.mem(at, n)
                    if not d: break
                    b += d; at += n
                for v in struct.unpack(f'<{len(b) // 8}Q', b[:len(b) // 8 * 8]):
                    if v >> 40 == 0xfffff8 and len(t) < 70:
                        m = self.module(v)
                        if m: t.append(m)
                say(self.name, f'pile du processeur {cpu} :', ' '.join(t))
            self.ask('cont'); self.ask('nmi'); time.sleep(60); self.sock.close(); self.photo()
        except Exception as e: say(self.name, 'blocage illisible', repr(e))
    def kill(self): self.p.kill(); self.p.wait()
    def wait_end(self, seconds, mark, on=None):
        """attend la fin ; rend (vrai si mark a ete dit et la machine arretee, lignes)"""
        out = []; end = time.time() + seconds; booted = time.time() + 420; ok = False
        while time.time() < end:
            for l in self.lines():
                out.append(l); booted = None; ok |= l.startswith(mark)
                if on and on(l): return True, out
            if on and on(None): return True, out
            if self.p.poll() is not None: out += self.lines(); return ok or any(l.startswith(mark) for l in out), out
            if booted and time.time() > booted: out.append('ECHEC demarrage bloque'); break
            time.sleep(.05)
        self.photo(); self.hang(); self.kill(); return False, out
def lose(base, log, out, rnd, ss):
    """rejoue le journal des ecritures : tout jusqu'au dernier vidage, puis une partie seulement"""
    run('cp', '--sparse=always', base, out); d = open(log, 'rb'); end = os.path.getsize(log); pos = ss; ent = []; flush = 0
    while pos + 32 <= end:
        d.seek(pos); sec, n, flags, size = struct.unpack('<QQQQ', d.read(32))
        if flags & ~7 or n * ss > 1 << 30 or (sec + n) * ss > SIZE: break
        pos += ss
        if flags & 1: flush = len(ent)
        body = 0 if flags & 4 else n * ss
        if n: ent.append((sec, n, flags, pos))
        pos += body
    lost = 0
    with open(out, 'r+b') as o:
        for i, (sec, n, flags, p) in enumerate(ent):
            if i >= flush and not flags & 2 and rnd.random() < .5: lost += 1; continue
            o.seek(sec * ss)
            if flags & 4:
                if n * ss <= 1 << 26: o.write(bytes(n * ss))
            else: d.seek(p); o.write(d.read(n * ss))
    return len(ent), len(ent) - flush, lost
def report(name, out): 
    for l in out:
        if not l.startswith(('ETAT', 'ECRIT')): say(name, l)
def trial(i):
    rnd = random.Random(seed * 1000 + i); kind = i % 6; k4 = kind in (2, 5); x = 'x' if kind in (1, 2, 4) and not temoin else ''; o = x + ('u' if rnd.random() < .5 else '') + ('e' if i % 2 else ''); perte = i // 2 % 2 == 1; name = f'essai{i}'
    say(name, f"{'NTFS sans driver' if temoin else 'XTAF' if x else 'FATX'}, secteurs {4096 if k4 else 512}, {'espace utilise' if 'u' in o else 'tout'}, {'ecritures en cours, ' if 'e' in o else ''}{'cache du disque perdu' if perte else 'cache du disque garde'}")
    sysd, data = f'{W}/{name}.qcow2', f'{W}/{name}.img'; run('qemu-img', 'create', '-q', '-f', 'qcow2', '-b', f'{W}/base.qcow2', '-F', 'qcow2', sysd); run('cp', '--sparse=always', f"{W}/plein{x}{'4k' if k4 else ''}.img", data); done = 0; bad = []
    for work, mark in (('activer', 'ACTIVATION'), ('retirer', 'RETRAIT')):
        early = rnd.random() < .4; after = not early and rnd.random() < .33; late = rnd.uniform(0, 8);      # after : juste apres la fin du travail de BitLocker
        delay = rnd.uniform(0, 6); goal = rnd.uniform(2, 97); st = {'t': None, 'p': '', 'w': done, 'f': None}; log = f'{W}/{name}.log' if perte else None
        def on(l):
            if l and l.startswith(mark): st['t'] = time.time()
            if l and l.startswith('ECRIT'): st['w'] = int(l.split()[1])
            if l and l.startswith('ETAT') and st['t']: st['p'] = l[5:] or 'FullyDecrypted'        # une fois dechiffre, Windows ne dit plus rien
            if not st['t']: return False
            if early: return time.time() - st['t'] > delay
            if not st['f'] and st['p'] and (st['p'].startswith('FullyEncrypted') if work == 'activer' else st['p'].startswith((' ', 'FullyDecrypted'))): st['f'] = time.time()
            if after: return bool(st['f']) and time.time() - st['f'] > late or time.time() - st['t'] > 300
            m = re.match(r'(EncryptionInProgress|DecryptionInProgress) (\d+)', st['p']); return bool(m) and ((int(m[2]) >= goal) if work == 'activer' else (100 - int(m[2]) >= goal)) or 'FullyEncrypted' in st['p'] and work == 'activer' or time.time() - st['t'] > 240
        if perte: run('cp', '--sparse=always', data, data + '.avant'); open(log, 'wb').close()
        for again in range(3):                               # un demarrage bloque reste un echec ; le suivant dit si le disque y est pour quelque chose
            vm = Vm(name, sysd, data, k4, f'{work};{done};{o}', log=log); cut, out = vm.wait_end(900, mark, on); vm.kill()
            if cut or not any('demarrage bloque' in l for l in out): break
            report(name, out); bad += [l for l in out if l.startswith('ECHEC')]; say(name, f'nouveau demarrage des memes disques, {again + 1}')
            if perte: run('cp', '--sparse=always', data, data + '.avant'); open(log, 'wb').close()
        for l in vm.lines():
            out.append(l)
            if l.startswith('ECRIT'): st['w'] = int(l.split()[1])
        report(name, out); done = st['w']; bad += [l for l in out if l.startswith('ECHEC')]
        if not cut: bad.append(f'{work} : pas arrive a la coupure')
        extra = ''
        if perte: n, late, lost = lose(data + '.avant', log, data + '.neuf', rnd, 4096 if k4 else 512); os.replace(data + '.neuf', data); extra = f', {n} ecritures dont {late} non videes, {lost} perdues'; os.remove(data + '.avant'); os.remove(log)
        say(name, f"COUPE pendant {work}, {time.time() - (st['t'] or time.time()):.1f} s apres le debut, {st['p']}{', travail fini' if st['f'] else ''}, {done} fichiers ecrits{extra}")
        if not cut or any('demarrage bloque' not in l for l in bad): break
    if cut and all('demarrage bloque' in l for l in bad):
        vm = Vm(name, sysd, data, k4, f'finir;{done};{o}'); ok, out = vm.wait_end(900, 'FINI'); report(name, out); bad += [l for l in out if l.startswith('ECHEC')] + ([] if ok else ['fin : pas fini'])
        with open(data, 'rb') as d:
            m = d.read(512); d.seek(struct.unpack('<I', m[454:458])[0] * (4096 if k4 else 512)); h = d.read(4)
        if h != (b'\xebR\x90N' if temoin else b'XTAF' if x else b'FATX'): bad.append(f'premier secteur {h}')
    say(name, 'RATE : ' + ' | '.join(bad) if bad else 'REUSSI')
    for p in (sysd, data): os.remove(p)
    return not bad
if __name__ == '__main__':
    say('processeur', re.findall(r'model name\s*: (.*)', open('/proc/cpuinfo').read())[:1])
    cd = f'{W}/cd'; shutil.rmtree(cd, True); shutil.copytree(prog, cd)
    for n in ('preparer.ps1', 'agent.ps1'): shutil.copy(f'{here}/{n}', cd)
    if temoin: open(f'{cd}/temoin.txt', 'w').close()
    shutil.copy(f'{here}/unattend.xml', f'{cd}/Unattend.xml'); shutil.copy(f'{here}/unattend.xml', f'{cd}/Autounattend.xml'); run('genisoimage', '-quiet', '-J', '-r', '-allow-limited-size', '-o', f'{W}/cd.iso', cd)
    run('qemu-img', 'create', '-q', '-f', 'qcow2', '-b', vhd, '-F', 'vpc', f'{W}/base.qcow2')
    vm = Vm('installation', f'{W}/base.qcow2', None, cd=f'{W}/cd.iso'); start = time.time(); out = []
    while time.time() - start < 1800 and vm.p.poll() is None:
        for l in vm.lines(): say('installation', l); out.append(l)
        time.sleep(1)
        if not out and int(time.time() - start) in (240, 600, 1200): vm.photo()
    if vm.p.poll() is None: vm.photo(); vm.kill()
    if 'PREPARE' not in out and not any('PREPARE' == l for l in vm.lines()): sys.exit('installation ratee')
    vm = Vm('base', f'{W}/base.qcow2', None); ok, out = vm.wait_end(1200, 'FINI'); report('base', out)
    if not ok: sys.exit('demarrage de base rate')
    def fill(v):
        x, k = v; n = f"plein{x}{'4k' if k else ''}"; run('truncate', '-s', str(SIZE), f'{W}/{n}.img'); run('qemu-img', 'create', '-q', '-f', 'qcow2', '-b', f'{W}/base.qcow2', '-F', 'qcow2', f'{W}/{n}.qcow2')
        vm = Vm(n, f'{W}/{n}.qcow2', f'{W}/{n}.img', k, f'remplir;0;{x}'); ok, out = vm.wait_end(900, 'FINI'); report(n, out); os.remove(f'{W}/{n}.qcow2'); return ok and not any(l.startswith('ECHEC') for l in out)
    with concurrent.futures.ThreadPoolExecutor(3) as ex:
        if not all(ex.map(fill, [('', False), ('x', False), ('', True), ('x', True)])): sys.exit('remplissage rate')
        say('graine', seed); res = []; i = 0; todo = set()
        while True:
            while len(todo) < 3 and time.time() - t0 < minutes * 60: todo.add(ex.submit(trial, i)); i += 1
            if not todo: break
            done, todo = concurrent.futures.wait(todo, return_when=concurrent.futures.FIRST_COMPLETED); res += [f.result() if not f.exception() else say('ERREUR', repr(f.exception())) or False for f in done]
    say(f'TOTAL : {len(res)} essais, {2 * len(res)} coupures, {res.count(False)} rates'); sys.exit(1 if not res or False in res else 0)
