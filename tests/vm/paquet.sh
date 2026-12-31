#!/bin/bash
# Cree le paquet d'essai pour une machine virtuelle Windows 10 ou 11 : driver a installer a la main, essai automatique, disques virtuels, guide.
# Drivers signes avec un certificat d'essai jetable, dont la cle n'est pas gardee. Usage : tests/vm/paquet.sh archive.zip
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); V=$R/build/vm; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; rm -rf "$V"; mkdir -p "$V"
openssl req -x509 -newkey rsa:2048 -nodes -days 365 -subj "/CN=FATX for Windows essai" -addext extendedKeyUsage=codeSigning -addext keyUsage=digitalSignature -keyout "$T/cle.pem" -out "$T/cert.pem" 2>/dev/null
export CERT=$T/cert.pem CLE=$T/cle.pem
bash "$R/tests/sandbox/paquet.sh" "$T/essai.zip" >/dev/null
mkdir "$V/driver"; (cd "$R/build/essai/programmes"; cp fatxfsd.sys fatxvol.sys ufatx.dll fatxctl.exe optimisation.xml alerte.xml reprise.xml fatx.reg volformat.reg LICENSE*.txt "$V/driver/"); cp -r "$R/build/essai/programmes" "$V/programmes"; rm -f "$V/programmes/"{suivi,manuel,fenetres,disque,fve,reparation,chiffre,arrachage,objets,bitlocker,dechiffrer,chkdsk,reformatage,taille,ecran-bleu,refus,redimensionner}.ps1 "$V/programmes/"{refus.sys,README.md}
mkdir "$V/disques"; python3 -I "$R/tests/vm/vhd.py" "$V/programmes/images/disque.img" "$V/disques/xbox.vhd"; python3 -I "$R/tests/vm/vhd.py" "$V/programmes/images/xtaf.img" "$V/disques/xbox360.vhd"
# VMware : qemu-img (paquet qemu-utils), un seul fichier par disque, controleur SCSI
mkdir "$V/disques-vmware"; for d in disque:xbox xtaf:xbox360; do qemu-img convert -f raw -O vmdk -o subformat=monolithicSparse,adapter_type=lsilogic "$V/programmes/images/${d%:*}.img" "$V/disques-vmware/${d#*:}.vmdk"; done
sed 's/$/\r/' "$R/tests/vm/LISEZMOI.txt" > "$V/LISEZMOI.txt"; for f in "$R"/tests/vm/*.cmd; do sed 's/$/\r/' "$f" > "$V/$(basename "$f")"; done
A=$(realpath -m "$1"); rm -f "$A"; cd "$V"; python3 -I -c 'import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    for d, _, fs in os.walk("."):
        for f in sorted(fs): z.write(os.path.join(d, f))' "$A"
ls -l "$A"; sha256sum "$A"
