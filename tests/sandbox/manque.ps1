# La memoire est refusee au driver, au hasard et par rafales de 2,5 secondes (il attend une seconde environ avant de renoncer, 1,6 sur Server 2022), pendant que quatre fils
# creent, ecrivent, rallongent, raccourcissent, renomment, relisent et effacent des fichiers. Une erreur rendue au programme est
# permise. Sont des echecs : un contenu faux rendu sans erreur, un fichier vide avec succes puis faux ou absent du disque, une perte que
# Windows n'annonce pas, un volume abime, un programme fige, un ecran bleu. Ensuite, des demontages et montages avec les memes refus.
# Les refus viennent de tests/refusmem, lie au driver a la place de quelques fonctions de Windows : ceux de Driver Verifier, en reglage
# volatil, n'ont jamais ete comptes sur Server 2022. Ce driver d'essai reste charge : cet essai est seul sur sa machine.
# Machine jetable de GitHub seulement. Usage : manque.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $vhd = "$W\manque.vhd"; $attendu = @{}
Add-Type -TypeDefinition 'using System; using System.IO; using System.Threading; using System.Collections.Generic; using System.Runtime.InteropServices; public static class M {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static string Retirable(string d, int oui) { IntPtr h = CreateFileW(d, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) return "ouvrir " + Marshal.GetLastWin32Error(); try { var b = new byte[8]; int n; if (!DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero)) return "lire " + Marshal.GetLastWin32Error(); b[6] = (byte)oui; if (!DeviceIoControl(h, 0x2DCC18, b, 8, null, 0, out n, IntPtr.Zero)) return "changer " + Marshal.GetLastWin32Error(); DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out n, IntPtr.Zero); return "retirable " + b[6]; } finally { CloseHandle(h); } }
    // ce qu un fichier doit contenir. sur : vide avec succes ; sinon ferme sans vidage
    public class Fichier { public string nom; public byte[] tout; public bool sur; }
    static volatile bool arret; static List<Thread> fils; static List<Fichier>[] gardes; public static int Faits, Refus, Faux, Relus; public static string Exemple = "";
    static void Dit(string s) { Interlocked.Increment(ref Faux); lock (fils) if (Exemple.Length < 900) Exemple += s + " ; "; }
    static byte[] Octets(Random a, int n) { var b = new byte[n]; a.NextBytes(b); return b; }
    static bool Egal(byte[] a, byte[] b) { if (a.Length != b.Length) return false; for (int k = 0; k < a.Length; k++) if (a[k] != b[k]) return false; return true; }
    static string Ecart(byte[] a, byte[] b) { int k = 0, m = Math.Min(a.Length, b.Length); while (k < m && a[k] == b[k]) k++; return "longueur " + b.Length + " au lieu de " + a.Length + ", juste jusqu a " + k; }
    static byte[] Lire(string f, bool direct) { using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 4096, direct ? (FileOptions)0x20000000 : 0)) { int n = (int)s.Length, p = 0, r; var b = new byte[n + 8192]; while (p < n && (r = s.Read(b, p, direct ? 4096 : Math.Min(65536, n - p))) > 0) p += r; if (p < n) throw new IOException("fin avant " + n); Array.Resize(ref b, n); return b; } }
    static void Travail(string d, int fil, int graine) { var a = new Random(graine); var l = gardes[fil]; int nom = 0;
        while (!arret) { Fichier e = null; int quoi = l.Count < 8 ? 0 : a.Next(l.Count > 60 ? 9 : 8); if (quoi > 1) { e = l[a.Next(l.Count)]; } bool lecture = false;
            try {
                if (quoi <= 1) { e = new Fichier { nom = d + "\\f" + nom++ + ".bin" }; var b = Octets(a, a.Next(4) == 0 ? a.Next(400000) : a.Next(20000)); var o = a.Next(4) == 0 ? FileOptions.WriteThrough : FileOptions.None; bool sur = a.Next(3) != 0;
                    using (var s = new FileStream(e.nom, FileMode.Create, FileAccess.ReadWrite, FileShare.Read, 1, o)) { int p = 0; while (p < b.Length) { int n = Math.Min(b.Length - p, 1 + a.Next(70000)); s.Write(b, p, n); p += n; } if (sur) s.Flush(true); } e.tout = b; e.sur = sur; l.Add(e); }
                else if (quoi == 2) { var b = Octets(a, 1 + a.Next(50000)); var t = new byte[e.tout.Length + b.Length]; e.tout.CopyTo(t, 0); b.CopyTo(t, e.tout.Length); l.Remove(e); using (var s = new FileStream(e.nom, FileMode.Open, FileAccess.ReadWrite, FileShare.Read, 1)) { s.Seek(0, SeekOrigin.End); s.Write(b, 0, b.Length); s.Flush(true); } e.tout = t; e.sur = true; l.Add(e); }
                else if (quoi == 3) { int n = a.Next(e.tout.Length + 1), m = n + a.Next(60000); var t = new byte[m]; Array.Copy(e.tout, t, n); l.Remove(e); using (var s = new FileStream(e.nom, FileMode.Open, FileAccess.ReadWrite, FileShare.Read, 1)) { s.SetLength(n); s.SetLength(m); s.Flush(true); } e.tout = t; e.sur = true; l.Add(e); }
                else if (quoi == 4) { string n = d + "\\r" + nom++ + ".bin"; l.Remove(e); File.Move(e.nom, n); e.nom = n; l.Add(e); }
                else if (quoi == 8) { l.Remove(e); File.Delete(e.nom); }
                else { lecture = true; var b = Lire(e.nom, quoi == 5); Interlocked.Increment(ref Relus); if (!Egal(e.tout, b)) { Dit("relu faux sans erreur, " + Path.GetFileName(e.nom) + ", " + Ecart(e.tout, b) + (e.sur ? ", vide avant" : ", pas vide")); l.Remove(e); } }
                Interlocked.Increment(ref Faits);
            } catch (Exception x) { Interlocked.Increment(ref Refus); if (lecture && x is FileNotFoundException) { Dit("disparu, " + Path.GetFileName(e.nom) + (e.sur ? ", vide avant" : ", pas vide")); l.Remove(e); } } } }
    public static void Commencer(string v, int graine) { arret = false; Faits = Refus = Faux = Relus = 0; Exemple = ""; fils = new List<Thread>(); gardes = new List<Fichier>[4]; for (int k = 0; k < 4; k++) { int n = k; gardes[k] = new List<Fichier>(); string d = v + "\\d" + k; Directory.CreateDirectory(d); var t = new Thread(() => Travail(d, n, graine * 10 + n)); t.IsBackground = true; fils.Add(t); } foreach (var t in fils) t.Start(); }
    public static bool Arreter() { arret = true; var h = System.Diagnostics.Stopwatch.StartNew(); foreach (var t in fils) if (!t.Join((int)Math.Max(1, 120000 - h.ElapsedMilliseconds))) return false; return true; }
    // apres demontage et remontage, sans refus : { fichiers, faux parmi ceux vides avec succes, faux parmi les autres }
    public static int[] Relire(out string q) { int n = 0, s = 0, p = 0; q = ""; foreach (var l in gardes) foreach (var e in l) { n++; string x = null; try { var b = Lire(e.nom, false); if (!Egal(e.tout, b)) x = Ecart(e.tout, b); } catch (Exception y) { x = y.Message; } if (x == null) continue; if (e.sur) s++; else p++; if (q.Length < 900) q += Path.GetFileName(e.nom) + (e.sur ? ", vide : " : ", pas vide : ") + x + " ; "; } return new[] { n, s, p }; } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Verif($l) { $o = cmd /c "verifier.exe $l" 2>&1; "$(@($o | Where-Object { "$_".Trim() } | ForEach-Object { "$_".Trim() }) -join ' ')" }
