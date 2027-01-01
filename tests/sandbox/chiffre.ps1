# Volume FATX dans un volume VeraCrypt deverrouille : montage, lecture, ecriture, reparation, optimisation, demontage,
# disque debranche. Meme mesures sur un volume NTFS chiffre, qui sert de reference. Machine jetable de GitHub seulement.
# VeraCrypt vient de sa page officielle de telechargement ; il n'est pas dans ce depot.
# Usage : chiffre.ps1 [arrachage|objets|debranche] ; arrachage : seulement les disques debranches, compares a NTFS ;
# objets : seulement le nombre de peripheriques que les demontages laissent dans le noyau, compare a NTFS ;
# debranche : seulement les fichiers recrees pendant que le disque part, beaucoup de fois
param($Partie)
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$version = '1.26.31'; $msi = "$W\VeraCrypt_Setup_x64_$version.msi"; $somme = '6B0DBCC1D6910EC9F045689DD29172B4AE825B5FDCDAE1A2D5F1E5B692782265'
$url = "https://sourceforge.net/projects/veracrypt/files/VeraCrypt%20$version/Windows/VeraCrypt_Setup_x64_$version.msi/download"
$V = 'V:'; $vc = "$env:ProgramFiles\VeraCrypt"; $passe = [guid]::NewGuid().ToString('N'); $alea = New-Object Random 11

