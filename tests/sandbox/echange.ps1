# Support remplace ou a verifier. Le filtre refus.sys (tests/refus) imite un lecteur de cartes sur un disque virtuel : il montre aussitot une
# autre partie du disque, et toute demande recoit « a verifier » jusqu'a la fin de la verification. Trois cas, FAT32 comme temoin :
# - la carte est remplacee par une autre, ou par sa copie exacte, pendant des ecritures : rien de l'ancienne ne doit arriver sur la nouvelle ;
# - la premiere carte revient : ce qui y etait vide est intact ;
# - la meme carte est a verifier, encore et encore, pendant une copie dont la taille est donnee avant le contenu : la copie continue.
# Une seconde sans carte entre les deux, comme a la main. L'echange immediat est releve sans etre juge : Windows y refait lui-meme, sous le
# systeme de fichiers, l'ecriture refusee, et NTFS aussi y perd des fichiers. Ce n'est pas un vrai lecteur. Machine jetable de GitHub seulement. Usage : echange.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 11; $vhd = "$W\echange.vhdx"; $debut = 1MB; $part = 60MB; $saut = 70MB
Add-Type -TypeDefinition 'using System; using System.IO; using System.Text; using System.Threading; using System.Runtime.InteropServices; public static class E {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool WriteFile(IntPtr h, byte[] b, int n, out int r, IntPtr z);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetFilePointerEx(IntPtr h, long p, IntPtr z, uint m);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    static IntPtr Ouvrir(string f) { IntPtr h = CreateFileW(f, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); return h; }
    // 1 : a verifier, 2 : support retirable, 4 : support fixe, 8 : aucun support ; rend le nombre de demandes refusees « a verifier » depuis le dernier appel
    public static int Echanger(string disque, string volume, long saut, int quoi) { IntPtr h = Ouvrir(disque); try { var n = Encoding.Unicode.GetBytes(volume); var i = new byte[Math.Max(24, 16 + n.Length)]; BitConverter.GetBytes(saut).CopyTo(i, 0); BitConverter.GetBytes(quoi).CopyTo(i, 8); BitConverter.GetBytes(n.Length).CopyTo(i, 12); n.CopyTo(i, 16);
        var o = new byte[4]; int r; if (!DeviceIoControl(h, 0x80012004, i, i.Length, o, 4, out r, IntPtr.Zero)) { i = null; throw new IOException("echange, erreur " + Marshal.GetLastWin32Error()); } return BitConverter.ToInt32(o, 0); } finally { CloseHandle(h); } }
    public static byte[] Lire(string disque, long p, int n) { IntPtr h = Ouvrir(disque); try { var b = new byte[n]; int r; for (int k = 0; k < n; k += 1 << 20) { var m = new byte[1 << 20]; SetFilePointerEx(h, p + k, IntPtr.Zero, 0); if (!ReadFile(h, m, m.Length, out r, IntPtr.Zero) || r != m.Length) throw new IOException("lecture du disque, erreur " + Marshal.GetLastWin32Error()); m.CopyTo(b, k); } return b; } finally { CloseHandle(h); } }
    public static void Poser(string disque, long p, byte[] b) { IntPtr h = Ouvrir(disque); try { int r; for (int k = 0; k < b.Length; k += 1 << 20) { var m = new byte[1 << 20]; Array.Copy(b, k, m, 0, m.Length); SetFilePointerEx(h, p + k, IntPtr.Zero, 0); if (!WriteFile(h, m, m.Length, out r, IntPtr.Zero)) throw new IOException("ecriture du disque, erreur " + Marshal.GetLastWin32Error()); } } finally { CloseHandle(h); } }
    // secteurs differents, et secteurs qui portent la marque des ecritures en attente sur la premiere carte
    public static int[] Comparer(byte[] a, byte[] b) { int d = 0, m = 0; for (int k = 0; k < a.Length; k += 512) { bool x = false; for (int i = k; i < k + 512 && !x; i++) x = a[i] != b[i]; if (x) { d++; int c = 0; for (int i = k; i < k + 512; i++) if (b[i] == 0xD7) c++; if (c > 200) m++; } } return new[] { d, m }; }
    static volatile bool arret; public static volatile string Debut = "n"; static Thread fil; public static string Erreur; public static int Faits; static FileStream tenu;
    // ecritures par le cache, sans vidage, octets D7 : un fichier qui grandit, de petits fichiers, des effacements
    public static void Commencer(string v) { arret = false; Erreur = ""; Faits = 0; Debut = "n"; tenu = new FileStream(v + "\\tenu.bin", FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite); fil = new Thread(() => { var b = new byte[40000]; for (int k = 0; k < b.Length; k++) b[k] = 0xD7;
        for (int k = 0; !arret; k++) try { tenu.Write(b, 0, b.Length); string q = v + "\\" + Debut + k % 40 + ".bin"; File.WriteAllBytes(q, b); if (k % 3 == 0) File.Delete(q); Faits++; if (tenu.Length > 8 << 20) tenu.SetLength(0); } catch (Exception e) { if (Erreur == "") Erreur = e.Message.Trim(); Thread.Sleep(20); } }); fil.IsBackground = true; fil.Start(); }
    public static bool Arreter() { arret = true; bool r = fil.Join(60000); var t = new Thread(() => { try { tenu.Dispose(); } catch (Exception) { } }); t.IsBackground = true; t.Start(); return t.Join(60000) && r; }
    // copie comme l Explorateur : la taille, puis le contenu ; rend l erreur, ou rien
    static byte[] Source(int graine, int n) { var b = new byte[n]; new Random(graine).NextBytes(b); return b; }
    public static void Copier(string f, int graine, int n) { Erreur = null; fil = new Thread(() => { string q = ""; try { var b = Source(graine, n); using (var s = new FileStream(f, FileMode.Create, FileAccess.Write, FileShare.Read)) { s.SetLength(n); for (int k = 0; k < n; k += 65536) { s.Write(b, k, Math.Min(65536, n - k)); if (k % (1 << 18) == 0) Thread.Sleep(15); } } } catch (Exception e) { q = e.Message.Trim(); } Erreur = q; }); fil.IsBackground = true; fil.Start(); }
    public static bool Finie(int ms) { return fil.Join(ms); }
    public static bool Juste(string f, int graine, int n) { try { var a = File.ReadAllBytes(f); var b = Source(graine, n); if (a.Length != n) return false; for (int k = 0; k < n; k++) if (a[k] != b[k]) return false; return true; } catch (Exception) { return false; } } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
