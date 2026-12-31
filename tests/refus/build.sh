#!/bin/bash
# Compile refus.sys, apres driver/build.sh dans le meme dossier OUT (il y a cree ov.json). Usage : OUT=... tests/refus/build.sh
T=$(cd "$(dirname "$0")" && pwd); V=10.0.28000.0; WDK=${WDK:-/tmp/wdk/microsoft.windows.wdk.x64/c}; SDK=${SDK:-/tmp/wdk/microsoft.windows.sdk.cpp/c}
K=$WDK/Include/$V; L=$WDK/Lib/$V/km/x64
clang-cl-20 --target=x86_64-pc-windows-msvc /nologo /kernel /GS- /O1 /Zl /D_AMD64_ /DAMD64 /D_WIN64 /DNTDDI_VERSION=0x0A000006 /D_WIN32_WINNT=0x0A00 /DPOOL_NX_OPTIN=1 -Xclang -ivfsoverlay -Xclang "$OUT/ov.json" \
  -imsvc "$K/km/crt" -imsvc "$K/km" -imsvc "$SDK/Include/$V/shared" -Wno-everything -Werror=implicit-function-declaration /c "$T/refus.c" "/Fo$OUT/refus.obj" || exit 1
lld-link-20 /nologo /driver /tsaware:no /subsystem:native,10.0 /entry:DriverEntry /nodefaultlib /out:"$OUT/refus.sys" "$OUT/refus.obj" "$L/ntoskrnl.lib" "$L/hal.lib" "$L/bufferoverflowfastfailk.lib"
