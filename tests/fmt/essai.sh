#!/bin/bash
# Compiler : x86_64-w64-mingw32-gcc -O2 -municode -static -o build/essai_fmt.exe tests/fmt/essai.c driver/fmt/ufatx.c core/*.c
# Essais de ufatx.dll sous Wine. Usage : essai.sh lanceur_wine dossier_de_travail
R=$(cd "$(dirname "$0")/../.." && pwd); W=$1; cd "$2" || exit 2; X="$W $R/build/essai_fmt.exe"; T=$R/fatxtool; ko=0
t() { if [ "$2" == "$3" ]; then echo "ok    $1"; else echo "ECHEC $1 : obtenu « $2 », attendu « $3 »"; ko=1; fi; }
P=Z:$(pwd | tr / '\\')\\f.img
im() { truncate -s 0 f.img; truncate -s "$1" f.img; printf 'NTFS    ' | dd of=f.img bs=1 seek=3 conv=notrunc 2>/dev/null; }
for s in 512 4096; do for k in FATX XTAF; do for b in 0 4096 65536; do for o in 0 1; do
  im 20M; t "$k $s $b options $o" "$($X format $k "$P" $s $b $o | tr -d '\r')" "0 100"
  head -c 70000 /dev/urandom > q; $T -s $s f.img put q /a.bin; $T -s $s f.img get /a.bin q2; cmp q q2 || ko=1
  t "  verification" "$($T -s $s f.img check)" "1 fichiers, 0 dossiers, 0 problemes graves, 0 benins, 0 corrections"
  t "  lecture par le driver" "$("$W" "$R/build/nt/lire.exe" f.img $s | tr -d '\r' | grep -c 'a.bin')" 1
done; done; done; done
im 3M; t "trop petit" "$($X format FATX "$P" 512 0 1 | tr -d '\r')" "112 0"
im 20M; t "bloc de 5000" "$($X format FATX "$P" 512 5000 1 | tr -d '\r')" "87 0"
t "systeme inconnu" "$($X format NTFS "$P" 512 0 1 | tr -d '\r')" "87 0"
t "bloc de 2048 et secteurs de 4096" "$($X format FATX "$P" 4096 2048 1 | tr -d '\r')" "87 0"
im 40M; t "annulation" "$($X format FATX "$P" 512 0 0 50 | tr -d '\r' | cut -d' ' -f1)" 1223
t "  aucune signature apres annulation" "$(head -c 512 f.img | tr -d '\0' | wc -c)" 0
for z in 300G:32768 600G:65536 1900G:65536; do im ${z%:*}; $X format FATX "$P" 512 0 1 | tr -d '\r' | grep -q '^0 100' || ko=1; t "$z" "$($T f.img info | grep -o 'clusters de [0-9]*')" "clusters de ${z#*:}"; done
im 3000G; t "plus de 2 To" "$($X format FATX "$P" 512 0 1 | tr -d '\r')" "50 0"
im 20M; $X format FATX "$P" 512 0 1 >/dev/null; t "en-tete ecrit en dernier, entre deux vidages" "$(tail -3 f.img.log | tr -d '\r' | tr '\n' ' ')" "F 0 4096 F "
$X formatex - "$P" 512; t "FormatEx" "$($T f.img info | grep -c Xbox)" 1
# chkdsk
$T f.img put q /a.bin; $T f.img mkdir /d; $T f.img put q /d/b.bin
for f in 0 1; do $X chkdsk "$P" 512 $f > c.txt; t "chkdsk volume sain, correction $f" $? 0; done; cat c.txt
$T f.img info | grep -o 'table [0-9]*'; printf '\x01\x02' | dd of=f.img bs=1 seek=$((4096+2*4)) conv=notrunc 2>/dev/null      # chaine de a.bin
$X chkdsk "$P" 512 0 > c.txt; t "chkdsk volume abime, lecture seule" "$? $(grep -a -c 'statut 3 rendu 1 erreur 0' c.txt)" "3 1"; cat c.txt
$X chkdsk "$P" 512 1 > c.txt; t "chkdsk volume abime, correction" $? 1; cat c.txt
$X chkdsk "$P" 512 1 > c.txt; r=$?; $X chkdsk "$P" 512 0 > c.txt; t "chkdsk apres correction" $? 0
$T f.img get /d/b.bin q2; cmp q q2 && echo "ok    fichier voisin intact" || ko=1
# ChkdskEx sur un volume qui n'est pas le notre : une erreur, et ni verrou, ni demontage, ni ecriture, meme avec la correction
etranger() {
  for s in 512 4096; do for f in 0 1; do a=$(sha256sum < f.img); $X chkdsk "$P" $s $f > c.txt
    t "chkdsk sur $1, secteurs de $s, correction $f" "$? $(grep -c 'pas un volume FATX\|Controle impossible\|not a FATX volume\|Cannot check' c.txt) $(grep -a -o 'statut.*' c.txt | tr -d '\r') journal:$(cat f.img.log)" "3 1 statut 3 rendu 0 erreur 1005 journal:"
    t "  volume identique" "$(sha256sum < f.img)" "$a"; done; done; }
vierge() { truncate -s 0 f.img; truncate -s 40M f.img; }
if command -v mkfs.ntfs >/dev/null; then vierge; mkfs.ntfs -q -F f.img >/dev/null 2>&1; etranger "NTFS"; else im 40M; etranger "NTFS (signature seule)"; fi
if command -v mkfs.fat >/dev/null; then truncate -s 0 f.img; truncate -s 300M f.img; mkfs.fat -F 32 f.img >/dev/null; etranger "FAT32"; vierge; mkfs.fat f.img >/dev/null; etranger "FAT16"; else echo "sans objet : mkfs.fat absent"; fi
vierge; etranger "un volume RAW (zeros)"; head -c 40M /dev/urandom > f.img; etranger "un volume RAW (hasard)"
for k in fatx xtaf; do
  vierge; $T f.img format $k 32 >/dev/null; $T f.img put q /a.bin; cp f.img bon.img
  head -c 4096 /dev/zero | dd of=f.img conv=notrunc 2>/dev/null; etranger "$k, en-tete efface"
  cp bon.img f.img; printf 'FATY' | dd of=f.img conv=notrunc 2>/dev/null; etranger "$k, signature abimee"
  cp bon.img f.img; printf '\x07\x07\x07\x07' | dd of=f.img bs=1 seek=8 conv=notrunc 2>/dev/null; etranger "$k, taille de cluster absurde"
done
# le numero de serie survit au formatage
vierge; $X format FATX "$P" 512 0 1 >/dev/null; a=$(od -An -tx1 -j4 -N4 f.img); $X format FATX "$P" 512 0 1 >/dev/null; t "numero de serie garde au formatage" "$(od -An -tx1 -j4 -N4 f.img)" "$a"
exit $ko