function Monter($source) { $c = Lancer "$vc\VeraCrypt.exe" "/v $source /l V /p $passe /hash sha512 /q /s"; for ($k = 0; $k -lt 40 -and [Q]::Nom($V) -notlike '*VeraCrypt*'; $k++) { Start-Sleep -Milliseconds 250 }; $c }
function Demonter($force = '') { Lancer "$vc\VeraCrypt.exe" "/u V $force /q /s" }
function Regler($options) { Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\veracrypt VeraCryptConfig $options -Type DWord; $e = [D]::Configurer(); if ($e) { Dire "reglage de VeraCrypt : erreur $e" } }
# ce que fait l'optimiseur de Windows d'un volume NTFS au meme endroit
function Reference($nom, $V = $V) {
    $o = cmd /c "format $V /FS:NTFS /Q /Y /V:ref 2>&1"; Dire "$nom, NTFS : $(Format), $([D]::Type($V))"; $script:attendu = @{}; Morceler
    foreach ($a in '/A', '/O', '/L') { $o = (defrag $V $a 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) -join ' | '; Dire "$nom, NTFS, defrag $a, code $LASTEXITCODE : $o" }
    $t = Get-Date; try { $o = Optimize-Volume -DriveLetter $V[0] -Verbose -ErrorAction Stop 4>&1 } catch { $o = $_ }; Dire "$nom, NTFS, Optimize-Volume : $($o -join ' | ')"
}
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
    if ($coffre -and $nom -like '*NTFS*') { return }       # Windows reste bloque au demontage d'un volume NTFS dont le disque n'est plus la
    if ($coffre) { Dire "  demontage : code $(Demonter '/f')" }; Disque attach $vhd; Start-Sleep 3; if ($coffre) { Dire "  de nouveau : code $(Monter (Chemin $vhd)), $(Format)" }
    $perdu = @(); $d = foreach ($n in 'sale', 'direct', 'vide', 'simple') { try { $lu = [IO.File]::ReadAllBytes("$L\$n.bin") } catch { "$n illisible"; if ($n -ne 'simple') { $perdu += $n }; continue }; $k = 0; while ($k -lt $lu.Length -and $k -lt 300000 -and $lu[$k] -eq $o[$n][$k]) { $k += 1000 }; "$n $($lu.Length) octets, justes jusqu'a $k"; if ($k -lt 200000 -or ($n -ne 'simple' -and $rep[$n] -eq 0 -and $k -lt 300000)) { $perdu += $n } }
    Dire "  sur le disque : $($d -join ' ; ')"; Dire "  PERDU APRES UN SUCCES ANNONCE, $nom : $(if ($perdu) { $perdu -join ', ' } else { 'rien' })"; $script:perdus[$nom] = $perdu -join ', '
    if ($nom -like '*FATX*') { Get-Content C:\Windows\Logs\FATX\fatxfsd.log -Tail 4000 -ErrorAction SilentlyContinue | Where-Object { $_ -match 'refus|erreur|perdu|echec|: [89c]0{3}[0-9a-f]{4}' } | Select-Object -Last 14 | ForEach-Object { Dire "    $_" }; $e = Ctl verifier $L; Test "$nom, apres le retrait, volume valide" ($script:code -in 0, 2) $e }
}
function Arrachages {
    $script:perdus = [ordered]@{}; $d = "$W\arrache.vhd"; "create vdisk file=$d maximum=200 type=fixed", "select vdisk file=$d", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
    foreach ($s in 'NTFS', 'FATX') { if ($s -eq 'FATX') { Dire "formatage FATX : $([D]::Formater('\??\R:', 'FATX')), $((New-Object IO.DriveInfo 'R:').DriveFormat)" }; foreach ($a in 0, 8) { Arracher "sans chiffrement, $s, attente $a s" 'R:' $d $a $false } }; Disque detach $d
    $d = "$W\p.vhd"; Disque attach $d; Start-Sleep 3; Test 'arrachage, deverrouille' ((Monter (Chemin $d)) -eq 0) "$([Q]::Nom($V)), $(Format)"
    Formater 'arrachage' 'FATX'; foreach ($r in 0, 0x2000) { Regler $r; foreach ($a in 0, 8) { Arracher ('VeraCrypt, FATX, reglages {0:x}, attente {1} s' -f $r, $a) $V $d $a $true } }; Regler 0
    $null = cmd /c "format $V /FS:NTFS /Q /Y /V:ref 2>&1"; Dire "  $(Format)"; Arracher 'VeraCrypt, NTFS, reglages 0, attente 8 s' $V $d 8 $true; Dire '===== resume, perdu apres un succes annonce'; foreach ($k in $perdus.Keys) { if ($k -like '*FATX*') { Test "$k : rien de perdu apres un succes annonce" (-not $perdus[$k]) $perdus[$k] } else { Dire "  $k : $(if ($perdus[$k]) { $perdus[$k] } else { 'rien' })" } }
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
    # Windows est prie de regarder le volume : le volume reste monte et deverrouille, un fichier ouvert reste utilisable
    $s = [IO.File]::Open("$V\temoin.bin", 'Create'); $m = Octets 200000; $s.Write($m, 0, 100000)
    $t = Get-Date; try { $null = [IO.File]::ReadAllBytes("$V\coupe.bin"); $o = 'lu' } catch { $o = "$($_.Exception.InnerException.Message)" }; Dire "  lecture : $o"
    # le noyau remet l'evenement au journal de Windows plus tard, a son rythme
    $q = [Diagnostics.Stopwatch]::StartNew(); while ($q.Elapsed.TotalSeconds -lt 30 -and -not (Evenements $t)) { Start-Sleep -Milliseconds 250 }; Dire "  evenement 55 attendu $($q.ElapsedMilliseconds) ms"; Start-Sleep 1; $e = @(Evenements $t); $n = @($e | ForEach-Object { $_.Properties } | ForEach-Object { "$($_.Value)" }); Test "$nom, evenement 55" ($e.Count -eq 1 -and $n -ccontains [Q]::Nom($V)) "$($e.Count), $($n -join ' '), $([Q]::Nom($V))"
    try { $s.Write($m, 100000, 100000); $s.Flush($true); $s.Dispose(); $o = (Sha ([IO.File]::ReadAllBytes("$V\temoin.bin"))) -eq (Sha $m); Remove-Item "$V\temoin.bin" } catch { $o = "$($_.Exception.InnerException.Message)" }; Test "$nom, abime : volume reste monte" ($o -eq $true) "$o"
    Dire "$nom, entretien d'un volume abime : $(Ctl entretien)"
    Reparer $nom $V; Comparer "$nom, repare"; Verifier "$nom, repare"
}

