#!/bin/bash
# Compile tout et cree build/openfatx-setup.exe. Drivers signes si CERT et CLE designent un certificat et sa cle (PEM).
set -e
R=$(cd "$(dirname "$0")/.." && pwd); I=$R/build/setup; mkdir -p "$I"
"$R/driver/build.sh" >/dev/null; "$R/driver/fmt/build.sh" "$I" >/dev/null
x86_64-w64-mingw32-gcc -O2 -Wall -municode -static -s -o "$I/fatxctl.exe" "$R/tools/fatxctl.c"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -static -s -o "$I/volformat.exe" "$R/setup/volformat.c" -lwinhttp -lbcrypt -ladvapi32
for n in openfatx fatxvol; do
  if [ -n "$CERT" ]; then
    osslsigncode sign -certs "$CERT" -key "$CLE" -h sha256 -ph -in "$R/build/driver/$n.sys" -out "$I/$n.tmp" >/dev/null; mv "$I/$n.tmp" "$I/$n.sys"
  else cp "$R/build/driver/$n.sys" "$I/$n.sys"; fi
done
cd "$R/setup"; makensis -V2 -INPUTCHARSET UTF8 ${NSIS_DEFS--DTEST_SIGNING} "-DIN=$I" "-DOUT=$R/build/openfatx-setup.exe" openfatx.nsi
ls -l "$R/build/openfatx-setup.exe"
