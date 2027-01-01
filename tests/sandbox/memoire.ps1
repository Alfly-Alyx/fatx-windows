# Memoire du noyau, par etiquette, avant et apres des passages repetes : ce qui grossit d'autant a chaque serie est une fuite.
# Les memes passages sur un volume NTFS, puis FAT32, montrent ce que Windows garde pour son compte. Le verificateur de drivers ne
# compte les fuites qu'au dechargement d'un driver, qui n'a pas lieu ici. Machine jetable de GitHub seulement.
# Usage : memoire.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 21; $vhd = "$W\memoire.vhd"; $petit = Octets 60000; $script:attendu = @{}
Add-Type -TypeDefinition 'using System; using System.IO; using System.Collections; using System.Runtime.InteropServices; public static class Etiquettes {
    [DllImport("ntdll.dll")] static extern int NtQuerySystemInformation(int c, IntPtr o, int l, out int n);
    // etiquette -> { blocs, octets }, pagines ou non
    public static Hashtable Lire() { int l = 1 << 22, n; IntPtr o = Marshal.AllocHGlobal(l); try { int s = NtQuerySystemInformation(22, o, l, out n); if (s != 0) throw new IOException("NtQuerySystemInformation " + s.ToString("x"));
        var h = new Hashtable(StringComparer.Ordinal); int k = Marshal.ReadInt32(o); for (int i = 0; i < k; i++) { IntPtr p = new IntPtr(o.ToInt64() + 8 + 40L * i); string t = ""; for (int j = 0; j < 4; j++) { char c = (char)(Marshal.ReadByte(p, j) & 0x7F); t += c < 32 ? (char)46 : c; }
            long b = (uint)(Marshal.ReadInt32(p, 4) - Marshal.ReadInt32(p, 8)) + (long)(uint)(Marshal.ReadInt32(p, 24) - Marshal.ReadInt32(p, 28)), z = Marshal.ReadInt64(p, 16) + Marshal.ReadInt64(p, 32); var a = (long[])h[t]; if (a == null) h[t] = new[] { b, z }; else { a[0] += b; a[1] += z; } } return h; } finally { Marshal.FreeHGlobal(o); } } }'
