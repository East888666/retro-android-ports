param(
    [Parameter(Mandatory=$true)][string]$Serial,
    [Parameter(Mandatory=$true)][string]$Bundle,
    [Parameter(Mandatory=$true)][string]$LogDirectory,
    [string]$Adb='adb',
    [switch]$VerifyOnly,
    [switch]$SystemServer,
    [switch]$DisplayServer,
    [switch]$QueryServer,
    [switch]$NetworkServer,
    [switch]$StorageServer,
    [switch]$MediaServer,
    [switch]$KeystoreServer,
    [switch]$AppServer,
    [switch]$Resident,
    [ValidateRange(0,3590)][int]$HoldSeconds=0
)
$ErrorActionPreference='Stop'
if($Resident -and $HoldSeconds){throw 'Resident and HoldSeconds are mutually exclusive.'}
if($Resident){$AppServer=$true}
if($HoldSeconds -and -not $AppServer){throw 'HoldSeconds requires AppServer.'}
if($AppServer){$KeystoreServer=$true}
if($KeystoreServer){$MediaServer=$true}
if($MediaServer){$StorageServer=$true}
if($StorageServer){$NetworkServer=$true}
if($NetworkServer){$QueryServer=$true}
if($QueryServer){$DisplayServer=$true}
if($DisplayServer){$SystemServer=$true}
$Bundle=(Resolve-Path -LiteralPath $Bundle).ProviderPath
if(Test-Path -LiteralPath $LogDirectory){throw 'Use a new evidence directory.'}
$null=New-Item -ItemType Directory -Path $LogDirectory
$LogDirectory=(Resolve-Path -LiteralPath $LogDirectory).ProviderPath
$m=Get-Content -Raw -LiteralPath (Join-Path $Bundle 'manifest.json')|ConvertFrom-Json
if(($Resident -or $HoldSeconds) -and 'Lretro/jason/DisplaySession;' -notin $m.probeClasses){throw 'Rebuild the display-session probe and bundle first.'}
$required=@('jason-frameworktest','app_process','dalvikvm','dexopt','probe.jar','libEGL_adreno.so','lib/libandroid_runtime.so','lib/libandroid_servers.so','lib/libbinder.so','lib/libdvm.so')
if($SystemServer){$required+=@('servicemanager','installd','service')}
if($DisplayServer){$required+=@('surfaceflinger','jason-sftest','dumpsys','healthd')}
if($QueryServer){$required+=@('usr/keylayout/Generic.kl','usr/keychars/Generic.kcm','usr/keychars/Virtual.kcm','usr/icu/icudt51l.dat','usr/share/zoneinfo/tzdata','usr/share/bmd/RFFspeed_501.bmd','usr/share/bmd/RFFstd_501.bmd')}
if($NetworkServer){$required+=@('netd','ndc','iptables','ip6tables','ip','tc')}
if($StorageServer){$required+=@('vold','vdc','fstab.diagnostic')}
if($MediaServer){$required+=@('mediaserver','media-hw/audio.primary.default.so','media-hw/audio_policy.default.so','media-hw/local_time.default.so','media-etc/audio_policy.conf','media-etc/audio_effects.conf')}
if($KeystoreServer){$required+=@('keystore','keystore-hw/keystore.default.so')}
foreach($name in $required){if(@($m.files|Where-Object {$_.path -eq $name}).Count -ne 1){throw "Missing/duplicate candidate $name"}}
foreach($f in $m.files){
    if($f.path -notmatch '^(lib/|media-hw/|media-etc/|keystore-hw/|usr/(icu/|keylayout/|keychars/|share/(zoneinfo/|bmd/)))?[A-Za-z0-9_.+-]+$' -or $f.path.Contains('..')){throw 'Unsafe manifest path.'}
    $file=Join-Path $Bundle $f.path
    if((Get-Item -LiteralPath $file).Length -ne $f.bytes -or (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $f.sha256){throw "Candidate mismatch: $($f.path)"}
}
if(@($m.files|Group-Object {[IO.Path]::GetFileName($_.path)}|Where-Object {$_.Count -gt 1}).Count){throw 'Duplicate candidate basenames would overwrite pullback evidence.'}
if($VerifyOnly){Write-Host 'Local framework bundle verified; phone not accessed.';return}
$adbExe=(Get-Command $Adb).Source
$remote='/data/local/tmp/jason-fw-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
Set-Content -LiteralPath (Join-Path $LogDirectory 'remote.txt') -Value $remote
Copy-Item -LiteralPath (Join-Path $Bundle 'manifest.json') -Destination $LogDirectory
function Invoke-Adb {
    param([string[]]$Arguments,[string]$LogName,[switch]$AllowFailure,[switch]$Quiet)
    $saved=$ErrorActionPreference;$ErrorActionPreference='Continue'
    try{$lines=& $adbExe -s $Serial @Arguments 2>&1;$code=$LASTEXITCODE}finally{$ErrorActionPreference=$saved}
    $output=($lines|ForEach-Object {$_.ToString()}) -join [Environment]::NewLine
    if($LogName){Set-Content -Encoding UTF8 -LiteralPath (Join-Path $LogDirectory $LogName) -Value $output}
    if(-not $Quiet){Write-Host $output}
    if($code -ne 0 -and -not $AllowFailure){throw "adb failed: $($Arguments -join ' ')"}
    return $output
}
function Save-NetworkState {
    param([string]$Phase)
    $checks=@{
        'mounts'=@('cat','/proc/1/mountinfo'); 'netns'=@('readlink','/proc/1/ns/net');
        'sockets'=@('ls','-l','/dev/socket'); 'properties'=@('getprop');
        'interfaces'=@('ls','/sys/class/net'); 'network-dev'=@('cat','/proc/net/dev');
        'routes'=@('cat','/proc/net/route'); 'ipv6-routes'=@('cat','/proc/net/ipv6_route');
        'rules'=@('/system/bin/ip','rule','list'); 'ipv6-rules'=@('/system/bin/ip','-6','rule','list');
        'links'=@('/system/bin/ip','-details','link','list');
        'addresses'=@('/system/bin/ip','-4','address','list');
        'ipv6-addresses'=@('/system/bin/ip','-6','address','list');
        'forwarding'=@('cat','/proc/sys/net/ipv4/ip_forward');
        'accept-ra'=@('cat','/proc/sys/net/ipv6/conf/default/accept_ra','/proc/sys/net/ipv6/conf/all/accept_ra','/proc/sys/net/ipv6/conf/lo/accept_ra');
        'ip-tables'=@('cat','/proc/net/ip_tables_names'); 'ip6-tables'=@('cat','/proc/net/ip6_tables_names');
        'cgroups'=@('cat','/proc/cgroups'); 'ps'=@('ps')
    }
    if($StorageServer){
        $checks['block-nodes']=@('ls','-lR','/dev/block');$checks['sys-block']=@('ls','-l','/sys/block')
        $checks['mnt']=@('ls','-lR','/mnt');$checks['app-asec']=@('ls','-ld','/data/app-asec')
    }
    if($MediaServer){
        $checks['media-dev']=@('ls','-lR','/dev/snd')
        $checks['media-hw']=@('ls','-l','/system/lib/hw')
        $checks['media-etc']=@('ls','-ld','/system/etc','/vendor/etc','/vendor/lib/hw')
        $checks['kmsg-node']=@('ls','-l','/dev/kmsg')
    }
    if($KeystoreServer){$checks['keystore-data']=@('ls','-ldR','/data/misc/keystore')}
    if($AppServer){
        $checks['app-files']=@('ls','/system/app');$checks['priv-app-files']=@('ls','/system/priv-app')
        $checks['app-graphics']=@('ls','-l','/dev/ion','/dev/kgsl-3d0','/dev/graphics/fb0')
    }
    foreach($name in $checks.Keys){$null=Invoke-Adb -Arguments (@('shell')+$checks[$name]) -LogName "net-$name-$Phase.txt" -Quiet -AllowFailure:($name -in @('app-asec','media-etc','media-dev','keystore-data'))}
    foreach($family in @('ip','ip6')){
        $program=if($family -eq 'ip'){'iptables'}else{'ip6tables'}
        $tables=Get-Content -LiteralPath (Join-Path $LogDirectory "net-$family-tables-$Phase.txt")
        foreach($table in $tables){
            $table=$table.Trim();if(-not $table){continue}
            if($table -notmatch '^[a-z]+$'){throw 'Unexpected global table name.'}
            $null=Invoke-Adb -Arguments @('shell',"/system/bin/$program",'-t',$table,'-S') -LogName "net-$program-$table-$Phase.txt"
        }
    }
    foreach($f in @($m.systemInputs|Where-Object {$_.path -match '^/system/bin/' -or $_.path -eq '/fstab.qcom'})){
        if($f.path -ne '/fstab.qcom' -and $f.path -notmatch '^/system/bin/[A-Za-z0-9_.+-]+$' -or $f.path.Contains('..')){throw 'Unsafe system input.'}
        $local=Join-Path $LogDirectory ("network-system-$Phase-"+[IO.Path]::GetFileName($f.path))
        $null=Invoke-Adb -Arguments @('pull',$f.path,$local)
        if((Get-FileHash -Algorithm SHA256 -LiteralPath $local).Hash -ne $f.sha256){throw "Global input mismatch $($f.path)"}
    }
}

$readback=Join-Path $LogDirectory 'readback';$inputs=Join-Path $LogDirectory 'system-inputs'
$null=New-Item -ItemType Directory -Force -Path $readback,$inputs
$passed=$false
$networkSnapshotted=$false
$residentActive=$false
$residentLaunched=$false
$sessionPid=0
try {
    $id=Invoke-Adb -Arguments @('shell','id')
    $product=Invoke-Adb -Arguments @('shell','getprop','ro.product.name') -Quiet
    $device=Invoke-Adb -Arguments @('shell','getprop','ro.product.device') -Quiet
    $release=Invoke-Adb -Arguments @('shell','getprop','ro.build.version.release') -Quiet
    $policy=Invoke-Adb -Arguments @('shell','getenforce') -Quiet
    if($id -notmatch 'uid=0\(' -or $product.Trim() -ne 'full_jason' -or $device.Trim() -ne 'jason' -or $release.Trim() -ne '4.4.4' -or $policy.Trim() -ne 'Permissive'){throw 'Requires the root/permissive AOSP 4.4.4 diagnostic full_jason image.'}
    $bootclasspath=Invoke-Adb -Arguments @('shell','echo $BOOTCLASSPATH') -LogName 'bootclasspath.txt' -Quiet
    if(-not $m.bootclasspath -or $bootclasspath.Trim() -ne $m.bootclasspath){throw 'Installed BOOTCLASSPATH differs from the candidate manifest.'}
    $persistDalvik=Invoke-Adb -Arguments @('shell','getprop','persist.sys.dalvik.vm.lib') -LogName 'persist-dalvik-before.txt' -Quiet
    if($SystemServer -and $persistDalvik.Trim() -ne 'libdvm.so'){throw 'system_server writes the Dalvik runtime property; requires an existing libdvm.so value.'}
    $init=Invoke-Adb -Arguments @('shell','cat','/init.rc') -LogName 'init.rc.txt' -Quiet
    if($init -match '(?m)^\s*service\s+(zygote|surfaceflinger|servicemanager)\b'){throw 'Requires diagnostic init without framework/display services.'}
    $null=Invoke-Adb -Arguments @('shell','cat','/proc/1/mountinfo') -LogName 'mounts-before.txt' -Quiet
    $null=Invoke-Adb -Arguments @('shell','cat','/proc/cgroups') -LogName 'cgroups-before.txt' -Quiet
    $null=Invoke-Adb -Arguments @('shell','ls','-l','/dev/input') -LogName 'input-before.txt' -Quiet
    $null=Invoke-Adb -Arguments @('shell','ls','-l','/dev/socket') -LogName 'sockets-before.txt' -Quiet
    $null=Invoke-Adb -Arguments @('shell','getprop') -LogName 'properties-before.txt' -Quiet
    if($QueryServer){
        $null=Invoke-Adb -Arguments @('shell','ps') -LogName 'pre-ps.txt' -Quiet
        $null=Invoke-Adb -Arguments @('shell','ls','-lR','/system/usr') -LogName 'usr-before.txt' -Quiet
        $null=Invoke-Adb -Arguments @('shell','ls','/sys/class/net') -LogName 'interfaces-before.txt' -Quiet
        $null=Invoke-Adb -Arguments @('shell','cat','/proc/net/route') -LogName 'routes-before.txt' -Quiet
        $null=Invoke-Adb -Arguments @('shell','cat','/proc/sys/net/ipv4/ip_forward') -LogName 'forwarding-before.txt' -Quiet
    }
    if($NetworkServer){
        foreach($service in @('netd','vold','mediaserver','keystore','zygote','surfaceflinger','servicemanager')){
            $state=Invoke-Adb -Arguments @('shell','getprop',"init.svc.$service") -Quiet
            if($state.Trim() -and $state.Trim() -ne 'stopped'){throw "Requires stopped init service $service"}
        }
        Save-NetworkState -Phase 'before';$networkSnapshotted=$true
        if($AppServer){
            foreach($folder in @('app','priv-app')){
                $actual=@(Get-Content -LiteralPath (Join-Path $LogDirectory "net-$folder-files-before.txt")|ForEach-Object {$_.Trim()}|Where-Object {$_}|Sort-Object)
                $expected=@($m.applicationInputs|Where-Object {$_ -like "/system/$folder/*"}|ForEach-Object {[IO.Path]::GetFileName($_)}|Sort-Object)
                if(-not $expected.Count -or ($actual -join "`n") -cne ($expected -join "`n")){throw "Installed $folder inventory differs from bundle."}
            }
        }
        $pre=Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'net-ps-before.txt')
        if($pre -match '(?m)\s(?:/system/bin/)?(?:netd|vold|mediaserver|keystore|system_server|zygote|surfaceflinger|servicemanager)\s*$'){throw 'Existing runtime/daemon process.'}
    }
    foreach($property in @('ro.miui.ui.version.name','persist.gralloc.fb_commit','debug.jason.fb_pan')){
        $v=Invoke-Adb -Arguments @('shell','getprop',$property) -Quiet
        if(($property -eq 'ro.miui.ui.version.name' -and $v.Trim()) -or ($property -ne 'ro.miui.ui.version.name' -and $v.Trim() -and $v.Trim() -ne '0')){throw "Unsupported property $property=$v"}
    }
    $null=Invoke-Adb -Arguments @('pull','/system/lib/egl/libEGL_adreno.so',(Join-Path $LogDirectory 'egl-before.so')) -Quiet
    $null=Invoke-Adb -Arguments @('pull','/system/bin/app_process',(Join-Path $LogDirectory 'app-process-before.elf')) -Quiet
    foreach($f in $m.systemInputs){
        if($f.path -ne '/fstab.qcom' -and $f.path -notmatch '^/system/[A-Za-z0-9_./-]+$' -or $f.path.Contains('..')){throw 'Unsafe installed-input path.'}
        $file=Join-Path $inputs ([IO.Path]::GetFileName($f.path))
        $null=Invoke-Adb -Arguments @('pull',$f.path,$file) -Quiet
        if((Get-Item -LiteralPath $file).Length -ne $f.bytes -or (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $f.sha256){throw "Installed input differs from build: $($f.path)"}
    }
    Write-Host "Installed input hashes passed: $($m.systemInputs.Count) files."
    $null=Invoke-Adb -Arguments @('shell','mkdir','-p',"$remote/lib") -Quiet
    if($QueryServer){$null=Invoke-Adb -Arguments @('shell','mkdir','-p',"$remote/usr/icu","$remote/usr/keylayout","$remote/usr/keychars","$remote/usr/share/zoneinfo","$remote/usr/share/bmd") -Quiet}
    if($MediaServer){$null=Invoke-Adb -Arguments @('shell','mkdir','-p',"$remote/media-hw","$remote/media-etc") -Quiet}
    if($KeystoreServer){$null=Invoke-Adb -Arguments @('shell','mkdir',"$remote/keystore-hw") -Quiet}
    foreach($f in $m.files){
        $null=Invoke-Adb -Arguments @('push',(Join-Path $Bundle $f.path),"$remote/$($f.path)") -Quiet
        $file=Join-Path $readback ([IO.Path]::GetFileName($f.path))
        $null=Invoke-Adb -Arguments @('pull',"$remote/$($f.path)",$file) -Quiet
        if((Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $f.sha256){throw "Candidate pullback mismatch: $($f.path)"}
    }
    Write-Host "Candidate readback hashes passed: $($m.files.Count) files."
    $executables=@("$remote/jason-frameworktest","$remote/app_process","$remote/dalvikvm","$remote/dexopt")
    if($SystemServer){$executables+=@("$remote/servicemanager","$remote/installd","$remote/service")}
    if($DisplayServer){$executables+=@("$remote/surfaceflinger","$remote/jason-sftest","$remote/dumpsys","$remote/healthd")}
    $null=Invoke-Adb -Arguments (@('shell','chmod','755')+$executables) -Quiet
    if($NetworkServer){$executables+=@('netd','ndc','iptables','ip6tables','ip','tc')|ForEach-Object {"$remote/$_"};$null=Invoke-Adb -Arguments (@('shell','chmod','755')+$executables) -Quiet}
    if($StorageServer){$null=Invoke-Adb -Arguments @('shell','chmod','755',"$remote/vold","$remote/vdc") -Quiet}
    if($MediaServer){$null=Invoke-Adb -Arguments @('shell','chmod','755',"$remote/mediaserver") -Quiet}
    if($KeystoreServer){$null=Invoke-Adb -Arguments @('shell','chmod','755',"$remote/keystore") -Quiet}
    $mode=if($Resident){'--app-session'}elseif($AppServer){'--app-server'}elseif($KeystoreServer){'--keystore-server'}elseif($MediaServer){'--media-server'}elseif($StorageServer){'--storage-server'}elseif($NetworkServer){'--network-server'}elseif($QueryServer){'--query-server'}elseif($DisplayServer){'--display-server'}elseif($SystemServer){'--system-server'}else{'--run'}
    $testArguments=@('shell',"$remote/jason-frameworktest",$mode,$remote)
    if($HoldSeconds){$testArguments+=[string]$HoldSeconds; Write-Host "Holding verified Home display for up to $HoldSeconds seconds. Stop with: adb -s $Serial shell touch $remote/stop-display-session"}
    $test=Invoke-Adb -Arguments $testArguments -LogName 'test.txt'
    if($Resident){
        if($test -notmatch '(?m)^LAUNCHED display session supervisor=(\d+) log='){throw 'Resident supervisor launch missing.'}
        $sessionPid=[int]$Matches[1];$residentLaunched=$true
        $session=@{serial=$Serial;remote=$remote;supervisorPid=$sessionPid;started=(Get-Date -Format o);mode='resident';verifiedBeyondIdle=$false;automaticBootStartup=$false}
        $session|ConvertTo-Json|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $LogDirectory 'session.json')
        $deadline=(Get-Date).AddSeconds(300);$announced=$false
        while((Get-Date) -lt $deadline){
            $live=Invoke-Adb -Arguments @('shell','cat',"$remote/display-session-supervisor.log") -LogName 'session-live.txt' -Quiet
            $exe=Invoke-Adb -Arguments @('shell','readlink',"/proc/$sessionPid/exe") -Quiet -AllowFailure
            if($exe.Trim() -ne "$remote/jason-frameworktest"){throw 'Resident supervisor vanished; preserve setup logs.'}
            if($live -match '(?m)^(FAIL|REFUSE)\b' -or $live -match '(?m)^PASS application/system_server gate:'){throw 'Resident session exited before readiness; preserve logs.'}
            if(-not $announced -and $live -match '(?m)^READY display session '){Write-Host 'Desktop session ready; checking pixels after the 60-second idle timeout.';$announced=$true}
            if($live -match ('(?m)^READY display session supervisor='+$sessionPid+' seconds=0 stop_file=') -and $live -match '(?m)^PASS display session late pixels elapsed_ms=(\d+)' -and [int64]$Matches[1] -ge 65000){
                $session.verifiedBeyondIdle=$true
                $session|ConvertTo-Json|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $LogDirectory 'session.json')
                $residentActive=$true
                Write-Host "Resident display is running on the phone. Evidence/session: $LogDirectory"
                Write-Host 'Use manage-display.ps1 -Action Status or Stop -SessionDirectory with this directory.'
                return
            }
            Start-Sleep -Seconds 3
        }
        throw 'Resident startup/late-capture timeout.'
    }
    if($test -notmatch '(?m)^PASS readonly app_process self-reexec bind candidate_inode=\d+ original_inode=\d+'){throw 'Candidate absolute app_process self-exec path was not verified.'}
    if($SystemServer){
        $gate=if($AppServer){'application/system_server'}elseif($KeystoreServer){'keystore/system_server'}elseif($MediaServer){'media/system_server'}elseif($StorageServer){'storage/system_server'}elseif($NetworkServer){'network/system_server'}elseif($QueryServer){'query/system_server'}elseif($DisplayServer){'display/system_server'}else{'system_server bootstrap'}
        if($test -notmatch ('(?m)^PASS '+[regex]::Escape($gate)+' gate:') -or $test -notmatch '(?m)^PASS Binder registry contains power \+ batterystats/usagestats/appops; ActivityManager\.main returned' -or $test -match '(?m)^(FAIL|REFUSE)\b'){throw "$gate gate failed; preserve logs."}
        if($DisplayServer -and $test -notmatch '(?m)^PASS default display \+ PackageManager \+ Binder package/activity registered'){throw 'Display/package/activity evidence missing.'}
        if($QueryServer -and $test -notmatch '(?m)^PASS read-only Activity/Package/Display/Input queries: 3 rounds;'){throw 'Read-only framework query evidence missing.'}
        $ownedPids=@()
        if($test -match '(?m)^OWNED systemserver supervisor=(\d+) servicemanager=(\d+) installd=(\d+) zygote=(\d+)'){$ownedPids+=@($Matches[1],$Matches[2],$Matches[3],$Matches[4])}
        if($test -match '(?m)^SYSTEM_SERVER bootstrap pid=(\d+)'){$ownedPids+=$Matches[1]}
        if($DisplayServer -and $test -match '(?m)^OWNED display surfaceflinger=(\d+)'){$ownedPids+=$Matches[1]}
        if($DisplayServer -and $test -match '(?m)^OWNED battery healthd=(\d+)'){$ownedPids+=$Matches[1]}
        if($NetworkServer){
            if($test -notmatch '(?m)^PASS NetworkManagementService connected to real isolated netd; 3 remote query rounds'){throw 'Real NMS query evidence missing.'}
            if($test -match '(?m)^OWNED network netd=(\d+)'){$ownedPids+=$Matches[1]}
            if($test -match '(?m)^OWNED properties pid=(\d+)'){$ownedPids+=$Matches[1]}
        }
        if($StorageServer){
            if($test -notmatch '(?m)^PASS MountService connected to real isolated vold; ASEC scan returned; NotificationManager registered'){throw 'Real MountService/vold evidence missing.'}
            if($test -match '(?m)^OWNED storage vold=(\d+)'){$ownedPids+=$Matches[1]}
        }
        if($MediaServer){
            if($test -notmatch '(?m)^PASS AudioService constructor returned; real remote audio \+ discard PCM: 3 rounds; no physical audio test'){throw 'Real media query evidence missing.'}
            if($test -notmatch '(?m)^PASS media FD audit: no block or non-whitelisted character devices'){throw 'Media open-FD device audit missing.'}
            if($test -match '(?m)^OWNED media mediaserver=(\d+)'){$ownedPids+=$Matches[1]}
        }
        if($KeystoreServer){
            if($test -notmatch '(?m)^PASS real keystore: three UID1000 Binder CRUD/software RSA rounds;' -or $test -notmatch '(?m)^PASS keystore FD audit:' -or $test -notmatch '(?m)^PASS keystore private tmpfs unmounted'){throw 'Keystore evidence missing.'}
            if($test -match '(?m)^OWNED keystore pid=(\d+)'){$ownedPids+=$Matches[1]}
        }
        $expected=if($KeystoreServer){12}elseif($MediaServer){11}elseif($StorageServer){10}elseif($NetworkServer){9}elseif($DisplayServer){7}else{5}
        if($ownedPids.Count -ne $expected){throw 'Could not audit all owned bootstrap PIDs.'}
        if($AppServer){
            if($test -notmatch '(?m)^PASS application zygote: stock Process.start \+ uid1000 JNI/Parcel/input/data \+ child reaped' -or $test -notmatch '(?m)^OWNED application probe=(\d+) zygote=\d+'){throw 'Application zygote-client evidence missing.'}
            $ownedPids+=$Matches[1]
            foreach($match in [regex]::Matches($test,'(?m)^OWNED application resident=(\d+) zygote=\d+')){$ownedPids+=$match.Groups[1].Value}
            if($test -notmatch '(?m)^PASS application activity: stable Home pid=\d+ across three foreground task queries'){throw 'Actual Home readiness evidence missing.'}
            if($test -notmatch '(?m)^PASS application pixels: three passive Home captures match fb0 RGB; no observer layer'){throw 'Passive Home capture/fb0 evidence missing.'}
            if($test -notmatch '(?m)^PASS private app graphics tmpfs unmounted'){throw 'Private app graphics cleanup missing.'}
            if($HoldSeconds){
                if($test -notmatch '(?m)^OWNED display holder=(\d+)'){throw 'Display wake-lock holder missing.'}
                $ownedPids+=$Matches[1]
                if($test -notmatch '(?m)^READY display session supervisor=\d+ seconds=\d+ stop_file=' -or $test -notmatch '(?m)^PASS display session stopped reason=(timeout|stop-file|signal) elapsed_ms=\d+'){throw 'Display session readiness/stop evidence missing.'}
            }
        }
        foreach($ownedId in $ownedPids){$alive=Invoke-Adb -Arguments @('shell','kill','-0',$ownedId) -Quiet -AllowFailure;if(-not $alive.Trim()){throw "Owned bootstrap PID remains alive: $ownedId"}}
    }elseif($test -notmatch '(?m)^PASS Framework gate:' -or $test -notmatch '(?m)^PASS real zygote preload' -or $test -match '(?m)^(FAIL|REFUSE)\b'){throw 'Framework gate failed; preserve logs.'}
    $passed=$true
} finally {
    if($residentActive){
        Write-Host 'Session intentionally left running; completed-run cleanup audit is deferred until Stop.'
    }else{
    if($residentLaunched){
        $null=Invoke-Adb -Arguments @('shell','touch',"$remote/stop-display-session") -Quiet -AllowFailure
        # Only signal the executable launched from this exact fresh bundle.
        $exe=Invoke-Adb -Arguments @('shell','readlink',"/proc/$sessionPid/exe") -Quiet -AllowFailure
        if($exe.Trim() -eq "$remote/jason-frameworktest"){$null=Invoke-Adb -Arguments @('shell','kill','-TERM',"$sessionPid") -Quiet -AllowFailure;Start-Sleep -Seconds 5}
        $null=Invoke-Adb -Arguments @('shell','cat',"$remote/display-session-supervisor.log") -LogName 'session-live.txt' -Quiet -AllowFailure
    }
    foreach($pair in @(@('dmesg','dmesg.txt'),@('ps','post-ps.txt'))){$null=Invoke-Adb -Arguments @('shell',$pair[0]) -LogName $pair[1] -Quiet -AllowFailure}
    $null=Invoke-Adb -Arguments @('shell','cat','/proc/1/mountinfo') -LogName 'mounts-after.txt' -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('shell','cat','/proc/cgroups') -LogName 'cgroups-after.txt' -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('shell','ls','-l','/dev/input') -LogName 'input-after.txt' -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('shell','ls','-l','/dev/socket') -LogName 'sockets-after.txt' -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('shell','getprop') -LogName 'properties-after.txt' -Quiet -AllowFailure
    if($QueryServer){
        $null=Invoke-Adb -Arguments @('shell','ls','-lR','/system/usr') -LogName 'usr-after.txt' -Quiet -AllowFailure
        $null=Invoke-Adb -Arguments @('shell','ls','/sys/class/net') -LogName 'interfaces-after.txt' -Quiet -AllowFailure
        $null=Invoke-Adb -Arguments @('shell','cat','/proc/net/route') -LogName 'routes-after.txt' -Quiet -AllowFailure
        $null=Invoke-Adb -Arguments @('shell','cat','/proc/sys/net/ipv4/ip_forward') -LogName 'forwarding-after.txt' -Quiet -AllowFailure
    }
    $null=Invoke-Adb -Arguments @('shell','ls','-lR','/data/system','/data/data','/data/user','/data/dalvik-cache') -LogName 'tmpfs-data-after.txt' -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('shell','getprop','persist.sys.dalvik.vm.lib') -LogName 'persist-dalvik-after.txt' -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('shell','ls','-ld','/data/dalvik-cache','/data/system','/data/resource-cache','/data/app','/data/app-private','/data/app-lib','/data/data','/data/anr','/data/media','/dev/cpuctl','/acct') -LogName 'prepared-directories.txt' -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('pull','/system/lib/egl/libEGL_adreno.so',(Join-Path $LogDirectory 'egl-after.so')) -Quiet -AllowFailure
    $null=Invoke-Adb -Arguments @('pull','/system/bin/app_process',(Join-Path $LogDirectory 'app-process-after.elf')) -Quiet -AllowFailure
    $out=Join-Path $LogDirectory 'device-output';$null=New-Item -ItemType Directory -Force -Path $out
    $evidence=@('dalvik.log','runtime.log','zygote.log','servicemanager.log','installd.log','service-list.txt','system-server.maps','system-server.status','system-server.cgroup','dalvik.maps','runtime.maps','zygote.maps','zygote-parent.maps','dalvik.status','runtime.status','zygote.status','zygote-parent.status','zygote.cgroup','results/dalvik.txt','results/runtime.txt','results/zygote.txt')
    if($DisplayServer){$evidence+=@('surfaceflinger.log','sf-ready.txt','server.maps','display.dump','surfaceflinger.dump','healthd.log','battery-ready.txt','healthd.maps','healthd.status')}
    if($QueryServer){$evidence+=@('query.log','query-0.txt','query-1.txt','query-2.txt','input.dump','system-server-final.status')}
    if($NetworkServer){
        $evidence+=@('init-net.ns','private-net.ns','private-mounts-initial.txt','private-mounts.txt','private-mounts-final.txt','private-dev-initial.txt','private-dev-before.txt','private-dev-after.txt','private-unix.txt','private-default-accept-ra-before.txt','private-forwarding-before.txt','private-routes-before.txt','netd.log','netd.maps','netd.status','netd-net.ns','system-server-net.ns','system-server.wchan','property-service.log','properties-seed.txt','properties-private-final.txt','network-query.log','network-0.txt','network-1.txt','network-2.txt')
        $null=Invoke-Adb -Arguments @('pull','/data/anr/traces.txt',(Join-Path $out 'traces.txt')) -Quiet -AllowFailure
    }
    if($StorageServer){$evidence+=@('storage-mounts.txt','storage-mounts-final.txt','storage-fstab.txt','vold.log','vold.maps','vold.status','vold-net.ns')}
    if($MediaServer){$evidence+=@('mediaserver.log','media-core/core','media-mounts.txt','media-ready.txt','mediaserver.maps','mediaserver.status','mediaserver.mountinfo','mediaserver-final.maps','mediaserver-final.status','mediaserver-final.mountinfo','mediaserver-fds.txt','media-query.log','media-0.txt','media-1.txt','media-2.txt','audioflinger.dump','audiopolicy.dump')}
    if($KeystoreServer){$evidence+=@('keystore.log','keystore-ready.txt','keystore-final.maps','keystore-final.status','keystore-final.mountinfo','keystore-fds.txt','keystore-storage.txt','keystore-query.log','results/keystore-0.txt','results/keystore-1.txt','results/keystore-2.txt')}
    if($AppServer){
        if($HoldSeconds -or $Resident){
            $evidence+=@('display-wakelock.txt','display-session.log','display-session-query.txt','display-session-query.log','display-holder.status','display-holder.maps','display-session-power.dump','display-late/home-capture.txt','display-late/home-surfaceflinger.dump')
            foreach($round in 0..2){$evidence+=('display-late/home-{0:d2}.ppm' -f $round);$evidence+=('display-late/home-fb-{0:d2}.ppm' -f $round)}
        }
        $evidence+=@('app-fork.txt','app-fork.log','app-child.cgroup','zygote.maps','zygote.status','results/zygote.txt','activity-processes.dump','activity-activities.dump','private-unix-app-final.txt','application-query.log','application-0.txt','application-1.txt','application-2.txt')
        $evidence+=@('home-capture.txt','home-surfaceflinger.dump','home-window.dump','home-power.dump','home-failed.ppm','home-failed-fb.ppm','app-home.mountinfo')
        foreach($round in 0..2){$evidence+=('home-{0:d2}.ppm' -f $round);$evidence+=('home-fb-{0:d2}.ppm' -f $round)}
        if(Test-Path -LiteralPath (Join-Path $LogDirectory 'test.txt')){
            foreach($match in [regex]::Matches((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'test.txt')),'(?m)^OWNED application resident=(\d+) zygote=\d+')){
                $evidence+=@("app-$($match.Groups[1].Value).maps","app-$($match.Groups[1].Value).status")
            }
        }
    }
    foreach($name in $evidence){$null=Invoke-Adb -Arguments @('pull',"$remote/$name",(Join-Path $out ($name.Replace('/','-')))) -Quiet -AllowFailure}
    if($networkSnapshotted){
        Save-NetworkState -Phase 'after'
        foreach($name in @('mounts','netns','sockets','properties','interfaces','routes','ipv6-routes','rules','ipv6-rules','links','addresses','ipv6-addresses','forwarding','accept-ra','ip-tables','ip6-tables','cgroups')){
            if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$name-before.txt")) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$name-after.txt"))){throw "Global network-mode state changed: $name"}
        }
        if($StorageServer){
            foreach($name in @('block-nodes','sys-block','mnt','app-asec')){
                if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$name-before.txt")) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$name-after.txt"))){throw "Global storage state changed: $name"}
            }
        }
        if($MediaServer){
            foreach($name in @('media-dev','media-hw','media-etc','kmsg-node')){
                if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$name-before.txt")) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$name-after.txt"))){throw "Global media state changed: $name"}
            }
        }
        if($KeystoreServer){
            if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'net-keystore-data-before.txt')) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'net-keystore-data-after.txt'))){throw 'Global keystore path changed.'}
        }
        if($AppServer){
            foreach($folder in @('app','priv-app')){
                if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$folder-files-before.txt")) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "net-$folder-files-after.txt"))){throw "Global $folder inventory changed."}
            }
            if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'net-app-graphics-before.txt')) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'net-app-graphics-after.txt'))){throw 'Global graphics node permissions changed.'}
        }
        foreach($file in (Get-ChildItem -LiteralPath $LogDirectory -Filter 'net-*tables-*-before.txt')){
            $after=Join-Path $LogDirectory ($file.Name.Replace('-before.txt','-after.txt'))
            if((Get-Content -Raw -LiteralPath $file.FullName) -ne (Get-Content -Raw -LiteralPath $after)){throw "Global firewall rules changed: $($file.Name)"}
        }
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'egl-before.so')) -and (Test-Path -LiteralPath (Join-Path $LogDirectory 'egl-after.so'))){
        if((Get-FileHash -LiteralPath (Join-Path $LogDirectory 'egl-before.so')).Hash -ne (Get-FileHash -LiteralPath (Join-Path $LogDirectory 'egl-after.so')).Hash){throw 'Global EGL changed.'}
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'app-process-before.elf')) -and (Test-Path -LiteralPath (Join-Path $LogDirectory 'app-process-after.elf'))){
        if((Get-FileHash -LiteralPath (Join-Path $LogDirectory 'app-process-before.elf')).Hash -ne (Get-FileHash -LiteralPath (Join-Path $LogDirectory 'app-process-after.elf')).Hash){throw 'Global app_process changed.'}
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'mounts-before.txt')) -and (Test-Path -LiteralPath (Join-Path $LogDirectory 'mounts-after.txt'))){
        if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'mounts-before.txt')) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'mounts-after.txt'))){throw 'Global mounts changed.'}
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'cgroups-before.txt')) -and (Test-Path -LiteralPath (Join-Path $LogDirectory 'cgroups-after.txt'))){
        $before=@{};$after=@{}
        foreach($line in (Get-Content -LiteralPath (Join-Path $LogDirectory 'cgroups-before.txt'))){
            if($line -match '^(cpu|cpuacct)\s+\d+\s+(\d+)\s+1\s*$'){$before[$Matches[1]]=[int]$Matches[2]}
        }
        foreach($line in (Get-Content -LiteralPath (Join-Path $LogDirectory 'cgroups-after.txt'))){
            if($line -match '^(cpu|cpuacct)\s+\d+\s+(\d+)\s+1\s*$'){$after[$Matches[1]]=[int]$Matches[2]}
        }
        foreach($controller in @('cpu','cpuacct')){
            if(-not $before.ContainsKey($controller) -or -not $after.ContainsKey($controller) -or $before[$controller] -ne $after[$controller]){throw "Cgroup count changed or unavailable: $controller"}
        }
        Write-Host 'CPU/cpuacct group counts unchanged; hierarchy IDs may persist.'
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'sockets-before.txt')) -and (Test-Path -LiteralPath (Join-Path $LogDirectory 'sockets-after.txt'))){
        if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'sockets-before.txt')) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'sockets-after.txt'))){throw 'Global sockets changed.'}
    }
    if((Test-Path -LiteralPath (Join-Path $LogDirectory 'persist-dalvik-before.txt')) -and (Test-Path -LiteralPath (Join-Path $LogDirectory 'persist-dalvik-after.txt'))){
        if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'persist-dalvik-before.txt')) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'persist-dalvik-after.txt'))){throw 'persist.sys.dalvik.vm.lib changed.'}
    }
    if($QueryServer){
        foreach($name in @('usr','interfaces','routes','forwarding')){
            if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "$name-before.txt")) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "$name-after.txt"))){throw "Global $name state changed."}
        }
    }
    }
}
if($passed){Write-Host "Framework gate passed. Evidence: $LogDirectory"}
