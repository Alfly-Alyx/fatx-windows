# Un disque refuse des ecritures : ce que Windows et chaque systeme de fichiers en disent, FATX compare a NTFS, FAT32 et exFAT, avec
# les deux regles de retrait. Le refus vient de refus.sys (tests/refus), un filtre pose sur le disque virtuel.
# Machine jetable de GitHub seulement. Usage : refus.ps1
. "$PSScriptRoot\fenetres.ps1"; . "$PSScriptRoot\disque.ps1"
$V = 'R:'; $alea = New-Object Random 5; $marque = [Text.Encoding]::ASCII.GetBytes('REFUSER!')
Add-Type -TypeDefinition 'using System; using System.IO; using System.Runtime.InteropServices; public static class R {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr h, uint c, byte[] i, int il, byte[] o, int ol, out int n, IntPtr z);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    static byte[] Demander(string f, uint c, byte[] i, int l) { IntPtr h = CreateFileW(f, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) throw new IOException(f + ", erreur " + Marshal.GetLastWin32Error()); var o = new byte[l]; int n; bool ok = DeviceIoControl(h, c, i, i == null ? 0 : i.Length, o, l, out n, IntPtr.Zero); int e = Marshal.GetLastWin32Error(); CloseHandle(h); if (!ok) throw new IOException("demande " + c.ToString("x") + ", erreur " + e); return o; }
    public static int Refuser(string f, int mode) { return BitConverter.ToInt32(Demander(f, 0x80012000, BitConverter.GetBytes(mode), 4), 0); }
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool FlushFileBuffers(IntPtr h);
    // sur le volume : 0 vider, 1 verrouiller, 2 verrouiller puis demonter, 3 demonter de force
    public static string Volume(string v, int quoi) { IntPtr h = CreateFileW(@"\\.\" + v, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == (IntPtr)(-1)) return "ouvrir " + Marshal.GetLastWin32Error(); int n; string r = "";
        if (quoi == 0) r = "vider " + (FlushFileBuffers(h) ? 0 : Marshal.GetLastWin32Error()); if (quoi == 1 || quoi == 2) r = "verrouiller " + (DeviceIoControl(h, 0x90018, null, 0, null, 0, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error()); if (quoi >= 2) r += " demonter " + (DeviceIoControl(h, 0x90020, null, 0, null, 0, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error());
        CloseHandle(h); return r.Trim(); }
    public static string Retrait(string f, int usb) { byte[] h = Demander(f, 0x2D0C14, null, 8); h[6] = (byte)usb; Demander(f, 0x2DCC18, h, 0); h = Demander(f, 0x2D0C14, null, 8); return "disque retirable " + h[6]; } }'
function Signaux($t) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $t } -ErrorAction SilentlyContinue | Where-Object { $_.Id -in 26, 50, 51, 55, 57, 98, 137, 140, 141, 153 -or $_.LevelDisplayName -in 'Error', 'Warning', 'Critical' } | Group-Object ProviderName, Id | ForEach-Object { $m = "$($_.Group[-1].Message)" -replace '\s+', ' '; $p = @($_.Group | ForEach-Object { $_.Properties | Where-Object { "$($_.Value)" -match '\\|:' } | ForEach-Object { "$($_.Value)" } } | Select-Object -Unique); [pscustomobject]@{ Id = $_.Group[0].Id; Source = $_.Group[0].ProviderName; Texte = "$($_.Group[0].ProviderName) $($_.Group[0].Id) x$($_.Count) : $(if ($m) { $m.Substring(0, [Math]::Min(260, $m.Length)) }) [$($p -join ' ; ')]" } }) }
# ce qui reste apres un demontage : fichiers differents, absents ou en trop
function Reste { $null = fsutil volume dismount $V; Start-Sleep 1; $d = @(); foreach ($n in $attendu.Keys) { try { $o = [IO.File]::ReadAllBytes("$V\$n"); if ((Sha $o) -ne $attendu[$n]) { $d += "$n altere" } } catch { $d += "$n perdu" } }; if ($d) { $d -join ', ' } else { 'rien' } }
function Contenu($taille, $marquer) { $o = Octets $taille; if ($marquer) { $marque.CopyTo($o, 98304) }; , $o }
function Ecrire($n, [byte[]]$o, $vider) { $script:attendu[$n] = (Sha $o); try { $h = [D]::Creer("$V\$n", $false) } catch { return "creer $($_.Exception.InnerException.Message)" }; $e = [D]::Ajouter($h, $o); $f = $null; if ($vider) { $f = [D]::Vider($h) }; $c = [D]::Fermer($h); "ecrire $e$(if ($vider) { ", vider $f" }), fermer $c" }

