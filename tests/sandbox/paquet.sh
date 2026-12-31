#!/bin/bash
# Cree build/essai (et l'archive ZIP) : drivers avec ecriture, signes avec un certificat de test, images et scripts.
# Usage : CERT=cert.pem CLE=cle.pem tests/sandbox/paquet.sh archive.zip
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); E=$R/build/essai; P=$E/programmes; mkdir -p "$P/images" "$E/sortie"
OUT=$R/build/driver-ecriture DEFS="/DFATX_READ_ONLY=0 $DEFS" "$R/driver/build.sh" >/dev/null
for n in fatxfsd fatxvol; do
  osslsigncode sign -certs "$CERT" -key "$CLE" -h sha256 -ph -in "$R/build/driver-ecriture/$n.sys" -out "$P/$n.tmp" >/dev/null; mv "$P/$n.tmp" "$P/$n.sys"; cp "$R/build/driver-ecriture/$n.pdb" "$P/"
done
OUT=$R/build/driver-ecriture "$R/tests/refus/build.sh"; osslsigncode sign -certs "$CERT" -key "$CLE" -h sha256 -ph -in "$R/build/driver-ecriture/refus.sys" -out "$P/refus.tmp" >/dev/null; mv "$P/refus.tmp" "$P/refus.sys"   # essais seulement
openssl x509 -in "$CERT" -outform DER -out "$P/essai.cer"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -static -s -o "$P/fatxctl.exe" "$R/tools/fatxctl.c"
"$R/driver/fmt/build.sh" "$P" >/dev/null
# le meme programme avec une autre empreinte : il doit refuser le fichier telecharge
x86_64-w64-mingw32-gcc -O2 -Wall -municode -static -s -DVF_VERSION='L"1.1"' -DVF_SHA256="\"$(printf 0%.0s {1..64})\"" -o "$P/volformat-refus.exe" "$R/setup/volformat.c" -lwinhttp -lbcrypt -ladvapi32
x86_64-w64-mingw32-gcc -O2 -Wall -static -s -o "$P/fatxtool.exe" "$R/tools/fatxtool.c" "$R"/core/*.c
for t in optimisation alerte; do (printf '\xff\xfe'; sed 's/$/\r/' "$R/setup/$t.xml" | iconv -f UTF-8 -t UTF-16LE) > "$P/$t.xml"; done
[ -f "$P/images/attendu.json" ] || python3 -I "$R/tests/sandbox/images.py" "$R/fatxtool" "$P/images"
cp "$R/tests/sandbox/essai.ps1" "$R/tests/sandbox/suivi.ps1" "$R/tests/sandbox/installeur.ps1" "$R/tests/sandbox/"{fenetres,disque,fve,reparation,chiffre,arrachage,objets,bitlocker,dechiffrer,chkdsk,reformatage,taille,refus}.ps1 "$R/tests/sandbox/ecran-bleu.ps1" "$P/"; cp "$R/tests/sandbox/lancer.ps1" "$R/tests/sandbox/LISEZMOI.txt" "$E/"
A=$(realpath -m "$1"); cd "$E"; python3 -I - "$A" <<'PY'
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    for d, _, fs in os.walk("."):
        for f in fs: z.write(os.path.join(d, f))
    z.writestr("sortie/", "")
PY
ls -l "$A"
