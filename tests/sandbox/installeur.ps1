# Essai du programme d'installation sur une machine Windows de GitHub, sans ajouter le certificat d'essai a la main.
. "$PSScriptRoot\fenetres.ps1"
$ErrorActionPreference = 'Continue'; $ko = 0; $f = "$env:ProgramFiles\FATX for Windows"; $vf = 'HKLM:\SOFTWARE\VolFormat\FileSystems'
function Test($nom, $ok, $detail = '') { if ($ok) { "OK    $nom $detail" } else { $script:ko++; "ECHEC $nom $detail" } }
function Lettres { @([IO.DriveInfo]::GetDrives() | Where-Object { $_.Name -notin $deja } | ForEach-Object { $_.Name.Substring(0, 2) }) }
$deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name })
# une version precedente, du temps du nom OpenFATX, installee mais pas chargee
$d = "$env:SystemRoot\System32\drivers"; $a = "$env:ProgramFiles\OpenFATX"; $sv = 'HKLM:\SYSTEM\CurrentControlSet\Services'; Set-Content "$d\openfatx.sys" x
sc.exe create openfatx type= filesys start= demand binPath= \SystemRoot\System32\drivers\openfatx.sys | Out-Null; sc.exe create fatxvol type= kernel start= demand depend= openfatx binPath= \SystemRoot\System32\drivers\fatxvol.sys | Out-Null
New-Item -Force "$sv\openfatx\Parameters" | Out-Null; New-ItemProperty "$sv\openfatx\Parameters" TrimIdle -PropertyType DWord -Value 7 | Out-Null
schtasks /Create /F /SC ONCE /ST 00:00 /TN 'OpenFATX\Optimisation' /TR cmd.exe | Out-Null; New-Item -ItemType Directory -Force $a | Out-Null; 'fatxctl.exe', 'Uninstall.exe' | ForEach-Object { Set-Content "$a\$_" x }
$cv = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat'; function Version { (Get-ItemProperty $cv -ErrorAction SilentlyContinue).DisplayVersion }
# un fichier telecharge qui n'a pas l'empreinte prevue n'est pas execute
New-Item -ItemType Directory C:\refus | Out-Null; $o = & C:\fatx-essai\volformat-refus.exe C:\refus 2>&1; Test 'mauvaise empreinte : VolFormat pas execute' ($LASTEXITCODE -eq 4 -and -not (Version) -and -not (Get-ChildItem C:\refus)) "code $LASTEXITCODE, $o"
# une version sans le chkdsk commun est mise a jour ; si le fichier est refuse, elle reste
curl.exe -sSfL -o C:\vf101.exe https://github.com/Alfly-Alyx/VolFormat/releases/download/v1.0.1/VolFormat-setup.exe; $null = Start-Process C:\vf101.exe /S -PassThru -Wait; Test 'VolFormat 1.0.1 en place' ((Version) -like '1.0*') (Version)
$o = & C:\fatx-essai\volformat-refus.exe C:\refus 2>&1; Test 'mauvaise empreinte : ancienne version gardee' ($LASTEXITCODE -eq 0 -and (Version) -like '1.0*') "code $LASTEXITCODE, $(Version), $o"
$p = Start-Process C:\paquet\fatx-for-windows-setup.exe /S -PassThru -Wait; Test 'installation silencieuse' ($p.ExitCode -eq 0) "code $($p.ExitCode)"
Test 'VolFormat mis a jour, chkdsk commun present' ((Version) -eq '1.1' -and (Test-Path C:\Windows\System32\uraw.dll)) (Version)
sc.exe query openfatx | Out-Null; Test 'ancien driver retire' ($LASTEXITCODE -eq 1060 -and -not (Test-Path "$d\openfatx.sys") -and -not (Test-Path $a) -and -not (Get-ScheduledTask -TaskPath '\OpenFATX\' -ErrorAction SilentlyContinue)) "sc : $LASTEXITCODE"
Test 'texte de l''evenement 55' ((Get-ItemProperty "$sv\EventLog\System\fatxfsd" -ErrorAction SilentlyContinue).EventMessageFile -like '*IoLogMsg.dll')
Test 'reglages repris' ((Get-ItemProperty "$sv\fatxfsd\Parameters" -ErrorAction SilentlyContinue).TrimIdle -eq 7 -and "$((Get-ItemProperty "$sv\fatxvol").DependOnService)" -eq 'fatxfsd')
foreach ($n in 'fatxfsd', 'fatxvol') { $s = Get-CimInstance Win32_SystemDriver -Filter "Name='$n'"; Test "service $n" ($s.State -eq 'Running' -and $s.StartMode -eq 'System') "$($s.State) $($s.StartMode)" }
$t = Get-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Optimize -ErrorAction SilentlyContinue; Test 'tache planifiee' ($t -and $t.State -ne 'Disabled') "$($t.State)"
$t = Get-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Alert -ErrorAction SilentlyContinue; Test 'tache d''alerte' ($t -and $t.State -ne 'Disabled') "$($t.State)"
Test 'VolFormat installe' (Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat')
Test 'entrees FATX et XTAF dans VolFormat' ((Test-Path "$vf\FATX") -and (Test-Path "$vf\XTAF") -and (Get-ItemProperty "$vf\..\Checkers\FATX" -ErrorAction SilentlyContinue).Signatures -eq '0:46415458 0:58544146')
Copy-Item C:\fatx-essai\images\xtaf.img C:\x.img; (Get-Item C:\x.img).IsReadOnly = $false
$o = & "$f\fatxctl.exe" attacher C:\x.img 2>&1; for ($i = 0; $i -lt 40 -and -not (Lettres); $i++) { Start-Sleep -Milliseconds 250 }; $l = @(Lettres)
Test 'volume monte apres l''installation' ($l.Count -eq 1) "$o $l"
if ($l) { [IO.File]::WriteAllText("$($l[0])\essai.txt", 'ok'); Test 'ecriture' ((Get-Content "$($l[0])\essai.txt") -eq 'ok'); $n = (New-Object IO.DriveInfo $l[0]).DriveFormat; Test 'DLL cherchee par la fenetre de reparation de Windows' (Test-Path "C:\Windows\System32\U$n.dll") "U$n.dll" }
# comme le futur defrag.com de VolFormat : les commandes inscrites dans le registre, sur notre volume puis sur C:
$k = Get-ItemProperty "$vf\..\Checkers\FATX"; $env:FATX_ESSAI = 'hdd'      # une image ne dit pas si elle est un SSD, et n'accepte pas forcement TRIM
foreach ($n in 'OptimizeAnalyze', 'OptimizeArguments', 'OptimizeTrim', 'OptimizeDefrag') { $o = & $k.OptimizeProgram ($k.$n.Replace('%1', $l[0]).Split(' ')) 2>&1; Test $n ($LASTEXITCODE -eq 0 -or ($n -eq 'OptimizeTrim' -and $LASTEXITCODE -eq 1)) "code $LASTEXITCODE, $o"; $o = & $k.OptimizeProgram ($k.$n.Replace('%1', 'C:').Split(' ')) 2>&1; Test "$n refuse C:" ($LASTEXITCODE -ne 0) "code $LASTEXITCODE, $o" }
Remove-Item Env:FATX_ESSAI
# la maintenance de Windows peut deja l'avoir mise en attente : une seconde demande serait alors refusee (0x800710E0)
Stop-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Optimize
$o = Start-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Optimize 2>&1; Start-Sleep 5; "  etat : $((Get-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Optimize).State)"; $i = Get-ScheduledTaskInfo -TaskPath '\FATX for Windows\' -TaskName Optimize; Test 'tache lancee' ($i.LastTaskResult -eq 0) "resultat $($i.LastTaskResult) $o"
"evenements : $((Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'FATX for Windows' } -ErrorAction SilentlyContinue | ForEach-Object { $_.Properties[0].Value }) -join ' | ')"
for ($k = 0; $k -lt 20; $k++) { $o = & "$f\fatxctl.exe" detacher C:\x.img 2>&1; if (-not $LASTEXITCODE) { break }; Start-Sleep -Milliseconds 500 }; Test 'detacher' ($LASTEXITCODE -eq 0) "$o"
# la tache d'alerte, comme a l'ouverture de session : elle finit, avec ou sans explorateur
$q = [Diagnostics.Stopwatch]::StartNew(); Start-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Alert; Start-Sleep 2; while ($q.Elapsed.TotalSeconds -lt 200 -and (Get-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Alert).State -eq 'Running') { Start-Sleep 1 }
$i = Get-ScheduledTaskInfo -TaskPath '\FATX for Windows\' -TaskName Alert; Test 'tache d''alerte lancee' ($i.LastTaskResult -eq 0) "resultat $($i.LastTaskResult), $([int]$q.Elapsed.TotalSeconds) s, explorateur : $(@(Get-Process explorer -ErrorAction SilentlyContinue).Count)"
# la fenetre, comme un utilisateur. En francais : vue, puis annulee
Degager; $exe = 'C:\paquet\fatx-for-windows-setup.exe'
$p = Start-Process C:\paquet\fatx-for-windows-setup-fr.exe -PassThru; $null = $p.Handle; $d = Trouver '*Choisissez*'; Test 'fenetre en francais' ((Texte $d) -like '*FATX for Windows 0.1*Pilote*Documentation du pilote*VolFormat (utilitaire de formatage)*FATX, XTAF, NTFS*Documentation de VolFormat*') (Texte $d); Photo 'installateur-fr' $d
Presser $d 'Annuler'; $null = $p.WaitForExit(15000); Test 'annuler' ($p.HasExited -and $p.ExitCode -eq 1) "code $($p.ExitCode)"
function Case($d, $nom) { $e = @($d.Fenetre.FindAll('Descendants', $tout) | Where-Object { $_.Current.Name -eq $nom })[0]; "$($e.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Current.ToggleState) $($e.Current.IsEnabled)" }
# le driver deja charge est remplace au redemarrage : un message le dit
function Redemarrage { $d = Trouver '*next restart*' 90; Test 'message : prochain demarrage' ([bool]$d) (Texte $d); Presser $d 'OK' }
function Finir { $d = Trouver '*Completed*' 30; Test 'installation finie' ([bool]$d) (Texte $d); Presser $d 'Close'; $null = $p.WaitForExit(15000); Test 'code de la fenetre' ($p.HasExited -and $p.ExitCode -eq 0) "code $($p.ExitCode)" }
# case decochee : VolFormat n'est pas installe, le driver l'est
$n = (Get-ItemProperty $cv).UninstallString.Trim('"'); $null = Start-Process $n /S -PassThru -Wait; for ($k = 0; $k -lt 40 -and (Version); $k++) { Start-Sleep -Milliseconds 500 }; Test 'VolFormat desinstalle' (-not (Version)) (Version)
$p = Start-Process $exe -PassThru; $null = $p.Handle; $d = Trouver '*Choose what*'; Test 'fenetre en anglais' ((Texte $d) -like '*FATX for Windows 0.1*Driver*Driver documentation*VolFormat (formatting utility)*FATX, XTAF, NTFS*VolFormat documentation*') (Texte $d); Photo 'installateur-en' $d
Test 'cases' ((Case $d 'Driver') -eq 'On False' -and (Case $d 'VolFormat (formatting utility)') -eq 'On True') "$(Case $d 'Driver'), $(Case $d 'VolFormat (formatting utility)')"
Presser $d 'Driver documentation*'; Presser $d 'VolFormat documentation*'; Start-Sleep 6; $c = "$(@(Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like '*github.com/Alfly-Alyx*' }).CommandLine)"; Test 'liens' ($c -like '*fatx-windows/blob/main/README.md*' -and $c -like '*VolFormat/blob/main/README.md*') $c.Substring(0, [Math]::Min(400, $c.Length))
Get-Process msedge -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Presser $d 'VolFormat (formatting*'; Start-Sleep 1; Test 'case decochee' ((Case $d 'VolFormat (formatting utility)') -eq 'Off True'); Presser $d 'Install'; Redemarrage; Finir
Test 'case decochee : VolFormat absent, aucune entree, driver installe' (-not (Version) -and -not (Test-Path "$vf\FATX") -and -not (Test-Path "$vf\..\Checkers\FATX") -and (Test-Path "$f\fatxctl.exe")) (Version)
# sans acces a GitHub : un message a la fin, le driver reste installe
$hosts = 'C:\Windows\System32\drivers\etc\hosts'; $avant = [IO.File]::ReadAllBytes($hosts); Add-Content $hosts "`r`n127.0.0.1 github.com"; ipconfig /flushdns | Out-Null
$p = Start-Process $exe -PassThru; $null = $p.Handle; $d = Trouver '*Choose what*'; Presser $d 'Install'; Redemarrage; $d = Trouver '*could not be installed or updated*OK*' 90; Test 'message : VolFormat pas installe' ([bool]$d) (Texte $d); Photo 'installateur-message' $d; Presser $d 'OK'; Finir
Test 'sans GitHub : driver installe, aucune entree' (-not (Version) -and -not (Test-Path "$vf\FATX") -and (Test-Path "$f\fatxctl.exe")) (Version)
[IO.File]::WriteAllBytes($hosts, $avant); ipconfig /flushdns | Out-Null
# de nouveau avec VolFormat ; /NOVOLFORMAT le laisse s'il est deja la, et garde nos entrees
$p = Start-Process $exe /S -PassThru -Wait; Test 'VolFormat revenu' ($p.ExitCode -eq 0 -and (Version) -eq '1.1' -and (Test-Path "$vf\FATX")) "code $($p.ExitCode), $(Version)"
$p = Start-Process $exe '/S /NOVOLFORMAT' -PassThru -Wait; Test 'sans VolFormat, deja present : entrees gardees' ($p.ExitCode -eq 0 -and (Version) -eq '1.1' -and (Test-Path "$vf\FATX") -and (Test-Path "$vf\..\Checkers\FATX")) "code $($p.ExitCode), $(Version)"
$u = (Get-Item C:\Windows\System32\uraw.dll).LastWriteTime; Set-ItemProperty $cv DisplayVersion 1.10.2
$p = Start-Process C:\paquet\fatx-for-windows-setup.exe /S -PassThru -Wait; Test 'installation par-dessus' ($p.ExitCode -eq 0) "code $($p.ExitCode)"; Test 'VolFormat plus recent laisse' ((Version) -eq '1.10.2' -and (Get-Item C:\Windows\System32\uraw.dll).LastWriteTime -eq $u) (Version)
# mise a jour avec le driver charge : ce qui attend le redemarrage doit remplacer nos fichiers, jamais les supprimer
$cle = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager'; $attente = 'HKLM:\SOFTWARE\FATX for Windows (uninstalled)'
function EnAttente { $o = @((Get-ItemProperty $cle -ErrorAction SilentlyContinue).PendingFileRenameOperations); for ($k = 0; $k + 1 -lt $o.Count; $k += 2) { if ($o[$k] -match 'fatx') { "$(Split-Path $o[$k] -Leaf) > $(if ($o[$k + 1]) { Split-Path $o[$k + 1] -Leaf } else { 'supprime' })" } } }
function Marques { @('fatxfsd', 'fatxvol' | Where-Object { (Get-ItemProperty "$sv\$_" -ErrorAction SilentlyContinue).DeleteFlag -eq 1 }) }
$o = @(EnAttente); Test 'mise a jour : drivers remplaces au redemarrage' (($o -like 'fatxfsd.sys.nouveau > fatxfsd.sys') -and ($o -like 'fatxvol.sys.nouveau > fatxvol.sys')) "$($o -join ', ')"
Test 'mise a jour : aucun de nos fichiers ni services supprime au redemarrage' (-not ($o -match '^(fatxfsd\.sys|fatxvol\.sys|ufatx\.dll) > supprime') -and -not (Marques) -and -not (Test-Path $attente)) "$(Marques)"
$p = Start-Process "$f\Uninstall.exe" "/S _?=$f" -PassThru -Wait; Start-Sleep 2; Test 'desinstallation' ($p.ExitCode -eq 0) "code $($p.ExitCode)"
Test 'entrees VolFormat retirees' (-not (Test-Path "$vf\..\Checkers\FATX") -and -not (Test-Path "$vf\FATX") -and -not (Test-Path "$vf\XTAF"))
Test 'tache retiree' (-not (Get-ScheduledTask -TaskPath '\FATX for Windows\' -ErrorAction SilentlyContinue))
Test 'texte de l''evenement 55 retire' (-not (Test-Path "$sv\EventLog\System\fatxfsd"))
Test 'DLL de reparation retiree' (-not (Test-Path 'C:\Windows\System32\ufatx.dll'))
# reinstaller sans redemarrer : Windows supprimerait au demarrage ce qui vient d'etre installe
"desinstallation, en attente : $(@(EnAttente) -join ', ') ; services marques : $(Marques)"; Test 'attente du redemarrage notee' ((Get-ItemProperty $attente -ErrorAction SilentlyContinue).Restart -eq 1)
function Refus($nom) { $p = Start-Process C:\paquet\fatx-for-windows-setup.exe /S -PassThru -Wait; Test "reinstallation sans redemarrer refusee, $nom" ($p.ExitCode -eq 7 -and -not (Test-Path "$f\fatxctl.exe") -and -not (Test-Path C:\Windows\System32\ufatx.dll)) "code $($p.ExitCode), marques : $(Marques)" }
Refus 'apres la desinstallation'
'fatxfsd', 'fatxvol' | ForEach-Object { Remove-ItemProperty "$sv\$_" DeleteFlag -ErrorAction SilentlyContinue }; Refus 'fichiers seuls en attente'
Remove-Item $attente; New-Item "$sv\fatxfsd" -Force -ErrorAction SilentlyContinue | Out-Null; Set-ItemProperty "$sv\fatxfsd" DeleteFlag 1 -Type DWord; Refus 'service fatxfsd seul en attente'
Test 'VolFormat garde' ((Version) -and (Test-Path C:\Windows\System32\uraw.dll))
"reste : $((Get-ChildItem $f -ErrorAction SilentlyContinue).Name -join ' ') ; $((sc.exe query fatxfsd) -join ' ')"
"FIN : $ko echec(s)"; exit [int]($ko -gt 0)
