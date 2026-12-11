#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$WindowsTerminal,
    [string]$SciTermi = "build/scitermi.exe",
    [string]$OutputDir = ("build/bench/windows-" + (Get-Date -Format yyyyMMdd-HHmmss)),
    [int]$TimeoutSeconds = 900
)
$ErrorActionPreference = 'Stop'
$WindowsTerminal = (Resolve-Path $WindowsTerminal).Path
$SciTermi = (Resolve-Path $SciTermi).Path
$root = (New-Item -Type Directory -Path $OutputDir).FullName
$workload = Join-Path $root WindowsWorkload.exe
$csc = Join-Path $env:SystemRoot 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
& $csc /nologo /optimize+ /target:exe "/out:$workload" (Join-Path $PSScriptRoot WindowsWorkload.cs)
if ($LASTEXITCODE) { throw "Compiling WindowsWorkload.exe failed ($LASTEXITCODE)" }

function Read-Marker($dir, $name) {
    $path = Join-Path $dir $name
    if (Test-Path -LiteralPath $path) {
        try { return [IO.File]::ReadAllText($path).Trim() } catch [IO.IOException] { return '' }
    }
    return ''
}

function Start-Client($exe, $arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new($exe)
    $info.UseShellExecute = $false
    $info.WorkingDirectory = Split-Path $exe
    foreach ($arg in $arguments) { $info.ArgumentList.Add($arg) }
    return [Diagnostics.Process]::Start($info)
}

# Keep handles for exited descendants so their final CPU time survives between samples.
function Get-TreeSample($clientId, $workId, $hostId, $tracked) {
    $processes = @(Get-CimInstance Win32_Process -Property ProcessId,ParentProcessId,Name)
    $members = [Collections.Generic.HashSet[int]]::new()
    foreach ($id in @($clientId, $workId, $hostId)) {
        if ($id -gt 0) { [void]$members.Add($id) }
    }
    do {
        $before = $members.Count
        foreach ($p in $processes) {
            if ($members.Contains([int]$p.ParentProcessId)) { [void]$members.Add([int]$p.ProcessId) }
        }
    } while ($before -ne $members.Count)
    foreach ($id in $members) {
        if (!$tracked.ContainsKey($id)) {
            $proc = Get-Process -Id $id -ErrorAction SilentlyContinue
            if ($proc) {
                try {
                    $null = $proc.Handle
                    $tracked[$id] = @{ Process = $proc; Name = $proc.ProcessName; Cpu = 0.0 }
                } catch [System.InvalidOperationException] { $proc.Dispose() }
            }
        }
    }
    [double]$cpu = 0
    [long]$privateBytes = 0
    [long]$workingSet = 0
    foreach ($entry in $tracked.Values) {
        $p = $entry.Process
        try {
            $p.Refresh()
            $entry.Cpu = $p.TotalProcessorTime.TotalSeconds
            if (!$p.HasExited) {
                $privateBytes += $p.PrivateMemorySize64
                $workingSet += $p.WorkingSet64
            }
        } catch [System.InvalidOperationException] { }
        $cpu += $entry.Cpu
    }
    return @{ CpuSeconds = $cpu; Private = $privateBytes; WorkingSet = $workingSet;
              Time = [Diagnostics.Stopwatch]::GetTimestamp() / [double][Diagnostics.Stopwatch]::Frequency }
}

