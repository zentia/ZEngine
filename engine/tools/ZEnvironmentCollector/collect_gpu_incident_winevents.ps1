<#
.SYNOPSIS
    Collect FULL Windows event logs and LiveKernelReports dumps around a GPU incident.

.WHEN TO USE
    ZEnvironmentCollector / WindowsEnvironmentCheck packages export only a
    rule-filtered, redacted subset and never include LiveKernelReports dumps.
    When a crash/hang needs system-side evidence (TDR, device removal, WER),
    run this script ON THE INCIDENT MACHINE, then bring the output folder back.

.USAGE (run in an ELEVATED PowerShell 5.1 on the incident machine)
    powershell -ExecutionPolicy Bypass -File collect_gpu_incident_winevents.ps1 `
        -Start "2026-11-24 11:20:00" -End "2026-11-24 11:45:00" `
        -OutDir "C:\Temp\OSGame_GPU_1124"

.NOTES
    - Start/End are INCIDENT MACHINE LOCAL TIME (the script records its time zone).
      Convert first if the machine is not UTC+8.
    - Exports ALL System + Application events in the window (no rule filtering),
      plus a keyword hit list for GPU/TDR/WER related providers.
    - Copies nearby LiveKernelReports *.dmp (WATCHDOG etc.) into OutDir\dumps;
      originals are never modified or deleted.
    - Re-entrant: all params are overridable, so it can be reused for other cases.
    - ASCII only on purpose: PowerShell 5.1 reads BOM-less .ps1 as ANSI.
    - Ships with ZEnvironmentCollector: the install rule places this file next
      to the exe in the distribution folder, so the whole folder can be handed
      to the incident machine. Default window comes from the 2026-11-24 OSGame
      GPU HANG case; override -Start/-End for other incidents.
#>
[CmdletBinding()]
param(
    [string]$Start = '2026-11-24 11:20:00',
    [string]$End   = '2026-11-24 11:45:00',
    [string]$OutDir = '',
    [switch]$NoCopyDumps
)

$ErrorActionPreference = 'Stop'
$fmt = 'yyyy-MM-dd HH:mm:ss'
$ci = [Globalization.CultureInfo]::InvariantCulture
try {
    $startDt = [datetime]::ParseExact($Start, $fmt, $ci)
    $endDt   = [datetime]::ParseExact($End,   $fmt, $ci)
} catch {
    Write-Output "ERROR: Start/End must be '$fmt'. $($_.Exception.Message)"
    exit 2
}
if ($endDt -le $startDt) { Write-Output 'ERROR: End must be after Start.'; exit 2 }

if ([string]::IsNullOrWhiteSpace($OutDir)) {
    $OutDir = Join-Path $env:TEMP ('OSGame_GPU_Incident_' + (Get-Date -Format 'yyyyMMdd_HHmmss'))
}
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$dumpsDir = Join-Path $OutDir 'dumps'
New-Item -ItemType Directory -Path $dumpsDir -Force | Out-Null

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
$isAdmin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

# ---- 1. Machine identity (guards against collecting from the WRONG machine) ----
$cs  = Get-CimInstance Win32_ComputerSystem
$os  = Get-CimInstance Win32_OperatingSystem
$cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
$gpu = @(Get-CimInstance Win32_VideoController)
$tz  = Get-TimeZone
$info = @()
$info += 'OSGame GPU incident evidence collector'
$info += 'CollectedAt=' + (Get-Date -Format $fmt)
$info += 'WindowLocal=' + $Start + ' .. ' + $End
$info += 'User=' + $env:USERNAME
$info += 'Computer=' + $env:COMPUTERNAME
$info += 'Manufacturer=' + $cs.Manufacturer
$info += 'Model=' + $cs.Model
$info += 'CPU=' + $cpu.Name
$info += 'OS=' + $os.Caption + ' Build=' + $os.BuildNumber
$info += 'TimeZone=' + $tz.Id + ' UtcOffset=' + $tz.BaseUtcOffset.ToString()
$info += 'LastBoot=' + $os.LastBootUpTime.ToString($fmt)
$info += 'Elevated=' + $isAdmin
foreach ($g in $gpu) { $info += 'GPU=' + $g.Name + ' Driver=' + $g.DriverVersion + ' VRAM=' + $g.AdapterRAM }
$info | Out-File -FilePath (Join-Path $OutDir 'machine_info.txt') -Encoding utf8
Write-Output ('[INFO] Machine: ' + $cs.Manufacturer + ' / ' + $cs.Model + ' / ' + $cpu.Name)
Write-Output ('[INFO] Elevated=' + $isAdmin + '  TimeZone=' + $tz.Id)
if (-not $isAdmin) {
    Write-Output '[WARN] Not elevated: LiveKernelReports / Minidump may be unreadable. Re-run as Administrator.'
}

