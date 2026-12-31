# lignes : nom taille secteur type spc graine ops coupures [usb], en parallele ; la premiere lettre du nom choisit le mode : voir ecrire.c
F=/home/user/fatx/fatxtool; C=/home/user/fatx/build/coupure; W=/home/user/fatx/build/ntw/ecrire.exe
one() { mkdir -p /tmp/jt/$1; cd /tmp/jt/$1; truncate -s 0 i.img; truncate -s $2 i.img; $F -s $3 i.img format $4 $5 >/dev/null
 { echo "== $*"; TMO=${TW:-60} bash /tmp/w.sh $W i.img $3 $6 $7 $1 $9 2>&1 | head -c 700; [ -s $1.txt ] && for r in 0 1 2 3; do { x=$(REPRISE=$r timeout ${TC:-60} $C i.img $3 $1 $8 $(( $6 + r )) 2>&1 | tail -${L:-5} 2>&1); echo "- reprise $r"; echo "$x"; } & done; wait; } > /tmp/jt/$1.res 2>&1; }
while read -r l; do one $l & done; wait; cat /tmp/jt/*.res
