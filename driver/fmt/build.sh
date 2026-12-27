#!/bin/bash
# Compile ufatx.dll depuis Linux (mingw-w64). Usage : driver/fmt/build.sh [dossier de sortie]
D=$(cd "$(dirname "$0")" && pwd); O=${1:-$D/../../build/driver}; mkdir -p "$O"
x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -Wno-cast-function-type -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -shared -static -s -o "$O/ufatx.dll" \
  "$D/ufatx.c" "$D/volread.c" "$D/volume.c" "$D"/../../core/fatx.c "$D"/../../core/fatx_geom.c "$D"/../../core/fatx_check.c "$D/ufatx.def" -lntdll && ls -l "$O/ufatx.dll"
