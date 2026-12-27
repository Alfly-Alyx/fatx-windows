# Essai du programme d'installation sur une machine Windows de GitHub, sans ajouter le certificat d'essai a la main.
$ErrorActionPreference = 'Continue'; $ko = 0; $f = "$env:ProgramFiles\OpenFATX"; $vf = 'HKLM:\SOFTWARE\VolFormat\FileSystems'
function Test($nom, $ok, $detail = '') { if ($ok) { "OK    $nom $detail" } else { $script:ko++; "ECHEC $nom $detail" } }
function Lettres { @([IO.DriveInfo]::GetDrives() | Where-Object { $_.Name -notin $deja } | ForEach-Object { $_.Name.Substring(0, 2) }) }
$deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name })
$p = Start-Process C:\paquet\openfatx-setup.exe /S -PassThru -Wait; Test 'installation silencieuse' ($p.ExitCode -eq 0) "code $($p.ExitCode)"
foreach ($n in 'openfatx', 'fatxvol') { $s = Get-CimInstance Win32_SystemDriver -Filter "Name='$n'"; Test "service $n" ($s.State -eq 'Running' -and $s.StartMode -eq 'System') "$($s.State) $($s.StartMode)" }
$t = Get-ScheduledTask -TaskPath '\OpenFATX\' -TaskName Optimisation -ErrorAction SilentlyContinue; Test 'tache planifiee' ($t -and $t.State -ne 'Disabled') "$($t.State)"
Test 'VolFormat installe' (Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat')
Test 'entrees FATX et XTAF dans VolFormat' ((Test-Path "$vf\FATX") -and (Test-Path "$vf\XTAF"))
Copy-Item C:\openfatx\images\xtaf.img C:\x.img; (Get-Item C:\x.img).IsReadOnly = $false
$o = & "$f\fatxctl.exe" attacher C:\x.img 2>&1; for ($i = 0; $i -lt 40 -and -not (Lettres); $i++) { Start-Sleep -Milliseconds 250 }; $l = @(Lettres)
Test 'volume monte apres l''installation' ($l.Count -eq 1) "$o $l"
if ($l) { [IO.File]::WriteAllText("$($l[0])\essai.txt", 'ok'); Test 'ecriture' ((Get-Content "$($l[0])\essai.txt") -eq 'ok') }
$o = Start-ScheduledTask -TaskPath '\OpenFATX\' -TaskName Optimisation 2>&1; Start-Sleep 5; "  etat : $((Get-ScheduledTask -TaskPath '\OpenFATX\' -TaskName Optimisation).State)"; $i = Get-ScheduledTaskInfo -TaskPath '\OpenFATX\' -TaskName Optimisation; Test 'tache lancee' ($i.LastTaskResult -eq 0) "resultat $($i.LastTaskResult) $o"
"evenements : $((Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'OpenFATX' } -ErrorAction SilentlyContinue | ForEach-Object { $_.Properties[0].Value }) -join ' | ')"
for ($k = 0; $k -lt 20; $k++) { $o = & "$f\fatxctl.exe" detacher C:\x.img 2>&1; if (-not $LASTEXITCODE) { break }; Start-Sleep -Milliseconds 500 }; Test 'detacher' ($LASTEXITCODE -eq 0) "$o"
$p = Start-Process C:\paquet\openfatx-setup.exe /S -PassThru -Wait; Test 'installation par-dessus' ($p.ExitCode -eq 0) "code $($p.ExitCode)"
$p = Start-Process "$f\Uninstall.exe" "/S _?=$f" -PassThru -Wait; Start-Sleep 2; Test 'desinstallation' ($p.ExitCode -eq 0) "code $($p.ExitCode)"
Test 'entrees VolFormat retirees' (-not (Test-Path "$vf\FATX") -and -not (Test-Path "$vf\XTAF"))
Test 'tache retiree' (-not (Get-ScheduledTask -TaskPath '\OpenFATX\' -ErrorAction SilentlyContinue))
Test 'VolFormat garde' (Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat')
"reste : $((Get-ChildItem $f -ErrorAction SilentlyContinue).Name -join ' ') ; $((sc.exe query openfatx) -join ' ')"
"FIN : $ko echec(s)"; exit [int]($ko -gt 0)