# ---- 2. FULL event export (both channels, no rule filtering) ----
$all = @()
foreach ($logName in @('System', 'Application')) {
    $filter = @{ LogName = $logName; StartTime = $startDt; EndTime = $endDt }
    $ev = @()
    try { $ev = @(Get-WinEvent -FilterHashtable $filter -ErrorAction Stop) }
    catch { Write-Output ('[WARN] ' + $logName + ': ' + $_.Exception.Message) }
    Write-Output ('[INFO] ' + $logName + ' events in window: ' + $ev.Count)
    $csv = Join-Path $OutDir ('events_' + $logName + '_full.csv')
    if ($ev.Count -gt 0) {
        $ev | Select-Object TimeCreated, RecordId, Id, LevelDisplayName, ProviderName, Message |
            Export-Csv -Path $csv -NoTypeInformation -Encoding UTF8
    } else {
        'TimeCreated,RecordId,Id,LevelDisplayName,ProviderName,Message' | Out-File -FilePath $csv -Encoding utf8
    }
    foreach ($e in $ev) { $all += $e }
}

# ---- 3. Keyword hit list with FULL message text ----
$kw = @('display', 'nvlddmkm', 'kernel-power', 'windows error reporting',
        'application error', 'application hang', 'eventlog', 'dxgkrnl', 'dxgi',
        'livekernelevent', 'amdkmdag', 'igfx', 'watchdog', 'tdr', 'device removed',
        'gpu', 'nvidia', 'bugcheck')
$hits = @($all | Where-Object {
    $p = [string]$_.ProviderName
    $m = [string]$_.Message
    $match = $false
    foreach ($k in $kw) {
        if ($p.ToLower().Contains($k) -or $m.ToLower().Contains($k)) { $match = $true; break }
    }
    $match
})
Write-Output ('[INFO] Keyword-related events: ' + $hits.Count)
$hitFile = Join-Path $OutDir 'gpu_related_events.txt'
$out = @()
foreach ($h in ($hits | Sort-Object TimeCreated)) {
    $out += '------------------------------------------------------------'
    $out += 'Time=' + $h.TimeCreated.ToString($fmt) + '  Id=' + $h.Id + '  Level=' + $h.LevelDisplayName + '  Provider=' + $h.ProviderName + '  RecordId=' + $h.RecordId
    $msg = [string]$h.Message
    if ($msg.Length -gt 4000) { $msg = $msg.Substring(0, 4000) + ' ...[TRUNCATED]' }
    $out += $msg
}
if ($out.Count -eq 0) { $out += 'NO KEYWORD HITS. This is NOT proof that no GPU error occurred; verify channel readability and time zone.' }
$out | Out-File -FilePath $hitFile -Encoding utf8

# ---- 4. Provider/Id rollup (quick triage) ----
$roll = $all | Group-Object ProviderName, Id | Sort-Object Count -Descending |
    Select-Object @{N='ProviderId';E={$_.Name}}, Count
$roll | Export-Csv -Path (Join-Path $OutDir 'provider_id_rollup.csv') -NoTypeInformation -Encoding UTF8

