# Essai des drivers fatxfsd.sys et fatxvol.sys dans le Bac a sable Windows (lecture et ecriture). Resultats : C:\sortie.
# journal.txt : etapes de ce script ; driver.log : journal des drivers, chaque demande avec son resultat.
# Chaque etape est notee AVANT d'etre lancee : si le Bac a sable plante, la derniere ligne du journal dit ou.
$ErrorActionPreference = 'Continue'
$log = 'C:\sortie\journal.txt'; $B = 'C:\fatx-essai'; $W = 'C:\essai'; $script:ko = 0
function Dire($t) {
    Write-Host "$(Get-Date -Format HH:mm:ss) $t"
    $s = New-Object IO.FileStream $log, 'Append', 'Write', 'ReadWrite', 4096, 'WriteThrough'
    $o = [Text.Encoding]::UTF8.GetBytes("$(Get-Date -Format HH:mm:ss) $t`r`n"); $s.Write($o, 0, $o.Length); $s.Flush($true); $s.Dispose()
    if ($script:pas) { Start-Sleep -Milliseconds 1500 }      # le temps que suivi.ps1 envoie la ligne
}
function Test($nom, $ok, $detail = '') { if ($ok) { Dire "OK    $nom $detail" } else { $script:ko++; Dire "ECHEC $nom $detail" } }
function Ctl { $o = & "$B\fatxctl.exe" @args 2>&1; $script:code = $LASTEXITCODE; return ($o -join ' ') }
function Lettres { return @([IO.DriveInfo]::GetDrives() | Where-Object { $_.Name -notin $script:deja } | ForEach-Object { $_.Name.Substring(0, 2) }) }
function Attendre($n) { for ($i = 0; $i -lt 60; $i++) { $l = Lettres; if (@($l).Count -eq $n) { return $l }; Start-Sleep -Milliseconds 250 }; return Lettres }
# Compare tout le contenu d'un volume avec la liste attendue ; rend le nombre de differences.
function Comparer($l, $cle) {
    $d = 0; $vus = 0; $sha = [Security.Cryptography.SHA256]::Create()
    $att = @{}; foreach ($p in $script:attendu.$cle.PSObject.Properties) { $att[$p.Name] = $p.Value }
    foreach ($f in Get-ChildItem "$l\" -Recurse -File -Force) {
        $n = $f.FullName.Substring(3); $vus++
        if (-not $att.ContainsKey($n)) { $d++; Dire "  en trop : $n"; continue }
        if ($f.Length -ne $att[$n][0]) { $d++; Dire "  taille : $n $($f.Length)"; continue }
        try { $h = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($f.FullName))).Replace('-', '') } catch { $h = "$_" }
        if ($h -ne $att[$n][1]) { $d++; Dire "  contenu : $n $h" }
    }
    if ($vus -ne $att.Count) { $d++; Dire "  $vus fichiers vus, $($att.Count) attendus" }
    return $d
}
function Sha($octets) { return [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($octets)).Replace('-', '') }
# Verificateur independant du driver. Les espaces perdus sont benins ; les problemes graves ne le sont pas.
function Verifier($nom, $fichier, $ou = @()) {
    $o = (& "$B\fatxtool.exe" @ou $fichier check 2>&1) -join ' '
    Test "volume valide : $nom" ($o -match ' 0 problemes graves') $o
}
# Ecritures par les fonctions habituelles de Windows ; met a jour la liste attendue.
function Ecrire($x, $cle) {
    $a = $script:attendu.$cle; $rng = New-Object Random 5
    function Noter($n, $d) { $a | Add-Member -Force NoteProperty $n @($d.Length, (Sha $d)) }
    function Oublier($n) { $a.PSObject.Properties.Remove($n) }
    New-Item -ItemType Directory "$x\essai" -ErrorAction Stop | Out-Null
    foreach ($n in 0, 1, 511, 4096, 16385, 100000, 3000001) { $d = New-Object byte[] $n; $rng.NextBytes($d); [IO.File]::WriteAllBytes("$x\essai\f$n.bin", $d); Noter "essai\f$n.bin" $d }
    Dire '  ajouter a la fin'; $d = New-Object byte[] 70000; $rng.NextBytes($d)
    $f = [IO.File]::Open("$x\essai\f511.bin", 'Append'); $f.Write($d, 0, $d.Length); $f.Dispose(); Noter 'essai\f511.bin' ([IO.File]::ReadAllBytes("$x\essai\f511.bin")); if ((Get-Item "$x\essai\f511.bin").Length -ne 70511) { throw 'taille apres ajout' }
    Dire '  raccourcir'; $d = [IO.File]::ReadAllBytes("$x\essai\f100000.bin")[0..33332]; $f = [IO.File]::Open("$x\essai\f100000.bin", 'Open'); $f.SetLength(33333); $f.Dispose(); Noter 'essai\f100000.bin' ([byte[]]$d)
    Dire '  renommer et deplacer'; $v = $a.'essai\f4096.bin'; Oublier 'essai\f4096.bin'; New-Item -ItemType Directory "$x\essai\sous dossier" -ErrorAction Stop | Out-Null; Move-Item "$x\essai\f4096.bin" "$x\essai\sous dossier\deplace.bin" -ErrorAction Stop; $a | Add-Member -Force NoteProperty 'essai\sous dossier\deplace.bin' $v
    Dire '  supprimer'; Remove-Item "$x\essai\f1.bin" -ErrorAction Stop; Oublier 'essai\f1.bin'
    Dire '  remplacer'; $d = New-Object byte[] 50000; $rng.NextBytes($d); [IO.File]::WriteAllBytes("$x\essai\f16385.bin", $d); Noter 'essai\f16385.bin' $d
    Dire '  ecrire par une projection en memoire'; $m = [IO.MemoryMappedFiles.MemoryMappedFile]::CreateFromFile("$x\essai\projete.bin", 'Create', [NullString]::Value, 200000); $s = $m.CreateViewStream(); $d = New-Object byte[] 200000; $rng.NextBytes($d); $s.Write($d, 0, $d.Length); $s.Dispose(); $m.Dispose(); Noter 'essai\projete.bin' $d
    Dire '  copier un dossier'; $src = "$W\copie"; New-Item -ItemType Directory -Force "$src\a\b" | Out-Null; 1..60 | ForEach-Object { $d = New-Object byte[] $rng.Next(40000); $rng.NextBytes($d); $n = @('', 'a\', 'a\b\')[$_ % 3] + "c$_.dat"; [IO.File]::WriteAllBytes("$src\$n", $d); Noter "copie\$n" $d }
    $o = robocopy $src "$x\copie" /E /R:0 /NJH /NJS /NFL /NDL; if ($LASTEXITCODE -ge 8) { throw "robocopy $LASTEXITCODE : $($o -join ' ')" }
}
function Lit($f) { try { return Sha ([IO.File]::ReadAllBytes($f)) } catch { return "$_" } }
# Liens symboliques, jonctions et raccourcis, dans le volume et depuis NTFS. Tout est retire a la fin.
function Liens($x) {
    $r = Lit "$x\default.xbe"; $t = 'TDATA\Fichier 10.bin'; $rt = Lit "$x\$t"
    Dire '  lien symbolique vers un fichier'; $o = cmd /c "mklink `"$x\lien.xbe`" default.xbe 2>&1"; Test 'lien symbolique relatif' ((Lit "$x\lien.xbe") -eq $r) "$o"
    $o = cmd /c "mklink `"$x\lien2.xbe`" `"$x\default.xbe`" 2>&1"; Test 'lien symbolique absolu' ((Lit "$x\lien2.xbe") -eq $r) "$o"
    Dire '  jonction'; $o = cmd /c "mklink /J `"$x\jonction`" `"$x\TDATA`" 2>&1"; Test 'jonction' ((Lit "$x\jonction\Fichier 10.bin") -eq $rt) "$o"
    Dire '  lien symbolique vers un dossier'; $o = cmd /c "mklink /D `"$x\essai\dossier`" ..\TDATA 2>&1"; Test 'lien de dossier relatif' ((Lit "$x\essai\dossier\Fichier 10.bin") -eq $rt) "$o"
    Dire '  liens sur NTFS vers FATX'; $o = cmd /c "mklink /J `"$W\versfatx`" `"$x\TDATA`" 2>&1"; Test 'jonction NTFS vers FATX' ((Lit "$W\versfatx\Fichier 10.bin") -eq $rt) "$o"
    $o = cmd /c "mklink `"$W\versfatx.xbe`" `"$x\default.xbe`" 2>&1"; Test 'lien NTFS vers FATX' ((Lit "$W\versfatx.xbe") -eq $r) "$o"
    [IO.File]::WriteAllText("$W\cible.txt", 'ntfs'); $o = cmd /c "mklink `"$x\versntfs.txt`" `"$W\cible.txt`" 2>&1"; Test 'lien FATX vers NTFS' ((Get-Content "$x\versntfs.txt") -eq 'ntfs') "$o"
    Dire '  ce que Windows en dit'; $g = Get-Item "$x\jonction" -Force; Test 'reconnu par PowerShell' ($g.LinkType -eq 'Junction' -and "$($g.Attributes)" -match 'ReparsePoint') "$($g.LinkType) $($g.Target) $($g.Attributes)"
    $o = (fsutil reparsepoint query "$x\lien.xbe" 2>&1) -join ' '; Test 'fsutil' ($LASTEXITCODE -eq 0) $o; Dire ('  dir : ' + ((cmd /c "dir /a $x\ 2>&1" | Select-String 'lien|jonction') -join ' | '))
    Dire '  ecrire a travers la jonction'; [IO.File]::WriteAllText("$x\jonction\par la jonction.txt", 'ok'); Test 'ecrire a travers la jonction' ((Get-Content "$x\TDATA\par la jonction.txt") -eq 'ok'); Remove-Item "$x\TDATA\par la jonction.txt"
    Dire '  deplacer vers un dossier atteint par un lien'; New-Item -ItemType Directory "$W\ntfs cible" -Force | Out-Null; $null = cmd /c "mklink /J `"$x\vers ntfs`" `"$W\ntfs cible`" 2>&1"
    # origine, arrivee par le lien, place reelle : meme volume par une jonction et par un lien symbolique, puis un autre volume dans les deux sens
    foreach ($m in @(@('meme volume, jonction', "$x\dep.txt", "$x\jonction\dep a.txt", "$x\TDATA\dep a.txt"), @('meme volume, lien symbolique', "$x\dep.txt", "$x\essai\dossier\dep b.txt", "$x\TDATA\dep b.txt"),
            @('meme volume, jonction sur NTFS', "$x\dep.txt", "$W\versfatx\dep c.txt", "$x\TDATA\dep c.txt"), @('NTFS vers FATX', "$W\dep.txt", "$x\jonction\dep d.txt", "$x\TDATA\dep d.txt"), @('FATX vers NTFS', "$x\dep.txt", "$x\vers ntfs\dep e.txt", "$W\ntfs cible\dep e.txt"))) {
        foreach ($c in 'move', 'api') {
            [IO.File]::WriteAllText($m[1], 'deplace'); $o = ''
            if ($c -eq 'move') { $o = cmd /c "move `"$($m[1])`" `"$($m[2])`" 2>&1" } else { try { [IO.File]::Move($m[1], $m[2]) } catch { $o = "$_" } }
            $ok = (Test-Path $m[3]) -and (Get-Content $m[3]) -eq 'deplace' -and -not (Test-Path $m[1]); Test "deplacer par un lien, $($m[0]), $c" $ok "$o"
            if ($ok) { $n = 'renomme.txt'; $o = cmd /c "ren `"$($m[2])`" $n 2>&1"; $v = Join-Path (Split-Path $m[3]) $n; Test "renommer par un lien, $($m[0]), $c" (Test-Path $v) "$o"; Remove-Item $v -ErrorAction SilentlyContinue }
            Remove-Item $m[1], $m[3] -ErrorAction SilentlyContinue
        }
    }
    $null = cmd /c "rmdir `"$x\vers ntfs`" & rmdir /s /q `"$W\ntfs cible`" 2>&1"
    # un dossier vers lui-meme ou vers un de ses sous-dossiers, par appel direct : cmd et l'Explorateur refusent avant le driver
    Dire '  dossier deplace dans lui-meme'; Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; using System.Threading; public static class Dd {
        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, int f);
        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t);
        [DllImport("kernel32", SetLastError = true)] static extern bool SetFileInformationByHandle(IntPtr h, int c, byte[] b, int n); [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
        public static IntPtr Ouvrir(string n) { return CreateFileW(n, 0x80010000, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero); } public static void Fermer(IntPtr h) { CloseHandle(h); }
        public static int Move(string a, string b) { return MoveFileExW(a, b, 0) ? 0 : Marshal.GetLastWin32Error(); }
        public static int Info(string a, string b) { IntPtr h = Ouvrir(a); if (h == new IntPtr(-1)) return -Marshal.GetLastWin32Error(); byte[] n = System.Text.Encoding.Unicode.GetBytes(b), o = new byte[22 + n.Length + 2]; BitConverter.GetBytes(n.Length).CopyTo(o, 16); n.CopyTo(o, 20);
            int e = SetFileInformationByHandle(h, 3, o, o.Length) ? 0 : Marshal.GetLastWin32Error(); CloseHandle(h); return e; }
        // deux deplacements croises en meme temps : rend le nombre de tours ou les deux ont reussi
        public static int Croiser(string d, int tours) { int deux = 0; for (int i = 0; i < tours; i++) { int[] r = new int[2]; string a = d + "\\ca", b = d + "\\cb"; System.IO.Directory.CreateDirectory(a); System.IO.Directory.CreateDirectory(b); System.IO.File.WriteAllText(a + "\\fa", "a"); System.IO.File.WriteAllText(b + "\\fb", "b");
            using (Barrier g = new Barrier(2)) { Thread t = new Thread(() => { g.SignalAndWait(); r[0] = Move(a, b + "\\ca"); }); t.Start(); g.SignalAndWait(); r[1] = Move(b, a + "\\cb"); t.Join(); }
            if (r[0] == 0 && r[1] == 0) deux++; if (System.IO.Directory.GetFiles(d, "f?", System.IO.SearchOption.AllDirectories).Length != 2) return -1 - i;
            foreach (string k in new[] { a, b }) if (System.IO.Directory.Exists(k)) System.IO.Directory.Delete(k, true); } return deux; } }'
    $rep = @{}; foreach ($q in @(@('NTFS', "$W\soi"), @('FATX', "$x\soi"))) {
        $s = $q[1]; $null = New-Item -ItemType Directory "$s\pa\pb\pc" -Force; [IO.File]::WriteAllText("$s\pa\f", 'un'); [IO.File]::WriteAllText("$s\pa\pb\f", 'deux'); [IO.File]::WriteAllText("$s\pa\pb\pc\f", 'trois'); $null = cmd /c "mklink /J `"$s\pj`" `"$s\pa`" & mklink /D `"$s\pl`" pa\pb 2>&1"
        $codes = @(); $bon = $true; foreach ($ouv in $null, "$s\pa", "$s\pa\pb") { foreach ($v in 'pa\n', 'pa\pb\n', 'pa\pb\pc\n', 'PA\n', 'pa\pa', 'pj\n', 'pl\n', 'pa\un nom bien trop long pour la console, plus de 42 lettres', ('pa\' + 'x' * 300)) { foreach ($api in 'Move', 'Info') {
            $h = $null; if ($ouv) { $h = [Dd]::Ouvrir($ouv) }; $e = [Dd]::$api("$s\pa", "$s\$v"); if ($h) { [Dd]::Fermer($h) }; $codes += $e
            if ($e -eq 0 -or (Get-Content "$s\pa\f") -ne 'un' -or (Get-Content "$s\pa\pb\f") -ne 'deux' -or (Get-Content "$s\pa\pb\pc\f") -ne 'trois') { $bon = $false; Dire "  $($q[0]), $api, pa vers $v, ouvert ailleurs : $ouv, reponse $e" } } } }
        $rep[$q[0]] = $codes -join ' '; Test "dossier deplace dans lui-meme, $($q[0])" $bon "$($codes.Count) demandes, reponses $(($codes | Group-Object | ForEach-Object { "$($_.Name) x$($_.Count)" }) -join ', ')"
        $n = [Dd]::Croiser("$s\croise", 100); Test "deplacements croises en meme temps, $($q[0])" ($n -eq 0) "100 tours, $n avec deux reussites"
        $o = [Dd]::Move("$s\pa\pb", "$s\sorti"); Test "sortir un sous-dossier, $($q[0])" ($o -eq 0 -and (Get-Content "$s\sorti\pc\f") -eq 'trois') "$o"; $null = cmd /c "rmdir `"$s\pj`" & rmdir `"$s\pl`" & rmdir /s /q `"$s`" 2>&1"
    }
    Dire "  memes reponses que NTFS : $($rep.NTFS -eq $rep.FATX)"
    # vidage et verrouillage du volume pendant que d'autres programmes creent, ferment, deplacent et effacent : les listes de fichiers changent sous le vidage
    Dire '  vidage du volume contre fermetures'; Add-Type -TypeDefinition 'using System; using System.IO; using System.Threading; using System.Runtime.InteropServices; public static class Course {
        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t); [DllImport("kernel32")] static extern bool FlushFileBuffers(IntPtr h); [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
        [DllImport("kernel32", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, IntPtr i, int il, IntPtr o, int ol, out int n, IntPtr z);
        public static string Lancer(string v, string d, int ms) { int fichiers = 0, faux = 0, vidages = 0, refus = 0, verrous = 0; string dit = ""; bool fin = false; Thread[] t = new Thread[7]; Directory.CreateDirectory(d);
            for (int k = 0; k < 7; k++) { int m = k; t[k] = new Thread(() => { Random r = new Random(m); int j = 0; byte[] o = new byte[70000]; r.NextBytes(o); while (!fin) { try {
                if (m == 5) { IntPtr h = CreateFileW(v, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h != new IntPtr(-1)) { if (FlushFileBuffers(h)) Interlocked.Increment(ref vidages); else Interlocked.Increment(ref refus); CloseHandle(h); } continue; }
                if (m == 6) { IntPtr h = CreateFileW(v, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); int n; if (h != new IntPtr(-1)) { if (DeviceIoControl(h, 0x90018, IntPtr.Zero, 0, IntPtr.Zero, 0, out n, IntPtr.Zero)) { Interlocked.Increment(ref verrous); DeviceIoControl(h, 0x9001C, IntPtr.Zero, 0, IntPtr.Zero, 0, out n, IntPtr.Zero); } CloseHandle(h); } Thread.Sleep(50); continue; }
                string e = d + "\\" + m + "_" + j++ % 20, f = e + "\\f", g = d + "\\g" + m; int l = r.Next(70000); if (File.Exists(g)) File.Delete(g); Directory.CreateDirectory(e); using (FileStream s = new FileStream(f, FileMode.Create)) { s.Write(o, 0, l); if (j % 3 == 0) s.Flush(true); }
                File.Move(f, g); if (new FileInfo(g).Length != l) Interlocked.Increment(ref faux); File.Delete(g); Directory.Delete(e); Interlocked.Increment(ref fichiers); } catch (Exception x) { if (m < 5) { dit = x.Message; Thread.Sleep(1); } } } }); t[k].Start(); }
            Thread.Sleep(ms); fin = true; foreach (Thread x in t) if (!x.Join(60000)) return "BLOQUE"; return (faux == 0 && fichiers > 100 && vidages > 10 ? "OK " : "FAUX ") + fichiers + " fichiers, " + faux + " faux, " + vidages + " vidages, " + refus + " refuses, " + verrous + " verrous ; " + dit; } }'
    $o = [Course]::Lancer("\\.\$x", "$x\course", 20000); Test 'vidage du volume contre fermetures' ($o -like 'OK *') $o; $null = cmd /c "rmdir /s /q `"$x\course`" 2>&1"
    Dire '  renommer les liens'; Rename-Item "$x\lien.xbe" 'lien renomme.xbe'; cmd /c "ren `"$x\jonction`" jonction2"; Test 'liens renommes' ((Lit "$x\lien renomme.xbe") -eq $r -and (Lit "$x\jonction2\Fichier 10.bin") -eq $rt)
    Dire '  raccourci'; $s = New-Object -ComObject WScript.Shell; $c = $s.CreateShortcut("$x\raccourci.lnk"); $c.TargetPath = "$x\default.xbe"; $c.Save(); Test 'raccourci .lnk' ($s.CreateShortcut("$x\raccourci.lnk").TargetPath -eq "$x\default.xbe") $s.CreateShortcut("$x\raccourci.lnk").TargetPath
    $o = cmd /c "mklink /H `"$x\physique.xbe`" `"$x\default.xbe`" 2>&1"; Test 'lien physique refuse' (-not (Test-Path "$x\physique.xbe")) "$o"
    Dire '  supprimer un dossier qui contient une jonction'; New-Item -ItemType Directory "$x\tmp" | Out-Null; $null = cmd /c "mklink /J `"$x\tmp\j`" `"$x\TDATA`" 2>&1"; $o = cmd /c "rmdir /s /q `"$x\tmp`" 2>&1"; Test 'suppression sans suivre la jonction' (-not (Test-Path "$x\tmp") -and (Lit "$x\$t") -eq $rt) "$o"
    Dire '  supprimer les liens'; $o = cmd /c "rmdir `"$x\jonction2`" & rmdir `"$x\essai\dossier`" & rmdir `"$W\versfatx`" & del `"$x\lien renomme.xbe`" `"$x\lien2.xbe`" `"$x\versntfs.txt`" `"$x\raccourci.lnk`" `"$W\versfatx.xbe`" 2>&1"
    Test 'liens supprimes, cibles gardees' (-not (Test-Path "$x\jonction2") -and -not (Test-Path "$x\lien2.xbe") -and (Lit "$x\default.xbe") -eq $r -and (Lit "$x\$t") -eq $rt) "$o"
}
# Commandes d'optimisation et de verification ; les reponses de defrag et de chkdsk sont seulement notees.
function Entretien($x) {
    Dire ('  defrag de Windows : ' + ((defrag.exe $x /O 2>&1 | Where-Object { "$_".Trim() }) -join ' | ') + " code $LASTEXITCODE")
    try { $o = (Optimize-Volume -DriveLetter $x[0] -Verbose -ErrorAction Stop 4>&1) -join ' ' } catch { $o = "$_" }; Dire "  Optimize-Volume : $o"
    $o = Ctl optimiser $x; Dire "  fatxctl optimiser : $o, code $($script:code)"
    $o = Ctl defragmenter $x; Test 'defragmenter' ($script:code -eq 0) $o
    $o = Ctl verifier $x; Test 'verifier' ($script:code -in 0, 2) "$o, code $($script:code)"
    $o = Ctl reparer $x; Test 'reparer' ($script:code -in 0, 1) "$o, code $($script:code)"
}
# Un disque interne doit se comporter comme un disque NTFS : fixe, lettre retenue, mode hors connexion, lecture seule.
function Interne($vhd) {
    $script:monte = $false
    function Brancher { $null = diskpart /s "$W\a.txt"; $script:monte = $true; $m = @(Attendre 3); $script:num = (Get-DiskImage -ImagePath $vhd).Number; return $m }
    function Debrancher { $null = diskpart /s "$W\d.txt"; $script:monte = $false; $null = Attendre 0 }
    $l = @(Brancher); if ($l.Count -ne 3) { Test 'disque interne : volumes' $false ($l -join ' '); return }
    $x = $l[0]; $s = New-Object IO.DriveInfo $x
    Test 'vu comme un disque fixe' ($s.DriveType -eq 'Fixed') "$($s.DriveType), disque $($script:num)"
    Dire ('  Get-Disk : ' + ((Get-Disk -Number $script:num | Format-List Number, BusType, PartitionStyle, OperationalStatus, IsOffline, IsReadOnly | Out-String).Trim() -replace '\s+', ' '))
    Dire ('  Get-Volume : ' + ((Get-Volume -ErrorAction SilentlyContinue | Out-String).Trim() -replace '\r?\n', ' | '))
    Set-Content "$W\v.txt" "list volume`r`nselect disk $($script:num)`r`ndetail disk" -Encoding ascii; Dire ('  diskpart : ' + ((diskpart /s "$W\v.txt" | Where-Object { "$_".Trim() }) -join ' | '))
    Dire '  changer la lettre'; $o = Ctl lettre $x 'T:'; Test 'changer la lettre' (($script:code -eq 0) -and (Test-Path 'T:\default.xbe') -and -not (Test-Path "$x\")) $o
    Debrancher; $m = @(Brancher); Test 'lettre retenue apres un retrait' ((Test-Path 'T:\default.xbe') -and $m.Count -eq 3) ($m -join ' ')
    Dire '  retirer la lettre'; $o = Ctl lettre 'T:' aucune; $g = if ($o -match '\\\\\?\\Volume\S+') { $Matches[0] }; Debrancher; $null = diskpart /s "$W\a.txt"; Start-Sleep 3; $m = @(Lettres); Test 'pas de lettre rendue si elle a ete retiree' ($m.Count -eq 2) ($m -join ' ')
    $o = mountvol $x $g 2>&1; Test 'lettre remise avec mountvol' (Test-Path "$x\default.xbe") "$o"
    foreach ($ouvert in $false, $true) {
        $d = New-Object byte[] 300000; (New-Object Random 9).NextBytes($d); [IO.File]::WriteAllBytes("$x\hors connexion.bin", $d); $f = $null; if ($ouvert) { $f = [IO.File]::OpenRead("$x\default.xbe") }
        Dire "  mettre hors connexion, fichier ouvert : $ouvert"; try { Set-Disk -Number $script:num -IsOffline $true -ErrorAction Stop; $o = '' } catch { $o = "$_" }
        $m = @(Attendre 0); Test 'volumes retires hors connexion' ($m.Count -eq 0) "$($m -join ' ') $o"; if ($f) { $f.Dispose() }
        Set-Disk -Number $script:num -IsOffline $false; $m = @(Attendre 3); Test 'volumes rendus en ligne' ($m.Count -eq 3 -and $m -contains $x) ($m -join ' ')
        Test 'fichier ecrit juste avant' ((Lit "$x\hors connexion.bin") -eq (Sha $d)); Remove-Item "$x\hors connexion.bin" -ErrorAction SilentlyContinue
    }
    Debrancher; Dire '  disque en lecture seule'; Set-Content "$W\r.txt" "select vdisk file=$vhd`r`nattach vdisk readonly" -Encoding ascii; $null = diskpart /s "$W\r.txt"; $m = @(Attendre 3); $x = $m[0]; try { [IO.File]::WriteAllText("$x\interdit.txt", 'x'); $o = 'ecriture acceptee' } catch { $o = "$_" }
    Dire "  lecture $(Test-Path "$x\default.xbe"), ecriture : $o"; Test 'lecture seule respectee' ((Test-Path "$x\default.xbe") -and $o -ne 'ecriture acceptee')
    Debrancher
}
# Disque sans table, volume trouve par sa seule place (carte memoire Xbox 360) : le disque peut avoir ete chiffre en entier depuis.
# Rien n'est ecrit avant la premiere ecriture demandee, meme par Windows, et pas d'optimisation automatique. Avec la signature d'un
# autre systeme : pas de volume, pas d'evenement 55, rien d'ecrit.
function Place {
    $v = "$W\place.vhd"; $o = 0x7FF000; $i = [IO.File]::ReadAllBytes("$B\images\xtaf.img"); $script:attendu = Get-Content "$B\images\attendu.json" -Raw | ConvertFrom-Json; $t = [long]$o + $i.Length; $p = [IO.File]::ReadAllBytes("$B\images\vhd.pied"); $c = [int][Math]::Floor($t / 512 / 1008)
    for ($k = 0; $k -lt 8; $k++) { $p[47 - $k] = $p[55 - $k] = [byte](($t -shr (8 * $k)) -band 255) }; $p[56] = [byte]($c -shr 8); $p[57] = [byte]($c -band 255); [guid]::NewGuid().ToByteArray().CopyTo($p, 68)
    64..67 | ForEach-Object { $p[$_] = 0 }; $z = [uint32]0; foreach ($q in $p) { $z += $q }; $z = [BitConverter]::GetBytes([uint32]::MaxValue - $z); [Array]::Reverse($z); $z.CopyTo($p, 64)
    function Neuf($ou, $signature) { $s = [IO.File]::Create($v); $s.Position = $o; $s.Write($i, 0, $i.Length); $s.Write($p, 0, 512); if ($signature) { $s.Position = $ou; $s.Write($signature, 0, $signature.Length) }; $s.Dispose() }
    function Reste { $s = [IO.File]::OpenRead($v); $s.Position = $o; $d = New-Object byte[] $i.Length; $n = 0; while ($n -lt $d.Length) { $n += $s.Read($d, $n, $d.Length - $n) }; $s.Dispose(); Sha $d }
    function Brancher($n) { Set-Content "$W\p.txt" "select vdisk file=$v`r`nattach vdisk" -Encoding ascii; $null = diskpart /s "$W\p.txt"; Attendre $n }
    function Debrancher { Set-Content "$W\p.txt" "select vdisk file=$v`r`ndetach vdisk" -Encoding ascii; $null = diskpart /s "$W\p.txt"; $null = Attendre 0 }
    Neuf; $h = Reste; $l = @(Brancher 1); if ($l.Count -ne 1) { Test 'place seule : volume' $false "$l"; Debrancher; return }; $x = $l[0]
    $n = Comparer $x 'xtaf0'; Test 'place seule : contenu' ($n -eq 0) "$n difference(s)"; $e = Ctl entretien; Test 'place seule : pas d''optimisation automatique' ("$e" -match "$x.*(rien n'a ete ecrit|nothing was written)") "$e"
    if ($script:ko) { Get-Content C:\sortie\driver.log -Encoding UTF8 | Select-String 'premiere ecriture demandee' -Context 40, 2 | Select-Object -Last 1 | ForEach-Object { "$_" -split "`r?`n" } | ForEach-Object { Dire "    $_" } }
    Start-Sleep 60; Dire "  a la racine : $((Get-ChildItem "$x\" -Force).Name -join ', ')"; Debrancher; $g = Reste; Test 'place seule : rien d''ecrit apres une minute et une lecture complete' ($g -eq $h)
    $x = @(Brancher 1)[0]; $f = [IO.File]::OpenRead("$x\default.xbe"); [IO.File]::WriteAllText("$x\premier.txt", 'premier'); $f.Dispose(); $n = Comparer $x 'xtaf0'; $e = Ctl entretien; Test 'place seule : ordinaire apres une ecriture' ($n -eq 2 -and (Get-Content "$x\premier.txt") -eq 'premier' -and "$e" -notmatch "rien n'a ete ecrit|nothing was written") "$n difference(s), $e"
    Debrancher; $x = @(Brancher 1)[0]; Test 'place seule : ecriture gardee' ((Get-Content "$x\premier.txt") -eq 'premier'); Debrancher; Verifier 'place seule' $v @('-o', '0x7FF000', '-l', "$($i.Length)")
    $a = [Text.Encoding]::GetEncoding(28591)
    foreach ($q in @('LUKS, disque entier', 0, "LUKS$([char]0xBA)$([char]0xBE)"), @('BitLocker, disque entier', 3, '-FVE-FS-'), @('RAID Linux', ($o + 4096), "$([char]0xFC)N+$([char]0xA9)$([char]1)$([char]0)$([char]0)$([char]0)"), @('Btrfs', ($o + 65600), '_BHRfS_M')) {
        Neuf $q[1] $a.GetBytes($q[2]); $h = Reste; $t = Get-Date; $l = @(Brancher 1); Start-Sleep 2; $e = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55; StartTime = $t } -ErrorAction SilentlyContinue).Count; Debrancher
        Test "ancien volume sous $($q[0]) : ignore" ($l.Count -eq 0 -and $e -eq 0 -and (Reste) -eq $h) "$($l.Count) volume, $e evenement"
    }
    Remove-Item $v
}
# Volume abime pendant l'usage : Windows prie de regarder le volume (support retire puis revenu, une fois), qui reste monte ; etat lu sans droit d'ecriture, puis la fenetre de reparation de Windows.
function Reparation {
    Add-Type -TypeDefinition 'using System; using System.Collections.Generic; using System.Threading; using System.Runtime.InteropServices;
    [ComImport, Guid("504b27aa-001f-4179-9ad0-663a37c317a9"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] public interface IReparer { [PreserveSig] int Show(IntPtr w, [MarshalAs(UnmanagedType.LPWStr)] string lecteur); }
    public static class E {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t);
        [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, IntPtr i, int il, out uint o, int ol, out int n, IntPtr p); [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
        [StructLayout(LayoutKind.Sequential, Size = 416)] struct Filtre { public uint taille, options, genre, zero; public IntPtr cible; }
        delegate uint Rappel(IntPtr h, IntPtr c, uint action, IntPtr d, uint n); static Rappel rappel; static IntPtr abonnement, volume; public static List<string> Vus = new List<string>();
        [DllImport("cfgmgr32.dll")] static extern uint CM_Register_Notification(ref Filtre f, IntPtr c, Rappel r, out IntPtr h); [DllImport("cfgmgr32.dll")] static extern uint CM_Unregister_Notification(IntPtr h);
        public static string Etat(string l) { IntPtr h = CreateFileW(@"\\.\" + l, 0x80000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); uint o; int n; bool r = DeviceIoControl(h, 0x90078, IntPtr.Zero, 0, out o, 4, out n, IntPtr.Zero); string t = r + " " + n + " " + o; CloseHandle(h); return t; }
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern uint QueryDosDevice(string n, System.Text.StringBuilder s, int t); public static string Nom(string l) { var s = new System.Text.StringBuilder(500); QueryDosDevice(l, s, 500); return s.ToString(); }
        [DllImport("advapi32.dll")] static extern bool SaferCreateLevel(uint p, uint n, uint o, out IntPtr l, IntPtr r); [DllImport("advapi32.dll")] static extern bool SaferComputeTokenFromLevel(IntPtr l, IntPtr e, out IntPtr s, uint f, IntPtr r);
        [DllImport("advapi32.dll")] static extern bool ImpersonateLoggedOnUser(IntPtr t); [DllImport("advapi32.dll")] static extern bool RevertToSelf();
        // sans droits administrateur, comme un programme ordinaire
        public static string EtatSimple(string l) { IntPtr v, t; if (!SaferCreateLevel(2, 0x20000, 1, out v, IntPtr.Zero) || !SaferComputeTokenFromLevel(v, IntPtr.Zero, out t, 0, IntPtr.Zero) || !ImpersonateLoggedOnUser(t)) return "pas de jeton";
            IntPtr h = CreateFileW(@"\\.\" + l, 0x1000A0, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); int e = Marshal.GetLastWin32Error(); RevertToSelf(); if (h == (IntPtr)(-1)) return "refuse " + e; uint o; int n; bool r = DeviceIoControl(h, 0x90078, IntPtr.Zero, 0, out o, 4, out n, IntPtr.Zero); CloseHandle(h); return r + " " + n + " " + o; }
        public static uint Ecouter(string l) { volume = CreateFileW(@"\\.\" + l, 0x80000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); Filtre f = new Filtre(); f.taille = (uint)Marshal.SizeOf(typeof(Filtre)); f.genre = 1; f.cible = volume;
            rappel = (h, c, a, d, n) => { string t = a.ToString(); if (a == 6) t += " " + Marshal.PtrToStructure(IntPtr.Add(d, 8), typeof(Guid)); lock (Vus) Vus.Add(t); if (a == 2) { CloseHandle(volume); volume = IntPtr.Zero; } return 0; };
            return CM_Register_Notification(ref f, IntPtr.Zero, rappel, out abonnement); }
        public static void Fermer() { if (volume != IntPtr.Zero) CloseHandle(volume); volume = IntPtr.Zero; }
        public static void Finir() { CM_Unregister_Notification(abonnement); Fermer(); }
        [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
        [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr apres, int x, int y, int l, int t, uint f); [StructLayout(LayoutKind.Sequential)] struct Pt { public int x, y; }
        [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(Pt p); [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h, uint f); static IntPtr Sous(int x, int y) { Pt p; p.x = x; p.y = y; return GetAncestor(WindowFromPoint(p), 2); }
        public static string Devant(IntPtr h, int x, int y) { bool a = Sous(x, y) == h; SetWindowPos(h, (IntPtr)(-1), 0, 0, 0, 0, 3); Thread.Sleep(300); return a + " puis " + (Sous(x, y) == h); }
        public static void Clic(int x, int y) { SetCursorPos(x, y); Thread.Sleep(300); mouse_event(2, 0, 0, 0, UIntPtr.Zero); mouse_event(4, 0, 0, 0, UIntPtr.Zero); }
        public static string Fin = "ouverte"; public static void Fenetre(string l) { var t = new Thread(() => { try { var o = (IReparer)Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("a4c31131-ff70-4984-afd6-0609ced53ad6"))); Fin = "rendu " + o.Show(IntPtr.Zero, l).ToString("x"); } catch (Exception e) { Fin = e.Message; } });
            t.SetApartmentState(ApartmentState.STA); t.IsBackground = true; t.Start(); } }'
    $null = diskpart /s "$W\a.txt"; $x = @(Attendre 3)[0]; $r = [E]::Etat($x); Test 'etat lu sans droit d''ecriture, volume sain' ($r -eq 'True 4 0') $r
    $r = [E]::Ecouter($x); Test 'inscription aux evenements du volume' ($r -eq 0) "code $r"
    # un fichier reste ouvert et ecrit pendant la demande : le volume n'est pas demonte
    $s = [IO.File]::Open("$x\temoin.bin", 'Create'); $d = New-Object byte[] 300000; (New-Object Random 9).NextBytes($d); $s.Write($d, 0, 100000); $lettres = "$(Lettres)"
    function Demandes { "$(@([E]::Vus -match 'd07433c1').Count) $(@([E]::Vus -match 'd07433c0').Count)" }
    $avant = Get-Date; $null = fsutil dirty set $x; $null = fsutil dirty set $x; for ($k = 0; $k -lt 40 -and -not ([E]::Vus -match 'd07433c0'); $k++) { Start-Sleep -Milliseconds 250 }; $s.Write($d, 100000, 100000); Start-Sleep 5
    Test 'reparation demandee a Windows, une fois' ((Demandes) -eq '1 1') ([E]::Vus -join ' | ')
    $s.Write($d, 200000, 100000); $s.Flush($true); $s.Dispose(); Test 'volume utilisable pendant et apres la demande' ((Lit "$x\temoin.bin") -eq (Sha $d) -and "$(Lettres)" -eq $lettres) "$(Lettres)"
    # a l'ouverture de session, la tache planifiee le demande encore ; pas pour un volume sain
    $o = Ctl alerte; for ($k = 0; $k -lt 40 -and (Demandes) -ne '2 2'; $k++) { Start-Sleep -Milliseconds 250 }; Start-Sleep 2; Test 'reparation demandee par fatxctl' ($script:code -eq 0 -and (Demandes) -eq '2 2' -and @([regex]::Matches($o, '[A-Z]: ')).Count -eq 1) "$o ; $([E]::Vus -join ' | ')"
    Remove-Item "$x\temoin.bin"; $r = [E]::Etat($x); Test 'etat lu sans droit d''ecriture, volume abime' ($r -eq 'True 4 1') $r
    [E]::Fermer(); [E]::Finir(); [E]::Vus.Clear(); $r = [E]::EtatSimple($x); Test 'etat lu sans droits d''administrateur' ($r -eq 'True 4 1') $r
    # evenement 55 du journal Systeme : VolFormat compare son nom de volume a celui de la lettre
    $nom = [E]::Nom($x); for ($k = 0; $k -lt 40; $k++) { $ev = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55; StartTime = $avant } -ErrorAction SilentlyContinue); if ($ev) { break }; Start-Sleep -Milliseconds 250 }
    Start-Sleep 1; $ev = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55; StartTime = $avant } -ErrorAction SilentlyContinue); $ev | ForEach-Object { Dire "  $($_.ToXml())" }
    Test 'evenement 55, une fois, au nom du volume' ($ev.Count -eq 1 -and $ev[0].Level -eq 2 -and $ev[0].ProviderName -eq 'fatxfsd' -and @($ev[0].Properties | ForEach-Object { "$($_.Value)" }) -contains $nom) "$($ev.Count), $nom"
    # la fenetre de Windows cherche U + nom du systeme de fichiers + .dll dans System32
    $n = (New-Object IO.DriveInfo $x).DriveFormat; Dire "  nom du systeme de fichiers : $n"; $dll = 'C:\Windows\System32\ufatx.dll'; $deja = Test-Path $dll; if (-not $deja) { Copy-Item "$B\ufatx.dll" $dll }; Test 'DLL au nom attendu par Windows' (Test-Path "C:\Windows\System32\U$n.dll")
    try {
        Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes; $A = [Windows.Automation.AutomationElement]; $T = [Windows.Automation.Condition]::TrueCondition
        if (-not (Get-Process explorer -ErrorAction SilentlyContinue)) { Start-Process explorer; Start-Sleep 5 }
        # ce programme est lance cache : Windows cache aussi la premiere fenetre qu'il montre, d'ou une fenetre vide avant la vraie
        Add-Type -AssemblyName System.Windows.Forms; foreach ($k in 1..2) { $f = New-Object Windows.Forms.Form; $f.Show(); $f.Close(); $f.Dispose() }
        [E]::Fenetre("$x\"); $fait = $false; $vu = @()
        for ($k = 0; $k -lt 20 -and -not $fait; $k++) {
            Start-Sleep 1
            foreach ($f in $A::RootElement.FindAll([Windows.Automation.TreeScope]::Children, $T)) {
                if ($f.Current.ClassName -in 'Progman', 'Shell_TrayWnd', 'CabinetWClass', 'ConsoleWindowClass') { continue }
                foreach ($e in $f.FindAll([Windows.Automation.TreeScope]::Descendants, $T)) {
                    if ($e.Current.Name) { $vu += $e.Current.Name }
                    if (-not $fait -and $f.Current.ProcessId -eq $PID -and $e.Current.Name -match '^R.par|^Repair' -and "$($e.Current.ControlType.ProgrammaticName)" -match 'Button|Link|Custom|Pane|Group' -and $e.Current.Name -ne $f.Current.Name) { $c = $e.Current.BoundingRectangle; $c = [int]($c.X + $c.Width / 2), [int]($c.Y + $c.Height / 2); $devant = [E]::Devant([IntPtr]$f.Current.NativeWindowHandle, $c[0], $c[1]); [E]::Clic($c[0], $c[1]); $fait = $true }
                }
            }
        }
        Dire "  fenetre de Windows, $([E]::Fin), bouton visible $devant : $(($vu | Select-Object -Unique) -join ' | ')"
        if (-not $fait) { Dire '  sans objet : pas de bouton de reparation trouve' }
        else {
            # la reparation demonte le volume une seconde fois a la fin : une lecture de plus peut tomber pendant ce verrou
            for ($k = 0; $k -lt 60 -and ($r = [E]::Etat($x)) -ne 'True 4 0'; $k++) { Start-Sleep -Milliseconds 500 }
            $vu = foreach ($f in $A::RootElement.FindAll([Windows.Automation.TreeScope]::Children, $T)) { if ($f.Current.ClassName -notin 'Progman', 'Shell_TrayWnd', 'CabinetWClass', 'ConsoleWindowClass') { $f.FindAll([Windows.Automation.TreeScope]::Descendants, $T) | ForEach-Object { $_.Current.Name } } }
            Test 'volume repare par la fenetre de Windows' ($r -eq 'True 4 0') "$r, $(($vu | Select-Object -Unique) -join ' | ')"
        }
        foreach ($f in $A::RootElement.FindAll([Windows.Automation.TreeScope]::Children, $T)) { $p = $null; if ($f.Current.ClassName -eq '#32770' -and $f.TryGetCurrentPattern([Windows.Automation.WindowPattern]::Pattern, [ref]$p)) { try { $p.Close() } catch { } } }
    } catch { Dire "  fenetre de Windows : $_" }
    # un programme inscrit sur un volume est prevenu du retrait du disque, et peut fermer
    $null = [E]::Ecouter($x); $null = diskpart /s "$W\d.txt"; $k = $LASTEXITCODE; Start-Sleep 1; Dire "  retrait, programme inscrit : code $k, $([E]::Vus -join ' | ')"; [E]::Finir(); if ($k) { $null = diskpart /s "$W\d.txt" }
    $l = @(Attendre 0); Test 'volumes retires, programme inscrit' ($l.Count -eq 0) ($l -join ' '); if (-not $deja) { Remove-Item $dll -ErrorAction SilentlyContinue }
}
# Optimisation automatique : la tache planifiee, puis le programme qu'elle lance.
function Automatique {
    $t = (schtasks /Query /TN '\Microsoft\Windows\Defrag\ScheduledDefrag' /XML 2>&1 | Out-String) -replace '\s+', ' '; Dire "  tache de Windows : $t"
    $o = schtasks /Create /F /TN 'FATX for Windows\Optimize' /XML "$B\optimisation.xml" 2>&1; Test 'tache planifiee acceptee' ($LASTEXITCODE -eq 0) "$o"
    $i = Get-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Optimize; Test 'tache de maintenance' ($i.Settings.MaintenanceSettings.Period -eq 'P7D' -and $i.Settings.DisallowStartIfOnBatteries) "$($i.State) $($i.Settings.MaintenanceSettings.Period) $($i.Settings.MaintenanceSettings.Deadline)"
    $o = schtasks /Create /F /TN 'FATX for Windows\Alert' /XML "$B\alerte.xml" 2>&1; $i = Get-ScheduledTask -TaskPath '\FATX for Windows\' -TaskName Alert; Test 'tache d''alerte acceptee' ($LASTEXITCODE -eq 0 -and $i.Triggers[0].CimClass.CimClassName -eq 'MSFT_TaskLogonTrigger' -and -not $i.Settings.DisallowStartIfOnBatteries) "$o $($i.State)"; $null = schtasks /Delete /F /TN 'FATX for Windows\Alert' 2>&1
    $null = diskpart /s "$W\a.txt"; $l = @(Attendre 3); if ($l.Count -ne 3) { Test 'optimisation automatique : volumes' $false; return }
    $x = $l[2]; New-Item -ItemType Directory "$x\morceaux" | Out-Null
    # deux fichiers ecrits en alternance : tous deux en petits morceaux
    $d = New-Object byte[] 65536; $r = New-Object Random 4; $f = 1, 2 | ForEach-Object { New-Object IO.FileStream "$x\morceaux\f$_.bin", 'Create', 'Write', 'Read', 65536, 'WriteThrough' }
    1..60 | ForEach-Object { $r.NextBytes($d); foreach ($g in $f) { $g.Write($d, 0, $d.Length); $g.Flush($true) } }; $f | ForEach-Object { $_.Dispose() }
    $h = Lit "$x\morceaux\f1.bin"; $h2 = Lit "$x\morceaux\f2.bin"; $c = Get-Date
    $o = Ctl entretien; Test 'optimisation automatique, SSD' ($script:code -eq 0) "$o, $([int]((Get-Date) - $c).TotalSeconds) s"
    Test 'contenu apres optimisation automatique' ((Lit "$x\morceaux\f1.bin") -eq $h -and (Lit "$x\morceaux\f2.bin") -eq $h2); $null = Ctl verifier $x; Test 'volume valide apres optimisation automatique' ($script:code -in 0, 2)
    $env:FATX_ESSAI = 'hdd'; $c = Get-Date; $o = Ctl entretien; Test 'optimisation automatique, disque dur' ($script:code -eq 0 -and $o -match 'regroupes|files defragmented') "$o, $([int]((Get-Date) - $c).TotalSeconds) s"
    Test 'contenu apres defragmentation automatique' ((Lit "$x\morceaux\f1.bin") -eq $h -and (Lit "$x\morceaux\f2.bin") -eq $h2); $null = Ctl verifier $x; Test 'volume valide apres defragmentation automatique' ($script:code -in 0, 2)
    # fichiers effaces, raccourcis, agrandis ou renommes pendant que fatxctl les regroupe
    1..8 | ForEach-Object { $n = $_; $f = 1, 2 | ForEach-Object { New-Object IO.FileStream "$x\morceaux\c$n$_.bin", 'Create', 'Write', 'Read', 65536, 'WriteThrough' }; 1..24 | ForEach-Object { $r.NextBytes($d); foreach ($g in $f) { $g.Write($d, 0, $d.Length); $g.Flush($true) } }; $f | ForEach-Object { $_.Dispose() } }
    $k = @{}; foreach ($n in 1..8) { foreach ($m in 1, 2) { $k["$n$m"] = Lit "$x\morceaux\c$n$m.bin" } }; $c = Get-Date; $p = Start-Process "$B\fatxctl.exe" "defragmenter $x" -PassThru -WindowStyle Hidden; $null = $p.Handle; $faits = 0; $e = @()
    foreach ($n in 1..8) { if (-not $p.HasExited) { $faits++ }; $j = "$x\morceaux\c$($n)1.bin"
        try { switch ($n % 4) { 0 { [IO.File]::Delete($j) } 1 { $g = [IO.File]::Open($j, 'Open', 'Write', 'ReadWrite, Delete'); $g.SetLength(500000); $g.Dispose() } 2 { $g = [IO.File]::Open($j, 'Append', 'Write', 'ReadWrite, Delete'); $g.Write($d, 0, $d.Length); $g.Dispose() } 3 { [IO.File]::Move($j, "$x\morceaux\n$n.bin") } } } catch { $e += "$n : $_" }; Start-Sleep -Milliseconds 40 }
    $null = $p.WaitForExit(120000); $o = Ctl defragmenter $x; Test 'fichiers changes pendant la defragmentation' ($p.HasExited -and $script:code -eq 0 -and $e.Count -eq 0) "code $($p.ExitCode), $faits changements sur 8 pendant, $e, $o"
    $e = @(foreach ($n in 1..8) { if ((Lit "$x\morceaux\c$($n)2.bin") -ne $k["$($n)2"]) { "c$($n)2" }; $j = "$x\morceaux\c$($n)1.bin"
        switch ($n % 4) { 0 { if (Test-Path $j) { "c$($n)1 encore la" } } 1 { if ((Get-Item $j).Length -ne 500000) { "c$($n)1 longueur" } } 2 { if ((Get-Item $j).Length -ne 25 * 65536) { "c$($n)1 longueur" } } 3 { if ((Lit "$x\morceaux\n$n.bin") -ne $k["$($n)1"]) { "n$n" } } } })
    Test 'contenu apres ces changements' ($e.Count -eq 0) ($e -join ', '); $e = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 55; StartTime = $c } -ErrorAction SilentlyContinue); $o = Ctl verifier $x
    Test 'volume ni abime ni signale abime apres ces changements' ($script:code -in 0, 2 -and $e.Count -eq 0 -and -not (Abime $x)) "code $($script:code), $($e.Count) evenements 55, $o"; Remove-Item "$x\morceaux\c*.bin", "$x\morceaux\n*.bin"
    1..4 | ForEach-Object { $n = $_; $f = 1, 2 | ForEach-Object { New-Object IO.FileStream "$x\morceaux\g$n$_.bin", 'Create', 'Write', 'Read', 65536, 'WriteThrough' }; 1..60 | ForEach-Object { $r.NextBytes($d); foreach ($g in $f) { $g.Write($d, 0, $d.Length); $g.Flush($true) } }; $f | ForEach-Object { $_.Dispose() } }
    Dire ('  evenements : ' + ((Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'FATX for Windows' } -ErrorAction SilentlyContinue | ForEach-Object { $_.Properties[0].Value }) -join ' | '))
    # verrou commun aux drivers : un disque ordinaire a le sien, a son numero ; celui des volumes sans disque ne l'arrete pas
    $n = (Get-DiskImage -ImagePath "$W\disque.vhd").Number
    foreach ($v in "Disk$n", 'NoDisk') { $m = New-Object Threading.Mutex($true, "Global\VolFormatOptimize-$v"); $o = Ctl trim $x; $m.ReleaseMutex(); $m.Dispose(); Test "verrou d'optimisation $v" (($script:code -eq 4) -eq ($v -ne 'NoDisk')) "code $($script:code), $o" }
    $p = Start-Process "$B\fatxctl.exe" entretien -PassThru -WindowStyle Hidden; Start-Sleep -Milliseconds 250; $o = Ctl defragmenter $x; Dire "  deux optimisations a la fois : code $($script:code) (4 = refusee), $o"; $null = $p.WaitForExit(60000)
    Dire '  retirer le disque pendant l''optimisation automatique'; $p = Start-Process "$B\fatxctl.exe" entretien -PassThru -WindowStyle Hidden; Start-Sleep -Milliseconds 300; $c = Get-Date; $null = diskpart /s "$W\d.txt"; $k = $LASTEXITCODE
    Test 'retrait accepte pendant l''optimisation' ($k -eq 0) "code $k, $([int]((Get-Date) - $c).TotalSeconds) s"; $null = $p.WaitForExit(60000); if ($k) { $null = diskpart /s "$W\d.txt" }; $null = Attendre 0
    Verifier 'F apres un retrait pendant l''optimisation' "$W\disque.vhd" $ouF
    $o = Ctl entretien non; $o = Ctl entretien; Test 'optimisation automatique desactivee' ($o -match 'desactivee|optimization is off') $o; $null = Ctl entretien oui
    Remove-Item Env:FATX_ESSAI; $null = schtasks /Delete /F /TN 'FATX for Windows\Optimize' 2>&1
}
# FSCTL_IS_VOLUME_DIRTY, par l'outil de Windows
function Abime($x) { $o = fsutil dirty query $x 2>&1 | Out-String; if ($LASTEXITCODE) { Dire "  fsutil : $o" }; return $o -notmatch 'NOT Dirty' }
function Eteindre($i) { for ($k = 0; $k -lt 20; $k++) { $null = Ctl detacher $i; if ($script:code -eq 0) { break }; Start-Sleep -Milliseconds 300 }; $null = Attendre 0 }
function Remonter($i) { Eteindre $i; $null = Ctl attacher $i; return @(Attendre 1)[0] }
# met a zero, dans la table (entrees de 2 octets), le premier cluster d'un fichier de la racine
function Casser($i, $nom, $gros) {
    $b = [IO.File]::ReadAllBytes($i); $p = [Text.Encoding]::GetEncoding(28591).GetString($b).IndexOf($nom, [StringComparison]::Ordinal) - 2; $q = $b[($p + 0x2C)..($p + 0x2F)]; if ($gros) { [Array]::Reverse($q) }
    $c = [BitConverter]::ToUInt32([byte[]]$q, 0); $b[4096 + 2 * $c] = 0; $b[4097 + 2 * $c] = 0; [IO.File]::WriteAllBytes($i, $b); return $c
}
# FormatVolume de ufatx.dll, comme VolFormat l'appelle, sur un volume FATX monte ; et refus avec un fichier ouvert.
function Formater {
    Copy-Item "$W\xtaf.img" "$W\neuf.img"; Copy-Item "$B\ufatx.dll" "$W\ufatxf.dll"
    Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class V { [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] public struct R { public uint taille, options; public string volume, fs, nom; public uint bloc; public IntPtr avance, contexte; }
        [DllImport(@"C:\essai\ufatxf.dll", CharSet = CharSet.Unicode)] public static extern uint FormatVolume(ref R r);
        public static uint F(string v, string fs) { R r = new R(); r.taille = (uint)Marshal.SizeOf(typeof(R)); r.options = 1; r.volume = v; r.fs = fs; r.nom = ""; return FormatVolume(ref r); }
        [StructLayout(LayoutKind.Sequential)] public struct S { public IntPtr a, b, texte; } [StructLayout(LayoutKind.Sequential)] public struct O { public byte a, b; public uint options; }
        [DllImport(@"C:\essai\ufatxf.dll", SetLastError = true)] static extern int ChkdskEx(ref S v, IntPtr m, byte corriger, ref O o, out uint etat);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern uint QueryDosDevice(string n, System.Text.StringBuilder s, int t);
        public static string Peripherique(string l) { var s = new System.Text.StringBuilder(500); QueryDosDevice(l, s, 500); return s.ToString(); }
        public static string C(string v, bool corriger, uint options) { S s = new S(); O o = new O(); uint etat = 99; s.texte = Marshal.StringToHGlobalUni(v); o.options = options; int r = ChkdskEx(ref s, IntPtr.Zero, (byte)(corriger ? 1 : 0), ref o, out etat); return r + " " + etat + " " + (r != 0 ? 0 : Marshal.GetLastWin32Error()); } }'
    foreach ($fs in 'XTAF', 'FATX') {
        $o = Ctl attacher "$W\neuf.img"; $l = @(Attendre 1); if ($l.Count -ne 1) { Test 'formatage : volume' $false $o; return }; $x = $l[0]
        [IO.File]::WriteAllText("$x\ancien.txt", 'ancien'); $f = [IO.File]::OpenRead("$x\ancien.txt"); $r = [V]::F("\??\$x", $fs); Test "formatage $fs refuse, fichier ouvert" ($r -eq 5 -and (Test-Path "$x\ancien.txt")) "rendu $r"; $f.Dispose()
        $r = [V]::F("\??\$x", $fs); $n = @(Get-ChildItem "$x\" -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -ne 'fatxfsd.jnl' }).Count; Test "formatage $fs" ($r -eq 0 -and (Test-Path "$x\") -and $n -eq 0) "rendu $r, $n fichiers"
        $d = New-Object byte[] 700000; (New-Object Random 5).NextBytes($d); [IO.File]::WriteAllBytes("$x\neuf.bin", $d); Test "ecrire apres le formatage $fs" ((Lit "$x\neuf.bin") -eq (Sha $d))
        # interface commune de chkdsk (volchk.h) : retour, etat, erreur
        $r = [V]::C([V]::Peripherique($x), $false, 0); Test "ChkdskEx $fs, nom \Device" ($r -eq '1 0 0') $r
        $f = [IO.File]::OpenRead("$x\neuf.bin"); $r = [V]::C("\??\$x", $true, 0); $f.Position = 0; Test "ChkdskEx $fs refuse, fichier ouvert" ($r -eq '0 3 5' -and $f.ReadByte() -eq $d[0]) $r
        foreach ($t in 1..5) { $r = [V]::C("\??\$x", $true, 0x100); $f.Dispose(); Test "ChkdskEx $fs, demontage demande (/x), $t" ($r -eq '1 0 0' -and (Lit "$x\neuf.bin") -eq (Sha $d)) $r; $f = [IO.File]::OpenRead("$x\neuf.bin") }; $f.Dispose()
        for ($k = 0; $k -lt 20; $k++) { $o = Ctl detacher "$W\neuf.img"; if ($script:code -eq 0) { break }; Start-Sleep -Milliseconds 300 }; $null = Attendre 0; Verifier "volume formate $fs" "$W\neuf.img"
        # volume a reparer : note dans le journal, garde d'un montage a l'autre, efface par la reparation
        $o = Ctl attacher "$W\neuf.img"; $x = @(Attendre 1)[0]; Test "$fs sain, pas signale abime" (-not (Abime $x)); $null = fsutil dirty set $x; Test "$fs signale abime, sur demande" (Abime $x)
        $x = Remonter "$W\neuf.img"; Test "$fs encore abime apres un nouveau montage" (Abime $x); $r = [V]::C("\??\$x", $true, 0); Test "$fs plus abime apres ChkdskEx" ($r -eq '1 0 0' -and -not (Abime $x)) $r
        try { [IO.File]::WriteAllText("$x\absent\a.txt", 'a') } catch { }; try { [IO.File]::ReadAllBytes("$x\absent.bin") } catch { }; Test "$fs : une demande refusee n'est pas un defaut" (-not (Abime $x))
        Eteindre "$W\neuf.img"; $n = Casser "$W\neuf.img" 'neuf.bin' ($fs -eq 'XTAF'); $null = Ctl attacher "$W\neuf.img"; $x = @(Attendre 1)[0]; Test "$fs : chaine coupee, pas encore vue" (-not (Abime $x)) "cluster $n"
        try { $null = [IO.File]::ReadAllBytes("$x\neuf.bin"); $o = 'lu' } catch { $o = "$($_.Exception.InnerException.Message)" }; Test "$fs : chaine coupee, volume abime" ($o -ne 'lu' -and (Abime $x)) $o
        $x = Remonter "$W\neuf.img"; Test "$fs : encore abime apres un nouveau montage, defaut reel" (Abime $x); $r = [V]::C("\??\$x", $true, 0); Test "$fs : repare, plus abime" ($r -eq '1 1 0' -and -not (Abime $x)) $r
        # dossier racine dont la chaine est coupee : monte en lecture seule et a reparer, sans rien ecrire
        [IO.File]::WriteAllText("$x\racine.txt", 'racine'); 1..600 | ForEach-Object { [IO.File]::WriteAllText("$x\r$_.txt", "contenu $_") }; Eteindre "$W\neuf.img"; Verifier "volume repare $fs" "$W\neuf.img"
        $d = [IO.File]::ReadAllBytes("$W\neuf.img"); $d[4098] = 0; $d[4099] = 0; [IO.File]::WriteAllBytes("$W\neuf.img", $d); $h = Sha $d; $null = Ctl attacher "$W\neuf.img"; $x = @(Attendre 1)[0]
        $v = New-Object IO.DriveInfo $x; Test "$fs, racine coupee : monte et abime" ($v.DriveFormat -eq 'FATX' -and (Abime $x)) "$($v.DriveFormat) $($v.IsReady)"; Test "$fs, racine coupee : fichier lisible" ((Get-Content "$x\racine.txt") -eq 'racine')
        try { [IO.File]::WriteAllText("$x\refuse.txt", 'x'); $o = 'ecrit' } catch { $o = "$($_.Exception.InnerException.Message)" }; Test "$fs, racine coupee : ecriture refusee" ($o -ne 'ecrit') $o
        Eteindre "$W\neuf.img"; Test "$fs, racine coupee : rien d'ecrit" ((Lit "$W\neuf.img") -eq $h); $null = Ctl attacher "$W\neuf.img"; $x = @(Attendre 1)[0]
        $r = [V]::C("\??\$x", $true, 0); Test "$fs, racine reparee" ($r -eq '1 1 0' -and -not (Abime $x) -and (Get-Content "$x\racine.txt") -eq 'racine') $r; [IO.File]::WriteAllText("$x\apres.txt", 'apres')
        # la suite du dossier coupe se retrouve dans FOUND.nnn, avec les noms, et une seconde reparation n'y touche pas
        foreach ($t in 1, 2) {
            $n = 0; $m = 0; $d = "$((Get-ChildItem "$x\FOUND.*\DIR*.CHK").FullName)"; 1..600 | ForEach-Object { if ((Get-Content "$x\r$_.txt" -ErrorAction SilentlyContinue) -eq "contenu $_") { $n++ } elseif ((Get-Content "$d\r$_.txt" -ErrorAction SilentlyContinue) -eq "contenu $_") { $m++ } }
            Test "$fs, racine coupee : fichiers retrouves, reparation $t" ($n + $m -eq 600 -and $m -gt 0 -and $n -gt 0) "$n a leur place, $m dans $d"; if ($t -eq 1) { $r = [V]::C("\??\$x", $true, 0); Test "$fs, racine coupee : seconde reparation" ($r -eq '1 0 0') $r }
        }
        Eteindre "$W\neuf.img"; Verifier "racine reparee $fs" "$W\neuf.img"
    }
}
# ChkdskEx de ufatx.dll, reparation demandee, sur un volume NTFS : une erreur, et le volume n'est meme pas demonte.
function Etranger {
    Set-Content "$W\n.txt" "create vdisk file=$W\ntfs.vhd maximum=64`r`nattach vdisk`r`ncreate partition primary`r`nformat quick fs=ntfs label=essai`r`nassign letter=N" -Encoding ascii; $null = diskpart /s "$W\n.txt"
    if (-not (Test-Path N:\)) { Test 'volume NTFS d''essai' $false; return }
    [IO.File]::WriteAllText('N:\a.txt', 'ntfs'); $f = [IO.File]::OpenRead('N:\a.txt'); Copy-Item "$B\ufatx.dll" "$W\ufatx.dll"
    Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class U { [StructLayout(LayoutKind.Sequential)] public struct S { public IntPtr v, u; public IntPtr s; }
        [DllImport(@"C:\essai\ufatx.dll")] public static extern int ChkdskEx(ref S d, IntPtr m, byte fix, IntPtr p, out uint status); }'
    foreach ($v in '\??\N:', '\??\C:') { $s = New-Object U+S; $s.s = [Runtime.InteropServices.Marshal]::StringToHGlobalUni($v); $st = [uint32]99; $r = [U]::ChkdskEx([ref]$s, [IntPtr]::Zero, 1, [IntPtr]::Zero, [ref]$st); Test "ChkdskEx refuse $v" ($r -eq 0 -and $st -eq 3) "rendu $r, statut $st" }
    $z = New-Object byte[] 4; Test 'volume NTFS toujours monte' ($f.Read($z, 0, 4) -eq 4 -and (Get-Content N:\a.txt) -eq 'ntfs'); $f.Dispose()
    Set-Content "$W\n.txt" "select vdisk file=$W\ntfs.vhd`r`ndetach vdisk" -Encoding ascii; $null = diskpart /s "$W\n.txt"
}
try {
    New-Item -ItemType Directory -Force $W | Out-Null
    $os = Get-CimInstance Win32_OperatingSystem; Dire "Windows $($os.Version) $($os.Caption)"
    Dire ('bcdedit : ' + ((bcdedit /enum '{current}' 2>&1 | Select-String 'testsigning|debug|integrity') -join ' ; '))
    Copy-Item "$B\images\disque.img", "$B\images\xtaf.img" $W; Get-ChildItem $W -File | ForEach-Object { $_.IsReadOnly = $false }
    $script:attendu = Get-Content "$B\images\attendu.json" -Raw | ConvertFrom-Json
    $script:deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name })
    foreach ($m in 'Root', 'TrustedPublisher') { certutil -addstore $m "$B\essai.cer" | Out-Null }
    Copy-Item "$B\fatxfsd.sys", "$B\fatxvol.sys" "$env:SystemRoot\System32\drivers"

    $e = 'HKLM:\SYSTEM\CurrentControlSet\Services\EventLog\Application\FATX for Windows'; New-Item -Force $e | Out-Null; New-ItemProperty $e EventMessageFile -PropertyType ExpandString -Value '%SystemRoot%\System32\EventCreate.exe' -Force | Out-Null
    # verificateur de drivers de Microsoft, sans redemarrage : memoire speciale, IRQL, fuites, entrees-sorties, interblocages
    if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
    Dire 'chargement de fatxfsd.sys'
    sc.exe create fatxfsd type= filesys start= demand binPath= System32\drivers\fatxfsd.sys | Out-Null
    $k = 'HKLM:\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters'; New-Item -Force $k | Out-Null
    New-ItemProperty $k Journal -PropertyType DWord -Value 2 -Force | Out-Null; New-ItemProperty $k JournalFile -PropertyType String -Value '\??\C:\sortie\driver.log' -Force | Out-Null
    $o = sc.exe start fatxfsd; $c = $LASTEXITCODE; Test 'chargement de fatxfsd.sys' ($c -eq 0) "code $c"
    if ($c -ne 0) { Dire ($o -join ' ') }
    Start-Sleep 1; Test 'journal du driver' ((Test-Path C:\sortie\driver.log) -or (Test-Path "$env:SystemRoot\Logs\FATX\fatxfsd.log")) "dans sortie : $(Test-Path C:\sortie\driver.log)"
    Dire 'chargement de fatxvol.sys'
    sc.exe create fatxvol type= kernel start= demand depend= fatxfsd binPath= System32\drivers\fatxvol.sys | Out-Null
    $o = sc.exe start fatxvol; $c = $LASTEXITCODE; Test 'chargement de fatxvol.sys' ($c -eq 0) "code $c"
    if ($c -ne 0) {
        Dire ($o -join ' ')
        Get-WinEvent -LogName 'Microsoft-Windows-CodeIntegrity/Operational' -MaxEvents 5 -ErrorAction SilentlyContinue | ForEach-Object { Dire "  CodeIntegrity $($_.Id) $($_.Message)" }
        throw 'driver non charge'
    }

    $ouC = '-o', '1048576', '-l', '33554432'; $ouE = '-o', '34603008', '-l', '33554432'; $ouF = '-o', '68157440', '-l', '65536000'
    foreach ($e in @(@('disque.img', 3, 'disque'), @('xtaf.img', 1, 'xtaf'))) {
        $img = "$W\$($e[0])"
        Dire "===== $($e[0]) : attacher"
        $o = Ctl attacher $img; $l = @(Attendre $e[1]); Test 'lettres automatiques' ($l.Count -eq $e[1]) "$o ; $($l -join ' ')"
        if (-not $l.Count) { continue }
        $i = 0
        foreach ($x in $l) {
            Dire "lecture de $x"; $v = New-Object IO.DriveInfo $x
            Test "montage $x" ($v.IsReady -and $v.DriveFormat -eq 'FATX') "$($v.DriveFormat), $($v.TotalSize) octets, $($v.TotalFreeSpace) libres"
            $d = Comparer $x "$($e[2])$i"; Test "contenu $x" ($d -eq 0) "$d difference(s)"; $i++
        }
        $x = $l[0]
        Dire 'visible dans le Poste de travail'
        $poste = @((New-Object -ComObject Shell.Application).NameSpace(17).Items() | ForEach-Object { $_.Path }); Test 'visible dans le Poste de travail' ($poste -contains "$x\") ($poste -join ' ')
        Dire 'fichier projete en memoire'
        $m = [IO.MemoryMappedFiles.MemoryMappedFile]::CreateFromFile((New-Object IO.FileStream "$x\TDATA\Fichier 10.bin", 'Open', 'Read', 'Read'), [NullString]::Value, 0, 'Read', $null, 0, $false)
        $s = $m.CreateViewStream(0, $script:attendu."$($e[2])0".'TDATA\Fichier 10.bin'[0], 'Read'); $h = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($s)).Replace('-', ''); $s.Dispose(); $m.Dispose()
        Test 'fichier projete en memoire' ($h -eq $script:attendu."$($e[2])0".'TDATA\Fichier 10.bin'[1])
        Dire 'lectures simultanees'
        $jobs = 1..4 | ForEach-Object { Start-Process cmd -ArgumentList "/c for /r $x\ %f in (*) do @copy /b `"%f`" nul >nul || exit 1" -PassThru -WindowStyle Hidden }
        $jobs | ForEach-Object { $null = $_.Handle; $null = $_.WaitForExit(120000) }; Test 'lectures simultanees' (-not ($jobs | Where-Object { -not $_.HasExited -or $_.ExitCode })) (($jobs | ForEach-Object { $_.ExitCode }) -join ' ')
        Dire ('chkdsk : ' + ((cmd /c "echo n| chkdsk $x 2>&1") -join ' | '))
        $i = 0
        foreach ($y in $l) {
            $cle = "$($e[2])$i"; Dire "ecritures sur $y"
            try { Ecrire $y $cle; Test "ecritures $y" $true } catch { Test "ecritures $y" $false "$_" }
            $d = Comparer $y $cle; Test "contenu apres ecriture $y" ($d -eq 0) "$d difference(s)"; $i++
        }
        Dire "liens sur $x"; try { Liens $x } catch { Test 'liens' $false "$_" }
        Dire "entretien de $x"; try { Entretien $x } catch { Test 'entretien' $false "$_" }
        $d = Comparer $x "$($e[2])0"; Test "contenu apres liens et entretien $x" ($d -eq 0) "$d difference(s)"
        $script:pas = $env:PAS -eq 'true'; Dire 'detacher avec un fichier ouvert'
        $f = [IO.File]::OpenRead("$x\default.xbe"); $o = Ctl detacher $img; Test 'detacher refuse, fichier ouvert' ($script:code -ne 0) $o; $f.Dispose()
        for ($k = 0; $k -lt 20; $k++) { Start-Sleep -Milliseconds 500; $o = Ctl detacher $img; if ($script:code -eq 0) { break } }
        Test 'detacher' ($script:code -eq 0) "$o, essai $($k + 1)"; $l = @(Attendre 0); Test 'lettres retirees' ($l.Count -eq 0) ($l -join ' ')
        if ($e[1] -eq 1) { Verifier 'xtaf' $img } else { Verifier 'C' $img $ouC; Verifier 'E' $img $ouE; Verifier 'F' $img $ouF }
        Dire 'relire apres un nouvel attachement'
        $null = Ctl attacher $img; if ($script:pas) { Dire 'attache' }; $l = @(Attendre $e[1]); $i = 0; foreach ($y in $l) { $d = Comparer $y "$($e[2])$i"; Test "contenu relu $y" ($d -eq 0) "$d difference(s)"; $i++ }
        for ($k = 0; $k -lt 20; $k++) { $o = Ctl detacher $img; if ($script:code -eq 0) { break }; Start-Sleep -Milliseconds 500 }; Test 'detacher de nouveau' ($script:code -eq 0) $o; $null = Attendre 0
    }

    Dire '===== formatage'; try { Formater } catch { Test 'formatage' $false "$_ $($_.ScriptStackTrace)" }

    Dire '===== 25 attachements de suite'
    $n = 0
    for ($k = 0; $k -lt 25; $k++) {
        $null = Ctl attacher "$W\xtaf.img"; $l = @(Attendre 1); if ($l.Count -ne 1) { Dire "  tour $k : pas de lettre"; break }
        $null = [IO.File]::ReadAllBytes("$($l[0])\default.xbe")
        for ($j = 0; $j -lt 20; $j++) { $o = Ctl detacher "$W\xtaf.img"; if ($script:code -eq 0) { break }; Start-Sleep -Milliseconds 300 }
        if ($script:code -ne 0) { Dire "  tour $k : $o"; break }; $null = Attendre 0; $n++
    }
    Test 'attachements de suite' ($n -eq 25) "$n sur 25"

    Dire '===== 40 images abimees'
    $rng = New-Object Random 11; $bon = [IO.File]::ReadAllBytes("$W\xtaf.img"); $montes = 0; $erreurs = 0
    for ($k = 0; $k -lt 40; $k++) {
        $a = "$W\abime$k.img"; $t = $bon.Clone()
        1..(1 + $rng.Next(60)) | ForEach-Object { $t[4096 + $rng.Next(120000)] = [byte]$rng.Next(256) }
        [IO.File]::WriteAllBytes($a, $t); Dire "  image abimee $k"
        $null = Ctl attacher $a; if ($script:code -ne 0) { Remove-Item $a -ErrorAction SilentlyContinue; continue }
        Start-Sleep -Milliseconds 400
        foreach ($x in Lettres) { $montes++; Get-ChildItem "$x\" -Recurse -Force -ErrorAction SilentlyContinue | Where-Object { -not $_.PSIsContainer -and $_.Length -lt 20MB } | Select-Object -First 300 | ForEach-Object { try { $null = [IO.File]::ReadAllBytes($_.FullName) } catch { $erreurs++ } } }
        for ($j = 0; $j -lt 20; $j++) { $o = Ctl detacher $a; if ($script:code -eq 0) { break }; Start-Sleep -Milliseconds 300 }
        if ($script:code -ne 0) { Dire "  $k : detacher : $o" } else { Remove-Item $a -ErrorAction SilentlyContinue }
    }
    $t = $null; $bon = $null; Test 'images abimees' $true "$montes volumes, $erreurs erreurs de lecture rendues, pas de plantage"

    Dire '===== disque virtuel : detection par Windows'
    $vhd = "$W\disque.vhd"; Copy-Item "$W\disque.img" $vhd
    $s = New-Object IO.FileStream $vhd, 'Append'; $p = [IO.File]::ReadAllBytes("$B\images\vhd.pied"); $s.Write($p, 0, $p.Length); $s.Dispose()
    Set-Content "$W\a.txt" "select vdisk file=$vhd`r`nattach vdisk" -Encoding ascii; Set-Content "$W\d.txt" "select vdisk file=$vhd`r`ndetach vdisk" -Encoding ascii
    for ($k = 0; $k -lt 6; $k++) {
        Dire "  attacher le disque virtuel, tour $k"; $o = diskpart /s "$W\a.txt"
        if ($LASTEXITCODE) { Dire ('sans objet, diskpart a echoue : ' + ($o -join ' ')); break }
        $l = @(Attendre 3); Test 'lettres automatiques du disque' ($l.Count -eq 3) ($l -join ' '); if (-not $l.Count) { break }
        if ($k -eq 0) { $i = 0; foreach ($x in $l) { $d = Comparer $x "disque$i"; Test "contenu $x" ($d -eq 0) "$d difference(s)"; $i++ } }
        $f = $null; if ($k -band 1) { $f = [IO.File]::OpenRead("$($l[0])\default.xbe") }
        Dire "  retirer le disque, fichier ouvert : $([bool]$f)"; $o = diskpart /s "$W\d.txt"; $c = $LASTEXITCODE
        if ($f) { Start-Sleep 1; $z = New-Object byte[] 4096; $f.Position = 100000; try { $q = "lu $($f.Read($z, 0, 4096))" } catch { $q = 'erreur rendue' }; Dire "  lecture apres le retrait : $q"; $f.Dispose(); if ($c) { $null = diskpart /s "$W\d.txt" } }
        $l = @(Attendre 0); Test 'lettres retirees' ($l.Count -eq 0) ($l -join ' ')
    }

    Dire '===== disque interne'; try { Interne $vhd } catch { Test 'disque interne' $false "$_ $($_.ScriptStackTrace)" }; $null = diskpart /s "$W\d.txt"; $null = Attendre 0
    Dire '===== volume trouve par sa seule place'; $garde = $script:attendu; try { Place } catch { Test 'place seule' $false "$_ $($_.ScriptStackTrace)" }; $script:attendu = $garde; $null = Attendre 0
    Dire '===== volume a reparer'; try { Reparation } catch { Test 'volume a reparer' $false "$_ $($_.ScriptStackTrace)" }; $null = diskpart /s "$W\d.txt"; $null = Attendre 0
    Dire '===== optimisation automatique'; try { Automatique } catch { Test 'optimisation automatique' $false "$_ $($_.ScriptStackTrace)" }; $null = diskpart /s "$W\d.txt"; $null = Attendre 0
    Dire '===== volume NTFS'; try { Etranger } catch { Test 'volume NTFS' $false "$_" }

    Dire '===== disque retire pendant une copie'
    for ($k = 0; $k -lt 8; $k++) {
        $o = diskpart /s "$W\a.txt"; if ($LASTEXITCODE) { Dire 'sans objet'; break }
        $l = @(Attendre 3); if ($l.Count -ne 3) { Test 'lettres automatiques du disque' $false ($l -join ' '); break }
        $p = Start-Process robocopy -ArgumentList "`"$W\copie`" `"$($l[2])\tour$k`" /E /R:0" -PassThru -WindowStyle Hidden
        Start-Sleep -Milliseconds (150 * $k); Dire "  retirer pendant la copie, tour $k"; $null = diskpart /s "$W\d.txt"; if ($LASTEXITCODE) { Dire '  retrait refuse pendant la copie' }
        $null = $p.WaitForExit(60000); if ($LASTEXITCODE) { $null = diskpart /s "$W\d.txt" }; $null = Attendre 0
        Verifier "F apres le retrait $k" $vhd $ouF
    }
} catch { $script:ko++; Dire "ERREUR DU SCRIPT : $_ $($_.ScriptStackTrace)" }
Copy-Item "$env:SystemRoot\Logs\FATX\*" C:\sortie -ErrorAction SilentlyContinue
Dire "FIN : $($script:ko) echec(s)"
Set-Content C:\sortie\FIN.txt $script:ko
if ($env:GITHUB_ACTIONS) { exit [int]($script:ko -gt 0) }   # machine d'essai de GitHub : elle s'arrete seule
if ($env:USERNAME -eq 'WDAGUtilityAccount') { Stop-Computer -Force }   # Bac a sable ; une machine virtuelle reste allumee
