$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'BindingCache.ps1')

function Get-BindingManagedAssembly([string]$Executable) {
    $base = Join-Path (Split-Path -Parent $Executable) 'GF2_Exilium_Data/LocalCache/Data/ClientRes_Windows'
    if (!(Test-Path -LiteralPath $base)) { throw '找不到游戏当前资源缓存，请先完成游戏资源更新。' }
    $candidates = @(Get-ChildItem -LiteralPath $base -Directory | ForEach-Object {
        $path = Join-Path $_.FullName 'Codes/Assembly-CSharp.dll.bytes'
        if (Test-Path -LiteralPath $path -PathType Leaf) { Get-Item -LiteralPath $path }
    } | Sort-Object LastWriteTimeUtc -Descending)
    if (!$candidates.Count) { throw '找不到当前 Assembly-CSharp.dll.bytes，请先完成游戏资源更新。' }
    # StreamingAssets may contain an older assembly and is never substituted.
    return $candidates[0].FullName
}

function Assert-BindingGame($Game, [long]$Birth) {
    $Game.Refresh()
    if ($Game.HasExited -or $Game.StartTime.ToUniversalTime().ToFileTimeUtc() -ne $Birth) {
        throw '游戏在自动匹配期间退出或重启，请重新启动加载脚本。'
    }
    if (@(Get-GameModModules $Game).Count) { throw '游戏已加载模组，不能替换当前进程的绑定。' }
}

function Invoke-BindingCollectorLoad([string]$Loader, [string]$Dll, [int]$GameId) {
    & $Loader $Dll $GameId
    if ($LASTEXITCODE -ne 0) { throw "元数据采集器加载失败：$LASTEXITCODE" }
}

function Invoke-BindingCollector($Game, [string]$Build, [string]$Run, [datetime]$Deadline) {
    $collectorDir = Join-Path $Run 'collector'
    New-Item -ItemType Directory -Path $collectorDir -Force | Out-Null
    $dll = Join-Path $collectorDir 'GF2BindingDump.dll'
    Copy-Item -LiteralPath (Join-Path $Build 'GF2BindingDump.dll') -Destination $dll
    $candidate = Join-Path $Run 'bindings.candidate'
    if (Test-Path -LiteralPath $candidate) { Copy-Item -LiteralPath $candidate -Destination $collectorDir }
    if (@($Game.Modules | Where-Object ModuleName -eq 'GF2BindingDump.dll').Count) {
        throw '元数据采集器仍在运行，请等待它完成后重试。'
    }
    Invoke-BindingCollectorLoad (Join-Path $Build 'GF2Attach.exe') $dll $Game.Id | ForEach-Object { Write-Host ([string]$_) }
    $metadata = Join-Path $collectorDir "metadata-$($Game.Id).json"
    do {
        $Game.Refresh()
        if ($Game.HasExited) { throw '游戏在元数据采集期间退出。' }
        $loaded = @($Game.Modules | Where-Object ModuleName -eq 'GF2BindingDump.dll').Count
        if ((Test-Path -LiteralPath $metadata) -and !$loaded) { return $metadata }
        Start-Sleep -Milliseconds 250
    } while ((Get-Date) -lt $Deadline)
    throw '元数据采集超时，请检查游戏是否完成资源更新和登录；不要重复加载。'
}

