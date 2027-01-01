#!/bin/bash
# Cree build/essai (et l'archive ZIP) : drivers avec ecriture, signes avec un certificat de test, images et scripts.
# Usage : CERT=cert.pem CLE=cle.pem tests/sandbox/paquet.sh archive.zip
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); E=$R/build/essai; P=$E/programmes; mkdir -p "$P/images" "$E/sortie"
CERT=$CERT CLE=$CLE DEFS=$DEFS "$R/driver/files.sh" "$P" >/dev/null; cp "$R/README.md" "$P/"      # les essais lancent les commandes du README
cp "$R/build/driver-ecriture/"{fatxfsd,fatxvol}.pdb "$P/"
OUT=$R/build/driver-ecriture "$R/tests/refus/build.sh"; osslsigncode sign -certs "$CERT" -key "$CLE" -h sha256 -ph -in "$R/build/driver-ecriture/refus.sys" -out "$P/refus.tmp" >/dev/null; mv "$P/refus.tmp" "$P/refus.sys"   # essais seulement
OUT=$R/build/driver-ecriture "$R/tests/refusmem/build.sh"; osslsigncode sign -certs "$CERT" -key "$CLE" -h sha256 -ph -in "$R/build/driver-ecriture/refusmem/fatxfsd.sys" -out "$P/refusmem.tmp" >/dev/null; mv "$P/refusmem.tmp" "$P/refusmem.sys"   # essais seulement
openssl x509 -in "$CERT" -outform DER -out "$P/essai.cer"
x86_64-w64-mingw32-gcc -O2 -Wall -static -s -o "$P/fatxtool.exe" "$R/tools/fatxtool.c" "$R"/core/*.c
[ -f "$P/images/attendu.json" ] || python3 -I "$R/tests/sandbox/images.py" "$R/fatxtool" "$P/images"
cp "$R/tests/sandbox/essai.ps1" "$R/tests/sandbox/suivi.ps1" "$R/tests/sandbox/suite.ps1" "$R/tests/sandbox/"{fenetres,disque,echange,fve,reparation,chiffre,arrachage,objets,bitlocker,dechiffrer,chkdsk,reformatage,taille,coupe,manque,reseau,croissance,plein,demontage,refus,manuel,memoire,debranche}.ps1 "$R/tests/sandbox/ecran-bleu.ps1" "$P/"; cp "$R/tests/sandbox/lancer.ps1" "$R/tests/sandbox/LISEZMOI.txt" "$E/"
A=$(realpath -m "$1"); cd "$E"; python3 -I - "$A" <<'PY'
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    for d, _, fs in os.walk("."):
        for f in fs: z.write(os.path.join(d, f))
    z.writestr("sortie/", "")
PY
ls -l "$A"
