param([Parameter(Mandatory=$true)][string]$MsvcRoot, [Parameter(Mandatory=$true)][string]$SdkRoot, [string]$SdkVersion='10.0.26100.0', [string[]]$Only=@())
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$testOut = Join-Path $projectRoot '.cache/verification'
New-Item -ItemType Directory -Path $testOut -Force | Out-Null
$env:TEMP = $testOut
$env:TMP = $testOut
$compiler = Join-Path $MsvcRoot 'bin/Hostx64/x64/cl.exe'
$env:PATH = (Split-Path -Parent $compiler) + ';' + $env:PATH
$includes = @("/I$MsvcRoot/include", "/I$SdkRoot/Include/$SdkVersion/ucrt", "/I$SdkRoot/Include/$SdkVersion/shared", "/I$SdkRoot/Include/$SdkVersion/um")
$libs = @("/LIBPATH:$MsvcRoot/lib/x64", "/LIBPATH:$SdkRoot/Lib/$SdkVersion/ucrt/x64", "/LIBPATH:$SdkRoot/Lib/$SdkVersion/um/x64")
$flags = @('/nologo','/O2','/MT','/W4','/EHsc','/std:c++17','/utf-8') + $includes
$tests = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'tests') -Filter '*.cpp' -File)
if ($Only.Count) {
    $tests=@($tests | Where-Object { $Only -contains $_.BaseName })
    if ($tests.Count -ne $Only.Count) { throw 'Unknown or duplicate selected test group.' }
}
Push-Location -LiteralPath $testOut
try {
    foreach ($test in $tests) {
        $exe = Join-Path $testOut ($test.BaseName + 'Test.exe')
        & $compiler @flags $test.FullName "/Fe:$exe" /link @libs user32.lib gdi32.lib
        if ($LASTEXITCODE -ne 0) { throw "Test build failed: $($test.Name)" }
        & $exe
        if ($LASTEXITCODE -ne 0) { throw "Verification failed: $($test.Name)" }
    }
} finally { Pop-Location }
Write-Host "Verification complete: $($tests.Count) C++ groups"
