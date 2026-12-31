# Etude : agrandir et reduire pour de vrai un volume FATX sous Windows, avec le prototype etude/redim.c, le vrai driver, le vrai chkdsk.
# Machine jetable de GitHub seulement. Usage : reel.ps1 redimw.exe [expression reguliere : parties a lancer]
param($Outil, $Seul = '')
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 33; $attendu = @{}; $bilan = [ordered]@{}
Add-Type -TypeDefinition 'using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices; public static class G {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static int Demander(string v, uint c, byte[] i) { IntPtr h = CreateFileW(v, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) return -Marshal.GetLastWin32Error(); int n; var o = new byte[64]; int e = DeviceIoControl(h, c, i, i == null ? 0 : i.Length, o, 64, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); CloseHandle(h); return e; }
    delegate bool P(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(P p, IntPtr l); [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h, P p, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p); [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h); [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n); [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder s); [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string s); [DllImport("user32.dll")] static extern int GetWindowLongW(IntPtr h, int i); [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    public static string Texte(IntPtr h) { var s = new StringBuilder(4000); SendMessageW(h, 13, (IntPtr)4000, s); return s.ToString(); } public static void Ecrire(IntPtr h, string t) { SendMessageW(h, 12, IntPtr.Zero, t); } public static string Classe(IntPtr h) { var s = new StringBuilder(200); GetClassNameW(h, s, 200); return s.ToString(); } public static int Style(IntPtr h) { return GetWindowLongW(h, -16); }
    public static IntPtr[] Fenetres(int pid) { var l = new List<IntPtr>(); EnumWindows((h, x) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h) && IsWindowEnabled(h)) l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); }
    public static IntPtr[] Enfants(IntPtr f) { var l = new List<IntPtr>(); EnumChildWindows(f, (h, x) => { if (IsWindowVisible(h)) l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); } }'
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; ((diskpart /s "$W\q.txt" 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ } | Select-Object -Skip 3) -join ' | ') + " (code $LASTEXITCODE)" }
function Numero { (Get-DiskImage -ImagePath $script:vhd).Number }
function Partition { Get-Partition -DiskNumber (Numero) -PartitionNumber 1 }
function Neuf($nom, $total, $part, $type = 'expandable') { $script:vhd = "$W\$nom.$(if ($type -eq 'fixed') { 'vhd' } else { 'vhdx' })"; $script:attendu = @{}; $o = Script "create vdisk file=$vhd maximum=$total type=$type", "select vdisk file=$vhd", 'attach vdisk', 'convert mbr', "create partition primary size=$part", 'format fs=ntfs quick', 'assign letter=R'; if ((Format) -ne 'NTFS') { Dire "disque neuf : $o" } }
function Fini { Disque detach $script:vhd; Remove-Item $script:vhd -ErrorAction SilentlyContinue }
function Rattacher { Disque attach $script:vhd; for ($k = 0; $k -lt 20 -and -not [Q]::Nom('R:'); $k++) { Start-Sleep -Milliseconds 250 }; if (-not [Q]::Nom('R:')) { $null = Script "select disk $(Numero)", 'select partition 1', 'assign letter=R' }; Start-Sleep 1 }
function Grandir([long]$d) { $i = New-Object byte[] 16; $i[0] = 1; [BitConverter]::GetBytes($d).CopyTo($i, 8); $e = [G]::Demander("\\.\PhysicalDrive$(Numero)", 0x7C0D0, $i); $null = Update-HostStorageCache; Dire "  partition, $($d / 1MB) Mio de plus : erreur $e, $((Partition).Size / 1MB) Mio" }
function Taille([long]$s) { $a = (Partition).Size; if ($a -ne $s) { Grandir ($s - $a) } }
function Outil { $o = & $Outil "\\.\$V" @args 2>&1; $script:code = $LASTEXITCODE; $script:dit = "$o"; if ($args[0] -ne 'etat') { Dire "  outil $($args -join ' ') : $o (code $script:code)" } }
function Attendre-Fatx { for ($k = 0; $k -lt 40 -and (Format) -ne 'FATX'; $k++) { Start-Sleep -Milliseconds 250 }; (Format) -eq 'FATX' }
# un passage complet ; relance apres une coupure, il reprend ou l'operation s'etait arretee. Vrai quand tout est fini.
function Avancer([long]$s1, [long]$s2, $options = @()) {
    Outil etat; if ($script:dit -notmatch 'etat (-?\d)') { return $false }; $e = [int]$Matches[1]; if ($e -lt 0) { return $false }
    if ($e -eq 0) { if ((Partition).Size -eq $s2) { return $true }; Outil prepare $s2 @options; if ($script:code) { return $false } }
    if ($e -lt 3 ) { Taille ([Math]::Max($s1, $s2)); Outil glisser @options; if ($script:code) { return $false } }
    Taille $s2; Outil finir @options; -not $script:code
}
# le volume change de taille, puis tout est relu par le vrai driver et le vrai chkdsk
function Changer($nom, [long]$s2) {
    $s1 = (Partition).Size; $r = Avancer $s1 $s2; $r = $r -and (Attendre-Fatx); $t = (New-Object IO.DriveInfo $V).TotalSize; Test "$nom, taille" ($r -and [Math]::Abs($s2 - $t) -lt 2MB) "$($t / 1MB) Mio, $(Format)"; if (-not $r) { return $false }
    Controler $nom; $true
}
function Controler($nom) { Comparer $nom; Verifier $nom; Controle $nom @() 0 $false; Controle $nom @('/F') 0 $false; Comparer "$nom, apres chkdsk /F" }
function Donnees($n, $max, $p) { $null = New-Item -ItemType Directory -Force "$V\d\$p"; 1..$n | ForEach-Object { Deposer "$(if ($_ % 3) { "d\$p\" })$p$_.bin" $alea.Next($max) } }
# des fichiers jusqu'en haut du volume, avec des trous partout
function EnHaut($part) { $l = (New-Object IO.DriveInfo $V).AvailableFreeSpace * $part; $k = 0; while ($l -gt 0) { $n = 200000 + $alea.Next(1500000); Deposer "h$k.bin" $n; $l -= $n; $k++ }; foreach ($n in @($attendu.Keys | Where-Object { $_ -match '^h\d' })) { if ($alea.Next(100) -lt 70) { [IO.File]::Delete("$V\$n"); $attendu.Remove($n) } } }
function Plein { $k = 0; foreach ($t in 1000000, 16384, 1) { for (;;) { $o = Octets $t; try { [IO.File]::WriteAllBytes("$V\p$k.bin", $o); $script:attendu["p$k.bin"] = Sha $o; $k++ } catch { [IO.File]::Delete("$V\p$k.bin"); break } } }; Dire "  plein : $k fichiers, $((New-Object IO.DriveInfo $V).AvailableFreeSpace) octets libres" }
function Partie($nom, $bloc) { if ($nom -notmatch $Seul) { return }; Dire "===== $nom"; $koAvant = $script:ko; try { . $bloc } catch { $script:ko++; Dire "ECHEC $nom : $_ $($_.InvocationInfo.ScriptLineNumber)" }; $script:bilan[$nom] = $script:ko - $koAvant; if ($script:vhd) { try { Fini } catch { } } }
function Hors($nom, $n) { $o = (cmd /c "$B\fatxtool.exe -o 65536 -l $n $script:vhd check 2>&1" | Out-String) -replace '\s+', ' '; Dire "  $nom, lu comme $($n / 1MB) Mio : $($o.Substring(0, [Math]::Min(300, $o.Length))) (code $LASTEXITCODE)" }