Dire "$([Environment]::OSVersion.Version)"; Degager
Poser
if ($env:VERIFICATEUR) { Dire ('verificateur : ' + ((verifier.exe /volatile /flags $env:VERIFICATEUR /adddriver fatxfsd.sys fatxvol.sys 2>&1 | Where-Object { "$_".Trim() }) -join ' ')) }
foreach ($m in 'Root', 'TrustedPublisher') { certutil -addstore $m "$B\essai.cer" | Out-Null }
Copy-Item "$B\refus.sys" C:\Windows\System32\drivers\; Dire "$(sc.exe create refus type= kernel start= demand binPath= System32\drivers\refus.sys)"
$c = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'; $u = @((Get-ItemProperty $c).UpperFilters); Set-ItemProperty $c UpperFilters (@('refus') + $u) -Type MultiString; Dire "filtres des disques : $((Get-ItemProperty $c).UpperFilters -join ' ')"
$vhd = "$W\refus.vhdx"; "create vdisk file=$vhd maximum=600 type=fixed", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
$null = Chemin $vhd; Set-ItemProperty $c UpperFilters $u -Type MultiString; $pose = try { [R]::Refuser($brut, 0); $true } catch { Dire "$($_.Exception.InnerException.Message)"; $false }; Test 'filtre sur le disque virtuel' ($pose -and (Format) -eq 'NTFS') "$brut, $(Format)"
if (-not $pose) { Dire "FIN : $ko echec(s)"; exit $ko }

