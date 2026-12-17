param(
    [Parameter(Mandatory=$true)][string]$SessionDirectory,
    [ValidateSet('Status','Stop')][string]$Action='Status',
    [string]$Adb='adb'
)
$ErrorActionPreference='Stop'
$SessionDirectory=(Resolve-Path -LiteralPath $SessionDirectory).ProviderPath
$session=Get-Content -Raw -LiteralPath (Join-Path $SessionDirectory 'session.json')|ConvertFrom-Json
if($session.mode -ne 'resident' -or $session.serial -notmatch '^[A-Za-z0-9_.:-]+$' -or
   $session.remote -notmatch '^/data/local/tmp/jason-fw-[0-9a-f]{12}$' -or [int]$session.supervisorPid -le 1){throw 'Invalid resident session record.'}
$adbExe=(Get-Command $Adb).Source
$remote=$session.remote;$sessionPid=[int]$session.supervisorPid
function Invoke-SessionAdb {
    param([string[]]$Arguments,[switch]$AllowFailure)
    $saved=$ErrorActionPreference;$ErrorActionPreference='Continue'
    try{$lines=& $adbExe -s $session.serial @Arguments 2>&1;$code=$LASTEXITCODE}finally{$ErrorActionPreference=$saved}
    $output=($lines|ForEach-Object {$_.ToString()}) -join [Environment]::NewLine
    if($code -ne 0 -and -not $AllowFailure){throw "adb failed: $($Arguments -join ' '): $output"}
    return $output
}
$id=Invoke-SessionAdb -Arguments @('shell','id')
if($id -notmatch 'uid=0\('){throw 'Root ADB is required.'}
$savedPid=Invoke-SessionAdb -Arguments @('shell','cat',"$remote/display-session.pid")
if($savedPid.Trim() -ne [string]$sessionPid){throw 'Phone session PID differs from the saved record.'}
$exe=Invoke-SessionAdb -Arguments @('shell','readlink',"/proc/$sessionPid/exe") -AllowFailure
$running=$exe.Trim() -eq "$remote/jason-frameworktest"
$live=Invoke-SessionAdb -Arguments @('shell','cat',"$remote/display-session-supervisor.log")
if($Action -eq 'Status'){
    $live|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $SessionDirectory 'session-live.txt')
    Write-Host "Resident supervisor PID $sessionPid running=$running"
    $live -split '\r?\n'|Where-Object {$_ -match '^(READY|SESSION|PASS display session|FAIL)'}|Select-Object -Last 7|Write-Host
    if(-not $running -and $live -notmatch '(?m)^PASS application/system_server gate:'){throw 'Session is not running and has no successful cleanup marker.'}
    return
}
if($running){
    $null=Invoke-SessionAdb -Arguments @('shell','touch',"$remote/stop-display-session")
    $deadline=(Get-Date).AddSeconds(45)
    do{
        Start-Sleep -Seconds 1
        $live=Invoke-SessionAdb -Arguments @('shell','cat',"$remote/display-session-supervisor.log")
        $exe=Invoke-SessionAdb -Arguments @('shell','readlink',"/proc/$sessionPid/exe") -AllowFailure
        $running=$exe.Trim() -eq "$remote/jason-frameworktest"
    }while($running -and (Get-Date) -lt $deadline)
}
# The last poll may read the log just before cleanup, then observe PID exit.
# Refresh after that exit so successful final markers are not lost in a race.
$live=Invoke-SessionAdb -Arguments @('shell','cat',"$remote/display-session-supervisor.log")
$live|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $SessionDirectory 'session-live.txt')
if($running){throw 'Graceful stop did not finish; preserve logs and inspect the recorded PID.'}
if($live -notmatch '(?m)^PASS display session stopped reason=stop-file elapsed_ms=\d+' -or
   $live -notmatch '(?m)^PASS framework owned descendants reaped' -or
   $live -notmatch '(?m)^PASS private app graphics tmpfs unmounted' -or
   $live -notmatch '(?m)^PASS keystore private tmpfs unmounted' -or
   $live -notmatch '(?m)^PASS application/system_server gate:' -or $live -match '(?m)^(FAIL|REFUSE)\b'){
    throw 'Resident session did not report a clean stop.'
}
$checks=@{
    'mounts'=@('cat','/proc/1/mountinfo');'sockets'=@('ls','-l','/dev/socket');
    'properties'=@('getprop');'app-graphics'=@('ls','-l','/dev/ion','/dev/kgsl-3d0','/dev/graphics/fb0');
    'routes'=@('cat','/proc/net/route');'ipv6-routes'=@('cat','/proc/net/ipv6_route');
    'interfaces'=@('ls','/sys/class/net');'netns'=@('readlink','/proc/1/ns/net')
}
foreach($name in $checks.Keys){
    $value=Invoke-SessionAdb -Arguments (@('shell')+$checks[$name])
    $value|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $SessionDirectory "session-$name-after.txt")
    $before=(Get-Content -Raw -LiteralPath (Join-Path $SessionDirectory "net-$name-before.txt")).TrimEnd()
    if($value.TrimEnd() -cne $before){throw "Global state changed after Stop: $name"}
}
$cgroups=Invoke-SessionAdb -Arguments @('shell','cat','/proc/cgroups')
$cgroups|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $SessionDirectory 'session-cgroups-after.txt')
$beforeGroups=Get-Content -Raw -LiteralPath (Join-Path $SessionDirectory 'cgroups-before.txt')
foreach($controller in @('cpu','cpuacct')){
    $pattern='(?m)^'+$controller+'\s+\d+\s+(\d+)\s+1\s*$'
    if($beforeGroups -notmatch $pattern){throw "Missing baseline controller $controller"};$beforeCount=$Matches[1]
    if($cgroups -notmatch $pattern -or $Matches[1] -ne $beforeCount){throw "Cgroup count changed after Stop: $controller"}
}
$out=Join-Path $SessionDirectory 'session-output';$null=New-Item -ItemType Directory -Force -Path $out
$evidence=@('display-wakelock.txt','display-session-query.txt','display-session-power.dump','display-holder.status','display-holder.maps',
    'display-late/home-capture.txt','display-late/home-surfaceflinger.dump','home-capture.txt','home-surfaceflinger.dump')
foreach($round in 0..2){foreach($prefix in @('','display-late/')){
    $evidence+=($prefix+('home-{0:d2}.ppm' -f $round));$evidence+=($prefix+('home-fb-{0:d2}.ppm' -f $round))
}}
foreach($name in $evidence){$null=Invoke-SessionAdb -Arguments @('pull',"$remote/$name",(Join-Path $out $name.Replace('/','-')))}
$result=@{stopped=(Get-Date -Format o);supervisorPid=$sessionPid;reason='stop-file';ownedDescendantsReaped=$true;globalChecks=@($checks.Keys)+@('cpu/cpuacct group counts');automaticBootStartup=$false}
$result|ConvertTo-Json|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $SessionDirectory 'session-stop-result.json')
Write-Host "Resident display stopped cleanly. Evidence: $SessionDirectory"
