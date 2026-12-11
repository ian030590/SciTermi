#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$WindowsTerminal,
    [string]$SciTermi = "build/scitermi.exe",
    [string]$OutputDir = ("build/bench/windows-" + (Get-Date -Format yyyyMMdd-HHmmss)),
    [int]$TimeoutSeconds = 900
)
$ErrorActionPreference = 'Stop'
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

function Get-TreeIds($processes, [int]$rootId) {
    $members = [Collections.Generic.HashSet[int]]::new()
    if ($rootId -gt 0) { [void]$members.Add($rootId) }
    do {
        $before = $members.Count
        foreach ($p in $processes) {
            if ($members.Contains([int]$p.ParentProcessId)) { [void]$members.Add([int]$p.ProcessId) }
        }
    } while ($before -ne $members.Count)
    return ,$members
}

function Get-ParentChain($processes, [int]$id) {
    $byId = @{}
    foreach ($p in $processes) { $byId[[int]$p.ProcessId] = $p }
    $seen = [Collections.Generic.HashSet[int]]::new()
    while ($id -gt 0 -and $byId.ContainsKey($id) -and $seen.Add($id)) {
        $p = $byId[$id]
        $p
        $id = [int]$p.ParentProcessId
    }
}

function Find-ConsoleHost($processes, $chain, [int]$clientId, [int]$workId, [int]$ownerId) {
    if ($chain.ProcessId -notcontains $clientId) {
        throw "Workload PID $workId is outside the process tree of GUI PID $clientId. Check the launcher's handoff."
    }
    $tree = Get-TreeIds $processes $clientId
    $workTree = Get-TreeIds $processes $workId
    # CreatePseudoConsole may make the host and the workload siblings under the GUI.
    $treeHosts = @($processes | Where-Object {
        $_.Name -in 'OpenConsole.exe','conhost.exe' -and $tree.Contains([int]$_.ProcessId)
    })
    $headless = @($treeHosts | Where-Object CommandLine -Match '(?:^|\s)--headless(?:\s|$)')
    $hosts = @($treeHosts | Where-Object {
        !$workTree.Contains([int]$_.ProcessId) -or $headless.ProcessId -contains $_.ProcessId
    })
    foreach ($ancestor in $chain) {
        if ($hosts.ProcessId -contains $ancestor.ProcessId) { return [int]$ancestor.ProcessId }
    }
    if ($hosts.Count -eq 1) { return [int]$hosts[0].ProcessId }
    if ($hosts.ProcessId -contains $ownerId) { return $ownerId }
    if ($headless.Count -eq 1) { return [int]$headless[0].ProcessId }
    if (!$hosts.Count -and $ownerId -eq $workId) {
        throw "Workload PID $workId owns its console window and no ConPTY host was found under GUI PID $clientId. The workload appears detached."
    }
    throw "Expected an identifiable OpenConsole/conhost under GUI PID $clientId for workload PID $workId; found $($hosts.Count) candidates (window owner PID $ownerId)."
}

function Write-TreeDiagnostic($dir, $name, $launcherId, $clientId, $workId, $ownerId) {
    $rows = @(Get-CimInstance Win32_Process -Property ProcessId,ParentProcessId,Name,ExecutablePath)
    $parents = @(Get-ParentChain $rows $workId)
    $tree = Get-TreeIds $rows $clientId
    $visible = $rows | Where-Object {
        $tree.Contains([int]$_.ProcessId) -or $parents.ProcessId -contains $_.ProcessId -or
        $_.ProcessId -in @($launcherId, $ownerId) -or
        $_.Name -in 'WindowsTerminal.exe','wt.exe','OpenConsole.exe','conhost.exe','WindowsWorkload.exe','scitermi.exe'
    } | Sort-Object ParentProcessId,ProcessId
    $lines = @("$name launcher=$launcherId GUI=$clientId workload=$workId window-owner=$ownerId",
        ('Workload ancestry: ' + (($parents | ForEach-Object { "$($_.Name)[$($_.ProcessId)]" }) -join ' <- ')),
        ($visible | Format-Table ProcessId,ParentProcessId,Name,ExecutablePath -AutoSize | Out-String -Width 350))
    $lines | Set-Content -LiteralPath (Join-Path $dir process-tree.txt)
    foreach ($line in $lines) { Write-Host $line }
}

