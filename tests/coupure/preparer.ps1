# Premier demarrage de la machine virtuelle de tests/coupure : BitLocker, driver installe avec les commandes du README, agent.
$c = New-Object IO.Ports.SerialPort 'COM1', 115200; $c.Open(); function Dit($t) { $c.WriteLine($t) }
try {
    Dit "PREPARATION $([Environment]::OSVersion.Version)"; $B = 'C:\fatx-essai'; New-Item -ItemType Directory -Force $B | Out-Null; Copy-Item "$PSScriptRoot\*" $B -Recurse -Force; Get-ChildItem $B -Recurse -File | ForEach-Object { $_.IsReadOnly = $false }
    foreach ($o in 'testsigning on', 'recoveryenabled no', 'bootstatuspolicy ignoreallfailures') { Dit "bcdedit $o : $(cmd /c "bcdedit /set {current} $o" 2>&1)" }
    $r = Install-WindowsFeature BitLocker -IncludeAllSubFeature -IncludeManagementTools; Dit "BitLocker : $($r.Success) $($r.ExitCode)"
    if (Test-Path "$B\temoin.txt") { Dit 'temoin : driver pas installe' } else {
    $t = [IO.File]::ReadAllText("$B\README.md") -replace "`r", ''; $k = $t.IndexOf('```bat', $t.IndexOf('## Installation')) + 7; Set-Location $B
    foreach ($l in $t.Substring($k, $t.IndexOf('```', $k) - $k).Trim().Split("`n") -notlike 'sc start*') { Set-Content C:\ligne.cmd "@$l" -Encoding ascii; $o = cmd /c C:\ligne.cmd 2>&1; Dit "$LASTEXITCODE $l" } }
    $null = schtasks /Create /F /TN Agent /SC ONSTART /RU SYSTEM /RL HIGHEST /TR "powershell -ExecutionPolicy Bypass -File $B\agent.ps1"; powercfg /h off
} catch { Dit "ERREUR $_" }
Dit 'PREPARE'; $c.Close(); shutdown /s /t 2
