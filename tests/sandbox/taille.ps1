# Un autre outil change la taille de la partition sans toucher au volume FATX : les fichiers restent lisibles, rien n'est ecrit
# ni repare, et tout sert de nouveau avec la taille d'origine. Machine jetable de GitHub seulement.
# Usage : taille.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 15; $vhd = "$W\taille.vhd"
function Script($l) { $l | Set-Content "$W\q.txt" -Encoding ascii; $o = diskpart /s "$W\q.txt" 2>&1; if ($LASTEXITCODE) { Dire "diskpart : $($o -join ' ')" } }
function Numero { (Get-DiskImage -ImagePath $vhd).Number }
function Brancher { Script "select vdisk file=$vhd", 'attach vdisk'; Start-Sleep 2; if (-not (Test-Path "$V\")) { Script "select disk $(Numero)", 'select partition 1', 'assign letter=R'; Start-Sleep 1 } }
# dans la table de partitions du disque debranche ; empreinte de tout le reste
function Taille($n) { Disque detach $vhd; $s = [IO.File]::Open($vhd, 'Open', 'ReadWrite'); $s.Position = 458; $s.Write([BitConverter]::GetBytes([int]($n / 512)), 0, 4); $s.Dispose(); $script:taille = $n }
function Contenu { $s = New-Object IO.BufferedStream ([IO.File]::OpenRead($vhd)), 1MB; $s.Position = 512; $h = [BitConverter]::ToString((New-Object Security.Cryptography.SHA256Cng).ComputeHash($s)); $s.Dispose(); $h }
function Essayer($nom, $n) {
    Taille $n; $avant = Contenu; $t = Get-Date; Brancher; $nom = "$nom, $($n / 1MB) Mio"
    Test "$nom, monte" ((Format) -eq 'FATX' -and (Get-Partition -DiskNumber (Numero) -PartitionNumber 1).Size -eq $n) (Format); Comparer $nom
    $e = try { [IO.File]::WriteAllBytes("$V\nouveau.bin", (Octets 1000)); 'accepte' } catch { "$($_.Exception.InnerException.Message)" }; Test "$nom, ecriture refusee" ($e -ne 'accepte') $e
    $e = try { [IO.File]::Delete("$V\f1.bin"); if (Test-Path "$V\f1.bin") { 'reste' } else { 'efface' } } catch { "$($_.Exception.InnerException.Message)" }; Test "$nom, effacement refuse" ($e -ne 'efface') $e
    $o = Ctl optimiser $V; Dire "  fatxctl optimiser : $o"
    foreach ($x in @(), @('/F')) { Controle $nom $x 3 $true; Test "$nom, chkdsk $x, raison donnee" ($dit -like '*original size*') '' }
    $o = Ctl reparer $V; Test "$nom, fatxctl reparer refuse" ($code -eq 3 -and $o -like '*original size*') $o
    Test "$nom, pas dit abime" ((Sain $V) -and @(Evenements $t).Count -eq 0) "$(fsutil dirty query $V), $(@(Evenements $t).Count) evenements 55"; Comparer "$nom, a la fin"
    Disque detach $vhd; Test "$nom, aucun octet change" ((Contenu) -eq $avant) ''
}
function Rendre($nom) {
    Taille 300MB; Brancher; Test "$nom, taille d'origine rendue" ((Format) -eq 'FATX') (Format); Comparer "$nom, taille d'origine rendue"
    Deposer 'encore.bin' 300000; Comparer "$nom, on peut ecrire"; Verifier $nom; Controle "$nom, taille d'origine rendue" @('/F') 0 $false; Comparer "$nom, apres chkdsk /F"
}
# Fichier en lecture seule : ecrire, remplacer le contenu, effacer, renommer un autre fichier par-dessus. Code d'erreur de chaque
# appel, 5 partout pour NTFS, et contenu intact. Renommer le fichier lui-meme reste permis.
Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class LS {
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool DeleteFileW(string n);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool MoveFileExW(string a, string b, uint f);
    public static int Ouvrir(string n, uint acces, uint mode) { IntPtr h = CreateFileW(n, acces, 7, IntPtr.Zero, mode, 0, IntPtr.Zero); if (h == new IntPtr(-1)) return Marshal.GetLastWin32Error(); CloseHandle(h); return 0; }
    public static int Effacer(string n) { return DeleteFileW(n) ? 0 : Marshal.GetLastWin32Error(); }
    public static int Renommer(string a, string b) { return MoveFileExW(a, b, 1) ? 0 : Marshal.GetLastWin32Error(); } }'
$reference = @{}
function LectureSeule($nom) {
    $d = "$V\ls"; $null = New-Item -ItemType Directory $d; $o = Octets 50000; $r = @(); foreach ($n in 'ecrire', 'remplacer', 'effacer', 'cible', 'propre') { [IO.File]::WriteAllBytes("$d\$n.bin", $o); [IO.File]::SetAttributes("$d\$n.bin", 'ReadOnly') }; [IO.File]::WriteAllBytes("$d\source.bin", (Octets 7000))
    $r += [LS]::Ouvrir("$d\ecrire.bin", 0x40000000, 3); $r += [LS]::Ouvrir("$d\remplacer.bin", 0x40000000, 2); $r += [LS]::Effacer("$d\effacer.bin"); $r += [LS]::Renommer("$d\source.bin", "$d\cible.bin"); $r += [LS]::Renommer("$d\propre.bin", "$d\renomme.bin")
    $bon = @('ecrire', 'remplacer', 'effacer', 'cible', 'renomme' | Where-Object { (Test-Path "$d\$_.bin") -and (Sha ([IO.File]::ReadAllBytes("$d\$_.bin"))) -eq (Sha $o) -and ([IO.File]::GetAttributes("$d\$_.bin") -band 1) }).Count
    if ($nom -in 'NTFS', 'FAT32') { $script:reference += @{ $nom = "$r, $bon" }; Dire "  lecture seule, $nom : ecrire, remplacer, effacer, renommer par-dessus, renommer : $r, $bon intacts" }
    else { Test "$nom, fichier en lecture seule refuse comme FAT32 ou NTFS, et intact" ($bon -eq 5 -and "$r, $bon" -in $reference.Values) "codes et fichiers intacts : $r, $bon ; NTFS : $($reference.NTFS) ; FAT32 : $($reference.FAT32)" }
    Get-ChildItem $d | ForEach-Object { [IO.File]::SetAttributes($_.FullName, 'Normal') }; Remove-Item -Recurse -Force $d
}

Dire "$([Environment]::OSVersion.Version)"; Degager
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
Poser
Script "create vdisk file=$vhd maximum=600 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'convert mbr', 'create partition primary size=300', 'format fs=ntfs quick', 'assign letter=R'
$p = Get-Partition -DiskNumber (Numero) -PartitionNumber 1; Test 'disque neuf' ((Format) -eq 'NTFS' -and $p.Size -eq 300MB) "$(Format), place $($p.Offset), $($p.Size)"; LectureSeule 'NTFS'
Script "select vdisk file=$vhd", 'select partition 1', 'format fs=fat32 quick'; if ((Format) -eq 'FAT32') { LectureSeule 'FAT32' } else { Test 'FAT32 pour comparer' $false (Format) }
foreach ($fs in 'FATX', 'XTAF') {
    Dire "== $fs"; Formater $fs $fs; 1..25 | ForEach-Object { Deposer "f$_.bin" (100000 + $alea.Next(1500000)) }; $null = New-Item -ItemType Directory "$V\d"; 1..20 | ForEach-Object { Deposer "d\p$_.bin" $alea.Next(60000) }; Comparer $fs; LectureSeule $fs
    foreach ($n in 500MB, 580MB, 200MB, 120MB) { Essayer $fs $n }; Rendre $fs
    # plein jusqu'au bout, puis un peu reduit : la table ne bouge pas, mais le dernier fichier continue apres la fin
    $libre = (New-Object IO.DriveInfo $V).AvailableFreeSpace; Deposer 'grand.bin' ($libre - 2MB); Comparer "$fs, plein"; $grand = $attendu['grand.bin']; $attendu.Remove('grand.bin'); Essayer "$fs, plein" 292MB; $attendu['grand.bin'] = $grand; Rendre "$fs, plein"
}
Disque detach $vhd; Start-Sleep 5
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
