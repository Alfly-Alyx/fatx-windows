# Jamais d'ancien contenu du disque dans un fichier apres une coupure : la place libre est remplie d'octets A5, puis des fichiers
# sont agrandis, raccourcis et rallonges par le cache. Entre deux appels, tous les secteurs du disque sont lus (photo), puis relus
# plus tard comme un disque rebranche. Un seul A5 dans un fichier, ou ce que le fichier avait avant un raccourcissement deja vide
# (FlushFileBuffers), est un echec. Disque interne : compare a FAT32, voir plus bas. La table et le dossier sont lus avant les donnees : la duree de la lecture ne peut pas en inventer.
# FAT32 sert de temoin : il montre que l'essai sait voir ces restes. Machine jetable de GitHub seulement. Usage : coupe.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $vhd = "$W\coupe.vhd"
Add-Type -TypeDefinition 'using System; using System.IO; using System.Threading; using System.Collections.Generic; using System.Runtime.InteropServices; public static class K {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    static IntPtr Ouvrir(string f, uint a) { IntPtr h = CreateFileW(f, a, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); return h; }
    public static string Retirable(string d, int oui) { IntPtr h = Ouvrir(d, 0xC0000000); try { var b = new byte[8]; int n; if (!DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero)) return "lire " + Marshal.GetLastWin32Error(); b[6] = (byte)oui; if (!DeviceIoControl(h, 0x2DCC18, b, 8, null, 0, out n, IntPtr.Zero)) return "changer " + Marshal.GetLastWin32Error(); DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero); return "retirable " + b[6]; } finally { CloseHandle(h); } }
    static byte[] Plein(int n, byte v) { var b = new byte[n]; for (int k = 0; k < n; k++) b[k] = v; return b; }
    // remplit toute la place libre, puis la rend
    public static long Occuper(string f) { long n = 0; var b = Plein(65536, 0xA5); using (var s = new FileStream(f, FileMode.Create, FileAccess.Write, FileShare.None, 1)) { try { for (;;) { s.Write(b, 0, b.Length); n += b.Length; } } catch (IOException) { } s.Flush(true); } File.Delete(f); return n; }
    // un fichier par etape : ce qu il avait avant d etre raccourci (E1), ce qu il recoit ensuite (11)
    public class Etat { public string nom; public long coupe; public bool vide; }
    static readonly object porte = new object(); static volatile bool arret; static Thread fil; static List<Etat> etats; static List<FileStream> ouverts; public static string Erreur = ""; public static int Tours;
    public static void Commencer(string v, int graine) { etats = new List<Etat>(); ouverts = new List<FileStream>(); arret = false; Erreur = ""; Tours = 0;
        fil = new Thread(() => { var alea = new Random(graine); try { var vieux = Plein(1 << 20, 0xE1); var neuf = Plein(65536, 0x11);
            for (int k = 0; !arret && k < 60; k++) { var e = new Etat { nom = "c" + k + ".bin", coupe = long.MaxValue }; int long1 = alea.Next(1, 300000), court = alea.Next(3) == 0 ? 0 : alea.Next(long1), long2 = court + alea.Next(1, 300000); FileStream s = null;
                lock (porte) { s = new FileStream(v + "\\" + e.nom, FileMode.Create, FileAccess.ReadWrite, FileShare.Read, 1); ouverts.Add(s); etats.Add(e); }
                if (k % 3 == 2) { for (int j = 0; j < 20 && !arret; j++) { lock (porte) s.Write(neuf, 0, alea.Next(1, 20000)); Thread.Sleep(alea.Next(15)); } }
                else { lock (porte) s.Write(vieux, 0, long1); Thread.Sleep(alea.Next(4) == 0 ? alea.Next(1500) : alea.Next(40)); bool vider = alea.Next(2) == 0;
                    lock (porte) { s.SetLength(court); if (vider) { s.Flush(true); e.coupe = court; } } if (alea.Next(2) == 0) Thread.Sleep(alea.Next(20)); lock (porte) s.SetLength(long2); Thread.Sleep(alea.Next(20));
                    if (alea.Next(2) == 0) lock (porte) { s.Position = court + alea.Next(long2 - court); s.Write(neuf, 0, alea.Next(1, 30000)); } }
                if (alea.Next(3) == 0) lock (porte) s.Dispose(); Tours++; } } catch (Exception x) { Erreur = x.Message; } }); fil.IsBackground = true; fil.Start(); }
    public static bool Arreter() { arret = true; if (!fil.Join(60000)) return false; foreach (var s in ouverts) try { s.Dispose(); } catch { } return true; }
    // rend les limites connues au debut de la photo, et le nombre d octets A5 du disque
    public static Etat[] Photo(string disque, string f, long taille, out long a5) { IntPtr h = Ouvrir(disque, 0x80000000); var t = new byte[taille]; var b = new byte[1 << 20]; var l = new List<Etat>(); a5 = 0;
        try { lock (porte) { foreach (var e in etats) l.Add(new Etat { nom = e.nom, coupe = e.coupe }); int r; for (long k = 0; k < taille; k += r) { if (!ReadFile(h, b, (int)Math.Min(b.Length, taille - k), out r, IntPtr.Zero) || r == 0) throw new IOException("lecture " + Marshal.GetLastWin32Error()); Array.Copy(b, 0, t, k, r); } } } finally { CloseHandle(h); }
        foreach (byte o in t) if (o == 0xA5) a5++; File.WriteAllBytes(f, t); return l.ToArray(); }
    public static void Poser(string vhd, string f) { var b = File.ReadAllBytes(f); using (var s = new FileStream(vhd, FileMode.Open, FileAccess.Write)) s.Write(b, 0, b.Length); }
    // restes trouves : octets du disque, octets d avant un raccourcissement deja vide
    public static long Avant;
    public static string Restes(string v, Etat[] l, out int fichiers, out long octets) { string q = ""; fichiers = 0; octets = 0; int dits = 0; foreach (var e in l) { string f = v + "\\" + e.nom; if (!File.Exists(f)) continue; fichiers++; var b = File.ReadAllBytes(f); octets += b.Length; int a = 0, c = 0, d = -1;
            for (int k = 0; k < b.Length; k++) { bool x = b[k] == 0xA5, y = b[k] == 0xE1 && k >= e.coupe; if (x) a++; if (y) c++; if ((x || y) && d < 0) d = k; } Avant += c; if (d >= 0 && dits++ < 4) q += e.nom + ", longueur " + b.Length + ", coupe " + e.coupe + " : " + a + " octets du disque, " + c + " d avant, des " + d + " ; "; } return q; } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Brancher { Disque attach $vhd; for ($n = 0; $n -lt 20 -and -not (Test-Path "$V\"); $n++) { Start-Sleep -Milliseconds 300 }; if (-not (Test-Path "$V\")) { Script "select disk $((Get-DiskImage -ImagePath $vhd).Number)", 'select partition 1', 'assign letter=R'; Start-Sleep 1 } }

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=70 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'; $taille = (Get-Item $vhd).Length - 512
foreach ($cas in @('FAT32', 0, 7), @('FAT32', 1, 1), @('FATX', 0, 7), @('FATX', 1, 7)) {
    $fs, $retrait, $passages = $cas; $regle = ('interne', 'suppression rapide')[$retrait]; $photos = 0; $avec = 0; $vus = 0; $lus = 0; $exemple = ''; [K]::Avant = 0
    for ($p = 1; $p -le $passages; $p++) {
        $nom = "$fs, $regle, passage $p"; $null = Chemin $vhd; $r = [K]::Retirable($brut, $retrait)
        if ($fs -eq 'FATX') { $e = [D]::Formater("\??\$V", 'FATX') } else { $null = 'Y' | & format.com $V "/FS:$fs" /A:512 /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }
        if ($e -or (Format) -ne $fs -or $r -ne "retirable $retrait") { Test "$nom, pret" $false "erreur $e, $(Format), $r"; continue }
        $a5 = [K]::Occuper("$V\plein.bin"); Start-Sleep 2; [K]::Commencer($V, 100 * $retrait + $p); $l = @()
        for ($k = 0; $k -lt 6; $k++) { Start-Sleep -Milliseconds $alea.Next(200, 900); $reste = 0L; $etats = [K]::Photo($brut, "$W\photo$k.img", $taille, [ref]$reste); $l += , @($etats, $reste) }
        if (-not [K]::Arreter() -or [K]::Erreur) { Test "$nom, ecritures" $false ([K]::Erreur) }
        if ($p -eq 1) { Test "$nom, la place libre garde les octets A5" ($l[0][1] -gt 30MB) "$a5 ecrits, $($l[0][1]) encore sur le disque a la premiere photo" }
        for ($k = 0; $k -lt $l.Count; $k++) { Disque detach $vhd; [K]::Poser($vhd, "$W\photo$k.img"); Brancher; $photos++
            if ((Format) -ne $fs) { Test "$nom, photo $k, montee" $false (Format); continue }
            $n = 0; $o = 0L; $q = [K]::Restes($V, $l[$k][0], [ref]$n, [ref]$o); $vus += $n; $lus += $o; if ($q) { $avec++; if (-not $exemple) { $exemple = "$nom, photo $k : $q" } }
            if ($fs -eq 'FATX') { $null = Verifier "$nom, photo $k" } }
        Dire "$nom : $([K]::Tours) fichiers ecrits, $avec photos sur $photos avec des restes"
    }
    $d = "$photos photos, $vus fichiers relus, $lus octets, $avec photos avec des restes, $([K]::Avant) octets d avant un raccourcissement vide. $exemple"
    # interne : Windows ecrit les donnees apres la table et le dossier, comme pour FAT32. Un fichier tout neuf ou rallonge peut montrer ce que la place libre contenait, donc aussi ce
    # qu'un fichier vient de rendre (limite du README) : FATX ne doit pas en montrer plus souvent que FAT32, sur autant de passages. Suppression rapide : jamais
    $part = $avec / [Math]::Max(1, $photos); if ($fs -ne 'FATX') { if (-not $retrait) { $temoin = $part }; Dire "TEMOIN $fs, ${regle} : $d" } elseif ($retrait) { Test "$fs, ${regle} : jamais d'ancien contenu" ($avec -eq 0 -and $vus -gt 200) $d } else { Test "$fs, ${regle} : pas plus d'ancien contenu que FAT32" ($part -le $temoin + 0.2 -and $vus -gt 200) $d }
}
Disque detach $vhd; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
