# Seulement les disques debranches pendant l'usage, avec et sans VeraCrypt, compares a NTFS. Usage : arrachage.ps1 fatx-for-windows-setup.exe
& "$PSScriptRoot\chiffre.ps1" $args[0] arrachage; exit $LASTEXITCODE
