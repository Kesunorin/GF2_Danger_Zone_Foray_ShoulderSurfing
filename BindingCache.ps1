$ErrorActionPreference = 'Stop'

function Get-BindingIdentity($Game, [string]$Build) {
    $assembly = Get-BindingManagedAssembly $Game.Path
    $release = Get-ModRelease
    $gameRoot = Split-Path -Parent $Game.Path
    $paths = @($assembly, (Join-Path $gameRoot 'GameAssembly.dll'), (Join-Path $gameRoot 'UnityPlayer.dll'),
        (Join-Path $Build $release.Dll), (Join-Path $Build 'GF2BindingDump.dll'),
        (Join-Path $Build 'matcher/GF2BindingMatcher.exe'), (Join-Path $Build 'matcher/baseline.json'))
    $paths += @(Get-ChildItem -LiteralPath (Split-Path -Parent $assembly) -Filter '*.dll.bytes' -File | ForEach-Object FullName)
    $internal = Join-Path $Build 'matcher/_internal'
    if (Test-Path -LiteralPath $internal) { $paths += @(Get-ChildItem -LiteralPath $internal -Recurse -File | ForEach-Object FullName) }
    $facts = @(foreach ($path in ($paths | Sort-Object -Unique)) {
        [pscustomobject]@{ Path=[IO.Path]::GetFullPath($path); Hash=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }
    })
    $fingerprint = ($facts | ForEach-Object { $_.Path + "`n" + $_.Hash }) -join "`n"
    $algorithm = [Security.Cryptography.SHA256]::Create()
    try { $key = ([BitConverter]::ToString($algorithm.ComputeHash([Text.Encoding]::UTF8.GetBytes($fingerprint)))).Replace('-','').ToLowerInvariant() }
    finally { $algorithm.Dispose() }
    $hash = ($facts | Where-Object Path -EQ ([IO.Path]::GetFullPath($assembly))).Hash
    return [pscustomobject]@{ Assembly=$assembly; Hash=$hash; Key=$key; Facts=$facts;
        Cache=(Join-Path $PSScriptRoot ('.cache/binding-cache/' + $key)) }
}

function Copy-BindingLifetime([string]$Source, [string]$Target, [int]$GameId, [long]$Birth) {
    $size = (Get-Item -LiteralPath $Source).Length
    if ($size -lt 24 -or $size -gt 4MB) { throw 'Cached binding profile size invalid' }
    $bytes = [IO.File]::ReadAllBytes($Source)
    if ([Text.Encoding]::ASCII.GetString($bytes,0,8) -ne 'GF2BIND1' -or [BitConverter]::ToUInt32($bytes,8) -ne 1) {
        throw 'Cached binding profile format invalid'
    }
    [BitConverter]::GetBytes([uint32]$GameId).CopyTo($bytes,12)
    [BitConverter]::GetBytes($Birth).CopyTo($bytes,16)
    [IO.File]::WriteAllBytes($Target,$bytes)
}

function Read-BindingCache($Identity, [string]$Target, [int]$GameId, [long]$Birth) {
    try {
        $manifest = Join-Path $Identity.Cache 'manifest.json'
        $profile = Join-Path $Identity.Cache 'profile.bindings'
        if (!(Test-Path -LiteralPath $manifest) -or !(Test-Path -LiteralPath $profile)) { return $false }
        $info = [IO.File]::ReadAllText($manifest,[Text.Encoding]::UTF8) | ConvertFrom-Json
        if ($info.schema -ne 1 -or $info.key -ne $Identity.Key -or $info.assemblySha256 -ne $Identity.Hash -or
            (Get-FileHash -LiteralPath $profile -Algorithm SHA256).Hash.ToLowerInvariant() -ne $info.profileSha256) { return $false }
        Copy-BindingLifetime $profile $Target $GameId $Birth
        return $true
    } catch { return $false }
}

function Save-BindingCache($Identity, [string]$Profile) {
    # This optional optimization cannot turn a successful match into a failure.
    try {
        New-Item -ItemType Directory -Path $Identity.Cache -Force | Out-Null
        $token = [Guid]::NewGuid().ToString('N')
        $pending = Join-Path $Identity.Cache ($token + '.bindings.pending')
        $manifest = Join-Path $Identity.Cache ($token + '.manifest.pending')
        Copy-Item -LiteralPath $Profile -Destination $pending
        $info = @{ schema=1; key=$Identity.Key; assemblySha256=$Identity.Hash;
            profileSha256=(Get-FileHash -LiteralPath $pending -Algorithm SHA256).Hash.ToLowerInvariant() }
        [IO.File]::WriteAllText($manifest,($info | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
        Move-Item -LiteralPath $pending -Destination (Join-Path $Identity.Cache 'profile.bindings') -Force
        Move-Item -LiteralPath $manifest -Destination (Join-Path $Identity.Cache 'manifest.json') -Force
    } catch { Write-Host '绑定缓存未保存；下次仍会完整匹配。' }
}

function Read-CachedBindingVerification([string]$Metadata, [int]$GameId, [long]$Birth, [string]$Hash) {
    # Only cached success has a small envelope. Never deserialize a full capture
    # in PowerShell when the collector rejected a cache and fell back.
    $reader = [IO.StreamReader]::new($Metadata,[Text.Encoding]::UTF8)
    try { $buffer = New-Object char[] 512; $n = $reader.ReadBlock($buffer,0,512); $prefix = -join $buffer[0..([Math]::Max(0,$n-1))] }
    finally { $reader.Dispose() }
    if ($prefix -notmatch '"cacheValidated"\s*:\s*true') { return $null }
    if ((Get-Item -LiteralPath $Metadata).Length -gt 16KB) { throw 'Cached verification envelope too large' }
    $info = [IO.File]::ReadAllText($Metadata,[Text.Encoding]::UTF8) | ConvertFrom-Json
    if (!$info.complete -or $info.pid -ne $GameId -or $info.processBirth -ne $Birth -or $info.assemblySha256 -ne $Hash -or
        $info.counts.types -ne 51 -or $info.counts.fields -ne 79 -or $info.counts.methods -ne 10) { throw 'Cached live binding verification failed' }
    return $info
}
