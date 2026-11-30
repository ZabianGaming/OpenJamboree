# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.
[CmdletBinding()]
param(
    # default: the start screen's game (recompdata/game/Jamboree.exe); an older games/Recomp.exe install works too
    [string]$GameDir = '',
    [switch]$ApplyPending
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # tools/dev -> the project folder
if (-not $GameDir) { $GameDir = Join-Path $root 'recompdata\game' }
$game = (Resolve-Path -LiteralPath $GameDir).Path
$exeName = if (Test-Path -LiteralPath (Join-Path $game 'Jamboree.exe')) { 'Jamboree' } else { 'Recomp' }
$runtime = (Resolve-Path -LiteralPath (Join-Path $game "$exeName.exe")).Path
$state = Join-Path $game '.playtest'
$pending = Join-Path $state "$exeName.pending.exe"
$rollback = Join-Path $state "$exeName.rollback.exe"
New-Item -ItemType Directory -Path $state -Force | Out-Null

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