function Measure-Client($name, $exe) {
    $dir = (New-Item -Type Directory -Path (Join-Path $root $name)).FullName
    if ($name -eq 'SciTermi') {
        $config = Join-Path $dir settings.json
        @{shell=$workload; shellArgs=@($dir)} | ConvertTo-Json | Set-Content -LiteralPath $config -Encoding utf8NoBOM
        $arguments = @('--config', $config)
    } else {
        # Portable WT can forward to an existing instance. Only measure an isolated instance we started.
        if (Get-Process WindowsTerminal -ErrorAction SilentlyContinue | Where-Object Path -eq $exe) {
            throw "Close the existing portable Windows Terminal at $exe before benchmarking."
        }
        $arguments = @('-w', ('scitermi-bench-' + $PID), 'new-tab', '-d', $dir, $workload, $dir)
    }
    $client = Start-Client $exe $arguments
    $gui = $client
    $clientId = $client.Id
    $tracked = @{}
    $samples = [Collections.Generic.List[object]]::new()
    $timer = [Diagnostics.Stopwatch]::StartNew()
    try {
        while ((Read-Marker $dir phase) -ne 'ready') {
            if ($reason = Read-Marker $dir error) { throw $reason }
            if ($timer.Elapsed.TotalSeconds -gt 60 -or ($name -eq 'SciTermi' -and $client.HasExited)) {
                throw "$name did not create a window with an attached console in 60s (launcher PID $clientId). Check the desktop session, portable WT dependencies and Mesa OpenGL DLLs."
            }
            Start-Sleep -Milliseconds 200
        }
        if ($name -eq 'WindowsTerminal') {
            $instances = @(Get-Process WindowsTerminal | Where-Object Path -eq $exe)
            if ($instances.Count -ne 1) { throw "Cannot identify the isolated portable Windows Terminal host" }
            $gui = $instances[0]
            $null = $gui.Handle
            $clientId = $gui.Id
        }
        $ids = (Read-Marker $dir pids) -split ' '
        $workId, $hostId = [int]$ids[0], [int]$ids[1]
        if ($hostId) {
            $hostName = (Get-Process -Id $hostId).ProcessName
            if ($hostName -notin 'OpenConsole','conhost','WindowsTerminal','SciTermi') {
                throw "Unrecognized workload console-window owner: $hostName ($hostId)"
            }
        }
        Start-Sleep -Seconds 5
        $previous = Get-TreeSample $clientId $workId $hostId $tracked
        if (!($tracked.Values.Name -match '^(OpenConsole|conhost)$')) {
            throw "$name console host not found in the process tree or by GetConsoleWindow"
        }
        $phase = 'ready'
        New-Item -Type File -Path (Join-Path $dir go) | Out-Null
        do {
            Start-Sleep -Milliseconds 750
            if ($reason = Read-Marker $dir error) { throw $reason }
            if ($timer.Elapsed.TotalSeconds -gt $TimeoutSeconds) { throw "$name workload timed out ($TimeoutSeconds s)" }
            $first = Read-Marker $dir phase
            $sample = Get-TreeSample $clientId $workId $hostId $tracked
            $last = Read-Marker $dir phase
            $seconds = $sample.Time - $previous.Time
            if ($phase -in 'idle','flood','after','top' -and $first -eq $phase -and $last -eq $phase) {
                $samples.Add([pscustomobject]@{phase=$phase; seconds=$seconds
                    cpu=100*($sample.CpuSeconds-$previous.CpuSeconds)/$seconds
                    private_bytes=$sample.Private; working_set_bytes=$sample.WorkingSet})
            }
            $phase = $last
            $previous = $sample
        } until ($phase -eq 'done')
        $members = @($tracked.GetEnumerator() | ForEach-Object { @{pid=$_.Key; name=$_.Value.Name} })
        return @{client=$name; tree=$members; samples=$samples.ToArray()
            flood_seconds=[double]::Parse((Read-Marker $dir seconds), [cultureinfo]::InvariantCulture)}
    } finally {
        New-Item -Type File -Force -Path (Join-Path $dir release) | Out-Null
        # Terminate only the fresh GUI and workload launched by this invocation.
        if ($workId -and $tracked.ContainsKey($workId)) {
            $child = $tracked[$workId].Process
            if (!$child.HasExited) { $child.Kill() }
        }
        if (!$gui.HasExited) { $gui.Kill() }
        foreach ($entry in $tracked.Values) { $entry.Process.Dispose() }
        $client.Dispose()
    }
}

$results = @()
$table = @('| Client | Phase | Mean CPU % (one core) | Mean / peak private MiB | Mean / peak working set MiB | Flood s |',
           '|---|---|---:|---:|---:|---:|')
try {
    foreach ($pair in @(@('WindowsTerminal', $WindowsTerminal), @('SciTermi', $SciTermi))) {
        $result = Measure-Client $pair[0] $pair[1]
        $results += $result
        foreach ($phase in 'idle','flood','after','top') {
            $rows = @($result.samples | Where-Object phase -eq $phase)
            if (!$rows.Count) { throw "$($pair[0]) has no complete one-second $phase samples" }
            $cpuTime = ($rows | ForEach-Object { $_.cpu * $_.seconds } | Measure-Object -Sum).Sum
            $cpu = $cpuTime / ($rows | Measure-Object seconds -Sum).Sum
            $priv = $rows | Measure-Object private_bytes -Average -Maximum
            $ws = $rows | Measure-Object working_set_bytes -Average -Maximum
            $wall = if ($phase -eq 'flood') { '{0:N2}' -f $result.flood_seconds } else { '—' }
            $table += '| {0} | {1} | {2:N2} | {3:N1} / {4:N1} | {5:N1} / {6:N1} | {7} |' -f
                $pair[0],$phase,$cpu,($priv.Average/1MB),($priv.Maximum/1MB),($ws.Average/1MB),($ws.Maximum/1MB),$wall
        }
    }
} catch {
    $table += ('', 'Benchmark incomplete: ' + $_.Exception.Message)
    throw
} finally {
    ConvertTo-Json -InputObject $results -Depth 8 | Set-Content (Join-Path $root results.json)
    $table | Set-Content (Join-Path $root results.md)
    $table | Write-Output
}
