# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.
[CmdletBinding()]
param(
    # Defaults to the current branch's install. An explicit isolated test directory may use Recomp.exe.
    [string]$GameDir = '',
    [switch]$ApplyPending
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # tools/dev -> the project folder
. (Join-Path $PSScriptRoot 'playtest-path.ps1')
$install = Get-PlaytestInstall $root
if (-not $GameDir) { $GameDir = $install.GameDir }
if (-not (Test-Path -LiteralPath $GameDir -PathType Container)) {
    throw "Playtest directory not found at $GameDir. Prepare the current branch's install first."
}
$game = (Resolve-Path -LiteralPath $GameDir).Path
$dataPrefix = $install.DataDir + [IO.Path]::DirectorySeparatorChar
if ($game.StartsWith($dataPrefix, [StringComparison]::OrdinalIgnoreCase) -and $game -ne $install.GameDir) {
    throw "This checkout can only update its own install under recompdata: $($install.GameDir)"
}
for ($dir = Get-Item -LiteralPath $game; $dir; $dir = $dir.Parent) {
    if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Playtest directory contains a link at $($dir.FullName). Use the actual install path."
    }
}
$exeName = if (Test-Path -LiteralPath (Join-Path $game 'Jamboree.exe')) { 'Jamboree' } else { 'Recomp' }
$runtime = (Resolve-Path -LiteralPath (Join-Path $game "$exeName.exe")).Path
$state = Join-Path $game '.playtest'
$pending = Join-Path $state "$exeName.pending.exe"
$rollback = Join-Path $state "$exeName.rollback.exe"
New-Item -ItemType Directory -Path $state -Force | Out-Null
if ((Get-Item -LiteralPath $state -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
    throw "The playtest update folder must be local to $game."
}

function Test-RuntimeRunning {
    Get-Process -Name $exeName -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $runtime } | Select-Object -First 1
}

# Keep the candidate, pending build, and rollback on the game's volume. The lock
# prevents another invocation from replacing the pending build during installation.
$lock = [IO.File]::Open((Join-Path $state 'update.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
$candidate = $null
try {
    if (!$ApplyPending) {
        $candidate = Join-Path $state ([guid]::NewGuid().ToString() + '.exe')
        # A checkout that links the Vulkan layer refreshes it first (incremental), so runtime/nvn edits reach the build.
        if ((Test-Path -LiteralPath (Join-Path $root 'build/nvn/libnvn.a')) -and !$env:SWR_NO_NVN) {
            & (Join-Path $root 'deps/python/python.exe') -u (Join-Path $root 'tools/build_nvn.py') --texture-prep
            if ($LASTEXITCODE -ne 0) { throw 'Vulkan layer build failed. The installed runtime and any pending update are intact.' }
        }
        & (Join-Path $root 'deps/python/python.exe') (Join-Path $PSScriptRoot 'build.py') $candidate
        if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $candidate -PathType Leaf)) {
            throw 'Runtime build failed. The installed runtime and any pending update are intact.'
        }
        if ([IO.File]::Exists($pending)) {
            [IO.File]::Replace($candidate, $pending, [NullString]::Value)
        } else {
            [IO.File]::Move($candidate, $pending)
        }
    }
    if (![IO.File]::Exists($pending)) {
        Write-Output 'There is no pending playtest runtime.'
        return
    }
    if (Test-RuntimeRunning) {
        Write-Output 'The game is running. The update is staged. Close the game and rerun with -ApplyPending.'
        return
    }
    try {
        [IO.File]::Replace($pending, $runtime, $rollback)
    } catch {
        $code = $_.Exception.GetBaseException().HResult -band 0xffff
        if ($code -in 32,33 -or (Test-RuntimeRunning)) {
            Write-Output "$exeName.exe is in use. The update is staged. Rerun with -ApplyPending when it is available."
            return
        }
        throw
    }
    Write-Output "Updated $runtime"
    Write-Output "Rollback runtime: $rollback"
} finally {
    if ($candidate -and [IO.File]::Exists($candidate)) {
        Remove-Item -LiteralPath $candidate -ErrorAction Continue
    }
    $lock.Dispose()
}
