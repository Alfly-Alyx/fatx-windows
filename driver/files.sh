#!/bin/bash
# Compile tout ce que l'installation a la main demande, dans un seul dossier. Usage : driver/files.sh [dossier]
# Drivers signes si CERT et CLE designent un certificat et sa cle (PEM).
set -e
R=$(cd "$(dirname "$0")/.." && pwd); I=$(realpath -m "${1:-$R/build/files}"); mkdir -p "$I"
OUT=$R/build/driver-ecriture DEFS="/DFATX_READ_ONLY=0 $DEFS" "$R/driver/build.sh" >/dev/null; "$R/driver/fmt/build.sh" "$I" >/dev/null
for n in fatxfsd fatxvol; do
  if [ -n "$CERT" ]; then
    osslsigncode sign -certs "$CERT" -key "$CLE" -h sha256 -ph -in "$R/build/driver-ecriture/$n.sys" -out "$I/$n.tmp" >/dev/null; mv "$I/$n.tmp" "$I/$n.sys"
  else cp "$R/build/driver-ecriture/$n.sys" "$I/$n.sys"; fi
done
"$R/driver/version.sh" fatxctl.exe "FATX for Windows command-line tool" "$I/fatxctl.rc"; x86_64-w64-mingw32-windres "$I/fatxctl.rc" "$I/fatxctl.o"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -static -s ${DEFS//\/D/-D} -o "$I/fatxctl.exe" "$R/tools/fatxctl.c" "$R/tools/fatxresize.c" "$R"/core/fatx{,_geom,_check,_resize,_mask}.c "$I/fatxctl.o"; rm -f "$I"/*.rc "$I"/*.o
for t in tasks/optimisation.xml tasks/alerte.xml tasks/reprise.xml fatx.reg fmt/volformat.reg; do (printf '\xff\xfe'; sed 's/$/\r/' "$R/driver/$t" | iconv -f UTF-8 -t UTF-16LE) > "$I/$(basename "$t")"; done
cp "$R/LICENSE" "$I/LICENSE.txt"; cp "$R/driver/fsd/LICENSE-MS-PL.txt" "$R/driver/fmt/LICENSE-VolFormat-sdk.txt" "$I/"
ls -l "$I"