$cle = 'HKLM:\SOFTWARE\FATXRefus'
function Refuses { Start-Sleep -Milliseconds 600; [int64](Get-ItemProperty $cle).Refuses }
function Pannes($n, $r) { Set-ItemProperty $cle Taux ([int]$n); Set-ItemProperty $cle Rafale ([int]$r); Start-Sleep -Milliseconds 600 }
function Annonces($t) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 50, 26, 137, 140, 55; StartTime = $t } -ErrorAction SilentlyContinue).Count }

Dire "$([Environment]::OSVersion.Version), en marche depuis $([int]((Get-Date) - (Get-CimInstance Win32_OperatingSystem).LastBootUpTime).TotalMinutes) minutes"; Degager
$null = New-Item $cle -Force; Pannes 0 0; if (Get-Service fatxvol -ErrorAction SilentlyContinue) { Test 'seul sur sa machine' $false 'driver deja installe'; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; exit $ko }
Copy-Item "$B\refusmem.sys" "$B\fatxfsd.sys" -Force; $base = '0xBB'; Dire ('verificateur : ' + (Verif "/volatile /flags $base /adddriver fatxfsd.sys fatxvol.sys"))
Poser
Script "create vdisk file=$vhd maximum=400 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R'
$total = 0
foreach ($cas in @(0, 600, 1, 0), @(1, 600, 2, 0), @(0, 200, 3, 2500), @(1, 200, 4, 2500)) {
    $regle, $taux, $graine, $rafale = $cas; $nom = "FATX, $(('interne', 'suppression rapide')[$regle]), $($taux / 100) % de refus, rafales de $rafale ms"; $null = Chemin $vhd; $r = [M]::Retirable($brut, $regle); Formater $nom 'FATX'; $debut = Get-Date
    [M]::Commencer($V, $graine); Start-Sleep 3; $avant = Refuses; Pannes $taux $rafale; Start-Sleep 60; $fin = [M]::Arreter(); Pannes 0 0; $n = (Refuses) - $avant; $total += $n
    Test "$nom, aucun programme fige" $fin "$r, $([M]::Faits) gestes reussis, $([M]::Refus) refuses, $([M]::Relus) relectures, $n demandes de memoire refusees"
    if (-not $fin) { Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; [Environment]::Exit($ko) }
    Test "$nom, rien de faux rendu sans erreur" ([M]::Faux -eq 0) "$([M]::Faux). $([M]::Exemple)"
    Start-Sleep 8; $null = fsutil volume dismount $V; Start-Sleep 2; for ($k = 0; $k -lt 20 -and (Format) -ne 'FATX'; $k++) { Start-Sleep 1 }; $q = ''; $z = [M]::Relire([ref]$q); $a = Annonces $debut
    Test "$nom, tout fichier vide avec succes est juste sur le disque" ($z[1] -eq 0 -and $z[0] -gt 20) "$($z[0]) fichiers, $($z[1]) faux. $q"
    Test "$nom, aucune perte sans annonce" ($z[2] -eq 0 -or $a -gt 0) "$($z[2]) fichiers pas vides et faux, $a evenements de Windows"
    $null = Verifier $nom
}
# demontages forces et montages avec des refus : aucun ecran bleu, et le volume revient
$avant = Refuses; Pannes 300 1500; $vu = 0; 1..40 | ForEach-Object { $null = fsutil volume dismount $V 2>&1; if ((Format) -eq 'FATX') { $vu++ }; try { [IO.File]::WriteAllBytes("$V\m$_.bin", (New-Object byte[] 50000)) } catch { } }; Pannes 0 0; $n = (Refuses) - $avant; Dire "montages : $n demandes de memoire refusees"
for ($k = 0; $k -lt 30 -and (Format) -ne 'FATX'; $k++) { Start-Sleep 1; $null = fsutil volume dismount $V 2>&1 }; Test 'FATX, montages avec des refus, volume revenu' ((Format) -eq 'FATX') "$vu montages sur 40 reussis, $(Format)"; $null = Verifier 'FATX, montages avec des refus'
Test 'memoire bien refusee au driver' ($total -gt 100) "$total demandes"; Dire (Verif '/query')
Disque detach $vhd; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