function Invoke-BindingMatcher([string]$Matcher, [string]$Baseline, [string]$Metadata,
    [string]$Assembly, [string]$Output, [string]$Report, [int]$GameId, [long]$Birth, [string]$Hash) {
    & $Matcher --baseline $Baseline --metadata $Metadata --assembly $Assembly --output $Output --report $Report `
        --format profile --expected-pid $GameId --process-birth $Birth --expected-assembly-hash $Hash
    if ($LASTEXITCODE -ne 0) { throw "自动语义匹配未能唯一确认全部绑定，已停止加载。报告：$Report" }
}

function Publish-BindingProfile([string]$Generated, [string]$Target, [string]$Run) {
    if (Test-Path -LiteralPath $Target) { Copy-Item -LiteralPath $Target -Destination (Join-Path $Run 'bindings.previous') }
    $pending = "$Target.$([Guid]::NewGuid().ToString('N')).pending"
    try {
        Copy-Item -LiteralPath $Generated -Destination $pending
        Move-Item -LiteralPath $pending -Destination $Target -Force
    } finally {
        if (Test-Path -LiteralPath $pending) { Remove-Item -LiteralPath $pending -Force }
    }
}

function Prepare-ModBindings($Game, [string]$Build, [datetime]$Deadline) {
    $matcher = Join-Path $Build 'matcher/GF2BindingMatcher.exe'
    $baseline = Join-Path $Build 'matcher/baseline.json'
    foreach ($path in @($matcher, $baseline, (Join-Path $Build 'GF2BindingDump.dll'), (Join-Path $Build 'GF2Attach.exe'))) {
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "缺少自动匹配组件，请解压完整发布包：$path" }
    }
    $birth = $Game.StartTime.ToUniversalTime().ToFileTimeUtc()
    Assert-BindingGame $Game $birth
    $run = Join-Path $PSScriptRoot ('.cache/bindings/' + $Game.Id + '-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $run -Force | Out-Null
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $identity = Get-BindingIdentity $Game $Build
    $candidate = Join-Path $run 'bindings.candidate'
    $cached = Read-BindingCache $identity $candidate $Game.Id $birth
    if ($cached) { Write-Host '游戏和模组文件未变化，正在复核缓存绑定……' }
    Write-Host "正在自动采集并匹配当前游戏绑定，PID=$($Game.Id)……"
    $metadata = Invoke-BindingCollector $Game $Build $run $Deadline
    Write-Host ("元数据采集完成，耗时 {0:F1} 秒；正在语义匹配……" -f $timer.Elapsed.TotalSeconds)
    # The matcher parses this large capture once and checks complete, PID and
    # process birth before issuing a profile. PowerShell reads only its small
    # verified report; materializing the same class graph here costs ~25 s.
    Assert-BindingGame $Game $birth
    $assembly = $identity.Assembly
    $hash = $identity.Hash
    $generated = Join-Path $run 'bindings.generated'
    $report = Join-Path $run 'matching.json'
    $verification = Read-CachedBindingVerification $metadata $Game.Id $birth $hash
    if ($verification) {
        if (!$cached) { throw 'Collector verified an unrequested cache' }
        Copy-Item -LiteralPath $candidate -Destination $generated
        $result = @{ success=$true; format='profile'; pid=$Game.Id; processBirth=$birth; assemblySha256=$hash;
            counts=$verification.counts; cache=$true; liveMetadataVerified=$true }
        [IO.File]::WriteAllText($report,($result | ConvertTo-Json -Depth 4),[Text.UTF8Encoding]::new($false))
    } else {
        Invoke-BindingMatcher $matcher $baseline $metadata $assembly $generated $report $Game.Id $birth $hash
    }
    $result = [IO.File]::ReadAllText($report, [Text.Encoding]::UTF8) | ConvertFrom-Json
    if (!$result.success -or $result.format -ne 'profile' -or $result.pid -ne $Game.Id -or
        $result.processBirth -ne $birth -or $result.assemblySha256 -ne $hash -or
        !(Test-Path -LiteralPath $generated -PathType Leaf)) { throw "自动匹配结果校验失败：$report" }
    Assert-BindingGame $Game $birth
    if ((Get-BindingIdentity $Game $Build).Key -ne $identity.Key) {
        throw '游戏资源在匹配期间发生变化，已停止加载；请完成更新后重试。'
    }
    Publish-BindingProfile $generated (Join-Path $Build 'GF2ShoulderSurfing.bindings') $run
    Save-BindingCache $identity $generated
    $timer.Stop()
    Write-Host "自动匹配成功：类型=$($result.counts.types) 字段=$($result.counts.fields) 方法=$($result.counts.methods)。DLL 无需重新编译。"
    Write-Host ("采集和匹配总耗时 {0:F1} 秒。" -f $timer.Elapsed.TotalSeconds)
    Write-Host "匹配报告：$report"
}
