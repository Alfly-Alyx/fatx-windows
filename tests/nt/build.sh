#!/bin/bash
# Compile le driver avec le faux noyau : un .exe par programme de test, dans build/nt.
# GARDE=1 : memoire surveillee comme par le verificateur de Windows (voir palloc dans fakent.c).
# Usage : [DEFS="/DFATX_READ_ONLY=0"] tests/nt/build.sh [fichiers du driver a recompiler]
T=$(cd "$(dirname "$0")" && pwd); R=$(dirname "$(dirname "$T")")
export OUT=${OUT:-$R/build/nt} DEFS="/DDBG=1 /DFASTFATDBG=1 $DEFS" OPT=${OPT:-/O1}
mkdir -p "$OUT"
"$R/driver/build.sh" "$@" || exit 1
V=10.0.28000.0; WDK=${WDK:-/tmp/wdk/microsoft.windows.wdk.x64/c}; SDK=${SDK:-/tmp/wdk/microsoft.windows.sdk.cpp/c}
K=$WDK/Include/$V; S=$SDK/Include/$V
CF="${GARDE:+/DGARDE} --target=x86_64-pc-windows-msvc /nologo /kernel /GS- /O1 -Xclang -fasync-exceptions /Zl /Z7 /D_AMD64_ /DAMD64 /D_WIN64 /DUNICODE /D_UNICODE /DNTDDI_VERSION=0x0A000006 /D_WIN32_WINNT=0x0A00 /DDBG=1 \
 /D_NTSYSTEM_ /D_NTOSKRNL_ /D_NTHAL_ -Xclang -ivfsoverlay -Xclang $OUT/ov.json -imsvc $K/km/crt -imsvc $K/km -imsvc $S/shared -Wno-everything -Werror=implicit-function-declaration -Werror=return-type -Werror=uninitialized"
for f in "$T"/*.c; do n=$(basename "$f" .c); clang-cl-20 $CF /c "$f" "/Fo$OUT/t_$n.obj" || exit 1; done
# fatxvol dans le meme programme : son DriverEntry change de nom
for f in "$R/driver/vol/fatxvol.c" "$R/core/fatx_parts.c"; do clang-cl-20 $CF -U_NTSYSTEM_ -U_NTOSKRNL_ /DDriverEntry=VolDriverEntry /c "$f" "/Fo$OUT/w_$(basename "$f" .c).obj" || exit 1; done
for f in fatx fatx_check fatx_resize; do clang-cl-20 $CF -U_NTSYSTEM_ -U_NTOSKRNL_ /c "$R/core/$f.c" "/Fo$OUT/w_$f.obj" || exit 1; done   # verificateur, pour arrache.c
for d in user ntdll; do lld-link-20 /lib /nologo /machine:x64 /def:"$T/$d.def" /out:"$OUT/$d.lib" || exit 1; done
OBJ=("$OUT/w_fatxvol.obj" "$OUT/w_fatx_parts.obj" "$OUT/w_fatx.obj" "$OUT/w_fatx_check.obj"); for f in "$R"/driver/fsd/*.c "$R/driver/journal/fatxlog.c" "$R/core/fatx_geom.c" "$R/core/fatx_journal.c" "$R/core/fatx_mask.c"; do OBJ+=("$OUT/$(basename "$f" .c).obj"); done
for f in "$T"/*.c; do n=$(basename "$f" .c); [ "$n" = fakent ] && continue; X=(); [ "$n" = agrandir ] && X=("$OUT/w_fatx_resize.obj")
  lld-link-20 /nologo /subsystem:console /entry:start /nodefaultlib /debug /stack:8000000 /out:"$OUT/$n.exe" "$OUT/t_$n.obj" "$OUT/t_fakent.obj" "${X[@]}" "${OBJ[@]}" "$OUT/user.lib" "$OUT/ntdll.lib" 2>&1 | grep -v "locally defined\|LNK4217\|^>>>.*obj$" ; done
ls -l "$OUT"/*.exe
