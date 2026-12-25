# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.

function Get-PlaytestInstall([string]$Checkout) {
    $branch = git -C $Checkout branch --show-current
    if ($LASTEXITCODE -ne 0 -or !$branch) { throw 'Check out a branch before selecting a playtest install.' }
    $commonDir = git -C $Checkout rev-parse --path-format=absolute --git-common-dir
    if ($LASTEXITCODE -ne 0) { throw 'Could not locate the shared Git directory.' }
    $workspace = Split-Path -Parent $commonDir
    $data = Join-Path $workspace 'recompdata'
    if ($branch -ceq 'main') {
        $game = Join-Path $data 'game'
    } else {
        $folder = $branch.Replace('/', '-')
        if ($folder.IndexOfAny([IO.Path]::GetInvalidFileNameChars()) -ge 0 -or $folder.EndsWith('.')) {
            throw "Branch '$branch' cannot be used as a Windows playtest folder name."
        }
        $branches = git -C $Checkout for-each-ref --format='%(refname:lstrip=2)' refs/heads
        if ($LASTEXITCODE -ne 0) { throw 'Could not check for conflicting playtest folders.' }
        $conflicts = $branches | Where-Object { $_ -cne $branch -and $_.Replace('/', '-') -eq $folder }
        if ($conflicts) { throw "Branch '$branch' shares playtest folder '$folder' with $conflicts." }
        $game = Join-Path $data "branches/$folder"
    }
    [pscustomobject]@{ DataDir = $data; GameDir = $game }
}
