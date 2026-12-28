# Seulement les peripheriques que les demontages laissent dans le noyau, compares a NTFS. Usage : objets.ps1 fatx-for-windows-setup.exe
& "$PSScriptRoot\chiffre.ps1" $args[0] objets; exit $LASTEXITCODE
