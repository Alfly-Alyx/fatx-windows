# Machine d'essai de GitHub seulement. Un ecran bleu y detruit le journal de la tache : celui-ci est donc recopie
# chaque seconde dans une verification (« check run ») du depot, avec la fin du journal des drivers. Si l'essai
# n'avance plus, l'etat du noyau est enregistre et les piles des threads arretes dans les drivers sont ajoutees.
param($Depot, $Commit, $Nom = 'journal')
$ErrorActionPreference = 'SilentlyContinue'; [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
function Journal { if (Test-Path C:\sortie\driver.log) { 'C:\sortie\driver.log' } else { "$env:SystemRoot\Logs\FATX\fatxfsd.log" } }      # seul essai.ps1 le deplace
$h = @{ Authorization = "Bearer $env:JETON"; Accept = 'application/vnd.github+json' }; $u = "https://api.github.com/repositories/$Depot/check-runs"
function Envoyer($m, $u, $o) { Invoke-RestMethod -Method $m -Uri $u -Headers $h -ContentType 'application/json; charset=utf-8' -Body ([Text.Encoding]::UTF8.GetBytes(($o | ConvertTo-Json -Depth 5))) -TimeoutSec 10 }
function Fin($f, $n) {
    try { $s = [IO.File]::Open($f, 'Open', 'Read', 'ReadWrite, Delete') } catch { return '' }
    $n = [Math]::Min($n, $s.Length); $null = $s.Seek(-$n, 'End'); $b = New-Object byte[] $n; $n = $s.Read($b, 0, $n); $s.Dispose(); return [Text.Encoding]::UTF8.GetString($b, 0, $n)
}
Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class Vidage {
    [StructLayout(LayoutKind.Sequential)] struct Demande { public uint version, code; public IntPtr p1, p2, p3, p4, fichier, annuler; public uint options, pages; }
    [DllImport("ntdll.dll")] static extern int NtSystemDebugControl(int c, ref Demande d, int n, IntPtr o, int l, out int r);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string f, uint a, uint s, IntPtr x, uint c, uint o, IntPtr t);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static int Creer(string f) { var d = new Demande { version = 1, code = 0x161 }; int r; d.fichier = CreateFileW(f, 0xC0000000, 0, IntPtr.Zero, 2, 0xA0000000, IntPtr.Zero); int s = NtSystemDebugControl(37, ref d, Marshal.SizeOf(d), IntPtr.Zero, 0, out r); CloseHandle(d.fichier); return s; } }'
# demandes commencees et jamais terminees, dans tout le journal des drivers
function EnCours {
    $o = @{}; $s = New-Object IO.StreamReader ([IO.File]::Open((Journal), 'Open', 'Read', 'ReadWrite, Delete'))
    while ($null -ne ($l = $s.ReadLine())) { if ($l -match '\] (\d+) debut ') { $o[$Matches[1]] = $l } elseif ($l -match '\] (\d+) fin ') { $o.Remove($Matches[1]) } }
    $s.Dispose(); return ($o.Values | Sort-Object | Select-Object -Last 40) -join "`n"
}
function Piles {
    [Diagnostics.Process]::EnterDebugMode(); $v = 'C:\vidage.dmp'; $r = '{0:x8}' -f [Vidage]::Creer($v); $t = "vidage : $r, $((Get-Item $v).Length) octets`n"
    $c = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe', 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\kd.exe' | Select-Object -Last 1; if (-not $c) { return "$t debogueur absent" }
    $q = Start-Process $c.FullName -ArgumentList "-z $v -y C:\fatx-essai;srv*C:\symboles*https://msdl.microsoft.com/download/symbols -logo C:\sortie\piles.txt -c `"!stacks 2 fatxfsd; .echo ====; !stacks 2 fatxvol; .echo ====; !locks; q`"" -PassThru -WindowStyle Hidden
    if (-not $q.WaitForExit(240000)) { $q.Kill() }; return $t + (Get-Content C:\sortie\piles.txt -Raw)
}
# apres un ecran bleu, la machine redemarre : une tache de demarrage envoie alors le code d'arret et la pile
Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl -Name AutoReboot -Value 1; Get-CimInstance Win32_OSRecoveryConfiguration | Set-CimInstance -Property @{ DebugInfoType = 2; AutoReboot = $true }
"$Depot`n$Commit`n$Nom`n$env:JETON" | Set-Content C:\fatx-essai\redemarrage.txt
schtasks /Create /F /RU SYSTEM /RL HIGHEST /SC ONSTART /TN essai-ecran-bleu /TR 'powershell -ExecutionPolicy Bypass -File C:\fatx-essai\ecran-bleu.ps1' | Out-Null
$id = (Envoyer Post $u @{ name = $Nom; head_sha = $Commit; status = 'in_progress' }).id; $avant = ''; $envois = 0; $fige = ''
while ($envois -lt 700) {
    $fini = Test-Path C:\sortie\FIN.txt
    $j = Fin 'C:\sortie\journal.txt' 28000; $d = Fin (Journal) 28000; $t = "$($j.Length) $($d.Length) $(if ($d.Length -gt 200) { $d.Substring($d.Length - 200) }) $(if ($j.Length -gt 200) { $j.Substring($j.Length - 200) })"
    if ($t -ne $avant -or $fini) {
        $o = @{ output = @{ title = 'Journal'; summary = "envoi $envois, $(Get-Date -Format HH:mm:ss)"; text = "$j`n=====`n$d" } }
        if ($fini) { $o.status = 'completed'; $o.conclusion = 'neutral' }
        $null = Envoyer Patch "$u/$id" $o; $avant = $t; $envois++
    }
    if ($fini -or $fige) { break }
    if ((Get-Item C:\sortie\journal.txt).LastWriteTime -lt (Get-Date).AddSeconds($(if ($env:PAS -eq 'true' -or $env:LONG) { -420 } else { -100 }))) {
        $fige = "FIGE`n$(EnCours)`n"; $null = Envoyer Patch "$u/$id" @{ output = @{ title = 'Fige'; summary = 'demandes en cours'; text = "$j`n=====`n$fige" } }
        $fige += Piles; $n = 0
        # une verification par tranche de 60 000 caracteres
        for ($i = 0; $i -lt $fige.Length -and $n -lt 8; $i += 60000) { $n++; $null = Envoyer Post $u @{ name = "$Nom, piles $n"; head_sha = $Commit; status = 'completed'; conclusion = 'neutral'; output = @{ title = 'Piles'; summary = 'piles'; text = $fige.Substring($i, [Math]::Min(60000, $fige.Length - $i)) } } }
        Set-Content C:\sortie\FIGE.txt 1; break
    }
    Start-Sleep -Milliseconds 700
}
