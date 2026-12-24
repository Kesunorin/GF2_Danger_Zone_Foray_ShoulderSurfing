$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'Start-GameAndMod.ps1')
function Assert($Condition, [string]$Message) { if (!$Condition) { throw $Message } }
Assert ((Get-ModInitializationState '2026-11-15 PID=77 READY: controls' 77) -eq 'ready') 'Current PID READY not detected'
Assert ((Get-ModInitializationState '2026-11-15 PID=78 READY: controls' 77) -eq 'waiting') 'Other process READY accepted'
Assert ((Get-ModInitializationState "PID=77 READY: controls`nPID=77 INITIALIZATION FAILED: broken" 77) -eq 'failed') 'Failure did not take priority'
Assert ((Get-ModInitializationState 'PID=77 ERROR: exception; disabled' 77) -eq 'failed') 'Runtime fault not detected'
$root = Join-Path (Split-Path -Parent $PSScriptRoot) ('.cache/launcher-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root -Force | Out-Null
$path = Join-Path $root 'test.log'
try {
    [IO.File]::WriteAllText($path, "PID=77 READY: old`n", [Text.UTF8Encoding]::new($false))
    $offset = (Get-Item -LiteralPath $path).Length
    [IO.File]::AppendAllText($path, "PID=77 Waiting`n", [Text.UTF8Encoding]::new($false))
    Assert ((Get-ModInitializationState (Read-AppendedModLog $path $offset) 77) -eq 'waiting') 'Stale READY was accepted'
    [IO.File]::AppendAllText($path, "PID=77 READY: new`n", [Text.UTF8Encoding]::new($false))
    Assert ((Get-ModInitializationState (Read-AppendedModLog $path $offset) 77) -eq 'ready') 'New READY missing'
    [IO.File]::WriteAllText($path, "PID=77 READY: rotated`n", [Text.UTF8Encoding]::new($false))
    Assert ((Get-ModInitializationState (Read-AppendedModLog $path 1000) 77) -eq 'ready') 'Rotated file not handled'
    Assert ((Read-AppendedModLog (Join-Path $root 'missing.log') 0) -eq '') 'Absent log must wait'
    $fakeGame = [pscustomobject]@{ Id=77; HasExited=$false }
    $fakeGame | Add-Member -MemberType ScriptMethod -Name Refresh -Value { }
    Wait-ModReady $fakeGame $path 0 ((Get-Date).AddSeconds(2))
    $fakeGame.HasExited=$true
    $rejected=$false
    try { Wait-ModReady $fakeGame $path 0 ((Get-Date).AddSeconds(2)) } catch { $rejected=$true }
    Assert $rejected 'Exited process accepted'
    # Exercise the production orchestration with process/attach adapters only.
    # Never call Start-Process, the native loader or game APIs during this test.
    $releaseFixture = Get-ModRelease
    $script:GameFixture=$fakeGame
    $script:HasGame=$false
    $script:LoadedFixture=@()
    $script:StartCalls=0;$script:AttachCalls=0;$script:ReadyCalls=0
    $script:FixtureMessages=@()
    function Write-LauncherLog([string]$Message) { $script:FixtureMessages+=$Message }
    function Get-InstalledGameExecutable { return (Join-Path $root 'GF2_Exilium.exe') }
    function Get-FileHash { throw 'Launchers must not hash the game; runtime initialization decides compatibility.' }
    function Get-TargetGame { if ($script:HasGame) { return $script:GameFixture } }
    function Start-Process { $script:StartCalls++;return $script:GameFixture }
    function Wait-GameReady { }
    function Get-GameModModules { return $script:LoadedFixture }
    function Invoke-ModAttach { $script:AttachCalls++ }
    function Wait-ModReady { $script:ReadyCalls++ }
    $fakeGame.HasExited=$false
    $result=Invoke-OneClickStartup
    Assert ($result -is [int] -and $result -eq 0 -and $script:StartCalls -eq 1 -and $script:AttachCalls -eq 1 -and $script:ReadyCalls -eq 1) ("Cold-start orchestration failed: " + ($script:FixtureMessages -join '; '))
    $script:HasGame=$true
    $script:LoadedFixture=@([pscustomobject]@{ ModuleName=$releaseFixture.Dll; FileName=(Join-Path (Split-Path -Parent $PSScriptRoot) ('build/'+$releaseFixture.Dll)) })
    $result=Invoke-OneClickStartup
    Assert ($result -is [int] -and $result -eq 0 -and $script:StartCalls -eq 1 -and $script:AttachCalls -eq 1 -and $script:ReadyCalls -eq 2) 'Already-loaded mod was reattached'
    $script:LoadedFixture=@([pscustomobject]@{ ModuleName='GF2ShoulderSurfingV38.dll'; FileName='X:\old.dll' })
    $result=Invoke-OneClickStartup
    Assert ($result -eq 1 -and $script:AttachCalls -eq 1) 'Mixed versions not rejected'
    Write-Host 'Launcher verification: hash-free cold startup, PID ownership, stale/fresh/rotated logs, failure priority and exited game passed; no game started or injected.'
} finally {
    Remove-Item -LiteralPath $path -Force
    Remove-Item -LiteralPath $root
}
