# Read-only Android collection, compatible with Windows PowerShell 5.1.
# Does not clear logs, load drivers, change Wi-Fi, restart ADB or reboot.
[CmdletBinding()]
param(
    [string]$AdbPath = 'adb',
    [string]$Serial = 'e25edce5',
    [string]$OutputDirectory = '',
    [ValidateRange(5, 120)][int]$TimeoutSeconds = 25
)
$ErrorActionPreference = 'Stop'
$adbCommand = Get-Command -Name $AdbPath -CommandType Application -ErrorAction Stop
$adbExecutable = $adbCommand.Source
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path (Get-Location).Path ('jason-wifi-log-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
}
if (Test-Path -LiteralPath $OutputDirectory) {
    throw "Output directory already exists; select a new directory: $OutputDirectory"
}
$output = New-Item -ItemType Directory -Path $OutputDirectory
$encoding = New-Object System.Text.UTF8Encoding($false)

function Quote-NativeArgument([string]$Value) {
    if ($Value.Length -gt 0 -and $Value -notmatch '[\s"]') { return $Value }
    # Windows CommandLineToArgvW quoting, including quotes/trailing backslashes.
    $escaped = [regex]::Replace($Value, '(\\*)"', '$1$1\"')
    $escaped = [regex]::Replace($escaped, '(\\+)$', '$1$1')
    return '"' + $escaped + '"'
}

function Invoke-AdbCapture([string]$Name, [string[]]$AdbArguments) {
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $adbExecutable
    $start.Arguments = (($AdbArguments | ForEach-Object { Quote-NativeArgument $_ }) -join ' ')
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = New-Object System.Diagnostics.Process
    $process.StartInfo = $start
    [void]$process.Start()
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $timedOut = -not $process.WaitForExit($TimeoutSeconds * 1000)
    if ($timedOut) {
        try { $process.Kill() } catch { Write-Warning "Cannot stop timed-out adb client: $_" }
    }
    $process.WaitForExit()
    $outText = $stdout.GetAwaiter().GetResult()
    $errText = $stderr.GetAwaiter().GetResult()
    $exitCode = $process.ExitCode
    $process.Dispose()
    # KitKat's legacy adb shell can return host status 0 for remote failure,
    # and merge remote stderr into stdout. Keep an explicit final-command code.
    $remoteExitCode = $null
    if ($AdbArguments.Length -ge 4 -and $AdbArguments[2] -eq 'shell') {
        $marker = [regex]::Match($outText, '[\r\n]+__JASON_REMOTE_EXIT__=(\d+)[\r\n]*\z')
        if ($marker.Success) {
            $remoteExitCode = [int]$marker.Groups[1].Value
            $outText = $outText.Substring(0, $marker.Index)
        }
    }
    [IO.File]::WriteAllText((Join-Path $output.FullName ($Name + '.txt')), $outText, $encoding)
    [IO.File]::WriteAllText((Join-Path $output.FullName ($Name + '.stderr.txt')), $errText, $encoding)
    $record = [pscustomobject]@{
        name = $Name; arguments = $AdbArguments; adbExitCode = $exitCode
        remoteFinalExitCode = $remoteExitCode
        timedOut = $timedOut; stdoutBytes = $encoding.GetByteCount($outText)
        stderrBytes = $encoding.GetByteCount($errText)
    }
    [IO.File]::WriteAllText((Join-Path $output.FullName ($Name + '.result.json')),
        ($record | ConvertTo-Json -Depth 4), $encoding)
    if ($exitCode -ne 0 -or $timedOut -or
        ($null -ne $remoteExitCode -and $remoteExitCode -ne 0)) {
        Write-Warning "$Name failed or timed out; stdout/stderr preserved, collection continues."
    }
    return $outText
}

$state = Invoke-AdbCapture 'adb-state' @('-s', $Serial, 'get-state')
if ($state.Trim() -ne 'device') {
    throw "Device is unavailable or unauthorized. Details saved in $($output.FullName)"
}
$commands = [ordered]@{
    'identity' = 'id; getprop ro.build.fingerprint; getprop ro.build.version.release; cat /proc/version; date; cat /proc/uptime'
    'dmesg' = 'dmesg'
    'logcat' = 'logcat -d -v threadtime'
    'properties' = 'getprop'
    'wifi-nodes' = 'ls -ld /dev/log /dev/kmsg /sys/module/wlan /sys/module/qca_cld3_wlan /sys/class/net/wlan0; ls -l /system/lib/modules/qca_cld3_wlan.ko /system/vendor/lib/modules/qca_cld3_wlan.ko; cat /proc/modules'
    'wifi-network' = 'cat /proc/net/dev; cat /proc/net/route; ip addr show dev wlan0; ip route show; ls -l /data/system/wpa_supplicant /data/misc/wifi/sockets'
    'wifi-firmware' = 'cat /sys/module/firmware_class/parameters/path; cat /proc/mounts; ls -ld /lib/firmware /firmware/image /vendor/firmware_mnt/image; ls -l /firmware/image/wlan* /vendor/firmware_mnt/image/wlan/qca_cld; ls -l /dev/block/platform/soc/by-name/modem /dev/block/platform/soc/by-name/persist'
    'wifi-framework' = 'dumpsys wifi'
    'subsystems' = 'cat /sys/bus/msm_subsys/devices/subsys*/name; cat /sys/bus/msm_subsys/devices/subsys*/state'
}
foreach ($item in $commands.GetEnumerator()) {
    $remote = $item.Value + '; rc=$?; echo; echo __JASON_REMOTE_EXIT__=$rc'
    $null = Invoke-AdbCapture $item.Key @('-s', $Serial, 'shell', $remote)
}
Write-Output "Saved read-only diagnostics: $($output.FullName)"
Write-Output 'A failed logcat is preserved separately; dmesg and remaining checks still run.'
