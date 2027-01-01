# Volume rempli jusqu'au dernier cluster, FATX et XTAF : dossiers crees, fichiers crees dedans, dossier agrandi, ecritures refusees
# faute de place. Rien ne doit etre perdu, ni aucune place. Machine jetable de GitHub seulement. Usage : plein.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
Add-Type -AssemblyName System.Core; $V = 'R:'; $alea = New-Object Random 31; $vhd = "$W\plein.vhd"; $cl = 16384
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Place { [int]((New-Object IO.DriveInfo $V).AvailableFreeSpace / $cl) }
function Essayer($faire) { try { $null = & $faire; 'accepte' } catch { $x = $_.Exception; while ($x.InnerException) { $x = $x.InnerException }; 'refuse {0:x8}' -f $x.HResult } }
# la longueur de plein.bin laisse juste ce nombre de clusters libres
function Laisser($n) { $s = [IO.File]::Open("$V\plein.bin", 'Open'); $null = $s.Seek(0, 'End'); $k = (Place) - $n; if ($k -lt 0) { $s.SetLength($s.Length + $k * $cl) } else { $b = New-Object byte[] $cl; for (; $k -gt 0; $k--) { $s.Write($b, 0, $cl); $s.Flush() } }; $s.Dispose(); Test "$fs, $n clusters libres" ((Place) -eq $n) "$(Place)" }

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=70 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'
foreach ($fs in 'FATX', 'XTAF') {
    Formater 'plein' $fs; $t = Get-Date; Deposer 'premier.bin' 100; $null = $attendu.Remove('premier.bin'); [IO.File]::Delete("$V\premier.bin"); Start-Sleep 2; $total = Place      # le journal est cree a la premiere ecriture
    1..20 | ForEach-Object { Deposer "f$_.bin" $alea.Next(200000) }; $null = [IO.Directory]::CreateDirectory("$V\d"); 1..256 | ForEach-Object { [IO.File]::WriteAllBytes("$V\d\v$_.bin", (New-Object byte[] 0)) }
    [IO.File]::WriteAllBytes("$V\plein.bin", (New-Object byte[] 0)); Laisser 0
    $r = @(1..5 | ForEach-Object { Essayer { [IO.Directory]::CreateDirectory("$V\zero$_") } }); Test "$fs, dossiers refuses sans cluster libre" (@($r | Where-Object { $_ -ne 'refuse 80070070' }).Count -eq 0 -and @(Get-ChildItem "$V\zero*").Count -eq 0) ($r -join ', ')
    $r = @(1..5 | ForEach-Object { Essayer { [IO.File]::WriteAllBytes("$V\zero1\x$_.bin", (Octets 100)) } }); Test "$fs, fichiers dans un dossier refuse" ($r -notcontains 'accepte') ($r -join ', ')
    $r = Essayer { [IO.File]::WriteAllBytes("$V\d\de-trop.bin", (New-Object byte[] 0)) }; Test "$fs, dossier plein, agrandissement refuse" ($r -eq 'refuse 80070070' -and @(Get-ChildItem "$V\d").Count -eq 256) $r
    $r = Essayer { $s = [IO.File]::Open("$V\f1.bin", 'Append'); try { $s.Write((New-Object byte[] 100000), 0, 100000); $s.Flush($true) } finally { $s.Dispose() } }; $n = (Get-Item "$V\f1.bin").Length; Test "$fs, ecriture refusee" ($r -eq 'refuse 80070070' -and (Place) -eq 0) "$r, longueur $n, $(Place) libres"
    if ((Sha ([IO.File]::ReadAllBytes("$V\f1.bin"))) -ne $attendu['f1.bin']) { $null = $attendu.Remove('f1.bin'); Dire "  f1.bin allonge jusqu'a $n" }      # le dernier cluster avait de la place
    Laisser 1; $r = @(1..3 | ForEach-Object { Essayer { [IO.Directory]::CreateDirectory("$V\un$_") } }); Test "$fs, un dossier, puis plus de place" ($r[0] -eq 'accepte' -and $r[1] -eq 'refuse 80070070' -and (Place) -eq 0) ($r -join ', ')
    1..50 | ForEach-Object { $null = [IO.File]::Create("$V\un1\vide$_.bin").Dispose() }; $r = Essayer { [IO.File]::WriteAllBytes("$V\un1\donnees.bin", (Octets 100)) }; Test "$fs, dossier cree dans le dernier cluster" (@(Get-ChildItem "$V\un1" -Filter 'vide*').Count -eq 50 -and $r -eq 'refuse 80070070') "$r, $(Place) libres"
    Laisser 3; Deposer 'd\apres.bin' 1000; Deposer 'un1\apres.bin' 1000; Test "$fs, place juste" ((Place) -eq 0) "$(Place) libres"
    $r = Essayer { [IO.File]::WriteAllBytes("$V\gros.bin", (New-Object byte[] 400000)) }; Test "$fs, copie refusee, aucun cluster garde" ($r -eq 'refuse 80070070' -and (Place) -eq 0) "$r, longueur $((Get-Item "$V\gros.bin" -ErrorAction SilentlyContinue).Length), $(Place) libres"; Remove-Item "$V\gros.bin" -ErrorAction SilentlyContinue
    Comparer "$fs, volume plein"; Verifier "$fs, volume plein"; Disque detach $vhd; Disque attach $vhd; for ($k = 0; $k -lt 40 -and -not (Test-Path "$V\"); $k++) { Start-Sleep -Milliseconds 250 }; Comparer "$fs, rebranche"; Verifier "$fs, rebranche"
    Test "$fs, noms apres rebranchement" (@(Get-ChildItem "$V\d").Count -eq 257 -and @(Get-ChildItem "$V\un1").Count -in 51, 52) "$(@(Get-ChildItem "$V\d").Count), $(@(Get-ChildItem "$V\un1").Count)"
    # place promise : 4 Mo acceptes par le cache et pas encore ecrits, un fichier projete en memoire jamais ecrit, puis des dossiers prennent tout le reste
    Laisser 700; $o = Octets 4MB; $m = Octets 4MB; $h = [IO.File]::Open("$V\projete.bin", 'Create'); $h.SetLength(4MB); $c = [IO.File]::Open("$V\cache.bin", 'Create'); $c.Write($o, 0, 4MB); $c.Flush()
    $null = [IO.Directory]::CreateDirectory("$V\pris"); $n = 0; do { $r = Essayer { [IO.Directory]::CreateDirectory("$V\pris\p$n") }; $n++ } while ($r -eq 'accepte' -and $n -lt 1000); Test "$fs, place promise, le reste est pris" ($r -eq 'refuse 80070070' -and (Place) -eq 0) "$n dossiers, $r, $(Place) libres"
    $r = Essayer { $x = [IO.MemoryMappedFiles.MemoryMappedFile]::CreateFromFile($h, [NullString]::Value, 0, 'ReadWrite', $null, 'None', $true); $y = $x.CreateViewStream(0, 4MB); $y.Write($m, 0, 4MB); $y.Flush(); $y.Dispose(); $x.Dispose(); $h.Flush($true); $c.Flush($true) }; $h.Dispose(); $c.Dispose(); $attendu['projete.bin'] = Sha $m; $attendu['cache.bin'] = Sha $o
    Test "$fs, place promise, tout est ecrit" ($r -eq 'accepte') $r; Disque detach $vhd; Disque attach $vhd; for ($k = 0; $k -lt 40 -and -not (Test-Path "$V\"); $k++) { Start-Sleep -Milliseconds 250 }; Comparer "$fs, place promise, rebranche"; Verifier "$fs, place promise"
    Get-ChildItem $V\ -Force | Where-Object { $_.Name -notin 'fatxfsd.jnl', 'System Volume Information' } | Remove-Item -Recurse -Force; Start-Sleep 2; Test "$fs, toute la place rendue" ((Place) -ge $total - 3) "$(Place) sur $total"; Verifier "$fs, vide"; Test "$fs, jamais dit abime" (@(Evenements $t).Count -eq 0) "$(@(Evenements $t).Count) evenements 55"
}
Disque detach $vhd; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
