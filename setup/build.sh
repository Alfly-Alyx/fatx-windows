#!/bin/bash
# Compile tout (drivers avec ecriture) et cree build/fatx-for-windows-setup.exe. Drivers signes si CERT et CLE designent un certificat et sa cle (PEM).
set -e
R=$(cd "$(dirname "$0")/.." && pwd); I=$R/build/setup; mkdir -p "$I"
OUT=$R/build/driver-ecriture DEFS="/DFATX_READ_ONLY=0" "$R/driver/build.sh" >/dev/null; "$R/driver/fmt/build.sh" "$I" >/dev/null
res() { "$R/driver/version.sh" "$1" "$2" "$I/$1.rc"; x86_64-w64-mingw32-windres "$I/$1.rc" "$I/$1.o"; }
res fatxctl.exe "FATX for Windows command-line tool"; res volformat.exe "FATX for Windows setup: installs VolFormat"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -static -s -o "$I/fatxctl.exe" "$R/tools/fatxctl.c" "$I/fatxctl.exe.o"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -static -s -o "$I/volformat.exe" "$R/setup/volformat.c" "$I/volformat.exe.o" -lwinhttp -lbcrypt -ladvapi32
for n in fatxfsd fatxvol; do
  if [ -n "$CERT" ]; then
    osslsigncode sign -certs "$CERT" -key "$CLE" -h sha256 -ph -in "$R/build/driver-ecriture/$n.sys" -out "$I/$n.tmp" >/dev/null; mv "$I/$n.tmp" "$I/$n.sys"
  else cp "$R/build/driver-ecriture/$n.sys" "$I/$n.sys"; fi
done
for t in optimisation alerte; do (printf '\xff\xfe'; sed 's/$/\r/' "$R/setup/$t.xml" | iconv -f UTF-8 -t UTF-16LE) > "$I/$t.xml"; done
cd "$R/setup"; makensis -V2 -INPUTCHARSET UTF8 ${NSIS_DEFS--DTEST_SIGNING} "-DIN=$I" "-DOUT=$R/build/fatx-for-windows-setup.exe" installer.nsi
ls -l "$R/build/fatx-for-windows-setup.exe"
