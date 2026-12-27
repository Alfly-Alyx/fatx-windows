# Machine d'essai de GitHub seulement : lance au redemarrage qui suit un ecran bleu, voir suivi.ps1.
$ErrorActionPreference = 'SilentlyContinue'; [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
$Depot, $Commit, $Nom, $jeton = Get-Content C:\fatx-essai\redemarrage.txt; $h = @{ Authorization = "Bearer $jeton"; Accept = 'application/vnd.github+json' }
function Envoyer($n, $t) { for ($i = 0; $i -lt 20; $i++) { try { $null = Invoke-RestMethod -Method Post -Uri "https://api.github.com/repositories/$Depot/check-runs" -Headers $h -ContentType 'application/json; charset=utf-8' -ErrorAction Stop -Body ([Text.Encoding]::UTF8.GetBytes((@{ name = "$Nom, $n"; head_sha = $Commit; status = 'completed'; conclusion = 'neutral'; output = @{ title = $n; summary = $n; text = $t.Substring(0, [Math]::Min(60000, $t.Length)) } } | ConvertTo-Json -Depth 5))); return } catch { Start-Sleep 5 } } }
$t = 'demarre ' + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime + "`n"
foreach ($e in Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 41, 1001, 6008 } -MaxEvents 6) { $t += "$($e.TimeCreated) $($e.ProviderName) $($e.Id) $($e.Message)`n"; if ($e.Id -eq 41) { $t += ((([xml]$e.ToXml()).Event.EventData.Data | ForEach-Object { "$($_.Name)=$($_.'#text')" }) -join ' ') + "`n" } }
$v = @(Get-ChildItem C:\Windows\Minidump\*.dmp, C:\Windows\MEMORY.DMP); $t += "vidages : $($v.FullName -join ' ')`n===== fin du journal`n" + ((Get-Content C:\sortie\journal.txt -Encoding UTF8 -Tail 8) -join "`n") + "`n" + ((Get-Content C:\sortie\driver.log -Encoding UTF8 -Tail 60) -join "`n")
Envoyer 'ecran bleu' $t
$c = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe'
foreach ($d in $v | Select-Object -First 2) {
    $q = Start-Process $c.FullName -ArgumentList "-z $($d.FullName) -y C:\fatx-essai;srv*C:\symboles*https://msdl.microsoft.com/download/symbols -logo C:\sortie\analyse.txt -c `"!analyze -v; .echo ====; k 60; q`"" -PassThru -WindowStyle Hidden
    if (-not $q.WaitForExit(300000)) { $q.Kill() }; Envoyer "analyse $($d.Name)" ((Get-Content C:\sortie\analyse.txt -Raw) -replace '(?s)^.*?Bugcheck Analysis', 'Analyse')
}
