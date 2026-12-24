$ErrorActionPreference='Stop'
$project=Split-Path -Parent $PSScriptRoot
. (Join-Path $project 'Start-GameAndMod.ps1')
. (Join-Path $project 'Prepare-Bindings.ps1')
function Assert($Condition,[string]$Message){if(!$Condition){throw $Message}}
$root=Join-Path $project ('.cache/cache-test-'+[Guid]::NewGuid().ToString('N'))
$build=Join-Path $root 'build'
$codes=Join-Path $root 'GF2_Exilium_Data/LocalCache/Data/ClientRes_Windows/1/Codes'
New-Item -ItemType Directory -Path $build,$codes,(Join-Path $build 'matcher/_internal') -Force | Out-Null
foreach($name in @('GF2BindingDump.dll',(Get-ModRelease).Dll,'matcher/GF2BindingMatcher.exe','matcher/baseline.json','matcher/_internal/runtime.dll')){[IO.File]::WriteAllText((Join-Path $build $name),$name)}
foreach($name in @('GameAssembly.dll','UnityPlayer.dll')){[IO.File]::WriteAllText((Join-Path $root $name),$name)}
foreach($name in @('Assembly-CSharp.dll.bytes','StaticTable.dll.bytes')){[IO.File]::WriteAllText((Join-Path $codes $name),$name)}
$game=[pscustomobject]@{Path=(Join-Path $root 'GF2_Exilium.exe')}
$source=Join-Path $root 'source.bindings';$target=Join-Path $root 'candidate.bindings'
$bytes=New-Object byte[] 30;[Text.Encoding]::ASCII.GetBytes('GF2BIND1').CopyTo($bytes,0);[BitConverter]::GetBytes([uint32]1).CopyTo($bytes,8)
$bytes[24]=42;[IO.File]::WriteAllBytes($source,$bytes)
$cacheDirs=@()
try {
    $identity=Get-BindingIdentity $game $build;$cacheDirs+=$identity.Cache
    Assert (!(Read-BindingCache $identity $target 77 123)) 'Missing cache accepted'
    Save-BindingCache $identity $source
    Assert (Read-BindingCache $identity $target 77 123) 'Valid cache transport rejected'
    $issued=[IO.File]::ReadAllBytes($target)
    Assert ([BitConverter]::ToUInt32($issued,12)-eq 77 -and [BitConverter]::ToInt64($issued,16)-eq 123 -and $issued[24]-eq 42) 'Process lifetime issuance changed profile body'
    $original=[IO.File]::ReadAllBytes($source);Assert ($original[12]-eq 0 -and $original[16]-eq 0) 'Cache source mutated'
    foreach($path in @((Join-Path $root 'GameAssembly.dll'),(Join-Path $root 'UnityPlayer.dll'),(Join-Path $codes 'StaticTable.dll.bytes'),(Join-Path $codes 'Assembly-CSharp.dll.bytes'),(Join-Path $build 'matcher/baseline.json'),(Join-Path $build 'GF2BindingDump.dll'),(Join-Path $build (Get-ModRelease).Dll),(Join-Path $build 'matcher/_internal/runtime.dll'))) {
        $saved=[IO.File]::ReadAllBytes($path);[IO.File]::AppendAllText($path,'changed')
        $changed=Get-BindingIdentity $game $build
        Assert ($changed.Key -ne $identity.Key -and !(Read-BindingCache $changed $target 77 123)) "Changed resource reused cache: $path"
        [IO.File]::WriteAllBytes($path,$saved)
    }
    $profile=Join-Path $identity.Cache 'profile.bindings';[IO.File]::AppendAllText($profile,'corrupt')
    Assert (!(Read-BindingCache $identity $target 77 123)) 'Corrupt cache accepted'
    $envelope=Join-Path $root 'verification.json'
    $info=@{cacheValidated=$true;complete=$true;pid=77;processBirth=123;assemblySha256=$identity.Hash;counts=@{types=51;fields=79;methods=10}}
    [IO.File]::WriteAllText($envelope,($info|ConvertTo-Json -Depth 4))
    Assert ((Read-CachedBindingVerification $envelope 77 123 $identity.Hash).complete) 'Valid live verification rejected'
    foreach($case in @('pid','birth','hash','counts','complete')) {
        $bad=$info.Clone();$bad.counts=$info.counts.Clone()
        switch($case){pid{$bad.pid=78}birth{$bad.processBirth=124}hash{$bad.assemblySha256='wrong'}counts{$bad.counts.methods=9}complete{$bad.complete=$false}}
        [IO.File]::WriteAllText($envelope,($bad|ConvertTo-Json -Depth 4))
        $failed=$false;try{Read-CachedBindingVerification $envelope 77 123 $identity.Hash|Out-Null}catch{$failed=$true}
        Assert $failed "Invalid live cache verification accepted: $case"
    }
    [IO.File]::WriteAllText($envelope,'{"cacheValidated":false,"classes":[],"complete":true}')
    Assert ($null -eq (Read-CachedBindingVerification $envelope 77 123 $identity.Hash)) 'Full fallback interpreted as cached success'
    Write-Host 'Binding cache: all game/helper/baseline hashes, corrupt/missing entries, immutable body with fresh process lifetime, complete live identity/scope and full-match fallback passed.'
} finally {
    foreach($path in @($root)+$cacheDirs){$resolved=[IO.Path]::GetFullPath($path);Assert ($resolved.StartsWith([IO.Path]::GetFullPath((Join-Path $project '.cache'))+[IO.Path]::DirectorySeparatorChar)) 'Cleanup escaped cache';if(Test-Path -LiteralPath $resolved){Remove-Item -LiteralPath $resolved -Recurse -Force}}
}
