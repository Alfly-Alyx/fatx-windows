# Un volume FATX reformate dans un autre format par la commande format de Windows, puis de nouveau en FATX, juste apres des
# ecritures. Des fichiers restes ouverts, ou projetes en memoire, ne sont fermes qu'une fois l'autre systeme monte : leur
# fermeture doit revenir a notre driver, pas a NTFS ou FAT. Machine jetable de GitHub seulement.
# Usage : reformatage.ps1 fatx-for-windows-setup.exe
param($Fatx)
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 14
function Remplir($nom) { 1..6 | ForEach-Object { Deposer "f$_.bin" (100000 + $alea.Next(900000)) }; $null = New-Item -ItemType Directory "$V\d"; 1..20 | ForEach-Object { Deposer "d\p$_.bin" $alea.Next(20000) }; Comparer $nom }
function Windows($nom, $fs) {
    $o = (cmd /c "format $V /FS:$fs /Q /Y /X /V:essai 2>&1" | Where-Object { $_.Trim() }) -join ' | '; $c = $LASTEXITCODE; $script:attendu = @{}
    Test "$nom, reformate en $fs" ($c -eq 0 -and (Format) -eq $fs) "code $c, $(Format)$(if ($c) { ", $o" })"
}
# ouvert : 0 rien, 1 un fichier ouvert et ecrit, 2 un fichier projete en memoire et modifie
function Ouvrir([int]$ouvert) {
    if (-not $ouvert) { return @() }; $s = [IO.File]::Open("$V\ouvert.bin", 'Create', 'ReadWrite', 'ReadWrite'); $s.Write((Octets 300000), 0, 300000); if ($ouvert -eq 1) { return @($s) }
    $s.Flush(); $m = [IO.MemoryMappedFiles.MemoryMappedFile]::CreateFromFile($s, [NullString]::Value, 0, 'ReadWrite', $null, 'None', $true); $w = $m.CreateViewAccessor(); $w.Write(1000, [byte]7); @($w, $m, $s)
}
function Fermer($l) { foreach ($x in $l) { try { $x.Dispose() } catch { } } }

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0)
$vhd = "$W\reformate.vhd"; "create vdisk file=$vhd maximum=300 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; Test 'disque neuf' ((Format) -eq 'NTFS') (Format)
$passe = 0
foreach ($tour in 1..4) { foreach ($ouvert in 0, 1, 2) { foreach ($fs in 'NTFS', 'FAT32', 'exFAT') {
    $passe++; $systeme = ('FATX', 'XTAF')[$passe % 2]; $nom = "$passe, $systeme vers $fs, $(('rien d ouvert', 'fichier ouvert', 'fichier projete')[$ouvert])"; Dire "== $nom"
    Formater $nom $systeme; Remplir "$nom, $systeme"; $l = @(Ouvrir $ouvert); Test "$nom, fichiers gardes ouverts" ($l.Count -eq (0, 1, 3)[$ouvert]) "$($l.Count)"; Windows $nom $fs
    if ($ouvert) { $e = try { $l[-1].Position = 0; $null = $l[-1].ReadByte(); $l[-1].Flush($true); 'accepte' } catch { "$($_.Exception.InnerException.Message)" }; Test "$nom, ancien fichier encore ouvert et coupe" ($e -ne 'accepte') $e }
    1..5 | ForEach-Object { Deposer "n$_.bin" 200000 }; Fermer $l; [GC]::Collect(); [GC]::WaitForPendingFinalizers(); Deposer 'apres.bin' 200000; Start-Sleep 1; Comparer "$nom, $fs"
} } }
# le verificateur et le cache finissent leur travail plus tard
Start-Sleep 20; Formater 'fin' 'FATX'; Remplir 'fin'; Verifier 'fin'; Disque detach $vhd; Start-Sleep 5
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
