# Etude : ce que le Gestionnaire de disques, diskpart et Resize-Partition acceptent sur un volume FATX, sans le driver puis avec,
# et ce que deviennent les fichiers. Machine jetable de GitHub seulement. Usage : redim.ps1 normal | repond | nom
param($Driver)
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 21; $attendu = @{}; $PETIT = 300MB; $f = $B
Add-Type -TypeDefinition 'using System; using System.IO; using System.Runtime.InteropServices; public static class G {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h); [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int n);
    public static int Demander(string v, uint c, byte[] i) { IntPtr h = CreateFileW(v, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) return -Marshal.GetLastWin32Error(); int n; var o = new byte[64]; int e = DeviceIoControl(h, c, i, i == null ? 0 : i.Length, o, 64, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); CloseHandle(h); return e; } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; ((diskpart /s "$W\q.txt" 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ } | Select-Object -Skip 3) -join ' | ') + " (code $LASTEXITCODE)" }
function Numero { (Get-DiskImage -ImagePath $script:vhd).Number }
function Partition { Get-Partition -DiskNumber (Numero) -PartitionNumber 1 -ErrorAction SilentlyContinue }
function Etat($nom) { $null = Update-HostStorageCache; $p = Partition; $x = Get-Volume -DriveLetter R -ErrorAction SilentlyContinue; Dire "  $nom : partition $($p.Size / 1MB) Mio, volume $($x.Size / 1MB) Mio, systeme '$($x.FileSystem)' / $(Format)" }
function Lisibles($nom) { $bons = 0; foreach ($k in @($script:attendu.Keys)) { try { if ((Sha ([IO.File]::ReadAllBytes("$V\$k"))) -eq $script:attendu[$k]) { $bons++ } } catch { } }; Dire "  $nom : $bons fichiers intacts sur $($script:attendu.Count)" }
# demandes FSCTL recues par le driver depuis la derniere fois, avec leur resultat
$script:lu = 0
function Demandes($nom) {
    if (-not (Test-Path C:\sortie\driver.log)) { return }; Start-Sleep 3
    $s = [IO.File]::Open('C:\sortie\driver.log', 'Open', 'Read', 'ReadWrite, Delete'); if ($s.Length -lt $script:lu) { $script:lu = 0; Dire '  (journal du driver renouvele)' }; $null = $s.Seek($script:lu, 'Begin'); $r = New-Object IO.StreamReader $s; $t = $r.ReadToEnd(); $script:lu = $s.Position; $r.Dispose()
    $c = @{}; $n = @{}; foreach ($l in $t -split "`n") { if ($l -match '\] (\d+) debut systeme de fichiers .* fonction d\.(\w+) code (\w+)') { $c[$Matches[1]] = "$($Matches[2]):$($Matches[3])" } elseif ($l -match '\] (\d+) fin systeme de fichiers : (\w+)' -and $c[$Matches[1]]) { $x = "$($c[$Matches[1]])=$($Matches[2])"; $n[$x]++ } }
    $d = ($n.Keys | Sort-Object | ForEach-Object { "$_ x$($n[$_])" }) -join ', '
    Dire "  FSCTL recues ($nom) : $d"; Dire "  dont agrandir (900f0) : $(@($n.Keys -match ':900f0').Count -gt 0), reduire (901b0) : $(@($n.Keys -match ':901b0').Count -gt 0)"
}
function Neuf($nom) { $script:vhd = "$W\$nom.vhd"; $script:attendu = @{}; $o = Script "create vdisk file=$vhd maximum=1000 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'convert mbr', "create partition primary size=$($PETIT / 1MB)", 'format fs=ntfs quick', 'assign letter=R'; if ((Format) -ne 'NTFS') { Dire "disque neuf : $o" } }
function Fini { Disque detach $script:vhd; Remove-Item $script:vhd -ErrorAction SilentlyContinue }
function Remplir { 1..25 | ForEach-Object { Deposer "f$_.bin" (100000 + $alea.Next(1500000)) }; $null = New-Item -ItemType Directory "$V\d"; 1..20 | ForEach-Object { Deposer "d\p$_.bin" $alea.Next(60000) } }
function Tenter($nom, $bloc) { try { $o = & $bloc 2>&1 | Out-String; $e = 'accepte' } catch { $o = ''; $e = "refuse : $($_.Exception.Message -replace '\s+', ' ')" }; Dire "  $nom : $e $($o -replace '\s+', ' ')" }
function Dispo { Tenter 'Get-PartitionSupportedSize' { $s = Get-PartitionSupportedSize -DiskNumber (Numero) -PartitionNumber 1 -ErrorAction Stop; "de $($s.SizeMin / 1MB) a $($s.SizeMax / 1MB) Mio" } }
function Taille($n) { Tenter "Resize-Partition $($n / 1MB) Mio" { Resize-Partition -DiskNumber (Numero) -PartitionNumber 1 -Size $n -ErrorAction Stop } }
function Dp($l) { Dire "  diskpart $l : $(Script "select disk $(Numero)", 'select partition 1', $l)" }

# menu du Gestionnaire de disques sur ce volume : elements actifs ou grises
function Menu($nom) {
    $m = Start-Process mmc.exe diskmgmt.msc -PassThru; $ligne = $null
    for ($k = 0; $k -lt 40 -and -not $ligne; $k++) { Start-Sleep 1; $w = [Windows.Automation.AutomationElement]::RootElement.FindFirst('Children', (New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::ProcessIdProperty), $m.Id)); if ($w) { foreach ($e in $w.FindAll('Descendants', $tout)) { if ($e.Current.Name -like '*(R:)*' -and $e.Current.BoundingRectangle.Width -gt 0) { $ligne = $e; break } } } }
    if (-not $ligne) { Dire "  menu, $nom : volume absent de la fenetre"; foreach ($d in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children', $tout)) { Dire "    $($d.Current.ClassName) $($d.Current.Name)" } }
    else {
        $null = [G]::ShowWindow([IntPtr]$w.Current.NativeWindowHandle, 3); $null = [G]::SetForegroundWindow([IntPtr]$w.Current.NativeWindowHandle); Start-Sleep 2; $r = $ligne.Current.BoundingRectangle
        $null = [G]::SetCursorPos([int]($r.X + [Math]::Min(20, $r.Width / 2)), [int]($r.Y + $r.Height / 2)); foreach ($x in 2, 4, 8, 16) { [G]::mouse_event($x, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 200 }; Start-Sleep 2
        $menus = [Windows.Automation.AutomationElement]::RootElement.FindAll('Descendants', (New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::ControlTypeProperty), ([Windows.Automation.ControlType]::MenuItem)))
        $l = @($menus | Where-Object { $_.Current.Name -match 'Volume|Drive Letter|Format|Mirror|Properties' } | ForEach-Object { "$($_.Current.Name) = $(if ($_.Current.IsEnabled) { 'ACTIF' } else { 'grise' })" }); Dire "  menu, $nom : $($l -join ' ; ')"
        $b = New-Object Drawing.Bitmap ([Windows.Forms.Screen]::PrimaryScreen.Bounds.Width), ([Windows.Forms.Screen]::PrimaryScreen.Bounds.Height); [Drawing.Graphics]::FromImage($b).CopyFromScreen(0, 0, 0, 0, $b.Size); $s = New-Object IO.MemoryStream; $b.Save($s, [Drawing.Imaging.ImageFormat]::Jpeg); Write-Host "IMAGE $($nom -replace '\W', '_') $([Convert]::ToBase64String($s.ToArray()))"
    }
    Stop-Process $m -Force -ErrorAction SilentlyContinue; Start-Sleep 1
}
# contenu du disque detache, lu par fatxtool avec une taille de volume donnee
function Hors($nom, $n) { $o = (& "$B\fatxtool.exe" -o 65536 -l $n $script:vhd check 2>&1 | Out-String) -replace '\s+', ' '; Dire "  $nom, lu comme $($n / 1MB) Mio : $o(code $LASTEXITCODE)" }
function Attacher2 { Disque attach $script:vhd; $null = Script "select disk $(Numero)", 'select partition 1', 'assign letter=R'; Start-Sleep 1 }

Dire "$([Environment]::OSVersion.Version), driver $Driver"; Degager
if ($Driver -eq 'normal') {
    Dire '===== sans driver'
    $img = "$W\v.img"; $z = [IO.File]::Create($img); $z.SetLength($PETIT); $z.Dispose(); $null = & "$B\fatxtool.exe" $img format fatx 32
    1..30 | ForEach-Object { [IO.File]::WriteAllBytes("$W\s", (Octets (500000 + $alea.Next(900000)))); $null = & "$B\fatxtool.exe" $img put "$W\s" "/f$_.bin" }
    Neuf 'raw'; $p = Partition; Dire "  place de la partition : $($p.Offset)"; Disque detach $vhd; $x = [IO.File]::OpenRead($img); $y = [IO.File]::OpenWrite($vhd); $y.Position = $p.Offset; $x.CopyTo($y); $x.Dispose(); $y.Dispose(); Hors 'avant' $PETIT; Attacher2; Etat 'depart'; Menu 'RAW'; Dispo
    Taille 500MB; Etat 'apres'; Disque detach $vhd; Hors 'agrandi' 500MB; Hors 'agrandi' 300MB; Attacher2
    Taille 300MB; Etat 'apres'; Disque detach $vhd; Hors 'taille d origine rendue' 300MB; Attacher2
    Taille 200MB; Etat 'apres'; Disque detach $vhd; Hors 'reduit' 200MB; Hors 'reduit' 300MB; Attacher2
    Dp 'extend size=100'; Etat 'apres'; Dp 'shrink querymax'; Dp 'shrink desired=100'; Etat 'apres'; Fini
}
foreach ($m in 'Root', 'TrustedPublisher') { certutil -addstore $m "$B\essai.cer" | Out-Null }
Copy-Item "$B\fatxfsd.sys", "$B\fatxvol.sys" "$env:SystemRoot\System32\drivers"; Copy-Item "$B\ufatx.dll" "$env:SystemRoot\System32"
sc.exe create fatxfsd type= filesys start= demand binPath= System32\drivers\fatxfsd.sys | Out-Null
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters'; New-Item -Force $k | Out-Null
New-ItemProperty $k Journal -PropertyType DWord -Value 2 -Force | Out-Null; New-ItemProperty $k JournalFile -PropertyType String -Value '\??\C:\sortie\driver.log' -Force | Out-Null
sc.exe start fatxfsd | Out-Null; Test 'chargement de fatxfsd.sys' ($LASTEXITCODE -eq 0) "code $LASTEXITCODE"
sc.exe create fatxvol type= kernel start= demand depend= fatxfsd binPath= System32\drivers\fatxvol.sys | Out-Null; sc.exe start fatxvol | Out-Null; Test 'chargement de fatxvol.sys' ($LASTEXITCODE -eq 0) "code $LASTEXITCODE"

foreach ($fs in 'FATX', 'XTAF', 'NTFS', 'FAT32', 'exFAT') {
    if ($Driver -ne 'normal' -and $fs -in 'NTFS', 'FAT32', 'exFAT') { continue }
    Dire "===== $fs, driver charge"; Neuf $fs
    if ($fs -in 'FATX', 'XTAF') { Dire "  formatage : erreur $([D]::Formater("\??\$V", $fs)), $(Format)"; $script:attendu = @{} } elseif ($fs -ne 'NTFS') { $null = cmd /c "format $V /FS:$fs /Q /Y /X /V:essai 2>&1" }
    Remplir; Etat 'depart'; Demandes 'preparation'
    Menu $fs; Demandes 'Gestionnaire de disques'
    Dispo; Demandes 'Get-PartitionSupportedSize'
    Taille 500MB; Etat 'apres'; Lisibles 'apres'; Demandes 'agrandir par Resize-Partition'
    Taille 250MB; Etat 'apres'; Lisibles 'apres'; Demandes 'reduire par Resize-Partition'
    Dp 'extend size=100'; Etat 'apres'; Lisibles 'apres'; Demandes 'agrandir par diskpart'
    Dp 'extend filesystem'; Demandes 'extend filesystem'
    Dp 'shrink querymax'; Dp 'shrink desired=60'; Etat 'apres'; Lisibles 'apres'; Demandes 'reduire par diskpart'
    if ($fs -in 'FATX', 'XTAF') { Disque detach $vhd; Attacher2; Etat 'disque rebranche'; Lisibles 'disque rebranche' }
    Fini
}
# un autre outil agrandit seulement la partition, volume monte
Dire '===== partition agrandie sous un volume FATX monte (IOCTL_DISK_GROW_PARTITION)'; Neuf 'force'
Dire "  formatage : erreur $([D]::Formater("\??\$V", 'FATX')), $(Format)"; $script:attendu = @{}; Remplir; $null = Demandes 'preparation'; $n = Numero
function Grandir([long]$d) { $i = New-Object byte[] 16; $i[0] = 1; [BitConverter]::GetBytes($d).CopyTo($i, 8); $e = [G]::Demander("\\.\PhysicalDrive$(Numero)", 0x7C0D0, $i); Dire "  IOCTL_DISK_GROW_PARTITION $($d / 1MB) Mio : erreur $e" }
Grandir 200MB; Etat 'apres'; Lisibles 'apres'; Demandes 'partition agrandie'
Dire "  FSCTL_EXTEND_VOLUME envoyee a la main : erreur $([G]::Demander("\\.\$V", 0x900F0, [BitConverter]::GetBytes([long](500MB / 512))))"; Demandes 'a la main'
Disque detach $vhd; Hors 'agrandi' 500MB; Hors 'agrandi' 300MB; Attacher2; Etat 'disque rebranche'; Lisibles 'disque rebranche'
Grandir (-200MB); Disque detach $vhd; Attacher2; Etat 'taille d origine rendue'; Lisibles 'taille d origine rendue'; Fini
Dire '===== disque de console'
Vhd "$B\images\disque.img" "$W\console.vhd"; $vhd = "$W\console.vhd"; Disque attach $vhd; Start-Sleep 5; $d = Get-Disk -Number (Numero); Dire "  disque : style $($d.PartitionStyle), partitions vues par Windows : $(@(Get-Partition -DiskNumber (Numero) -ErrorAction SilentlyContinue).Count), lettres : $(@(Lettres) -join ' ')"; Dire "  list volume : $(Script 'list volume')"; Fini
Dire "FIN : $ko echec(s)"; exit $ko
