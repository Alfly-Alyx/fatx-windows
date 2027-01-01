# Installation, usage, mise a jour et desinstallation a la main, avec les commandes du README. Machine jetable de GitHub seulement.
. "$PSScriptRoot\fenetres.ps1"
$vf = 'HKLM:\SOFTWARE\VolFormat\FileSystems'; $ck = 'HKLM:\SOFTWARE\VolFormat\Checkers\FATX'; $sv = 'HKLM:\SYSTEM\CurrentControlSet\Services'; $dr = "$env:SystemRoot\System32\drivers"; $tp = '\FATX for Windows\'
Dire "$([Environment]::OSVersion.Version)"; Degager
Lancer-Bloc 'installation, commandes du README' '## Installation'
foreach ($n in 'fatxfsd', 'fatxvol') { $s = Get-CimInstance Win32_SystemDriver -Filter "Name='$n'"; Test "service $n" ($s.State -eq 'Running' -and $s.StartMode -eq 'System') "$($s.State) $($s.StartMode)" }
Test 'groupe et dependance' ((Get-ItemProperty "$sv\fatxfsd").Group -eq 'File System' -and "$((Get-ItemProperty "$sv\fatxvol").DependOnService)" -eq 'fatxfsd')
Test 'textes des evenements' ((Get-ItemProperty "$sv\EventLog\System\fatxfsd" -ErrorAction SilentlyContinue).EventMessageFile -like '*:\Windows\System32\IoLogMsg.dll;*:\Windows\System32\ufatx.dll' -and (Get-ItemProperty "$sv\EventLog\Application\FATX for Windows" -ErrorAction SilentlyContinue).EventMessageFile -like '*:\Windows\System32\EventCreate.exe')
foreach ($n in 'Optimize', 'Alert', 'Resume') { $t = Get-ScheduledTask -TaskPath $tp -TaskName $n -ErrorAction SilentlyContinue; Test "tache $n" ($t -and $t.State -ne 'Disabled') "$($t.State)" }
Copy-Item "$PSScriptRoot\images\xtaf.img" C:\x.img; (Get-Item C:\x.img).IsReadOnly = $false; Image C:\x.img attacher; $l = @(Attendre 1); Test 'volume monte sans VolFormat' ($l.Count -eq 1) "$l"
if ($l) { [IO.File]::WriteAllText("$($l[0])\essai.txt", 'ok'); Test 'ecriture' ((Get-Content "$($l[0])\essai.txt") -eq 'ok'); $n = (New-Object IO.DriveInfo $l[0]).DriveFormat; Test 'DLL cherchee par la fenetre de reparation de Windows' (Test-Path "C:\Windows\System32\U$n.dll") "U$n.dll"
    $null = & "$f\fatxctl.exe" repair $l[0] 2>&1; Test 'reparation sans VolFormat' ($LASTEXITCODE -eq 0) "code $LASTEXITCODE" }
