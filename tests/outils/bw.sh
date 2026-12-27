cd /home/user/openfatx; DEFS=/DFATX_READ_ONLY=0 OUT=$PWD/build/ntw tests/nt/build.sh "$@" 2>&1 | grep -i "error\|undefined" | head
