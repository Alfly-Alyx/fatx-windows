# Un autre outil change la taille de la partition sans toucher au volume FATX : les fichiers restent lisibles, rien n'est ecrit
# ni repare, et tout sert de nouveau avec la taille d'origine. Machine jetable de GitHub seulement.
# Aussi : fichier en lecture seule, et fichier raccourci puis rallonge, compares a NTFS et a FAT32. Usage : taille.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 15; $vhd = "$W\taille.vhd"
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Numero { (Get-DiskImage -ImagePath $vhd).Number }
function Brancher { Script "select vdisk file=$vhd", 'attach vdisk'; Start-Sleep 2; if (-not (Test-Path "$V\")) { Script "select disk $(Numero)", 'select partition 1', 'assign letter=R'; Start-Sleep 1 } }
# dans la table de partitions du disque debranche ; empreinte de tout le reste
function Taille($n) { Disque detach $vhd; $s = [IO.File]::Open($vhd, 'Open', 'ReadWrite'); $s.Position = 458; $s.Write([BitConverter]::GetBytes([int]($n / 512)), 0, 4); $s.Dispose(); $script:taille = $n }
function Contenu { $s = New-Object IO.BufferedStream ([IO.File]::OpenRead($vhd)), 1MB; $s.Position = 512; $h = [BitConverter]::ToString((New-Object Security.Cryptography.SHA256Cng).ComputeHash($s)); $s.Dispose(); $h }
function Essayer($nom, $n) {
    Taille $n; $avant = Contenu; $t = Get-Date; Brancher; $nom = "$nom, $($n / 1MB) Mio"
    Test "$nom, monte" ((Format) -eq 'FATX' -and (Get-Partition -DiskNumber (Numero) -PartitionNumber 1).Size -eq $n) (Format); Comparer $nom
    $e = try { [IO.File]::WriteAllBytes("$V\nouveau.bin", (Octets 1000)); 'accepte' } catch { "$($_.Exception.InnerException.Message)" }; Test "$nom, ecriture refusee" ($e -ne 'accepte') $e
    $e = try { [IO.File]::Delete("$V\f1.bin"); if (Test-Path "$V\f1.bin") { 'reste' } else { 'efface' } } catch { "$($_.Exception.InnerException.Message)" }; Test "$nom, effacement refuse" ($e -ne 'efface') $e
    $o = Ctl optimiser $V; Dire "  fatxctl optimiser : $o"
    foreach ($x in @(), @('/F')) { Controle $nom $x 3 $true; Test "$nom, chkdsk $x, raison donnee" ($dit -like '*original size*') '' }
    $o = Ctl reparer $V; Test "$nom, fatxctl reparer refuse" ($code -eq 3 -and $o -like '*original size*') $o
    Test "$nom, pas dit abime" ((Sain $V) -and @(Evenements $t).Count -eq 0) "$(fsutil dirty query $V), $(@(Evenements $t).Count) evenements 55"; Comparer "$nom, a la fin"
    Disque detach $vhd; Test "$nom, aucun octet change" ((Contenu) -eq $avant) ''
}
function Rendre($nom) {
    Taille 300MB; Brancher; Test "$nom, taille d'origine rendue" ((Format) -eq 'FATX') (Format); Comparer "$nom, taille d'origine rendue"
    Deposer 'encore.bin' 300000; Comparer "$nom, on peut ecrire"; Verifier $nom; Controle "$nom, taille d'origine rendue" @('/F') 0 $false; Comparer "$nom, apres chkdsk /F"
}
# Fichier en lecture seule : ecrire, remplacer le contenu, effacer, renommer un autre fichier par-dessus. Code d'erreur de chaque
# appel, 5 partout pour NTFS, et contenu intact. Renommer le fichier lui-meme reste permis.
Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class LS {
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool DeleteFileW(string n);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool MoveFileExW(string a, string b, uint f);
    public static int Ouvrir(string n, uint acces, uint mode) { IntPtr h = CreateFileW(n, acces, 7, IntPtr.Zero, mode, 0, IntPtr.Zero); if (h == new IntPtr(-1)) return Marshal.GetLastWin32Error(); CloseHandle(h); return 0; }
    public static int Effacer(string n) { return DeleteFileW(n) ? 0 : Marshal.GetLastWin32Error(); }
    public static int Renommer(string a, string b) { return MoveFileExW(a, b, 1) ? 0 : Marshal.GetLastWin32Error(); } }'
$reference = @{}
function LectureSeule($nom) {
    $d = "$V\ls"; $null = New-Item -ItemType Directory $d; $o = Octets 50000; $r = @(); foreach ($n in 'ecrire', 'remplacer', 'effacer', 'cible', 'propre') { [IO.File]::WriteAllBytes("$d\$n.bin", $o); [IO.File]::SetAttributes("$d\$n.bin", 'ReadOnly') }; [IO.File]::WriteAllBytes("$d\source.bin", (Octets 7000))
    $r += [LS]::Ouvrir("$d\ecrire.bin", 0x40000000, 3); $r += [LS]::Ouvrir("$d\remplacer.bin", 0x40000000, 2); $r += [LS]::Effacer("$d\effacer.bin"); $r += [LS]::Renommer("$d\source.bin", "$d\cible.bin"); $r += [LS]::Renommer("$d\propre.bin", "$d\renomme.bin")
    $bon = @('ecrire', 'remplacer', 'effacer', 'cible', 'renomme' | Where-Object { (Test-Path "$d\$_.bin") -and (Sha ([IO.File]::ReadAllBytes("$d\$_.bin"))) -eq (Sha $o) -and ([IO.File]::GetAttributes("$d\$_.bin") -band 1) }).Count
    if ($nom -in 'NTFS', 'FAT32') { $script:reference += @{ $nom = "$r, $bon" }; Dire "  lecture seule, $nom : ecrire, remplacer, effacer, renommer par-dessus, renommer : $r, $bon intacts" }
    else { Test "$nom, fichier en lecture seule refuse comme FAT32 ou NTFS, et intact" ($bon -eq 5 -and "$r, $bon" -in $reference.Values) "codes et fichiers intacts : $r, $bon ; NTFS : $($reference.NTFS) ; FAT32 : $($reference.FAT32)" }
    Get-ChildItem $d | ForEach-Object { [IO.File]::SetAttributes($_.FullName, 'Normal') }; Remove-Item -Recurse -Force $d
}
# Chaque fichier est relu par le cache, puis sans cache : un autre driver y rendait 4096 octets pour un fichier de 799.
# Fichiers raccourcis a une taille quelconque puis rallonges, par huit fils a la fois : ce qui suit l'ancienne fin doit se relire en
# zeros, tout de suite et apres avoir debranche le disque. Un autre driver y a laisse l'ancien contenu sous Server 2022 et 2025.
# Rallonges par SetEndOfFile, par une ecriture plus loin, ou par CreateFileMapping (fichier en cache ou non) : un autre driver y a fige
# le programme pour toujours, d'ou la limite de dix minutes.
# Un fichier projete en memoire, modifie ou seulement lu, pendant qu'une autre poignee ecrit la meme page sans cache : la projection doit montrer le nouveau
# contenu, et une modification suivante par la projection ne doit pas remettre l'ancien sur le disque. Windows ne le promet pas : NTFS et FAT32 sont releves.
Add-Type -TypeDefinition 'using System; using System.IO; using System.IO.MemoryMappedFiles; public static class PR {
    public static int Refus, Vieux, Recouvert; public static string Erreur;
    public static void Essayer(string f, int n) { Refus = Vieux = Recouvert = 0; Erreur = ""; for (int k = 0; k < n; k++) { var a = new byte[65536]; var b = new byte[4096]; for (int i = 0; i < a.Length; i++) a[i] = 0xA1; for (int i = 0; i < b.Length; i++) b[i] = 0xB2; File.WriteAllBytes(f, a); long p = 4096 * (k % 16);
        using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite)) using (var m = MemoryMappedFile.CreateFromFile(s, null, 0, MemoryMappedFileAccess.ReadWrite, null, HandleInheritability.None, true)) using (var v = m.CreateViewAccessor()) {
            v.ReadByte(p + 200); if (k % 2 == 1) v.Write(p + 10, (byte)0xC3);
            try { using (var d = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 4096, (FileOptions)0x20000000)) { d.Position = p; d.Write(b, 0, 4096); } } catch (IOException e) { Refus++; Erreur = e.Message.Trim(); continue; }
            if (v.ReadByte(p + 200) != 0xB2) Vieux++; v.Write(p + 300, (byte)0xD4); v.Flush(); s.Flush(true); }
        using (var d = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 4096, (FileOptions)0x20000000)) { d.Position = p; d.Read(a, 0, 4096); int q = 0; for (int i = 0; i < 4096; i++) if (a[i] != 0xB2) q++; if (q > 1) Recouvert++; } } File.Delete(f); } }'
