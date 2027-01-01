# Partage de fichiers de Windows (SMB) sur un volume FATX, puis XTAF : la racine, puis un dossier, sont partages et utilises par leur
# adresse reseau depuis la meme machine. Lister, lire, creer, modifier, renommer, effacer, robocopy, lecteur reseau, partage en lecture
# seule, puis tout est relu sur le disque rebranche. Les memes gestes sur FAT32 servent de reference.
# Machine jetable de GitHub seulement. Usage : reseau.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 23; $vhd = "$W\reseau.vhd"; $moi = [Security.Principal.WindowsIdentity]::GetCurrent().Name; $attendu = @{}
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Brancher { Disque attach $vhd; Start-Sleep 2; if (-not (Test-Path "$V\")) { Script "select disk $((Get-DiskImage -ImagePath $vhd).Number)", 'select partition 1', 'assign letter=R'; Start-Sleep 1 } }
# un geste rend vide s'il reussit, sinon ce qui ne va pas ; FAT32 n'est que mesure
function Geste($nom, $quoi) { $x = try { "$((& $quoi) -join ' ')".Trim() } catch { $i = $_.Exception; while ($i.InnerException) { $i = $i.InnerException }; "$($i.Message) (ligne $($_.InvocationInfo.ScriptLineNumber))" }; if ($ref) { Dire "  reference $nom : $(if ($x) { $x } else { 'reussi' })" } else { Test $nom (-not $x) $x } }
function Liste($p) { @(Get-ChildItem -LiteralPath $p -Recurse -Force -ErrorAction Stop | Where-Object { $_.FullName -notlike '*fatxfsd.jnl' -and $_.FullName -notlike '*System Volume Information*' } | ForEach-Object { $_.FullName.Substring($p.Length).TrimStart('\') + $(if ($_.PSIsContainer) { '\' } else { " $($_.Length)" }) } | Sort-Object) -join ';' }
function Refuse($quoi) { try { & $quoi; 'accepte' } catch { '' } }
# $p : adresse reseau ; $l : la meme place sur le disque ; $sous : chemin de $l dans le volume, pour la relecture finale
function Gestes($nom, $p, $l, $sous) {
    Geste "$nom, lister" { $a = Liste $p; $b = Liste $l; if (-not $a -or $a -cne $b) { "reseau [$a], disque [$b]" } }
    Geste "$nom, lire" { foreach ($n in @($attendu.Keys)) { if ($n.StartsWith($sous)) { $x = $n.Substring($sous.Length); if ((Sha ([IO.File]::ReadAllBytes("$p\$x"))) -ne $attendu[$n]) { "$x different" } } } }
    Geste "$nom, creer" { foreach ($t in 0, 1, 4096, 100001, 30000000) { $o = Octets $t; [IO.File]::WriteAllBytes("$p\n$t.bin", $o); $attendu["${sous}n$t.bin"] = Sha $o; if ((Sha ([IO.File]::ReadAllBytes("$l\n$t.bin"))) -ne (Sha $o)) { "n$t.bin different" } } }
    Geste "$nom, modifier" { $o = Octets 200000; [IO.File]::WriteAllBytes("$p\m.bin", $o); $m = Octets 33333; $s = [IO.File]::Open("$p\m.bin", 'Open', 'ReadWrite'); $s.Position = 50001; $s.Write($m, 0, 33333); $s.SetLength(150000); $s.SetLength(250000); $s.Position = 250000; $s.Write($m, 0, 1000); $s.Flush($true); $s.Dispose()
        $a = New-Object byte[] 251000; [Array]::Copy($o, $a, 150000); [Array]::Copy($m, 0, $a, 50001, 33333); [Array]::Copy($m, 0, $a, 250000, 1000); $attendu["${sous}m.bin"] = Sha $a; foreach ($x in $p, $l) { if ((Sha ([IO.File]::ReadAllBytes("$x\m.bin"))) -ne (Sha $a)) { "$x\m.bin different" } } }
    Geste "$nom, modifie sur le disque, lu par le reseau" { $o = Octets 70000; [IO.File]::WriteAllBytes("$l\local.bin", $o); if ((Sha ([IO.File]::ReadAllBytes("$p\local.bin"))) -ne (Sha $o)) { 'different' }; $o = Octets 90000; [IO.File]::WriteAllBytes("$l\local.bin", $o); if ((Sha ([IO.File]::ReadAllBytes("$p\local.bin"))) -ne (Sha $o)) { 'ancien contenu' }; $attendu["${sous}local.bin"] = Sha $o }
    Geste "$nom, dossiers" { $null = [IO.Directory]::CreateDirectory("$p\un\deux\trois"); $o = Octets 5000; [IO.File]::WriteAllBytes("$p\un\deux\trois\x.bin", $o); $attendu["${sous}un\deux\trois\x.bin"] = Sha $o; if (-not [IO.File]::Exists("$l\un\deux\trois\x.bin")) { 'absent du disque' } }
    Geste "$nom, renommer et deplacer" { [IO.File]::Move("$p\n4096.bin", "$p\renomme.bin"); [IO.File]::Move("$p\renomme.bin", "$p\un\deplace.bin"); [IO.Directory]::Move("$p\un\deux", "$p\un\autre"); $attendu["${sous}un\deplace.bin"] = $attendu["${sous}n4096.bin"]; $attendu.Remove("${sous}n4096.bin"); $attendu["${sous}un\autre\trois\x.bin"] = $attendu["${sous}un\deux\trois\x.bin"]; $attendu.Remove("${sous}un\deux\trois\x.bin")
        [IO.File]::Move("$p\n1.bin", "$p\N1.BIN"); if ((Liste $l) -cnotlike '*N1.BIN*') { 'casse pas changee' }; if ((Liste $p) -cne (Liste $l)) { 'listes differentes' } }
    Geste "$nom, effacer" { [IO.File]::WriteAllBytes("$p\x1.bin", (Octets 9000)); [IO.File]::Delete("$p\x1.bin"); $null = [IO.Directory]::CreateDirectory("$p\vide\plein"); [IO.File]::WriteAllBytes("$p\vide\plein\y.bin", (Octets 9000)); [IO.Directory]::Delete("$p\vide", $true); if ([IO.File]::Exists("$l\x1.bin") -or [IO.Directory]::Exists("$l\vide")) { 'encore sur le disque' } }
    Geste "$nom, dates et attributs" { $g = New-Object DateTime 2020, 5, 6, 7, 8, 10; [IO.File]::SetLastWriteTime("$p\m.bin", $g); [IO.File]::SetAttributes("$p\m.bin", 'Hidden, ReadOnly'); $a = [IO.File]::GetLastWriteTime("$l\m.bin"); $b = [IO.File]::GetAttributes("$l\m.bin"); if ($a -ne $g -or "$b" -notlike '*ReadOnly*Hidden*') { "$a, $b" }; Refuse { [IO.File]::Delete("$p\m.bin") }; [IO.File]::SetAttributes("$p\m.bin", 'Archive') }
    Geste "$nom, fichier tenu" { $s = [IO.File]::Open("$p\m.bin", 'Open', 'ReadWrite', 'None'); try { Refuse { ([IO.File]::OpenRead("$l\m.bin")).Dispose() } } finally { $s.Dispose() } }
    Geste "$nom, robocopy dans les deux sens" { $z = "$W\robo"; Remove-Item -Recurse -Force $z, "$z.2" -ErrorAction SilentlyContinue; 0..3 | ForEach-Object { $null = New-Item -ItemType Directory "$z\d$_"; $i = $_; 0..9 | ForEach-Object { [IO.File]::WriteAllBytes("$z\d$i\r$_.bin", (Octets $alea.Next(80000))) } }
        $o = robocopy $z "$p\robo" /E /R:1 /W:1 /NP 2>&1; if ($LASTEXITCODE -ge 8) { "aller $LASTEXITCODE $($o | Select-String 'ERR')" }; $o = robocopy "$p\robo" "$z.2" /E /R:1 /W:1 /NP 2>&1; if ($LASTEXITCODE -ge 8) { "retour $LASTEXITCODE $($o | Select-String 'ERR')" }
        foreach ($i in Get-ChildItem $z -Recurse -File) { $x = $i.FullName.Substring($z.Length); $h = Sha ([IO.File]::ReadAllBytes($i.FullName)); $attendu["${sous}robo$x"] = $h; foreach ($y in "$z.2$x", "$l\robo$x") { if ((Sha ([IO.File]::ReadAllBytes($y))) -ne $h) { "$y different" } } } }
    Geste "$nom, lecteur reseau" { $o = net.exe use S: $p /persistent:no 2>&1; if ($LASTEXITCODE) { "net use : $o" } else { try { $o = Octets 12345; [IO.File]::WriteAllBytes('S:\lettre.bin', $o); $attendu["${sous}lettre.bin"] = Sha $o; if ((Sha ([IO.File]::ReadAllBytes("$l\lettre.bin"))) -ne (Sha $o)) { 'different' }; $i = New-Object IO.DriveInfo 'S:'; $j = New-Object IO.DriveInfo $V; if ($i.TotalSize -ne $j.TotalSize -or [Math]::Abs($i.AvailableFreeSpace - $j.AvailableFreeSpace) -gt 1MB) { "place $($i.AvailableFreeSpace) sur $($i.TotalSize), disque $($j.AvailableFreeSpace) sur $($j.TotalSize)" } } finally { $null = net.exe use S: /delete /y 2>&1 } } }
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser; Start-Service LanmanServer, LanmanWorkstation -ErrorAction SilentlyContinue; Dire "services : $((Get-Service LanmanServer, LanmanWorkstation | ForEach-Object { "$($_.Name) $($_.Status)" }) -join ', ')"
Script "create vdisk file=$vhd maximum=400 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=fat32 quick', 'assign letter=R'
foreach ($fs in 'FAT32', 'FATX', 'XTAF') {
    Dire "== $fs"; $ref = $fs -eq 'FAT32'; if ($ref) { $attendu = @{}; if ((Format) -ne 'FAT32') { Test 'FAT32 de reference' $false (Format); continue } } else { Formater $fs $fs }
    1..8 | ForEach-Object { Deposer "f$_.bin" (1 + $alea.Next(300000)) }; $null = New-Item -ItemType Directory "$V\dossier\sous"; 1..8 | ForEach-Object { Deposer "dossier\g$_.bin" $alea.Next(60000) }; Deposer 'dossier\sous\h.bin' 77777
    Geste "$fs, partager la racine" { $null = New-SmbShare -Name fatxracine -Path "$V\" -FullAccess $moi -ErrorAction Stop }
    Geste "$fs, partager un dossier" { $null = New-SmbShare -Name fatxdossier -Path "$V\dossier" -FullAccess $moi -ErrorAction Stop }
    Geste "$fs, partager en lecture seule" { $null = New-SmbShare -Name fatxlecture -Path "$V\" -ReadAccess $moi -ErrorAction Stop }
    Gestes "$fs, racine" '\\localhost\fatxracine' $V ''; Gestes "$fs, dossier" "\\$env:COMPUTERNAME\fatxdossier" "$V\dossier" 'dossier\'
    # pas de droits par fichier en FATX : le partage est la seule protection
    Geste "$fs, lecture seule" { $q = '\\127.0.0.1\fatxlecture'; if ((Sha ([IO.File]::ReadAllBytes("$q\f1.bin"))) -ne $attendu['f1.bin']) { 'lu faux' }; Refuse { [IO.File]::WriteAllBytes("$q\interdit.bin", (Octets 10)) }; Refuse { [IO.File]::Delete("$q\f1.bin") }; Refuse { [IO.File]::Move("$q\f1.bin", "$q\f0.bin") }; if (-not [IO.File]::Exists("$V\f1.bin") -or [IO.File]::Exists("$V\interdit.bin")) { 'le disque a change' } }
    if (-not $ref) { Comparer "$fs, partage" }
    # le disque part puis revient : les partages servent de nouveau, sans rien refaire
    Disque detach $vhd; Start-Sleep 2; Brancher; Geste "$fs, partage apres rebranchement" { for ($k = 0; $k -lt 20 -and -not (Test-Path '\\localhost\fatxracine\f1.bin'); $k++) { Start-Sleep 1 }; if ((Liste '\\localhost\fatxracine') -cne (Liste $V)) { 'listes differentes' } }
    foreach ($n in 'fatxracine', 'fatxdossier', 'fatxlecture') { Geste "$fs, fin du partage $n" { Remove-SmbShare $n -Force -ErrorAction Stop } }
    if (-not $ref) { Comparer "$fs, disque rebranche"; $null = Verifier "$fs, apres les partages"; Test "$fs, volume libre apres les partages" ([D]::Verrou($V) -eq 0) '' }
}
Disque detach $vhd; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
