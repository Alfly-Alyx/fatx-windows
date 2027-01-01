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
try {
    $d = Get-Disk | Where-Object Number -ne (Get-Partition -DriveLetter C).DiskNumber | Select-Object -First 1; $script:brut = "\\.\PhysicalDrive$($d.Number)"
    if ($travail -eq 'remplir') {
        "select disk $($d.Number)", 'online disk noerr', 'attributes disk clear readonly noerr', 'clean', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content C:\q.txt -Encoding ascii; Dit "$((diskpart /s C:\q.txt) -join ' ')"
        if (-not $temoin) { $e = [D]::Formater("\??\$V", $(if ($options -like '*x*') { 'XTAF' } else { 'FATX' })); Dit "formatage $e, $(Format)" }
        1..60 | ForEach-Object { Ecrire "f$_.bin" (Contenu $_ 3000000) }; 1..40 | ForEach-Object { Ecrire "x$_.bin" (Contenu (2000 + $_) 200000) }; 1..10 | ForEach-Object { $e = [D]::Remplir("$V\g$_.bin", $_, 40); if ($e) { Dit "ECHEC g$_ : $e" } }; Relire 'rempli'
    }
    elseif ($travail -ne 'base') {
        $p = Get-Partition -DiskNumber $d.Number -PartitionNumber 1; if ("$($p.DriveLetter)" -ne 'R') { Dit "lettre : '$($p.DriveLetter)'"; Set-Partition -InputObject $p -NewDriveLetter R }; Dit "disque : $($d.OperationalStatus), secteurs $($d.LogicalSectorSize), $(Etat)"
        if ($travail -eq 'activer') { Ouvrir; Dit 'ACTIVATION'; Activer; $null = Occuper 'FullyEncrypted' 0; Start-Sleep 15 }     # le temps d'une coupure juste apres la fin
        if ($travail -eq 'retirer') {
            Ouvrir; Relire 'apres la coupure'; if ((Etat) -like 'FullyDecrypted*' -or (Etat) -like ' *') { Dit 'pas encore chiffre : activation refaite'; Activer }
            $garde = $options; $options = ''; $null = Occuper 'FullyEncrypted' 0; Relire 'chiffrement fini'; $options = $garde
            $o = if ($temoin) { chkdsk.exe $V } else { & "$f\fatxctl.exe" check $V 2>&1 }; Dit "$(if ($LASTEXITCODE -in 0, 2) { 'OK' } else { 'ECHEC' }) volume valide : $LASTEXITCODE $($o -join ' ')"
            Dit 'RETRAIT'; $o = manage-bde -off $V 2>&1; Dit "$(if ($LASTEXITCODE) { "ECHEC $o" } else { 'OK' }) manage-bde -off"; $null = Occuper 'FullyDecrypted' ([int]$ecrits); Start-Sleep 15
        }
        if ($travail -eq 'finir') {
            Ouvrir; Relire 'apres la coupure'; $options = ''
            if ((Etat) -like 'FullyEncrypted*') { Dit 'retrait pas commence avant la coupure : refait'; $o = manage-bde -off $V 2>&1; Dit "$(if ($LASTEXITCODE) { "ECHEC $o" } else { 'OK' }) manage-bde -off" }
            $null = Occuper 'FullyDecrypted' 0; Relire 'dechiffrement fini'
            $o = if ($temoin) { chkdsk.exe $V } else { & "$f\fatxctl.exe" check $V 2>&1 }; Dit "$(if ($LASTEXITCODE -in 0, 2) { 'OK' } else { 'ECHEC' }) volume valide : $LASTEXITCODE $($o -join ' ')"; try { Ecrire 'fin.bin' (Contenu 9 100000); Dit 'OK ecriture possible' } catch { Dit "ECHEC ecriture : $_" }
        }
    }
    Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'BitLocker|premier secteur|reprise|lecture seule' } | Select-Object -Last 12 | ForEach-Object { Dit "  $_" }
} catch { Dit "ECHEC agent : $_ $($_.ScriptStackTrace)" }
Dit 'FINI'; $c.Close(); shutdown /s /t 0
