param([Parameter(Mandatory=$true)][string]$Out,[Parameter(Mandatory=$true)][string]$Destination,[switch]$BootAnimation)
$ErrorActionPreference='Stop'
$Out=(Resolve-Path -LiteralPath $Out).ProviderPath
$null=New-Item -ItemType Directory -Force -Path (Join-Path $Destination 'lib')
$Destination=(Resolve-Path -LiteralPath $Destination).ProviderPath
$names=@('jason-binderprobe','jason-sftest','servicemanager','surfaceflinger',
    'lib/libbinder.so','lib/libgui.so','lib/libui.so','lib/libsurfaceflinger.so','libEGL_adreno.so')
if($BootAnimation){$names+='bootanimation'}
foreach($name in $names) {
    $source=if($name -eq 'libEGL_adreno.so'){'lib/egl/libEGL_adreno.so'}elseif($name.StartsWith('lib/')){$name}else{"bin/$name"}
    Copy-Item -LiteralPath (Join-Path $Out $source) -Destination (Join-Path $Destination $name)
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'run-adb.ps1') -Destination $Destination
$files=foreach($name in $names) {
    $file=Join-Path $Destination $name
    [ordered]@{path=$name;bytes=(Get-Item -LiteralPath $file).Length;sha256=(Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash.ToLower()}
}
$purpose=if($BootAnimation){'AOSP 4.4.4 isolated BootAnimation gate'}else{'AOSP 4.4.4 isolated SurfaceFlinger gate'}
[ordered]@{date=(Get-Date -Format 'yyyy-MM-dd');purpose=$purpose;files=@($files)} |
    ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8 -LiteralPath (Join-Path $Destination 'manifest.json')
Write-Host "Prepared $($names.Count) artifacts at $Destination"
