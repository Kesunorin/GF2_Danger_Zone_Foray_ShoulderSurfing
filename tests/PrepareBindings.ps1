$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
. (Join-Path $project 'Start-GameAndMod.ps1')
. (Join-Path $project 'Prepare-Bindings.ps1')
$collectorImplementation = (Get-Command Invoke-BindingCollector).ScriptBlock
function Assert($Value, [string]$Message) { if (!$Value) { throw $Message } }
$root = Join-Path $project ('.cache/prepare-test-' + [Guid]::NewGuid().ToString('N'))
$build = Join-Path $root 'build'
$resources = Join-Path $root 'GF2_Exilium_Data/LocalCache/Data/ClientRes_Windows'
New-Item -ItemType Directory -Path $build,(Join-Path $build 'matcher'),(Join-Path $resources 'new/Codes'),(Join-Path $resources 'old/Codes') -Force | Out-Null
foreach($name in @('matcher/GF2BindingMatcher.exe','matcher/baseline.json','GF2BindingDump.dll','GF2Attach.exe')) {
    [IO.File]::WriteAllText((Join-Path $build $name), 'fixture')
}
foreach($name in @((Get-ModRelease).Dll)){[IO.File]::WriteAllText((Join-Path $build $name),'fixture')}
foreach($name in @('GameAssembly.dll','UnityPlayer.dll')){[IO.File]::WriteAllText((Join-Path $root $name),'native fixture')}
$old = Join-Path $resources 'old/Codes/Assembly-CSharp.dll.bytes'
$assembly = Join-Path $resources 'new/Codes/Assembly-CSharp.dll.bytes'
[IO.File]::WriteAllText($old,'older'); (Get-Item $old).LastWriteTimeUtc=(Get-Date).ToUniversalTime().AddDays(-1)
[IO.File]::WriteAllText($assembly,'current')
$game = [pscustomobject]@{Id=77;StartTime=[datetime]'2026-12-25T00:00:00';HasExited=$false;Path=(Join-Path $root 'GF2_Exilium.exe')}
$game | Add-Member -MemberType ScriptMethod -Name Refresh -Value {}
$script:Scenario='success';$script:CollectorCalls=0;$script:MatcherCalls=0;$script:Loaded=@();$script:Run=''
function Get-GameModModules { return $script:Loaded }
function Invoke-BindingCollector($Game,$Build,$Run,$Deadline) {
    $script:CollectorCalls++;$script:Run=$Run
    $path=Join-Path $Run 'metadata.json'
    $capture=@{complete=$true;pid=$Game.Id;processBirth=$Game.StartTime.ToUniversalTime().ToFileTimeUtc()}
    if($script:Scenario -eq 'cached'){
        $capture.cacheValidated=$true;$capture.counts=@{types=51;fields=79;methods=10}
        $capture.assemblySha256=(Get-BindingIdentity $Game $Build).Hash
    }
    if($script:Scenario -eq 'cache-reject'){$capture.cacheValidated=$false}
    if($script:Scenario -eq 'wrong-capture'){$capture.pid=78}
    [IO.File]::WriteAllText($path,($capture|ConvertTo-Json -Depth 4));return $path
}
function Invoke-BindingMatcher($Matcher,$Baseline,$Metadata,$Assembly,$Output,$Report,$GameId,$Birth,$Hash) {
    $script:MatcherCalls++
    # Matcher's production CLI owns capture validation; keep that boundary in
    # this orchestration adapter instead of reintroducing launcher JSON parsing.
    $capture=[IO.File]::ReadAllText($Metadata)|ConvertFrom-Json
    if(!$capture.complete -or $capture.pid -ne $GameId -or $capture.processBirth -ne $Birth){throw 'Invalid capture lifetime'}
    if($script:Scenario -eq 'ambiguous'){throw 'Ambiguous required method'}
    [IO.File]::WriteAllText($Output,'verified-profile')
    $result=@{success=$true;format='profile';pid=$GameId;processBirth=$Birth;assemblySha256=$Hash;counts=@{types=51;fields=79;methods=10}}
    if($script:Scenario -eq 'wrong-report'){$result.processBirth=$Birth+1}
    if($script:Scenario -eq 'changed-resource'){[IO.File]::AppendAllText($Assembly,'updated')}
    if($script:Scenario -eq 'restart'){$game.HasExited=$true}
    [IO.File]::WriteAllText($Report,($result|ConvertTo-Json))
}
try {
    # Exercise the production collector's return stream with a noisy native
    # loader adapter; its diagnostics must not become part of the file path.
    function Invoke-BindingCollectorLoad { 'fixture loader diagnostic' }
    $collectorRun=Join-Path $root 'collector-regression'
    New-Item -ItemType Directory -Path (Join-Path $collectorRun 'collector') -Force | Out-Null
    $collectorOutput=Join-Path $collectorRun 'collector/metadata-77.json'
    [IO.File]::WriteAllText($collectorOutput,'{}')
    $returned=& $collectorImplementation $game $build $collectorRun ((Get-Date).AddSeconds(5))
    Assert ($returned -is [string] -and $returned -eq $collectorOutput) 'Native collector diagnostics contaminated the metadata path'
    Assert ((Get-BindingManagedAssembly $game.Path) -eq $assembly) 'Newest current resource was not selected'
    $target=Join-Path $build 'GF2ShoulderSurfing.bindings'
    [IO.File]::WriteAllText($target,'previous-profile')
    Prepare-ModBindings $game $build ((Get-Date).AddSeconds(10))
    Assert ([IO.File]::ReadAllText($target) -eq 'verified-profile') 'Successful profile was not published'
    Assert ([IO.File]::ReadAllText((Join-Path $script:Run 'bindings.previous')) -eq 'previous-profile') 'Previous profile was not backed up'
    function Read-BindingCache($Identity,$Target,$GameId,$Birth){
        if($script:Scenario -in @('cached','cache-reject')){[IO.File]::WriteAllText($Target,'cached-profile');return $true}
        return $false
    }
    $calls=$script:MatcherCalls;$script:Scenario='cached'
    Prepare-ModBindings $game $build ((Get-Date).AddSeconds(10))
    Assert ($script:MatcherCalls -eq $calls -and [IO.File]::ReadAllText($target) -eq 'cached-profile') 'Verified cache reran semantic matching or failed publication'
    $script:Scenario='cache-reject'
    Prepare-ModBindings $game $build ((Get-Date).AddSeconds(10))
    Assert ($script:MatcherCalls -eq $calls+1 -and [IO.File]::ReadAllText($target) -eq 'verified-profile') 'Rejected cache did not run full matching'
    foreach($scenario in @('ambiguous','wrong-capture','wrong-report','changed-resource','restart','loaded')) {
        $script:Scenario=$scenario;$game.HasExited=$false;$script:Loaded=@()
        if($scenario -eq 'loaded'){$script:Loaded=@('loaded-mod')}
        [IO.File]::WriteAllText($target,'preserved')
        $failed=$false
        try { Prepare-ModBindings $game $build ((Get-Date).AddSeconds(10)) } catch { $failed=$true }
        Assert $failed "Unsafe case accepted: $scenario"
        Assert ([IO.File]::ReadAllText($target) -eq 'preserved') "Existing profile replaced on failure: $scenario"
    }
    Write-Host 'Automatic preparation: newest resource, capture/report process identity, transactional backup, ambiguity/resource-change/restart/already-loaded rejection passed; no game calls.'
} finally {
    $resolved=[IO.Path]::GetFullPath($root)
    Assert ($resolved.StartsWith([IO.Path]::GetFullPath((Join-Path $project '.cache'))+[IO.Path]::DirectorySeparatorChar)) 'Test cleanup escaped cache'
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
