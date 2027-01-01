# Ce qui reste d'un fichier qui grandit, ni vide ni ferme, quand le disque part pendant l'ecriture, avec la suppression rapide :
# FATX compare a NTFS, FAT32 et exFAT, sur le meme disque virtuel. Deux retraits :
# - photo : les ecritures sont arretees entre deux appels, tous les secteurs du disque sont lus, puis relus plus tard comme un disque
#   rebranche. Rien de ce que Windows garde en memoire, ni la fermeture du fichier, n'y est. Ce que le disque a accepte y est : une
#   panne qui vide aussi le cache du disque n'est pas simulee ;
# - debranche : le disque virtuel est detache pendant que les ecritures continuent. Windows peut encore ecrire pendant ce temps.
# Machine jetable de GitHub seulement. Usage : croissance.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $vhd = "$W\croissance.vhd"
Add-Type -TypeDefinition 'using System; using System.IO; using System.Threading; using System.Diagnostics; using System.Runtime.InteropServices; public static class G {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool WriteFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    static IntPtr Ouvrir(string f, uint a, uint c) { IntPtr h = CreateFileW(f, a, 3, IntPtr.Zero, c, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); return h; }
    public static string Retirable(string d) { IntPtr h = Ouvrir(d, 0xC0000000, 3); try { var b = new byte[8]; int n; if (!DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero)) return "lire " + Marshal.GetLastWin32Error(); b[6] = 1; if (!DeviceIoControl(h, 0x2DCC18, b, 8, null, 0, out n, IntPtr.Zero)) return "changer " + Marshal.GetLastWin32Error(); DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero); return "retirable " + b[6] + ", cache force " + b[7]; } finally { CloseHandle(h); } }
    // octet attendu a chaque place du fichier
    static void Remplir(byte[] b, int n, long p) { for (int k = 0; k < n; k++) { ulong x = (ulong)((p + k) / 8 + 1) * 0x9E3779B97F4A7C15UL; b[k] = (byte)(x >> (int)((p + k) % 8 * 8)); } }
    static readonly object porte = new object(); static IntPtr fichier; static volatile bool arret; static Thread fil; public static long Fini; public static int Erreur;
    public static void Commencer(string f, int bloc, int pause) { fichier = Ouvrir(f, 0xC0000000, 2); arret = false; Fini = 0; Erreur = 0;
        fil = new Thread(() => { var b = new byte[bloc]; while (!arret) { Remplir(b, bloc, Fini); lock (porte) { int r; if (!WriteFile(fichier, b, bloc, out r, IntPtr.Zero)) { Erreur = Marshal.GetLastWin32Error(); return; } Fini += r; } Thread.Sleep(pause); } }); fil.IsBackground = true; fil.Start(); }
    public static void Arreter() { arret = true; if (fil.Join(60000)) CloseHandle(fichier); else Erreur = -1; }
    // tous les secteurs du disque, entre deux ecritures : octets des ecritures finies, duree de la lecture en ms
    public static long[] Photo(string disque, string f, long taille) { IntPtr h = Ouvrir(disque, 0x80000000, 3); var t = new byte[taille]; var b = new byte[1 << 20]; long n; var m = new Stopwatch();
        try { lock (porte) { n = Fini; m.Start(); int r; for (long k = 0; k < taille; k += r) { if (!ReadFile(h, b, (int)Math.Min(b.Length, taille - k), out r, IntPtr.Zero) || r == 0) throw new IOException("lecture " + Marshal.GetLastWin32Error()); Array.Copy(b, 0, t, k, r); } m.Stop(); } } finally { CloseHandle(h); } File.WriteAllBytes(f, t); return new[] { n, m.ElapsedMilliseconds }; }
    public static void Poser(string vhd, string f) { var b = File.ReadAllBytes(f); using (var s = new FileStream(vhd, FileMode.Open, FileAccess.Write)) s.Write(b, 0, b.Length); }
    // longueur du fichier, et octets justes depuis le debut
    public static long[] Juste(string f) { using (var s = File.OpenRead(f)) { var b = new byte[1 << 20]; var a = new byte[1 << 20]; long p = 0; int r; while ((r = s.Read(b, 0, b.Length)) > 0) { Remplir(a, r, p); for (int k = 0; k < r; k++) if (a[k] != b[k]) return new[] { s.Length, p + k }; p += r; } return new[] { s.Length, p }; } } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Numero { (Get-DiskImage -ImagePath $vhd).Number }