# ---- 5. LiveKernelReports / Minidump inventory + nearby dump copy ----
$roots = @('C:\Windows\LiveKernelReports', 'C:\Windows\Minidump')
$inv = @()
foreach ($r in $roots) {
    if (-not (Test-Path -LiteralPath $r)) {
        Write-Output ('[WARN] Missing: ' + $r)
        continue
    }
    $files = @(Get-ChildItem -LiteralPath $r -Recurse -File -Force -ErrorAction SilentlyContinue)
    Write-Output ('[INFO] ' + $r + ' files: ' + $files.Count)
    foreach ($f in $files) {
        $inv += [pscustomobject]@{
            FullName = $f.FullName
            Length = $f.Length
            CreationTime = $f.CreationTime.ToString($fmt)
            LastWriteTime = $f.LastWriteTime.ToString($fmt)
            Copied = $false
        }
    }
}
$inv | Export-Csv -Path (Join-Path $OutDir 'livekernelreports_inventory.csv') -NoTypeInformation -Encoding UTF8

$hashLines = @()
if (-not $NoCopyDumps) {
    $from = $startDt.AddHours(-6)
    $to   = $endDt.AddHours(6)
    foreach ($row in $inv) {
        if ($row.FullName.ToLower().EndsWith('.dmp') -or $row.FullName.ToLower().EndsWith('.dmp.gz')) {
            $lw = [datetime]::ParseExact($row.LastWriteTime, $fmt, $ci)
            if ($lw -ge $from -and $lw -le $to) {
                $src = $row.FullName
                $dst = Join-Path $dumpsDir ([IO.Path]::GetFileName($src))
                try {
                    Copy-Item -LiteralPath $src -Destination $dst -Force -ErrorAction Stop
                    $row.Copied = $true
                    $h = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash
                    $hashLines += $h + '  ' + [IO.Path]::GetFileName($dst) + '  ' + $row.Length + '  ' + $src
                    Write-Output ('[COPY] ' + [IO.Path]::GetFileName($dst) + '  ' + $row.Length + ' B')
                } catch {
                    Write-Output ('[WARN] Copy failed: ' + $src + ' -> ' + $_.Exception.Message)
                }
            }
        }
    }
    # Re-write inventory with Copied flags
    $inv | Export-Csv -Path (Join-Path $OutDir 'livekernelreports_inventory.csv') -NoTypeInformation -Encoding UTF8
}
if ($hashLines.Count -eq 0) { $hashLines += 'NO DUMPS COPIED (none in window +/-6h, or access denied, or -NoCopyDumps).' }
$hashLines | Out-File -FilePath (Join-Path $OutDir 'copied_dumps_sha256.txt') -Encoding utf8

# ---- 6. Summary ----
$sum = @()
$sum += 'Window (local) : ' + $Start + ' .. ' + $End
$sum += 'Machine        : ' + $cs.Manufacturer + ' / ' + $cs.Model + ' / ' + $cpu.Name
$sum += 'Time zone      : ' + $tz.Id + ' (' + $tz.BaseUtcOffset.ToString() + ')'
$sum += 'Elevated       : ' + $isAdmin
$sum += 'System events  : ' + (@($all | Where-Object { $_.LogName -eq 'System' })).Count
$sum += 'App events     : ' + (@($all | Where-Object { $_.LogName -eq 'Application' })).Count
$sum += 'Keyword hits   : ' + $hits.Count
$sum += 'Dump files seen: ' + $inv.Count
$sum += 'Dumps copied   : ' + (@($inv | Where-Object { $_.Copied })).Count
$sum += ''
$sum += 'Files: machine_info.txt / events_*_full.csv / gpu_related_events.txt /'
$sum += '       provider_id_rollup.csv / livekernelreports_inventory.csv / copied_dumps_sha256.txt / dumps\'
$sum += ''
$sum += 'Bring the WHOLE folder back. Do not edit or delete the original dumps.'
$sum | Out-File -FilePath (Join-Path $OutDir 'summary.txt') -Encoding utf8
Write-Output ''
$sum | ForEach-Object { Write-Output $_ }
Write-Output ('[DONE] Output folder: ' + $OutDir)