Add-Type -TypeDefinition 'using System; using System.IO; using System.Threading; using System.Runtime.InteropServices; public static class RA {
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileMappingW(Microsoft.Win32.SafeHandles.SafeFileHandle f, IntPtr a, uint p, uint h, uint b, string n);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    public static bool Projeter = true;
    static void Projection(FileStream s, int fin) { if (!Projeter) { s.SetLength(fin); return; } IntPtr h = CreateFileMappingW(s.SafeFileHandle, IntPtr.Zero, 4, 0, (uint)fin, null); if (h == IntPtr.Zero) throw new IOException("CreateFileMapping, erreur " + Marshal.GetLastWin32Error()); CloseHandle(h); }
    public static string Exemple = ""; static int faux; static readonly object cle = new object();
    static void Sort(int fil, int i, out int debut, out int court, out int fin, out int mode) { var a = new Random(fil * 100003 + i); debut = 6000 + a.Next(24000); court = 1 + a.Next(debut - 1); fin = court + 1 + a.Next(20000); mode = a.Next(48); }
    static byte[] Voulu(int fil, int i, out int court, out int fin, out int mode, out byte[] plein, out int bout) { int debut; Sort(fil, i, out debut, out court, out fin, out mode); plein = new byte[debut]; for (int k = 0; k < debut; k++) plein[k] = (byte)(1 + (k * 7 + i + fil * 31) % 255);
        var v = new byte[fin]; Array.Copy(plein, v, court); bout = mode % 4 == 0 ? Math.Min(fin - court, 9) : 0; for (int k = fin - bout; k < fin; k++) v[k] = 0xA5; return v; }
    static byte[] Direct(string f) { using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 4096, (FileOptions)0x20000000)) { var b = new byte[65536]; int n = s.Read(b, 0, 65536); Array.Resize(ref b, n); return b; } }
    static void Controler(string f, byte[] v, int court, int mode, string quand) { Comparer(File.ReadAllBytes(f), f, v, court, mode, quand); Comparer(Direct(f), f, v, court, mode, quand + ", lu sans cache"); }
    static void Comparer(byte[] r, string f, byte[] v, int court, int mode, string quand) { int k = 0; while (k < v.Length && k < r.Length && r[k] == v[k]) k++; if (k < v.Length || r.Length != v.Length) { Interlocked.Increment(ref faux); lock (cle) if (Exemple.Length < 500) Exemple += string.Format(" [{0}, {1} : octet {2}, raccourci a {3}, fin {4}, taille lue {5}, mode {6}]", quand, Path.GetFileName(f), k, court, v.Length, r.Length, mode); } }
    static void Faire(string d, int fil, int n, bool relire) { int court, fin, mode, bout; byte[] plein; string sous = Path.Combine(d, "t" + fil); Directory.CreateDirectory(sous);
        for (int i = 0; i < n; i++) { var v = Voulu(fil, i, out court, out fin, out mode, out plein, out bout); string f = Path.Combine(sous, i + ".bin");
            try { if (!relire) using (var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 1)) { s.Write(plein, 0, plein.Length); if (mode / 4 % 2 == 1) s.Flush(true); if (mode / 8 % 2 == 1) Thread.Sleep(1); s.SetLength(court); if (mode / 16 % 2 == 1) s.Flush(true); if (mode % 4 == 1) s.SetLength(fin); else if (mode % 4 == 2) Projection(s, fin); else if (bout != 0) { s.Position = fin - bout; s.Write(v, fin - bout, bout); } }
                if (!relire && mode % 4 == 3) using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 1)) Projection(s, fin);
                Controler(f, v, court, mode, relire ? "disque" : "aussitot"); } catch (Exception e) { Interlocked.Increment(ref faux); lock (cle) if (Exemple.Length < 500) Exemple += " [" + e.Message + "]"; } } }
    public static int Tous(string d, int n, bool relire) { faux = 0; Exemple = ""; var t = new Thread[8]; for (int k = 0; k < 8; k++) { int q = k; t[k] = new Thread(() => Faire(d, q, n, relire)); t[k].IsBackground = true; t[k].Start(); } var limite = DateTime.Now.AddMinutes(10); foreach (var x in t) { var r = limite - DateTime.Now; if (!x.Join(r > TimeSpan.Zero ? r : TimeSpan.Zero)) return -1; } return faux; }
    static void Agrandir(string f, DateTime fin, int graine) { var a = new Random(graine); while (DateTime.Now < fin) try { using (var s = new FileStream(f, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete)) { Projection(s, 70000 + a.Next(200000)); Interlocked.Increment(ref Projections); s.SetLength(1 + a.Next(60000)); } } catch (IOException) { } catch (UnauthorizedAccessException) { } }
    static void Fermer(string f, DateTime fin, int graine) { var a = new Random(graine); while (DateTime.Now < fin) try { using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete)) { s.Position = a.Next(50000); s.WriteByte(7); } Interlocked.Increment(ref Fermetures); if (a.Next(40) == 0) { File.Move(f, f + ".b"); File.Delete(f + ".b"); } } catch (IOException) { } catch (UnauthorizedAccessException) { } }
    public static int Projections, Fermetures;
    public static bool Ensemble(string d, int secondes) { Directory.CreateDirectory(d); Projections = Fermetures = 0; var fin = DateTime.Now.AddSeconds(secondes); var t = new Thread[12]; for (int k = 0; k < 12; k++) { int q = k; string f = Path.Combine(d, "m" + q % 4); t[k] = new Thread(() => { if (q < 4) Agrandir(f, fin, q); else Fermer(f, fin, q); }); t[k].IsBackground = true; t[k].Start(); } foreach (var x in t) { var r = fin.AddMinutes(2) - DateTime.Now; if (!x.Join(r > TimeSpan.Zero ? r : TimeSpan.Zero)) return false; } return true; }
    public static string Ouvert(string f) { using (var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite)) { s.Write(new byte[40000], 0, 40000); s.Flush(true); s.SetLength(169144); Thread.Sleep(3500); using (var l = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) { s.Close(); Thread.Sleep(1500); } } return f; } }'