# Keep handles for exited descendants so their final CPU time survives between samples.
function Get-TreeSample($clientId, $tracked, $discover = $true) {
    $members = if ($discover) {
        $processes = @(Get-CimInstance Win32_Process -Property ProcessId,ParentProcessId,Name)
        Get-TreeIds $processes $clientId
    }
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
    $launcher = $gui = $child = $null
    $clientId = $workId = $ownerId = 0
    $tracked = @{}
    $samples = [Collections.Generic.List[object]]::new()
    $timer = [Diagnostics.Stopwatch]::StartNew()
    try {
        $exe = (Resolve-Path -LiteralPath $exe).Path
        if ($name -eq 'SciTermi') {
            $config = Join-Path $dir settings.json
            @{shell=$workload; shellArgs=@($dir)} | ConvertTo-Json | Set-Content -LiteralPath $config -Encoding utf8NoBOM
            $arguments = @('--config', $config)
        } else {
            $portableDir = Split-Path $exe
            $guiPath = (Resolve-Path -LiteralPath (Join-Path $portableDir WindowsTerminal.exe)).Path
            if (!(Test-Path -LiteralPath (Join-Path $portableDir '.portable') -PathType Leaf)) {
                throw "Missing .portable next to $guiPath"
            }
            if (Get-Process WindowsTerminal -ErrorAction SilentlyContinue | Where-Object Path -eq $guiPath) {
                throw "Close the existing portable Windows Terminal at $guiPath before benchmarking."
            }
            $cli = Join-Path $portableDir wt.exe
            $exe = if (Test-Path -LiteralPath $cli -PathType Leaf) { $cli } else { $guiPath }
            $arguments = @('-w', 'new', 'new-tab', '-d', $dir, $workload, $dir)
        }
        Write-Host "Launching $name with $exe and arguments: $($arguments -join ' ')"
        $launcher = Start-Client $exe $arguments
        $clientId = $launcher.Id
        if ($name -eq 'SciTermi') { $gui = $launcher }
        while ((Read-Marker $dir phase) -ne 'ready') {
            if ($reason = Read-Marker $dir error) { throw $reason }
            if ($timer.Elapsed.TotalSeconds -gt 60 -or ($name -eq 'SciTermi' -and $launcher.HasExited)) {
                throw "$name did not create a window with an attached console in 60s (launcher PID $clientId). Check the desktop session, portable WT dependencies and Mesa OpenGL DLLs."
            }
            Start-Sleep -Milliseconds 200
        }
        $ids = (Read-Marker $dir pids) -split ' '
        $workId, $ownerId = [int]$ids[0], [int]$ids[1]
        $child = Get-Process -Id $workId | Where-Object Path -eq $workload
        if (!$child) { throw "Workload marker PID $workId does not identify $workload" }
        $null = $child.Handle
        $rows = @(Get-CimInstance Win32_Process -Property ProcessId,ParentProcessId,Name,CommandLine)
        $chain = @(Get-ParentChain $rows $workId)
        if ($name -eq 'WindowsTerminal') {
            $instances = @(Get-Process WindowsTerminal -ErrorAction SilentlyContinue | Where-Object Path -eq $guiPath)
            $attached = @($instances | Where-Object { $chain.ProcessId -contains $_.Id })
            if ($attached.Count -ne 1) {
                throw "Cannot trace workload PID $workId to a unique portable WindowsTerminal.exe at $guiPath. The launcher handoff could not be verified (console-window owner PID $ownerId)."
            }
            $gui = $attached[0]
            $null = $gui.Handle
            $clientId = $gui.Id
        }
        $hostId = Find-ConsoleHost $rows $chain $clientId $workId $ownerId
        Write-Host "$name GUI=$clientId host=$hostId workload=$workId window-owner=$ownerId"
        Start-Sleep -Seconds 5
        $previous = Get-TreeSample $clientId $tracked
        $nextDiscovery = $timer.Elapsed.TotalSeconds + 1
        $last = $phase = 'ready'
        New-Item -Type File -Path (Join-Path $dir go) | Out-Null
        do {
            # WT can finish the flood between two ordinary process-tree samples.
            $fast = $last -in 'flood-ready','flood'
            Start-Sleep -Milliseconds $(if ($fast) { 125 } else { 750 })
            if ($reason = Read-Marker $dir error) { throw $reason }
            if ($timer.Elapsed.TotalSeconds -gt $TimeoutSeconds) { throw "$name workload timed out ($TimeoutSeconds s)" }
            $first = Read-Marker $dir phase
            if ($gui.HasExited) { throw "$name GUI PID $clientId exited during sampling" }
            $discover = !$fast -or $timer.Elapsed.TotalSeconds -ge $nextDiscovery
            $sample = Get-TreeSample $clientId $tracked $discover
            if ($discover) { $nextDiscovery = $timer.Elapsed.TotalSeconds + 1 }
            $last = Read-Marker $dir phase
            $seconds = $sample.Time - $previous.Time
            if ($phase -in 'idle','flood','after','top' -and $first -eq $phase -and $last -eq $phase) {
                $samples.Add([pscustomobject]@{phase=$phase; seconds=$seconds
                    cpu=100*($sample.CpuSeconds-$previous.CpuSeconds)/$seconds
                    private_bytes=$sample.Private; working_set_bytes=$sample.WorkingSet})
            }
            if ($last -eq 'flood-ready' -and !(Test-Path -LiteralPath (Join-Path $dir go-flood))) {
                New-Item -Type File -Path (Join-Path $dir go-flood) | Out-Null
            }
            $phase = if ($first -eq $last) { $last } else { '' }
            $previous = $sample
        } until ($last -eq 'done')
        foreach ($required in 'idle','flood','after','top') {
            if ($samples.phase -notcontains $required) { throw "$name has no complete $required sample" }
        }
        $members = @($tracked.GetEnumerator() | ForEach-Object { @{pid=$_.Key; name=$_.Value.Name} })
        return @{client=$name; gui_pid=$clientId; host_pid=$hostId; workload_pid=$workId; window_owner_pid=$ownerId; tree=$members; samples=$samples.ToArray()
            flood_seconds=[double]::Parse((Read-Marker $dir seconds), [cultureinfo]::InvariantCulture)}
    } catch {
        $failure = $_
        try {
            Write-TreeDiagnostic $dir $name $launcher.Id $clientId $workId $ownerId
        } catch { Write-Warning "Process tree diagnostics failed: $_" }
        throw $failure
    } finally {
        New-Item -Type File -Force -Path (Join-Path $dir release) | Out-Null
        if ($launcher -and !$gui -and $name -eq 'WindowsTerminal') {
            # The portable launcher can exit after forwarding to a fresh GUI, before the first marker.
            $instances = @(Get-Process WindowsTerminal -ErrorAction SilentlyContinue | Where-Object Path -eq $guiPath)
            if ($instances.Count -eq 1) {
                $rows = @(Get-CimInstance Win32_Process -Property ProcessId,ParentProcessId -ErrorAction SilentlyContinue)
                $parents = @(Get-ParentChain $rows $instances[0].Id)
                if ($instances[0].Id -eq $launcher.Id -or $parents.ParentProcessId -contains $launcher.Id) {
                    $gui = $instances[0]
                }
            }
        }
        foreach ($p in @($child, $gui, $launcher)) {
            if ($null -ne $p) {
                try {
                    if (!$p.HasExited) { $p.Kill(); [void]$p.WaitForExit(5000) }
                } catch [InvalidOperationException] { }
            }
        }
        foreach ($entry in $tracked.Values) { $entry.Process.Dispose() }
        if ($child) { $child.Dispose() }
        if ($gui -and $gui -ne $launcher) { $gui.Dispose() }
        if ($launcher) { $launcher.Dispose() }
    }
}