# etiquettes de nos deux drivers et de leur journal ; Fat* sert aussi au fastfat de Microsoft, qui ne fait rien pendant ces passages
function Notre($t) { $t -clike 'Fat*' -or $t -cin 'FtxV', 'FaXa', 'FxLg' }
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Attendre-Volume { for ($k = 0; $k -lt 80 -and -not (Test-Path "$V\"); $k++) { Start-Sleep -Milliseconds 100 } }
function Refuser-Tout($i) { foreach ($k in 1..40) { foreach ($q in { [IO.File]::OpenRead("$V\absent-$i-$k.bin") }, { [IO.Directory]::GetFiles("$V\sans-$i-$k") }, { [IO.File]::Open("$V\fixe$($k % 9).bin", 'CreateNew') }, { [IO.File]::OpenRead("$V\fixe$($k % 9).bin\x$i-$k") }, { [IO.File]::WriteAllBytes("$V\protege.bin", $petit) }) { try { $x = & $q; if ($x -is [IDisposable]) { $x.Dispose() } } catch { } } } }
$passages = [ordered]@{
    'fichiers' = { param($i) $d = "$V\dossier$($i % 5)"; $null = [IO.Directory]::CreateDirectory($d); foreach ($k in 1..12) { [IO.File]::WriteAllBytes("$d\f$k.bin", $petit) }; foreach ($k in 1..12) { $null = [IO.File]::ReadAllBytes("$d\f$k.bin") }; [IO.File]::Move("$d\f1.bin", "$V\deplace.bin"); $null = [IO.Directory]::GetFiles($d); [IO.File]::Delete("$V\deplace.bin"); $s = [IO.File]::Open("$d\f2.bin", 'Open'); $s.SetLength(1000); $s.Write($petit, 0, 60000); $s.Flush($true); $s.Dispose(); [IO.Directory]::Delete($d, $true) }
    'liens' = { param($i) $null = cmd /c "mklink `"$V\lien$i.bin`" fixe1.bin & mklink /D `"$V\liend$i`" . & mklink /J `"$V\jonction$i`" `"$V\`" 2>&1"; foreach ($n in "lien$i.bin", "liend$i\fixe2.bin", "jonction$i\fixe3.bin") { try { $null = [IO.File]::ReadAllBytes("$V\$n") } catch { $script:liens++ } }; $null = [IO.Directory]::GetFiles("$V\liend$i"); $null = cmd /c "del `"$V\lien$i.bin`" & rmdir `"$V\liend$i`" & rmdir `"$V\jonction$i`" 2>&1" }
    'ouvertures refusees' = { param($i) Refuser-Tout $i }
    'demontage force' = { param($i) $s = [IO.File]::Open("$V\ouvert.bin", 'Create'); $s.Write($petit, 0, 60000); $null = fsutil volume dismount $V; try { $s.Dispose() } catch { }; Attendre-Volume; $null = [IO.Directory]::GetFiles("$V\") }
    'disque attache et detache' = { param($i) Script "select vdisk file=$vhd", 'detach vdisk'; Script "select vdisk file=$vhd", 'attach vdisk'; Attendre-Volume; [IO.File]::WriteAllBytes("$V\copie.bin", $petit); $null = [IO.File]::ReadAllBytes("$V\copie.bin"); [IO.File]::Delete("$V\copie.bin") }
    # un fichier ferme et un fichier ouvert ont des donnees que Windows n'a pas encore ecrites ; rien n'est vide apres le retrait
    'disque arrache, fichiers fermes sans vidage' = { param($i) $s = [IO.File]::Open("$V\arrache.bin", 'Create'); foreach ($k in 1..20) { $s.Write($petit, 0, 60000) }; foreach ($k in 1..5) { [IO.File]::WriteAllBytes("$V\ferme$k.bin", $petit) }; Script "select vdisk file=$vhd", 'detach vdisk'; try { $s.Write($petit, 0, 60000) } catch { }; try { $s.Dispose() } catch { }; Script "select vdisk file=$vhd", 'attach vdisk'; Attendre-Volume }
    'disque arrache pendant une ecriture' = { param($i) $s = [IO.File]::Open("$V\arrache.bin", 'Create'); foreach ($k in 1..20) { $s.Write($petit, 0, 60000) }; Script "select vdisk file=$vhd", 'detach vdisk'; foreach ($k in 1..3) { try { $s.Write($petit, 0, 60000); $s.Flush($true) } catch { } }; try { $s.Dispose() } catch { }; Script "select vdisk file=$vhd", 'attach vdisk'; Attendre-Volume }
}
# le systeme de fichiers garde un temps les fichiers fermes, et Windows finit son travail en retard
function Mesurer { $null = fsutil volume dismount $V; Attendre-Volume; $null = [IO.Directory]::GetFiles("$V\"); Start-Sleep 6; [Etiquettes]::Lire() }
# une etiquette qui grossit a chacune des trois series, et ne revient pas ensuite
# - FatN, FatE et FatI viennent de listes de blocs deja liberes que Windows garde pour les redonner et vide peu a peu, jusqu'a 256 blocs par
#   liste : FAT32 fait de meme, et rien n'y reste sous le verificateur, qui s'en passe. Une fuite en laisserait bien plus, et FatF (les fichiers) avec ;
# - les etiquettes de Windows : au moins la moitie de ce qui a grossi doit rester
function Grossi($m, $tours) {
    $f = $m.Count - 1; foreach ($t in @($m[3].Keys)) { $b = @($m | ForEach-Object { if ($_[$t]) { $_[$t][0] } else { 0 } }); $z = @($m | ForEach-Object { if ($_[$t]) { $_[$t][1] } else { 0 } }); $e = @(1..3 | ForEach-Object { $b[$_] - $b[$_ - 1] }); $bas = @($e | Where-Object { $_ -lt $tours / 2 }).Count
        if ((Notre $t) -or $t -cin 'Devi', 'File', 'IoFc' -or $bas -eq 0) { [pscustomobject]@{ Etiquette = $t; Blocs = $b; Octets = $z; Ecarts = $e; Fuite = $bas -eq 0 -and $b[$f] - $b[0] -ge [Math]::Max($tours, ($b[3] - $b[0]) / 2); Croit = @($e | Where-Object { $_ -le 0 }).Count -eq 0 -and $b[$f] - $b[0] -ge 3 -and ($t -cnotin 'FatN', 'FatE', 'FatI' -or $b[$f] -ge 600) } } }
}
function Serie($nom, $tours, $faire, $attentes) {
    foreach ($i in 1..8) { & $faire $i }; $m = @(, (Mesurer)); $i = 100; foreach ($r in 1..3) { foreach ($k in 1..$tours) { $i++; & $faire $i }; $m += , (Mesurer); Dire "  serie $r" }
    # Windows garde un temps des fichiers fermes ou effaces, puis les rend : ce qui a grossi est mesure de nouveau, jusqu'a $attentes fois
    for ($q = 0; ; $q++) { $g = @(Grossi $m $tours); if ($q -ge $attentes -or @($g | Where-Object { $_.Fuite -or ($_.Croit -and (Notre $_.Etiquette)) }).Count -eq 0) { break }; Start-Sleep 24; $m += , (Mesurer) }
    $g
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=300 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'; $ref = @{}; $mont = @{}
foreach ($fs in 'NTFS', 'FAT32', 'FATX') {
    if ($fs -eq 'FATX') { Formater 'memoire' 'FATX' } elseif ($fs -eq 'FAT32') { $null = 'Y' | & format.com $V /FS:FAT32 /Q /Y /V:x 2>&1 }; foreach ($k in 0..8) { [IO.File]::WriteAllBytes("$V\fixe$k.bin", $petit) }; [IO.File]::WriteAllBytes("$V\protege.bin", $petit); [IO.File]::SetAttributes("$V\protege.bin", 'ReadOnly')
    # le fastfat de Microsoft a les memes etiquettes : il doit d'abord avoir rendu les siennes, sinon leur baisse cacherait une fuite
    if ($fs -eq 'FATX') { $avant = -1; for ($q = 0; $q -lt 12; $q++) { $h = Mesurer; $n = 0; foreach ($t in @($h.Keys)) { if (Notre $t) { $n += $h[$t][0] } }; if ($n -eq $avant) { break }; $avant = $n; Start-Sleep 20 }; Dire "  avant FATX, blocs Fat* : $n, apres $q attentes" }
    foreach ($nom in $passages.Keys) {
        if ($fs -eq 'FAT32' -and $nom -eq 'liens') { continue }       # FAT32 n'en a pas
        $tours = if ($nom -like 'disque*') { 8 } elseif ($nom -like 'demontage*') { 15 } else { 40 }; Dire "== $fs, $nom, 3 series de $tours"; $r = @(Serie $nom $tours $passages[$nom] $(if ($fs -eq 'FATX') { 8 } else { 2 })); if ($nom -eq 'liens') { Test "$fs, liens suivis" (-not $script:liens) "$($script:liens) refus"; $script:liens = 0 }; Test "$fs, $nom, volume monte a la fin" ((Format) -eq $fs) (Format)
        foreach ($x in $r) { if ($x.Fuite -or $x.Croit -or ($fs -ne 'NTFS' -and (Notre $x.Etiquette)) -or $x.Etiquette -cin 'Devi', 'File', 'IoFc') { Dire "    $($x.Etiquette) : blocs $($x.Blocs -join ' '), octets $($x.Octets -join ' ')" } }
        if ($fs -ne 'FATX') { $ref[$nom] = @($ref[$nom]) + @($r | Where-Object { $_.Fuite } | ForEach-Object { $_.Etiquette }); foreach ($x in $r) { if ($x.Ecarts[0] -gt 0) { $c = "$nom/$($x.Etiquette)"; $mont[$c] = [Math]::Max([int]$mont[$c], $x.Blocs[3] - $x.Blocs[0]) } } }
        else {
            $a = @($r | Where-Object { Notre $_.Etiquette }); Test "$nom, nos etiquettes vues" ($a.Count -gt 3) "$(@($a | ForEach-Object { $_.Etiquette }) -join ' ')"
            $g = @($a | Where-Object { $_.Croit }); Test "$nom, aucune de nos etiquettes ne grossit a chaque serie" ($g.Count -eq 0) "$(@($g | ForEach-Object { "$($_.Etiquette) +$($_.Ecarts -join ' +')" }) -join ', ')"
            # le reste de Windows alloue aussi pendant ce temps : une fuite grossit encore quand le passage recommence. Windows garde en reserve des blocs
            # deja liberes (FMsl : +212 avec FAT32, +224 avec FATX) : n'est une fuite que ce qui depasse la montee vue avec NTFS ou FAT32 d'un bloc par tour
            # d'une serie. Une fuite d'un bloc par tour en laisserait trois fois plus
            $r = @($r | Where-Object { (Notre $_.Etiquette) -or -not $mont["$nom/$($_.Etiquette)"] -or $_.Blocs[-1] - $_.Blocs[0] -gt $mont["$nom/$($_.Etiquette)"] + $tours })
            $g = @($r | Where-Object { $_.Fuite -and -not (Notre $_.Etiquette) -and $_.Etiquette -cnotin $ref[$nom] }); if ($g) { Dire "  a grossi : $(@($g | ForEach-Object { "$($_.Etiquette) $($_.Blocs -join ' ')" }) -join ', ') ; le passage recommence"; $n = @($g | ForEach-Object { $_.Etiquette }); $g = @(Serie $nom $tours $passages[$nom] 4 | Where-Object { $_.Fuite -and $_.Etiquette -cin $n -and $_.Blocs[-1] - $_.Blocs[0] -gt [int]$mont["$nom/$($_.Etiquette)"] + $tours }) }
            Test "$nom, rien d'autre ne grossit, sauf ce qui grossit aussi avec NTFS ou FAT32" ($g.Count -eq 0) "$(@($g | ForEach-Object { "$($_.Etiquette) +$($_.Ecarts -join ' +')" }) -join ', ')"
        }
    }
}
Verifier 'memoire'; Disque detach $vhd
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
