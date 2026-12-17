[CmdletBinding()]
param(
    [string]$AdbPath = '',
    [string]$Serial = 'e25edce5',
    [string]$ProbePath = '/data/local/tmp/jason-ims-probe',
    [string]$OutputDirectory = '',
    [ValidateRange(5, 300)]
    [int]$CommandTimeoutSeconds = 60
)

$ErrorActionPreference = 'Stop'

$requestedAdbPath = $AdbPath
if (-not [string]::IsNullOrWhiteSpace($AdbPath) -and
    (Test-Path -LiteralPath $AdbPath -PathType Leaf)) {
    $AdbPath = (Resolve-Path -LiteralPath $AdbPath).Path
} else {
    $adbCommand = Get-Command 'adb.exe' -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($null -ne $adbCommand) {
        $AdbPath = $adbCommand.Source
    } else {
        if ([string]::IsNullOrWhiteSpace($requestedAdbPath)) {
            throw "adb.exe was not found in PATH. Pass -AdbPath 'D:\path\to\adb.exe', or add the Android platform-tools directory to PATH. Check with: Get-Command adb.exe -ErrorAction SilentlyContinue"
        }
        throw "adb.exe was not found at '$requestedAdbPath' and no adb.exe is available in PATH. Check the file with: Test-Path -LiteralPath '$requestedAdbPath'; check PATH with: Get-Command adb.exe -ErrorAction SilentlyContinue; then rerun with -AdbPath 'D:\actual\path\adb.exe'."
    }
}
Write-Verbose "Using adb.exe: $AdbPath"
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $OutputDirectory = Join-Path $PSScriptRoot "../work/jason-ims-live-$stamp"
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path

$script:TimedOutCaptures = New-Object 'System.Collections.Generic.List[string]'

function ConvertTo-WindowsCommandLineArgument([string]$Value) {
    if ($Value.Length -gt 0 -and $Value -notmatch '[\s"]') {
        return $Value
    }
    $escaped = [regex]::Replace($Value, '(\\*)"', '$1$1\"')
    $escaped = [regex]::Replace($escaped, '(\\+)$', '$1$1')
    return '"' + $escaped + '"'
}

function Invoke-AdbCommand([string[]]$DeviceArgs) {
    $arguments = @('-s', $Serial) + $DeviceArgs
    $argumentLine = (($arguments | ForEach-Object {
        ConvertTo-WindowsCommandLineArgument ([string]$_)
    }) -join ' ')

    $process = New-Object System.Diagnostics.Process
    $process.StartInfo.FileName = $AdbPath
    $process.StartInfo.Arguments = $argumentLine
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.CreateNoWindow = $true
    $process.StartInfo.WorkingDirectory = $env:SystemRoot
    $process.StartInfo.RedirectStandardOutput = $true
    $process.StartInfo.RedirectStandardError = $true
    if (-not $process.Start()) {
        throw "Could not start adb.exe: $AdbPath"
    }

    $stdoutTask = $process.StandardOutput.ReadToEndAsync()
    $stderrTask = $process.StandardError.ReadToEndAsync()
    $timedOut = -not $process.WaitForExit($CommandTimeoutSeconds * 1000)
    if ($timedOut) {
        try { $process.Kill() } catch { }
        [void]$process.WaitForExit(5000)
    } else {
        $process.WaitForExit()
    }

    $stdout = ''
    $stderr = ''
    if ($stdoutTask.Wait(5000)) { $stdout = $stdoutTask.Result }
    if ($stderrTask.Wait(5000)) { $stderr = $stderrTask.Result }
    $outputText = $stdout
    if (-not [string]::IsNullOrEmpty($stderr)) {
        if (-not [string]::IsNullOrEmpty($outputText)) { $outputText += [Environment]::NewLine }
        $outputText += $stderr
    }
    $output = @()
    if (-not [string]::IsNullOrEmpty($outputText)) {
        $output = [string[]]($outputText -split "`r?`n")
    }
    $exitCode = if ($timedOut) { 124 } else { $process.ExitCode }
    $process.Dispose()

    return [pscustomobject]@{
        ExitCode = $exitCode
        Output = $output
        TimedOut = $timedOut
    }
}