VolFormat; Lancer-Bloc 'entrees de VolFormat, commandes du README' '3. To format'
Test 'FATX et XTAF dans VolFormat' ((Get-ItemProperty "$vf\FATX").Library -eq 'C:\Windows\System32\ufatx.dll' -and (Get-ItemProperty "$vf\XTAF").LabelMax -eq 1 -and (Get-ItemProperty $ck).Signatures -eq '0:46415458 0:58544146')
# comme le futur defrag.com de VolFormat : les commandes inscrites dans le registre, sur notre volume puis sur C:
$k = Get-ItemProperty $ck; $env:FATX_ESSAI = 'hdd'      # une image ne dit pas si elle est un SSD, et n'accepte pas forcement TRIM
foreach ($n in 'OptimizeAnalyze', 'OptimizeArguments', 'OptimizeTrim', 'OptimizeDefrag') { $o = & $k.OptimizeProgram ($k.$n.Replace('%1', $l[0]).Split(' ')) 2>&1; Test $n ($LASTEXITCODE -eq 0 -or ($n -eq 'OptimizeTrim' -and $LASTEXITCODE -eq 1)) "code $LASTEXITCODE, $o"; $o = & $k.OptimizeProgram ($k.$n.Replace('%1', 'C:').Split(' ')) 2>&1; Test "$n refuse C:" ($LASTEXITCODE -ne 0) "code $LASTEXITCODE, $o" }
Remove-Item Env:FATX_ESSAI
# la maintenance de Windows peut deja avoir mis la tache en attente : une seconde demande serait alors refusee (0x800710E0)
for ($e = 1; $e -le 6; $e++) { Stop-ScheduledTask -TaskPath $tp -TaskName Optimize; for ($j = 0; $j -lt 20 -and (Get-ScheduledTask -TaskPath $tp -TaskName Optimize).State -ne 'Ready'; $j++) { Start-Sleep -Milliseconds 500 }; $o = Start-ScheduledTask -TaskPath $tp -TaskName Optimize 2>&1; Start-Sleep 5; $i = Get-ScheduledTaskInfo -TaskPath $tp -TaskName Optimize; if ($i.LastTaskResult -ne 2147946720) { break } }
$memeRefus = $false
if ($i.LastTaskResult -eq 2147946720) {   # refusee par Windows : la tache de Windows pour NTFS l'est-elle aussi, et quel reglage en est la cause
    function Lancer($chemin, $nom) { $null = Start-ScheduledTask -TaskPath $chemin -TaskName $nom 2>&1; Start-Sleep 6; $j = Get-ScheduledTaskInfo -TaskPath $chemin -TaskName $nom; "$($j.LastTaskResult), $((Get-ScheduledTask -TaskPath $chemin -TaskName $nom).State)" }
    # desactivee sur les machines de GitHub : la meme tache, avec ses reglages, permise, et une commande sans effet
    $y = (Export-ScheduledTask -TaskPath '\Microsoft\Windows\Defrag\' -TaskName ScheduledDefrag) -replace '<URI>.*?</URI>', '' -replace '<SecurityDescriptor>.*?</SecurityDescriptor>', '' -replace '<Enabled>false</Enabled>', '<Enabled>true</Enabled>' -replace '(?s)<Exec>.*?</Exec>', '<Exec><Command>cmd.exe</Command><Arguments>/c exit 0</Arguments></Exec>'
    $null = Register-ScheduledTask -TaskPath $tp -TaskName 'Temoin' -Xml $y -Force 2>&1; $w = 'aucune'; for ($j = 0; $j -lt 6 -and $w -notlike '2147946720*'; $j++) { $w = Lancer $tp 'Temoin' }; Unregister-ScheduledTask -TaskPath $tp -TaskName 'Temoin' -Confirm:$false; $memeRefus = $w -like '2147946720*'; Dire "  copie de ScheduledDefrag de Windows : $w"
    Dire "  ses reglages : $(([xml](Export-ScheduledTask -TaskPath '\Microsoft\Windows\Defrag\' -TaskName ScheduledDefrag)).Task.Settings.InnerXml)"
    Dire "  batterie : $(@(Get-CimInstance Win32_Battery).Count), $(Add-Type -AssemblyName System.Windows.Forms; [System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus)"
    $x = Export-ScheduledTask -TaskPath $tp -TaskName Optimize
    $essais = [ordered]@{ 'telle quelle' = ''; 'sans batterie' = '(?s)<(DisallowStartIfOnBatteries|StopIfGoingOnBatteries)>true<'; 'sans maintenance' = '(?s)<MaintenanceSettings>.*?</MaintenanceSettings>'; 'sans repos' = '(?s)<IdleSettings>.*?</IdleSettings>' }
    foreach ($k2 in $essais.Keys) { $y = $x -replace '<URI>.*?</URI>', ''; if ($k2 -eq 'sans batterie') { $y = $y -replace $essais[$k2], '<$1>false<' } elseif ($essais[$k2]) { $y = $y -replace $essais[$k2], '' }
        $null = Register-ScheduledTask -TaskPath $tp -TaskName 'Variante' -Xml $y -Force 2>&1; Dire "  $k2 : $(Lancer $tp 'Variante')"; Unregister-ScheduledTask -TaskPath $tp -TaskName 'Variante' -Confirm:$false }
}
Test 'tache Optimize lancee, ou refusee comme celle de Windows' ($i.LastTaskResult -eq 0 -or $memeRefus) "demande $e, resultat $($i.LastTaskResult), etat $((Get-ScheduledTask -TaskPath $tp -TaskName Optimize).State) $o"
Dire "evenements : $((Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'FATX for Windows' } -ErrorAction SilentlyContinue | ForEach-Object { $_.Properties[0].Value }) -join ' | ')"
Image C:\x.img detacher; $null = Attendre 0
# la tache d'alerte, comme a l'ouverture de session : elle finit, avec ou sans explorateur
$q = [Diagnostics.Stopwatch]::StartNew(); Start-ScheduledTask -TaskPath $tp -TaskName Alert; Start-Sleep 2; while ($q.Elapsed.TotalSeconds -lt 200 -and (Get-ScheduledTask -TaskPath $tp -TaskName Alert).State -eq 'Running') { Start-Sleep 1 }
$i = Get-ScheduledTaskInfo -TaskPath $tp -TaskName Alert; Test 'tache Alert lancee' ($i.LastTaskResult -eq 0) "resultat $($i.LastTaskResult), $([int]$q.Elapsed.TotalSeconds) s, explorateur : $(@(Get-Process explorer -ErrorAction SilentlyContinue).Count)"
Lancer-Bloc 'mise a jour avec le driver charge, commandes du README' '**Update.**'
Test 'nouveaux fichiers en place' (-not (Compare-Object (Get-FileHash "$dr\fatxfsd.sys", "$dr\fatxvol.sys").Hash (Get-FileHash "$PSScriptRoot\fatxfsd.sys", "$PSScriptRoot\fatxvol.sys").Hash) -and (Test-Path "$dr\fatxfsd.old") -and (Test-Path "$dr\fatxvol.old"))
Image C:\x.img attacher; $l = @(Attendre 1); Test 'driver encore en service avant le redemarrage' ($l.Count -eq 1 -and (Get-Content "$($l[0])\essai.txt") -eq 'ok') "$l"; Image C:\x.img detacher; $null = Attendre 0
Lancer-Bloc 'desinstallation, commandes du README' '**Uninstallation.**'; Lancer-Bloc 'entrees de VolFormat retirees, commandes du README' 'If you had added'
foreach ($n in 'fatxfsd', 'fatxvol') { $g = (Get-ItemProperty "$sv\$n" -ErrorAction SilentlyContinue).DeleteFlag; Test "service $n retire, ou marque jusqu'au redemarrage" ($g -eq 1 -or -not (Test-Path "$sv\$n")) "DeleteFlag $g" }
Test 'taches retirees' (-not (Get-ScheduledTask -TaskPath $tp -ErrorAction SilentlyContinue)); Test 'VolFormat garde, sans FATX' ((Test-Path C:\Windows\System32\uraw.dll) -and -not (Test-Path "$vf\FATX") -and -not (Test-Path "$vf\XTAF") -and -not (Test-Path $ck))
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit [int]($ko -gt 0)
