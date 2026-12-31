# Desactiver BitLocker sur un volume FATX plein : tous les fichiers doivent rester intacts, que le dechiffrement aille au bout
# d'une traite, ou qu'il soit coupe en retirant le disque puis repris. Machine jetable de GitHub seulement.
# Usage : dechiffrer.ps1 fatx-for-windows-setup.exe
param($Fatx)
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"; . "$PSScriptRoot\fve.ps1"

$V = 'R:'; $alea = New-Object Random 17; $clair = [guid]::NewGuid().ToString('N'); $passe = ConvertTo-SecureString $clair -AsPlainText -Force; $ou = 176; $connus = @(); $graine = 100
# de gros fichiers jusqu'au bout, puis de petits pour les derniers clusters
function Plein($nom) {
    $script:gros = @{}; while ($gros.Count -lt 100) { $x = "g$($gros.Count).bin"; $script:graine++; $e = [D]::Remplir("$V\$x", $graine, 60); if ($e) { [IO.File]::Delete("$V\$x"); Dire "  $($gros.Count) fichiers de 60 Mio, puis erreur $e"; break }; $script:gros[$x] = $graine }
    Remplir $nom 1000000; Test "$nom, plein" ((New-Object IO.DriveInfo $V).AvailableFreeSpace -lt 1MB) "$((New-Object IO.DriveInfo $V).AvailableFreeSpace) octets libres"
}
function Relire($nom) {
    $d = @($gros.Keys | ForEach-Object { try { $r = [D]::Relire("$V\$_", $gros[$_], 60) } catch { $r = "$($_.Exception.InnerException.Message)" }; if ($r) { "$_ : $r" } }); Test "$nom, gros fichiers" ($d.Count -eq 0) "$($gros.Count) fichiers, $($d.Count) differents $($d | Select-Object -First 4)"; Comparer $nom
}
# noms que BitLocker demande au driver, avec la reponse ; le journal doit etre au niveau 2
function Lignes { @(Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue).Count }
function Demandes($depuis) {
    $l = @(Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue | Select-Object -Skip $depuis); $n = @{}; $vu = 0
    foreach ($x in $l) { if ($vu -gt 60) { break }; if ($x -match '\] (\d+) debut .*(FVE|TEMP\{|System Volume)') { $n[$Matches[1]] = 1; $vu++; Dire "  $x" } elseif ($x -match '\] (\d+) fin' -and $n[$Matches[1]]) { $vu++; Dire "  $x"; $n.Remove($Matches[1]) } }
}
# etat, part encore chiffree, et ce que la partition montre sans BitLocker
function Etat {
    $w = Get-CimInstance -Namespace root\cimv2\Security\MicrosoftVolumeEncryption Win32_EncryptableVolume | Where-Object DriveLetter -eq $V; $c = Invoke-CimMethod -InputObject $w -MethodName GetConversionStatus
    $script:etat = [int]$c.ConversionStatus; $script:part = [int]$c.EncryptionPercentage; "etat $etat, $part % chiffre"
}
function Clair {
    $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $t = [Text.Encoding]::ASCII.GetString($s, 0, 11) -replace '[^\x20-\x7E]', '.'; $m = @(0, 8, 16 | ForEach-Object { [BitConverter]::ToInt64($s, $ou + $_) })
    $z = foreach ($a in $zones[0..2]) { [Text.Encoding]::ASCII.GetString([D]::Lire($brut, $debut + $a, 4096), 0, 8) -replace '[^\x20-\x7E]', '.' }; $script:signe = $t; "premier secteur [$t], places $($m -join ', '), aux anciennes places [$($z -join "] [")]"
}
function Attendre($quoi, $s) { $t = [Diagnostics.Stopwatch]::StartNew(); do { $null = Etat; if (& $quoi) { return $true }; Start-Sleep -Milliseconds 50 } while ($t.Elapsed.TotalSeconds -lt $s); $false }
function Rebrancher($nom) {
    "select vdisk file=$vhd", 'attach vdisk' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; Start-Sleep 2; $null = Chemin $vhd
    if (-not (Test-Path "$V\") -and (Get-Partition -DiskNumber ($brut -replace '\D') -PartitionNumber 1).DriveLetter -ne $V[0]) { Get-Partition -DiskNumber ($brut -replace '\D') -PartitionNumber 1 | Set-Partition -NewDriveLetter $V[0]; Start-Sleep 1 }
    if ((Get-BitLockerVolume $V).LockStatus -eq 'Locked') { Dire '  verrouille : mot de passe'; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue }
    for ($k = 0; $k -lt 60 -and (Format) -ne 'FATX'; $k++) { Start-Sleep -Milliseconds 250 }; Test "$nom, volume revenu" ((Format) -eq 'FATX') "$(Format), $(Etat)"
}
function Dechiffrer($nom, $systeme, [bool]$couper) {
    Dire "===== $nom, $systeme, $(if ($couper) { 'coupe puis repris' } else { 'd une traite' })"; $t = Get-Date; Formater $nom $systeme; Plein $nom; Relire "$nom, avant"; Dire "  $(Clair)"
    $c = [Diagnostics.Stopwatch]::StartNew(); $q = Lignes; $refus = ''; try { $null = Disable-BitLocker $V -ErrorAction Stop } catch { $refus = "$_" }; Dire "  Disable-BitLocker : $refus, $(Etat)"; Demandes $q
    if ($refus) {
        # BitLocker cree des fichiers FVE2.{...} dont le nom est trop long pour FATX : refus attendu, et rien ne doit avoir change
        $o = manage-bde -off $V 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1; Dire "  manage-bde -off : $o"; Test "$nom, refuse, toujours chiffre" ($refus -like '*0x8007007B*' -and $etat -eq 1 -and $part -eq 100) $refus
        $x = @($gros.Keys)[0]; $script:graine++; $e = [D]::Remplir("$V\$x", $graine, 60); $script:gros[$x] = $graine; Test "$nom, ecriture apres le refus" ($e -eq 0) "erreur $e"; Relire "$nom, apres le refus"; Places $nom
        Disque detach $vhd; Start-Sleep 1; Rebrancher "$nom, rebranche"; Relire "$nom, rebranche"; Verifier "$nom, rebranche"; Messages $nom $t; Disque detach $vhd; Start-Sleep 1; [IO.File]::Delete($vhd); return
    }
    if ($couper) {
        $o = Attendre { $etat -eq 0 -or ($etat -eq 3 -and $part -le 75) } 120; $a = Etat; Disque detach $vhd; Test "$nom, disque retire pendant le dechiffrement" ($o -and $a -notlike 'etat 0*') $a
        Rebrancher "$nom, apres le retrait"; Dire "  $(Clair)"; Relire "$nom, apres le retrait"; Dire "  $(Etat)"
        $o = manage-bde -resume $V 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1; Dire "  reprise : $o"
        $null = Attendre { $etat -eq 0 -or ($etat -eq 3 -and $part -le 40) } 120; $o = manage-bde -pause $V 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1; Dire "  pause : $o, $(Etat)"; Relire "$nom, en pause"
        # des ecritures pendant le dechiffrement
        $x = @($gros.Keys)[0]; $script:graine++; $e = [D]::Remplir("$V\$x", $graine, 60); $script:gros[$x] = $graine; Test "$nom, ecriture en pause" ($e -eq 0) "erreur $e"; $null = manage-bde -resume $V 2>&1
    }
    $n = 0; while ((Etat) -like 'etat [1-5]*' -and $c.Elapsed.TotalSeconds -lt 400) { $x = @($gros.Keys)[$n++ % $gros.Count]; $script:graine++; $e = [D]::Remplir("$V\$x", $graine, 60); $script:gros[$x] = $graine; Dire "  $x refait, $(Etat)"; if ($e) { Test "$nom, ecriture pendant le dechiffrement" $false "$x, erreur $e" } }
    Test "$nom, dechiffre" ($etat -eq 0) "$(Etat), en $([int]$c.Elapsed.TotalSeconds) s, $n fichiers refaits pendant ce temps"; Start-Sleep 2; Dire "  $(Clair)"; Relire "$nom, dechiffre"
    $e = Journal $t; if ($e) { Dire "  evenements : $($e -join ' ; ')" }; $e = @($e | Where-Object { $_ -notmatch ' (24615|24655|24611) x' }); Test "$nom, aucun evenement inattendu" ($couper -or $e.Count -eq 0) ($e -join ' ; '); Test "$nom, volume sain" (Sain $V) "$(fsutil dirty query $V)"
    Dire "  $(@(Get-ChildItem "$V\System Volume Information" -Force -Recurse -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name) $($_.Length)" }) -join ', ')"
    # une fois debranche puis rebranche, c'est un volume FATX ordinaire
    Disque detach $vhd; Start-Sleep 1; Rebrancher "$nom, rebranche"; Dire "  $(Clair)"; Test "$nom, plus chiffre sur le disque" ($signe.Substring(0, 4) -eq $systeme) $signe; Relire "$nom, rebranche"; Verifier "$nom, rebranche"
    $x = @($gros.Keys)[0]; [IO.File]::Delete("$V\$x"); $script:gros.Remove($x); Deposer 'apres.bin' 5000000; Comparer "$nom, on peut encore ecrire"; Verifier "$nom, a la fin"; Disque detach $vhd; Start-Sleep 1; [IO.File]::Delete($vhd)
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters'; $null = New-Item $k -Force; Set-ItemProperty $k Journal 2 -Type DWord
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0)
Chiffrer 1000 -Entier; Dechiffrer 'chiffre en entier' 'FATX' $true
Chiffrer 1000; Dechiffrer 'espace utilise seulement' 'XTAF' $true
if (ToGo 1000 -Entier) { Dechiffrer 'To Go, chiffre en entier' 'FATX' $true; if (ToGo 1000) { Dechiffrer 'To Go, espace utilise seulement' 'FATX' $false } } else { Disque detach $vhd }
Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue).Count }
function Demandes($depuis) {
    $l = @(Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue | Select-Object -Skip $depuis); $n = @{}; $vu = 0
    foreach ($x in $l) { if ($vu -gt 60) { break }; if ($x -match '\] (\d+) debut .*(FVE|TEMP\{|System Volume)') { $n[$Matches[1]] = 1; $vu++; Dire "  $x" } elseif ($x -match '\] (\d+) fin' -and $n[$Matches[1]]) { $vu++; Dire "  $x"; $n.Remove($Matches[1]) } }
}
# etat, part encore chiffree, et ce que la partition montre sans BitLocker
function Etat {
    $w = Get-CimInstance -Namespace root\cimv2\Security\MicrosoftVolumeEncryption Win32_EncryptableVolume | Where-Object DriveLetter -eq $V; $c = Invoke-CimMethod -InputObject $w -MethodName GetConversionStatus
    $script:etat = [int]$c.ConversionStatus; $script:part = [int]$c.EncryptionPercentage; "etat $etat, $part % chiffre"
}
function Clair {
    $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $t = [Text.Encoding]::ASCII.GetString($s, 0, 11) -replace '[^\x20-\x7E]', '.'; $m = @(0, 8, 16 | ForEach-Object { [BitConverter]::ToInt64($s, $ou + $_) })
    $z = foreach ($a in $zones[0..2]) { [Text.Encoding]::ASCII.GetString([D]::Lire($brut, $debut + $a, 4096), 0, 8) -replace '[^\x20-\x7E]', '.' }; $script:signe = $t; "premier secteur [$t], places $($m -join ', '), aux anciennes places [$($z -join "] [")]"
}
function Attendre($quoi, $s) { $t = [Diagnostics.Stopwatch]::StartNew(); do { $null = Etat; if (& $quoi) { return $true }; Start-Sleep -Milliseconds 50 } while ($t.Elapsed.TotalSeconds -lt $s); $false }
function Rebrancher($nom) {
    "select vdisk file=$vhd", 'attach vdisk' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; Start-Sleep 2; $null = Chemin $vhd
    if (-not (Test-Path "$V\") -and (Get-Partition -DiskNumber ($brut -replace '\D') -PartitionNumber 1).DriveLetter -ne $V[0]) { Get-Partition -DiskNumber ($brut -replace '\D') -PartitionNumber 1 | Set-Partition -NewDriveLetter $V[0]; Start-Sleep 1 }
    if ((Get-BitLockerVolume $V).LockStatus -eq 'Locked') { Dire '  verrouille : mot de passe'; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue }
    for ($k = 0; $k -lt 60 -and (Format) -ne 'FATX'; $k++) { Start-Sleep -Milliseconds 250 }; Test "$nom, volume revenu" ((Format) -eq 'FATX') "$(Format), $(Etat)"
}
function Dechiffrer($nom, $systeme, [bool]$couper) {
    Dire "===== $nom, $systeme, $(if ($couper) { 'coupe puis repris' } else { 'd une traite' })"; $t = Get-Date; Formater $nom $systeme; Plein $nom; Relire "$nom, avant"; Dire "  $(Clair)"
    $c = [Diagnostics.Stopwatch]::StartNew(); $q = Lignes; $refus = ''; try { $null = Disable-BitLocker $V -ErrorAction Stop } catch { $refus = "$_" }; Dire "  Disable-BitLocker : $refus, $(Etat)"; Demandes $q
    if ($refus) {
        # BitLocker cree des fichiers FVE2.{...} dont le nom est trop long pour FATX : refus attendu, et rien ne doit avoir change
        $o = manage-bde -off $V 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1; Dire "  manage-bde -off : $o"; Test "$nom, refuse, toujours chiffre" ($refus -like '*0x8007007B*' -and $etat -eq 1 -and $part -eq 100) $refus
        $x = @($gros.Keys)[0]; $script:graine++; $e = [D]::Remplir("$V\$x", $graine, 60); $script:gros[$x] = $graine; Test "$nom, ecriture apres le refus" ($e -eq 0) "erreur $e"; Relire "$nom, apres le refus"; Places $nom
        Disque detach $vhd; Start-Sleep 1; Rebrancher "$nom, rebranche"; Relire "$nom, rebranche"; Verifier "$nom, rebranche"; Messages $nom $t; Disque detach $vhd; Start-Sleep 1; [IO.File]::Delete($vhd); return
    }
    if ($couper) {
        $o = Attendre { $etat -eq 0 -or ($etat -eq 3 -and $part -le 75) } 120; $a = Etat; Disque detach $vhd; Test "$nom, disque retire pendant le dechiffrement" ($o -and $a -notlike 'etat 0*') $a
        Rebrancher "$nom, apres le retrait"; Dire "  $(Clair)"; Relire "$nom, apres le retrait"; Dire "  $(Etat)"
        $o = manage-bde -resume $V 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1; Dire "  reprise : $o"
        $null = Attendre { $etat -eq 0 -or ($etat -eq 3 -and $part -le 40) } 120; $o = manage-bde -pause $V 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1; Dire "  pause : $o, $(Etat)"; Relire "$nom, en pause"
        # des ecritures pendant le dechiffrement
        $x = @($gros.Keys)[0]; $script:graine++; $e = [D]::Remplir("$V\$x", $graine, 60); $script:gros[$x] = $graine; Test "$nom, ecriture en pause" ($e -eq 0) "erreur $e"; $null = manage-bde -resume $V 2>&1
    }
    $n = 0; while ((Etat) -like 'etat [1-5]*' -and $c.Elapsed.TotalSeconds -lt 400) { $x = @($gros.Keys)[$n++ % $gros.Count]; $script:graine++; $e = [D]::Remplir("$V\$x", $graine, 60); $script:gros[$x] = $graine; Dire "  $x refait, $(Etat)"; if ($e) { Test "$nom, ecriture pendant le dechiffrement" $false "$x, erreur $e" } }
    Test "$nom, dechiffre" ($etat -eq 0) "$(Etat), en $([int]$c.Elapsed.TotalSeconds) s, $n fichiers refaits pendant ce temps"; Start-Sleep 2; Dire "  $(Clair)"; Relire "$nom, dechiffre"
    $e = Journal $t; if ($e) { Dire "  evenements : $($e -join ' ; ')" }; $e = @($e | Where-Object { $_ -notmatch ' (24615|24655|24611) x' }); Test "$nom, aucun evenement inattendu" ($couper -or $e.Count -eq 0) ($e -join ' ; '); Test "$nom, volume sain" (Sain $V) "$(fsutil dirty query $V)"
    Dire "  $(@(Get-ChildItem "$V\System Volume Information" -Force -Recurse -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name) $($_.Length)" }) -join ', ')"
    # une fois debranche puis rebranche, c'est un volume FATX ordinaire
    Disque detach $vhd; Start-Sleep 1; Rebrancher "$nom, rebranche"; Dire "  $(Clair)"; Test "$nom, plus chiffre sur le disque" ($signe.Substring(0, 4) -eq $systeme) $signe; Relire "$nom, rebranche"; Verifier "$nom, rebranche"
    $x = @($gros.Keys)[0]; [IO.File]::Delete("$V\$x"); $script:gros.Remove($x); Deposer 'apres.bin' 5000000; Comparer "$nom, on peut encore ecrire"; Verifier "$nom, a la fin"; Disque detach $vhd; Start-Sleep 1; [IO.File]::Delete($vhd)
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters'; $null = New-Item $k -Force; Set-ItemProperty $k Journal 2 -Type DWord
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0)
Chiffrer 1000 -Entier; Dechiffrer 'chiffre en entier' 'FATX' $true
Chiffrer 1000; Dechiffrer 'espace utilise seulement' 'XTAF' $true
if (ToGo 1000 -Entier) { Dechiffrer 'To Go, chiffre en entier' 'FATX' $true; if (ToGo 1000) { Dechiffrer 'To Go, espace utilise seulement' 'FATX' $false } } else { Disque detach $vhd }
# un volume reparti sur deux disques, sans BitLocker, sert normalement ; un reste de BitLocker au debut du second morceau n'y change rien
Dire '===== volume sur deux disques'; $deux = "$W\deux1.vhd", "$W\deux2.vhd"; foreach ($x in $deux) { "create vdisk file=$x maximum=300 type=expandable", "select vdisk file=$x", 'attach vdisk', 'convert mbr', 'convert dynamic' | Set-Content "$W\q.txt" -Encoding ascii; Dire "  $((diskpart /s "$W\q.txt" | Select-Object -Last 1))" }
$n = @($deux | ForEach-Object { (Get-DiskImage -ImagePath $_).Number }); "create volume simple size=200 disk=$($n[0])", "extend size=200 disk=$($n[1])", 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt"; Start-Sleep 2
if ((Format) -ne 'NTFS') { Test 'deux disques, volume cree' $false ($o -join ' ') } else {
    Test 'deux disques, volume cree' ((New-Object IO.DriveInfo $V).TotalSize -gt 390MB) "$([D]::Type($V)), $((New-Object IO.DriveInfo $V).TotalSize) octets"
    foreach ($fs in 'FATX', 'XTAF') { Formater 'deux disques' $fs; 1..60 | ForEach-Object { Deposer "f$_.bin" 5000000 }; $s = Ctl reparer $V; Test "deux disques, $fs, reparation" ($script:code -eq 0) $s; Deposer 'apres.bin' 100000; Comparer "deux disques, $fs"; Verifier "deux disques, $fs" }
}
foreach ($x in $deux) { Disque detach $x }
Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'BitLocker' } | Group-Object { $_ -replace '^.*volume \S+' } | ForEach-Object { Dire "  journal : $($_.Count) x $($_.Name)" }
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
