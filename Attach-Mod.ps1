param([int]$GamePid = 0, [int]$TimeoutSeconds = 180)
$ErrorActionPreference = 'Stop'
$buildDir = Join-Path $PSScriptRoot 'build'
$loader = Join-Path $buildDir 'GF2Attach.exe'
. (Join-Path $PSScriptRoot 'Start-GameAndMod.ps1') -TimeoutSeconds $TimeoutSeconds
. (Join-Path $PSScriptRoot 'Prepare-Bindings.ps1')
$release = Get-ModRelease
$dll = Join-Path $buildDir $release.Dll
if (!(Test-Path -LiteralPath $loader) -or !(Test-Path -LiteralPath $dll)) { throw 'Run Build.ps1 first.' }
$gameProcesses = @(Get-Process -Name GF2_Exilium -ErrorAction Stop)
if ($GamePid -eq 0) {
    if ($gameProcesses.Count -ne 1) { throw 'Multiple games running. Specify -GamePid.' }
    $GamePid = $gameProcesses[0].Id
}
$selectedGame = $gameProcesses | Where-Object Id -EQ $GamePid
if (!$selectedGame) { throw 'The specified PID is not a GF2_Exilium process.' }
Write-Host "Version=$($release.Version); automatic semantic matching and runtime validation."
$loaded = @($selectedGame.Modules | Where-Object { $_.ModuleName -like 'GF2ShoulderSurfing*.dll' })
if ($loaded | Where-Object { $_.ModuleName -ne $release.Dll -or [IO.Path]::GetFullPath($_.FileName) -ne [IO.Path]::GetFullPath($dll) }) {
    throw 'Another mod version/path is loaded. Exit and restart the game first.'
}
$logPath = [IO.Path]::ChangeExtension($dll, '.log')
[long]$offset = 0
if (!$loaded.Count -and (Test-Path -LiteralPath $logPath)) { $offset = (Get-Item -LiteralPath $logPath).Length }
$lease = [Threading.Mutex]::new($false, "Local\GF2ShoulderSurfing-Attach-$GamePid")
$ownsLease = $false
try {
    try { $ownsLease = $lease.WaitOne(0) } catch [Threading.AbandonedMutexException] { $ownsLease = $true }
    if (!$ownsLease) { throw '另一个加载脚本正在处理此游戏进程，请等待它完成。' }
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    $selectedGame.Refresh()
    $loaded = @(Get-GameModModules $selectedGame)
    if ($loaded.Count) {
        if ($loaded | Where-Object { $_.ModuleName -ne $release.Dll -or [IO.Path]::GetFullPath($_.FileName) -ne [IO.Path]::GetFullPath($dll) }) {
            throw 'Another mod version/path is loaded. Exit and restart the game first.'
        }
        $offset = 0
    } else {
        Wait-GameReady $selectedGame $deadline
        Prepare-ModBindings $selectedGame $buildDir $deadline
        & $loader $dll $GamePid
        if ($LASTEXITCODE -ne 0) { throw "Attach failed, exit code $LASTEXITCODE" }
    }
    Wait-ModReady $selectedGame $logPath $offset $deadline
} finally {
    if ($ownsLease) { $lease.ReleaseMutex() }
    $lease.Dispose()
}
Write-Host "READY: runtime initialized for PID=$GamePid. Initialization log: $logPath"
