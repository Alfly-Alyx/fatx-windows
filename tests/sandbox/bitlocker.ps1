# Volume FATX dans un volume BitLocker deverrouille. BitLocker y garde trois zones de 64 Kio et le debut deplace du volume :
# elles se lisent a zero et refusent d'etre ecrites. Le formatage les reserve, un volume qui ne les reserve pas est monte en
# lecture seule. Volume rempli, verrouille, deverrouille, relu. Machine jetable de GitHub seulement.
# Usage : bitlocker.ps1 fatx-for-windows-setup.exe
param($Fatx)
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"; . "$PSScriptRoot\fve.ps1"
$V = 'R:'; $alea = New-Object Random 12; $clair = [guid]::NewGuid().ToString('N'); $passe = ConvertTo-SecureString $clair -AsPlainText -Force; $ou = 176
# verrouille sans forcer, plusieurs fois, volume plein, juste apres des ecritures non videes et apres une lecture complete
function Cycles($nom) {
    foreach ($k in 1..5) {
        $x = @($attendu.Keys | Where-Object { $_ -match '^p\d' } | Select-Object -First 1)[0]; $n = (Get-Item "$V\$x").Length; $o = Octets $n; $h = [D]::Creer("$V\$x", $false); $e = [D]::Ajouter($h, $o); $c = [D]::Fermer($h); $script:attendu[$x] = Sha $o; $t = [Diagnostics.Stopwatch]::StartNew()
        $r = ''; try { $null = Lock-BitLocker $V -ErrorAction Stop } catch { $r = "$_" }; $a = (Get-BitLockerVolume $V).LockStatus; $ms = $t.ElapsedMilliseconds; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue
        for ($q = 0; $q -lt 40 -and (Format) -ne 'FATX'; $q++) { Start-Sleep -Milliseconds 250 }
        Test "$nom, cycle $k, verrouille sans forcer juste apres une ecriture" ("$a" -eq 'Locked' -and -not $r -and -not $e -and -not $c -and (Format) -eq 'FATX') "$a en $ms ms, $r, ecriture de $n octets $e $c, $((New-Object IO.DriveInfo $V).AvailableFreeSpace) libres, $(Format)"
        if ($k -in 1, 2, 5) { Comparer "$nom, cycle $k" }
    }
}
# places dans le volume des clusters marques defectueux ; table de 16 bits d'un volume de 256 Mo, 32 Kio
function Defectueux {
    $o = [D]::Lire("\\.\$V", 0, 1MB); $be = $o[0] -eq 0x58; $t = [BitConverter]::ToString($o).Replace('-', ''); $m = if ($be) { 'FFF7' } else { 'F7FF' }; $l = @(); $p = 4096 * 2
    while (($p = $t.IndexOf($m, $p, [StringComparison]::Ordinal)) -ge 0) { if ($p % 4) { $p++; continue }; if ($p / 2 -ge 4096 + 32768) { break }; $l += [int]($p / 2); $p += 4 }; , $l
}
# change la table pendant que le volume est demonte
function Marquer($places, $x, $y) { foreach ($g in $places | Group-Object { $_ - $_ % 512 }) { $d = [long]$g.Name; $b = [D]::Lire("\\.\$V", $d, 512); foreach ($p in $g.Group) { $b[$p - $d] = $x; $b[$p - $d + 1] = $y }; [D]::Modifier($V, $d, $b) } }
function Fichier($nom, $systeme, $taille, $limite = 1e12) {
    Dire "===== $nom, $systeme"; $t = Get-Date; Formater $nom $systeme; $d = Defectueux; Dire "  clusters defectueux dans la table : $($d.Count)"
    Remplir $nom $taille $limite; Verrouiller $nom; Comparer "$nom, rempli"; Cycles $nom; Verifier "$nom, rempli"; Messages $nom $t
}
# le volume, tel que l'aurait fait un autre programme : zones libres, puis occupees
function Ignorees($nom) {
    Dire "===== $nom, zones non reservees"; Formater $nom 'FATX'; Deposer 'garde.bin' 300000; $d = Defectueux; Test "$nom, zones reservees" ($d.Count -gt 0) "$($d.Count)"; if (-not $d.Count) { return }
    foreach ($cas in 'libres', 'occupees') {
        $t = Get-Date; if ($cas -eq 'libres') { Marquer $d 0 0 } else { Marquer $d 0xFF 0xFF }; Start-Sleep 1; Comparer "$nom, $cas"
        try { [IO.File]::WriteAllBytes("$V\refuse.bin", (Octets 1000)); $o = 'ecrit' } catch { $o = "$($_.Exception.InnerException.Message)" }; Test "$nom, $cas, lecture seule" ($o -like '*write*protected*') $o; Messages "$nom, $cas" $t
        $o = Ctl verifier $V; Dire "  verifier : $o"; if ($cas -eq 'occupees') { Controle "$nom, zones occupees" @('/F') 3 $true }; $o = Ctl reparer $V; Start-Sleep 1
        if ($cas -eq 'libres') { Test "$nom, zones reservees par la reparation" ((Defectueux).Count -eq $d.Count) $o; Deposer 'apres.bin' 100000; Comparer "$nom, repare" } else { Test "$nom, zones occupees : rien d'ecrit" ($script:code -ne 0 -and (Defectueux).Count -eq 0 -and $o -like '*format*') $o; Comparer "$nom, encore lisible" }
    }
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0)
# dans l'autre sens, Windows refuse : il ne chiffre que ses propres systemes de fichiers
$vhd = "$W\nu.vhdx"; "create vdisk file=$vhd maximum=256 type=expandable", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
Formater 'sans BitLocker' 'FATX'; try { $null = Enable-BitLocker -MountPoint $V -PasswordProtector -Password $passe -UsedSpaceOnly -EncryptionMethod XtsAes128 -ErrorAction Stop -WarningAction SilentlyContinue; $o = 'accepte' } catch { $o = "$_" }; Dire "Enable-BitLocker sur un volume FATX : $o, $((Get-BitLockerVolume $V -ErrorAction SilentlyContinue).VolumeStatus)"; Disque detach $vhd
$connus = @(); $t = Get-Date; Chiffrer 256
# ce que Windows note pour NTFS au meme endroit ; ne pas le reformater ici : la commande format de Windows retire BitLocker
foreach ($k in 1, 2) { [IO.File]::WriteAllBytes("$V\a.bin", (Octets 50000000)); $null = Lock-BitLocker $V -ForceDismount; $null = Unlock-BitLocker $V -Password $passe; Start-Sleep 2; $e = Journal $t; Dire "NTFS, $k : $((New-Object IO.DriveInfo $V).DriveFormat), $($e -join ' ; ')"; $connus += $e -replace ' x.*' }
Fichier '256 Mo' 'FATX' 1000000
# de la place, des fichiers en morceaux, puis l'optimisation : aucun deplacement vers les zones
function Optimiser($nom) {
    $t = Get-Date; foreach ($n in @($attendu.Keys | Where-Object { $_ -match '[147]\.bin$' })) { [IO.File]::Delete("$V\$n"); $attendu.Remove($n) }; Morceler
    foreach ($a in 'optimiser', 'defragmenter', 'trim') { Dire "  $a : $(Ctl $a $V)" }; Remplir "$nom, apres optimisation" 1000000; Verrouiller "$nom, optimise"; Comparer "$nom, optimise"; Verifier "$nom, optimise"; Messages "$nom, optimise" $t
}
Optimiser '256 Mo'
Fichier '256 Mo' 'XTAF' 1000000; Ignorees '256 Mo'; Chkdsk 'BitLocker' 'FATX'; Chkdsk 'BitLocker' 'XTAF'
# volume verrouille : aucun programme ne doit rien y ecrire
$n = (Get-Partition -DriveLetter $V[0]); $null = Lock-BitLocker $V -ForceDismount; $a = [D]::Empreinte($brut, $n.Offset, $n.Size - $n.Size % 1MB); $o = (chkdsk.exe $V /F 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) -join ' | '; Test 'verrouille, chkdsk /F' ($LASTEXITCODE -ne 0 -and $a -eq [D]::Empreinte($brut, $n.Offset, $n.Size - $n.Size % 1MB)) "code $LASTEXITCODE, $o"; Disque detach $vhd
if (ToGo 256) { Fichier 'To Go' 'FATX' 1000000; $n = (Defectueux).Count; Test 'To Go, clusters reserves' ($n -ge ($long + 3 * 65536) / 32768) "$n clusters"; Optimiser 'To Go'; Ignorees 'To Go' }; $script:ou = 176; Disque detach $vhd
# selon le systeme de fichiers chiffre au depart, les places ne sont pas des multiples de 4096 : l'essai prend le premier cas trouve
function Decalees { @($zones | Where-Object { $_ % 4096 }).Count }
$script:trouve = 0; foreach ($x in 'fs=fat32 unit=512', 'fs=fat32 unit=1024', 'fs=fat32', 'fs=exfat unit=512') { if ($trouve) { break }
    $script:ou = 176; if (ToGo 300 $x) { Dire "To Go, $x : $(Decalees) places decalees"; if (Decalees) { $trouve = 1; Fichier 'To Go decale' 'FATX' 1000000; Optimiser 'To Go decale'; Fichier 'To Go decale' 'XTAF' 1000000 } } else { Disque detach $vhd; break }; Disque detach $vhd }
$script:ou = 176; $script:trouve = 0; foreach ($x in 'fs=fat32 unit=512', 'fs=fat32 unit=1024', 'fs=fat32', 'fs=exfat unit=512') { if ($trouve) { break }
    Chiffrer 300 $x; Dire "ordinaire, $x : $(Decalees) places decalees"; if (Decalees) { $trouve = 1; Fichier '300 Mo decale' 'FATX' 1000000; Optimiser '300 Mo decale' }; Disque detach $vhd }
# ici le debut deplace du volume est loin des autres zones, vers 3 Go
Get-Content C:\Windows\Logs\FATX\fatxfsd.log -Tail 20000 -ErrorAction SilentlyContinue | Where-Object { $_ -match 'FVE' } | Select-Object -First 12 | ForEach-Object { Dire "  $_" }
Chiffrer 20000; Fichier '20 Go' 'FATX' 8000000 3.6e9; Disque detach $vhd
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
