#!/bin/bash
# Disques Xbox et Xbox 360 fabriques (fichiers creux) : chaque partition doit etre retrouvee avec sa taille exacte.
set -e
T=$(cd "$(dirname "$0")/.." && pwd)/fatxtool; W=$(mktemp -d); trap 'rm -r "$W"' EXIT; cd "$W"; head -c 5000 "$T" > f
mk() { "$T" -o $2 ${3:+-l $3} d format $1 ${4:-32}; [ -n "$5" ] || "$T" -o $2 ${3:+-l $3} d put f /default.xbe; }
want() { "$T" d parts | awk '{print $1, $3, $5}' > r; diff r - || { echo "ECHEC $1"; exit 1; }; echo "ok $1"; }
truncate -s 0 d; truncate -s 8004132864 d                          # Xbox d'origine, 8 Go
mk fatx 0x8CA80000 0x1F400000; mk fatx 0xABE80000 0x1312D6000; for o in 0x80000 0x2EE80000 0x5DC80000; do mk fatx $o 0x2EE00000 32 vide; done
want "Xbox 8 Go" <<< "C 0x8CA80000 0x1F400000
E 0xABE80000 0x1312D6000
X 0x80000 0x2EE00000
Y 0x2EE80000 0x2EE00000
Z 0x5DC80000 0x2EE00000"
truncate -s 80026361856 d; mk fatx 0x1DD156000                     # 80 Go : F jusqu'a la fin
"$T" d parts | grep "^F " | grep -q "0x$(printf %X $((80026361856 - 0x1DD156000)))" && echo "ok F 80 Go"
truncate -s 250059350016 d; mk fatx 0x1DD156000 $((0x0FFFFFFF * 512 - 0x1DD156000)) 128     # 250 Go, F limitee a 137 Go
"$T" d parts | grep "^F " | grep -q "$(printf %X $((0x0FFFFFFF * 512 - 0x1DD156000)))" && echo "ok F limitee"
mk fatx $((0x0FFFFFFF * 512)) "" 64
"$T" d parts | grep -q "^G  *-o 0x1FFFFFFE00" && echo "ok G"
truncate -s 0 d; truncate -s 250059350016 d                        # Xbox 360
mk xtaf 0x10C080000 0xCE30000; mk xtaf 0x118EB0000 0x8000000; mk xtaf 0x120EB0000 0x10000000; mk xtaf 0x130EB0000
want "Xbox 360 250 Go" <<< "SystemExt 0x10C080000 0xCE30000
SystemAux 0x118EB0000 0x8000000
Compat 0x120EB0000 0x10000000
Content 0x130EB0000 0x$(printf %X $((250059350016 - 0x130EB0000)))"
truncate -s 0 d; truncate -s 2000398934016 d                       # table PARTINFO, F de 1 To
python3 -I - <<'P'
import struct
e=[(b"DRIVE F",0x1DD156000//512,1<<31),(b"DRIVE G",0x1DD156000//512+(1<<31),1<<30)]
t=b"****PARTINFO****"+bytes(32)+b"".join(struct.pack("<16sIIII",n.ljust(16),0x80000000,a,l,0) for n,a,l in e)
open("d","r+b").write(t)
P
mk fatx 0x1DD156000 0x10000000000 128; mk fatx $((0x1DD156000 + 0x10000000000)) 0x8000000000 128
"$T" d parts | grep -c "^DRIVE [FG]" | grep -qx 2 && echo "ok table PARTINFO"
truncate -s 0 d; truncate -s 100M d; "$T" d parts | grep -q aucune && echo "ok disque vide"
