# Fonctions communes a reparation.ps1, chiffre.ps1 et bitlocker.ps1 : fenetre de reparation de Windows. Machine jetable de GitHub
# seulement, avec un Bureau.
$ErrorActionPreference = 'Continue'; $ko = 0; $W = 'C:\essai'; $B = 'C:\fatx-essai'; $f = "$env:ProgramFiles\FATX for Windows"; $deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name })
Add-Type -AssemblyName System.Drawing, System.Windows.Forms, UIAutomationClient, UIAutomationTypes
Add-Type -TypeDefinition 'using System; using System.Text; using System.Runtime.InteropServices; public static class Q {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, int m, IntPtr w, IntPtr l); [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern uint QueryDosDevice(string n, StringBuilder s, int t);
    public static string Nom(string l) { var s = new StringBuilder(500); QueryDosDevice(l, s, 500); return s.ToString(); } }'
$null = [Q]::SetProcessDPIAware(); $tout = [Windows.Automation.Condition]::TrueCondition
New-Item -ItemType Directory -Force $W, C:\sortie | Out-Null
# aussi dans un fichier, que suivi.ps1 recopie : un ecran bleu detruit le journal de la tache
function Dire($t) { $t = "$(Get-Date -Format HH:mm:ss) $t"; Write-Host $t; $s = New-Object IO.FileStream 'C:\sortie\journal.txt', 'Append', 'Write', 'ReadWrite', 4096, 'WriteThrough'; $o = [Text.Encoding]::UTF8.GetBytes("$t`r`n"); $s.Write($o, 0, $o.Length); $s.Dispose() }
function Test($nom, $ok, $detail = '') { if ($ok) { Dire "OK    $nom : $detail" } else { $script:ko++; Dire "ECHEC $nom : $detail" } }
function Lettres { @([IO.DriveInfo]::GetDrives() | Where-Object { $_.Name -notin $deja } | ForEach-Object { $_.Name.Substring(0, 2) }) }
function Attendre($n) { for ($i = 0; $i -lt 60; $i++) { $l = @(Lettres); if ($l.Count -eq $n) { break }; Start-Sleep -Milliseconds 250 }; $l }
function Sain($x) { "$(fsutil dirty query $x)" -match 'NOT Dirty' }
function Evenements($t) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55; StartTime = $t } -ErrorAction SilentlyContinue) }
function Disque($action, $vhd) { "select vdisk file=$vhd", "$action vdisk" | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; if ($LASTEXITCODE) { Dire "diskpart, $action : $LASTEXITCODE" } }
function Image($i, $action) { for ($k = 0; $k -lt 20; $k++) { $o = & "$f\fatxctl.exe" $action $i 2>&1; if (-not $LASTEXITCODE) { return }; Start-Sleep -Milliseconds 300 }; Dire "fatxctl $action : $o" }
function Attacher($vhd, $n) { Disque attach $vhd; @(Attendre $n) }
# fenetres de Windows ; la page des proprietes appartient a ce programme
function Fenetres { foreach ($fen in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children', $tout)) { if ($fen.Current.ClassName -in '#32770', 'NativeHWNDHost') { $p = (Get-Process -Id $fen.Current.ProcessId -ErrorAction SilentlyContinue).ProcessName; if ($p -in 'powershell', 'explorer', 'dllhost') { [pscustomobject]@{ Programme = $p; Fenetre = $fen } } } } }
function Texte($d) { if ($d) { "$($d.Programme), $($d.Fenetre.Current.Name) : $(@($d.Fenetre.FindAll('Descendants', $tout) | ForEach-Object { $_.Current.Name } | Where-Object { $_ }) -join ' | ')" } else { 'aucune fenetre' } }
function Trouver($texte, $secondes = 25) { for ($k = 0; $k -lt 2 * $secondes; $k++) { foreach ($d in @(Fenetres)) { if ((Texte $d) -like $texte) { return $d } }; Start-Sleep -Milliseconds 500 } }
function Presser($d, $texte) { if ($d) { foreach ($e in $d.Fenetre.FindAll('Descendants', $tout)) { if ($e.Current.Name -like $texte -and $e.Current.NativeWindowHandle) { $null = [Q]::PostMessage([IntPtr]$e.Current.NativeWindowHandle, 0xF5, [IntPtr]0, [IntPtr]0); return } } }; Test "bouton $texte" $false 'absent' }
function Photo($nom, $d) {
    if (-not $d) { return }; Start-Sleep 1; $r = $d.Fenetre.Current.BoundingRectangle; $i = New-Object Drawing.Bitmap ([int]$r.Width), ([int]$r.Height)
    [Drawing.Graphics]::FromImage($i).CopyFromScreen([int]$r.X, [int]$r.Y, 0, 0, $i.Size); $m = New-Object IO.MemoryStream; $i.Save($m, [Drawing.Imaging.ImageFormat]::Png); "IMAGE $nom $([Convert]::ToBase64String($m.ToArray()))"
}
function Fermer($d) { if ($d) { try { $null = [Q]::PostMessage([IntPtr]$d.Fenetre.Current.NativeWindowHandle, 0x10, [IntPtr]0, [IntPtr]0) } catch { } } }
# Comme un utilisateur : proprietes du lecteur, onglet Tools, bouton Check, puis la fenetre de reparation de Windows
$coquille = New-Object -ComObject Shell.Application
function Reparer($nom, $x) {
    Test "$nom, abime" (-not (Sain $x)) "$(fsutil dirty query $x)"
    $coquille.NameSpace(17).ParseName("$x\").InvokeVerb('properties'); $page = Trouver "*($x)*Tools*"; Test "$nom, proprietes" ([bool]$page) (Texte $page)
    if (-not $page) { @(Fenetres) | ForEach-Object { Dire "  $(Texte $_)" }; return }
    foreach ($e in $page.Fenetre.FindAll('Descendants', $tout)) { if ($e.Current.Name -eq 'Tools' -and $e.Current.ControlType -eq [Windows.Automation.ControlType]::TabItem) { $e.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select(); break } }
    Start-Sleep 2; Presser $page '*Check'
    $d = Trouver '*Repair this drive*'; Test "$nom, fenetre de Windows" ([bool]$d) (Texte $d); Photo "$nom-reparer" $d; if (-not $d) { @(Fenetres) | ForEach-Object { Dire "  $(Texte $_)" } }; Presser $d 'Repair drive'
    $d = Trouver '*successfully*'; Test "$nom, resultat" ([bool]$d) (Texte $d); Photo "$nom-resultat" $d; Test "$nom, volume sain" (Sain $x) "$(fsutil dirty query $x)"
    if ($d) { Presser $d 'Close' }; Fermer $page; Start-Sleep 2
}
# un message de la machine de GitHub sur son fichier d'echange et sa console seraient devant
function Degager {
    Get-Process SystemPropertiesPerformance -ErrorAction SilentlyContinue | Stop-Process -Force
    foreach ($fen in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children', $tout)) { if ($fen.Current.ClassName -in 'ConsoleWindowClass', 'CASCADIA_HOSTING_WINDOW_CLASS') { $fen.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).SetWindowVisualState('Minimized') } }
}
# image suivie d'un pied de VHD : taille, geometrie, somme de controle, identifiant
function Vhd($image, $vhd) {
    $p = [IO.File]::ReadAllBytes("$B\images\vhd.pied"); $t = (Get-Item $image).Length; $c = [int][Math]::Floor($t / 512 / 1008)
    for ($k = 0; $k -lt 8; $k++) { $p[47 - $k] = $p[55 - $k] = [byte](($t -shr (8 * $k)) -band 255) }; $p[56] = [byte]($c -shr 8); $p[57] = [byte]($c -band 255); [guid]::NewGuid().ToByteArray().CopyTo($p, 68)
    64..67 | ForEach-Object { $p[$_] = 0 }; $z = [uint32]0; foreach ($o in $p) { $z += $o }; $z = [BitConverter]::GetBytes([uint32]::MaxValue - $z); [Array]::Reverse($z); $z.CopyTo($p, 64)
    Copy-Item $image $vhd; $o = New-Object IO.FileStream $vhd, 'Append'; $o.Write($p, 0, 512); $o.Dispose()
}
# Installation a la main : les commandes du README, telles quelles. Bloc(titre, debut) rend celles du premier bloc qui suit ce texte.
function Bloc($apres) { $t = [IO.File]::ReadAllText("$PSScriptRoot\README.md") -replace "`r", ''; $s = [StringComparison]::Ordinal; $k = $t.IndexOf($apres, $s); if ($k -lt 0) { throw "README : $apres" }; $k = $t.IndexOf('```bat', $k, $s) + 7; $t.Substring($k, $t.IndexOf('```', $k, $s) - $k).Trim().Split("`n") }
function Lancer-Bloc($nom, $apres) { $m = @(); Push-Location $PSScriptRoot; foreach ($c in (Bloc $apres)) { Set-Content C:\ligne.cmd "@$c" -Encoding ascii; $o = cmd /c C:\ligne.cmd 2>&1; if ($LASTEXITCODE) { $m += "$c : $LASTEXITCODE, $o" } }; Pop-Location; Test $nom (-not $m) "$(@(Bloc $apres).Count) commandes $($m -join ' | ')" }
$vfu = 'https://github.com/Alfly-Alyx/VolFormat/releases/download/v1.1/VolFormat-setup.exe'; $vfs = 'CD63AB86BC045ABC18FAC3C3B4C89A22DEC5D07DE55866503B1B6A923E92E166'
function VolFormat { curl.exe -sSfL -o C:\vf.exe $vfu; $h = (Get-FileHash C:\vf.exe).Hash; if ($h -ne $vfs) { Test 'telechargement de VolFormat 1.1' $false $h; return }; $p = Start-Process C:\vf.exe /S -PassThru -Wait; Test 'VolFormat 1.1' ($p.ExitCode -eq 0 -and (Test-Path C:\Windows\System32\uraw.dll)) "code $($p.ExitCode)" }
# plusieurs essais a la suite sur une machine (suite.ps1) : deja installe par le premier
function Poser { if (Get-Service fatxvol -ErrorAction SilentlyContinue | Where-Object Status -eq Running) { Dire 'driver deja installe par l''essai precedent'; return }; VolFormat; Lancer-Bloc 'driver installe a la main' '## Installation'; Lancer-Bloc 'entrees de VolFormat' '3. To format' }
