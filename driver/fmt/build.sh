#!/bin/bash
# Compile ufatx.dll depuis Linux (mingw-w64). Usage : driver/fmt/build.sh [dossier de sortie]
D=$(cd "$(dirname "$0")" && pwd); O=${1:-$D/../../build/driver}; mkdir -p "$O"
"$D/../version.sh" ufatx.dll "FATX for Windows formatting library" "$O/ufatx.rc" && x86_64-w64-mingw32-windres "$O/ufatx.rc" "$O/ufatx.res.o" || exit 1
(cd "$O" && x86_64-w64-mingw32-windmc -c "$D/messages.mc" && x86_64-w64-mingw32-windres messages.rc messages.res.o) || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -Wno-cast-function-type -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -shared -static -s -o "$O/ufatx.dll" \
  "$D/ufatx.c" "$D/volread.c" "$D/volume.c" "$D"/../../core/fatx.c "$D"/../../core/fatx_geom.c "$D"/../../core/fatx_check.c "$D"/../../core/fatx_journal.c "$D"/../../core/fatx_mask.c "$D/ufatx.def" "$O/ufatx.res.o" "$O/messages.res.o" -lntdll && ls -l "$O/ufatx.dll"