# un systeme de fichiers doit rendre la reference que Windows prend sur le peripherique a chaque montage : sinon chaque
# passage laisse un objet Device jusqu'au redemarrage. Deux passages d'abord, pour ce que Windows ne cree qu'une fois.
# Windows en laisse un lui-meme par disque VHD NTFS attache, avant que notre driver soit installe : c'est la reference.
function Stable { $a = -1; $k = 0; for ($n = 0; $n -lt 40 -and $k -lt 4; $n++) { Start-Sleep 1; $b = [D]::Peripheriques(); if ($a -eq $b) { $k++ } else { $k = 0 }; $a = $b }; $a }
function Compter($nom, $attendu, $faire, [int]$reference = 0) {
    $script:vu = @{}; foreach ($k in 1, 2) { & $faire }; $a = Stable; foreach ($k in 1..10) { & $faire }; $b = Stable
    # Windows cree et rend aussi des peripheriques pour son compte : un exces doit se repeter sur dix autres passages
    if ($reference -ge 0 -and $b - $a - $reference -ge 3) { Dire "  $nom : $a peripheriques, puis $b, dix passages de plus"; $script:vu = @{}; foreach ($k in 1, 2) { & $faire }; $a = Stable; foreach ($k in 1..10) { & $faire }; $b = Stable }
    Dire "$nom : $a peripheriques, puis $b apres dix passages ; vu : $(@($script:vu.Keys | ForEach-Object { "$_ x$($script:vu[$_])" }) -join ', ')"
    if ($reference -ge 0) { Test "$nom, aucun peripherique laisse" ($b - $a - $reference -lt 3) "$($b - $a) de plus, reference $reference" } else { $script:windows = $b - $a }; Test "$nom, douze passages" ($script:vu[$attendu] -eq 12) ''
}
function Voir { $script:vu["$(Format)"]++ }
function Passage($force = '') { $null = Monter $hc; Voir; if ($force) { $h = [D]::Creer("$V\ouvert.bin", $false); $null = [D]::Ajouter($h, (Octets 100000)) } else { $null = Get-ChildItem "$V\" -ErrorAction SilentlyContinue }; $null = Demonter $force; if ($force) { $null = [D]::Fermer($h) } }
function Ordinaire { $d = "$W\ordinaire.vhd"; Disque attach $d; for ($k = 0; $k -lt 40 -and -not (Test-Path 'R:\'); $k++) { Start-Sleep -Milliseconds 250 }; $script:vu["$((New-Object IO.DriveInfo 'R:').DriveFormat)"]++; Disque detach $d; for ($k = 0; $k -lt 40 -and (Test-Path 'R:\'); $k++) { Start-Sleep -Milliseconds 250 } }
function Avant {
    $null = Monter $hc; $null = cmd /c "format $V /FS:NTFS /Q /Y /V:ref 2>&1"; $null = Demonter
    "create vdisk file=$W\ordinaire.vhd maximum=200 type=fixed", "select vdisk file=$W\ordinaire.vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; Disque detach "$W\ordinaire.vhd"
    Compter 'VeraCrypt, NTFS, sans FATX for Windows' 'NTFS' { Passage }; Compter 'disque NTFS, sans FATX for Windows' 'NTFS' { Ordinaire } -1
}
function Objets {
    # notre driver examine et refuse chacun de ces volumes avant que NTFS ne les prenne
    Compter 'VeraCrypt, NTFS' 'NTFS' { Passage }; Compter 'disque NTFS' 'NTFS' { Ordinaire } $windows
    $null = Monter $hc; Formater 'VeraCrypt' 'FATX'; $null = Demonter; Compter 'VeraCrypt, FATX' 'FATX' { Passage }; Compter 'VeraCrypt, FATX, demontage force' 'FATX' { Passage '/f' }
    $null = Monter $hc; $s = [D]::Lire("\\.\$V", 0, 512); Compter 'VeraCrypt, FATX, demonte et remonte sur place' 'FATX' { [D]::Modifier($V, 0, $s); $null = Test-Path "$V\"; Voir }
    $x = $s.Clone(); $x[8] = 3; [D]::Modifier($V, 0, $x); $null = Demonter; $n = $null; $null = Monter $hc; $n = Format; $null = Demonter; Dire "en-tete FATX abime : $n"; Compter 'VeraCrypt, en-tete FATX abime, montage refuse' $n { Passage }
    $d = "$W\console.vhd"; Vhd "$B\images\disque.img" $d; $script:deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name })
    Compter 'disque de console, 3 volumes' 3 { $l = @(Attacher $d 3); $script:vu[$l.Count]++; Disque detach $d; $null = Attendre 0 }
}

# chaque passage repart d'un volume monte de nouveau : rien n'est encore dans le cache. Un fichier recree rend ses clusters (TRIM),
# des noms, des liens et des donnees partent, et le disque part au milieu, a un moment different a chaque fois
function Debranches($fois) {
    $d = "$W\p.vhd"; Disque attach $d; Start-Sleep 3; Test 'debranche, deverrouille' ((Monter (Chemin $d)) -eq 0) "$([Q]::Nom($V)), $(Format)"; Formater 'debranche' 'FATX'
    1..150 | ForEach-Object { Deposer "f$_.bin" $alea.Next(60000) }; New-Item -ItemType Directory "$V\dossier" | Out-Null; Deposer 'dossier\grand.bin' 20000000; [IO.File]::WriteAllBytes("$V\ouvert.bin", (Octets 400000)); $null = Demonter; $null = Monter (Chemin $d); $bon = 0
    for ($k = 1; $k -le $fois; $k++) {
        $att = ($k * 170) % 1500; $o = Octets 300000; Dire "== debranche, passage $k, $att ms apres l'ecriture"
        $s = [IO.File]::Open("$V\ouvert.bin", 'Create'); $s.Write($o, 0, 300000); $s.Flush($true); foreach ($j in 1..($k % 4)) { [IO.File]::WriteAllBytes("$V\dossier\n$j.bin", (Octets 5000)) }; $s.Write($o, 0, 100000); Start-Sleep -Milliseconds $att
        Disque detach $d; Start-Sleep -Milliseconds (500 * ($k % 5)); try { $e = @(Get-ChildItem "$V\" -ErrorAction Stop).Count } catch { $e = 'refuse' }; try { $s.Flush($true); $x = 'reussi' } catch { $x = 'refuse' }; try { $s.Dispose() } catch { }
        $c = Demonter '/f'; $dem = [Q]::Nom($V) -eq ''; Disque attach $d; Start-Sleep 2; $null = Monter (Chemin $d); $l = try { [IO.File]::ReadAllBytes("$V\ouvert.bin") } catch { @() }; $o2 = Ctl verifier $V; $v2 = $script:code -in 0, 2
        $juste = $l.Length -ge 300000 -and (Sha $l[0..299999]) -eq (Sha $o); if ($dem -and $v2 -and $juste) { $bon++ } else { Dire "  FAUX : demonte $dem, valide $v2 ($o2), $($l.Length) octets, juste $juste" }; Dire "  lecture $e, vidage $x"
    }
    Test "disque chiffre debranche pendant une ecriture, $fois fois" ($bon -eq $fois) "$bon justes"; Comparer 'debranche, anciens fichiers'; $null = Demonter; Disque detach $d
}

Dire "$([Environment]::OSVersion.Version)"; Degager
curl.exe -sSL -o $msi $url; $h = (Get-FileHash $msi).Hash; $s = Get-AuthenticodeSignature $msi; Test "VeraCrypt $version, somme de controle" ($h -eq $somme) $h; Test "VeraCrypt $version, signature" ($s.Status -eq 'Valid' -and $s.SignerCertificate.Subject -like '*O=IDRIX SARL*') "$($s.Status), $($s.SignerCertificate.Subject)"
if ($ko) { exit $ko }
$c = Lancer msiexec "/i $msi /qn /norestart ACCEPTLICENSE=YES /l* $W\vc.txt"; Test 'installation de VeraCrypt' ($c -in 0, 3010) "code $c"; if ($c -notin 0, 3010) { Get-Content "$W\vc.txt" -Tail 40; exit 1 }
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
$taille = 160MB; $hc = "$W\conteneur.hc"; $c = Lancer "$vc\VeraCrypt Format.exe" "/create $hc /size $taille /password $passe /hash sha512 /encryption AES /filesystem None /silent"; Test 'conteneur cree' ($c -eq 0 -and (Get-Item $hc).Length -eq $taille) "code $c"
if ($Partie -eq 'objets') { Avant }
Poser
Get-Service veracrypt, fatxfsd, fatxvol | ForEach-Object { Dire "  $($_.Name) : $($_.Status)" }; Dire "  reglages de VeraCrypt : $((Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\veracrypt).VeraCryptConfig)"

# les memes octets forment un volume chiffre dans un fichier ou dans une partition
foreach ($n in 'vhd', 'vhdx') {
    $d = "$W\p.$n"; "create vdisk file=$d maximum=200 type=$(if ($n -eq 'vhd') { 'fixed' } else { 'expandable' })", "select vdisk file=$d", 'attach vdisk' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; $null = Chemin $d; [D]::Partition($brut, $hc); Disque detach $d
}

if ($Partie) { if ($Partie -eq 'arrachage') { Arrachages } elseif ($Partie -eq 'debranche') { Debranches 25 } else { Objets }; Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko }

Dire '===== disque de console chiffre en entier, en mode rapide : l ancienne partition FATX est encore a sa place'
$i = [IO.File]::ReadAllBytes("$B\images\xtaf.img"); $o = [IO.File]::Create("$W\vieux.img"); $o.Position = 0x7FF000; $o.Write($i, 0, $i.Length); $o.Dispose(); $deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name })
foreach ($n in 'avant', 'chiffre') {
    if ($n -eq 'chiffre') { $e = New-Object byte[] 524288; $s = [IO.File]::OpenRead($hc); $null = $s.Read($e, 0, $e.Length); $s.Dispose(); $o = [IO.File]::OpenWrite("$W\vieux.img"); $o.Write($e, 0, $e.Length); $o.Dispose() }
    Vhd "$W\vieux.img" "$W\vieux-$n.vhd"; $s = (Get-FileHash "$W\vieux-$n.vhd").Hash; $l = @(Attacher "$W\vieux-$n.vhd" $(if ($n -eq 'avant') { 1 } else { 2 })); Disque detach "$W\vieux-$n.vhd"; $null = Attendre 0
    if ($n -eq 'avant') { Test 'ancienne partition, disque non chiffre : volume' ($l.Count -eq 1) "$l" } else { Test 'ancienne partition, disque chiffre : ni volume, ni ecriture' ($l.Count -eq 0 -and (Get-FileHash "$W\vieux-$n.vhd").Hash -eq $s) "$l" }
}

Dire '===== disque NTFS ordinaire, pour comparer'
"create vdisk file=$W\ref.vhd maximum=200 type=fixed", "select vdisk file=$W\ref.vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"; Reference 'ordinaire' 'R:'; Disque detach "$W\ref.vhd"

Dire '===== conteneur dans un fichier'
Test 'fichier, deverrouille' ((Monter $hc) -eq 0) "$([Q]::Nom($V)), $(Format)"
foreach ($r in 0, 0x290) { Regler $r; Reference ('fichier, reglages {0:x}' -f $r) }; Regler 0
Formater 'fichier' 'FATX'; Usage 'fichier' $hc; foreach ($r in 0, 0x290) { Regler $r; Optimiser ('fichier, reglages {0:x}' -f $r) }; Regler 0; Deux 'fichier' 'NoDisk'; Abimer 'fichier'
Formater 'fichier Xbox 360' 'XTAF'; Deposer 'a.bin' 100000; $null = Demonter; $null = Monter $hc; Comparer 'fichier Xbox 360'; Chkdsk 'VeraCrypt' 'FATX'; Chkdsk 'VeraCrypt' 'XTAF'; $null = Demonter

foreach ($n in 'vhd', 'vhdx') {
    $d = "$W\p.$n"; Dire "===== partition chiffree entiere, $n"; $deja = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name }); Disque attach $d; Start-Sleep 3; $ou = Chemin $d; $avant = [D]::Empreinte($brut, 1MB, $taille)
    $l = @(Lettres); foreach ($x in $l) { Dire "  verrouille, $x : $(Test-Path "$x\") $([Q]::Nom($x))" }; Dire "  entretien : $(Ctl entretien)"; Start-Sleep 2
    Test "$n, verrouille : rien d'ecrit" ([D]::Empreinte($brut, 1MB, $taille) -eq $avant) $avant
    Test "$n, deverrouille" ((Monter $ou) -eq 0) "$([Q]::Nom($V)), $(Format)"
    foreach ($r in 0, 0x80, 0x200, 0x280) { Regler $r; Reference ('{0}, reglages {1:x}' -f $n, $r) }; Regler 0
    Formater $n 'FATX'; Usage $n $ou $d; $ou = $script:ou; $z = @{}
    # le TRIM de NTFS, juste avant, a deja mis des blocs a zero : remplir la place libre, puis l'effacer sans TRIM
    $s = [IO.File]::Create("$V\plein.bin"); $o = Octets 1MB; for ($i = [int]((New-Object IO.DriveInfo $V).AvailableFreeSpace / 1MB) - 2; $i -gt 0; $i--) { $s.Write($o, 0, 1MB) }; $s.Flush($true); $k = $s.Length / 1MB; $s.Dispose(); Remove-Item "$V\plein.bin"
    Dire "$n, $k Mo remplis puis effaces ; partition avant TRIM : $([D]::Empreinte($brut, 1MB, $taille))"
    # avant toute autre ecriture : un disque virtuel ne rend que des blocs entiers, de 32 Mo ici
    foreach ($r in 0, 0x80) { Regler $r; $o = Ctl trim $V; $e = [D]::Empreinte($brut, 1MB, $taille); Dire ('{0}, reglages {1:x}, trim seul : {2} ; partition : {3}' -f $n, $r, $o, $e); $z[$r] = [int]($e -replace '^.*, | Mo.*$') }
    if ($n -eq 'vhdx') { Test "$n, TRIM transmis au disque" ($z[0] -eq 0 -and $z[0x80] -ge 32) "$($z[0]) puis $($z[0x80]) Mo a zero" }
    foreach ($r in 0, 0x80, 0x200, 0x280) { Regler $r; $q = '{0}, reglages {1:x}' -f $n, $r; Optimiser $q; $e = [D]::Empreinte($brut, 1MB, $taille); Dire "$q, partition : $e" }; Regler 0
    if ($n -eq 'vhd') { Deux $n 'NoDisk'; Regler 0x200; Deux "$n, defragmentation permise" "Disk$($brut -replace '\D')"; Regler 0; Abimer $n }; $null = Demonter; Disque detach $d
}
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