function Save-DeviceOutput([string]$Name, [string[]]$DeviceArgs) {
    Write-Host "[$(Get-Date -Format 'HH:mm:ss')] Capturing $Name..."
    $result = Invoke-AdbCommand $DeviceArgs
    $output = $result.Output
    $outputPath = Join-Path $OutputDirectory $Name
    if ($result.TimedOut) {
        [void]$script:TimedOutCaptures.Add($Name)
        $output = @($output) + "ERROR: adb command timed out after $CommandTimeoutSeconds seconds."
    }
    if ($null -eq $output -or $output.Count -eq 0) {
        # Preserve empty device output as a zero-byte file.
        # UTF-8 Set-Content would add a BOM and newline, making an empty ring look nonempty.
        [System.IO.File]::WriteAllBytes($outputPath, [byte[]]@())
    } else {
        $output | Set-Content -LiteralPath $outputPath -Encoding utf8
    }
    if ($result.ExitCode -ne 0) {
        Write-Warning "adb returned $($result.ExitCode) for $Name; inspect the saved output."
    }
    Write-Host "[$(Get-Date -Format 'HH:mm:ss')] Saved $Name."
}
Write-Host "[$(Get-Date -Format 'HH:mm:ss')] Checking ADB device state..."
$stateResult = Invoke-AdbCommand @('get-state')
$state = $stateResult.Output
if ($stateResult.TimedOut -or $stateResult.ExitCode -ne 0 -or ($state -join '').Trim() -ne 'device') {
    throw "ADB device '$Serial' is not online (state: $($state -join ' '); timeout: $($stateResult.TimedOut)). Reconnect it, then rerun this script."
}

Write-Host "[$(Get-Date -Format 'HH:mm:ss')] Checking root shell..."
$idResult = Invoke-AdbCommand @('shell', 'id')
$id = $idResult.Output
if ($idResult.TimedOut -or $idResult.ExitCode -ne 0 -or ($id -join ' ') -notmatch 'uid=0\(root\)') {
    throw "The ADB shell must be root to run jason-ims-probe: $($id -join ' ')"
}