$results = @()
$table = @('| Client | Phase | Mean CPU % (one core) | Mean / peak private MiB | Mean / peak working set MiB | Flood s |',
           '|---|---|---:|---:|---:|---:|')
$errorsByClient = @()
$completed = @{}
foreach ($pair in @(@('WindowsTerminal', $WindowsTerminal), @('SciTermi', $SciTermi))) {
    try {
        $result = Measure-Client $pair[0] $pair[1]
        $metrics = @{flood_seconds=$result.flood_seconds}
        foreach ($phase in 'idle','flood','after','top') {
            $rows = @($result.samples | Where-Object phase -eq $phase)
            $cpuTime = ($rows | ForEach-Object { $_.cpu * $_.seconds } | Measure-Object -Sum).Sum
            $cpu = $cpuTime / ($rows | Measure-Object seconds -Sum).Sum
            $priv = $rows | Measure-Object private_bytes -Average -Maximum
            $ws = $rows | Measure-Object working_set_bytes -Average -Maximum
            $metrics["${phase}_cpu"] = $cpu
            $metrics["${phase}_peak_private_mib"] = $priv.Maximum / 1MB
            $wall = if ($phase -eq 'flood') { '{0:N2}' -f $result.flood_seconds } else { '—' }
            $table += '| {0} | {1} | {2:N2} | {3:N1} / {4:N1} | {5:N1} / {6:N1} | {7} |' -f
                $pair[0],$phase,$cpu,($priv.Average/1MB),($priv.Maximum/1MB),($ws.Average/1MB),($ws.Maximum/1MB),$wall
        }
        $result.metrics = $metrics
        $completed[$result.client] = $result
        $results += $result
    } catch {
        $message = "$($pair[0]): $($_.Exception.Message)"
        Write-Warning $message
        $errorsByClient += $message
        $results += @{client=$pair[0]; error=$_.Exception.Message}
    }
}
$failedBudgets = @()
if ($completed.Count -eq 2) {
    $checks = foreach ($budget in @(
        @('Flood wall time (s)', 'flood_seconds', 1.5),
        @('Flood peak private (MiB)', 'flood_peak_private_mib', 3),
        @('Idle CPU (%)', 'idle_cpu', 4),
        @('Top CPU (%)', 'top_cpu', 4),
        @('Idle peak private (MiB)', 'idle_peak_private_mib', 3)
    )) {
        $label, $key, $factor = $budget
        $reference = $completed.WindowsTerminal.metrics[$key]
        $actual = $completed.SciTermi.metrics[$key]
        $limit = $reference * $factor
        [pscustomobject]@{metric=$label; wt=$reference; scitermi=$actual; factor=$factor
            limit=$limit; result=$(if ($actual -le $limit) { 'PASS' } else { 'FAIL' })}
    }
    $completed.SciTermi.budgets = $checks
    $table += '', '| Budget | Windows Terminal | SciTermi | WT multiplier | Limit | Result |', '|---|---:|---:|---:|---:|---|'
    foreach ($check in $checks) {
        $table += '| {0} | {1:N2} | {2:N2} | {3}× | {4:N2} | {5} |' -f
            $check.metric,$check.wt,$check.scitermi,$check.factor,$check.limit,$check.result
    }
    $failedBudgets = @($checks | Where-Object result -eq 'FAIL' | ForEach-Object metric)
}
if ($errorsByClient.Count) {
    $table += ''
    $table += $errorsByClient
}
ConvertTo-Json -InputObject $results -Depth 8 | Set-Content (Join-Path $root results.json)
$table | Set-Content (Join-Path $root results.md)
$table | Write-Output
if ($errorsByClient.Count) { throw ($errorsByClient -join [Environment]::NewLine) }
if ($failedBudgets.Count) { throw "Windows performance budgets exceeded: $($failedBudgets -join ', ')" }
