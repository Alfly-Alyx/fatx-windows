# Parcours complet d'un volume abime, avec le VolFormat d'une branche donnee : evenement 55, question de VolFormat,
# fenetre de reparation de Windows, volume sain. Machine jetable de GitHub seulement, avec un Bureau.
# Usage : question.ps1 VolFormat-setup.exe fatx-for-windows-setup.exe
param($VolFormat, $Fatx)
$ErrorActionPreference = 'Continue'; $ko = 0; $W = 'C:\essai'; $B = 'C:\fatx-essai'; $f = "$env:ProgramFiles\FATX for Windows"; $deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name })
Add-Type -AssemblyName System.Drawing, System.Windows.Forms, UIAutomationClient, UIAutomationTypes
Add-Type -TypeDefinition 'using System; using System.Text; using System.Runtime.InteropServices; public static class Q {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, int m, IntPtr w, IntPtr l); [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern uint QueryDosDevice(string n, StringBuilder s, int t);
    public static string Nom(string l) { var s = new StringBuilder(500); QueryDosDevice(l, s, 500); return s.ToString(); } }'
$null = [Q]::SetProcessDPIAware(); $tout = [Windows.Automation.Condition]::TrueCondition
function Dire($t) { "$(Get-Date -Format HH:mm:ss) $t" }
function Test($nom, $ok, $detail = '') { if ($ok) { Dire "OK    $nom : $detail" } else { $script:ko++; Dire "ECHEC $nom : $detail" } }
function Lettres { @([IO.DriveInfo]::GetDrives() | Where-Object { $_.Name -notin $deja } | ForEach-Object { $_.Name.Substring(0, 2) }) }
function Attendre($n) { for ($i = 0; $i -lt 60; $i++) { $l = @(Lettres); if ($l.Count -eq $n) { break }; Start-Sleep -Milliseconds 250 }; $l }
function Sain($x) { "$(fsutil dirty query $x)" -match 'NOT Dirty' }
function Evenements($t) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55; StartTime = $t } -ErrorAction SilentlyContinue) }
function Disque($action, $vhd) { "select vdisk file=$vhd", "$action vdisk" | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; if ($LASTEXITCODE) { Dire "diskpart, $action : $LASTEXITCODE" } }
function Image($i, $action) { for ($k = 0; $k -lt 20; $k++) { $o = & "$f\fatxctl.exe" $action $i 2>&1; if (-not $LASTEXITCODE) { return }; Start-Sleep -Milliseconds 300 }; Dire "fatxctl $action : $o" }
# fenetres de VolFormat et de Windows
function Fenetres { foreach ($fen in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children', $tout)) { if ($fen.Current.ClassName -in '#32770', 'NativeHWNDHost') { $p = (Get-Process -Id $fen.Current.ProcessId -ErrorAction SilentlyContinue).ProcessName; if ($p -in 'VolRepair', 'explorer', 'dllhost') { [pscustomobject]@{ Programme = $p; Fenetre = $fen } } } } }
function Texte($d) { if ($d) { "$($d.Programme), $($d.Fenetre.Current.Name) : $(@($d.Fenetre.FindAll('Descendants', $tout) | ForEach-Object { $_.Current.Name } | Where-Object { $_ }) -join ' | ')" } else { 'aucune fenetre' } }
function Trouver($texte, $secondes = 25) { for ($k = 0; $k -lt 2 * $secondes; $k++) { foreach ($d in @(Fenetres)) { if ((Texte $d) -like $texte) { return $d } }; Start-Sleep -Milliseconds 500 } }
function Presser($d, $texte) { if ($d) { foreach ($e in $d.Fenetre.FindAll('Descendants', $tout)) { if ($e.Current.Name -like $texte -and $e.Current.NativeWindowHandle) { $null = [Q]::PostMessage([IntPtr]$e.Current.NativeWindowHandle, 0xF5, [IntPtr]0, [IntPtr]0); return } } }; Test "bouton $texte" $false 'absent' }
function Photo($nom, $d) {
    if (-not $d) { return }; Start-Sleep 1; $r = $d.Fenetre.Current.BoundingRectangle; $i = New-Object Drawing.Bitmap ([int]$r.Width), ([int]$r.Height)
    [Drawing.Graphics]::FromImage($i).CopyFromScreen([int]$r.X, [int]$r.Y, 0, 0, $i.Size); $m = New-Object IO.MemoryStream; $i.Save($m, [Drawing.Imaging.ImageFormat]::Png); "IMAGE $nom $([Convert]::ToBase64String($m.ToArray()))"
}
# de la question jusqu'au volume sain
function Reparer($nom, $x) {
    $d = Trouver '*Do you want to scan and fix*'; Test "$nom, question" ((Texte $d) -like "*($x)*") (Texte $d); Photo "$nom-question" $d
    Start-Sleep 6; $n = @(Fenetres).Count; Test "$nom, une seule question" ($n -eq 1) "$n"; Presser $d 'Scan and fix*'
    $d = Trouver '*Repair this drive*'; Test "$nom, fenetre de Windows" ([bool]$d) (Texte $d); Photo "$nom-reparer" $d; Presser $d 'Repair drive'
    $d = Trouver '*successfully*'; Test "$nom, resultat" ([bool]$d) (Texte $d); Photo "$nom-resultat" $d; Test "$nom, volume sain" (Sain $x) "$(fsutil dirty query $x)"
    Presser $d 'Close'; Start-Sleep 3; $n = @(Get-Process VolRepair -ErrorAction SilentlyContinue).Count; Test "$nom, plus aucun programme de VolFormat" ($n -eq 0) "$n"
}

New-Item -ItemType Directory -Force $W | Out-Null; "$([Environment]::OSVersion.Version)"
# un message de la machine de GitHub sur son fichier d'echange et sa console seraient devant
Get-Process SystemPropertiesPerformance -ErrorAction SilentlyContinue | Stop-Process -Force
foreach ($fen in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children', $tout)) { if ($fen.Current.ClassName -in 'ConsoleWindowClass', 'CASCADIA_HOSTING_WINDOW_CLASS') { $fen.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).SetWindowVisualState('Minimized') } }
Test 'installation de VolFormat' ((Start-Process $VolFormat /S -PassThru -Wait).ExitCode -eq 0); $t = Get-ScheduledTask -TaskPath '\VolFormat\' -TaskName Repair -ErrorAction SilentlyContinue; Test 'tache de VolFormat' ("$($t.State)" -eq 'Ready') "$($t.State)"
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0)
# image suivie d'un pied de VHD : taille, geometrie, somme de controle, identifiant
foreach ($n in 'disque', 'xtaf') {
    $p = [IO.File]::ReadAllBytes("$B\images\vhd.pied"); $t = (Get-Item "$B\images\$n.img").Length; $c = [int][Math]::Floor($t / 512 / 1008)
    for ($k = 0; $k -lt 8; $k++) { $p[47 - $k] = $p[55 - $k] = [byte](($t -shr (8 * $k)) -band 255) }; $p[56] = [byte]($c -shr 8); $p[57] = [byte]($c -band 255); [guid]::NewGuid().ToByteArray().CopyTo($p, 68)
    64..67 | ForEach-Object { $p[$_] = 0 }; $z = [uint32]0; foreach ($o in $p) { $z += $o }; $z = [BitConverter]::GetBytes([uint32]::MaxValue - $z); [Array]::Reverse($z); $z.CopyTo($p, 64)
    Copy-Item "$B\images\$n.img" "$W\$n.vhd"; $o = New-Object IO.FileStream "$W\$n.vhd", 'Append'; $o.Write($p, 0, 512); $o.Dispose()
}

Dire '===== disque a trois volumes, tous sains'
$t = Get-Date; Disque attach "$W\disque.vhd"; $l = @(Attendre 3); Test 'volumes' ($l.Count -eq 3) "$l"; $x = $l[1]
foreach ($y in $l) { $d = New-Object IO.DriveInfo $y; Test "type de lecteur $y" ($d.DriveType -in 'Fixed', 'Removable') "$($d.DriveType), $($d.DriveFormat), $([Q]::Nom($y))" }
Start-ScheduledTask -TaskPath '\VolFormat\' -TaskName Repair; Start-Sleep 8; Test 'rien demande' (@(Fenetres).Count -eq 0 -and (Evenements $t).Count -eq 0) (Texte @(Fenetres)[0])
Dire "===== $x abime en cours d'usage"
$t = Get-Date; $null = fsutil dirty set $x; Reparer 'usage' $x
$e = @(Evenements $t); $n = @($e | ForEach-Object { $_.Properties } | ForEach-Object { "$($_.Value)" }); Test 'evenement 55 au nom de la lettre' ($e.Count -eq 1 -and $n -ccontains [Q]::Nom($x)) "$($e.Count), $($n -join ' '), $([Q]::Nom($x))"; $e | ForEach-Object { Dire "  $($_.Message)" }
Dire "===== $x abime, question refusee, disque debranche puis rebranche"
$null = fsutil dirty set $x; $d = Trouver '*Do you want to scan and fix*'; Presser $d 'Continue*'; Start-Sleep 2; Test 'refus : toujours abime' (-not (Sain $x)) (Texte $d)
Disque detach "$W\disque.vhd"; $null = Attendre 0; Disque attach "$W\disque.vhd"; $l = @(Attendre 3); $a = @($l | Where-Object { -not (Sain $_) }); Test 'un seul volume abime' ($a.Count -eq 1) "$a sur $l"
Reparer 'branchement' $a[0]; Disque detach "$W\disque.vhd"; $null = Attendre 0

Dire '===== disque Xbox 360, chaine de fichier coupee, trouvee en lisant'
Disque attach "$W\xtaf.vhd"; $x = @(Attendre 1)[0]; $o = New-Object byte[] 700000; [IO.File]::WriteAllBytes("$x\coupe.bin", $o); [IO.File]::WriteAllText("$x\intact.txt", 'intact'); Disque detach "$W\xtaf.vhd"; $null = Attendre 0
$b = [IO.File]::ReadAllBytes("$W\xtaf.vhd"); $p = [Text.Encoding]::GetEncoding(28591).GetString($b).IndexOf('coupe.bin', [StringComparison]::Ordinal) - 2; $c = [int]$b[$p + 0x2E] * 256 + $b[$p + 0x2F]
$b[4096 + 2 * $c] = 0; $b[4097 + 2 * $c] = 0; [IO.File]::WriteAllBytes("$W\xtaf.vhd", $b); Disque attach "$W\xtaf.vhd"; $x = @(Attendre 1)[0]; Test 'pas encore vu' (Sain $x) "cluster $c, $((New-Object IO.DriveInfo $x).DriveType)"
try { $null = [IO.File]::ReadAllBytes("$x\coupe.bin"); $o = 'lu' } catch { $o = "$($_.Exception.InnerException.Message)" }; Dire "  lecture : $o"
Reparer 'xbox360' $x; Test 'autre fichier intact' ((Get-Content "$x\intact.txt") -eq 'intact'); Disque detach "$W\xtaf.vhd"; $null = Attendre 0
Dire '===== disque Xbox 360, dossier racine coupe'
$b = [IO.File]::ReadAllBytes("$W\xtaf.vhd"); $b[4098] = 0; $b[4099] = 0; [IO.File]::WriteAllBytes("$W\xtaf.vhd", $b); Disque attach "$W\xtaf.vhd"; $x = @(Attendre 1)[0]
Reparer 'racine' $x; Test 'fichier intact, racine reparee' ((Get-Content "$x\intact.txt") -eq 'intact'); [IO.File]::WriteAllText("$x\apres.txt", 'apres'); Disque detach "$W\xtaf.vhd"; $null = Attendre 0

Dire '===== image attachee par fatxctl'
Copy-Item "$B\images\xtaf.img" "$W\x.img"; Image "$W\x.img" attacher; $x = @(Attendre 1)[0]; $null = fsutil dirty set $x; Reparer 'image' $x; Image "$W\x.img" detacher
Dire "FIN : $ko echec(s)"; exit $ko