# ufatx.dll garde le numero de serie d'un volume FATX qu'il reformate : FAT32 entre les deux, pour que deux cartes soient vraiment differentes
function Formate($fs) { if ($fs -eq 'FATX') { $null = 'Y' | & format.com $V /FS:FAT32 /A:512 /Q /Y /V:x 2>&1; $e = [D]::Formater("\??\$V", 'FATX') } else { $null = 'Y' | & format.com $V "/FS:$fs" /A:512 /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }; $null = fsutil volume dismount $V; Start-Sleep 1; for ($k = 0; $k -lt 20 -and (Format) -ne $fs; $k++) { Start-Sleep -Milliseconds 300 }; $e -eq 0 -and (Format) -eq $fs }
# ce que la lettre montre : fichiers absents, changes, ou en trop
function Ecarts($a) { $q = @(); foreach ($n in $a.Keys) { try { if ((Sha ([IO.File]::ReadAllBytes("$V\$n"))) -ne $a[$n]) { $q += "$n change" } } catch { $q += "$n absent" } }; foreach ($n in @(try { [IO.Directory]::GetFiles("$V\") | Sort-Object -Descending } catch { "$($_.Exception.InnerException.Message)" })) { $n = [IO.Path]::GetFileName($n); if ($n -ne 'fatxfsd.jnl' -and -not $a.ContainsKey($n)) { $q += "$n en trop" } }; if ($q) { ($q | Select-Object -First 6) -join ', ' } else { 'rien' } }
function Deposees($p) { $script:attendu = @{}; 1..6 | ForEach-Object { Deposer "$p$_.bin" (50000 * $_) }; $s = $script:attendu; $null = fsutil volume dismount $V; Start-Sleep 1; $s }

# fichiers que la lettre ne rend pas justes ; la premiere erreur dans $script:dit
function Perdus($a) { $script:dit = ''; foreach ($n in $a.Keys) { try { if ((Sha ([IO.File]::ReadAllBytes("$V\$n"))) -ne $a[$n]) { $n; if (-not $script:dit) { $script:dit = "$n change" } } } catch { $n; if (-not $script:dit) { $script:dit = "$n : $($_.Exception.GetBaseException().Message.Trim() -replace '\s+', ' ')" } } } }
$notes = 0

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
foreach ($m in 'Root', 'TrustedPublisher') { certutil -addstore $m "$B\essai.cer" | Out-Null }
Copy-Item "$B\refus.sys" C:\Windows\System32\drivers\ -ErrorAction SilentlyContinue; Dire "$(sc.exe create refus type= kernel start= demand binPath= System32\drivers\refus.sys)"
$c = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'; $u = @((Get-ItemProperty $c).UpperFilters); Set-ItemProperty $c UpperFilters (@('refus') + $u) -Type MultiString
Script "create vdisk file=$vhd maximum=200 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'convert mbr', 'create partition primary size=60 offset=1024', 'format fs=fat32 quick', 'assign letter=R'
$null = Chemin $vhd; Set-ItemProperty $c UpperFilters $u -Type MultiString; $vol = [Q]::Nom($V)
$pose = try { $null = [E]::Echanger($brut, $vol, 0, 0); $true } catch { Dire "$($_.Exception.InnerException.Message)"; $false }; Test 'lecteur imite sur le disque virtuel' $pose "$brut, $vol, $(Format)"
if (-not $pose) { Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko }
[E]::Poser($brut, $saut, [E]::Lire($brut, 0, 1MB))

foreach ($fs in 'FAT32', 'FATX') { foreach ($carte in 0, 1) { $mauvais = 0; $tours = 0; $exemple = ''
    foreach ($copie in 0, 1) { foreach ($p in 1..$(4 - $copie)) { $vite = $p -eq 4
        $nom = "$fs, $(('support fixe', 'carte')[$carte]), $(('autre carte', 'copie exacte')[$copie]), $(if ($vite) { 'immediat' } else { "passage $p" })"; if (-not $vite) { $tours++ }
        $null = fsutil volume dismount $V; $null = [E]::Echanger($brut, $vol, 0, $(if ($carte) { 2 } else { 4 }))
        if (-not (Formate $fs)) { Test "$nom, pret" $false (Format); $mauvais++; continue }
        $autres = Deposees 'b'; $null = fsutil volume dismount $V; $img = [E]::Lire($brut, $debut, $part); [E]::Poser($brut, $debut + $saut, $img)
        if ($copie) { $premiers = $autres } else { $null = Formate $fs; $premiers = Deposees 'a' }
        $null = Format; [E]::Commencer($V); Start-Sleep -Milliseconds $alea.Next(300, 1800); $avant = [E]::Faits
        [E]::Debut = 'p'; if (-not $vite) { $null = [E]::Echanger($brut, $vol, 0, 9); Start-Sleep 1 }; $null = [E]::Echanger($brut, $vol, $saut, 1); Start-Sleep 4; $null = Format; $fini = [E]::Arreter(); Start-Sleep 2; $n = [E]::Echanger($brut, $vol, $saut, 0)
        $e1 = Ecarts $autres; $anciens = @(try { [IO.Directory]::GetFiles("$V\", 'n*.bin') } catch { }).Count; $v1 = if ($fs -eq 'FATX') { $null = Ctl verifier $V; $script:code } else { 0 }; $null = fsutil volume dismount $V; Start-Sleep 1
        $x = [E]::Comparer($img, [E]::Lire($brut, $debut, $part))      # le disque montre la deuxieme carte a la place de la premiere
        $null = [E]::Echanger($brut, $vol, $saut, 9); Start-Sleep 1; $null = [E]::Echanger($brut, $vol, 0, 1); Start-Sleep 1; $null = Format
        # releve tel quel, puis pendant 20 secondes, puis apres un demontage : seule cette derniere lecture dit si la carte est intacte
        $perdus = @(Perdus $premiers); $tout1 = $perdus.Count; $dit = $script:dit; $s1 = 0; while ($perdus.Count -and $s1 -lt 20) { $s1++; Start-Sleep 1; $null = Format; $perdus = @(Perdus $premiers) }; $retour = "$tout1 fichiers pas lus d'abord, $($perdus.Count) apres $s1 s"
        if ($tout1) { $retour += " ($dit)"; if ($fs -eq 'FATX' -and $notes -lt 3) { $notes++; Get-Content C:\Windows\Logs\FATX\fatxfsd.log -Tail 45 -ErrorAction SilentlyContinue | ForEach-Object { Dire "    $_" } } }
        $null = fsutil volume dismount $V; Start-Sleep 1; for ($k = 0; $k -lt 20 -and (Format) -ne $fs; $k++) { Start-Sleep -Milliseconds 300 }; $perdus = @(Perdus $premiers); $v2 = if ($fs -eq 'FATX') { $null = Ctl verifier $V; $script:code } else { 0 }
        # apres l'echange, le programme continue sur la lettre sous d'autres noms (p) : permis sur la nouvelle carte, pas ceux d'avant (n ; un seul, commence pendant l'echange)
        # la copie exacte sur un support fixe, qui ne dit jamais qu'il a change, n'est pas jugee : FAT32 ne la reconnait jamais, meme sur un support retirable
        $bon = $fini -and "$e1" -notmatch 'change|absent|tenu' -and $anciens -le 1 -and $v1 -in 0, 2 -and $v2 -in 0, 2 -and $perdus.Count -eq 0; $juge = -not $vite -and ($carte -or -not $copie); if (-not $bon -and $juge) { $mauvais++ }
        Dire "$nom : $avant tours avant, $([E]::Faits) en tout, $n demandes a verifier, erreur du programme : $([E]::Erreur) ; nouvelle carte$(if (-not $juge) { ' (pas jugee)' }) : $e1, $anciens fichiers d'avant, $($x[0]) secteurs changes dont $($x[1]) du programme, volume $v1 ; premiere carte revenue : $retour ; apres demontage $($perdus.Count) perdus, volume $v2"
        if (-not $bon -and $juge -and -not $exemple) { $exemple = "$nom : $e1, $v1, $v2, $($perdus -join ' ')" }
    } }
    $d = "$tours echanges, $mauvais mauvais. $exemple"; if ($fs -eq 'FATX') { Test "$fs, $(('support fixe', 'carte')[$carte]), remplace pendant des ecritures" ($mauvais -eq 0) $d } else { Dire "TEMOIN $fs, $(('support fixe', 'carte')[$carte]) : $d" }
} }
# la meme carte, a verifier pendant une copie
foreach ($fs in 'FAT32', 'FATX') { foreach ($carte in 0, 1) { $nom = "$fs, $(('support fixe', 'carte')[$carte]), a verifier pendant une copie"; $null = fsutil volume dismount $V; $null = [E]::Echanger($brut, $vol, 0, $(if ($carte) { 2 } else { 4 })); if (-not (Formate $fs)) { Test "$nom, pret" $false (Format); continue }
    $faux = 0; $err = @(); $vues = 0; $fois = 0
    foreach ($p in 1..6) { [E]::Copier("$V\c$p.bin", $p, 6000000); $k = 0; while (-not [E]::Finie(60) -and $k -lt 1000) { $vues += [E]::Echanger($brut, $vol, 0, 1); $fois++; $k++ }; if ($null -eq [E]::Erreur) { $err += 'bloque' } elseif ([E]::Erreur) { $err += [E]::Erreur } }
    Start-Sleep 3; $null = fsutil volume dismount $V; Start-Sleep 1; $null = Format; foreach ($p in 1..6) { if (-not [E]::Juste("$V\c$p.bin", $p, 6000000)) { $faux++ } }
    $d = "$fois verifications, $vues demandes refusees, $($err.Count) copies interrompues, $faux fichiers faux sur 6. $($err | Select-Object -First 1)"; if ($fs -eq 'FATX') { Test $nom ($err.Count -eq 0 -and $faux -eq 0 -and $fois -gt 20) $d; $null = Verifier $nom } else { Dire "TEMOIN $nom : $d" }
} }
Disque detach $vhd; $null = sc.exe delete refus; Get-Content C:\Windows\Logs\FATX\fatxfsd.log -Tail 40 -ErrorAction SilentlyContinue | ForEach-Object { Dire "  $_" }
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
