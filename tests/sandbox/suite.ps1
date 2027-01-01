# Plusieurs essais a la suite sur une meme machine de GitHub, chacun dans son programme et avec son propre journal recopie (suivi.ps1).
# Un essai qui echoue n'arrete pas les suivants. Un blocage ou un ecran bleu, si : la machine ne revient pas, et le resume, envoye apres
# chaque essai, dit ce qui reste a relancer. Usage : suite.ps1 depot commit systeme essai1+essai2+...
param($Depot, $Commit, $Systeme, $Essais)
$ErrorActionPreference = 'Continue'; [Net.ServicePointManager]::SecurityProtocol = 'Tls12'; $jeton = $env:JETON; $liste = $Essais.Split('+'); $bilan = @(); $total = 0
$h = @{ Authorization = "Bearer $jeton"; Accept = 'application/vnd.github+json' }; $u = "https://api.github.com/repositories/$Depot/check-runs"; $id = $null
function Resume($reste, $fini) {
    $t = ($bilan + ($reste | ForEach-Object { "pas encore lance : $_" })) -join "`n"; $o = @{ output = @{ title = 'Resume'; summary = "$($bilan.Count) sur $($liste.Count)"; text = $t } }; if ($fini) { $o.status = 'completed'; $o.conclusion = 'neutral' }; if (-not $id) { $o.name = "suite $Systeme $Essais"; $o.head_sha = $Commit; if (-not $fini) { $o.status = 'in_progress' } }
    try { $r = Invoke-RestMethod -Method $(if ($id) { 'Patch' } else { 'Post' }) -Uri $(if ($id) { "$u/$id" } else { $u }) -Headers $h -ContentType 'application/json; charset=utf-8' -Body ([Text.Encoding]::UTF8.GetBytes(($o | ConvertTo-Json -Depth 5))) -TimeoutSec 20; if (-not $id) { $script:id = $r.id } } catch { Write-Host "resume pas envoye : $_" }
}
Resume $liste $false
for ($k = 0; $k -lt $liste.Count; $k++) {
    $e = $liste[$k]; Write-Host "===== $e ($($k + 1) sur $($liste.Count))"; $debut = Get-Date
    Get-ChildItem C:\sortie -File -ErrorAction SilentlyContinue | Remove-Item -Force; if (Test-Path C:\essai) { Get-ChildItem C:\essai | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue }
    $env:JETON = $jeton; $s = Start-Process powershell -WindowStyle Hidden -PassThru -ArgumentList "-ExecutionPolicy Bypass -File C:\fatx-essai\suivi.ps1 $Depot $Commit `"journal $e $Systeme`""; Remove-Item Env:JETON
    $p = Start-Process powershell -NoNewWindow -PassThru -ArgumentList "-ExecutionPolicy Bypass -File C:\fatx-essai\$e.ps1"; $null = $p.Handle
    # FIGE.txt : 100 secondes sans rien ecrire, les piles sont relevees ; l'essai peut encore finir, 15 minutes lui sont laissees
    $n = 0; while (-not $p.WaitForExit(5000) -and $n -lt 180) { if (Test-Path C:\sortie\FIGE.txt) { $n++ } }
    $fige = -not $p.HasExited; $code = if ($fige) { 'bloque' } else { $p.ExitCode }; if ($code -ne 0) { $total++ }
    $bilan += "$e : $(if ($code -eq 0) { 'reussi' } elseif ($fige) { 'bloque' } else { "echec, code $code" }), $([int]((Get-Date) - $debut).TotalMinutes) minutes"; Write-Host "===== $($bilan[-1])"
    $reste = @($liste | Select-Object -Skip ($k + 1)); if ($fige) { Resume $reste $true; $null = $s.WaitForExit(600000); break }; Resume $reste ($reste.Count -eq 0)
    if (-not (Test-Path C:\sortie\FIN.txt)) { New-Item C:\sortie\FIN.txt -ItemType File -Force | Out-Null }; $null = $s.WaitForExit(30000)
}
Write-Host ($bilan -join "`n"); if ($fige) { Write-Host "pas lances : $($reste -join ', ')" }; exit $total
