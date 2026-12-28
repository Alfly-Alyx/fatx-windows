# La vraie commande chkdsk de Windows, avec l'uraw.dll de VolFormat et notre ufatx.dll : FATX et XTAF, sains et abimes, volumes de
# console, puis volumes d'un autre format, que notre DLL ne doit pas toucher. Machine jetable de GitHub seulement.
# Usage : chkdsk.ps1 fatx-for-windows-setup.exe
param($Fatx)
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 13
function Neuf($fs, $n = $fs) { $script:vhd = "$W\c-$n.vhd"; "create vdisk file=$vhd maximum=200 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', "format fs=$fs quick", 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; $script:attendu = @{} }

# un programme de Windows peut ouvrir un volume neuf quelques secondes : attendre de pouvoir le verrouiller
function Libre { $q = [Diagnostics.Stopwatch]::StartNew(); do { $e = [D]::Verrou($V); if ($e) { Start-Sleep -Milliseconds 500 } } while ($e -and $q.Elapsed.TotalSeconds -lt 60); Dire "  verrou obtenu : erreur $e, $($q.ElapsedMilliseconds) ms" }

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0); Test 'uraw.dll de VolFormat' (Test-Path C:\Windows\System32\uraw.dll) "$((Get-Item C:\Windows\System32\uraw.dll -ErrorAction SilentlyContinue).VersionInfo.FileVersion)"

Dire '===== autres formats'
foreach ($fs in 'ntfs', 'fat32', 'exfat') { Neuf $fs; 1..5 | ForEach-Object { Deposer "f$_.bin" 100000 }; Controle "$fs" @() 0 $false; Test "$fs, pas notre DLL" ($dit -notmatch 'FATX|XTAF') ''; Libre; Controle "$fs" @('/F') 0 $false; Comparer "$fs"; Disque detach $vhd }
# FAT32 et non NTFS : Windows retrouve un NTFS sans son debut, grace a la copie de la fin du volume
Neuf 'fat32' 'libre'; Test 'disque neuf' ((Format) -eq 'FAT32') (Format)
$o = Octets 1MB; [D]::Modifier($V, 0, $o); foreach ($x in @(), @('/F')) { Controle 'volume sans format connu' $x 3 $true; Test 'volume sans format connu, pas notre DLL' ($dit -notmatch 'FATX|XTAF') '' }
Chkdsk 'disque' 'FATX'; Chkdsk 'disque' 'XTAF'
# signature FATX, mais en-tete impossible : uraw.dll appelle notre DLL, qui doit refuser sans ecrire
Formater 'en-tete detruit' 'FATX'; $o = [D]::Lire("\\.\$V", 0, 512); $o[8] = 3; [D]::Modifier($V, 0, $o); foreach ($x in @(), @('/F')) { Controle 'en-tete FATX detruit' $x 3 $true }; Disque detach $vhd

Dire '===== disques de console'
foreach ($n in 'disque', 'xtaf') {
    Vhd "$B\images\$n.img" "$W\$n.vhd"; $deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name }); $l = @(Attacher "$W\$n.vhd" $(if ($n -eq 'disque') { 3 } else { 1 })); $attendu = @{}
    foreach ($V in $l) { $c = & "$f\fatxctl.exe" verifier $V 2>&1; $c = $LASTEXITCODE; Controle "$n, $V" @() $c $true; $null = fsutil dirty set $V; Test "$n, $V, marque" (-not (Sain $V)) ''; Controle "$n, $V, marque" @('/F') $(if ($c) { 1 } else { 0 }) $false; Test "$n, $V, sain ensuite" (Sain $V) '' }
    Disque detach "$W\$n.vhd"; $null = Attendre 0
}
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