function Brancher { Disque attach $vhd; Start-Sleep 2; if (-not (Test-Path "$V\")) { Script "select disk $(Numero)", 'select partition 1', 'assign letter=R'; Start-Sleep 1 } }
# ce qui manque des ecritures finies, apres rebranchement
function Manque($nom, $fini) {
    $l, $j = 0, 0; $x = try { $l, $j = [G]::Juste("$V\grandit.bin"); '' } catch { ", $($_.Exception.InnerException.Message)" }
    Dire ('  {0} : ecrit {1}, longueur {2}, juste {3}, MANQUE {4}{5}' -f $nom, $fini, $l, $j, [Math]::Max(0, $fini - $j), $x); [Math]::Max(0, $fini - $j)
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=70 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'; $taille = (Get-Item $vhd).Length - 512
foreach ($bloc in 65536, 4096, 1000) { $pire = @{}; $parti = @{}; foreach ($fs in 'NTFS', 'FAT32', 'exFAT', 'FATX') {
    $nom = "$fs, blocs de $bloc"; $null = Chemin $vhd; $r = [G]::Retirable($brut)
    if ($fs -eq 'FATX') { $e = [D]::Formater("\??\$V", 'FATX') } else { $u = if ($fs -eq 'FAT32') { '/A:512' } else { '/A:4096' }; $null = 'Y' | & format.com $V "/FS:$fs" $u /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }
    Dire "===== $nom, disque $r"; if ($e -or (Format) -ne $fs -or $r -notlike 'retirable 1*') { Test "$nom, pret" $false "erreur $e, $(Format), $r"; continue }
    Start-Sleep 3; [G]::Commencer("$V\grandit.bin", $bloc, 20); $t = [Diagnostics.Stopwatch]::StartNew(); $p = @()
    foreach ($a in 500, 1300, 2600, 4200) { $d = $a - $t.ElapsedMilliseconds; if ($d -gt 0) { Start-Sleep -Milliseconds $d }; $q = $t.ElapsedMilliseconds; $n, $ms = [G]::Photo($brut, "$W\photo$($p.Count).img", $taille); $p += , @($n, "photo a $q ms, lue en $ms ms") }
    Start-Sleep -Milliseconds 700; Disque detach $vhd; Start-Sleep 1; [G]::Arreter(); $n = [G]::Fini; Start-Sleep 1; Brancher; $parti[$fs] = Manque "debranche, ecriture arretee par l'erreur $([G]::Erreur)" $n
    $m = @(for ($k = 0; $k -lt $p.Count; $k++) { Disque detach $vhd; [G]::Poser($vhd, "$W\photo$k.img"); Brancher; Manque $p[$k][1] $p[$k][0]; if ($fs -eq 'FATX') { $null = Verifier "$nom, photo $k" } }); $pire[$fs] = ($m | Measure-Object -Maximum).Maximum
    Dire "$nom : au pire $($pire[$fs]) octets d'ecritures finies manquent sur les photos, $($parti[$fs]) apres le debranchement"
}
    if ($pire.Count -eq 4) { foreach ($x in @('photo', $pire), @('debranche', $parti)) { $autres = @('NTFS', 'FAT32', 'exFAT' | ForEach-Object { $x[1][$_] }); $plus = ($autres | Measure-Object -Maximum).Maximum; Test "blocs de $bloc, $($x[0]), FATX ne perd pas plus que les trois autres" ($x[1].FATX -le $plus) "FATX $($x[1].FATX) ; NTFS, FAT32, exFAT : $($autres -join ', ')" } } else { Test "blocs de $bloc, quatre mesures" $false "$($pire.Keys)" }
}
Disque detach $vhd; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
