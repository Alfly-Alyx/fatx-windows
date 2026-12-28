# Volume FATX dans un volume VeraCrypt deverrouille : montage, lecture, ecriture, reparation, optimisation, demontage,
# disque debranche. Meme mesures sur un volume NTFS chiffre, qui sert de reference. Machine jetable de GitHub seulement.
# VeraCrypt vient de sa page officielle de telechargement ; il n'est ni dans ce depot, ni dans l'installateur.
# Usage : chiffre.ps1 fatx-for-windows-setup.exe [arrachage] ; arrachage : seulement les disques debranches, compares a NTFS
param($Fatx, $Partie)
. "$PSScriptRoot\fenetres.ps1"
$version = '1.26.31'; $msi = "$W\VeraCrypt_Setup_x64_$version.msi"; $somme = '6B0DBCC1D6910EC9F045689DD29172B4AE825B5FDCDAE1A2D5F1E5B692782265'
$url = "https://sourceforge.net/projects/veracrypt/files/VeraCrypt%20$version/Windows/VeraCrypt_Setup_x64_$version.msi/download"
$V = 'V:'; $vc = "$env:ProgramFiles\VeraCrypt"; $passe = [guid]::NewGuid().ToString('N'); $alea = New-Object Random 11
Add-Type -TypeDefinition 'using System; using System.IO; using System.Runtime.InteropServices; public static class D {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool WriteFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetFilePointerEx(IntPtr h, long p, IntPtr z, uint m);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct Demande { public int taille, options; public string volume, systeme, nom; public int bloc; public IntPtr avance, contexte; }
    [DllImport("ufatx.dll")] static extern uint FormatVolume(ref Demande d);
    public static uint Formater(string v, string s) { var d = new Demande { options = 1, volume = v, systeme = s, nom = "" }; d.taille = Marshal.SizeOf(d); return FormatVolume(ref d); }
    static IntPtr Ouvrir(string f, uint a) { IntPtr h = CreateFileW(f, a, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); return h; }
    static byte[] Demander(IntPtr h, uint c, byte[] i, int l, out int e) { var o = new byte[l]; int n; e = DeviceIoControl(h, c, i, i == null ? 0 : i.Length, o, l, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); return o; }
    // ce que le volume dit de son disque : cout des deplacements, TRIM, place sur le disque, numero du disque
    public static string Type(string v) {
        IntPtr h = Ouvrir(@"\\.\" + v, 0); int e; string t = ""; foreach (int p in new[] { 7, 8 }) { byte[] o = Demander(h, 0x2D1400, new byte[] { (byte)p, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, 12, out e); t += (p == 7 ? "deplacement " : ", TRIM ") + (e == 0 ? "" + o[8] : "erreur " + e); }
        byte[] x = Demander(h, 0x560000, null, 32, out e); t += ", etendue " + (e == 0 ? "disque " + BitConverter.ToInt32(x, 8) : "erreur " + e); x = Demander(h, 0x2D1080, null, 12, out e); t += ", numero " + (e == 0 ? "" + BitConverter.ToInt32(x, 4) : "erreur " + e); CloseHandle(h); return t; }
    public static int Configurer() { IntPtr h = Ouvrir(@"\\.\VeraCrypt", 0xC0000000); int e; Demander(h, 0x222000 + 37 * 4, null, 0, out e); CloseHandle(h); return e; }
    public static byte[] Lire(string f, long p, int n) { IntPtr h = Ouvrir(f, 0x80000000); var b = new byte[n]; int r; SetFilePointerEx(h, p, IntPtr.Zero, 0); bool ok = ReadFile(h, b, n, out r, IntPtr.Zero); int e = Marshal.GetLastWin32Error(); CloseHandle(h); if (!ok || r != n) throw new IOException("lecture " + e); return b; }
    static void Ecrire(IntPtr h, long p, byte[] b, int n) { int r; SetFilePointerEx(h, p, IntPtr.Zero, 0); if (!WriteFile(h, b, n, out r, IntPtr.Zero)) throw new IOException("ecriture " + Marshal.GetLastWin32Error()); }
    // dans un volume monte : verrouiller, ecrire, demonter
    public static void Modifier(string v, long p, byte[] b) { IntPtr h = Ouvrir(@"\\.\" + v, 0xC0000000); int e; Demander(h, 0x90018, null, 0, out e); if (e != 0) throw new IOException("verrou " + e); Ecrire(h, p, b, b.Length); Demander(h, 0x90020, null, 0, out e); CloseHandle(h); }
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
function Monter($source) { $c = Lancer "$vc\VeraCrypt.exe" "/v $source /l V /p $passe /hash sha512 /q /s"; for ($k = 0; $k -lt 40 -and [Q]::Nom($V) -notlike '*VeraCrypt*'; $k++) { Start-Sleep -Milliseconds 250 }; $c }
function Demonter($force = '') { Lancer "$vc\VeraCrypt.exe" "/u V $force /q /s" }
function Format { try { (New-Object IO.DriveInfo $V).DriveFormat } catch { "$($_.Exception.InnerException.Message)" } }
function Regler($options) { Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\veracrypt VeraCryptConfig $options -Type DWord; $e = [D]::Configurer(); if ($e) { Dire "reglage de VeraCrypt : erreur $e" } }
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
# ce que fait l'optimiseur de Windows d'un volume NTFS au meme endroit
function Reference($nom, $V = $V) {
    $o = cmd /c "format $V /FS:NTFS /Q /Y /V:ref 2>&1"; Dire "$nom, NTFS : $(Format), $([D]::Type($V))"; $script:attendu = @{}; Morceler
    foreach ($a in '/A', '/O', '/L') { $o = (defrag $V $a 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) -join ' | '; Dire "$nom, NTFS, defrag $a, code $LASTEXITCODE : $o" }
    $t = Get-Date; try { $o = Optimize-Volume -DriveLetter $V[0] -Verbose -ErrorAction Stop 4>&1 } catch { $o = $_ }; Dire "$nom, NTFS, Optimize-Volume : $($o -join ' | ')"
}
function Formater($nom, $systeme) { $e = [D]::Formater("\??\$V", $systeme); Test "$nom, formatage $systeme" ($e -eq 0 -and (Format) -eq 'FATX') "erreur $e, $(Format), $([Q]::Nom($V)), $([D]::Type($V))"; $script:attendu = @{} }
function Optimiser($nom) {
    Dire "$nom : $([D]::Type($V))"; Morceler; Dire "$nom, analyser : $(Ctl analyser $V)"; Dire "$nom, optimiser : $(Ctl optimiser $V)"; Comparer "$nom, optimiser"
    Morceler; Dire "$nom, entretien : $(Ctl entretien)"; Dire "$nom, apres entretien : $(Ctl analyser $V)"; $o = Ctl defragmenter $V; Test "$nom, defragmenter" ($script:code -eq 0) $o; Dire "$nom, apres defragmenter : $(Ctl analyser $V)"
    Dire "$nom, trim : $(Ctl trim $V)"; Comparer "$nom, optimisation"; Verifier "$nom, optimisation"
}
# deux optimisations a la fois : la seconde est refusee, la premiere finit. $verrou : nom commun aux drivers et a VolFormat
function Deux($nom, $verrou) {
    Morceler; $p = [D]::Retenir("$f\fatxctl.exe", "defragmenter $V", "Global\VolFormatOptimize-$verrou"); Test "$nom, verrou $verrou" ([bool]$p) "$([D]::Type($V))"; if (-not $p) { return }
    foreach ($a in 'defragmenter', 'trim') { $o = Ctl $a $V; Test "$nom, $a refuse pendant une optimisation" ($script:code -eq 4) $o }
    $null = [D]::NtResumeProcess($p.Handle); $n = $p.WaitForExit(120000); Test "$nom, premiere optimisation finie" ($n -and $p.ExitCode -eq 0) "code $($p.ExitCode)"; $o = Ctl defragmenter $V; Test "$nom, verrou rendu" ($script:code -eq 0) $o; Comparer "$nom, deux optimisations"; Verifier "$nom, deux optimisations"
}
# Disque debranche pendant l'usage : ce que chaque appel repond, et ce qui est sur le disque ensuite. Quatre fichiers ont deja
# 200 000 octets sur le disque, chacun recoit 100 000 octets de plus : sale (ecrit avant le retrait, vide apres), direct (ecrit
# apres, en ecriture directe), vide (ecrit et vide apres), simple (ecrit apres, jamais vide).
function Arracher($nom, $L, $vhd, $attente, $coffre) {
    $h = @{}; $o = @{}; $rep = [ordered]@{}; foreach ($n in 'sale', 'direct', 'vide', 'simple') { $o[$n] = Octets 300000; $h[$n] = [D]::Creer("$L\$n.bin", $n -eq 'direct'); $e = [D]::Ajouter($h[$n], $o[$n][0..199999]); $e += [D]::Vider($h[$n]); if ($e) { Dire "  $n : erreur $e avant le retrait" } }
    Start-Sleep 3; $t = Get-Date; $e = [D]::Ajouter($h.sale, $o.sale[200000..299999]); if ($e) { Dire "  sale : erreur $e" }
    Dire "$nom : retrait"; Disque detach $vhd; Start-Sleep $attente
    $rep.sale = [D]::Vider($h.sale); $rep['sale, second vidage'] = [D]::Vider($h.sale); $rep.direct = [D]::Ajouter($h.direct, $o.direct[200000..299999]); $rep['vide, ecriture'] = [D]::Ajouter($h.vide, $o.vide[200000..299999]); $rep.vide = [D]::Vider($h.vide); $rep.simple = [D]::Ajouter($h.simple, $o.simple[200000..299999])
    foreach ($n in $h.Keys) { $e = [D]::Fermer($h[$n]); if ($e) { $rep["$n, fermeture"] = $e } }; Start-Sleep 4
    Dire "$nom, codes d'erreur (0 = annonce reussi) : $(@($rep.Keys | ForEach-Object { "$_ $($rep[$_])" }) -join ', ')"
    $e = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $t } -ErrorAction SilentlyContinue | Where-Object { $_.ProviderName -match 'ntfs|fatx|popup|disk|volmgr|partmgr' } | Group-Object { "$($_.ProviderName) $($_.Id)" } | ForEach-Object { "$($_.Name) x$($_.Count)" }); Dire "  evenements : $($e -join ', ')"
    if ($coffre) { Dire "  demontage : code $(Demonter '/f')" }; Disque attach $vhd; Start-Sleep 3; if ($coffre) { Dire "  de nouveau : code $(Monter (Chemin $vhd)), $(Format)" }
    $perdu = @(); $d = foreach ($n in 'sale', 'direct', 'vide', 'simple') { try { $lu = [IO.File]::ReadAllBytes("$L\$n.bin") } catch { "$n illisible"; if ($n -ne 'simple') { $perdu += $n }; continue }; $k = 0; while ($k -lt $lu.Length -and $k -lt 300000 -and $lu[$k] -eq $o[$n][$k]) { $k += 1000 }; "$n $($lu.Length) octets, justes jusqu'a $k"; if ($k -lt 200000 -or ($n -ne 'simple' -and $rep[$n] -eq 0 -and $k -lt 300000)) { $perdu += $n } }
    Dire "  sur le disque : $($d -join ' ; ')"; Dire "  PERDU APRES UN SUCCES ANNONCE, $nom : $(if ($perdu) { $perdu -join ', ' } else { 'rien' })"; $script:perdus[$nom] = $perdu -join ', '
    if ($nom -like '*FATX*') { Get-Content C:\Windows\Logs\FATX\fatxfsd.log -Tail 4000 -ErrorAction SilentlyContinue | Where-Object { $_ -match 'refus|erreur|perdu|echec|: [89c]0{3}[0-9a-f]{4}' } | Select-Object -Last 14 | ForEach-Object { Dire "    $_" }; $e = Ctl verifier $L; Test "$nom, apres le retrait, volume valide" ($script:code -in 0, 2) $e }
}
function Arrachages {
    $script:perdus = [ordered]@{}; $d = "$W\arrache.vhd"; "create vdisk file=$d maximum=200 type=fixed", "select vdisk file=$d", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
    foreach ($s in 'NTFS', 'FATX') { if ($s -eq 'FATX') { Dire "formatage FATX : $([D]::Formater('\??\R:', 'FATX')), $((New-Object IO.DriveInfo 'R:').DriveFormat)" }; foreach ($a in 0, 8) { Arracher "sans chiffrement, $s, attente $a s" 'R:' $d $a $false } }; Disque detach $d
    $d = "$W\p.vhd"; Disque attach $d; Start-Sleep 3; Test 'arrachage, deverrouille' ((Monter (Chemin $d)) -eq 0) "$([Q]::Nom($V)), $(Format)"
    foreach ($s in 'FATX', 'NTFS') {
        if ($s -eq 'FATX') { Formater 'arrachage' 'FATX' } else { $null = cmd /c "format $V /FS:NTFS /Q /Y /V:ref 2>&1"; Dire "  $(Format)" }
        foreach ($r in 0, 0x2000) { Regler $r; foreach ($a in 0, 8) { Arracher ('VeraCrypt, {0}, reglages {1:x}, attente {2} s' -f $s, $r, $a) $V $d $a $true } }; Regler 0
    }
    $null = Demonter; Disque detach $d; Dire '===== resume, perdu apres un succes annonce'; foreach ($k in $perdus.Keys) { Dire "  $k : $(if ($perdus[$k]) { $perdus[$k] } else { 'rien' })" }
}
function Usage($nom, $source, $vhd) {
    1..150 | ForEach-Object { Deposer "f$_.bin" $alea.Next(60000) }; New-Item -ItemType Directory "$V\dossier" | Out-Null; Deposer 'dossier\grand.bin' 20000000
    Test "$nom, demontage" ((Demonter) -eq 0 -and [Q]::Nom($V) -eq '') "$([Q]::Nom($V))"; Test "$nom, deverrouille de nouveau" ((Monter $source) -eq 0) (Format); Comparer "$nom, apres demontage"
    Dire "== $nom, demontage avec un fichier ouvert"
    $s = [IO.File]::Open("$V\ouvert.bin", 'Create'); $o = Octets 300000; $s.Write($o, 0, 200000); $s.Flush($true); $c = Demonter; Test "$nom, demontage refuse" ([Q]::Nom($V) -ne '') "code $c"
    $s.Write($o, 200000, 100000); $s.Flush($true); $l = New-Object byte[] 300000; $s.Position = 0; $n = $s.Read($l, 0, 300000); Test "$nom, fichier encore utilisable" ($n -eq 300000 -and (Sha $l) -eq (Sha $o)) "$n octets"; $s.Position = 300000; Comparer "$nom, encore utilisable"
    $s.Write($o, 0, 100000); $c = Demonter '/f'; Test "$nom, demontage force" ([Q]::Nom($V) -eq '') "code $c"; try { $s.Write($o, 0, 100000); $s.Flush($true); $e = 'ecrit' } catch { $e = "$($_.Exception.InnerException.Message)" }; Dire "  ecriture ensuite : $e"; try { $s.Dispose() } catch { }
    $null = Monter $source; Verifier "$nom, apres demontage force"; Comparer "$nom, apres demontage force"
    if ($vhd) {
        Dire "== $nom, disque debranche pendant l'usage"; $s = [IO.File]::Open("$V\ouvert.bin", 'Create'); $s.Write($o, 0, 300000); $s.Flush($true); $s.Write($o, 0, 100000)
        Disque detach $vhd; Start-Sleep 2; Dire "  disque attache : $((Get-DiskImage -ImagePath $vhd).Attached), $brut : $(try { $null = [D]::Lire($brut, 0, 512); 'lisible' } catch { "$_" })"; try { $e = @(Get-ChildItem "$V\" -ErrorAction Stop).Count } catch { $e = "$_" }; Dire "  lecture ensuite : $e"; try { $s.Flush($true); $e = 'ecrit' } catch { $e = "$($_.Exception.InnerException.Message)" }; Dire "  ecriture ensuite : $e"; try { $s.Dispose() } catch { }
        $c = Demonter '/f'; Test "$nom, demonte apres le retrait" ([Q]::Nom($V) -eq '') "code $c"; Disque attach $vhd; Start-Sleep 3; $script:ou = Chemin $vhd; $null = Monter $script:ou; Test "$nom, rebranche" ((Format) -eq 'FATX') (Format); $d = try { $l = [IO.File]::ReadAllBytes("$V\ouvert.bin"); "$($l.Length) octets, debut $(if ($l.Length -ge 300000 -and (Sha $l[0..299999]) -eq (Sha $o)) { 'intact' } else { 'different' })" } catch { "$($_.Exception.InnerException.Message)" }; Dire "  fichier ouvert pendant le retrait : $d"; Verifier "$nom, apres retrait"; Comparer "$nom, apres retrait"
    }
}
function Abimer($nom) {
    Dire "== $nom, volume abime"; Deposer 'coupe.bin' 700000; $o = [D]::Lire("\\.\$V", 0, 1048576 * 4); $t = [Text.Encoding]::GetEncoding(28591).GetString($o); $p = $t.IndexOf('coupe.bin', [StringComparison]::Ordinal) - 2; $c = [BitConverter]::ToInt32($o, $p + 0x2C)
    $b = New-Object byte[] 512; $k = 4096 + 2 * $c; $d = $k - $k % 512; [Array]::Copy($o, $d, $b, 0, 512); $b[$k - $d] = 0; $b[$k - $d + 1] = 0; [D]::Modifier($V, $d, $b); Dire "  cluster $c, $(Format)"; $script:attendu.Remove('coupe.bin')
    $t = Get-Date; try { $null = [IO.File]::ReadAllBytes("$V\coupe.bin"); $o = 'lu' } catch { $o = "$($_.Exception.InnerException.Message)" }; Dire "  lecture : $o"; Start-Sleep 1
    $e = @(Evenements $t); $n = @($e | ForEach-Object { $_.Properties } | ForEach-Object { "$($_.Value)" }); Test "$nom, evenement 55" ($e.Count -eq 1 -and $n -ccontains [Q]::Nom($V)) "$($e.Count), $($n -join ' '), $([Q]::Nom($V))"
    Dire "$nom, entretien d'un volume abime : $(Ctl entretien)"
    Reparer $nom $V; Comparer "$nom, repare"; Verifier "$nom, repare"
}
function Chemin($vhd) { $n = (Get-DiskImage -ImagePath $vhd).Number; $script:brut = "\\.\PhysicalDrive$n"; "\Device\Harddisk$n\Partition1" }

Dire "$([Environment]::OSVersion.Version)"; Degager
curl.exe -sSL -o $msi $url; $h = (Get-FileHash $msi).Hash; $s = Get-AuthenticodeSignature $msi; Test "VeraCrypt $version, somme de controle" ($h -eq $somme) $h; Test "VeraCrypt $version, signature" ($s.Status -eq 'Valid' -and $s.SignerCertificate.Subject -like '*O=IDRIX SARL*') "$($s.Status), $($s.SignerCertificate.Subject)"
if ($ko) { exit $ko }
$c = Lancer msiexec "/i $msi /qn /norestart ACCEPTLICENSE=YES /l* $W\vc.txt"; Test 'installation de VeraCrypt' ($c -in 0, 3010) "code $c"; if ($c -notin 0, 3010) { Get-Content "$W\vc.txt" -Tail 40; exit 1 }
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Test 'installation de FATX for Windows' ((Start-Process $Fatx /S -PassThru -Wait).ExitCode -eq 0)
$taille = 160MB; $hc = "$W\conteneur.hc"; $c = Lancer "$vc\VeraCrypt Format.exe" "/create $hc /size $taille /password $passe /hash sha512 /encryption AES /filesystem None /silent"; Test 'conteneur cree' ($c -eq 0 -and (Get-Item $hc).Length -eq $taille) "code $c"
Get-Service veracrypt, fatxfsd, fatxvol | ForEach-Object { Dire "  $($_.Name) : $($_.Status)" }; Dire "  reglages de VeraCrypt : $((Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\veracrypt).VeraCryptConfig)"

# les memes octets forment un volume chiffre dans un fichier ou dans une partition
foreach ($n in 'vhd', 'vhdx') {
    $d = "$W\p.$n"; "create vdisk file=$d maximum=200 type=$(if ($n -eq 'vhd') { 'fixed' } else { 'expandable' })", "select vdisk file=$d", 'attach vdisk' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; $null = Chemin $d; [D]::Partition($brut, $hc); Disque detach $d
}

if ($Partie -eq 'arrachage') { Arrachages; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko }

Dire '===== disque NTFS ordinaire, pour comparer'
"create vdisk file=$W\ref.vhd maximum=200 type=fixed", "select vdisk file=$W\ref.vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; Reference 'ordinaire' 'R:'; Disque detach "$W\ref.vhd"

Dire '===== conteneur dans un fichier'
Test 'fichier, deverrouille' ((Monter $hc) -eq 0) "$([Q]::Nom($V)), $(Format)"
foreach ($r in 0, 0x290) { Regler $r; Reference ('fichier, reglages {0:x}' -f $r) }; Regler 0
Formater 'fichier' 'FATX'; Usage 'fichier' $hc; foreach ($r in 0, 0x290) { Regler $r; Optimiser ('fichier, reglages {0:x}' -f $r) }; Regler 0; Deux 'fichier' 'NoDisk'; Abimer 'fichier'
Formater 'fichier Xbox 360' 'XTAF'; Deposer 'a.bin' 100000; $null = Demonter; $null = Monter $hc; Comparer 'fichier Xbox 360'; $null = Demonter

foreach ($n in 'vhd', 'vhdx') {
    $d = "$W\p.$n"; Dire "===== partition chiffree entiere, $n"; $deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name }); Disque attach $d; Start-Sleep 3; $ou = Chemin $d; $avant = [D]::Empreinte($brut, 1MB, $taille)
    $l = @(Lettres); foreach ($x in $l) { Dire "  verrouille, $x : $(Test-Path "$x\") $([Q]::Nom($x))" }; Dire "  entretien : $(Ctl entretien)"; Start-Sleep 2
    Test "$n, verrouille : rien d'ecrit" ([D]::Empreinte($brut, 1MB, $taille) -eq $avant) $avant
    Test "$n, deverrouille" ((Monter $ou) -eq 0) "$([Q]::Nom($V)), $(Format)"
    foreach ($r in 0, 0x80, 0x200, 0x280) { Regler $r; Reference ('{0}, reglages {1:x}' -f $n, $r) }; Regler 0
    Formater $n 'FATX'; Usage $n $ou $d; $ou = $script:ou; $z = @{}; Dire "$n, partition avant TRIM : $([D]::Empreinte($brut, 1MB, $taille))"
    foreach ($r in 0, 0x80, 0x200, 0x280) { Regler $r; $q = '{0}, reglages {1:x}' -f $n, $r; Optimiser $q; $e = [D]::Empreinte($brut, 1MB, $taille); Dire "$q, partition : $e"; $z[$r] = [int]($e -replace '^.*, | Mo.*$') }
    if ($n -eq 'vhdx') { Test "$n, TRIM transmis au disque" ($z[0x80] -gt $z[0]) "$($z[0]) puis $($z[0x80]) Mo a zero" }; Regler 0
    if ($n -eq 'vhd') { Deux $n 'NoDisk'; Regler 0x200; Deux "$n, defragmentation permise" "Disk$($brut -replace '\D')"; Regler 0; Abimer $n }; $null = Demonter; Disque detach $d
}
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
