# Demontage force (FSCTL_DISMOUNT_VOLUME sans verrou) pendant que des ecritures sont en cours : avec le cache, sans le cache et 16 a la
# fois sans attendre, et creation de petits fichiers. Une fois le demontage accepte, l'ancien montage ne doit plus rien ecrire : un
# autre montage, ou un formatage, peut deja etre la. La poignee du demontage reste ouverte, donc rien ne remonte le volume : tous les
# secteurs du disque sont lus deux fois, a 5 secondes. FAT32 dans le meme essai, comme reference.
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
    static volatile bool arret; static Thread[] fils; public static long Cache, Direct, Petits; static readonly object porte = new object();
    static void Fil(string v, int quoi) {
        var b = new byte[65536]; for (int k = 0; k < b.Length; k++) b[k] = (byte)(k * 7 + quoi + 1);
        try {
            if (quoi == 0) { using (var s = new FileStream(v + "cache.bin", FileMode.Create)) while (!arret) { if (s.Position > 8 << 20) s.Position = 0; s.Write(b, 0, b.Length); Interlocked.Increment(ref Cache); } }
            else if (quoi == 1) { using (var s = new FileStream(v + "direct.bin", FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 4096, (FileOptions)0x20000000 | FileOptions.Asynchronous)) { s.SetLength(8 << 20); var w = new IAsyncResult[16]; long p = 0;
                try { while (!arret) { for (int k = 0; k < w.Length; k++) { if (w[k] != null) { s.EndWrite(w[k]); w[k] = null; } s.Position = p; w[k] = s.BeginWrite(b, 0, b.Length, null, null); p = (p + b.Length) % (8 << 20); Interlocked.Increment(ref Direct); } } } finally { foreach (var x in w) if (x != null) try { s.EndWrite(x); } catch (Exception) { } } } }
            else for (int k = 0; !arret; k++) { string f = v + "p" + k % 200 + ".bin"; File.WriteAllBytes(f, new byte[3000 + k % 5000]); if (k % 3 == 0) File.Delete(f); Interlocked.Increment(ref Petits); }
        } catch (Exception) { } }
    public static void Commencer(string v) { arret = false; Cache = Direct = Petits = 0; fils = new Thread[3]; for (int k = 0; k < 3; k++) { int q = k; fils[k] = new Thread(() => Fil(v, q)); fils[k].IsBackground = true; fils[k].Start(); } }
    public static bool Arreter() { arret = true; bool r = true; foreach (var f in fils) r &= f.Join(60000); return r; }
    static byte[] Lire(string disque, long taille) { IntPtr h = Ouvrir(disque, 0x80000000, 3); var t = new byte[taille]; var b = new byte[1 << 20]; int r; try { for (long k = 0; k < taille; k += r) { if (!ReadFile(h, b, (int)Math.Min(b.Length, taille - k), out r, IntPtr.Zero) || r == 0) throw new IOException("lecture " + Marshal.GetLastWin32Error()); Array.Copy(b, 0, t, k, r); } } finally { CloseHandle(h); } return t; }
    // secteurs changes apres le demontage, ou -1 si le demontage est refuse
    public static long[] Demonter(string volume, string disque, long taille, int attente) { IntPtr h = Ouvrir(volume, 0xC0000000, 3); try { int n; if (!DeviceIoControl(h, 0x90020, null, 0, null, 0, out n, IntPtr.Zero)) return new long[] { -1, Marshal.GetLastWin32Error() };
        var a = Lire(disque, taille); Thread.Sleep(attente); var b = Lire(disque, taille); long c = 0, ou = -1; for (long k = 0; k < taille; k += 512) for (int i = 0; i < 512; i++) if (a[k + i] != b[k + i]) { c++; if (ou < 0) ou = k; break; } return new[] { c, ou }; } finally { CloseHandle(h); } } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=70 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'; $taille = (Get-Item $vhd).Length - 512
foreach ($fs in 'FAT32', 'FATX') { foreach ($rapide in 1, 0) {
    $nom = "$fs, $(if ($rapide) { 'suppression rapide' } else { 'cache en ecriture' })"; $null = Chemin $vhd; $r = [H]::Retirable($brut, $rapide)
    if ($fs -eq 'FATX') { $e = [D]::Formater("\??\$V", 'FATX') } else { $null = 'Y' | & format.com $V "/FS:$fs" '/A:512' /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }
    Dire "===== $nom, disque $r"; if ($e -or (Format) -ne $fs -or $r -ne "retirable $rapide") { Test "$nom, pret" $false "erreur $e, $(Format), $r"; continue }
    $mal = 0; $refus = 0; $faits = 0
    for ($k = 0; $k -lt 12; $k++) {
        [H]::Commencer("$V\"); Start-Sleep -Milliseconds (400 + 130 * $k); $x = [H]::Demonter("\\.\$V", $brut, $taille, 5000); $n = "$([H]::Cache) avec le cache, $([H]::Direct) sans, $([H]::Petits) petits fichiers"; $fini = [H]::Arreter()
        if ($x[0] -lt 0) { $refus++ } else { $faits++; if ($x[0]) { $mal++ } }; if (-not $fini) { $mal++ }
        if ($x[0] -or $k -eq 0 -or -not $fini) { Dire "  demontage $k : $n ; secteurs changes ensuite $($x[0]), $($x[1]) ; ecritures terminees $fini" }
        $null = Test-Path "$V\"; Start-Sleep 1
    }
    Dire "$nom : $faits demontages, $refus refus, $mal avec une ecriture ensuite"
    if ($fs -eq 'FATX') { Test "$nom, rien n'est ecrit apres un demontage force" ($mal -eq 0 -and $faits -ge 10) "$faits demontages, $mal mauvais"; $null = Verifier $nom }
} }
Disque detach $vhd; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
