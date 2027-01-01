# Demontage force (FSCTL_DISMOUNT_VOLUME sans verrou) pendant que des ecritures sont en cours : avec le cache, sans le cache et 16 a la
# fois sans attendre, et creation de petits fichiers. Une fois le demontage accepte, l'ancien montage ne doit plus rien ecrire : un
# autre montage, ou un formatage, peut deja etre la. La poignee du demontage reste ouverte, donc rien ne remonte le volume : tous les
# secteurs du disque sont lus deux fois, a 5 secondes. Une ecriture annoncee reussie apres le demontage serait perdue : aucune ne doit
# l'etre, ni dans les quatre fils, ni sur un fichier ouvert avant et reste au repos (avec le cache, puis vidage). Le quatrieme fil ecrit en
# ecriture immediate par un partage reseau de cette machine : le serveur de fichiers de Windows ecrit en deux temps (pages du cache, puis fin).
# Ce qu'il a confirme doit etre la apres le montage suivant. FAT32 dans le meme essai, comme reference.
# Ensuite, le disque part sans prevenir pendant des lectures avec le cache (au hasard, a la suite, et par le partage reseau) : Windows
# garde alors des pages, et la purge du fichier pouvait ne jamais finir, verrous tenus (vu avec un autre driver). Tout doit repondre.
# Machine jetable de GitHub seulement. Usage : demontage.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $vhd = "$W\demontage.vhd"
Add-Type -TypeDefinition 'using System; using System.IO; using System.Threading; using System.Runtime.InteropServices; public static class H {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    static IntPtr Ouvrir(string f, uint a, uint c) { IntPtr h = CreateFileW(f, a, 3, IntPtr.Zero, c, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); return h; }
    public static string Retirable(string d, int oui) { IntPtr h = Ouvrir(d, 0xC0000000, 3); try { var b = new byte[8]; int n; if (!DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero)) return "lire " + Marshal.GetLastWin32Error(); b[6] = (byte)oui; if (!DeviceIoControl(h, 0x2DCC18, b, 8, null, 0, out n, IntPtr.Zero)) return "changer " + Marshal.GetLastWin32Error(); DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero); return "retirable " + b[6]; } finally { CloseHandle(h); } }
    static volatile bool arret; static Thread[] fils; public static long Cache, Direct, Petits, Reseau; public static string Partage, Panne = ""; static int[] acquis = new int[128]; static FileStream repos; public static string Dernier = "";
    static bool Passe(string quoi, Action a) { try { a(); Dernier += " " + quoi; return true; } catch (Exception) { return false; } }
    static void Fil(string v, int quoi) {
        var b = new byte[65536]; for (int k = 0; k < b.Length; k++) b[k] = (byte)(k * 7 + quoi + 1);
        try {
            if (quoi == 0) { using (var s = new FileStream(v + "cache.bin", FileMode.Create)) while (!arret) { if (s.Position > 8 << 20) s.Position = 0; s.Write(b, 0, b.Length); Interlocked.Increment(ref Cache); } }
            else if (quoi == 1) { using (var s = new FileStream(v + "direct.bin", FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 4096, (FileOptions)0x20000000 | FileOptions.Asynchronous)) { s.SetLength(8 << 20); var w = new IAsyncResult[16]; long p = 0;
                try { while (!arret) { for (int k = 0; k < w.Length; k++) { if (w[k] != null) { s.EndWrite(w[k]); w[k] = null; } s.Position = p; w[k] = s.BeginWrite(b, 0, b.Length, null, null); p = (p + b.Length) % (8 << 20); Interlocked.Increment(ref Direct); } } } finally { foreach (var x in w) if (x != null) try { s.EndWrite(x); } catch (Exception) { } } } }
            else if (quoi == 3) { using (var s = new FileStream(Partage + "reseau.bin", FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 4096, FileOptions.WriteThrough)) for (int k = 1; !arret; k++) { int o = (k - 1) % 128; for (int i = 0; i < b.Length; i += 512) BitConverter.GetBytes(k).CopyTo(b, i); s.Position = o * 65536L; s.Write(b, 0, b.Length); acquis[o] = k; Interlocked.Increment(ref Reseau); } }
            else for (int k = 0; !arret; k++) { string f = v + "p" + k % 200 + ".bin"; File.WriteAllBytes(f, new byte[3000 + k % 5000]); if (k % 3 == 0) File.Delete(f); Interlocked.Increment(ref Petits); }
        } catch (Exception e) { if (quoi == 3) Panne = e.Message; } }
    // blocs confirmes au fil du partage, mais absents ou plus anciens apres le nouveau montage ; -1 : fichier illisible
    public static int Manque(string f) { int n = 0; try { var t = File.ReadAllBytes(f); for (int o = 0; o < 128; o++) if (acquis[o] != 0) for (int i = 0; i < 65536; i += 512) if (o * 65536 + i + 4 > t.Length || BitConverter.ToInt32(t, o * 65536 + i) < acquis[o]) { n++; break; } return n; } catch (Exception e) { Dernier = " " + e.Message; return -1; } }
    public static void Commencer(string v) { arret = false; Cache = Direct = Petits = Reseau = 0; Array.Clear(acquis, 0, 128); int nf = Partage == null ? 3 : 4; repos = new FileStream(v + "repos.bin", FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 4096); repos.Write(new byte[65536], 0, 65536); fils = new Thread[nf]; for (int k = 0; k < nf; k++) { int q = k; fils[k] = new Thread(() => Fil(v, q)); fils[k].IsBackground = true; fils[k].Start(); } }
    public static bool Arreter() { arret = true; bool r = true; foreach (var f in fils) r &= f.Join(60000); try { repos.Close(); } catch (Exception) { } return r; }
    static byte[] Lire(string disque, long taille) { IntPtr h = Ouvrir(disque, 0x80000000, 3); var t = new byte[taille]; var b = new byte[1 << 20]; int r; try { for (long k = 0; k < taille; k += r) { if (!ReadFile(h, b, (int)Math.Min(b.Length, taille - k), out r, IntPtr.Zero) || r == 0) throw new IOException("lecture " + Marshal.GetLastWin32Error()); Array.Copy(b, 0, t, k, r); } } finally { CloseHandle(h); } return t; }
    // secteurs changes apres le demontage et le premier, puis ecritures acceptees apres lui ; -1 : demontage refuse ; -2 : pas de reponse en 120 secondes
    public static long[] Demonter(string volume, string disque, long taille, int attente) { IntPtr h = Ouvrir(volume, 0xC0000000, 3); try { bool oui = false; int err = 0; var t = new Thread(() => { int n; oui = DeviceIoControl(h, 0x90020, null, 0, null, 0, out n, IntPtr.Zero); err = Marshal.GetLastWin32Error(); }); t.IsBackground = true; t.Start(); if (!t.Join(120000)) return new long[] { -2, 0, 0 }; if (!oui) return new long[] { -1, err, 0 };
        long tard = 0; Dernier = ""; var z = new byte[65536]; for (int k = 0; k < z.Length; k++) z[k] = 0x5A; if (Passe("ecrire", () => { repos.Position = 0; repos.Write(z, 0, z.Length); })) tard++; if (Passe("agrandir", () => { repos.Position = 65536; repos.Write(z, 0, z.Length); })) tard++; if (Passe("vider", () => repos.Flush(true))) tard++;
        var a = Lire(disque, taille); long avant = Cache + Direct + Petits + Reseau; Thread.Sleep(attente); avant = Cache + Direct + Petits + Reseau - avant; if (avant != 0) { tard += avant; Dernier += " fils"; } var b = Lire(disque, taille); long c = 0, ou = -1; for (long k = 0; k < taille; k += 512) for (int i = 0; i < 512; i++) if (a[k + i] != b[k + i]) { c++; if (ou < 0) ou = k; break; } return new[] { c, ou, tard }; } finally { CloseHandle(h); } } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=70 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'; $taille = (Get-Item $vhd).Length - 512
