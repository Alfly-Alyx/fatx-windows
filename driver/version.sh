#!/bin/bash
# Ecrit la ressource de version (onglet Details des proprietes du fichier). Usage : version.sh fichier description sortie.rc
V=${VERSION:-0.1}; N=${V//./,},0,0; P=2; case $1 in *.sys) T=3; S=7;; *.dll) T=2; S=0;; *) T=1; S=0;; esac
cat > "$3" <<R
1 VERSIONINFO FILEVERSION $N PRODUCTVERSION $N FILEFLAGSMASK 0x3F FILEFLAGS $P FILEOS 0x40004 FILETYPE $T FILESUBTYPE $S
BEGIN
  BLOCK "StringFileInfo" BEGIN BLOCK "040904B0" BEGIN
    VALUE "FileDescription", "$2"
    VALUE "FileVersion", "$V"
    VALUE "InternalName", "$1"
    VALUE "OriginalFilename", "$1"
    VALUE "ProductName", "FATX for Windows"
    VALUE "ProductVersion", "$V"
  END END
  BLOCK "VarFileInfo" BEGIN VALUE "Translation", 0x409, 1200 END
END
R
