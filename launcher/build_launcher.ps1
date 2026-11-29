# Builds OpenJamboree.exe (tools/launcher: the start screen and the setup step) into the project folder, where it
# runs from a source checkout the same way it does from a release. Needs the .NET 10 SDK.
#   powershell -File launcher/build_launcher.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $env:TEMP ('ojlauncher-' + [guid]::NewGuid())
& dotnet publish (Join-Path $root 'tools\launcher') -f net10.0-windows -r win-x64 -c Release -o $out -v q -nologo
if ($LASTEXITCODE) { throw 'dotnet publish failed' }
$dst = Join-Path $root 'OpenJamboree.exe'
$old = Join-Path $root 'OpenJamboree.old.exe'
if (Test-Path $old) { Remove-Item -Force $old -ErrorAction SilentlyContinue }
# a running start screen can't be overwritten but can be renamed: the new one is used the next time it opens
if (Test-Path $dst) { try { Copy-Item (Join-Path $out 'OpenJamboree.exe') $dst -Force -ErrorAction Stop; $done = $true } catch { Move-Item -Force $dst $old } }
if (-not $done) { Copy-Item (Join-Path $out 'OpenJamboree.exe') $dst -Force }
Remove-Item -Recurse -Force $out
Write-Output (Join-Path $root 'OpenJamboree.exe')
