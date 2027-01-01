# Appels de Windows sur un volume et son disque, et fichiers d'essai. Charge par chiffre.ps1 et bitlocker.ps1, qui donnent
# $V (lettre du volume essaye) et $alea.
Add-Type -TypeDefinition 'using System; using System.IO; using System.Runtime.InteropServices; public static class D {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, IntPtr b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool WriteFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetFilePointerEx(IntPtr h, long p, IntPtr z, uint m);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct Demande { public int taille, options; public string volume, systeme, nom; public int bloc; public IntPtr avance, contexte; }
    [DllImport("ufatx.dll")] static extern uint FormatVolume(ref Demande d);
    public static uint Formater(string v, string s) { return Formater(v, s, 0); }
    public static uint Formater(string v, string s, int bloc) { var d = new Demande { options = 1, volume = v, systeme = s, nom = "", bloc = bloc }; d.taille = Marshal.SizeOf(d); return FormatVolume(ref d); }
    static IntPtr Ouvrir(string f, uint a) { IntPtr h = CreateFileW(f, a, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); return h; }
    static byte[] Demander(IntPtr h, uint c, byte[] i, int l, out int e) { var o = new byte[l]; int n; e = DeviceIoControl(h, c, i, i == null ? 0 : i.Length, o, l, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); return o; }
    // ce que le volume dit de son disque : cout des deplacements, TRIM, place sur le disque, numero du disque
    public static string Type(string v) {
        IntPtr h = Ouvrir(@"\\.\" + v, 0); int e; string t = ""; foreach (int p in new[] { 7, 8 }) { byte[] o = Demander(h, 0x2D1400, new byte[] { (byte)p, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, 12, out e); t += (p == 7 ? "deplacement " : ", TRIM ") + (e == 0 ? "" + o[8] : "erreur " + e); }
        byte[] x = Demander(h, 0x560000, null, 32, out e); t += ", etendue " + (e == 0 ? "disque " + BitConverter.ToInt32(x, 8) : "erreur " + e); x = Demander(h, 0x2D1080, null, 12, out e); t += ", numero " + (e == 0 ? "" + BitConverter.ToInt32(x, 4) : "erreur " + e); CloseHandle(h); return t; }
    // clusters libres d apres le driver dans cette partie du volume ; -1 si elle sort de la zone des fichiers
    public static long Libres(string v, int cluster, long p, long n) { IntPtr h = Ouvrir(@"\\.\" + v, 0x80000000); try { int e; byte[] b = Demander(h, 0x90234, null, 8, out e); if (e != 0) throw new IOException("debut des clusters " + e); long d = 512 * BitConverter.ToInt64(b, 0);
        byte[] m = Demander(h, 0x9006F, new byte[8], 1 << 20, out e); if (e != 0) throw new IOException("carte " + e); long t = BitConverter.ToInt64(m, 8), l = 0; if (p < d) return -1; for (long k = (p - d) / cluster; k <= (p + n - 1 - d) / cluster; k++) { if (k >= t) return -1; if ((m[16 + k / 8] >> (int)(k % 8) & 1) == 0) l++; } return l; } finally { CloseHandle(h); } }
    public static int Configurer() { IntPtr h = Ouvrir(@"\\.\VeraCrypt", 0xC0000000); int e; Demander(h, 0x222000 + 37 * 4, null, 0, out e); CloseHandle(h); return e; }
    // memoire alignee : sans cela, erreur 87 une fois sur deux sur une image de console
    public static byte[] Lire(string f, long p, int n) { IntPtr h = Ouvrir(f, 0x80000000); var b = new byte[n]; int r; IntPtr m = Marshal.AllocHGlobal(n + 4096), t = new IntPtr((m.ToInt64() + 4095) & ~4095L); SetFilePointerEx(h, p, IntPtr.Zero, 0); bool ok = ReadFile(h, t, n, out r, IntPtr.Zero); int e = Marshal.GetLastWin32Error(); CloseHandle(h); Marshal.Copy(t, b, 0, n); Marshal.FreeHGlobal(m); if (!ok || r != n) throw new IOException("lecture " + e); return b; }
    public static byte[] Tout(string f, long n) { IntPtr h = Ouvrir(f, 0x80000000); try { var t = new byte[n]; var b = new byte[1 << 20]; int r; SetFilePointerEx(h, 0, IntPtr.Zero, 0);
            for (long k = 0; k < n; k += r) { if (!ReadFile(h, b, (int)Math.Min(b.Length, n - k), out r, IntPtr.Zero) || r == 0) throw new IOException("lecture " + Marshal.GetLastWin32Error()); Array.Copy(b, 0, t, k, r); } return t; } finally { CloseHandle(h); } }
    static void Ecrire(IntPtr h, long p, byte[] b, int n) { int r; SetFilePointerEx(h, p, IntPtr.Zero, 0); if (!WriteFile(h, b, n, out r, IntPtr.Zero)) throw new IOException("ecriture " + Marshal.GetLastWin32Error()); }
    public static int Verrou(string v) { IntPtr h = Ouvrir(@"\\.\" + v, 0xC0000000); try { int e; Demander(h, 0x90018, null, 0, out e); return e; } finally { CloseHandle(h); } }
    // dans un volume monte : verrouiller, demonter, ecrire, comme ufatx.dll ; un volume en lecture seule l accepte aussi
    public static void Modifier(string v, long p, byte[] b) { IntPtr h = Ouvrir(@"\\.\" + v, 0xC0000000); try { int e; Demander(h, 0x90018, null, 0, out e); if (e != 0) throw new IOException("verrou " + e); Demander(h, 0x90020, null, 0, out e); if (e != 0) throw new IOException("demontage " + e); Ecrire(h, p, b, b.Length); } finally { CloseHandle(h); } }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr OpenMutexW(uint a, bool i, string n);
    [DllImport("ntdll.dll")] static extern int NtSuspendProcess(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
    static bool Pris(string n) { IntPtr h = OpenMutexW(0x100000, false, n); if (h == IntPtr.Zero) return false; CloseHandle(h); return true; }
    // les appels de Windows et leur code d erreur, sans rien qui reessaie ou cache ; direct : FILE_FLAG_WRITE_THROUGH
    public static IntPtr Creer(string f, bool direct) { IntPtr h = CreateFileW(f, 0xC0000000, 3, IntPtr.Zero, 2, direct ? 0x80000000 : 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); return h; }
    public static int Ajouter(IntPtr h, byte[] b) { int r; if (!WriteFile(h, b, b.Length, out r, IntPtr.Zero)) return Marshal.GetLastWin32Error(); return r == b.Length ? 0 : -1; }
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool FlushFileBuffers(IntPtr h);
    public static int Vider(IntPtr h) { return FlushFileBuffers(h) ? 0 : Marshal.GetLastWin32Error(); }
    public static int Fermer(IntPtr h) { return CloseHandle(h) ? 0 : Marshal.GetLastWin32Error(); }
    // lance un programme et le suspend pendant qu il tient ce verrou ; rien s il finit sans l avoir pris
    public static System.Diagnostics.Process Retenir(string f, string a, string n) {
        var p = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(f, a) { UseShellExecute = false, CreateNoWindow = true });
        while (!p.HasExited) if (Pris(n)) { NtSuspendProcess(p.Handle); if (Pris(n)) return p; NtResumeProcess(p.Handle); p.WaitForExit(); } return null; }
    // nombre d objets « Device » du noyau, pour voir ceux qu un demontage laisse en memoire
    [DllImport("ntdll.dll")] static extern int NtQueryObject(IntPtr h, int c, IntPtr o, int l, out int n);
    public static int Peripheriques() {
        int l = 1 << 20, n; IntPtr o = Marshal.AllocHGlobal(l); try { int s = NtQueryObject(IntPtr.Zero, 3, o, l, out n); if (s != 0) throw new IOException("NtQueryObject " + s.ToString("x"));
            long p = o.ToInt64() + 8; for (int k = Marshal.ReadInt32(o); k > 0; k--) { var t = new IntPtr(p); int m = (ushort)Marshal.ReadInt16(t, 2); if (Marshal.PtrToStringUni(Marshal.ReadIntPtr(t, 8), (ushort)Marshal.ReadInt16(t) / 2) == "Device") return Marshal.ReadInt32(t, 16); p += 104 + (m + 7 & ~7); }
            throw new IOException("type Device absent"); } finally { Marshal.FreeHGlobal(o); } }
    // blocs de 4 Kio qui different entre deux lectures d un volume, avec le texte lisible du second
    public static string Differences(byte[] a, byte[] b) {
        var t = new System.Text.StringBuilder(); int n = 0; for (int p = 0; p < a.Length; p += 4096) { bool m = true; for (int k = p; k < p + 4096; k++) if (a[k] != b[k]) { m = false; break; } if (m) continue; if (n++ > 11) continue;
            t.Append(p + " : "); foreach (var x in new[] { a, b }) { string s = System.Text.RegularExpressions.Regex.Replace(System.Text.Encoding.ASCII.GetString(x, p, 4096), @"[^\x21-\x7E]+", " "); t.Append("[" + (s.Length > 400 ? s.Substring(0, 400) : s) + "] "); } } return n + " blocs. " + t; }
    // blocs de 4 Kio qui different, et combien ne sont ni notre journal, ni un dossier ou BitLocker refait ses fichiers TEMP{...}
    public static int[] Imprevus(byte[] a, byte[] b) { int n = 0, x = 0; for (int p = 0; p < a.Length; p += 4096) { bool m = true; for (int k = p; k < p + 4096; k++) if (a[k] != b[k]) { m = false; break; } if (m) continue; n++;
            string s = System.Text.Encoding.ASCII.GetString(b, p, 4096); if (!s.StartsWith("OFATXJNL", StringComparison.Ordinal) && s.IndexOf("TEMP{", StringComparison.Ordinal) < 0) x++; } return new[] { n, x }; }
    // fichiers de grande taille au contenu tire d une graine ; Relire rend la premiere et la derniere difference, ou rien
    static void Bloc(byte[] b, ref ulong x) { for (int k = 0; k < b.Length; k += 8) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; for (int i = 0; i < 8; i++) b[k + i] = (byte)(x >> 8 * i); } }
    public static int Remplir(string f, int graine, int mo) { ulong x = (ulong)graine * 2654435761 + 1; var b = new byte[1 << 20]; IntPtr h = Creer(f, false); int e = 0; for (int k = 0; k < mo && e == 0; k++) { Bloc(b, ref x); e = Ajouter(h, b); } if (e == 0) e = Vider(h); int c = Fermer(h); return e != 0 ? e : c; }
    // vide si le contenu est juste, sinon la premiere et la derniere difference
    public static string Relire(string f, int graine, int mo) { ulong x = (ulong)graine * 2654435761 + 1; var b = new byte[1 << 20]; var l = new byte[1 << 20]; long un = -1, fin = 0, n = 0; string vu = "";
        using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 1 << 20)) { if (s.Length != (long)mo << 20) return "longueur " + s.Length; for (int k = 0; k < mo; k++) { Bloc(b, ref x); int r = 0, t; while (r < l.Length && (t = s.Read(l, r, l.Length - r)) > 0) r += t;
            for (int i = 0; i < b.Length; i++) if (b[i] != l[i]) { if (un < 0) { un = ((long)k << 20) + i; vu = BitConverter.ToString(l, i & ~15, 16); } fin = ((long)k << 20) + i; n++; } } } return un < 0 ? "" : n + " octets, de " + un + " a " + fin + ", lu " + vu; }
    // table de partitions a une partition, puis le contenu du fichier dans cette partition
    public static void Partition(string disque, string f) {
        IntPtr h = Ouvrir(disque, 0xC0000000); var s = File.OpenRead(f); var m = new byte[512]; new Random().NextBytes(m); Array.Clear(m, 0, 440); Array.Clear(m, 444, 66); m[446 + 4] = 7; for (int k = 0; k < 3; k++) { m[447 + k] = 0xFE; m[451 + k] = 0xFE; }
        BitConverter.GetBytes(2048).CopyTo(m, 454); BitConverter.GetBytes((int)(s.Length / 512)).CopyTo(m, 458); m[510] = 0x55; m[511] = 0xAA;
        var b = new byte[1 << 20]; int n; long p = 1 << 20; while ((n = s.Read(b, 0, b.Length)) > 0) { Ecrire(h, p, b, n); p += n; } s.Dispose(); Ecrire(h, 0, m, 512); CloseHandle(h); }
    // empreinte d une partie du disque, et nombre de Mo entierement a zero
    public static string Empreinte(string disque, long debut, long taille) { IntPtr h = Ouvrir(disque, 0x80000000); var b = new byte[1 << 20]; int r, z = 0; SetFilePointerEx(h, debut, IntPtr.Zero, 0); var a = System.Security.Cryptography.SHA256.Create();
        for (long k = 0; k < taille; k += b.Length) { if (!ReadFile(h, b, b.Length, out r, IntPtr.Zero)) throw new IOException("lecture " + Marshal.GetLastWin32Error()); bool vide = true; foreach (byte o in b) if (o != 0) { vide = false; break; } if (vide) z++; a.TransformBlock(b, 0, r, b, 0); }
        a.TransformFinalBlock(b, 0, 0); CloseHandle(h); return BitConverter.ToString(a.Hash).Replace("-", "").Substring(0, 16) + ", " + z + " Mo a zero"; } }'

# sans passer par la coquille de Windows, qui peut attendre un volume dont le disque n'est plus la
function Lancer($programme, $options) { $i = New-Object Diagnostics.ProcessStartInfo $programme, $options; $i.UseShellExecute = $false; $p = [Diagnostics.Process]::Start($i); if (-not $p.WaitForExit(120000)) { Dire "$programme $options ne finit pas"; $p.Kill(); if ($p.WaitForExit(5000)) { Photo 'bloque' @(Fenetres)[0] } else { Dire '  et ne peut pas etre arrete' }; return -1 }; $p.ExitCode }
function Ctl { $o = & "$f\fatxctl.exe" @args 2>&1; $script:code = $LASTEXITCODE; "$($o -join ' ') (code $script:code)" }
function Format { try { (New-Object IO.DriveInfo $V).DriveFormat } catch { "$($_.Exception.InnerException.Message)" } }
function Sha($o) { [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($o)).Replace('-', '') }
function Octets($n) { $o = New-Object byte[] $n; $alea.NextBytes($o); , $o }
function Deposer($nom, $n) { $o = Octets $n; [IO.File]::WriteAllBytes("$V\$nom", $o); $script:attendu[$nom] = Sha $o }
function Comparer($nom) { $d = @($script:attendu.Keys | Where-Object { try { (Sha ([IO.File]::ReadAllBytes("$V\$_"))) -ne $script:attendu[$_] } catch { $true } }); Test "$nom, contenu" ($d.Count -eq 0) "$($script:attendu.Count) fichiers, $($d.Count) differents $($d | Select-Object -First 3)" }
function Verifier($nom) { $o = Ctl verifier $V; Test "$nom, volume valide" ($script:code -in 0, 2) $o }
# deux fichiers ecrits par morceaux, en alternance
function Morceler {
    $s = 1..2 | ForEach-Object { [IO.File]::Open("$V\m$_.bin", 'Create') }; $o = 1..2 | ForEach-Object { , (Octets 4000000) }
    for ($k = 0; $k -lt 4000000; $k += 20000) { 0..1 | ForEach-Object { $s[$_].Write($o[$_], $k, 20000); $s[$_].Flush($true) } }
    0..1 | ForEach-Object { $s[$_].Dispose(); $script:attendu["m$($_ + 1).bin"] = Sha $o[$_] }
}
function Formater($nom, $systeme) { $e = [D]::Formater("\??\$V", $systeme); Test "$nom, formatage $systeme" ($e -eq 0 -and (Format) -eq 'FATX') "erreur $e, $(Format), $([Q]::Nom($V)), $([D]::Type($V))"; $script:attendu = @{} }
function Chemin($vhd) { $n = (Get-DiskImage -ImagePath $vhd).Number; $script:brut = "\\.\PhysicalDrive$n"; "\Device\Harddisk$n\Partition1" }

# la commande chkdsk de Windows, par l'uraw.dll de VolFormat ; sans /F elle ne doit rien ecrire
function Volume { try { $s = (New-Object IO.DriveInfo $V).TotalSize } catch { $s = 0 }; if (-not $s) { $s = 64MB }; [D]::Empreinte("\\.\$V", 0, $s - $s % 1MB) }
function Tout { $s = (New-Object IO.DriveInfo $V).TotalSize; , [D]::Tout("\\.\$V", $s - $s % 1MB) }
# chaque demande de verrou, meme refusee, fait refaire a BitLocker ses fichiers FVE2 et TEMP{...} dans System Volume Information
# (mesure sans chkdsk) : pour ce seul cas, les blocs changes doivent etre ceux de ce dossier et du journal
function Controle($nom, $options, $code, [bool]$inchange) {
    # chkdsk pose une question quand un volume NTFS ou FAT est occupe : repondre non, pour ne pas l'attendre sans fin
    $avant = $null; if ($inchange -and $nom -like 'BitLocker*ouvert') { $avant = Tout } elseif ($inchange) { $a = Volume }; $o = (('N', 'N' | & chkdsk.exe $V @options 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) -join ' | '); $c = $LASTEXITCODE; $script:dit = $o
    Test "$nom, chkdsk $options" ($c -eq $code) "code $c, $o"; if ($inchange -and $avant) { $x = Tout; $d = [D]::Imprevus($avant, $x); Test "$nom, chkdsk $options, rien d'ecrit hors des fichiers de BitLocker" ($avant.Length -eq $x.Length -and $avant.Length -gt 64MB -and $d[1] -eq 0) "$($d[0]) blocs changes, $($d[1]) imprevus, sur $($x.Length) octets"; if ($d[1]) { Dire "  $([D]::Differences($avant, $x))" } } elseif ($inchange) { $b = Volume; Test "$nom, chkdsk $options, rien d'ecrit" ($a -and $a -eq $b) "$a, $b" }
}
# coupe la chaine d'un fichier, dans une table de 16 bits
function Couper {
    Deposer 'coupe.bin' 700000; $o = [D]::Lire("\\.\$V", 0, 1048576 * 4); $t = [Text.Encoding]::GetEncoding(28591).GetString($o); $p = $t.IndexOf('coupe.bin', [StringComparison]::Ordinal) - 2; $c = $o[($p + 0x2C)..($p + 0x2F)]; if ($o[0] -eq 0x58) { [Array]::Reverse($c) }
    $c = [BitConverter]::ToInt32([byte[]]$c, 0); $b = New-Object byte[] 512; $k = 4096 + 2 * $c; $d = $k - $k % 512; [Array]::Copy($o, $d, $b, 0, 512); $b[$k - $d] = 0; $b[$k - $d + 1] = 0; [D]::Modifier($V, $d, $b); Dire "  coupe.bin, cluster $c, coupe, $(Format)"; $script:attendu.Remove('coupe.bin')
}
function Chkdsk($nom, $systeme) {
    Dire "== $nom, $systeme, commande chkdsk"; Formater "$nom, chkdsk" $systeme; 1..20 | ForEach-Object { Deposer "f$_.bin" $alea.Next(200000) }
    Controle "$nom, $systeme sain" @() 0 $true; Test "$nom, $systeme reconnu" ($dit -like "*$systeme*") ''; Controle "$nom, $systeme sain" @('/F') 0 $false; Comparer "$nom, $systeme, apres chkdsk /F"
    $s = [IO.File]::Open("$V\ouvert.bin", 'Create'); $o = Octets 300000; $s.Write($o, 0, 200000); $s.Flush($true); Controle "$nom, $systeme, fichier ouvert" @('/F') 3 $true
    $s.Write($o, 200000, 100000); $s.Flush($true); $s.Dispose(); $script:attendu['ouvert.bin'] = Sha $o; Comparer "$nom, $systeme, fichier ouvert"
    $s = [IO.File]::Open("$V\ouvert2.bin", 'Create'); $s.Write($o, 0, 200000); $s.Flush($true); Controle "$nom, $systeme, fichier ouvert" @('/X') 0 $false; try { $s.Write($o, 0, 100000); $s.Flush($true); $e = 'ecrit' } catch { $e = 'refuse' }; try { $s.Dispose() } catch { }; Test "$nom, $systeme, /X a demonte le volume" ($e -eq 'refuse') $e
    Couper; Controle "$nom, $systeme abime" @() 3 $true; Controle "$nom, $systeme abime" @('/F') 1 $false; Controle "$nom, $systeme repare" @() 0 $true; Test "$nom, $systeme repare, sain pour Windows" (Sain $V) ''; Comparer "$nom, $systeme repare"
}
