# Agrandir et reduire un volume FATX sous Windows, avec fatxctl, le vrai driver et le vrai chkdsk. Machine jetable de GitHub
# seulement. Usage : redimensionner.ps1 [expression reguliere : parties a lancer]
param($Seul = '')
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 33; $attendu = @{}; $bilan = [ordered]@{}; $tp = '\FATX for Windows\'
Add-Type -TypeDefinition 'using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices; public static class G {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static int Demander(string v, uint c, byte[] i) { IntPtr h = CreateFileW(v, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) return -Marshal.GetLastWin32Error(); int n; var o = new byte[64]; int e = DeviceIoControl(h, c, i, i == null ? 0 : i.Length, o, 64, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); CloseHandle(h); return e; }
    // debuts de page de 4 Kio du disque qui portent ce motif en clair : nombre, premier et dernier, en octets depuis debut
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte[] b, int l, out int n, IntPtr z); [DllImport("kernel32.dll")] static extern bool SetFilePointerEx(IntPtr h, long p, IntPtr z, int m);
    public static long[] Chercher(string d, long debut, long taille, byte[] motif) { IntPtr h = CreateFileW(d, 0x80000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new Exception("disque, erreur " + Marshal.GetLastWin32Error()); var b = new byte[1 << 20]; int r; long n = 0, un = -1, fin = -1; SetFilePointerEx(h, debut, IntPtr.Zero, 0);
        for (long k = 0; k < taille; k += b.Length) { if (!ReadFile(h, b, (int)Math.Min(b.Length, taille - k), out r, IntPtr.Zero)) throw new Exception("lecture, erreur " + Marshal.GetLastWin32Error()); for (int p = 0; p + 4096 <= r; p += 4096) { int i = 0; while (i < motif.Length && b[p + i] == motif[i]) i++; if (i == motif.Length) { n++; if (un < 0) un = k + p; fin = k + p; } } }
        CloseHandle(h); return new[] { n, un, fin }; }
    delegate bool P(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(P p, IntPtr l); [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h, P p, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p); [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h); [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n); [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder s); [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string s); [DllImport("user32.dll")] static extern int GetWindowLongW(IntPtr h, int i); [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    public static string Texte(IntPtr h) { var s = new StringBuilder(4000); SendMessageW(h, 13, (IntPtr)4000, s); return s.ToString(); } public static void Ecrire(IntPtr h, string t) { SendMessageW(h, 12, IntPtr.Zero, t); } public static string Classe(IntPtr h) { var s = new StringBuilder(200); GetClassNameW(h, s, 200); return s.ToString(); } public static int Style(IntPtr h) { return GetWindowLongW(h, -16); }
    public static IntPtr[] Fenetres(int pid) { var l = new List<IntPtr>(); EnumWindows((h, x) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h) && IsWindowEnabled(h)) l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); }
    public static IntPtr[] Enfants(IntPtr f) { var l = new List<IntPtr>(); EnumChildWindows(f, (h, x) => { if (IsWindowVisible(h)) l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; ((diskpart /s "$W\q.txt" 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ } | Select-Object -Skip 3) -join ' | ') + " (code $LASTEXITCODE)" }
function Numero { (Get-DiskImage -ImagePath $script:vhd).Number }
# la partition essayee est la premiere qui n'est ni reservee ni etendue
function Partition { $null = Update-HostStorageCache; @(Get-Partition -DiskNumber (Numero) | Where-Object { $_.Type -notin 'Reserved', 'Extended' } | Sort-Object Offset)[0] }
function Mio { [Math]::Round((Partition).Size / 1MB, 3) }
$creer = @{ mbr = @('create partition primary size={0}'); gpt = @('create partition primary size={0}'); logique = @('create partition extended', 'create partition logical size={0}') }
function Neuf($nom, $total, $part, $table = 'mbr') { $script:table = $table; $script:vhd = "$W\$nom.vhdx"; $script:attendu = @{}; $o = Script (@("create vdisk file=$vhd maximum=$total type=expandable", "select vdisk file=$vhd", 'attach vdisk', "convert $(if ($table -eq 'gpt') { 'gpt' } else { 'mbr' })") + @($creer[$table] | ForEach-Object { $_ -f $part }) + @('format fs=ntfs quick', 'assign letter=R')); if ((Format) -ne 'NTFS') { Dire "disque neuf : $o" } }
function Fini { Disque detach $script:vhd; Remove-Item $script:vhd -ErrorAction SilentlyContinue }
function Rattacher { Disque attach $script:vhd; for ($k = 0; $k -lt 20 -and -not [Q]::Nom('R:'); $k++) { Start-Sleep -Milliseconds 250 }; if (-not [Q]::Nom('R:')) { $null = Script "select disk $(Numero)", "select partition $((Partition).PartitionNumber)", 'assign letter=R' }; Start-Sleep 1 }
# comme le ferait un autre outil : la partition seule
function Grandir([long]$d) { $i = New-Object byte[] 16; $i[0] = (Partition).PartitionNumber; [BitConverter]::GetBytes($d).CopyTo($i, 8); $e = [G]::Demander("\\.\PhysicalDrive$(Numero)", 0x7C0D0, $i); Dire "  partition, $($d / 1MB) Mio de plus : erreur $e, $(Mio) Mio" }
function Attendre-Fatx($s = 10) { for ($k = 0; $k -lt 4 * $s -and (Format) -ne 'FATX'; $k++) { Start-Sleep -Milliseconds 250 }; (Format) -eq 'FATX' }
function Volume-Mio { [Math]::Round((New-Object IO.DriveInfo $V).TotalSize / 1MB, 3) }
# etat de la marque sur le disque, lu sous le volume : 0 si aucune
function Marque { try { $s = [D]::Lire("\\.\PhysicalDrive$(Numero)", (Partition).Offset, 4096); if ([Text.Encoding]::ASCII.GetString($s, 0, 8) -eq 'RESIZEFX') { [BitConverter]::ToInt32($s, 12) } else { 0 } } catch { 'illisible' } }
function Controler($nom) { Comparer $nom; Verifier $nom; Controle $nom @() 0 $false; Controle $nom @('/F') 0 $false; Comparer "$nom, apres chkdsk /F" }
# le volume change de taille, puis tout est relu par le vrai driver et le vrai chkdsk
function Changer($nom, $demande, $mio) {
    $q = [Diagnostics.Stopwatch]::StartNew(); $o = Ctl resize $V $demande; $c = $script:code; $s = [Math]::Round($q.Elapsed.TotalSeconds, 1); $r = Attendre-Fatx
    Test "$nom, taille" ($c -eq 0 -and $r -and [Math]::Abs((Mio) - $mio) -lt 0.001 -and [Math]::Abs((Volume-Mio) - $mio) -lt 2) "partition $(Mio), volume $(Volume-Mio) Mio, $s s ; $($o -replace '\d+ % ')"; Controler $nom
}
function Refuse($nom, $demande, $code, $motif) { $a = Volume; $o = Ctl resize $V $demande; $c = $script:code; $null = Attendre-Fatx; Test "$nom, refuse" ($c -eq $code -and $o -match $motif) $o; Test "$nom, volume inchange" ($a -eq (Volume)) ''; Comparer $nom }
function Donnees($n, $max, $p) { $null = New-Item -ItemType Directory -Force "$V\d\$p"; 1..$n | ForEach-Object { Deposer "$(if ($_ % 3) { "d\$p\" })$p$_.bin" $alea.Next($max) } }
# des fichiers jusqu'en haut du volume, avec des trous partout
function EnHaut($part) { $l = (New-Object IO.DriveInfo $V).AvailableFreeSpace * $part; $k = 0; while ($l -gt 0) { $n = 200000 + $alea.Next(1500000); Deposer "h$k.bin" $n; $l -= $n; $k++ }; foreach ($n in @($attendu.Keys | Where-Object { $_ -match '^h\d' })) { if ($alea.Next(100) -lt 70) { [IO.File]::Delete("$V\$n"); $attendu.Remove($n) } } }
function Plein { $k = 0; foreach ($t in 1000000, 16384, 1) { for (;;) { $o = Octets $t; try { [IO.File]::WriteAllBytes("$V\p$k.bin", $o); $script:attendu["p$k.bin"] = Sha $o; $k++ } catch { [IO.File]::Delete("$V\p$k.bin"); break } } }; Dire "  plein : $k fichiers, $((New-Object IO.DriveInfo $V).AvailableFreeSpace) octets libres" }
function Partie($nom, $bloc) { if ($nom -notmatch $Seul) { return }; Dire "===== $nom"; $koAvant = $script:ko; try { . $bloc } catch { $script:ko++; Dire "ECHEC $nom : $_ $($_.InvocationInfo.ScriptLineNumber)" }; $script:bilan[$nom] = $script:ko - $koAvant; if ($script:vhd) { try { Fini } catch { } } }
function Tache($oui) { if ($oui) { $null = Enable-ScheduledTask -TaskPath $tp -TaskName Resume } else { $null = Disable-ScheduledTask -TaskPath $tp -TaskName Resume } }

Dire "$([Environment]::OSVersion.Version)"; Degager
Poser; $f = "$env:ProgramFiles\FATX for Windows"; $debut = Get-Date

# chiffrement de la place ajoutee : le disque, lu sous BitLocker, ne doit montrer aucun fichier en clair
Partie 'BitLocker' {
    $clair = [guid]::NewGuid().ToString('N'); $passe = ConvertTo-SecureString $clair -AsPlainText -Force; $motif = (New-Object Random 7), (New-Object byte[] 32); $motif[0].NextBytes($motif[1]); $motif = $motif[1]
    function Cle($n) { $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; $a = (Get-BitLockerVolume $V).LockStatus; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue; $r = Attendre-Fatx; Test "$n, verrouille puis deverrouille" ("$a" -eq 'Locked' -and $r) "$a, $(Format)" }
    # apres une reduction : cle de recuperation, puis disque rebranche et mot de passe
    function Acces($n) {
        $k = @((Get-BitLockerVolume $V).KeyProtector | Where-Object { $_.RecoveryPassword })[0].RecoveryPassword; $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; $a = (Get-BitLockerVolume $V).LockStatus; $null = Unlock-BitLocker $V -RecoveryPassword $k -ErrorAction SilentlyContinue; $r = Attendre-Fatx; Test "$n, cle de recuperation" ($k -and "$a" -eq 'Locked' -and $r) "$a, $(Format)"; Comparer "$n, cle de recuperation"
        Disque detach $vhd; Rattacher; $a = (Get-BitLockerVolume $V).LockStatus; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue; $r = Attendre-Fatx; Test "$n, disque rebranche" ("$a" -eq 'Locked' -and $r) "$a, $(Format)"; Comparer "$n, disque rebranche"; $b = Get-BitLockerVolume $V; Test "$n, disque rebranche, protection active" ("$($b.ProtectionStatus)" -eq 'On' -and $b.EncryptionPercentage -eq 100) "$($b.VolumeStatus) $($b.ProtectionStatus) $($b.EncryptionPercentage) %"
    }
    function Dit($n) { Dire "  manage-bde, $n : $((manage-bde -status $V 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ -match 'Size|Conversion|Percentage|Method|Protection Status|Lock' }) -join ' ; ')" }
    # etat actuel et suivant dans les trois copies des donnees de BitLocker
    function Copies { $p = "\\.\PhysicalDrive$(Numero)"; $q = (Partition).Offset; $s = [D]::Lire($p, $q, 4096); $u = if ([Text.Encoding]::ASCII.GetString($s, 3, 8) -eq 'MSWIN4.1') { 440 } else { 176 }; 0, 8, 16 | ForEach-Object { $z = [BitConverter]::ToInt64($s, $u + $_); $c = [D]::Lire($p, $q + $z, 4096); [pscustomobject]@{ Ou = $z; Bon = [Text.Encoding]::ASCII.GetString($c, 0, 8) -eq '-FVE-FS-'; Etat = "$([BitConverter]::ToInt16($c, 12))/$([BitConverter]::ToInt16($c, 14))"; Taille = [BitConverter]::ToInt64($c, 16) } } }
    function Etat($n) { Dire "  donnees de BitLocker, $n : $(@(Copies | ForEach-Object { "$($_.Ou) $($_.Bon) etat $($_.Etat) taille $($_.Taille)" }) -join ' ; ')" }
    function Places-Ok($n) { $l = @(Copies); Test "$n, trois copies des donnees de BitLocker dans le volume" (@($l | Where-Object { $_.Bon -and $_.Ou + 65536 -le (Partition).Size }).Count -eq 3) "$($l.Ou -join ', ')" }
    # taille de la reduction a essayer : 200 Mio, ou plus si BitLocker garde des donnees plus haut
    function Bas($n) { $o = Ctl resize $V; $null = Attendre-Fatx; Test "$n, limites" ($script:code -eq 0 -and $o -match 'down to (\d+) MB' -and $o -match 'not possible with BitLocker') $o; $null = $o -match 'down to (\d+) MB'; [Math]::Max(200, [int]$Matches[1]) }
    # remplit la place libre de pages reconnaissables, cherche leur texte sur le disque physique
    function Clair($n, $ancienne) {
        $b = New-Object byte[] 1MB; for ($p = 0; $p -lt 1MB; $p += 4096) { $motif.CopyTo($b, $p) }; $k = 0; try { while ($k -lt 2000) { $h = [D]::Creer("$V\motif$k", $true); $e = [D]::Ajouter($h, $b); $null = [D]::Vider($h); $null = [D]::Fermer($h); if ($e) { break }; $k++ } } catch { }
        [IO.File]::Delete("$V\motif$k"); Start-Sleep 1; $p = Partition; $x = [G]::Chercher("\\.\PhysicalDrive$(Numero)", $p.Offset, $p.Size, $motif)
        $y = [G]::Chercher("\\.\$V", 0, $p.Size - 1MB, $motif); Dire "  $n : $k Mio ecrits ; vus par le volume : $($y[0]) pages de $($y[1] / 1MB) a $($y[2] / 1MB) Mio (ancienne fin : $ancienne Mio)"
        Test "$n, aucun fichier en clair sur le disque" ($x[0] -eq 0 -and $y[0] -gt 256) "$($x[0]) pages en clair, de $($x[1] / 1MB) a $($x[2] / 1MB) Mio"; for ($j = 0; $j -lt $k; $j++) { [IO.File]::Delete("$V\motif$j") }
    }
    foreach ($entier in $false, $true) { foreach ($s in 'FATX', 'XTAF') {
        if ($entier -and $s -eq 'XTAF') { continue }; $n = "BitLocker $s$(if ($entier) { ', tout le volume' } else { ', espace utilise' })"; Neuf 'bl' 1000 300
        $null = Enable-BitLocker -MountPoint $V -PasswordProtector -Password $passe -UsedSpaceOnly:(-not $entier) -EncryptionMethod XtsAes128 -ErrorAction Stop -WarningAction SilentlyContinue; for ($k = 0; $k -lt 300 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }
        $null = Add-BitLockerKeyProtector $V -RecoveryPasswordProtector -WarningAction SilentlyContinue; Formater $n $s; Dit 'avant'; Etat 'avant'; Clair "$n, avant" 300; Donnees 60 900000 'a'; $t = Bas "$n"
        foreach ($d in '500M', 'max') { Refuse "$n, agrandir $d" $d $(if ($d -eq 'max') { 0 } else { 3 }) $(if ($d -eq 'max') { 'already' } else { 'BitLocker' }) }; EnHaut 0.6; Changer "$n, 300 a $t" "$($t)M" $t; Dit 'reduit'; Etat 'reduit'
        $b = Get-BitLockerVolume $V; Test "$n, reduit, protection active" ("$($b.ProtectionStatus)" -eq 'On' -and "$($b.VolumeStatus)" -like 'FullyEncrypted*') "$($b.VolumeStatus) $($b.ProtectionStatus)"; Clair "$n, reduit" $t; Cle "$n, reduit"; Dit 'reduit, deverrouille de nouveau'; Clair "$n, reduit, deverrouille" $t; Places-Ok "$n, reduit"; Acces "$n, reduit"; Controler "$n, a la fin"
        Refuse "$n, agrandir apres reduction" '300M' 3 'BitLocker'; Verifier "$n, avant l'autre outil"; Grandir 100MB; Cle "$n, agrandi par un autre outil"; Dit 'agrandi par un autre outil'; Etat 'agrandi par un autre outil'
        $o = Ctl resize $V; Test "$n, agrandi par un autre outil, refuse" ($script:code -eq 3 -and $o -match 'BitLocker') $o; $null = Attendre-Fatx; Comparer "$n, agrandi par un autre outil, lisible"; $o = try { [IO.File]::WriteAllText("$V\x", 'x'); 'ecrit' } catch { 'refuse' }; Test "$n, agrandi par un autre outil, lecture seule" ($o -eq 'refuse') $o
        Grandir (-100MB); Cle "$n, taille rendue"; Comparer "$n, taille rendue"; Dit 'taille rendue'; Etat 'taille rendue'; Fini
    } }
    # la meme chose avec NTFS et l'outil de Windows
    Neuf 'bn' 1000 300; $null = Enable-BitLocker -MountPoint $V -PasswordProtector -Password $passe -UsedSpaceOnly -EncryptionMethod XtsAes128 -ErrorAction Stop -WarningAction SilentlyContinue; for ($k = 0; $k -lt 300 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }
    $o = try { Resize-Partition -DiskNumber (Numero) -PartitionNumber (Partition).PartitionNumber -Size 500MB -ErrorAction Stop; 'accepte' } catch { "refuse : $_" }; Dit "NTFS agrandi par Windows ($o)"; $koAvant2 = $script:ko; Clair 'reference NTFS' 300; $script:ko = $koAvant2; Fini
    # To Go : les cles USB. Windows Server 2025 refuse d'en creer
    Neuf 'tg' 1000 300; $null = Script 'select volume R', 'format fs=exfat quick'; $w2 = Get-CimInstance -Namespace root\cimv2\Security\MicrosoftVolumeEncryption Win32_EncryptableVolume | Where-Object DriveLetter -eq $V; $e = (Invoke-CimMethod -InputObject $w2 -MethodName PrepareVolume -Arguments @{ DiscoveryVolumeType = 'FAT32'; ForceEncryptionType = [uint32]0 }).ReturnValue
    if ($e) { Dire ('  BitLocker To Go : ce Windows refuse d en creer un, erreur {0:x}' -f $e) } else {
        $null = Invoke-CimMethod -InputObject $w2 -MethodName ProtectKeyWithPassphrase -Arguments @{ FriendlyName = 'x'; PassPhrase = $clair }; $null = Invoke-CimMethod -InputObject $w2 -MethodName Encrypt -Arguments @{ EncryptionMethod = [uint32]6; EncryptionFlags = [uint32]1 }; for ($k = 0; $k -lt 300 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }
        Formater 'To Go' 'FATX'; Etat 'To Go'; Refuse 'To Go, agrandir' '500M' 3 'BitLocker'; Donnees 60 900000 'a'; $t = Bas 'To Go'; EnHaut 0.6; Changer "To Go, 300 a $t" "$($t)M" $t; Dit 'To Go reduit'; Etat 'To Go reduit'; $b = Get-BitLockerVolume $V; Test 'To Go, reduit, protection active' ("$($b.ProtectionStatus)" -eq 'On') "$($b.VolumeStatus) $($b.ProtectionStatus)"; Clair 'To Go, reduit' 200; Cle 'To Go, reduit'; Clair 'To Go, reduit, deverrouille' 200; Controler 'To Go, reduit'
    }
}
foreach ($x in @('FATX', 'mbr'), @('XTAF', 'gpt'), @('FATX', 'logique')) {
    $s, $t = $x
    Partie "agrandir et reduire, $s, $t" {
        Neuf "a$s$t" 1600 300 $t; Formater $s $s; Donnees 60 900000 'a'; Dire "  $(Ctl resize $V)"; Changer "$s, 300 a 500" '500M' 500; Donnees 30 3000000 'b'; Comparer "$s, nouveaux fichiers"; EnHaut 0.85; Verifier "$s, avant reduction"
        Changer "$s, 500 a 300" '300' 300; Donnees 20 900000 'c'; Changer "$s, 300 a 1300, table de 16 a 32 bits" '1300mb' 1300; Donnees 40 2000000 'e'; EnHaut 0.3; Changer "$s, 1300 a 900, table de 32 a 16 bits" '900M' 900
        $o = Ctl resize $V; Test "$s, limites" ($script:code -eq 0 -and $o -match 'down to (\d+) MB.*to (\d+) MB') $o; $bas = [int]$Matches[1]; $haut = [int]$Matches[2]
        $o = Ctl resize $V max; $null = Attendre-Fatx; Test "$s, max" ($script:code -eq 0 -and [Math]::Floor((Mio)) -eq $haut -and [Math]::Abs((Volume-Mio) - (Mio)) -lt 2) "$(Mio) Mio, annonce $haut"; Controler "$s, max"
        Changer "$s, min" 'min' $bas; Disque detach $vhd; Rattacher; $null = Attendre-Fatx; Comparer "$s, disque rebranche"; Verifier "$s, disque rebranche"
    }
}
Partie 'refus, volume plein, partition voisine' {
    Neuf 'plein' 1000 300; $o = Script "select disk $(Numero)", 'create partition primary offset=614400', 'format fs=ntfs quick', 'assign letter=S'; [IO.File]::WriteAllBytes('S:\voisin', (Octets 5000000)); $voisin = (Get-FileHash S:\voisin).Hash
    Formater 'plein' 'FATX'; Plein; Changer 'plein, 300 a 500' '500M' 500; Plein; Verifier 'plein'; Refuse 'plein, 500 a 300' '300M' 3 'do not fit'; Refuse 'au-dela de la voisine' '700M' 3 'at most'; Refuse 'taille illisible' '12x' 2 'usage'; Refuse 'taille nulle' '0' 2 'usage'
    $n = @($attendu.Keys)[0]; [IO.File]::Delete("$V\$n"); $attendu.Remove($n); $o = [IO.File]::Open("$V\ouvert.bin", 'Create'); $o.WriteByte(1); $o.Flush($true); $e = Ctl resize $V 550M; Test 'fichier ouvert, refuse' ($script:code -eq 1 -and $e -match 'in use') $e; $o.WriteByte(2); $o.Flush($true); $o.Dispose(); Test 'fichier ouvert, encore utilisable' ((Get-Item "$V\ouvert.bin").Length -eq 2) ''; [IO.File]::Delete("$V\ouvert.bin"); Comparer 'fichier ouvert'
    Changer 'max contre la voisine' 'max' 599; Test 'voisine intacte' ((Get-FileHash S:\voisin).Hash -eq $voisin) ''; $o = Ctl resize S:; Test 'NTFS refuse' ($script:code -eq 1 -and $o -match 'not a FATX') $o; $o = Ctl resize C: max; Test 'C: refuse' ($script:code -eq 1) $o; Fini
    Neuf 'abime' 1000 300; Formater 'abime' 'FATX'; Donnees 30 900000 'a'; Couper; $o = Ctl resize $V 500M; Test 'volume abime, refuse' ($script:code -eq 3 -and $o -match 'repair' -and (Mio) -eq 300) $o; $null = Attendre-Fatx; Comparer 'volume abime'; $o = Ctl repair $V; $null = Attendre-Fatx; Changer 'repare, 300 a 500' '500M' 500; Fini; $script:vhd = $null
    Copy-Item "$PSScriptRoot\images\xtaf.img" "$W\x.img"; (Get-Item "$W\x.img").IsReadOnly = $false; Image "$W\x.img" attacher; $l = @(Attendre 1)[0]; if ($l) { $o = Ctl resize $l 100M; Test 'disque de console, refuse' ($script:code -eq 3 -and $o -match 'console') $o }; Image "$W\x.img" detacher
}
Partie 'partition changee par un autre outil' {
    Neuf 'autre' 1000 300; Formater 'autre' 'FATX'; Donnees 60 900000 'a'; Grandir 200MB; Disque detach $vhd; Rattacher; $null = Attendre-Fatx; Comparer 'agrandie par un autre outil, lisible'
    $o = try { [IO.File]::WriteAllText("$V\x", 'x'); 'ecrit' } catch { 'refuse' }; Test 'agrandie par un autre outil, lecture seule' ($o -eq 'refuse') $o; Changer 'adaptee' $null 500; Donnees 20 900000 'b'; Comparer 'adaptee, ecriture'
    Grandir (-100MB); Disque detach $vhd; Rattacher; $null = Attendre-Fatx; $o = Ctl resize $V 300M; Test 'reduite par un autre outil, refusee' ($script:code -eq 3 -and (Mio) -eq 400) $o; Grandir 100MB; Disque detach $vhd; Rattacher; $null = Attendre-Fatx; Controler 'taille rendue'
}
# le programme est tue ou le disque debranche, a un moment quelconque. La tache planifiee doit finir seule ; un passage sur deux
# elle est arretee, et la meme commande doit finir
foreach ($sens in @(300, 500), @(500, 300)) {
    Partie "coupures, $($sens[0]) a $($sens[1])" {
        Neuf 'coupe' 1000 $sens[0]; Formater 'coupe' 'FATX'; if ($sens[0] -gt $sens[1]) { EnHaut 0.85 } else { Donnees 150 1500000 'a' }; Verifier 'avant'; $vues = @{}; $q = [Diagnostics.Stopwatch]::StartNew(); $o = Ctl resize $V "$($sens[1])M"; $duree = [int]$q.ElapsedMilliseconds; $null = Attendre-Fatx; Comparer 'sans coupure'; Dire "  duree sans coupure : $duree ms"
        foreach ($k in 1..14) {
            $seule = $k % 2; Tache $seule; $s2 = if ((Mio) -eq $sens[1]) { $sens[0] } else { $sens[1] }; $n = 0; $coupes = 0
            while ((Mio) -ne $s2 -or (Marque)) {
                $n++; if ($n -gt 12) { break }; $mode = if ($n -gt 5) { 'libre' } elseif ($alea.Next(2)) { 'tue' } else { 'debranche' }; $a = $alea.Next(100, [Math]::Max(200, $duree))
                $p = Start-Process "$f\fatxctl.exe" "resize $V $(if (-not (Marque)) { "$($s2)M" })" -PassThru -WindowStyle Hidden; $null = $p.Handle
                if ($mode -eq 'libre') { $null = $p.WaitForExit(120000) } else { $null = $p.WaitForExit($a); if ($mode -eq 'tue') { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } } else { Disque detach $vhd; if (-not $p.WaitForExit(60000)) { Dire '  fatxctl ne finit pas apres le retrait'; $p.Kill() } } }
                $m = if ($mode -eq 'debranche') { Tache $false; Rattacher; $x = Marque; Tache $seule; if ($seule) { Disque detach $vhd; Rattacher }; $x } else { Marque }; $vues["$mode, etat $m"]++; if ($m) { $coupes++ }
                if ($seule) { for ($j = 0; $j -lt 240 -and (Marque) -ne 0; $j++) { $null = Format; Start-Sleep -Milliseconds 500 }; if ($m) { $r = (Marque) -eq 0 -and (Attendre-Fatx 60); Test "passage $k, essai $n, $mode, etat $m, fini par la tache planifiee" ($r -and (Mio) -eq $s2) "$(Mio) Mio, $(Format)" } else { $null = Attendre-Fatx } } elseif (-not $m) { $null = Attendre-Fatx }
                if ((Format) -eq 'FATX') { Comparer "passage $k, essai $n, $mode, etat $m" }
            }
            Test "passage $k, a $s2, fini apres $n essais" ((Mio) -eq $s2 -and (Attendre-Fatx)) "$(Mio) Mio, $(Format), $coupes interruptions"; Comparer "passage $k"; Verifier "passage $k"
        }
        Tache $true; Dire "  coupures : $(@($vues.Keys | Sort-Object | ForEach-Object { "$_ x$($vues[$_])" }) -join ' ; ')"; Controler 'apres les coupures'
        $e = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'fatxfsd'; Id = 100; StartTime = $debut } -ErrorAction SilentlyContinue); Test 'evenement 100, texte' ($e.Count -and $e[0].Message -like '*size of the FATX volume \Device\*') "$($e.Count) fois : $($e[0].Message)"
        $e = @(Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'FATX for Windows'; StartTime = $debut } -ErrorAction SilentlyContinue | ForEach-Object { $_.Properties[0].Value } | Group-Object); Dire "  tache planifiee : $(@($e | ForEach-Object { "$($_.Name) x$($_.Count)" }) -join ' ; ')"
        $sain = Get-ScheduledTaskInfo -TaskPath $tp -TaskName Resume; Dire "  dernier resultat de la tache : $($sain.LastTaskResult)"
    }
}
Partie 'VeraCrypt' {
    $version = '1.26.31'; $msi = "$W\VeraCrypt_Setup_x64_$version.msi"; $vc = "$env:ProgramFiles\VeraCrypt"; $mdp = [guid]::NewGuid().ToString('N'); $script:vhd = $null; $V = $script:V = 'V:'; $script:attendu = @{}
    curl.exe -sSL -o $msi "https://sourceforge.net/projects/veracrypt/files/VeraCrypt%20$version/Windows/VeraCrypt_Setup_x64_$version.msi/download"; if ((Get-FileHash $msi).Hash -ne '6B0DBCC1D6910EC9F045689DD29172B4AE825B5FDCDAE1A2D5F1E5B692782265') { throw 'somme de VeraCrypt' }
    $c = Lancer msiexec "/i $msi /qn /norestart ACCEPTLICENSE=YES"; $hc = "$W\conteneur.hc"; $c = Lancer "$vc\VeraCrypt Format.exe" "/create $hc /size $(300MB) /password $mdp /hash sha512 /encryption AES /filesystem None /silent"; Dire "  conteneur : code $c, $((Get-Item $hc).Length)"
    function Monter { $c = Lancer "$vc\VeraCrypt.exe" "/v $hc /l V /p $mdp /hash sha512 /q /s"; for ($k = 0; $k -lt 40 -and [Q]::Nom('V:') -notlike '*VeraCrypt*'; $k++) { Start-Sleep -Milliseconds 250 }; $c }
    function Demonter { Lancer "$vc\VeraCrypt.exe" '/u V /q /s' }
    # VeraCrypt Expander n'a pas de ligne de commande : ses fenetres sont remplies ici
    function Etendre($mo) {
        $p = Start-Process "$vc\VeraCryptExpander.exe" -PassThru; $fait = @{}; $fin = ''; $q = [Diagnostics.Stopwatch]::StartNew()
        while ($q.Elapsed.TotalSeconds -lt 300 -and -not $p.HasExited -and -not $fin) {
            Start-Sleep -Milliseconds 500
            foreach ($h in [G]::Fenetres($p.Id)) {
                $e = @([G]::Enfants($h)); $t = @($e | ForEach-Object { [G]::Texte($_) }); $bouton = @{}; for ($i = 0; $i -lt $e.Count; $i++) { if ([G]::Classe($e[$i]) -eq 'Button' -and [G]::IsWindowEnabled($e[$i])) { $bouton[$t[$i].Replace('&', '')] = $e[$i] } }
                $saisie = @($e | Where-Object { [G]::Classe($_) -eq 'Edit' }); $clic = { param($n) $null = [G]::PostMessageW($bouton[$n], 0xF5, [IntPtr]::Zero, [IntPtr]::Zero) }
                $vu = ($t | Where-Object { $_ -and $_ -notmatch '^[*+,\-./]+$' }) -join ' | ' -replace '\s+', ' '; if ($vu -and -not $fait[$vu] -and $fait.Count -lt 60) { $fait[$vu] = 1; Dire "    vue : $($vu.Substring(0, [Math]::Min(300, $vu.Length)))" }
                if ($bouton['Mount'] -and -not $fait.m) { $fait.m = 1; [G]::Ecrire($saisie[0], $hc); & $clic 'Mount' }
                elseif ($cache = @($bouton.Keys | Where-Object { $_ -like '*does not contain a hidden*' })[0]) { if (-not $fait.h) { $fait.h = 1; & $clic $cache; Start-Sleep 1 } }
                elseif ($bouton['Yes']) { Dire "    question : $(($t | Where-Object { $_.Length -gt 20 }) -join ' ')".Replace("`n", ' '); & $clic 'Yes'; Start-Sleep 1 }
                elseif ($bouton['MB'] -and $saisie.Count) { if ($fait.t) { & $clic 'Cancel'; $fin = 'refuse' } else { $fait.t = 1; & $clic 'MB'; Start-Sleep 1; [G]::Ecrire(@($saisie | Where-Object { -not ([G]::Style($_) -band 0x804) })[0], "$mo"); Dire "    taille demandee : $(($saisie | ForEach-Object { [G]::Texte($_) }) -join ' / ') Mo"; & $clic 'Continue'; Start-Sleep 1 } }
                elseif (($s = @($t | Where-Object { $_ -match 'Finished|Error' })).Count) { $fin = ($s -join ' ') -replace '\s+', ' '; foreach ($n in 'Exit', 'OK') { if ($bouton[$n]) { & $clic $n } } }
                elseif ($bouton['Continue'] -and -not $fait.c) { $fait.c = 1; & $clic 'Continue' }
                elseif ($bouton['OK'] -and @($saisie | Where-Object { [G]::Style($_) -band 0x20 }).Count) { if (-not $fait.p) { $fait.p = 1; [G]::Ecrire(@($saisie | Where-Object { [G]::Style($_) -band 0x20 })[0], $mdp); & $clic 'OK' } }
                elseif ($bouton['OK']) { Dire "    message : $($t -join ' ')"; & $clic 'OK'; Start-Sleep 1 }
            }
        }
        if (-not $fin) { foreach ($h in [G]::Fenetres($p.Id)) { Dire "    fenetre : $([G]::Texte($h)) : $(@([G]::Enfants($h) | ForEach-Object { [G]::Texte($_) } | Where-Object { $_ }) -join ' | ')" } }
        Start-Sleep 1; if (-not $p.HasExited) { Stop-Process $p -Force }; Dire "  VeraCrypt Expander, $mo Mo : $fin, fichier de $((Get-Item $hc).Length / 1MB) Mio"; $fin -like '*Finished*'
    }
    function Mio { [Math]::Round((Get-Item $hc).Length / 1MB, 3) }
    $c = Monter; Dire "  monte : code $c, $([Q]::Nom('V:'))"; Formater 'VeraCrypt' 'FATX'; Donnees 60 900000 'a'; Verifier 'VeraCrypt'; $o = Ctl resize $V 500M; Test 'VeraCrypt, conteneur a agrandir d abord' ($script:code -eq 3 -and $o -match 'Expander') $o; $null = Attendre-Fatx
    $c = Demonter; $ok = Etendre 500; $c = Monter; $null = Attendre-Fatx; Test 'VeraCrypt Expander, 300 a 500' $ok; Comparer 'VeraCrypt, conteneur agrandi'; Changer 'VeraCrypt, adapte' $null 500; Donnees 40 3000000 'b'; $c = Demonter; $c = Monter; $null = Attendre-Fatx; Comparer 'VeraCrypt, remonte'
    $c = Demonter; $ok = Etendre 400; Test 'VeraCrypt refuse de reduire' (-not $ok -and (Mio) -eq 500) "$(Mio) Mio"; $c = Monter; $null = Attendre-Fatx; Comparer 'VeraCrypt, a la fin'; $c = Demonter
}
Dire '===== BILAN'; foreach ($k in $bilan.Keys) { Dire "  $k : $($bilan[$k]) echec(s)" }
Dire "FIN : $ko echec(s)"; exit $ko
