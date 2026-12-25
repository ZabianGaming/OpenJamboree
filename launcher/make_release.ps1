# Builds the Windows release: dist/OpenJamboree-v<version>-Windows-x64.zip, for the Recomp Launcher and for players who
# unzip it and run OpenJamboree.exe (the start screen).
#   powershell -File launcher/make_release.ps1 -Version 0.1.0 [-Stage <new-folder>] [-VulkanPreview]
# Contents: the tracked source (git ls-files, without _work/ and the agent notes), recomplauncher.json at the top, the
# prebuilt runtime (recompiler/bin/runtime_win64_win32.exe), OpenJamboree.exe and a clean embedded Python 3.14
# (hash-checked) in deps/python.
# -VulkanPreview includes the native Vulkan renderer and helpers, with a separate ZIP name.
# No game files, keys, GCC or SDL3: setup fetches GCC and SDL3 (hash-checked) on the player's PC.
# Based on launcher/make_release.ps1 from the Fulixts/OpenJamboree fork.
param([Parameter(Mandatory)][string]$Version, [string]$Stage = '', [switch]$NoZip, [switch]$VulkanPreview)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$py = Join-Path $root 'deps\python\python.exe'
if (-not (Test-Path $py)) { throw 'deps\python\python.exe is missing: run recompiler\Install.bat first' }

$suffix = if ($VulkanPreview) { '-VulkanPreview' } else { '' }
# VERSION.txt is also how the updater distinguishes versions on the preview track.
$previewVersion = $Version -match '^\d+\.\d+\.\d+-preview\.\d+$'
if ([bool]$VulkanPreview -ne $previewVersion) {
    throw 'Use -VulkanPreview with a version in the form x.y.z-preview.N. Use a regular version for the standard package.'
}
if (-not $Stage) { $Stage = Join-Path $root "dist\OpenJamboree-v$Version$suffix" }
if (Test-Path -LiteralPath $Stage) { throw "Choose a new staging folder: $Stage" }

function Test-LocalGamePath([string]$Path) {
    $name = Split-Path -Leaf $Path
    if ([IO.Path]::GetExtension($name) -in '.nsp','.nsz','.xci','.xcz','.nca','.ncz','.nso','.nro','.npdm','.nacp','.keys','.log','.spv','.hints' -or
        $name -in 'main','rtld','sdk','pipelines.tsv','pack2.bin','index2.bin','openjamboree_build.json' -or
        $name -like 'subsdk*' -or $name -like '*_code.dll' -or $name -like 'bqSaveData*') { return $true }
    foreach ($dir in ((Split-Path -Parent $Path) -split '[/\\]')) {
        if ($dir -in 'exefs','romfs','recompdata','games','astc_cache','shader_cache','Jamboree_nvn' -or
            $dir -like '*_build' -or $dir -like '*_data') { return $true }
    }
    return $false
}

# Check source paths before copying any files into the package.
$files = @(git ls-files --cached --others --exclude-standard | Where-Object {
    $_ -notlike '_work/*' -and $_ -notlike '.github/*' -and $_ -notin 'AGENTS.md', 'CLAUDE.md', '.gitignore'
})
if ($LASTEXITCODE) { throw 'listing release source files failed' }
$bad = @($files | Where-Object { Test-LocalGamePath $_ })
if ($bad) { throw "local game files in release sources: $($bad -join ', ')" }

$gcc = Join-Path $root 'deps\gcc\Library\bin\x86_64-w64-mingw32-gcc.exe'
if (-not (Test-Path $gcc)) { throw 'GCC is missing: run recompiler\Install.bat' }
# Build into an isolated folder so packaging leaves the development executables alone.
$buildDir = (New-Item -ItemType Directory -Path (Join-Path $root ("_work\package-build-" + [guid]::NewGuid()))).FullName
$runtime = Join-Path $buildDir 'runtime_win64_win32.exe'
$savedNoNvn = $env:SWR_NO_NVN
try {
    if ($VulkanPreview) {
        $env:SWR_NO_NVN = $null
        & $py -u tools/build_nvn.py --texture-prep
        if ($LASTEXITCODE -or !(Test-Path -LiteralPath 'build/nvn/libnvn.a')) { throw 'building Vulkan failed' }
    } else { $env:SWR_NO_NVN = '1' }
    & $py -u tools/dev/build.py $runtime
    if ($LASTEXITCODE) { throw 'building the runtime failed' }
} finally { $env:SWR_NO_NVN = $savedNoNvn }
if (-not (Test-Path $runtime)) { throw 'the runtime build left no recompiler\bin\runtime_win64_win32.exe' }

