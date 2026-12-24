param([string]$Python = 'python', [Parameter(Mandatory=$true)][string]$OutputDir)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$cache = Join-Path $projectRoot '.cache/matcher'
$deps = Join-Path $cache 'python-deps'
New-Item -ItemType Directory -Path $cache,$deps,(Join-Path $cache 'temp') -Force | Out-Null
$env:TEMP = Join-Path $cache 'temp'
$env:TMP = $env:TEMP
$oldPythonPath = $env:PYTHONPATH
try {
    $env:PYTHONPATH = $deps
    & $Python -c "import PyInstaller,dncil; assert PyInstaller.__version__ == '6.17.0'"
    if ($LASTEXITCODE -ne 0) {
        & $Python -m pip install --disable-pip-version-check --no-warn-script-location --upgrade `
            --target $deps --cache-dir (Join-Path $cache 'pip-cache') 'pyinstaller==6.17.0' 'dncil==1.0.2'
        if ($LASTEXITCODE -ne 0) { throw 'Matcher build dependencies failed' }
    }
    & $Python -m PyInstaller --noconfirm --onedir --console --name GF2BindingMatcher `
        --distpath (Join-Path $cache 'frozen') --workpath (Join-Path $cache 'work') --specpath $cache `
        --paths $deps --paths $PSScriptRoot (Join-Path $PSScriptRoot 'match_bindings.py')
    if ($LASTEXITCODE -ne 0) { throw 'Standalone matcher build failed' }
    $source = Join-Path $cache 'frozen/GF2BindingMatcher'
    $destination = Join-Path ([IO.Path]::GetFullPath($OutputDir)) 'matcher'
    New-Item -ItemType Directory -Path $destination -Force | Out-Null
    Get-ChildItem -LiteralPath $source | Copy-Item -Destination $destination -Recurse -Force
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'baseline.json') -Destination $destination -Force
    $licenses = Join-Path $destination 'licenses'
    New-Item -ItemType Directory -Path $licenses -Force | Out-Null
    $notices = @(Get-ChildItem -LiteralPath $deps -Directory -Filter '*.dist-info' | ForEach-Object {
        $package = $_.Name
        Get-ChildItem -LiteralPath $_.FullName -Recurse -File | Where-Object Name -Match '^(LICENSE|COPYING|NOTICE)' | ForEach-Object {
            $name = $package + '-' + $_.Name
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $licenses $name) -Force
            $name
        }
    })
    & $Python -c "import pathlib,sys; p=pathlib.Path(sys.base_prefix)/'LICENSE.txt'; assert p.is_file(); print(p)" | ForEach-Object {
        Copy-Item -LiteralPath $_ -Destination (Join-Path $licenses 'Python-LICENSE.txt') -Force
    }
    if ($LASTEXITCODE -ne 0) { throw 'Python license missing' }
    [IO.File]::WriteAllLines((Join-Path $licenses 'CONTENTS.txt'), $notices, [Text.UTF8Encoding]::new($false))
} finally { $env:PYTHONPATH = $oldPythonPath }
Write-Host "Standalone matcher built: $destination"
