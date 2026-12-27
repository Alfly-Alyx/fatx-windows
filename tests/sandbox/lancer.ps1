# A lancer sur le PC hote : ouvre un Bac a sable sans reseau et attend le resultat (40 min au plus).
$ici = Split-Path -Parent $MyInvocation.MyCommand.Path
$s = Join-Path $ici 'sortie'; New-Item -ItemType Directory -Force $s | Out-Null
if (Get-Process WindowsSandbox*, vmmemWindowsSandbox -ErrorAction SilentlyContinue) { throw 'Un Bac a sable est deja ouvert : fermez-le avant de lancer cet essai.' }
Get-ChildItem $s -File | Where-Object Name -in 'FIN.txt', 'journal.txt', 'driver.log', 'driver.log.1' | Remove-Item
$w = Join-Path $ici 'fatx.wsb'
@"
<Configuration>
  <Networking>Disable</Networking><VGpu>Disable</VGpu><ClipboardRedirection>Disable</ClipboardRedirection>
  <MappedFolders>
    <MappedFolder><HostFolder>$ici\programmes</HostFolder><SandboxFolder>C:\fatx-essai</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$s</HostFolder><SandboxFolder>C:\sortie</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder>
  </MappedFolders>
  <LogonCommand><Command>powershell -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\fatx-essai\essai.ps1</Command></LogonCommand>
</Configuration>
"@ | Set-Content $w -Encoding utf8
Start-Process $w
for ($i = 0; $i -lt 480 -and -not (Test-Path "$s\FIN.txt"); $i++) { Start-Sleep 5 }
if (Test-Path "$s\journal.txt") { Get-Content "$s\journal.txt" -Encoding utf8 } else { 'aucun journal : le Bac a sable n''a pas execute le script' }
