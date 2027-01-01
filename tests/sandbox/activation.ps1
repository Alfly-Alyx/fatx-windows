# Activer BitLocker avec fatxctl sur un volume FATX deja rempli, puis le retirer avec manage-bde. Fichiers compares a chaque etape.
# Refus, disque detache pendant le chiffrement et le dechiffrement, puis tours repetes avec d'autres tailles de cluster et des
# ecritures en cours. Affiche ce que BitLocker demande au driver, et ses evenements. Machine jetable de GitHub seulement.
# Usage : activation.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$debut = Get-Date; $V = 'R:'; $alea = New-Object Random 12; $cle = '111111-222222-333333-444444-555555-666666-122122-133133'
function Neuf($mo) {
    $script:vhd = "$W\a$([guid]::NewGuid().ToString('N')).vhdx"; "create vdisk file=$vhd maximum=$mo type=expandable", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; $null = Chemin $vhd
}
function Etat { $b = Get-BitLockerVolume $V -ErrorAction SilentlyContinue; "$($b.VolumeStatus) $($b.EncryptionPercentage)% $($b.LockStatus) $($b.ProtectionStatus)" }
# une fois dechiffre, Windows ne montre plus un volume FATX dans la liste de BitLocker : l'etat est vide
function Finir($voulu, $secondes) { for ($k = 0; $k -lt $secondes -and ($x = "$((Get-BitLockerVolume $V -ErrorAction SilentlyContinue).VolumeStatus)") -ne $voulu -and ($x -or $voulu -ne 'FullyDecrypted'); $k++) { Start-Sleep 1 }; Etat }
function Activer { $script:dit = Ctl bitlocker $V -rp $cle @args; $s = [D]::Lire("\\.\$V", 0, 4096); Test "premier secteur d'origine en place" ([Text.Encoding]::ASCII.GetString($s, 0, 4) -in 'FATX', 'XTAF' -and $s[3584] -eq $s[4095]) "$(@($dit -split ' code ')[-1])"; $script:code }
function Deverrouiller { try { $null = Unlock-BitLocker $V -RecoveryPassword $cle -ErrorAction Stop } catch { Dire "  deverrouiller : $_" } }
# demandes recues par le driver depuis $depuis : celles sur les fichiers de BitLocker, celles au systeme de fichiers, et tout echec
function Heure { (Get-Date).ToString('yyyy-MM-dd HH:mm:ss.fff') }
function Demandes($depuis) {
    $l = foreach ($f in 'fatxfsd.log.1', 'fatxfsd.log') { if (Test-Path "C:\Windows\Logs\FATX\$f") { [IO.StreamReader]$r = New-Object IO.StreamReader((New-Object IO.FileStream("C:\Windows\Logs\FATX\$f", 'Open', 'Read', 'ReadWrite, Delete'))); while ($null -ne ($x = $r.ReadLine())) { if ([string]::CompareOrdinal($x, $depuis) -ge 0) { $x } }; $r.Dispose() } }
    $noms = @{}; $en = @{}; $avant = ''; $fois = 0; $vus = 0
    foreach ($x in $l) {
        if ($x -match '^\S+ (\S+) \S+ \[(\w+)\] (\d+) debut (.*)$') { $h, $t, $n, $q = $Matches[1..4]; if ($q -match '^ouvrir (\w+) .*(FVE2\.\S+|TEMP\{\S+)$') { $noms[$Matches[1]] = $Matches[2] -replace '^FVE2\.\{(\w{8})[^}]*\}', 'FVE2.$1' } elseif ($q -match '^ouvrir (\w+)') { $noms.Remove($Matches[1]) }; $en[$n] = "$h [$t]", $q; continue }
        if ($x -notmatch '\] \d+ (debut|fin) ' -and $x -match '^\S+ (\S+) \S+ \[(\w+)\] (.*)$') { Dire "  * $($Matches[1]) $($Matches[3])"; continue }
        if ($x -notmatch '\] (\d+) fin .* : (\w+)$' -or -not $en[$Matches[1]]) { continue }
        $h, $q = $en[$Matches[1]]; $en.Remove($Matches[1]); $c = $Matches[2]; $nom = ''; if ($q -match '^[^0-9A-F]*?(?:fichiers|ouvrir|infos|lire|ecrire|vider|fermer|utilisation|ioctl|dossier|volume) (\w{16}) ') { $nom = $noms[$Matches[1]] }
        if (-not ($nom -or $q -like 'systeme de fichiers*' -or ($c -match '^[c8]' -and $q -notmatch '2d1400|2d1480|^pnp' -and $c -notin 'c0000034', 'c000003a', '80000006', 'c0000011', 'c000000f', '80000005'))) { continue }
        $y = "$($q -replace '\w{16} ' -replace '\\System Volume Information\\\S+') $nom : $c"; if ($y -eq $avant) { $fois++; continue }; if ($fois) { Dire "    ... encore $fois fois" }; $avant = $y; $fois = 0; if (++$vus -le 400) { Dire "  $h $y" }
    }; if ($fois) { Dire "    ... encore $fois fois" }; Dire "  $(@($l).Count) lignes du driver, $vus gardees"
}
function Evenements($t) {
    foreach ($j in 'System', 'Microsoft-Windows-BitLocker/BitLocker Management') { Get-WinEvent -FilterHashtable @{ LogName = $j; StartTime = $t } -ErrorAction SilentlyContinue | Where-Object { $_.ProviderName -match 'bitlocker|fve|ntfs|fatx|^disk$|volmgr|partmgr|vhdmp' } | Sort-Object TimeCreated | ForEach-Object { Dire "  $($_.TimeCreated.ToString('HH:mm:ss.fff')) $($_.ProviderName -replace 'Microsoft-Windows-') $($_.Id) [$(@($_.Properties | ForEach-Object { if ($_.Value -is [byte[]]) { [BitConverter]::ToString($_.Value) } else { $_.Value } }) -join ' | ')] $(($_.Message -split "`n")[0])" } }
}
# les fichiers de BitLocker, tels que le volume les montre a un programme, et ce qu'un programme peut en faire
function Fichiers { Get-ChildItem "$V\System Volume Information" -Force -ErrorAction SilentlyContinue | ForEach-Object { $a = try { ([IO.File]::OpenRead($_.FullName)).Dispose(); 'lisible' } catch { $_.Exception.InnerException.GetType().Name }; Dire "  fichier $($_.Name) $($_.Length) $a" } }
# quels octets des fichiers ont change, et ou ces fichiers sont sur le volume
function Relire($nom) {
    Comparer $nom; foreach ($f in $script:attendu.Keys | Sort-Object) {
        $l = $null; try { $l = [IO.File]::ReadAllBytes("$V\$f") } catch { Dire "  $f illisible : $($_.Exception.InnerException.Message)"; continue }; $o = $script:octets[$f]; if (-not $o -or (Sha $l) -eq $script:attendu[$f]) { continue }
        $m = for ($i = 0; $i -lt $o.Length; $i += 4096) { $n = [math]::Min(4096, $o.Length - $i); $a = [BitConverter]::ToString($l, $i, $n); if ($a -ne [BitConverter]::ToString($o, $i, $n)) { "$($i / 4096)$(if ($a -notmatch '[1-9A-F]') { 'z' })" } }
        Dire "  $f, $($l.Length) octets au lieu de $($o.Length), pages de 4 Kio changees (z : que des zeros) : $(@($m).Count), $((@($m) | Select-Object -First 6) -join ' ') ... $(@($m)[-1])"; Dire "  $((fsutil file queryextents "$V\$f") -join ' ')"
    }
}
function Deposer($nom, $n) { $o = Octets $n; try { [IO.File]::WriteAllBytes("$V\$nom", $o) } catch { Dire "  $nom : $($_.Exception.InnerException.Message)"; $script:plein = $true; return }; $script:attendu[$nom] = Sha $o; $script:octets[$nom] = $o }
function Retirer($nom) {
    Fichiers; Dire "  libre avant de retirer BitLocker : $((New-Object IO.DriveInfo $V).AvailableFreeSpace)"; $t = Get-Date; $q = Heure; try { $null = Disable-BitLocker $V -ErrorAction Stop; $r = 'accepte' } catch { $r = "refuse : $_" }; Dire "  Disable-BitLocker : $r"
    $e = if ($r -eq 'accepte') { Finir 'FullyDecrypted' 60 } else { Etat }; Demandes $q; Evenements $t; Fichiers; Test "$nom, BitLocker retire" ($r -eq 'accepte' -and ($e -like 'FullyDecrypted*' -or $e -like ' %*')) $e
}
function Clair($nom) {
    $s = [D]::Lire($brut, (Get-Partition -DriveLetter $V[0]).Offset, 512); $h = [Text.Encoding]::ASCII.GetString($s, 0, 4); Test "$nom, disque en clair" ($h -in 'FATX', 'XTAF') $h
    Relire "$nom, rebranche"; Verifier $nom
}
function Rebrancher($nom) {
    Disque attach $vhd; $null = Chemin $vhd; for ($k = 0; $k -lt 40 -and "$((Get-BitLockerVolume $V -ErrorAction SilentlyContinue).LockStatus)" -ne 'Locked'; $k++) { Start-Sleep -Milliseconds 250 }
    $b = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $b, 512); Dire "  $nom, rebranche : $(Etat), debut $([BitConverter]::ToString($s, 160, 40))"
    foreach ($i in 0..2) { $x = [BitConverter]::ToInt64($s, 176 + 8 * $i); if ($x -gt 0 -and $x -lt 3GB) { Dire "  zone de BitLocker $x : $([BitConverter]::ToString([D]::Lire($brut, $b + $x, 512), 0, 128))" } }; $q = Heure; Deverrouiller; Start-Sleep 2; Demandes $q; Dire "  $nom, deverrouille : $(Etat), $(Format)"; Relire "$nom, rebranche"
}
function Jusque($bas, $haut) { for ($k = 0; $k -lt 600; $k++) { $p = (Get-BitLockerVolume $V -ErrorAction SilentlyContinue).EncryptionPercentage; if ($p -ge $bas -and $p -le $haut) { break }; Start-Sleep -Milliseconds 50 }; Etat }
# disque detache pendant le chiffrement, puis pendant le dechiffrement
function Arracher($nom, $systeme) {
    Dire "===== $nom"; Neuf 3000; Formater $nom $systeme; $script:octets = @{}; $script:plein = $false; 1..60 | ForEach-Object { Deposer "f$_.bin" $alea.Next(3000000) }; 1..30 | ForEach-Object { Deposer "g$_.bin" 40000000 }; $t = Get-Date; $q = Heure
    Test "$nom, active" ((Activer) -eq 0) $dit; Start-Sleep -Milliseconds 500
    $e = Jusque 5 95; Disque detach $vhd; Test "$nom, detache pendant le chiffrement" ($e -like 'EncryptionInProgress*') $e; Rebrancher "$nom, chiffrement"; $e = Finir 'FullyEncrypted' 120; Test "$nom, chiffrement repris" ($e -like 'FullyEncrypted*') $e; Relire "$nom, chiffrement repris"; Evenements $t
    try { [IO.File]::WriteAllText("$V\essai.txt", 'x'); $r = 'oui' } catch { $r = "non : $($_.Exception.InnerException.Message)" }; Test "$nom, ecriture possible apres la reprise" ($r -eq 'oui') $r; $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; Deverrouiller; Start-Sleep 3
    $t = Get-Date; try { $null = Disable-BitLocker $V -ErrorAction Stop } catch { Dire "  Disable-BitLocker : $_" }; $e = Etat; Start-Sleep -Milliseconds 800; Disque detach $vhd; Disque attach $vhd; $null = Chemin $vhd; $s = [Text.Encoding]::ASCII.GetString([D]::Lire($brut, (Get-Partition -DriveLetter $V[0]).Offset, 512), 3, 8); Test "$nom, detache pendant le dechiffrement" ($s -eq '-FVE-FS-') "$e, $s"; Disque detach $vhd; Rebrancher "$nom, dechiffrement"; $e = Finir 'FullyDecrypted' 120; Dire "  dechiffrement repris : $e"; Evenements $t
    Disque detach $vhd; Disque attach $vhd; $null = Chemin $vhd; for ($k = 0; $k -lt 40 -and -not (Format); $k++) { Start-Sleep -Milliseconds 250 }; Clair $nom; Disque detach $vhd
}
# places des trois copies de BitLocker et du debut deplace, lues sur le disque : aucune ne doit etre sur un cluster libre, que le driver
# pourrait donner a un fichier. Dit si elles ont change depuis la derniere fois.
function Places($nom) {
    $b = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $b, 512); if ([Text.Encoding]::ASCII.GetString($s, 3, 8) -ne '-FVE-FS-') { Test "$nom, places" $false 'premier secteur pas a BitLocker'; return }
    $c = (Get-CimInstance Win32_Volume -Filter "DriveLetter='$V'").BlockSize; $p = @(0..2 | ForEach-Object { [BitConverter]::ToInt64($s, 176 + 8 * $_) }); $l = @($p | ForEach-Object { [D]::Libres($V, $c, $_, 65536) }); $ok = 0
    foreach ($a in $p) { $x = [D]::Lire($brut, $b + $a, 512); if ([Text.Encoding]::ASCII.GetString($x, 0, 8) -eq '-FVE-FS-') { $ok++; $d = [BitConverter]::ToInt64($x, 56), (512 * [BitConverter]::ToInt32($x, 28)) } }
    if ($d -and $d[0] -gt 0 -and $d[1] -gt 0) { $p += $d[0]; $l += [D]::Libres($V, $c, $d[0], $d[1]) }
    Test "$nom, places de BitLocker hors des clusters libres" ($ok -eq 3 -and @($l | Where-Object { $_ }).Count -eq 0) "$ok copies, places $($p -join ' '), clusters libres $($l -join ' ')$(if ($script:lieux -and $script:lieux -ne "$p") { ", avant $script:lieux" })"; $script:lieux = "$p"
}
function Combler($garde) { foreach ($t in 3000000, 300000, 65536, 4096) { $script:plein = $false; while (-not $script:plein -and ($l = (New-Object IO.DriveInfo $V).AvailableFreeSpace) -ge $garde + $t) { $script:rang++; Deposer "q$rang.bin" $t; if ($script:plein) { [IO.File]::Delete("$V\q$rang.bin") } } }; Dire "  rempli, $((New-Object IO.DriveInfo $V).AvailableFreeSpace) octets libres" }
# volume plein avant l'activation, ou rempli pendant que BitLocker travaille : il doit refuser, ou ne toucher a aucun fichier
function Plein($nom, $systeme, $garde, [switch]$place) {
    Dire "===== $nom"; Neuf 256; Formater $nom $systeme; $script:octets = @{}; $script:rang = 0; $script:lieux = ''; Combler $garde; $t = Get-Date
    $r = if ($place) { Activer -used } else { Activer }; Dire "  activation, code $r : $dit"
    if ($r) { $e = Etat; Test "$nom, refuse, rien de commence" ($e -notmatch 'InProgress|FullyEncrypted') $e; Evenements $t; Relire "$nom, refuse" } else {
        Combler 0; Places "$nom, pendant"; $e = Finir 'FullyEncrypted' 120; Test "$nom, chiffre" ($e -like 'FullyEncrypted*') $e; Combler 0; Places "$nom, chiffre"; Evenements $t; Relire "$nom, chiffre"
        foreach ($k in 1, 2) {
            $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; Deverrouiller; for ($i = 0; $i -lt 40 -and (Format) -ne 'FATX'; $i++) { Start-Sleep -Milliseconds 250 }; Places "$nom, deverrouille $k"; Relire "$nom, deverrouille $k"
            $x = "q$k.bin"; if ($attendu[$x]) { [IO.File]::Delete("$V\$x"); $script:attendu.Remove($x) }; $n = $rang; Combler 0; Test "$nom, place rendue puis reprise" ($rang -gt $n -or -not $garde) "$($rang - $n) fichiers"
        }
        $x = @($attendu.Keys | Where-Object { $octets[$_].Length -eq 3000000 } | Select-Object -First 5); foreach ($y in $x) { [IO.File]::Delete("$V\$y"); $script:attendu.Remove($y) }
        try { $null = Disable-BitLocker $V -ErrorAction Stop; $r = '' } catch { $r = "$_" }; Combler 0; $e = Finir 'FullyDecrypted' 120; Test "$nom, BitLocker retire" (-not $r -and ($e -like 'FullyDecrypted*' -or $e -like ' %*')) "$r $e"; Relire "$nom, BitLocker retire"
    }
    Disque detach $vhd; Disque attach $vhd; $null = Chemin $vhd; for ($k = 0; $k -lt 40 -and -not (Format); $k++) { Start-Sleep -Milliseconds 250 }; Clair $nom; Disque detach $vhd; Remove-Item $vhd
}
# $place : espace utilise seulement ; $reste : octets laisses libres avant de retirer ; $bloc : taille de cluster ; $ecrire : fichiers crees, agrandis et supprimes pendant que BitLocker travaille
function Ecritures($fini) { for ($k = 0; $k -lt 60; $k++) { $e = Etat; if ($e -like "$fini*" -or ($fini -eq 'FullyDecrypted' -and $e -like ' *')) { break }; $script:rang++; Deposer "e$rang.bin" $alea.Next(400000); if ($rang % 3 -eq 0) { $x = "e$($rang - 2).bin"; [IO.File]::Delete("$V\$x"); $script:attendu.Remove($x) }; if ($rang % 4 -eq 0) { Deposer "f$($rang % 60 + 1).bin" $alea.Next(1500000) } } }
function Essayer($nom, $systeme, [switch]$place, $reste = 0, $bloc = 0, [switch]$ecrire, [switch]$court) {
    Dire "===== $nom"; Neuf 256; if ($bloc) { $e = [D]::Formater("\??\$V", $systeme, $bloc); $script:attendu = @{} } else { Formater $nom $systeme; $e = 0 }; Dire "  formatage $e, $((Get-CimInstance Win32_Volume -Filter "DriveLetter='$V'").BlockSize) octets par cluster"; $script:octets = @{}; $script:plein = $false; $script:rang = 0; 1..60 | ForEach-Object { Deposer "f$_.bin" $alea.Next($(if ($ecrire) { 1500000 } else { 3000000 })) }
    $t = Get-Date; $q = Heure; $r = if ($place) { Activer -used } else { Activer }; Test "$nom, active" ($r -eq 0) $dit
    if ($ecrire) { Ecritures 'FullyEncrypted' }; $e = if ($r) { Etat } else { Finir 'FullyEncrypted' 60 }; if (-not $court) { Demandes $q; Evenements $t }; Test "$nom, chiffre" ($e -like 'FullyEncrypted*') $e; $script:lieux = ''; if (-not $r) { Places "$nom, chiffre" }; Relire "$nom, chiffre"; if ($r) { Disque detach $vhd; return }
    # ecrire une fois chiffre, puis relire apres un verrouillage : ce que le cache montre avant ne prouve rien
    1..6 | ForEach-Object { Deposer "a$_.bin" $alea.Next(300000) }; [IO.File]::Delete("$V\f60.bin"); $script:attendu.Remove('f60.bin'); Deposer 'f59.bin' 700000
    $q = Heure; $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; Deverrouiller; Start-Sleep 2; Dire "  apres deverrouillage : $(Etat), $(Format)"; Places "$nom, apres deverrouillage"; Relire "$nom, apres deverrouillage"
    if ($reste) { $n = 0; while (-not $script:plein -and ($l = (New-Object IO.DriveInfo $V).AvailableFreeSpace) -gt $reste + 100000) { $n++; Deposer "p$n.bin" ([math]::Min(3000000, $l - $reste)) } }
    if ($court) { try { $null = Disable-BitLocker $V -ErrorAction Stop; $r = '' } catch { $r = "$_" }; if ($ecrire) { Ecritures 'FullyDecrypted' }; $e = Finir 'FullyDecrypted' 60; Test "$nom, BitLocker retire" (-not $r -and ($e -like 'FullyDecrypted*' -or $e -like ' %*')) "$r $e" } else { Retirer $nom }
    Relire "$nom, BitLocker retire"; Disque detach $vhd; Disque attach $vhd; $null = Chemin $vhd; for ($k = 0; $k -lt 40 -and -not (Format); $k++) { Start-Sleep -Milliseconds 250 }
    Clair $nom; Disque detach $vhd; Remove-Item $vhd
}
# rien ne doit changer dans l'en-tete du volume
function Entete { try { [BitConverter]::ToString([D]::Lire("\\.\$V", 0, 4096)) } catch { 'illisible' } }
function Refuser($nom, $dit, $options) { $a = Entete; $o = Ctl bitlocker $V @options; $z = $script:code; $e = Etat; Test "refus, $nom" ($z -eq 1 -and $o -match $dit -and $a -ne 'illisible' -and $a -eq (Entete) -and $e -notmatch 'InProgress|FullyEncrypted') "$(if ($a -eq 'illisible') { "en-tete illisible, " })$o" }
function Refus {
    Dire '===== refus'; Neuf 256; Formater 'refus' 'FATX'; $script:octets = @{}; 1..5 | ForEach-Object { Deposer "f$_.bin" 200000 }; Refuser 'options fausses' 'is as before' @('-zz'); Refuser 'code de secours faux' 'is as before' @('-rp', '1'); Relire 'refus'
    Couper; Refuser 'volume abime' 'damaged volume' @('-rp', $cle); Disque detach $vhd
    Copy-Item "$PSScriptRoot\images\xtaf.img" C:\x.img -Force; (Get-Item C:\x.img).IsReadOnly = $false; $d = $script:deja; $script:deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name }); Image C:\x.img attacher; $l = @(Attendre 1); $script:deja = $d
    if ($l) { $garde = $V; $script:V = $l[0]; Refuser 'image de console' 'console disk or an image' @('-rp', $cle); $script:V = $garde; Image C:\x.img detacher } else { Test 'image de console montee' $false '' }
}
Dire "$([Environment]::OSVersion.Version)"; Degager
$c = 'HKLM:\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters'; $null = New-Item $c -Force; Set-ItemProperty $c Journal 2 -Type DWord
Poser
Refus
Arracher 'XTAF, arrache' 'XTAF'
Arracher 'FATX, arrache' 'FATX'
Essayer 'FATX, tout, 12 Mio libres' 'FATX' -reste 12582912
Essayer 'XTAF, place utilisee' 'XTAF' -place
foreach ($garde in 0, 1048576, 2097152, 12582912) { foreach ($s in 'FATX', 'XTAF') { foreach ($u in $false, $true) { Plein "$s, $($garde / 1MB) Mio libres avant d'activer, $(if ($u) { 'espace utilise' } else { 'tout' })" $s $garde -place:$u } } }
$tours = 0; while (((Get-Date) - $debut).TotalMinutes -lt 24) { foreach ($taille in 4096, 32768, 16384, 65536, 8192) { if (((Get-Date) - $debut).TotalMinutes -ge 24) { break }; $tours++; $s = ('FATX', 'XTAF')[$tours % 2]; Essayer "tour $tours, $s, $taille" $s -bloc $taille -court -place:($tours % 4 -ne 0) -ecrire:($tours % 3 -ne 0) } }
Dire "tours repetes : $tours"
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
