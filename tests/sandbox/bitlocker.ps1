# Volume FATX dans un volume BitLocker deverrouille. BitLocker y garde trois zones de 64 Kio et le debut deplace du volume :
# elles se lisent a zero et refusent d'etre ecrites. Le formatage les reserve, un volume qui ne les reserve pas est monte en
# lecture seule. Volume rempli, verrouille, deverrouille, relu. Machine jetable de GitHub seulement.
# Usage : bitlocker.ps1 fatx-for-windows-setup.exe
param($Fatx)
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 12; $clair = [guid]::NewGuid().ToString('N'); $passe = ConvertTo-SecureString $clair -AsPlainText -Force; $ou = 176
# disque neuf, partition chiffree et deverrouillee ; $zones : ce que BitLocker ecrit en clair au debut de la partition
function Chiffrer($mo, $prepare = 'fs=ntfs') {
    $script:vhd = "$W\b$mo$($prepare -replace '\W').vhdx"; "create vdisk file=$vhd maximum=$mo type=expandable", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', "format $prepare quick", 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
    try { $null = Enable-BitLocker -MountPoint $V -PasswordProtector -Password $passe -UsedSpaceOnly -EncryptionMethod XtsAes128 -ErrorAction Stop -WarningAction SilentlyContinue } catch { Dire "Enable-BitLocker : $_" }
    for ($k = 0; $k -lt 120 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }
    $null = Chemin $vhd; $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $script:zones = @(176, 184, 192 | ForEach-Object { [BitConverter]::ToInt64($s, $_) })
    $s = [D]::Lire($brut, $debut + $zones[0], 4096); $script:zones += [BitConverter]::ToInt64($s, 56); $b = Get-BitLockerVolume $V; Test "$mo Mo, chiffre" ($b.VolumeStatus -eq 'FullyEncrypted' -and [Text.Encoding]::ASCII.GetString($s, 0, 8) -eq '-FVE-FS-') "$($b.VolumeStatus), zones $($zones -join ', ')"
}
# BitLocker To Go : le premier secteur est celui d'un petit volume FAT32 lisible, les places sont a 440, et le debut deplace du
# volume fait plusieurs Mio. C'est le format des cles USB. Rend faux si ce Windows refuse d'en creer un (Server 2025).
function ToGo($mo, $prepare = 'fs=exfat') {
    $script:vhd = "$W\togo$mo$($prepare -replace '\W').vhdx"; "create vdisk file=$vhd maximum=$mo type=expandable", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', "format $prepare quick", 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
    $w = Get-CimInstance -Namespace root\cimv2\Security\MicrosoftVolumeEncryption Win32_EncryptableVolume | Where-Object DriveLetter -eq $V; $e = (Invoke-CimMethod -InputObject $w -MethodName PrepareVolume -Arguments @{ DiscoveryVolumeType = 'FAT32'; ForceEncryptionType = [uint32]0 }).ReturnValue
    if ($e) { Dire ('BitLocker To Go : ce Windows refuse d en creer un, erreur {0:x}' -f $e); return $false }
    $null = Invoke-CimMethod -InputObject $w -MethodName ProtectKeyWithPassphrase -Arguments @{ FriendlyName = 'x'; PassPhrase = $clair }; $null = Invoke-CimMethod -InputObject $w -MethodName Encrypt -Arguments @{ EncryptionMethod = [uint32]6; EncryptionFlags = [uint32]1 }
    for ($k = 0; $k -lt 120 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }
    $null = Chemin $vhd; $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $script:ou = 440; $script:zones = @(440, 448, 456 | ForEach-Object { [BitConverter]::ToInt64($s, $_) }); $n = [Text.Encoding]::ASCII.GetString($s, 3, 8)
    $s = [D]::Lire($brut, $debut + $zones[0], 4096); $script:zones += [BitConverter]::ToInt64($s, 56); $script:long = 512 * [BitConverter]::ToInt32($s, 28); $b = Get-BitLockerVolume $V
    Test "To Go, chiffre" ($b.VolumeStatus -eq 'FullyEncrypted' -and $n -eq 'MSWIN4.1' -and [Text.Encoding]::ASCII.GetString($s, 0, 8) -eq '-FVE-FS-' -and $long -gt 1MB) "$($b.VolumeStatus), $n, zones $($zones -join ', '), debut deplace de $long octets"; $true
}
function Verrouiller($nom) {
    $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; $a = (Get-BitLockerVolume $V).LockStatus; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue
    for ($k = 0; $k -lt 40 -and (Format) -ne 'FATX'; $k++) { Start-Sleep -Milliseconds 250 }; Test "$nom, verrouille puis deverrouille" ($a -eq 'Locked' -and (Format) -eq 'FATX') "$a, $((Get-BitLockerVolume $V).LockStatus), $(Format)"
}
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
# remplit le volume ; un fichier compte seulement si tous les appels de Windows ont reussi. Un sur deux n'est jamais vide.
function Remplir($nom, $taille, $limite = 1e12) {
    $n = 0; $total = 0; $refus = @{}; $debut = Get-Date
    foreach ($t in $taille, 65536, 4096) { for ($r = 0; $r -lt 3 -and $total -lt $limite; ) {
            $x = "p$n.bin"; $n++; $o = Octets $t; try { $h = [D]::Creer("$V\$x", $false) } catch { $r++; continue }
            $e = [D]::Ajouter($h, $o); if (-not $e -and $n % 2) { $e = [D]::Vider($h) }; $c = [D]::Fermer($h); if (-not $e) { $e = $c }
            if ($e) { $refus["$e"]++; if ($e -eq 112) { $r++ }; [IO.File]::Delete("$V\$x") } else { $script:attendu[$x] = Sha $o; $total += $t } } }
    Dire "$nom : $($attendu.Count) fichiers, $total octets annonces ecrits, $((New-Object IO.DriveInfo $V).AvailableFreeSpace) libres, erreurs $(@($refus.Keys | ForEach-Object { "$_ x$($refus[$_])" }) -join ', '), $([int]((Get-Date) - $debut).TotalSeconds) s"
    Test "$nom, aucun refus" (@($refus.Keys | Where-Object { $_ -ne '112' }).Count -eq 0)
}
# les places que BitLocker donne maintenant : elles ne doivent pas avoir change, ni ses copies avoir ete remplacees
function Places($nom) {
    $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $m = @(0, 8, 16 | ForEach-Object { [BitConverter]::ToInt64($s, $ou + $_) }); $ok = 0
    foreach ($a in $m) { $c = [D]::Lire($brut, $debut + $a, 4096); if ([Text.Encoding]::ASCII.GetString($c, 0, 8) -eq '-FVE-FS-') { $ok++; $d = [BitConverter]::ToInt64($c, 56) } }; $m += $d
    Test "$nom, zones de BitLocker en place" ($ok -eq 3 -and "$m" -eq "$zones") "$ok copies, $($m -join ', ')"
    Dire "  $(@(Get-ChildItem "$V\System Volume Information" -Force -Recurse -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name) $($_.Length)" }) -join ', ')"
}
# 24615 et 24655 : BitLocker cherche ses fichiers « System Volume Information\FVE2.{identifiant} » et essaie de les creer. Ces noms ont
# 43 ou 45 caracteres, FATX s'arrete a 42 : la creation est refusee (c0000033) et ses zones restent ou elles sont, ce que Places verifie.
# 24611 (aucune copie ecrite) et tout autre evenement restent un echec.
function Messages($nom, $t) {
    Start-Sleep 2; $e = Journal $t; $n = @($e | Where-Object { ($_ -replace ' x.*') -notin $connus -and $_ -notmatch ' (24615|24655) x' }); if ($e) { Dire "  evenements : $($e -join ' ; ')" }
    Test "$nom, aucun evenement inattendu" ($n.Count -eq 0) ($n -join ' ; '); Test "$nom, volume sain" (Sain $V) "$(fsutil dirty query $V)"; Places $nom
}
function Journal($t) {
    @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $t } -ErrorAction SilentlyContinue | Where-Object { $_.ProviderName -match 'popup' -or ($_.Level -in 1, 2, 3 -and $_.ProviderName -match 'ntfs|fatx|^disk$|fve|bitlocker') } | Group-Object { "$($_.ProviderName) $($_.Id)" } | ForEach-Object { "$($_.Name) x$($_.Count) : $($_.Group[0].Message -replace '\s+', ' ')" })
}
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
