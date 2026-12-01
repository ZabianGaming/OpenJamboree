# Builds the Windows release: dist/OpenJamboree-v<version>-Windows-x64.zip, for the Recomp Launcher and for players who
# unzip it and run OpenJamboree.exe (the start screen).
#   powershell -File launcher/make_release.ps1 -Version 0.1.0 [-Stage <folder>]
# Contents: the tracked source (git ls-files, without _work/ and the agent notes), recomplauncher.json at the top, the
# prebuilt runtime (recompiler/bin/runtime_win64_win32.exe), OpenJamboree.exe and a clean embedded Python 3.14
# (hash-checked) in deps/python.
# No game files, keys, GCC or SDL3: setup fetches GCC and SDL3 (hash-checked) on the player's PC.
# Based on launcher/make_release.ps1 from the Fulixts/OpenJamboree fork.
param([Parameter(Mandatory)][string]$Version, [string]$Stage = '', [switch]$NoZip)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$py = Join-Path $root 'deps\python\python.exe'
if (-not (Test-Path $py)) { throw 'deps\python\python.exe is missing: run recompiler\Install.bat first' }

# 1) the runtime, from this source (needs the GCC and G++ from recompiler\Install.bat)
$gcc = Join-Path $root 'deps\gcc\Library\bin\x86_64-w64-mingw32-gcc.exe'
if (-not (Test-Path $gcc)) { throw 'GCC is missing: run recompiler\Install.bat' }
& $py -u recompiler\switchrecomp.py --build-runtime --cc $gcc
if ($LASTEXITCODE) { throw 'building the runtime failed' }
$runtime = Join-Path $root 'recompiler\bin\runtime_win64_win32.exe'
if (-not (Test-Path $runtime)) { throw 'the runtime build left no recompiler\bin\runtime_win64_win32.exe' }

# 2) OpenJamboree.exe, the start screen and setup step (needs the .NET 10 SDK)
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build_launcher.ps1')
if ($LASTEXITCODE) { throw 'building OpenJamboree.exe failed' }

# 3) a clean embedded Python, the same package and hash as Install.bat
$pyPkg = Join-Path $env:TEMP 'python.3.14.9.nupkg'
if (-not (Test-Path $pyPkg) -or (Get-FileHash $pyPkg -Algorithm SHA256).Hash.ToLower() -ne '7cd9d07aec975212344dc6f7e45019378cf6775dd564181e269010a1eddaaec7') {
    Invoke-WebRequest 'https://api.nuget.org/v3-flatcontainer/python/3.14.9/python.3.14.9.nupkg' -OutFile $pyPkg
    if ((Get-FileHash $pyPkg -Algorithm SHA256).Hash.ToLower() -ne '7cd9d07aec975212344dc6f7e45019378cf6775dd564181e269010a1eddaaec7') { throw 'the Python download is damaged (checksum)' }
}

# 4) stage
if (-not $Stage) { $Stage = Join-Path $root "dist\OpenJamboree-v$Version" }
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Force $Stage | Out-Null
$Stage = (Resolve-Path $Stage).Path
foreach ($f in (git ls-files --cached --others --exclude-standard)) {   # tracked, plus new files not yet committed
    if ($f -like '_work/*' -or $f -like '.github/*' -or $f -in 'AGENTS.md', 'CLAUDE.md', '.gitignore') { continue }
    $dst = Join-Path $Stage $f
    New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null
    Copy-Item -LiteralPath $f $dst
}
Copy-Item $runtime (Join-Path $Stage 'recompiler\bin\runtime_win64_win32.exe')
Copy-Item OpenJamboree.exe (Join-Path $Stage 'OpenJamboree.exe')
$tmpPy = Join-Path $env:TEMP ('ojpy-' + [guid]::NewGuid())
Copy-Item $pyPkg "$tmpPy.zip"   # a .nupkg is a zip; Expand-Archive only takes the .zip name
Expand-Archive -Path "$tmpPy.zip" -DestinationPath $tmpPy -Force
Remove-Item "$tmpPy.zip"
Copy-Item -Recurse (Join-Path $tmpPy 'tools') (Join-Path $Stage 'deps\python')
Remove-Item -Recurse -Force $tmpPy
# what the setup step never uses (about 12 MB): pip and the tools to install it, venv, pydoc's data, sqlite, and the C
# headers and import libraries for building extensions. urllib (with ssl and email), tarfile, zipfile and zstd stay.
$pyDrop = 'Lib\site-packages', 'Lib\ensurepip', 'Lib\venv', 'Lib\pydoc_data', 'Lib\sqlite3', 'include', 'libs',
          'DLLs\sqlite3.dll', 'DLLs\_sqlite3.pyd'
foreach ($p in $pyDrop) { $full = Join-Path $Stage "deps\python\$p"; if (Test-Path $full) { Remove-Item -Recurse -Force $full } }
Set-Content -Path (Join-Path $Stage 'VERSION.txt') -Value $Version -Encoding ascii
# every file of the release, for the start screen's Update (launcher/app/Updater.cs): the next update removes the files
# this list has and the new release doesn't
$list = @(Get-ChildItem $Stage -Recurse -File | ForEach-Object { $_.FullName.Substring($Stage.Length + 1).Replace([char]92, [char]47) }) + 'release-files.txt'
Set-Content -Path (Join-Path $Stage 'release-files.txt') -Value ($list | Sort-Object) -Encoding ascii

# 5) nothing from the game may be in the package
$bad = Get-ChildItem $Stage -Recurse -File | Where-Object {
    $_.Extension -in '.nsp','.nsz','.xci','.xcz','.nca','.ncz','.nso','.nro','.npdm','.nacp','.keys' -or $_.Name -in 'main','rtld','sdk' -or $_.Name -like 'subsdk*' }
if ($bad) { throw "game files in the release: $($bad.FullName -join ', ')" }
$pyDir = Join-Path $Stage 'deps'
$badDirs = Get-ChildItem $Stage -Recurse -Directory | Where-Object { -not $_.FullName.StartsWith($pyDir) -and
    ($_.Name -in 'exefs','romfs','recompdata','games' -or $_.Name -like '*_build' -or $_.Name -like '*_data') }
if ($badDirs) { throw "game folders in the release: $($badDirs.FullName -join ', ')" }

if ($NoZip) { Write-Output $Stage; return }
$zip = Join-Path $root "dist\OpenJamboree-v$Version-Windows-x64.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
# Windows' tar (bsdtar) writes the zip with / in its paths; Compress-Archive in Windows PowerShell writes \, which
# other unzip tools turn into file names with backslashes
$items = @(Get-ChildItem -LiteralPath $Stage -Force | ForEach-Object { $_.Name })
& (Join-Path $env:SystemRoot 'System32\tar.exe') -a -c -f $zip -C $Stage @items   # not Git's GNU tar, which can't write zips
if ($LASTEXITCODE) { throw "tar failed to write $zip" }
Write-Output $zip
