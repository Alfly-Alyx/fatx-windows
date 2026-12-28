# Volume abime, avec la fenetre de reparation de Windows : defaut trouve, evenement 55, fenetre, volume sain.
# Usage : reparation.ps1 fatx-for-windows-setup.exe
param($Fatx)
. "$PSScriptRoot\fenetres.ps1"

Dire "$([Environment]::OSVersion.Version)"; Degager
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0)
foreach ($n in 'disque', 'xtaf') { Vhd "$B\images\$n.img" "$W\$n.vhd" }

Dire '===== disque a trois volumes, tous sains'
$t = Get-Date; Disque attach "$W\disque.vhd"; $l = @(Attendre 3); Test 'volumes' ($l.Count -eq 3) "$l"; $x = $l[1]
foreach ($y in $l) { $d = New-Object IO.DriveInfo $y; Test "type de lecteur $y" ($d.DriveType -in 'Fixed', 'Removable') "$($d.DriveType), $($d.DriveFormat), $([Q]::Nom($y))" }
Test 'aucun evenement 55' ((Evenements $t).Count -eq 0)
Dire "===== $x abime en cours d'usage"
$t = Get-Date; $null = fsutil dirty set $x; Reparer 'usage' $x
$e = @(Evenements $t); $n = @($e | ForEach-Object { $_.Properties } | ForEach-Object { "$($_.Value)" }); Test 'evenement 55 au nom de la lettre' ($e.Count -eq 1 -and $n -ccontains [Q]::Nom($x)) "$($e.Count), $($n -join ' '), $([Q]::Nom($x))"; $e | ForEach-Object { Dire "  $($_.Message)" }
Dire "===== $x abime, pas repare, disque debranche puis rebranche"
$null = fsutil dirty set $x; Disque detach "$W\disque.vhd"; $null = Attendre 0; Disque attach "$W\disque.vhd"; $l = @(Attendre 3); $a = @($l | Where-Object { -not (Sain $_) }); Test 'un seul volume abime' ($a.Count -eq 1) "$a sur $l"
Reparer 'branchement' $a[0]; Disque detach "$W\disque.vhd"; $null = Attendre 0

Dire '===== disque Xbox 360, chaine de fichier coupee, trouvee en lisant'
Disque attach "$W\xtaf.vhd"; $x = @(Attendre 1)[0]; $o = New-Object byte[] 700000; [IO.File]::WriteAllBytes("$x\coupe.bin", $o); [IO.File]::WriteAllText("$x\intact.txt", 'intact'); Disque detach "$W\xtaf.vhd"; $null = Attendre 0
$oct = [IO.File]::ReadAllBytes("$W\xtaf.vhd"); $p = [Text.Encoding]::GetEncoding(28591).GetString($oct).IndexOf('coupe.bin', [StringComparison]::Ordinal) - 2; $c = [int]$oct[$p + 0x2E] * 256 + $oct[$p + 0x2F]
$oct[4096 + 2 * $c] = 0; $oct[4097 + 2 * $c] = 0; [IO.File]::WriteAllBytes("$W\xtaf.vhd", $oct); Disque attach "$W\xtaf.vhd"; $x = @(Attendre 1)[0]; Test 'pas encore vu' (Sain $x) "cluster $c, $((New-Object IO.DriveInfo $x).DriveType)"
try { $null = [IO.File]::ReadAllBytes("$x\coupe.bin"); $o = 'lu' } catch { $o = "$($_.Exception.InnerException.Message)" }; Dire "  lecture : $o"
Reparer 'xbox360' $x; Test 'autre fichier intact' ((Get-Content "$x\intact.txt") -eq 'intact'); Disque detach "$W\xtaf.vhd"; $null = Attendre 0
Dire '===== disque Xbox 360, dossier racine coupe'
$oct = [IO.File]::ReadAllBytes("$W\xtaf.vhd"); $oct[4098] = 0; $oct[4099] = 0; [IO.File]::WriteAllBytes("$W\xtaf.vhd", $oct); Disque attach "$W\xtaf.vhd"; $x = @(Attendre 1)[0]
Reparer 'racine' $x; Test 'fichier intact, racine reparee' ((Get-Content "$x\intact.txt") -eq 'intact'); [IO.File]::WriteAllText("$x\apres.txt", 'apres'); Disque detach "$W\xtaf.vhd"; $null = Attendre 0

Dire '===== image attachee par fatxctl'
Copy-Item "$B\images\xtaf.img" "$W\x.img"; Image "$W\x.img" attacher; $x = @(Attendre 1)[0]; $null = fsutil dirty set $x; Reparer 'image' $x; Image "$W\x.img" detacher
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
