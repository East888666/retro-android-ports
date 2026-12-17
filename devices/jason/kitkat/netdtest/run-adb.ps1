param(
    [Parameter(Mandatory=$true)][string]$Serial,
    [Parameter(Mandatory=$true)][string]$Bundle,
    [Parameter(Mandatory=$true)][string]$LogDirectory,
    [string]$Adb='adb',
    [switch]$VerifyOnly,
    [switch]$ProbeOnly
)
$ErrorActionPreference='Stop'
$Bundle=(Resolve-Path -LiteralPath $Bundle).ProviderPath
if(Test-Path -LiteralPath $LogDirectory){throw 'Use a new evidence directory.'}
$null=New-Item -ItemType Directory -Path $LogDirectory
$LogDirectory=(Resolve-Path -LiteralPath $LogDirectory).ProviderPath
$m=Get-Content -Raw -LiteralPath (Join-Path $Bundle 'manifest.json')|ConvertFrom-Json
foreach($name in @('jason-netdtest','netd','ndc','iptables','ip6tables','ip','tc')){
    if(@($m.files|Where-Object {$_.path -eq $name}).Count -ne 1){throw "Missing/duplicate candidate $name"}
}
foreach($f in $m.files){
    if($f.path -notmatch '^(lib/)?[A-Za-z0-9_.+-]+$' -or $f.path.Contains('..')){throw 'Unsafe manifest path.'}
    $file=Join-Path $Bundle $f.path
    if((Get-Item -LiteralPath $file).Length -ne $f.bytes -or (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $f.sha256){throw "Candidate mismatch $($f.path)"}
}
if(@($m.files|Group-Object {[IO.Path]::GetFileName($_.path)}|Where-Object {$_.Count -gt 1}).Count){throw 'Duplicate candidate basenames.'}
if($VerifyOnly){Write-Host 'Local netd bundle verified; phone not accessed.';return}
$adbExe=(Get-Command $Adb).Source
$remote='/data/local/tmp/jason-netd-'+[Guid]::NewGuid().ToString('N').Substring(0,12)
Set-Content -LiteralPath (Join-Path $LogDirectory 'remote.txt') -Value $remote
Copy-Item -LiteralPath (Join-Path $Bundle 'manifest.json') -Destination $LogDirectory
function Invoke-Adb {
    param([string[]]$Arguments,[string]$LogName,[switch]$AllowFailure)
    $saved=$ErrorActionPreference;$ErrorActionPreference='Continue'
    try{$lines=& $adbExe -s $Serial @Arguments 2>&1;$code=$LASTEXITCODE}finally{$ErrorActionPreference=$saved}
    $output=($lines|ForEach-Object {$_.ToString()}) -join [Environment]::NewLine
    if($LogName){Set-Content -Encoding UTF8 -LiteralPath (Join-Path $LogDirectory $LogName) -Value $output}
    if($code -ne 0 -and -not $AllowFailure){throw "adb failed: $($Arguments -join ' ')"}
    return $output
}
function Save-State {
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
    foreach($name in $checks.Keys){$null=Invoke-Adb -Arguments (@('shell')+$checks[$name]) -LogName "$name-$Phase.txt"}
    foreach($family in @('ip','ip6')){
        $program=if($family -eq 'ip'){'iptables'}else{'ip6tables'}
        $tables=Get-Content -LiteralPath (Join-Path $LogDirectory "$family-tables-$Phase.txt")
        foreach($table in $tables){
            $table=$table.Trim();if(-not $table){continue}
            if($table -notmatch '^[a-z]+$'){throw 'Unexpected global table name.'}
            $null=Invoke-Adb -Arguments @('shell',"/system/bin/$program",'-t',$table,'-S') -LogName "$program-$table-$Phase.txt"
        }
    }
    foreach($f in $m.systemInputs){
        if($f.path -notmatch '^/system/bin/[A-Za-z0-9_.+-]+$' -or $f.path.Contains('..')){throw 'Unsafe system input.'}
        $local=Join-Path $LogDirectory ("system-$Phase-"+[IO.Path]::GetFileName($f.path))
        $null=Invoke-Adb -Arguments @('pull',$f.path,$local)
        if((Get-FileHash -Algorithm SHA256 -LiteralPath $local).Hash -ne $f.sha256){throw "Global input mismatch $($f.path)"}
    }
}
$snapshotted=$false
try {
    $id=Invoke-Adb -Arguments @('shell','id')
    $device=Invoke-Adb -Arguments @('shell','getprop','ro.product.device')
    $product=Invoke-Adb -Arguments @('shell','getprop','ro.product.name')
    $release=Invoke-Adb -Arguments @('shell','getprop','ro.build.version.release')
    $policy=Invoke-Adb -Arguments @('shell','getenforce')
    if($id -notmatch 'uid=0\(' -or $device.Trim() -ne 'jason' -or $product.Trim() -ne 'full_jason' -or $release.Trim() -ne '4.4.4' -or $policy.Trim() -ne 'Permissive'){throw 'Requires root/permissive AOSP 4.4.4 full_jason.'}
    foreach($service in @('netd','vold','zygote','surfaceflinger','servicemanager')){
        $state=Invoke-Adb -Arguments @('shell','getprop',"init.svc.$service")
        if($state.Trim() -and $state.Trim() -ne 'stopped'){throw "Requires stopped init service $service"}
    }
    Save-State -Phase 'before';$snapshotted=$true
    $pre=Get-Content -Raw -LiteralPath (Join-Path $LogDirectory 'ps-before.txt')
    if($pre -match '(?m)\s(?:/system/bin/)?(?:netd|vold|system_server|zygote|surfaceflinger|servicemanager)\s*$'){throw 'Existing runtime/daemon process.'}
    $null=New-Item -ItemType Directory -Path (Join-Path $LogDirectory 'readback')
    $null=Invoke-Adb -Arguments @('shell','mkdir','-p',"$remote/lib")
    foreach($f in $m.files){
        $null=Invoke-Adb -Arguments @('push',(Join-Path $Bundle $f.path),"$remote/$($f.path)")
        $local=Join-Path $LogDirectory ('readback/'+[IO.Path]::GetFileName($f.path))
        $null=Invoke-Adb -Arguments @('pull',"$remote/$($f.path)",$local)
        if((Get-FileHash -Algorithm SHA256 -LiteralPath $local).Hash -ne $f.sha256){throw "Candidate pullback mismatch $($f.path)"}
    }
    Write-Host "Candidate/readback hashes passed: $($m.files.Count); installed inputs: $($m.systemInputs.Count)."
    $exe=@('jason-netdtest','netd','ndc','iptables','ip6tables','ip','tc')|ForEach-Object {"$remote/$_"}
    $null=Invoke-Adb -Arguments (@('shell','chmod','755')+$exe)
    $mode=if($ProbeOnly){'--netns-probe'}else{'--run'}
    $test=Invoke-Adb -Arguments @('shell',"$remote/jason-netdtest",$mode,$remote) -LogName 'test.txt'
    Write-Host $test
    $pass=if($ProbeOnly){'PASS netns probe:'}else{'PASS netd gate:'}
    if(-not $test.Contains($pass) -or $test -match '(?m)^(FAIL|REFUSE)\b'){throw 'Native netd/isolation gate failed.'}
    if(-not $ProbeOnly){
        if($test -notmatch '(?m)^OWNED netd supervisor=(\d+) netd=(\d+)'){throw 'Owned PID evidence missing.'}
        foreach($ownedId in @($Matches[1],$Matches[2])){
            $alive=Invoke-Adb -Arguments @('shell','kill','-0',$ownedId) -AllowFailure
            if(-not $alive.Trim()){throw "Owned PID remains $ownedId"}
        }
    }
} finally {
    if($snapshotted){
        Save-State -Phase 'after'
        $null=Invoke-Adb -Arguments @('shell','dmesg') -LogName 'dmesg.txt'
        $null=New-Item -ItemType Directory -Force -Path (Join-Path $LogDirectory 'device-output')
        # The installed legacy adb creates an empty truncated directory when
        # asked to pull this whole remote directory. Pull bounded files instead.
        $listing=Invoke-Adb -Arguments @('shell','ls',$remote) -LogName 'remote-files.txt' -AllowFailure
        $evidence=@('init-net.ns','private-net.ns','private-mounts-initial.txt','private-dev-initial.txt',
            'private-mounts.txt','private-mounts-final.txt','private-unix.txt',
            'private-dev-before.txt','private-dev-after.txt','private-default-accept-ra-before.txt',
            'private-routes-before.txt','private-routes-after.txt','private-forwarding-before.txt',
            'private-forwarding-after.txt','private-default-accept-ra.txt','private-ip-tables.txt',
            'private-ip6-tables.txt','netd.log','netd.maps','netd.status','netd-net.ns')
        $evidence+=@($listing -split '\r?\n'|ForEach-Object {$_.Trim()}|Where-Object {$_ -match '^(interface-ready-\d\d|interface-[012]|forwarding-[012]|loopback-[012])\.txt$'})
        foreach($name in $evidence){
            if(($listing -split '\r?\n'|ForEach-Object {$_.Trim()}) -contains $name){
                $null=Invoke-Adb -Arguments @('pull',"$remote/$name",(Join-Path $LogDirectory ('device-output/'+$name))) -AllowFailure
            }
        }
        foreach($name in @('mounts','netns','sockets','properties','interfaces','routes','ipv6-routes','rules','ipv6-rules','links','addresses','ipv6-addresses','forwarding','accept-ra','ip-tables','ip6-tables','cgroups')){
            if((Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "$name-before.txt")) -ne (Get-Content -Raw -LiteralPath (Join-Path $LogDirectory "$name-after.txt"))){throw "Global state changed: $name"}
        }
        foreach($file in (Get-ChildItem -LiteralPath $LogDirectory -Filter '*tables-*-before.txt')){
            $after=Join-Path $LogDirectory ($file.Name.Replace('-before.txt','-after.txt'))
            if((Get-Content -Raw -LiteralPath $file.FullName) -ne (Get-Content -Raw -LiteralPath $after)){throw "Global firewall rules changed: $($file.Name)"}
        }
    }
}
Write-Host "Netd/isolation gate passed. Evidence: $LogDirectory"
