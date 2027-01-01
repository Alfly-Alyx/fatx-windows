#!/bin/bash
# Lie le driver deja compile (OUT, driver/build.sh) avec les refus de memoire : $OUT/refusmem/fatxfsd.sys. Essais seulement.
D=$(cd "$(dirname "$0")/../.." && pwd); OUT=${OUT:-$D/build/driver}; V=10.0.28000.0; WDK=${WDK:-/tmp/wdk/microsoft.windows.wdk.x64/c}; SDK=${SDK:-/tmp/wdk/microsoft.windows.sdk.cpp/c}
K=$WDK/Include/$V; L=$WDK/Lib/$V/km/x64; mkdir -p "$OUT/refusmem"
${CC:-clang-cl-20} --target=x86_64-pc-windows-msvc /nologo /kernel /GS- /O1 /Zl /D_AMD64_ /DAMD64 /D_WIN64 /DNTDDI_VERSION=0x0A000006 /D_WIN32_WINNT=0x0A00 /DPOOL_NX_OPTIN=1 \
 -Xclang -ivfsoverlay -Xclang "$OUT/ov.json" -imsvc "$K/km/crt" -imsvc "$K/km" -imsvc "$SDK/Include/$V/shared" -Wno-everything -Werror=implicit-function-declaration /c "$D/tests/refusmem/refusmem.c" "/Fo$OUT/refusmem/refusmem.obj" || exit 1
O=(); for f in "$D"/driver/fsd/*.c "$D/driver/journal/fatxlog.c" "$D/core/fatx_geom.c" "$D/core/fatx_journal.c"; do O+=("$OUT/$(basename "$f" .c).obj"); done
${LD:-lld-link-20} /nologo /driver /tsaware:no /subsystem:native,10.0 /entry:EntreeRefus /nodefaultlib /opt:ref /out:"$OUT/refusmem/fatxfsd.sys" "$OUT/fatxfsd.sys.res" "$OUT/refusmem/refusmem.obj" "${O[@]}" "$L/ntoskrnl.lib" "$L/hal.lib" "$L/bufferoverflowfastfailk.lib" || exit 1
