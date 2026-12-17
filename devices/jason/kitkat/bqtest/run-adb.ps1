param(
    [Parameter(Mandatory = $true)][string]$Serial,
    [string]$Bundle = '',
    [string]$LogDirectory = (Get-Location).ProviderPath,
    [string]$Adb = 'adb',
    [switch]$CandidateEgl,
    [switch]$VerifyOnly
)

$ErrorActionPreference = 'Stop'
if (-not $Bundle) { $Bundle = $PSScriptRoot }
$Bundle = (Resolve-Path -LiteralPath $Bundle).ProviderPath
$null = New-Item -ItemType Directory -Force -Path $LogDirectory
$LogDirectory = (Resolve-Path -LiteralPath $LogDirectory).ProviderPath
$manifest = Get-Content -Raw -LiteralPath (Join-Path $Bundle 'manifest.json') | ConvertFrom-Json
$required = @('jason-binderprobe', 'jason-bqtest', 'servicemanager', 'lib/libbinder.so', 'lib/libgui.so', 'lib/libui.so')
if ($CandidateEgl) { $required += 'libEGL_adreno.so' }
if ($manifest.files.Count -ne $required.Count) { throw 'Unexpected bundle manifest.' }
foreach ($name in $required) {
    $entry = @($manifest.files | Where-Object { $_.path -eq $name })
    if ($entry.Count -ne 1) { throw "Missing or duplicate manifest entry: $name" }
    $file = Join-Path $Bundle $name
    if ((Get-Item -LiteralPath $file).Length -ne $entry[0].bytes -or
        (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $entry[0].sha256) {
        throw "Local bundle hash mismatch: $name"
    }
}
if ($VerifyOnly) { Write-Host 'Local bundle SHA256 verification passed; no device accessed.'; return }
$adbExe = (Get-Command $Adb -ErrorAction Stop).Source
$remote = '/data/local/tmp/jason-bq-' + [Guid]::NewGuid().ToString('N').Substring(0, 12)

function Invoke-Adb {
    param([string[]]$Arguments, [string]$LogName, [switch]$AllowFailure, [switch]$Quiet)
    $savedPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $lines = & $adbExe -s $Serial @Arguments 2>&1
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $savedPreference }
    $output = ($lines | ForEach-Object { $_.ToString() }) -join [Environment]::NewLine
    if ($LogName) { Set-Content -LiteralPath (Join-Path $LogDirectory $LogName) -Encoding UTF8 -Value $output }
    if (-not $Quiet) { Write-Host $output }
    if ($code -ne 0 -and -not $AllowFailure) { throw "adb failed ($code): $($Arguments -join ' ')" }
    return $output
}

function Send-Verified {
    param([string]$Name)
    $destination = "$remote/$Name"
    $null = Invoke-Adb -Arguments @('push', (Join-Path $Bundle $Name), $destination)
    $readback = Join-Path $readbackDirectory ([IO.Path]::GetFileName($Name))
    $null = Invoke-Adb -Arguments @('pull', $destination, $readback)
    $expected = $manifest.files | Where-Object { $_.path -eq $Name }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $readback).Hash -ne $expected.sha256) {
        throw "Device readback hash mismatch: $Name"
    }
    Write-Host "SHA256 device readback OK: $Name"
}

$readbackDirectory = Join-Path $LogDirectory ('jason-bq-readback-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $readbackDirectory
Copy-Item -LiteralPath (Join-Path $Bundle 'manifest.json') -Destination $readbackDirectory
try {
    $identity = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'id')
    $product = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'getprop', 'ro.product.name')
    $device = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'getprop', 'ro.product.device')
    Set-Content -LiteralPath (Join-Path $LogDirectory 'jason-bq-context.txt') -Encoding UTF8 -Value @($identity, $product, $device)
    if ($identity -notmatch '(^|\s)uid=0\(' -or $product.Trim() -ne 'full_jason' -or $device.Trim() -ne 'jason') {
        throw 'This test requires the root-ADB full_jason stage-1 support image.'
    }
    $null = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'mkdir', '-p', "$remote/lib")
    Send-Verified -Name 'jason-binderprobe'
    $null = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'chmod', '755', "$remote/jason-binderprobe")
    $probe = Invoke-Adb -Arguments @('shell', "$remote/jason-binderprobe", '--probe') -LogName 'jason-bq-probe.txt'
    # Old adbd may report transport success for a nonzero remote exit. Check
    # explicit completion text as well as adb's host exit code.
    if ($probe -notmatch 'kernel_protocol=8\b' -or $probe -notmatch 'PASS probe:' -or $probe -match '(?m)^(FAIL|REFUSE)\b') {
        throw 'Protocol-8 preflight did not pass. Preserve the probe log; no candidate daemon was started.'
    }
    foreach ($name in @($required | Where-Object { $_ -ne 'jason-binderprobe' })) { Send-Verified -Name $name }
    $null = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'chmod', '755', "$remote/jason-bqtest", "$remote/servicemanager")
    $mode = if ($CandidateEgl) { '--run-bq-shim' } else { '--run-bq' }
    $result = Invoke-Adb -Arguments @('shell', "$remote/jason-binderprobe", $mode, $remote) -LogName 'jason-bq-test.txt'
    if ($result -notmatch '(?m)^PASS BufferQueue integration:' -or
        $result -notmatch '(?m)^PASS client: 4 CPU frames' -or
        $result -notmatch '(?m)^PASS consumer: 12 full-buffer checks' -or
        $result -match '(?m)^(FAIL|REFUSE)\b') {
        throw 'BufferQueue integration did not pass. Preserve the complete test and dmesg logs.'
    }
    Write-Host "BufferQueue test completed. Logs: $LogDirectory"
} finally {
    try {
        $null = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'dmesg') -LogName 'jason-bq-dmesg.txt' -AllowFailure -Quiet
        $null = Invoke-Adb -Arguments @('shell', '/system/bin/toolbox', 'ps') -LogName 'jason-bq-post-ps.txt' -AllowFailure -Quiet
    } catch { Write-Warning "Could not save dmesg: $_" }
}
