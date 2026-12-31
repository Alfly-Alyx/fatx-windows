#!/bin/bash
# Compile le driver depuis Linux. Variables : WDK, SDK (paquets NuGet extraits), OUT, OPT, DEFS.
# Usage : driver/build.sh [fichier ...]   -> $OUT/fatxfsd.sys
# Sans argument, tout est recompile ; sinon seulement les fichiers cites.
# -fasync-exceptions est indispensable : sans cette option, clang suppose qu'un acces memoire ne leve
# pas d'exception, et une erreur disque pendant la lecture du cache (arrachage) echappe au bloc try.
# /Ob1 l'est aussi : clang place sinon dans une fonction paginee (section PAGE) une petite fonction qui prend un
# verrou tournant. Si Windows a retire cette page de la memoire, l'arret est immediat. verrous() le verifie.
# separer() l'est encore : clang met les limites d'un bloc try a l'adresse de retour de l'appel qui les precede. Windows y voit
# une place dans le bloc suivant : une erreur levee par cet appel execute le finally d'un bloc ou l'on n'est pas entre (arret
# immediat), ou deux fois le meme. Microsoft met une instruction nop entre les deux ; ici aussi. portees.py le verifie.
D=$(cd "$(dirname "$0")" && pwd); OUT=${OUT:-$(dirname "$D")/build/driver}; V=10.0.28000.0
WDK=${WDK:-/tmp/wdk/microsoft.windows.wdk.x64/c}; SDK=${SDK:-/tmp/wdk/microsoft.windows.sdk.cpp/c}
K=$WDK/Include/$V; S=$SDK/Include/$V; L=$WDK/Lib/$V/km/x64
export CC=${CC:-clang-cl-20} OUT D
LD=${LD:-lld-link-20}
mkdir -p "$OUT"
[ -f "$OUT/ov.json" ] || python3 -I "$D/vfs-overlay.py" "$OUT/ov.json" "$K/km" "$K/shared" "$S/shared"
export CF="--target=x86_64-pc-windows-msvc /nologo /kernel /GS- ${OPT:-/O2} /Ob1 ${ASY--Xclang -fasync-exceptions} /Zl /Z7 /Gy \
 /D_AMD64_ /DAMD64 /D_WIN64 /DUNICODE /D_UNICODE /DNTDDI_VERSION=0x0A000006 /D_WIN32_WINNT=0x0A00 /DPOOL_NX_OPTIN=1 $DEFS \
 /Dtry=__try /Dexcept=__except /Dfinally=__finally /Dleave=__leave \
 -Xclang -ivfsoverlay -Xclang $OUT/ov.json -imsvc $K/km/crt -imsvc $K/km -imsvc $S/shared \
 -Wno-everything -Werror=implicit-function-declaration -Werror=int-conversion -Werror=return-type -Werror=uninitialized $WARN"
separer() { awk '/^\.Ltmp[0-9]+:/ { if (appel) print "\tnop"; appel = 0 } /^\t[a-z]/ { appel = /^\tcall/ } { print }' "$1" > "$1.nop" && mv "$1.nop" "$1"; }
un() { n=$(basename "$1" .c)
  timeout 90 $CC $CF /clang:-S "/clang:-o$OUT/$n.s" /c "$1" > "$OUT/$n.log" 2>&1 && separer "$OUT/$n.s" && ${AS:-clang-20} --target=x86_64-pc-windows-msvc -c "$OUT/$n.s" -o "$OUT/$n.obj" >> "$OUT/$n.log" 2>&1 || echo "ECHEC $n ($?)"; }
export -f un separer
ALL=("$D"/fsd/*.c "$D"/journal/fatxlog.c "$D"/../core/fatx_geom.c "$D"/../core/fatx_journal.c "$D"/../core/fatx_mask.c); if [ $# -gt 0 ]; then F=("$@"); else F=("${ALL[@]}"); fi
E=$(printf '%s\n' "${F[@]}" | xargs -P4 -I{} bash -c 'un {}')
if [ -n "$E" ]; then echo "$E"; for f in "${F[@]}"; do grep -h "error:" "$OUT/$(basename "$f" .c).log"; done | sed "s#$D/##" | head -${N:-60}; exit 1; fi
OBJ=(); for f in "${ALL[@]}"; do OBJ+=("$OUT/$(basename "$f" .c).obj"); done
res() { "$D/version.sh" "$1" "$2" "$OUT/$1.rc" && ${RC:-llvm-rc-20} /fo "$OUT/$1.res" "$OUT/$1.rc" || exit 1; }
res fatxfsd.sys "FATX for Windows file system driver"; res fatxvol.sys "FATX for Windows volume driver"
# /tsaware:no est indispensable : lld met ce drapeau par defaut et Windows refuse alors le driver (c0000018)
$LD /nologo /driver /tsaware:no /subsystem:native,10.0 /entry:DriverEntry /nodefaultlib /debug /pdb:"$OUT/fatxfsd.pdb" /opt:ref \
 /out:"$OUT/fatxfsd.sys" "$OUT/fatxfsd.sys.res" "${OBJ[@]}" "$L/ntoskrnl.lib" "$L/hal.lib" "$L/bufferoverflowfastfailk.lib" || exit 1
# driver de volumes
VOBJ=()
for f in "$D/vol/fatxvol.c" "$D/journal/fatxlog.c" "$D/../core/fatx_parts.c" "$D/../core/fatx_geom.c"; do
  n=v_$(basename "$f" .c); VOBJ+=("$OUT/$n.obj")
  $CC $CF -Wall -Wno-pragma-pack -Wno-unknown-pragmas /c "$f" "/Fo$OUT/$n.obj" > "$OUT/$n.log" 2>&1 || { echo "ECHEC $n"; grep -h "error:" "$OUT/$n.log" | head -${N:-60}; exit 1; }
done
$LD /nologo /driver /tsaware:no /subsystem:native,10.0 /entry:DriverEntry /nodefaultlib /debug /pdb:"$OUT/fatxvol.pdb" /opt:ref \
 /out:"$OUT/fatxvol.sys" "$OUT/fatxvol.sys.res" "${VOBJ[@]}" "$L/ntoskrnl.lib" "$L/hal.lib" "$L/wdmsec.lib" "$L/bufferoverflowfastfailk.lib" || exit 1
verrous() { ${OBJDUMP:-llvm-objdump-20} -dr --no-show-raw-insn "$@" | awk '/^Disassembly of section/ { sec = $4 } /^[0-9a-f]+ <.*>:$/ { fn = $2 }
  /IMAGE_REL.*(AcquireSpinLock|AcquireVpbSpinLock|AcquireCancelSpinLock|KfRaiseIrql|AcquireInStackQueued)/ && sec !~ /^\.text/ { print "ECHEC verrou tournant dans du code pagine : " sec " " fn " " $NF; n = 1 } END { exit n }'; }
verrous "${OBJ[@]}" "${VOBJ[@]}" || exit 1
python3 -I "$D/portees.py" "$OUT/fatxfsd.sys" "$OUT/fatxvol.sys" || exit 1
ls -l "$OUT/fatxfsd.sys" "$OUT/fatxvol.sys"