function Rallonger($nom) {
    try { [PR]::Essayer("$V\pr.bin", 64) } catch { Dire "  projection : $($_.Exception.InnerException.Message)"; [PR]::Recouvert = 999 }; $mal = [PR]::Vieux + [PR]::Recouvert; $t = "64 passages, $([PR]::Refus) ecritures refusees $([PR]::Erreur), projection ancienne $([PR]::Vieux), ecriture recouverte $([PR]::Recouvert)"
    if ($nom -in 'NTFS', 'FAT32') { $script:projete = [Math]::Max([int]$projete, $mal); Dire "  fichier projete et ecriture sans cache, $nom : $t" } else { Test "$nom, fichier projete et ecriture sans cache, pas pire que NTFS ou FAT32" ($mal -le [int]$projete) $t }
    # Les memes fichiers agrandis par CreateFileMapping, ouverts, fermes, renommes et effaces par douze fils : un autre driver y a fige le volume pour toujours.
    $d = "$V\ens"; $fige = -not [RA]::Ensemble($d, 20); $t = "$([RA]::Projections) projections, $([RA]::Fermetures) fermetures en 20 secondes"; if ($nom -in 'NTFS', 'FAT32') { Dire "  projections et fermetures ensemble, $nom : $t" } else { Test "$nom, projections et fermetures ensemble" (-not $fige -and [RA]::Projections -gt 20 -and [RA]::Fermetures -gt 20) $t }
    if ($fige) { Test "$nom, projections et fermetures ensemble" $false "programme fige, aucune reponse en deux minutes ; $t"; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; [Environment]::Exit($ko) }; Remove-Item -Recurse -Force $d
    # Rallonge sans rien ecrire, garde ouvert plusieurs secondes, dernier acces en lecture seule : un autre driver y a perdu la fin.
    $null = [RA]::Ouvert("$V\ouvert.bin")
    $d = "$V\ra"; $a = [RA]::Tous($d, 500, $false); $x = [RA]::Exemple; if ($a -lt 0) { Test "$nom, raccourcir puis rallonger" $false "programme fige, aucune reponse en dix minutes$x"; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; [Environment]::Exit($ko) }; Disque detach $vhd; Brancher; $z = (Get-Item "$V\ouvert.bin").Length; if ($nom -in 'NTFS', 'FAT32') { Dire "  rallonge ouvert, $nom : $z octets" } else { Test "$nom, rallonge ouvert : la taille" ($z -eq 169144) "$z octets" }; Remove-Item "$V\ouvert.bin"; $b = [RA]::Tous($d, 500, $true); $x += [RA]::Exemple; $t = "4000 fichiers, $a faux aussitot, $b apres avoir debranche le disque$x"
    if ($nom -in 'NTFS', 'FAT32') { Dire "  raccourcir puis rallonger, $nom : $t" } else { Test "$nom, raccourcir puis rallonger : des zeros" ($a + $b -eq 0) $t }
    Remove-Item -Recurse -Force $d
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=600 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'convert mbr', 'create partition primary size=300', 'format fs=ntfs quick', 'assign letter=R'
$p = Get-Partition -DiskNumber (Numero) -PartitionNumber 1; Test 'disque neuf' ((Format) -eq 'NTFS' -and $p.Size -eq 300MB) "$(Format), place $($p.Offset), $($p.Size)"; LectureSeule 'NTFS'; Rallonger 'NTFS'
Script "select vdisk file=$vhd", 'select partition 1', 'format fs=fat32 quick'; if ((Format) -eq 'FAT32') { LectureSeule 'FAT32'; Rallonger 'FAT32' } else { Test 'FAT32 pour comparer' $false (Format) }
foreach ($fs in 'FATX', 'XTAF') {
    Dire "== $fs"; Formater $fs $fs; 1..25 | ForEach-Object { Deposer "f$_.bin" (100000 + $alea.Next(1500000)) }; $null = New-Item -ItemType Directory "$V\d"; 1..20 | ForEach-Object { Deposer "d\p$_.bin" $alea.Next(60000) }; Comparer $fs; LectureSeule $fs; Rallonger $fs; Comparer "$fs, apres"
    foreach ($n in 500MB, 580MB, 200MB, 120MB) { Essayer $fs $n }; Rendre $fs
    # plein jusqu'au bout, puis un peu reduit : la table ne bouge pas, mais le dernier fichier continue apres la fin
    $libre = (New-Object IO.DriveInfo $V).AvailableFreeSpace; Deposer 'grand.bin' ($libre - 2MB); Comparer "$fs, plein"; $grand = $attendu['grand.bin']; $attendu.Remove('grand.bin'); Essayer "$fs, plein" 292MB; $attendu['grand.bin'] = $grand; Rendre "$fs, plein"
}
Disque detach $vhd; Start-Sleep 5
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