foreach ($usb in 0, 1) { $ms = @(); $cadence = 0; $dites = 2 - $usb; foreach ($fs in 'NTFS', 'FAT32', 'exFAT', 'FATX') {
    $nom = "$(('interne', 'usb')[$usb]), $fs"; $null = [R]::Retrait($brut, $usb)
    if ($fs -eq 'FATX') { $e = [D]::Formater("\??\$V", 'FATX') } else { $null = 'Y' | & format.com $V "/FS:$fs" /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }
    if ($e -or (Format) -ne $fs) { Test "$nom, formatage" $false "erreur $e, $(Format)"; continue }
    $script:attendu = @{}; Dire "===== $nom"; 1..3 | ForEach-Object { $null = Ecrire "avant$_.bin" (Contenu 200000) $true }
    # des donnees refusees : copie ordinaire, puis avec un vidage demande
    $t = Get-Date; Start-Sleep 1; $null = [R]::Refuser($brut, 1); $r = @(1..6 | ForEach-Object { "$_ : $(Ecrire "copie$_.bin" (Contenu 300000 ($_ -in 2, 5)) $false)" }); Dire "$nom, copie, retours : $(@($r | Select-Object -Skip 1 -First 1) -join '')"; Start-Sleep 12
    $s = @(Signaux $t); $n = [R]::Refuser($brut, 1); Dire "$nom, copie, $n ecritures refusees, signaux : $($s.Count)"; $s | ForEach-Object { Dire "    $($_.Texte)" }
    $t2 = Get-Date; Start-Sleep 1; $cv = Contenu 300000 $true; $rv = Ecrire 'vide.bin' $cv $true; Start-Sleep 4; $s2 = @(Signaux $t2); Dire "$nom, vidage demande : $rv"; $s2 | ForEach-Object { Dire "    $($_.Texte)" }
    $h = try { [D]::Creer("$V\plus-tard.bin", $false) } catch { $null }; if ($h) { $o = Contenu 300000 $true; $script:attendu['plus-tard.bin'] = 'x'; $a = [D]::Ajouter($h, $o); Start-Sleep 9; $b1 = [D]::Vider($h); $b2 = [D]::Vider($h); $null = [D]::Fermer($h); Dire "$nom, vidage demande apres l'echec de l'ecriture differee : ecrire $a, vider $b1, encore $b2" }
    $null = [R]::Refuser($brut, 0); $perdu = Reste; Dire "$nom, apres remontage, differents : $perdu"
    $x = try { [IO.File]::ReadAllBytes("$V\vide.bin") } catch { $null }; if ($null -ne $x) { $z = 0; while ($z -lt $x.Length -and $x[$z] -eq $cv[$z]) { $z++ }; Dire "$nom, vide.bin : $($x.Length) octets, justes jusqu'a $z" }
    # interne : Windows garde les donnees et recommence, sans rien dire ; usb : le programme recoit l'erreur. FATX doit faire de meme
    $su = "$(@($s | Where-Object { $_.Id -in 26, 50 }).Count -gt 0) $("$r" -match 'ecrire [1-9]') $("$perdu" -match 'copie')"; if ($fs -ne 'FATX') { $ms += "$su" } else { Test "$nom, copie refusee, comme les trois autres" ($su -in $ms -or $su -like 'True*') "$su ; $($ms -join ' / ')"; # l'ecriture deja refusee au programme (usb) : rien n'a ete accepte, le vidage peut reussir, comme pour FAT32 et exFAT
        Test "$nom, FlushFileBuffers rend l'erreur" (($rv -match 'vider [1-9]' -or $rv -match 'ecrire [1-9]') -and ($b1 -ne 0 -or $a -ne 0)) "$rv ; ecrire $a, vider $b1" }
    # simple copie, fichier ferme, puis le volume est vide, verrouille ou demonte aussitot, le disque refusant toujours les donnees
    foreach ($q in 0..3) {
        $quoi = ('vidage du volume', 'verrouillage', 'verrouillage et demontage', 'demontage force')[$q]; $script:attendu = @{}; $null = [R]::Refuser($brut, 1); $t = Get-Date; Start-Sleep 1; $r = Ecrire "volume$q.bin" (Contenu 300000 $true) $false; $o = [R]::Volume($V, $q); Start-Sleep 5
        $s = @(Signaux $t); $n = [R]::Refuser($brut, 0); $perdu = Reste; Dire "$nom, $quoi : $r ; $o ; $n ecritures refusees, signaux : $($s.Count), perdus apres remontage : $perdu"; $s | ForEach-Object { Dire "    $($_.Texte)" }
        if ($fs -eq 'FATX') { Test "$nom, $quoi, perte dite" ($perdu -eq 'rien' -or "$r $o" -match '(ecrire|vider|verrouiller|demonter) [1-9]' -or @($s | Where-Object { $_.Id -in 26, 50 }).Count -gt 0) }
    }
    # refus passager : un fichier vient d'etre ferme, un programme verrouille le volume, renomme le dossier ou lit le fichier sans cache, puis le disque accepte de nouveau. Rien ne doit etre jete
    if ($fs -in 'NTFS', 'FATX') { foreach ($q in 0..2) {
        $quoi = ('verrouillage', 'dossier renomme', 'lecture sans cache par un autre programme')[$q]; $script:attendu = @{}; $null = [IO.Directory]::CreateDirectory("$V\dos$q"); Start-Sleep 2; $t = Get-Date; Start-Sleep 1; $null = [R]::Refuser($brut, 1); $r = Ecrire "dos$q\passager.bin" (Contenu 300000 $true) $false
        $o = if ($q -eq 0) { [R]::Volume($V, 1) } elseif ($q -eq 1) { try { [IO.Directory]::Move("$V\dos$q", "$V\neuf$q"); $script:attendu["neuf$q\passager.bin"] = $script:attendu["dos$q\passager.bin"]; $script:attendu.Remove("dos$q\passager.bin"); 'renomme' } catch { "$($_.Exception.InnerException.Message)" } } else { try { $x = New-Object IO.FileStream "$V\dos$q\passager.bin", ([IO.FileMode]::Open), ([IO.FileAccess]::Read), ([IO.FileShare]::ReadWrite), 4096, ([Enum]::ToObject([IO.FileOptions], 0x20000000)); $z = New-Object byte[] 4096; $k = $x.Read($z, 0, 4096); $x.Dispose(); "lu $k" } catch { "lecture : $($_.Exception.GetBaseException().Message)" } }
        $n = [R]::Refuser($brut, 0); Start-Sleep 8; $s = @(Signaux $t); $perdu = Reste; Dire "$nom, refus passager, $quoi : $r ; $o ; $n ecritures refusees, signaux : $($s.Count), perdus apres remontage : $perdu"; $s | ForEach-Object { Dire "    $($_.Texte)" }
        if ($fs -eq 'FATX') { Test "$nom, refus passager, $quoi, rien de jete" ($perdu -eq 'rien' -or ($usb -and "$r" -match '(ecrire|fermer) [1-9]')) "$perdu, $n refus" }
    } }
    # ecriture sans cache par un autre programme, sur une place dont le cache n'a pas pu etre ecrit : acceptee, elle ne doit pas etre recouverte ensuite par l'ancien contenu
    if ($fs -in 'NTFS', 'FATX') { foreach ($q in 1..4) { $script:attendu = @{}; $a = Contenu 300000 $true; $b = Octets 65536; $x = $null; $null = [R]::Refuser($brut, 1); $r = Ecrire "direct$q.bin" $a $false
        $o = try { $x = New-Object IO.FileStream "$V\direct$q.bin", ([IO.FileMode]::Open), ([IO.FileAccess]::ReadWrite), ([IO.FileShare]::ReadWrite), 4096, ([Enum]::ToObject([IO.FileOptions], [int]0x20000000 -bor -2147483648)); $null = $x.Seek(65536, 'Begin'); $x.Write($b, 0, 65536); $x.Flush(); 'acceptee' } catch { "refusee, erreur $($_.Exception.GetBaseException().HResult -band 0xFFFF) : $($_.Exception.GetBaseException().Message)" } finally { if ($x) { try { $x.Dispose() } catch { } } }
        $n = [R]::Refuser($brut, 0); Start-Sleep 8; $null = fsutil volume dismount $V; Start-Sleep 1; $z = try { [IO.File]::ReadAllBytes("$V\direct$q.bin") } catch { New-Object byte[] 0 }; $neuf = 0; $vieux = 0; $faux = 0
        for ($k = 0; $k -lt $a.Length; $k += 512) { $l = [Math]::Min(512, $a.Length - $k); $h = if ($z.Length -ge $k + $l) { [BitConverter]::ToString($z, $k, $l) } else { '' }; if ($k -ge 65536 -and $k -lt 131072) { if ($h -eq [BitConverter]::ToString($b, $k - 65536, $l)) { $neuf++; continue }; if ($h -eq [BitConverter]::ToString($a, $k, $l)) { $vieux++; continue } } elseif ($h -eq [BitConverter]::ToString($a, $k, $l)) { continue }; $faux++ }
        $d = "$r ; ecriture sans cache $o ; $n refus ; secteurs neufs $neuf, anciens $vieux, faux $faux"; Dire "$nom, ecriture sans cache recouverte, passage $q : $d"
        if ($fs -eq 'FATX' -and -not ($usb -and $r -match '(ecrire|fermer) [1-9]')) { Test "$nom, ecriture sans cache pas recouverte, passage $q" ($faux -eq 0 -and $o -notmatch 'erreur 87 ' -and ($o -ne 'acceptee' -or $vieux -eq 0)) $d }
    } }
    # fichier deja sur le disque, reecrit avec le cache : Windows abandonne la page refusee. Une lecture sans cache, avant tout vidage, rend le nouveau contenu ou une erreur, jamais l'ancien ; une ecriture immediate (passage 3) ne repond pas qu'elle a reussi
    if ($fs -in 'NTFS', 'FATX') { foreach ($q in 1..3) { $script:attendu = @{}; $a = Octets 307200; $b = Contenu 307200 $true; $r = Ecrire "ancien$q.bin" $a $true; $x = $null; $y = $null; $t = Get-Date; Start-Sleep 1; $null = [R]::Refuser($brut, 1)
        $o = try { $x = New-Object IO.FileStream "$V\ancien$q.bin", ([IO.FileMode]::Open), ([IO.FileAccess]::ReadWrite), ([IO.FileShare]::ReadWrite), 4096, ([Enum]::ToObject([IO.FileOptions], $(if ($q -eq 3) { -2147483648 } else { 0 }))); $x.Write($b, 0, 307200); $x.Flush(); 'acceptee' } catch { "refusee, erreur $($_.Exception.GetBaseException().HResult -band 0xFFFF)" }
        Start-Sleep 12; $n = [R]::Refuser($brut, 0); $neuf = 0; $vieux = 0; $err = 0; $faux = 0; $z = New-Object byte[] 4096
        try { $y = New-Object IO.FileStream "$V\ancien$q.bin", ([IO.FileMode]::Open), ([IO.FileAccess]::Read), ([IO.FileShare]::ReadWrite), 4096, ([Enum]::ToObject([IO.FileOptions], 0x20000000)) } catch { Dire "    ouverture sans cache : $($_.Exception.GetBaseException().Message)" }
        for ($k = 0; $y -and $k -lt 307200; $k += 4096) { try { $null = $y.Seek($k, 'Begin'); $l = $y.Read($z, 0, 4096) } catch { $err++; continue }; $h = [BitConverter]::ToString($z, 0, $l); if ($h -eq [BitConverter]::ToString($b, $k, 4096)) { $neuf++ } elseif ($h -eq [BitConverter]::ToString($a, $k, 4096)) { $vieux++ } else { $faux++ } }
        foreach ($h in $y, $x) { if ($h) { try { $h.Dispose() } catch { } } }; $s = @(Signaux $t); $d = "ecriture $o ; $n refus ; lecture sans cache : pages neuves $neuf, anciennes $vieux, erreurs $err, autres $faux ; signaux $($s.Count)"; Dire "$nom, ancien contenu, passage $q : $d"
        if ($fs -eq 'FATX') { Test "$nom, ancien contenu jamais rendu sans erreur, passage $q" ($y -and $n -gt 0 -and $faux -eq 0 -and ($o -ne 'acceptee' -or $vieux -eq 0)) $d; if ($q -eq 3) { Test "$nom, ecriture immediate refusee dite" ($o -ne 'acceptee') $d } }
    } }
    # disque en lecture seule pendant la copie : cadence des nouvelles tentatives et nombre d'annonces par fichier, demontage compris. Interne : NTFS deux (ecriture differee, puis demontage), mais une seule quand le disque lui refuse aussi le demontage (code 19) ; FAT32 et exFAT une
    $script:attendu = @{}; 1..3 | ForEach-Object { $null = Ecrire "seul$_.bin" (Contenu 300000) $true }; $t = Get-Date; Start-Sleep 1; $r = @(1..3 | ForEach-Object { $h = try { [D]::Creer("$V\seul$_.bin", $false) } catch { $null }; if (-not $h) { return 'creation refusee' }; $e = [D]::Ajouter($h, (Contenu 300000)); if ($_ -eq 1) { $null = [R]::Refuser($brut, 3) }; $e = "$e $([D]::Ajouter($h, (Contenu 300000)))"; "ecrire $e, fermer $([D]::Fermer($h))" })
    Start-Sleep 12; $n1 = [R]::Refuser($brut, 3); Start-Sleep 12; $n2 = [R]::Refuser($brut, 3); $o = [R]::Volume($V, 3); Start-Sleep 6; $null = [R]::Refuser($brut, 0); $s = @(Signaux $t); $lost = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $t; Id = 50, 140, 141 } -ErrorAction SilentlyContinue)
    $fois = @(1..3 | ForEach-Object { $x = "seul$_.bin"; @($lost | Where-Object { "$($_.Message) $(@($_.Properties | ForEach-Object { $_.Value }) -join ' ')" -match $x }).Count }); Dire "$nom, lecture seule : $($r -join ' / ') ; $n1 puis $n2 ecritures refusees en 12 s ; $o ; annonces par fichier : $($fois -join ' ') ; perdus : $(Reste)"; $s | ForEach-Object { Dire "    $($_.Texte)" }
    if ($fs -ne 'FATX') { $cadence = [Math]::Max([int]$cadence, $n2); $dites = [Math]::Max($dites, ($fois | Measure-Object -Maximum).Maximum) } else { Test "$nom, lecture seule, tentatives espacees" ($n2 -le 2 * $cadence + 10) "$n2, au plus $cadence pour les trois autres"; Test "$nom, lecture seule, pas plus d'annonces par fichier que les trois autres" (@($fois | Where-Object { $_ -gt $dites }).Count -eq 0) "$($fois -join ' '), au plus $dites" }
    # tout est refuse, noms et table compris
    $script:attendu = @{}; 1..3 | ForEach-Object { $null = Ecrire "encore$_.bin" (Contenu 200000) $true }; $t = Get-Date; Start-Sleep 1; $null = [R]::Refuser($brut, 2); $r = @(1..3 | ForEach-Object { Ecrire "tout$_.bin" (Contenu 100000) $false }); try { [IO.File]::Delete("$V\encore1.bin"); $e = 'accepte' } catch { $e = "$($_.Exception.InnerException.Message)" }
    Dire "$nom, tout refuse, retours : $($r -join ' / ') ; effacer : $e"; Start-Sleep 12; $s = @(Signaux $t); $n = [R]::Refuser($brut, 0); Dire "$nom, tout refuse, $n ecritures refusees, signaux : $($s.Count)"; $s | ForEach-Object { Dire "    $($_.Texte)" }
    if ($fs -eq 'FATX') { Test "$nom, noms refuses signales" (@($s | Where-Object { $_.Id -in 26, 50 }).Count -gt 0 -or ($r -join '') -match 'fermer [1-9]|creer') }
    Start-Sleep 3; Dire "$nom, disque de nouveau bon, apres remontage, differents : $(Reste)"; if ($fs -eq 'FATX') { Verifier $nom }
} }
# petits fichiers ecrits puis fermes, disque detache aussitot par diskpart : combien restent
Dire '===== detache aussitot'
foreach ($usb in 0, 1) { $ms = @(); foreach ($fs in 'NTFS', 'FAT32', 'exFAT', 'FATX') {
    $nom = "$(('interne', 'usb')[$usb]), $fs, detache aussitot"; $null = Chemin $vhd; try { $null = [R]::Retrait($brut, $usb) } catch { Dire "  $($_.Exception.InnerException.Message)" }
    if ($fs -eq 'FATX') { $e = [D]::Formater("\??\$V", 'FATX') } else { $null = 'Y' | & format.com $V "/FS:$fs" /Q /Y /V:x 2>&1; $e = $LASTEXITCODE }
    if ($e -or (Format) -ne $fs) { Test "$nom, formatage" $false "erreur $e, $(Format)"; continue }
    $null = [IO.Directory]::GetFiles("$V\"); Start-Sleep 5; "select vdisk file=$vhd", 'detach vdisk' | Set-Content "$W\q.txt" -Encoding ascii; $h = [Diagnostics.Stopwatch]::StartNew(); 1..5 | ForEach-Object { [IO.File]::WriteAllBytes("$V\vite$_.bin", (Octets 30000)) }; $null = diskpart /s "$W\q.txt"; $m = $h.ElapsedMilliseconds
    Start-Sleep 2; Disque attach $vhd; for ($k = 0; $k -lt 60 -and (Format) -ne $fs; $k++) { Start-Sleep -Milliseconds 250 }; $n = @(1..5 | Where-Object { try { ([IO.FileInfo]"$V\vite$_.bin").Length -eq 30000 } catch { $false } }).Count; Dire "$nom : $n fichiers sur 5, detache en $m ms"
    if ($fs -ne 'FATX') { $ms += $n } else { Test "$nom, comme les trois autres" ($n -ge ($ms | Measure-Object -Minimum).Minimum) "$n ; $($ms -join ' / ')" }
} }
Disque detach $vhd; $null = sc.exe delete refus; Get-Content C:\Windows\Logs\FATX\fatxfsd.log -Tail 60 -ErrorAction SilentlyContinue | ForEach-Object { Dire "  $_" }
Dire "FIN : $ko echec(s)"; New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null; Start-Sleep 3; exit $ko