# Capture framework and modem state: an IMS APN connection does not prove
# modem IMSA registration or a DCM activation request.
Save-DeviceOutput 'ims-donor-property.txt' @('shell', 'getprop', 'ro.jason.ims.donor')
Save-DeviceOutput 'ims-qmid-property.txt' @('shell', 'getprop', 'ro.jason.ims.qmid')
Save-DeviceOutput 'ims-datad-property.txt' @('shell', 'getprop', 'ro.jason.ims.datad')
Save-DeviceOutput 'ims-rtpd-property.txt' @('shell', 'getprop', 'ro.jason.ims.rtpd')
Save-DeviceOutput 'ims-datad-ready-property.txt' @('shell', 'getprop', 'sys.jason.ims.datad.ready')
Save-DeviceOutput 'ims-qmid-service-status.txt' @('shell', 'getprop', 'init.svc.jason-ims-qmid')
Save-DeviceOutput 'ims-qmuxd-property.txt' @('shell', 'getprop', 'sys.jason.ims.qmuxd.ready')
Save-DeviceOutput 'ims-qmuxd-service-status.txt' @('shell', 'getprop', 'init.svc.jason-qmuxd')
Save-DeviceOutput 'ims-qmuxd-logcat.txt' @('shell', 'logcat', '-d', '-s', 'jason-qmuxd:I')
Save-DeviceOutput 'ims-rtpd-service-status.txt' @('shell', 'getprop', 'init.svc.jason-ims-rtpd')
# QMID can stop its heartbeat and be restarted about 20 seconds after init.
# Snapshot its kernel wait state, open endpoints, loaded QMI libraries and native
# endpoint details before the slower framework dumps and read-only modem probe.
$qmidRuntimeCommand = 'found=0; for proc in /proc/[0-9]*; do [ -r "$proc/comm" ] || continue; IFS= read -r pname < "$proc/comm"; [ "$pname" = "imsqmidaemon" ] || continue; found=1; pid=${proc##*/}; echo "=== QMID PID $pid status ==="; cat /proc/$pid/status; echo "=== process wchan/syscall ==="; cat /proc/$pid/wchan; cat /proc/$pid/syscall; echo "=== QMID FDs ==="; ls -l /proc/$pid/fd; echo "=== QMID/QMUX unix socket map ==="; grep -E "^Num|ims_qmid|qmux_(client|connect)_socket|rild_ims" /proc/net/unix; echo "=== modem IPC Router service table ==="; if [ -r /sys/kernel/debug/msm_ipc_router/dump_servers ]; then cat /sys/kernel/debug/msm_ipc_router/dump_servers; else echo "unavailable: /sys/kernel/debug/msm_ipc_router/dump_servers"; fi; echo "=== QRTR socket table ==="; if [ -r /proc/net/qrtr ]; then cat /proc/net/qrtr; else echo "unavailable: /proc/net/qrtr"; fi; echo "=== QMI library mappings ==="; grep -E "qmi|ims|dsi|netmgr" /proc/$pid/maps; for task in /proc/$pid/task/*; do tid=${task##*/}; echo "=== TID $tid wchan/syscall ==="; cat /proc/$pid/task/$tid/wchan; cat /proc/$pid/task/$tid/syscall; done; done; if [ $found -eq 0 ]; then echo "imsqmidaemon is not running"; fi; echo "=== QMUX adapter PID/status ==="; for proc in /proc/[0-9]*; do [ -r "$proc/comm" ] || continue; IFS= read -r pname < "$proc/comm"; [ "$pname" = "jason-qmuxd" ] || continue; pid=${proc##*/}; echo "jason-qmuxd PID $pid"; cat /proc/$pid/status; cat /proc/$pid/wchan; done; echo "=== QMUX server socket ==="; path=/dev/socket/qmux_radio/qmux_connect_socket; if [ -S "$path" ]; then ls -l "$path"; else echo "missing socket: $path"; fi'
Save-DeviceOutput 'ims-qmid-runtime.txt' @('shell', $qmidRuntimeCommand)
Save-DeviceOutput 'jason-ril-service-status.txt' @('shell', 'getprop', 'init.svc.jason-ril')
Save-DeviceOutput 'baseband-property.txt' @('shell', 'getprop', 'ro.baseband')
Save-DeviceOutput 'ims-package.txt' @('shell', 'dumpsys', 'package', 'org.codeaurora.ims')
Save-DeviceOutput 'activity-services.txt' @('shell', 'dumpsys', 'activity', 'services')
Save-DeviceOutput 'phone-dump.txt' @('shell', 'dumpsys', 'phone')
Save-DeviceOutput 'telephony-registry.txt' @('shell', 'dumpsys', 'telephony.registry')
Save-DeviceOutput 'connectivity.txt' @('shell', 'dumpsys', 'connectivity')
Save-DeviceOutput 'ims-qmi-daemon-status.txt' @('shell', 'getprop', 'sys.ims.QMI_DAEMON_STATUS')
Save-DeviceOutput 'ims-data-daemon-status.txt' @('shell', 'getprop', 'sys.ims.DATA_DAEMON_STATUS')
Save-DeviceOutput 'netmgr-property.txt' @('shell', 'getprop', 'ro.use_data_netmgrd')
Save-DeviceOutput 'process-list.txt' @('shell', 'ps')
Save-DeviceOutput 'ims-daemon-sockets.txt' @('shell', 'ls', '-l', '/dev/socket/ims_qmid', '/dev/socket/ims_datad', '/dev/socket/ims_rtpd', '/dev/socket/qmux_radio')
Save-DeviceOutput 'ims-daemon-binaries.txt' @('shell', 'ls', '-l', '/system/bin/imsqmidaemon', '/system/bin/jason-qmuxd', '/system/bin/imsdatadaemon', '/system/bin/ims_rtp_daemon', '/system/vendor/bin/ims_rtp_daemon', '/vendor/bin/ims_rtp_daemon', '/system/bin/qmuxd', '/system/bin/netmgrd', '/system/lib/lib-imsdpl.so', '/system/vendor/lib/lib-imsdpl.so', '/vendor/lib/lib-imsdpl.so', '/system/lib/lib-rtpsl.so', '/system/lib/lib-rtpcore.so', '/system/lib/lib-rtpdaemoninterface.so', '/system/lib/lib-rtpcommon.so', '/system/lib/libqmi_csi.so', '/system/lib/lib-dplmedia.so', '/system/lib/libqcci_legacy.so', '/system/lib/libdsi_netctrl.so', '/system/lib/libtime_genoff.so', '/system/lib/libqdi.so', '/system/lib/libnetmgr.so', '/system/lib/libdsnetutils.so', '/system/vendor/lib/lib-imsqimf.so', '/system/vendor/lib/lib-imsrcs.so', '/system/vendor/lib/lib-imsxml.so', '/system/vendor/lib/lib-imsSDP.so', '/vendor/lib/lib-imsqimf.so', '/vendor/lib/lib-imsrcs.so', '/vendor/lib/lib-imsxml.so', '/vendor/lib/lib-imsSDP.so')
# Read back the exact RTP core selected by product.mk. This distinguishes the
# donor mode-1 binary from the opt-in DPL-config mode-0 experiment.
$rtpcoreReadbackPath = Join-Path $OutputDirectory 'ims-rtpcore-readback.so'
$rtpcoreHashPath = Join-Path $OutputDirectory 'ims-rtpcore-sha256.txt'
Write-Host "[$(Get-Date -Format 'HH:mm:ss')] Capturing ims-rtpcore-readback.so..."
$rtpcorePullResult = Invoke-AdbCommand @('pull', '/system/lib/lib-rtpcore.so', $rtpcoreReadbackPath)
$rtpcorePullExit = $rtpcorePullResult.ExitCode
$rtpcorePullOutput = $rtpcorePullResult.Output
if ($rtpcorePullResult.TimedOut) {
    [void]$script:TimedOutCaptures.Add('ims-rtpcore-readback.so')
}
if ($rtpcorePullExit -eq 0 -and (Test-Path -LiteralPath $rtpcoreReadbackPath -PathType Leaf)) {
    $rtpcoreHash = (Get-FileHash -LiteralPath $rtpcoreReadbackPath -Algorithm SHA256).Hash.ToLowerInvariant()
    $rtpcoreSize = (Get-Item -LiteralPath $rtpcoreReadbackPath).Length
    $rtpcoreVariant = switch ($rtpcoreHash) {
        '8a0f3f4bac9d190c64793c4787b5c4db35238b4cb882ec527cbd17e18560dd46' { 'donor-mode-1' }
        'b52efb22fd74567a39224342b545a36c84dd9a825526e06e9a3e760f2fdda22f' { 'experimental-mode-0' }
        default { 'unknown-hash' }
    }
    @(
        'path=/system/lib/lib-rtpcore.so'
        "size=$rtpcoreSize"
        "sha256=$rtpcoreHash"
        "variant=$rtpcoreVariant"
    ) | Set-Content -LiteralPath $rtpcoreHashPath -Encoding ascii
} else {
    @(
        'path=/system/lib/lib-rtpcore.so'
        'sha256=unavailable'
        "adb_exit=$rtpcorePullExit"
        "details=$($rtpcorePullOutput -join ' ')"
    ) | Set-Content -LiteralPath $rtpcoreHashPath -Encoding utf8
    Write-Warning 'Could not read back /system/lib/lib-rtpcore.so; inspect ims-rtpcore-sha256.txt.'
}
Write-Host "[$(Get-Date -Format 'HH:mm:ss')] Finished ims-rtpcore-readback.so."
Save-DeviceOutput 'ipc-logging-mounts.txt' @('shell', 'mount')
Save-DeviceOutput 'ipc-logging-paths.txt' @('shell', 'ls', '-ld', '/sys/kernel/debug/ipc_logging', '/sys/kernel/debug/ipc_logging/mpss_IPCRTR/log', '/sys/kernel/debug/ipc_logging/local_IPCRTR/log', '/sys/kernel/debug/ipc_logging/kqmi_req_resp/log', '/sys/kernel/debug/ipc_logging/kqmi_ind/log')
$rings = @('mpss_IPCRTR', 'local_IPCRTR', 'kqmi_req_resp', 'kqmi_ind')
foreach ($ring in $rings) {
    Save-DeviceOutput "before-$ring.log" @('shell', 'cat', "/sys/kernel/debug/ipc_logging/$ring/log")
}
Save-DeviceOutput 'probe.txt' @('shell', $ProbePath, '--read-only')
foreach ($ring in $rings) {
    Save-DeviceOutput "after-$ring.log" @('shell', 'cat', "/sys/kernel/debug/ipc_logging/$ring/log")
}
Save-DeviceOutput 'logcat.txt' @('logcat', '-d', '-v', 'threadtime')
Save-DeviceOutput 'dmesg.txt' @('shell', 'dmesg')
$expectedRingFiles = @(
    foreach ($ring in $rings) {
        "before-$ring.log"
        "after-$ring.log"
    }
)
$missingRingFiles = @($expectedRingFiles | Where-Object {
    -not (Test-Path -LiteralPath (Join-Path $OutputDirectory $_) -PathType Leaf)
})
if ($missingRingFiles.Count -gt 0) {
    throw "Incomplete IPC/QMI ring capture. Missing: $($missingRingFiles -join ', '). Run this repository copy of collect-jason-ims-trace.ps1 and use a new OutputDirectory."
}
$ringSummary = foreach ($name in $expectedRingFiles) {
    if ($script:TimedOutCaptures.Contains($name)) {
        "$name=TIMED OUT"
    } else {
        $item = Get-Item -LiteralPath (Join-Path $OutputDirectory $name)
        "$name=$($item.Length) bytes"
    }
}
Write-Output ('IPC/QMI ring snapshots: ' + ($ringSummary -join '; '))
if ($script:TimedOutCaptures.Count -gt 0) {
    $timeoutPath = Join-Path $OutputDirectory 'capture-timeouts.txt'
    $script:TimedOutCaptures | Set-Content -LiteralPath $timeoutPath -Encoding ascii
    Write-Warning "Timed out after $CommandTimeoutSeconds seconds: $($script:TimedOutCaptures -join ', '). Partial results are saved in $OutputDirectory."
}

Write-Output "IMS diagnostic capture saved to: $OutputDirectory"
Write-Output 'Keep raw ring files private. Redact DATA payloads before sharing.'


