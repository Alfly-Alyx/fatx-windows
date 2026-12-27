# Machine d'essai de GitHub seulement. Un ecran bleu y detruit le journal de la tache : celui-ci est donc recopie
# chaque seconde dans une verification (« check run ») du depot, avec la fin du journal des drivers.
param($Depot, $Commit)
$ErrorActionPreference = 'SilentlyContinue'; [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
$h = @{ Authorization = "Bearer $env:JETON"; Accept = 'application/vnd.github+json' }; $u = "https://api.github.com/repos/$Depot/check-runs"
function Envoyer($m, $u, $o) { Invoke-RestMethod -Method $m -Uri $u -Headers $h -ContentType 'application/json; charset=utf-8' -Body ([Text.Encoding]::UTF8.GetBytes(($o | ConvertTo-Json -Depth 5))) -TimeoutSec 10 }
function Fin($f, $n) {
    try { $s = [IO.File]::Open($f, 'Open', 'Read', 'ReadWrite, Delete') } catch { return '' }
    $n = [Math]::Min($n, $s.Length); $null = $s.Seek(-$n, 'End'); $b = New-Object byte[] $n; $n = $s.Read($b, 0, $n); $s.Dispose(); return [Text.Encoding]::UTF8.GetString($b, 0, $n)
}
$id = (Envoyer Post $u @{ name = 'journal'; head_sha = $Commit; status = 'in_progress' }).id; $avant = ''; $envois = 0
while ($envois -lt 700) {
    $fini = Test-Path C:\sortie\FIN.txt
    $j = Fin 'C:\sortie\journal.txt' 28000; $d = Fin 'C:\sortie\driver.log' 28000; $t = "$($j.Length) $($d.Length) $(if ($d.Length -gt 200) { $d.Substring($d.Length - 200) }) $(if ($j.Length -gt 200) { $j.Substring($j.Length - 200) })"
    if ($t -ne $avant -or $fini) {
        $o = @{ output = @{ title = 'Journal'; summary = "envoi $envois, $(Get-Date -Format HH:mm:ss)"; text = "$j`n=====`n$d" } }
        if ($fini) { $o.status = 'completed'; $o.conclusion = 'neutral' }
        $null = Envoyer Patch "$u/$id" $o; $avant = $t; $envois++
    }
    if ($fini) { break }
    Start-Sleep -Milliseconds 700
}