# 2) OpenJamboree.exe, the start screen and setup step (needs the .NET 10 SDK)
$launcher = Join-Path $buildDir 'launcher'
& dotnet publish (Join-Path $PSScriptRoot 'app') -f net10.0-windows -r win-x64 -c Release -o $launcher -v q -nologo
if ($LASTEXITCODE) { throw 'building OpenJamboree.exe failed' }

# 3) a clean embedded Python, the same package and hash as Install.bat
$pyPkg = Join-Path $env:TEMP 'python.3.14.9.nupkg'
if (-not (Test-Path $pyPkg) -or (Get-FileHash $pyPkg -Algorithm SHA256).Hash.ToLower() -ne '7cd9d07aec975212344dc6f7e45019378cf6775dd564181e269010a1eddaaec7') {
    Invoke-WebRequest 'https://api.nuget.org/v3-flatcontainer/python/3.14.9/python.3.14.9.nupkg' -OutFile $pyPkg
    if ((Get-FileHash $pyPkg -Algorithm SHA256).Hash.ToLower() -ne '7cd9d07aec975212344dc6f7e45019378cf6775dd564181e269010a1eddaaec7') { throw 'the Python download is damaged (checksum)' }
}

# 4) stage
New-Item -ItemType Directory -Path $Stage | Out-Null
$Stage = (Resolve-Path $Stage).Path
foreach ($f in $files) {
    $dst = Join-Path $Stage $f
    New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null
    Copy-Item -LiteralPath $f $dst
}
Copy-Item $runtime (Join-Path $Stage 'recompiler\bin\runtime_win64_win32.exe')
Copy-Item -LiteralPath (Join-Path $launcher 'OpenJamboree.exe') -Destination (Join-Path $Stage 'OpenJamboree.exe')
$tmpPy = Join-Path $buildDir 'embedded-python'
& $py -I -m zipfile -e $pyPkg $tmpPy
if ($LASTEXITCODE) { throw 'unpacking embedded Python failed' }
Copy-Item -Recurse (Join-Path $tmpPy 'tools') (Join-Path $Stage 'deps\python')
if ((Get-Item -LiteralPath $tmpPy).Parent.FullName -ne $buildDir) { throw 'unexpected Python extraction path' }
Remove-Item -LiteralPath $tmpPy -Recurse -Force
# what the setup step never uses (about 12 MB): pip and the tools to install it, venv, pydoc's data, sqlite, and the C
# headers and import libraries for building extensions. urllib (with ssl and email), tarfile, zipfile and zstd stay.
$pyDrop = 'Lib\site-packages', 'Lib\ensurepip', 'Lib\venv', 'Lib\pydoc_data', 'Lib\sqlite3', 'include', 'libs',
          'DLLs\sqlite3.dll', 'DLLs\_sqlite3.pyd'
foreach ($p in $pyDrop) { $full = Join-Path $Stage "deps\python\$p"; if (Test-Path $full) { Remove-Item -Recurse -Force $full } }
if ($VulkanPreview) {
    $helpers = Join-Path $Stage 'deps\vulkan'
    & $py -I (Join-Path $PSScriptRoot 'stage_vulkan_tools.py') $helpers
    if ($LASTEXITCODE) { throw 'staging SPIRV-Tools failed' }
    Copy-Item -LiteralPath 'build/nvn/vk_texture_prep.exe' -Destination $helpers
}
Set-Content -Path (Join-Path $Stage 'VERSION.txt') -Value $Version -Encoding ascii
# every file of the release, for the start screen's Update (launcher/app/Updater.cs): the next update removes the files
# this list has and the new release doesn't
$list = @(Get-ChildItem $Stage -Recurse -File | ForEach-Object { $_.FullName.Substring($Stage.Length + 1).Replace([char]92, [char]47) }) + 'release-files.txt'
Set-Content -Path (Join-Path $Stage 'release-files.txt') -Value ($list | Sort-Object) -Encoding ascii

# 5) nothing from the game may be in the package
$bad = @($list | Where-Object { Test-LocalGamePath $_ })
if ($bad) { throw "local game files in the release: $($bad -join ', ')" }

if ($NoZip) { Write-Output $Stage; return }
$dist = (New-Item -ItemType Directory -Force -Path (Join-Path $root 'dist')).FullName
$zip = Join-Path $dist "OpenJamboree-v$Version-Windows-x64$suffix.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
# Windows' tar (bsdtar) writes the zip with / in its paths; Compress-Archive in Windows PowerShell writes \, which
# other unzip tools turn into file names with backslashes
$items = @(Get-ChildItem -LiteralPath $Stage -Force | ForEach-Object { $_.Name })
& (Join-Path $env:SystemRoot 'System32\tar.exe') -a -c -f $zip -C $Stage @items   # not Git's GNU tar, which can't write zips
if ($LASTEXITCODE) { throw "tar failed to write $zip" }
Write-Output $zip