Dire "$([Environment]::OSVersion.Version)"; Degager; New-Item -ItemType Directory -Force $W | Out-Null
Partie 'sans driver (RAW)' {
    $z = [IO.File]::Create("$W\v.img"); $z.SetLength(300MB); $z.Dispose(); $null = & "$B\fatxtool.exe" "$W\v.img" format fatx 32; $noms = @{}
    1..30 | ForEach-Object { $o = Octets (500000 + $alea.Next(900000)); [IO.File]::WriteAllBytes("$W\s", $o); $null = & "$B\fatxtool.exe" "$W\v.img" put "$W\s" "/f$_.bin"; $noms["f$_.bin"] = Sha $o }
    Neuf 'raw' 1000 300 'fixed'; $p = (Partition).Offset; Disque detach $vhd; $x = [IO.File]::OpenRead("$W\v.img"); $y = [IO.File]::OpenWrite($vhd); $y.Position = $p; $x.CopyTo($y); $x.Dispose(); $y.Dispose(); Dire "  place $p"; Hors 'avant' 300MB
    foreach ($e in @('Resize-Partition', 500), @('Resize-Partition', 300), @('Resize-Partition', 200), @('extend size=100', 300), @('shrink desired=100', 200), @('extend size=100', 300)) {
        Rattacher; $a = (Partition).Size / 1MB; $f0 = Get-Volume -DriveLetter R -ErrorAction SilentlyContinue
        if ($e[0] -eq 'Resize-Partition') { $o = try { Resize-Partition -DiskNumber (Numero) -PartitionNumber 1 -Size ($e[1] * 1MB) -ErrorAction Stop; 'accepte' } catch { "refuse : $($_.Exception.Message -replace '\s+', ' ')" } } else { $o = Script "select disk $(Numero)", 'select partition 1', $e[0] }
        $apres = (Partition).Size / 1MB; Dire "  RAW '$($f0.FileSystem)', $($e[0]) $($e[1]) : $o ; partition $a puis $apres Mio"; Disque detach $vhd; Hors 'partition' ($apres * 1MB); Hors 'taille d origine' 300MB
    }
    $bon = 0; foreach ($n in $noms.Keys) { $null = & "$B\fatxtool.exe" -o 65536 -l $(300MB) $vhd get "/$n" "$W\s2" 2>&1; if ((Test-Path "$W\s2") -and (Sha ([IO.File]::ReadAllBytes("$W\s2"))) -eq $noms[$n]) { $bon++ }; Remove-Item "$W\s2" -ErrorAction SilentlyContinue }; Dire "  a la fin, taille d origine : $bon fichiers intacts sur 30"
}
Poser; Test 'uraw.dll de VolFormat' (Test-Path C:\Windows\System32\uraw.dll) ''; $f = "$env:ProgramFiles\FATX for Windows"

