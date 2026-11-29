# Builds OpenJamboree.exe (tools/launcher: the start screen and the setup step) into the project folder, where it
# runs from a source checkout the same way it does from a release. Needs the .NET 10 SDK.
#   powershell -File launcher/build_launcher.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $env:TEMP ('ojlauncher-' + [guid]::NewGuid())
& dotnet publish (Join-Path $root 'tools\launcher') -f net10.0-windows -r win-x64 -c Release -o $out -v q -nologo
if ($LASTEXITCODE) { throw 'dotnet publish failed' }
Copy-Item (Join-Path $out 'OpenJamboree.exe') (Join-Path $root 'OpenJamboree.exe') -Force
Remove-Item -Recurse -Force $out
Write-Output (Join-Path $root 'OpenJamboree.exe')
