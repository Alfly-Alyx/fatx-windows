# Dans la machine virtuelle de tests/coupure, a chaque demarrage. L'hote donne le travail dans travail.txt sur un CD
# (travail;ecrits;options) et lit COM1. Il coupe la machine n'importe quand : tout ce qui compte est dit apres l'avoir fait.
$c = New-Object IO.Ports.SerialPort 'COM1', 115200; $c.Open(); function Dit($t) { $c.WriteLine("$t") }
for ($k = 0; $k -lt 120 -and -not $n; $k++) { $n = [IO.DriveInfo]::GetDrives() | Where-Object { $_.DriveType -eq 'CDRom' -and $_.IsReady } | ForEach-Object { Get-Content "$($_.Name)travail.txt" -ErrorAction SilentlyContinue } | Select-Object -First 1; if (-not $n) { Start-Sleep -Milliseconds 250 } }
$travail, $ecrits, $options = "$n".Trim().Split(';'); Dit "DEMARRE $travail $((Get-CimInstance Win32_SystemDriver -Filter "Name='fatxfsd'").State)"
$V = 'R:'; $B = 'C:\fatx-essai'; $f = "$env:ProgramFiles\FATX for Windows"; $cle = ((1..8 | ForEach-Object { "$_" * 6 }) -join '-').Replace('777777', '122122').Replace('888888', '133133'); . "$B\disque.ps1"
$temoin = Test-Path "$B\temoin.txt"; $sf = if ($temoin) { 'NTFS' } else { 'FATX' }   # temoin : NTFS, sans notre driver
function Contenu($graine, $max) { $r = New-Object Random $graine; $o = New-Object byte[] (1 + $r.Next($max)); $r.NextBytes($o); , $o }
function Ecrire($nom, $o) { $s = [IO.File]::Create("$V\$nom"); $s.Write($o, 0, $o.Length); $s.Flush($true); $s.Dispose() }
function Bon($nom, $o) { try { (Sha ([IO.File]::ReadAllBytes("$V\$nom"))) -eq (Sha $o) } catch { $false } }
function Relire($quand) {
    $m = @(1..60 | Where-Object { -not (Bon "f$_.bin" (Contenu $_ 3000000)) } | ForEach-Object { "f$_" }) + @(1..10 | Where-Object { [D]::Relire("$V\g$_.bin", $_, 40) } | ForEach-Object { "g$_" }) + @(if ([int]$ecrits) { 1..[int]$ecrits | Where-Object { -not (Bon "w$_.bin" (Contenu (1000 + $_) 1500000)) } | ForEach-Object { "w$_" } })
    # un fichier supprime pendant le chiffrement : absent, ou encore la et intact
    $m += @(1..40 | Where-Object { (Test-Path "$V\x$_.bin") -and -not (Bon "x$_.bin" (Contenu (2000 + $_) 200000)) } | ForEach-Object { "x$_" })
    Dit "$(if ($m) { 'ECHEC' } else { 'OK' }) $quand : $(70 + [int]$ecrits) fichiers, $($m.Count) differents $($m -join ' ')"
}
function Etat { $x = Get-BitLockerVolume $V -ErrorAction SilentlyContinue; "$($x.VolumeStatus) $($x.EncryptionPercentage) $($x.LockStatus)" }
function Ouvrir {
    if ((Etat) -like '*Locked' -and (Etat) -notlike '*Unlocked') { Dit "deverrouiller : $((manage-bde -unlock $V -rp $cle 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1))" }
    for ($k = 0; $k -lt 60 -and (Format) -ne $sf; $k++) { Start-Sleep -Milliseconds 250 }; Dit "$(if ((Format) -eq $sf) { 'OK' } else { 'ECHEC' }) volume ouvert : $(Etat), $(Format)"
}
# ecritures et suppressions pendant que BitLocker travaille, jusqu'a la fin du travail ou la coupure
function Occuper($fini, $depart) {
    $n = [int]$ecrits; $q = [Diagnostics.Stopwatch]::StartNew(); for (;;) {
        $e = Etat; Dit "ETAT $e"; if ($e -like "$fini*" -or ($fini -eq 'FullyDecrypted' -and $e -like ' *')) { return $n }; if ($q.Elapsed.TotalSeconds -gt 420) { Dit "ECHEC jamais fini : $e"; return $n }
        if ($options -like '*e*' -and $n -lt $depart + 40) { $n++; try { Ecrire "w$n.bin" (Contenu (1000 + $n) 1500000); Dit "ECRIT $n"; [IO.File]::Delete("$V\x$($n - $depart + $(if ($depart) { 20 } else { 0 })).bin") } catch { Dit "ECHEC ecriture w$n : $_"; return $n } }
        else { Start-Sleep -Milliseconds 100 }
    }
}
function Activer { $t = @('bitlocker', $V, '-rp', $cle) + @(if ($options -like '*u*') { '-used' }); $o = if ($temoin) { manage-bde -on $V $t[2..9] 2>&1 } else { & "$f\fatxctl.exe" @t 2>&1 }; $n = $LASTEXITCODE; Dit "$(if ($n) { 'ECHEC' } else { 'OK' }) fatxctl bitlocker : $n $(if ($n) { $o -join ' ' })" }
# agrandir de 800 Mio par diskpart, sous BitLocker : taille de la partition et du volume, et ce que BitLocker dit de ses trois copies (etat, taille)
function Tailles {
    $p = Get-Partition -DiskNumber $d.Number -PartitionNumber 1; $t = try { [Math]::Round((New-Object IO.DriveInfo $V).TotalSize / 1MB) } catch { '?' }
    $c = try { $s = [D]::Lire($brut, $p.Offset, 4096); 0, 8, 16 | ForEach-Object { $z = [D]::Lire($brut, $p.Offset + [BitConverter]::ToInt64($s, 176 + $_), 4096); "$([BitConverter]::ToInt16($z, 12)):$([Math]::Round([BitConverter]::ToInt64($z, 16) / 1MB))" } } catch { "$_" }
    "partition $([Math]::Round($p.Size / 1MB)) volume $t BitLocker $($c -join ' ') $(Etat)"
}
function Suivi { $p = Get-Partition -DiskNumber $d.Number -PartitionNumber 1; $p.Size -gt 1400MB -and (Format) -eq 'FATX' -and [Math]::Abs((New-Object IO.DriveInfo $V).TotalSize - $p.Size) -lt 2MB }
# attend que le volume suive sa partition, en ecrivant si c'est demande ; un volume en lecture seule pendant ce temps est normal
function Attendre($s) {
    $q = [Diagnostics.Stopwatch]::StartNew(); while ($q.Elapsed.TotalSeconds -lt $s) {
        Dit "ETAT $(Tailles)"; if (Suivi) { return $true }
        if ($options -like '*e*' -and [int]$script:ecrits -lt 40) { $n = [int]$script:ecrits + 1; try { Ecrire "w$n.bin" (Contenu (1000 + $n) 1500000); $script:ecrits = $n; Dit "ECRIT $n"; [IO.File]::Delete("$V\x$n.bin") } catch { } }; Start-Sleep -Milliseconds 300
    }; $false
}
function Bloc($n) { for ($j = 0; $j -lt 256; $j++) { [BitConverter]::GetBytes([long]($n * 256 + $j)).CopyTo($clair, $j * 4096) }; , $clair }
function Verifier-Clair($quand) { $m = 0; for ($k = 0; $k -lt $blocs; $k += 32) { $h = [IO.File]::OpenRead("$V\c$($k / 32).bin"); $l = New-Object byte[] 1MB; for ($j = $k; $j -lt [Math]::Min($blocs, $k + 32); $j++) { if ($h.Read($l, 0, 1MB) -ne 1MB -or (Sha $l) -ne (Sha (Bloc $j))) { $m++ } }; $h.Dispose() }; Dit "$(if ($m -or $blocs -lt 600) { 'ECHEC' } else { 'OK' }) $quand : $blocs Mio de la place ajoutee relus, $m differents" }
function Verrouiller($comment, $a) { $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; Dit "verrouille : $(Etat)"; $null = manage-bde -unlock $V @a 2>&1; for ($k = 0; $k -lt 60 -and (Format) -ne 'FATX'; $k++) { Start-Sleep -Milliseconds 250 }; Dit "$(if ((Format) -eq 'FATX') { 'OK' } else { 'ECHEC' }) deverrouille par $comment : $(Etat)" }
function Agrandir {
    Ouvrir; Dit "trouve : $(Tailles)"; Relire 'apres la coupure'
    $p = Get-Partition -DiskNumber $d.Number -PartitionNumber 1; Dit 'AGRANDISSEMENT'
    if ($p.Size -lt 1400MB) { 'select volume R', 'extend size=800' | Set-Content C:\q.txt -Encoding ascii; $o = diskpart /s C:\q.txt 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ } | Select-Object -Last 2; Dit "$(if ($LASTEXITCODE) { 'ECHEC' } else { 'OK' }) extend : $LASTEXITCODE $($o -join ' ')" }
    $r = Attendre 240
    if (-not $r) { Dit "pas encore suivi : $(Tailles)"; Dit "manage-bde -resume : $((manage-bde -resume $V 2>&1 | Where-Object { "$_".Trim() } | Select-Object -Last 1))"; Dit "fatxctl resize : $((& "$f\fatxctl.exe" resize $V 2>&1) -join ' ') $LASTEXITCODE"; $r = Attendre 150 }
    Dit "$(if ($r) { 'OK' } else { 'ECHEC' }) le volume suit : $(Tailles)"; Relire 'agrandi'
    if ($travail -eq 'agrandir') { Start-Sleep 60; return }
    $b = Get-BitLockerVolume $V; Dit "$(if ("$($b.ProtectionStatus)" -eq 'On' -and "$($b.VolumeStatus)" -like 'FullyEncrypted*') { 'OK' } else { 'ECHEC' }) protection : $($b.VolumeStatus) $($b.ProtectionStatus)"
    # remplir toute la place avec un texte que l'hote cherche ensuite dans l'image du disque
    $script:clair = [Text.Encoding]::ASCII.GetBytes('CLAIR-FATX-ESSAI' * 65536); $script:blocs = 0
    try { for (;;) { $h = [IO.File]::Create("$V\c$($blocs / 32).bin"); try { for ($j = 0; $j -lt 32; $j++) { $h.Write((Bloc $blocs), 0, 1MB); $h.Flush($true); $script:blocs++ } } finally { $h.Dispose() } } } catch { Dit "plein : $blocs Mio, $($_.Exception.InnerException.Message)" }
    Verifier-Clair 'plein'; Relire 'plein'
    Verrouiller 'la cle de recuperation' @('-rp', $cle); Verifier-Clair 'reverrouille'; Relire 'reverrouille'
    $o = & "$f\fatxctl.exe" check $V 2>&1; Dit "$(if ($LASTEXITCODE -in 0, 2) { 'OK' } else { 'ECHEC' }) volume valide : $LASTEXITCODE $($o -join ' ')"; Dit "a la fin : $(Tailles)"
}
try {
    $d = Get-Disk | Where-Object Number -ne (Get-Partition -DriveLetter C).DiskNumber | Select-Object -First 1; $script:brut = "\\.\PhysicalDrive$($d.Number)"
    if ($travail -eq 'remplir') {
        "select disk $($d.Number)", 'online disk noerr', 'attributes disk clear readonly noerr', 'clean', "create partition primary$(if ($options -like '*g*') { ' size=700' })", 'format fs=ntfs quick', 'assign letter=R' | Set-Content C:\q.txt -Encoding ascii; Dit "$((diskpart /s C:\q.txt) -join ' ')"
        if (-not $temoin) { $e = [D]::Formater("\??\$V", $(if ($options -like '*x*') { 'XTAF' } else { 'FATX' })); Dit "formatage $e, $(Format)" }
        1..60 | ForEach-Object { Ecrire "f$_.bin" (Contenu $_ 3000000) }; 1..40 | ForEach-Object { Ecrire "x$_.bin" (Contenu (2000 + $_) 200000) }; 1..10 | ForEach-Object { $e = [D]::Remplir("$V\g$_.bin", $_, 40); if ($e) { Dit "ECHEC g$_ : $e" } }; Relire 'rempli'
        if ($options -like '*g*') { Activer; $garde = $options; $options = ''; $null = Occuper 'FullyEncrypted' 0; $options = $garde; Relire 'chiffre'; Dit "avant : $(Tailles)" }
    }
    elseif ($travail -ne 'base') {
        $p = Get-Partition -DiskNumber $d.Number -PartitionNumber 1; if ("$($p.DriveLetter)" -ne 'R') { Dit "lettre : '$($p.DriveLetter)'"; Set-Partition -InputObject $p -NewDriveLetter R }; Dit "disque : $($d.OperationalStatus), secteurs $($d.LogicalSectorSize), $(Etat)"
        if ($travail -eq 'activer') { Ouvrir; Dit 'ACTIVATION'; Activer; $null = Occuper 'FullyEncrypted' 0 }
        if ($travail -eq 'retirer') {
            Ouvrir; Relire 'apres la coupure'; if ((Etat) -like 'FullyDecrypted*' -or (Etat) -like ' *') { Dit 'pas encore chiffre : activation refaite'; Activer }
            $garde = $options; $options = ''; $null = Occuper 'FullyEncrypted' 0; Relire 'chiffrement fini'; $options = $garde
            $o = if ($temoin) { chkdsk $V } else { & "$f\fatxctl.exe" check $V 2>&1 }; Dit "$(if ($LASTEXITCODE -in 0, 2) { 'OK' } else { 'ECHEC' }) volume valide : $LASTEXITCODE $($o -join ' ')"
            Dit 'RETRAIT'; $o = manage-bde -off $V 2>&1; Dit "$(if ($LASTEXITCODE) { "ECHEC $o" } else { 'OK' }) manage-bde -off"; $null = Occuper 'FullyDecrypted' ([int]$ecrits)
        }
        if ($travail -in 'agrandir', 'achever') { Agrandir }
        if ($travail -eq 'finir') {
            Ouvrir; Relire 'apres la coupure'; $options = ''; $null = Occuper 'FullyDecrypted' 0; Relire 'dechiffrement fini'
            $o = if ($temoin) { chkdsk $V } else { & "$f\fatxctl.exe" check $V 2>&1 }; Dit "$(if ($LASTEXITCODE -in 0, 2) { 'OK' } else { 'ECHEC' }) volume valide : $LASTEXITCODE $($o -join ' ')"; try { Ecrire 'fin.bin' (Contenu 9 100000); Dit 'OK ecriture possible' } catch { Dit "ECHEC ecriture : $_" }
        }
    }
    Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'FATX for Windows' } -MaxEvents 6 -ErrorAction SilentlyContinue | ForEach-Object { Dit "  evenement $($_.TimeCreated.ToString('HH:mm:ss')) $($_.Properties[0].Value)" }
    Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'BitLocker|premier secteur|reprise|lecture seule|agrandi|taille' } | Select-Object -Last 12 | ForEach-Object { Dit "  $_" }
} catch { Dit "ECHEC agent : $_ $($_.ScriptStackTrace)" }
Dit 'FINI'; $c.Close(); shutdown /s /t 0
