# Volumes BitLocker d'essai : les creer, les verrouiller, les remplir, lire les places de leurs zones. Charge par bitlocker.ps1 et
# dechiffrer.ps1, qui donnent $V, $clair, $passe, $ou (176, ou 440 pour To Go) et $connus (evenements attendus).
# disque neuf, partition chiffree et deverrouillee ; $zones : ce que BitLocker ecrit en clair au debut de la partition
function Chiffrer($mo, $prepare = 'fs=ntfs', [switch]$Entier) {
    $script:vhd = "$W\b$mo$($prepare -replace '\W').vhdx"; "create vdisk file=$vhd maximum=$mo type=expandable", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', "format $prepare quick", 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
    try { $null = Enable-BitLocker -MountPoint $V -PasswordProtector -Password $passe -UsedSpaceOnly:(-not $Entier) -EncryptionMethod XtsAes128 -ErrorAction Stop -WarningAction SilentlyContinue } catch { Dire "Enable-BitLocker : $_" }
    for ($k = 0; $k -lt 300 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }
    $null = Chemin $vhd; $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $script:zones = @(176, 184, 192 | ForEach-Object { [BitConverter]::ToInt64($s, $_) })
    $s = [D]::Lire($brut, $debut + $zones[0], 4096); $script:zones += [BitConverter]::ToInt64($s, 56); $b = Get-BitLockerVolume $V; Test "$mo Mo, chiffre" ($b.VolumeStatus -eq 'FullyEncrypted' -and [Text.Encoding]::ASCII.GetString($s, 0, 8) -eq '-FVE-FS-') "$($b.VolumeStatus), zones $($zones -join ', ')"
}
# BitLocker To Go : le premier secteur est celui d'un petit volume FAT32 lisible, les places sont a 440, et le debut deplace du
# volume fait plusieurs Mio. C'est le format des cles USB. Rend faux si ce Windows refuse d'en creer un (Server 2025).
function ToGo($mo, $prepare = 'fs=exfat', [switch]$Entier) {
    $script:vhd = "$W\togo$mo$($prepare -replace '\W').vhdx"; "create vdisk file=$vhd maximum=$mo type=expandable", "select vdisk file=$vhd", 'attach vdisk', 'create partition primary', "format $prepare quick", 'assign letter=R' | Set-Content "$W\q.txt" -Encoding ascii; $null = diskpart /s "$W\q.txt"
    $w = Get-CimInstance -Namespace root\cimv2\Security\MicrosoftVolumeEncryption Win32_EncryptableVolume | Where-Object DriveLetter -eq $V; $e = (Invoke-CimMethod -InputObject $w -MethodName PrepareVolume -Arguments @{ DiscoveryVolumeType = 'FAT32'; ForceEncryptionType = [uint32]0 }).ReturnValue
    if ($e) { Dire ('BitLocker To Go : ce Windows refuse d en creer un, erreur {0:x}' -f $e); return $false }
    $null = Invoke-CimMethod -InputObject $w -MethodName ProtectKeyWithPassphrase -Arguments @{ FriendlyName = 'x'; PassPhrase = $clair }; $null = Invoke-CimMethod -InputObject $w -MethodName Encrypt -Arguments @{ EncryptionMethod = [uint32]6; EncryptionFlags = [uint32]$(if ($Entier) { 0 } else { 1 }) }
    for ($k = 0; $k -lt 300 -and (Get-BitLockerVolume $V).VolumeStatus -ne 'FullyEncrypted'; $k++) { Start-Sleep 1 }
    $null = Chemin $vhd; $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $script:ou = 440; $script:zones = @(440, 448, 456 | ForEach-Object { [BitConverter]::ToInt64($s, $_) }); $n = [Text.Encoding]::ASCII.GetString($s, 3, 8)
    $s = [D]::Lire($brut, $debut + $zones[0], 4096); $script:zones += [BitConverter]::ToInt64($s, 56); $script:long = 512 * [BitConverter]::ToInt32($s, 28); $b = Get-BitLockerVolume $V
    Test "To Go, chiffre" ($b.VolumeStatus -eq 'FullyEncrypted' -and $n -eq 'MSWIN4.1' -and [Text.Encoding]::ASCII.GetString($s, 0, 8) -eq '-FVE-FS-' -and $long -gt 1MB) "$($b.VolumeStatus), $n, zones $($zones -join ', '), debut deplace de $long octets"; $true
}
function Verrouiller($nom) {
    $null = Lock-BitLocker $V -ForceDismount -ErrorAction SilentlyContinue; $a = (Get-BitLockerVolume $V).LockStatus; $null = Unlock-BitLocker $V -Password $passe -ErrorAction SilentlyContinue
    for ($k = 0; $k -lt 40 -and (Format) -ne 'FATX'; $k++) { Start-Sleep -Milliseconds 250 }; Test "$nom, verrouille puis deverrouille" ($a -eq 'Locked' -and (Format) -eq 'FATX') "$a, $((Get-BitLockerVolume $V).LockStatus), $(Format)"
}
# remplit le volume ; un fichier compte seulement si tous les appels de Windows ont reussi. Un sur deux n'est jamais vide.
function Remplir($nom, $taille, $limite = 1e12) {
    $n = 0; $total = 0; $refus = @{}; $debut = Get-Date
    foreach ($t in $taille, 65536, 4096) { for ($r = 0; $r -lt 3 -and $total -lt $limite; ) {
            $x = "p$n.bin"; $n++; $o = Octets $t; try { $h = [D]::Creer("$V\$x", $false) } catch { $r++; continue }
            $e = [D]::Ajouter($h, $o); if (-not $e -and $n % 2) { $e = [D]::Vider($h) }; $c = [D]::Fermer($h); if (-not $e) { $e = $c }
            if ($e) { $refus["$e"]++; if ($e -eq 112) { $r++ }; [IO.File]::Delete("$V\$x") } else { $script:attendu[$x] = Sha $o; $total += $t } } }
    Dire "$nom : $($attendu.Count) fichiers, $total octets annonces ecrits, $((New-Object IO.DriveInfo $V).AvailableFreeSpace) libres, erreurs $(@($refus.Keys | ForEach-Object { "$_ x$($refus[$_])" }) -join ', '), $([int]((Get-Date) - $debut).TotalSeconds) s"
    Test "$nom, aucun refus" (@($refus.Keys | Where-Object { $_ -ne '112' }).Count -eq 0)
}
# les places que BitLocker donne maintenant : elles ne doivent pas avoir change, ni ses copies avoir ete remplacees
function Places($nom) {
    $debut = (Get-Partition -DriveLetter $V[0]).Offset; $s = [D]::Lire($brut, $debut, 4096); $m = @(0, 8, 16 | ForEach-Object { [BitConverter]::ToInt64($s, $ou + $_) }); $ok = 0
    foreach ($a in $m) { $c = [D]::Lire($brut, $debut + $a, 4096); if ([Text.Encoding]::ASCII.GetString($c, 0, 8) -eq '-FVE-FS-') { $ok++; $d = [BitConverter]::ToInt64($c, 56) } }; $m += $d
    Test "$nom, zones de BitLocker en place" ($ok -eq 3 -and "$m" -eq "$zones") "$ok copies, $($m -join ', ')"
    Dire "  $(@(Get-ChildItem "$V\System Volume Information" -Force -Recurse -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name) $($_.Length)" }) -join ', ')"
}
# 24615 et 24655 : BitLocker cherche ses fichiers « System Volume Information\FVE2.{identifiant} » et essaie de les creer. Ces noms ont
# 43 ou 45 caracteres, FATX s'arrete a 42 : la creation est refusee (c0000033) et ses zones restent ou elles sont, ce que Places verifie.
# 24611 (aucune copie ecrite) et tout autre evenement restent un echec.
function Messages($nom, $t) {
    Start-Sleep 2; $e = Journal $t; $n = @($e | Where-Object { ($_ -replace ' x.*') -notin $connus -and $_ -notmatch ' (24615|24655) x' }); if ($e) { Dire "  evenements : $($e -join ' ; ')" }
    Test "$nom, aucun evenement inattendu" ($n.Count -eq 0) ($n -join ' ; '); Test "$nom, volume sain" (Sain $V) "$(fsutil dirty query $V)"; Places $nom
}
function Journal($t) {
    @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $t } -ErrorAction SilentlyContinue | Where-Object { $_.ProviderName -match 'popup' -or ($_.Level -in 1, 2, 3 -and $_.ProviderName -match 'ntfs|fatx|^disk$|fve|bitlocker') } | Group-Object { "$($_.ProviderName) $($_.Id)" } | ForEach-Object { "$($_.Name) x$($_.Count) : $($_.Group[0].Message -replace '\s+', ' ')" })
}