foreach ($fs in 'FAT32', 'FATX') { foreach ($rapide in 1, 0) {
    $nom = "$fs, $(if ($rapide) { 'suppression rapide' } else { 'cache en ecriture' })"; $null = Chemin $vhd; $r = [H]::Retirable($brut, $rapide)
    if ($fs -eq 'FATX') { $e = [D]::Formater("\??\$V", 'FATX') } else { $null = 'Y' | & format.com $V "/FS:$fs" '/A:512' /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }
    Dire "===== $nom, disque $r"; if ($e -or (Format) -ne $fs -or $r -ne "retirable $rapide") { Test "$nom, pret" $false "erreur $e, $(Format), $r"; continue }
    $mal = 0; $refus = 0; $faits = 0; $tard = 0; $muet = $false; $absents = 0; $reseau = 0
    Remove-SmbShare fatxessai -Force -ErrorAction SilentlyContinue
    try { $null = New-SmbShare -Name fatxessai -Path "$V\" -FullAccess ([Security.Principal.WindowsIdentity]::GetCurrent().Name) -ErrorAction Stop; [H]::Partage = '\\localhost\fatxessai\'; $null = Get-ChildItem ([H]::Partage) -ErrorAction Stop } catch { [H]::Partage = [NullString]::Value; Dire "  partage : $_" }
    for ($k = 0; $k -lt 12; $k++) {
        [H]::Commencer("$V\"); Start-Sleep -Milliseconds (400 + 130 * $k); $x = [H]::Demonter("\\.\$V", $brut, $taille, 5000); $n = "$([H]::Cache) avec le cache, $([H]::Direct) sans, $([H]::Petits) petits fichiers, $([H]::Reseau) par le partage"; $reseau += [H]::Reseau; $fini = [H]::Arreter()
        if ($x[0] -eq -2) { $muet = $true; Dire "  demontage $k : $n ; pas de reponse en 120 secondes"; break }
        if ($x[2]) { $tard++; if ($tard -le 3) { Dire "  demontage $k : $($x[2]) ecritures acceptees apres le demontage :$([H]::Dernier)" } }
        if ($x[0] -lt 0) { $refus++ } else { $faits++; if ($x[0]) { $mal++ } }; if (-not $fini) { $mal++ }
        if ($x[0] -or $k -eq 0 -or -not $fini) { Dire "  demontage $k : $n ; secteurs changes ensuite $($x[0]), $($x[1]) ; ecritures terminees $fini" }
        $null = Test-Path "$V\"; Start-Sleep 1
        if ([H]::Partage -and -not [H]::Reseau) { Dire "  partage, demontage $k : $([H]::Panne)" }
        if ([H]::Partage -and $x[0] -ge 0) { $m = [H]::Manque("$V\reseau.bin"); if ($m) { $absents++; if ($absents -le 3) { Dire "  demontage $k : $m blocs confirmes au partage, puis absents$(if ($m -lt 0) { [H]::Dernier })" } } }
    }
    Dire "$nom : $faits demontages, $refus refus, $mal avec une ecriture ensuite, $tard avec une ecriture acceptee puis perdue, $reseau ecritures par le partage, $absents fois des blocs confirmes puis absents$(if ($muet) { ', puis un demontage sans reponse' })"
    if ($fs -eq 'FATX') { Test "$nom, rien n'est ecrit apres un demontage force" ($mal -eq 0 -and $faits -ge 10) "$faits demontages, $mal mauvais"; $null = Verifier $nom; Test "$nom, aucune ecriture acceptee apres un demontage force" ($tard -eq 0 -and -not $muet) "$tard demontages$(if ($muet) { ', un sans reponse' })"; Test "$nom, ce que le partage reseau a confirme est sur le disque" ($absents -eq 0 -and $reseau -gt 0) "$reseau ecritures, $absents demontages avec des blocs absents" }
    Remove-SmbShare fatxessai -Force -ErrorAction SilentlyContinue
    if ($muet) { break }
}; if ($muet) { break } }
if (-not $muet) {
    Add-Type -TypeDefinition 'using System; using System.IO; using System.Threading; public static class L {
        static Thread[] fils; static volatile bool arret; public static long Lus; public static int Faux;
        static void Fil(string f, int quoi, int graine) { var b = new byte[65536]; var h = new Random(graine); try { using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 4096, quoi == 2 ? (FileOptions)0x20000000 : FileOptions.None)) { long n = s.Length; while (!arret) {
            int t = quoi == 0 ? 4096 : 65536; if (quoi != 1) s.Position = (long)h.Next((int)(n / 65536)) * 65536; else if (s.Position >= n - 65536) s.Position = 0; long p = s.Position; int r = s.Read(b, 0, t); for (int i = 0; i + 4 <= r; i += 4096) if (BitConverter.ToInt32(b, i) != (int)((p + i) / 4096 * 7 + 3)) Interlocked.Increment(ref Faux); Interlocked.Increment(ref Lus); } } } catch (Exception) { } }
        public static void Creer(string f, int mo) { var b = new byte[mo << 20]; for (int i = 0; i < b.Length; i += 4096) BitConverter.GetBytes(i / 4096 * 7 + 3).CopyTo(b, i); File.WriteAllBytes(f, b); }
        public static void Commencer(string f, string partage, int graine) { arret = false; Lus = 0; fils = new Thread[partage == null ? 4 : 6]; for (int k = 0; k < fils.Length; k++) { int q = k; fils[k] = new Thread(() => Fil(q < 4 ? f : partage, q < 4 ? q % 2 : 2, graine * 10 + q)); fils[k].IsBackground = true; fils[k].Start(); } }
        public static bool Finir(int ms) { arret = true; bool r = true; foreach (var t in fils) r &= t.Join(ms); return r; }
        public static bool Existe(string f, int ms) { bool r = false; var t = new Thread(() => { r = File.Exists(f); }); t.IsBackground = true; t.Start(); if (!t.Join(ms)) throw new TimeoutException(f + " : pas de reponse"); return r; } } '
    foreach ($fs in 'FATX', 'FAT32') {
        $null = Chemin $vhd; $null = [H]::Retirable($brut, 0); if ($fs -eq 'FATX') { $e = [D]::Formater("\??\$V", 'FATX') } else { $null = 'Y' | & format.com $V "/FS:$fs" '/A:512' /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }
        $nom = "$fs, disque retire pendant des lectures"; Dire "===== $nom"; if ($e -or (Format) -ne $fs) { Test "$nom, pret" $false "erreur $e, $(Format)"; continue }
        [L]::Creer("$V\gros.bin", 30); [L]::Faux = 0; $bon = 0; $lus = 0; $gele = ''; $partages = 0
        for ($k = 0; $k -lt 40 -and -not $gele; $k++) {
            try {
                $p = [NullString]::Value; Remove-SmbShare fatxessai -Force -ErrorAction SilentlyContinue
                if ($k % 2) { try { $null = New-SmbShare -Name fatxessai -Path "$V\" -FullAccess ([Security.Principal.WindowsIdentity]::GetCurrent().Name) -ErrorAction Stop; $p = '\\localhost\fatxessai\gros.bin'; $partages++ } catch { } }
                Disque detach $vhd; Disque attach $vhd; $a = 0; while (-not [L]::Existe("$V\gros.bin", 60000) -and $a++ -lt 60) { Start-Sleep -Milliseconds 500 }; if ($a -ge 60) { Dire "  passage $k : volume absent"; break }
                [L]::Commencer("$V\gros.bin", $p, $k); Start-Sleep -Milliseconds (($k * 37) % 400); Disque detach $vhd; if (-not [L]::Finir(60000)) { $gele = 'une lecture'; break }
                $lus += [L]::Lus; $null = [L]::Existe("$V\gros.bin", 60000); Disque attach $vhd; $a = 0; while (-not [L]::Existe("$V\gros.bin", 60000) -and $a++ -lt 60) { Start-Sleep -Milliseconds 500 }; if ($a -lt 60) { $bon++ }
            } catch { $gele = "$_" }
        }
        Dire "$nom : $bon passages sur 40, $partages avec le partage, $lus lectures, $([L]::Faux) fausses $gele"
        if ($fs -eq 'FATX') { Test "$nom, tout repond" ($bon -eq 40 -and -not $gele) "$bon sur 40 $gele"; Test "$nom, contenu" ([L]::Faux -eq 0 -and $lus -gt 0) "$lus lectures, $([L]::Faux) fausses"; if (-not $gele) { $null = Verifier $nom } }
        if ($gele) { break }
    }
    Remove-SmbShare fatxessai -Force -ErrorAction SilentlyContinue
}
Disque detach $vhd; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