foreach ($s in 'FATX', 'XTAF') {
    Partie "$s, agrandir et reduire" {
        Neuf "a$s" 1600 300; Formater $s $s; Donnees 60 900000 'a'; $null = Changer "$s, 300 a 500" 500MB; Donnees 30 3000000 'b'; Comparer "$s, nouveaux fichiers"; EnHaut 0.85; Verifier "$s, avant reduction"
        $null = Changer "$s, 500 a 300" 300MB; Donnees 20 900000 'c'; Comparer "$s, nouveaux fichiers"; $null = Changer "$s, 300 a 1300, table de 16 a 32 bits" 1300MB; Donnees 40 2000000 'e'; EnHaut 0.3; $null = Changer "$s, 1300 a 900, table de 32 a 16 bits" 900MB
        Disque detach $vhd; Rattacher; $null = Attendre-Fatx; Comparer "$s, disque rebranche"; Verifier "$s, disque rebranche"
    }
}
Partie 'presque plein, et reduction impossible' {
    Neuf 'plein' 1000 300; Formater 'plein' 'FATX'; Plein; $null = Changer 'plein, 300 a 500' 500MB; Plein; Verifier 'plein'
    Outil etat; $a = [D]::Empreinte("\\.\$V", 0, 499MB); Outil prepare $(300MB); $r = $script:dit; $apres = [D]::Empreinte("\\.\$V", 0, 499MB); Test 'reduction impossible, refusee' ($script:code -eq 1 -and $r -match 'resultat -6' -and $r -match ' 0 ecritures') $r; Test 'reduction impossible, volume inchange' ($a -eq $apres) "$a, $apres"; $null = Attendre-Fatx; Controler 'apres le refus'
}
foreach ($sens in @(300, 500), @(500, 300)) {
    Partie "coupures, $($sens[0]) a $($sens[1])" {
        Neuf 'coupe' 1000 $sens[0]; Formater 'coupe' 'FATX'; if ($sens[0] -gt $sens[1]) { EnHaut 0.85 } else { Donnees 150 1500000 'a' }; Verifier 'avant'; $vues = @{}
        foreach ($k in 1..14) {
            $s1 = $sens[($k + 1) % 2]; $s2 = $sens[$k % 2]; if ((Partition).Size -eq $s2 * 1MB) { $s1, $s2 = $s2, $s1 }; $n = 0; $fini = $false
            while (-not $fini -and $n -lt 9) {
                $n++; $o = @(); $mode = if ($n -gt 5) { 'libre' } elseif ($alea.Next(2)) { 'tue' } else { 'debranche' }
                if ($mode -eq 'tue') { $o = @("arret=$(1 + $alea.Next(700))") }
                if ($mode -eq 'debranche') {
                    $j = Start-Job { param($d, $a) Start-Sleep -Milliseconds $a; "select vdisk file=$d", 'detach vdisk' | Set-Content "$env:TEMP\j.txt" -Encoding ascii; diskpart /s "$env:TEMP\j.txt" } -ArgumentList $vhd, (500 + $alea.Next(9000)); $o = @('lent=15')
                }
                try { $fini = Avancer ($s1 * 1MB) ($s2 * 1MB) $o } catch { Dire "  $_"; $fini = $false }
                if ($mode -eq 'debranche') { $null = Wait-Job $j; $fini = $false; Rattacher }
                Outil etat; $e = if ($script:dit -match 'etat (-?\d)') { [int]$Matches[1] } else { 'illisible' }; if (-not $fini) { $vues["$mode, etat $e"]++ }
                if ($e -eq 0 -and $n -lt 6 -and (Attendre-Fatx)) { Comparer "passage $k, coupure $n, volume FATX" }
            }
            $r = (Partition).Size -eq $s2 * 1MB -and (Attendre-Fatx); Test "passage $k, $s1 a $s2, fini apres $n essais" $r (Format); Comparer "passage $k"; Verifier "passage $k"
        }
        Dire "  coupures : $(@($vues.Keys | Sort-Object | ForEach-Object { "$_ x$($vues[$_])" }) -join ' ; ')"; Controler 'apres les coupures'
    }
}
# un autre programme change la partition, sans toucher au volume, puis l'utilisateur ecrit
foreach ($d in 200, 1, -100) {
    Partie "partition changee de $d Mio, puis ecriture" {
        Neuf 'mal' 1000 300; Formater 'mal' 'FATX'; Donnees 60 900000 'a'; Verifier 'avant'; $n = $attendu.Count; Grandir ($d * 1MB); Disque detach $vhd; Rattacher; $x = @{}; foreach ($k in $attendu.Keys) { $x[$k] = $attendu[$k] }
        $l = 0; foreach ($k in $x.Keys) { try { if ((Sha ([IO.File]::ReadAllBytes("$V\$k"))) -eq $x[$k]) { $l++ } } catch { } }; Dire "  monte : $(Format), $((New-Object IO.DriveInfo $V).TotalSize / 1MB) Mio, $l fichiers lisibles sur $n, $(@(Get-ChildItem "$V\" -Force -ErrorAction SilentlyContinue).Count) noms a la racine, sain pour Windows : $(Sain $V)"
        $ecrits = 0; 1..20 | ForEach-Object { try { [IO.File]::WriteAllBytes("$V\n$_.bin", (Octets 500000)); $ecrits++ } catch { $er = "$($_.Exception.InnerException.Message)" } }; Dire "  $ecrits fichiers ecrits sur 20 $er"; Start-Sleep 5
        Grandir (-$d * 1MB); Disque detach $vhd; Rattacher; $l = 0; foreach ($k in $x.Keys) { try { if ((Sha ([IO.File]::ReadAllBytes("$V\$k"))) -eq $x[$k]) { $l++ } } catch { } }
        Dire "  RESULTAT, taille d origine rendue apres ecriture : $(Format), $l fichiers intacts sur $n ; verifier : $(Ctl verifier $V)"
    }
}
Partie 'BitLocker' {
    $clair = [guid]::NewGuid().ToString('N'); $passe = ConvertTo-SecureString $clair -AsPlainText -Force; Neuf 'bl' 1000 300
    $null = Enable-BitLocker -MountPoint $V -PasswordProtector -Password $passe -UsedSpaceOnly -EncryptionMethod XtsAes128 -ErrorAction Stop -WarningAction SilentlyContinue; for ($k = 0; $k -lt 120 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }; Dire "  $((Get-BitLockerVolume $V).VolumeStatus)"
    function Places($n) { $s = [D]::Lire("\\.\PhysicalDrive$(Numero)", (Partition).Offset, 4096); $m = @(176, 184, 192 | ForEach-Object { [BitConverter]::ToInt64($s, $_) }); $s = [D]::Lire("\\.\PhysicalDrive$(Numero)", (Partition).Offset + $m[0], 4096); Dire "  zones de BitLocker, $n : $($m -join ', '), $([BitConverter]::ToInt64($s, 56)), taille notee $([BitConverter]::ToInt64($s, 16))" }
    function Cle($n) { $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; $a = (Get-BitLockerVolume $V).LockStatus; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue; $r = Attendre-Fatx; Test "$n, verrouille puis deverrouille" ("$a" -eq 'Locked' -and $r) "$a, $(Format)" }
    foreach ($t in 400, 300) { $o = try { Resize-Partition -DiskNumber (Numero) -PartitionNumber 1 -Size ($t * 1MB) -ErrorAction Stop; 'accepte' } catch { "refuse : $($_.Exception.Message -replace '\s+', ' ')" }; Dire "  reference, NTFS dans BitLocker, Resize-Partition $t : $o, volume $((New-Object IO.DriveInfo $V).TotalSize / 1MB) Mio" }; Places 'NTFS'
    foreach ($s in 'FATX', 'XTAF') {
        Formater "BitLocker $s" $s; Donnees 60 900000 'a'; Places $s; $r = Changer "BitLocker $s, 300 a 500" 500MB; if (-not $r) { Outil etat; Dire "  $dit"; Taille 300MB; Outil annuler; $null = Attendre-Fatx; Comparer 'annule'; Dire "IMPOSSIBLE BitLocker, agrandir : voir les erreurs plus haut"; Taille 300MB; continue }
        Places 'agrandi'; Cle "BitLocker $s, agrandi"; Comparer "BitLocker $s, agrandi"; Donnees 30 3000000 'b'; EnHaut 0.6; Cle "BitLocker $s, rempli"; Comparer "BitLocker $s, rempli"
        $r = Changer "BitLocker $s, 500 a 300" 300MB; if (-not $r) { Outil etat; Dire "  $dit" }; Places 'reduit'; Cle "BitLocker $s, reduit"; Comparer "BitLocker $s, reduit"; Donnees 10 900000 'c'; Cle "BitLocker $s, a la fin"; Controler "BitLocker $s, a la fin"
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
    $c = Monter; Dire "  monte : code $c, $([Q]::Nom('V:'))"; Formater 'VeraCrypt' 'FATX'; Donnees 60 900000 'a'; Verifier 'VeraCrypt'; Outil etat; $null = $dit -match 'volume (\d+)'; $s1 = [long]$Matches[1]; $s2 = $s1 + 200MB
    Outil prepare $s2; $c = Demonter; $ok = Etendre 500; $c = Monter; if (-not $ok) { Outil annuler; $null = Attendre-Fatx; Comparer 'VeraCrypt, annule'; throw 'conteneur pas agrandi' }
    Outil etat; Dire "  $dit"; Outil glisser; Outil finir; $r = Attendre-Fatx; Test 'VeraCrypt, 300 a 500' $r "$((New-Object IO.DriveInfo $V).TotalSize / 1MB) Mio"; Controler 'VeraCrypt, agrandi'; Donnees 40 3000000 'b'; $c = Demonter; $c = Monter; $null = Attendre-Fatx; Comparer 'VeraCrypt, remonte'
    Dire '  reduire : VeraCrypt Expander, taille plus petite'; $c = Demonter; $ok = Etendre 400; Test 'VeraCrypt refuse de reduire' (-not $ok -and (Get-Item $hc).Length -eq 500MB) "$((Get-Item $hc).Length / 1MB) Mio"; $c = Monter; $null = Attendre-Fatx; Comparer 'VeraCrypt, a la fin'; $c = Demonter
}
Dire '===== BILAN'; foreach ($k in $bilan.Keys) { Dire "  $k : $($bilan[$k]) echec(s)" }
Dire "FIN : $ko echec(s)"; exit $ko
