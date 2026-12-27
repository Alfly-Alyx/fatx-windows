cd /tmp/img; F=/home/user/openfatx/fatxtool; S=${1:-512}; D=${2:-disk.img}; truncate -s 0 $D; truncate -s 200M $D
python3 -I - $D <<'P'
import struct,sys
e=[(b"DRIVE C",2048,65536),(b"DRIVE E",2048+65536,131072),(b"DRIVE F",2048+65536+131072,102400)]
open(sys.argv[1],"r+b").write(b"****PARTINFO****"+bytes(32)+b"".join(struct.pack("<16sIIII",n.ljust(16),0x80000000,a,l,0) for n,a,l in e))
P
i=0; for r in "2048 65536" "67584 131072" "198656 102400"; do set -- $r; i=$((i+1)); head -c $((i*150001)) /dev/urandom > q$i; $F -s $S -o $(($1*512)) -l $(($2*512)) $D format fatx $((16384/S)); $F -s $S -o $(($1*512)) -l $(($2*512)) $D put q$i /default.xbe; python3 -c "import zlib;print('%08x'%zlib.crc32(open('q$i','rb').read()))"; done; $F -s $S $D parts
