param(
    [Parameter(Mandatory=$true)][string]$Serial,
    [Parameter(Mandatory=$true)][string]$Bundle,
    [Parameter(Mandatory=$true)][string]$LogDirectory,
    [string]$Adb='adb',
    [switch]$VerifyOnly,
    [switch]$BootAnimation
)
$ErrorActionPreference='Stop'
$Bundle=(Resolve-Path -LiteralPath $Bundle).ProviderPath
$null=New-Item -ItemType Directory -Force -Path $LogDirectory
$LogDirectory=(Resolve-Path -LiteralPath $LogDirectory).ProviderPath
$manifest=Get-Content -Raw -LiteralPath (Join-Path $Bundle 'manifest.json') | ConvertFrom-Json
$required=@('jason-binderprobe','jason-sftest','servicemanager','surfaceflinger',
    'lib/libbinder.so','lib/libgui.so','lib/libui.so','lib/libsurfaceflinger.so','libEGL_adreno.so')
if($BootAnimation){$required+='bootanimation'}
if($manifest.files.Count -ne $required.Count){throw 'Unexpected bundle manifest.'}
foreach($name in $required) {
    $entry=@($manifest.files|Where-Object {$_.path -eq $name})
    $file=Join-Path $Bundle $name
    if($entry.Count -ne 1 -or (Get-Item -LiteralPath $file).Length -ne $entry[0].bytes -or
            (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $entry[0].sha256){throw "Bundle mismatch: $name"}
}
if($VerifyOnly){Write-Host 'All local hashes passed; device not accessed.';return}
$adbExe=(Get-Command $Adb -ErrorAction Stop).Source
$remote='/data/local/tmp/jason-sf-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
Set-Content -LiteralPath (Join-Path $LogDirectory 'remote.txt') -Value $remote
function Invoke-Adb {
    param([string[]]$Arguments,[string]$LogName,[switch]$AllowFailure,[switch]$Quiet)
    $saved=$ErrorActionPreference;$ErrorActionPreference='Continue'
    try{$lines=& $adbExe -s $Serial @Arguments 2>&1;$code=$LASTEXITCODE}finally{$ErrorActionPreference=$saved}
    $output=($lines|ForEach-Object {$_.ToString()}) -join [Environment]::NewLine
    if($LogName){Set-Content -LiteralPath (Join-Path $LogDirectory $LogName) -Encoding UTF8 -Value $output}
    if(-not $Quiet){Write-Host $output}
    if($code -ne 0 -and -not $AllowFailure){throw "adb failed ($code): $($Arguments -join ' ')"}
    return $output
}
$readback=Join-Path $LogDirectory 'readback'
$null=New-Item -ItemType Directory -Force -Path $readback
Copy-Item -LiteralPath (Join-Path $Bundle 'manifest.json') -Destination $readback
$testPassed=$false
try {
    $id=Invoke-Adb -Arguments @('shell','id')
    $product=Invoke-Adb -Arguments @('shell','getprop','ro.product.name')
    $device=Invoke-Adb -Arguments @('shell','getprop','ro.product.device')
    $version=Invoke-Adb -Arguments @('shell','getprop','ro.build.version.release')
    if($id -notmatch '(^|\s)uid=0\(' -or $product.Trim() -ne 'full_jason' -or $device.Trim() -ne 'jason' -or $version.Trim() -ne '4.4.4'){throw 'Requires root AOSP 4.4.4 full_jason support image.'}
    $null=Invoke-Adb -Arguments @('shell','cat','/proc/1/mountinfo') -LogName 'mounts-before.txt' -Quiet
    $rc=Invoke-Adb -Arguments @('shell','cat','/init.rc') -LogName 'init.rc.txt' -Quiet
    if($rc -match '(?m)^\s*service\s+(surfaceflinger|bootanim|zygote|servicemanager)\b'){throw 'Requires diagnostic init without framework/display services.'}
    foreach($property in @('ro.miui.ui.version.name','persist.gralloc.fb_commit','debug.jason.fb_pan')) {
        $v=Invoke-Adb -Arguments @('shell','getprop',$property) -Quiet
        if(($property -eq 'ro.miui.ui.version.name' -and $v.Trim()) -or ($property -ne 'ro.miui.ui.version.name' -and $v.Trim() -and $v.Trim() -ne '0')){throw "Unsupported property $property=$v"}
    }
    if($BootAnimation) {
        $disabled=Invoke-Adb -Arguments @('shell','getprop','debug.sf.nobootanimation') -Quiet
        if($disabled.Trim() -and $disabled.Trim() -ne '0'){throw 'Bootanimation is disabled by property.'}
        $files=Invoke-Adb -Arguments @('shell','ls','/data/local/bootanimation.zip','/system/media/bootanimation.zip','/system/media/bootanimation-encrypted.zip') -Quiet -AllowFailure
        if($files -match '(?m)^/(data|system)/.*\.zip\s*$'){throw 'This diagnostic currently expects the built-in Android logo, without an animation zip.'}
    }
    $null=Invoke-Adb -Arguments @('pull','/system/lib/egl/libEGL_adreno.so',(Join-Path $LogDirectory 'system-egl-before.so')) -Quiet
    $null=Invoke-Adb -Arguments @('shell','mkdir','-p',"$remote/lib")
    foreach($name in $required) {
        $null=Invoke-Adb -Arguments @('push',(Join-Path $Bundle $name),"$remote/$name") -Quiet
        $dest=Join-Path $readback ([IO.Path]::GetFileName($name))
        $null=Invoke-Adb -Arguments @('pull',"$remote/$name",$dest) -Quiet
        $entry=$manifest.files|Where-Object {$_.path -eq $name}
        if((Get-FileHash -Algorithm SHA256 -LiteralPath $dest).Hash -ne $entry.sha256){throw "Device hash mismatch: $name"}
        Write-Host "SHA256 device readback OK: $name"
    }
    $null=Invoke-Adb -Arguments @('shell','chmod','755',"$remote/jason-binderprobe","$remote/jason-sftest","$remote/servicemanager","$remote/surfaceflinger")
    if($BootAnimation){$null=Invoke-Adb -Arguments @('shell','chmod','755',"$remote/bootanimation")}
    $probe=Invoke-Adb -Arguments @('shell',"$remote/jason-binderprobe",'--probe') -LogName 'probe.txt'
    if($probe -notmatch 'kernel_protocol=8\b' -or $probe -notmatch 'PASS probe:'){throw 'Protocol preflight failed.'}
    $mode=if($BootAnimation){'--run-bootanim-shim'}else{'--run-sf-shim'}
    $result=Invoke-Adb -Arguments @('shell',"$remote/jason-binderprobe",$mode,$remote) -LogName 'test.txt'
    if($BootAnimation) {
        if($result -notmatch '(?m)^PASS BootAnimation integration:' -or $result -notmatch '(?m)^PASS boot observer: 12 captures' -or
                $result -notmatch 'PASS bootanimation exited normally' -or $result -notmatch 'PASS boot layer removed' -or
                @([regex]::Matches($result,'(?m)^PASS boot frame=')).Count -ne 12 -or $result -match '(?m)^(FAIL|REFUSE)\b'){throw 'Bootanimation gate failed; preserve logs.'}
    } elseif($result -notmatch '(?m)^PASS SurfaceFlinger integration:' -or $result -notmatch '(?m)^PASS layers: 8 EGL swaps' -or
            @([regex]::Matches($result,'(?m)^PASS phase=')).Count -ne 8 -or $result -match '(?m)^(FAIL|REFUSE)\b'){throw 'SurfaceFlinger gate failed; preserve logs.'}
    $testPassed=$true
} finally {
    $null=Invoke-Adb -Arguments @('shell','dmesg') -LogName 'dmesg.txt' -AllowFailure -Quiet
    $null=Invoke-Adb -Arguments @('shell','ps') -LogName 'post-ps.txt' -AllowFailure -Quiet
    $null=Invoke-Adb -Arguments @('shell','cat','/proc/1/mountinfo') -LogName 'mounts-after.txt' -AllowFailure -Quiet
    $null=Invoke-Adb -Arguments @('pull','/system/lib/egl/libEGL_adreno.so',(Join-Path $LogDirectory 'system-egl-after.so')) -AllowFailure -Quiet
    # This platform-tools build failed recursive pull into a Chinese local
    # directory (an empty truncated destination). Pull known files explicitly.
    $outputDirectory=Join-Path $LogDirectory 'device-output'
    $null=New-Item -ItemType Directory -Force -Path $outputDirectory
    $evidence=if($BootAnimation){@('bootanimation.dump','bootanimation-after.dump','bootanimation.maps','server.maps')+@(0..11|ForEach-Object {"bootanim-{0:d2}.ppm" -f $_;"bootanim-fb-{0:d2}.ppm" -f $_})}else{@('surfaceflinger.dump','client.maps','server.maps')+@(0..7|ForEach-Object {"phase-$_.ppm"})}
    foreach($name in $evidence) {
        $null=Invoke-Adb -Arguments @('pull',"$remote/$name",(Join-Path $outputDirectory $name)) -AllowFailure -Quiet
        if($testPassed) {
            $file=Get-Item -LiteralPath (Join-Path $outputDirectory $name) -ErrorAction Stop
            if(($name.EndsWith('.ppm') -and $file.Length -ne 6220817) -or $file.Length -eq 0){throw "Missing/truncated evidence: $name"}
        }
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'system-egl-before.so')) -and
            (Test-Path -LiteralPath (Join-Path $LogDirectory 'system-egl-after.so'))) {
        if((Get-FileHash -LiteralPath (Join-Path $LogDirectory 'system-egl-before.so')).Hash -ne
                (Get-FileHash -LiteralPath (Join-Path $LogDirectory 'system-egl-after.so')).Hash){throw 'Global system EGL changed unexpectedly.'}
        Write-Host 'Global system EGL hash unchanged.'
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'mounts-before.txt')) -and
            (Test-Path -LiteralPath (Join-Path $LogDirectory 'mounts-after.txt'))) {
        if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'mounts-before.txt')) -ne
                (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'mounts-after.txt'))){throw 'Global mounts changed unexpectedly.'}
        Write-Host 'Global mounts unchanged.'
    }
}
if($testPassed){$gate=if($BootAnimation){'BootAnimation'}else{'SurfaceFlinger'};Write-Host "$gate gate passed; captures/maps/dump collected. Evidence: $LogDirectory"}
