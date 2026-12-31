# Vitesses de FATX, NTFS, FAT32 et exFAT sur le meme disque virtuel, avec les deux regles de retrait de Windows.
# Machine jetable de GitHub seulement. Usage : vitesse.ps1 vitesse.exe passages Mio politique(0|1)
param($Exe, [int]$Passages, [int]$Mio, [int]$Politique)
. "C:\fatx-essai\fenetres.ps1"; . "C:\fatx-essai\disque.ps1"
$V = 'R:'; $alea = New-Object Random 1; $systemes = 'FATX', 'NTFS', 'FAT32', 'exFAT'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Preparer($fs) { if ($fs -eq 'FATX') { $e = [D]::Formater('\??\R:', 'FATX') } else { $null = 'Y' | & format.com R: "/FS:$fs" /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }; $n = (Format); if ($e -or $n -ne $fs) { Test "formatage $fs" $false "erreur $e, $n" } }
$o = Get-CimInstance Win32_OperatingSystem; $c = Get-CimInstance Win32_Processor | Select-Object -First 1
Dire "INFO $($o.Caption) $($o.Version), $($c.Name), $($c.NumberOfLogicalProcessors) processeurs, $([int]($o.TotalVisibleMemorySize / 1MB)) Go de memoire"
try { Set-MpPreference -DisableRealtimeMonitoring $true -ErrorAction Stop } catch { }; Dire "INFO antivirus en temps reel : $((Get-MpComputerStatus -ErrorAction SilentlyContinue).RealTimeProtectionEnabled)"
Get-PhysicalDisk | ForEach-Object { Dire "INFO disque $($_.DeviceId) $($_.FriendlyName) $($_.MediaType) $($_.BusType) $([int]($_.Size / 1GB)) Go" }; Get-Volume | Where-Object DriveLetter | ForEach-Object { Dire "INFO volume $($_.DriveLetter) $([int]($_.SizeRemaining / 1GB)) Go libres" }
Poser
$hote = (Get-Volume | Where-Object { $_.DriveLetter -and $_.DriveType -eq 'Fixed' } | Sort-Object SizeRemaining -Descending)[0].DriveLetter; $vhd = "${hote}:\vitesse.vhdx"; $t = Get-Date
Script "create vdisk file=$vhd maximum=10240 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'
$null = Chemin $vhd; $n = $brut -replace '\D'; Dire "INFO disque virtuel fixe de 10 Go sur ${hote}:, cree en $([int]((Get-Date) - $t).TotalSeconds) s, disque $n, $([D]::Type($V))"
Dire "INFO filtres : $((fltmc filters | Select-Object -Skip 3 | ForEach-Object { ($_ -split '\s+')[0] }) -join ' ')"; Dire "INFO $((fsutil behavior query DisableDeleteNotify) -join ' ') / $((fsutil behavior query disablelastaccess) -join ' ')"
function Outil { & $Exe @args 2>&1 | ForEach-Object { "$_" } }
foreach ($m in 0, 1) {
    $nom = ('interne', 'usb')[$m]
    foreach ($fs in $systemes) {
        Outil retrait $n $m | ForEach-Object { Dire "$nom;$fs;$_" }; Preparer $fs; Outil info R: $n | ForEach-Object { Dire "$nom;$fs;$_" }
        if ($Politique) { Outil politique R: $n | ForEach-Object { Dire "POL;$nom;$fs;$_" } }
        if ($m -eq 0) { if ($fs -eq 'FATX') { Dire "OPT;$fs;$(Ctl optimiser R:)" }; for ($q = 0; $q -lt 6; $q++) { $d = (defrag.exe R: /O /U /V 2>&1 | Where-Object { "$_".Trim() } | ForEach-Object { "$_".Trim() }) -join ' | '; if ($d -notlike '*0x89000003*') { break }; Start-Sleep 5 }; Dire "OPT;$fs;$d" }
    }
}
for ($p = 1; $p -le $Passages; $p++) { foreach ($m in $(if ($p % 2) { 0, 1 } else { 1, 0 })) { for ($k = 0; $k -lt 4; $k++) {
            $fs = $systemes[($k + $p) % 4]; $nom = ('interne', 'usb')[$m]; $null = Outil retrait $n $m; Preparer $fs; $r = @(Outil passage R: $n $Mio)
            $r | ForEach-Object { Dire "MES;$nom;$fs;$p;$_" }; if ("$r" -match 'ERREUR') { $ko++ } } } }
Get-WinEvent -FilterHashtable @{ LogName = 'System'; Level = 1, 2, 3; StartTime = $t } -ErrorAction SilentlyContinue | Group-Object Id, ProviderName | ForEach-Object { Dire "INFO evenement $($_.Name) x$($_.Count)" }
Disque detach $vhd; Start-Sleep 5; Get-Content C:\Windows\Logs\FATX\fatxfsd.log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'ecritures directes' } | ForEach-Object { Dire "NOY;$_" }; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; exit $ko
