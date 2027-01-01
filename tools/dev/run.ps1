param([int]$Seconds=40, [string]$ShotList="", [string]$Tag="run", [string]$Keys="", [switch]$Foreground, [string]$GameDir)
# Launches a test instance and captures screenshots only at requested times.
# By default the game runs in background mode (SWR_BACKGROUND=1): off-screen, never focused, muted, the real pad
# and keyboard ignored, so a test does not disturb someone using the PC. -Foreground shows the window as usual.
$ErrorActionPreference = "Stop"
$Shots = @(if ($ShotList.Trim()) { $ShotList.Split(",") | ForEach-Object { [int]$_ } })
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # tools/dev -> the Switch2Recomp folder
$game = if ($GameDir) {
    (Resolve-Path -LiteralPath $GameDir).Path
} else {
    . (Join-Path $PSScriptRoot 'playtest-path.ps1')
    (Get-PlaytestInstall $root).GameDir
}
# the start screen's build is Jamboree.exe; replays and older installs use Recomp.exe
$exe = if (Test-Path -LiteralPath (Join-Path $game "Jamboree.exe")) { Join-Path $game "Jamboree.exe" } else { Join-Path $game "Recomp.exe" }
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Test executable not found at $exe" }
$out  = Join-Path $root "_work\shots"   # local test output, not in git
if ($Shots.Count) { New-Item -ItemType Directory -Force $out | Out-Null }
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L,T,R,B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint c, uint t);
}
"@
[W]::SetProcessDPIAware() | Out-Null
# Keys: "time:vk,time:vk" e.g. "25:0x0D,27:0x58"  (vk codes)
$keyEvents = @()
if($Keys){ foreach($k in $Keys.Split(',')){ $a=$k.Split(':'); $keyEvents += ,@([double]$a[0], $a[1]) } }
$shotIdx = 0; $keyIdx = 0
$env:SWR_INPUT_UNFOCUSED = "1"   # keys count even if Windows keeps another window in front
$env:SWR_BACKGROUND = if($Foreground){ "" } else { "1" }
if (Get-Process Recomp,Jamboree -ErrorAction SilentlyContinue) {
  throw "The game is already running. Close it before starting a test."
}
$p = Start-Process -FilePath $exe -WorkingDirectory $game -PassThru
$t0 = Get-Date
$windowProcess = $p
$lastChildScan = -1

function Get-ReplayChildren {
  # The Vulkan runtime can relaunch the same executable to reserve the guest address space.
  $name = Split-Path -Leaf $exe
  $pending = @(Get-CimInstance Win32_Process -Filter "Name = '$name'" | Where-Object ExecutablePath -eq $exe)
  $owners = @($p.Id)
  while ($true) {
    $children = @($pending | Where-Object { $_.ParentProcessId -in $owners -and $_.ProcessId -notin $owners })
    if (-not $children.Count) { break }
    foreach ($child in $children) {
      $owners += $child.ProcessId
      Get-Process -Id $child.ProcessId -ErrorAction SilentlyContinue | Where-Object Path -eq $exe
    }
  }
}

try {
  while(((Get-Date)-$t0).TotalSeconds -lt $Seconds){
    Start-Sleep -Milliseconds 250
    $el = ((Get-Date)-$t0).TotalSeconds
    if($p.HasExited){ Write-Output "exited at $([int]$el)s code $($p.ExitCode)"; break }
    $windowProcess.Refresh()
    $h = if ($windowProcess.HasExited) { [IntPtr]::Zero } else { $windowProcess.MainWindowHandle }
    if ($h -eq 0 -and $el -ge ($lastChildScan + 1)) {
      $lastChildScan = $el
      $childWindow = Get-ReplayChildren | Where-Object MainWindowHandle -ne 0 | Select-Object -First 1
      if ($childWindow) {
        $windowProcess = $childWindow
        $h = $windowProcess.MainWindowHandle
        Write-Output "using relaunched game window (PID $($windowProcess.Id))"
      }
    }
    while($h -ne 0 -and $keyIdx -lt $keyEvents.Count -and $el -ge $keyEvents[$keyIdx][0]){
      # "vk+vk@ms": keys pressed together, held for ms (default 200)
      $spec=$keyEvents[$keyIdx][1].Split('@'); $hold= if($spec.Count -gt 1){ [int]$spec[1] } else { 200 }
      $vks=@($spec[0].Split('+') | ForEach-Object { [Convert]::ToInt32($_,16) }); $vk=$keyEvents[$keyIdx][1]
      if($Foreground){ [W]::SetForegroundWindow($h) | Out-Null; Start-Sleep -Milliseconds 100 }
      foreach($v in $vks){ $sc=[W]::MapVirtualKey($v,0); [W]::PostMessage($h,0x100,[IntPtr]$v,[IntPtr](1 -bor ($sc -shl 16))) | Out-Null }
      Start-Sleep -Milliseconds $hold
      foreach($v in $vks){ $sc=[W]::MapVirtualKey($v,0); [W]::PostMessage($h,0x101,[IntPtr]$v,[IntPtr]([int64]0xC0000001 -bor ($sc -shl 16))) | Out-Null }
      Write-Output "key $vk at $([int]$el)s"; $keyIdx++
    }
    if($shotIdx -lt $Shots.Count -and $el -ge $Shots[$shotIdx]){
      if($h -ne 0){
        # the runtime's own F7 screenshot (a desktop capture of the GL window comes out black)
        $cap="$game\captures"; $before=@(Get-ChildItem "$cap\F7_*.png" -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
        $sc=[W]::MapVirtualKey(0x76,0); [W]::PostMessage($h,0x100,[IntPtr]0x76,[IntPtr](1 -bor ($sc -shl 16))) | Out-Null
        Start-Sleep -Milliseconds 100; [W]::PostMessage($h,0x101,[IntPtr]0x76,[IntPtr]([int64]0xC0000001 -bor ($sc -shl 16))) | Out-Null
        $f="$out\$Tag`_$($Shots[$shotIdx])s.png"; $got=$null
        for($i=0;$i -lt 30 -and -not $got;$i++){ Start-Sleep -Milliseconds 100
          $got=Get-ChildItem "$cap\F7_*.png" -ErrorAction SilentlyContinue | Where-Object { $_.Name -notlike '*.window.png' -and $before -notcontains $_.FullName } | Select-Object -First 1 }
        if($got){ Start-Sleep -Milliseconds 300; Move-Item $got.FullName $f -Force; Write-Output "shot $f" } else { Write-Output "no F7 shot at $([int]$el)s" }
      }
      else { Write-Output "no hwnd at $([int]$el)s" }
      $shotIdx++
    }
  }
} finally {
  if (-not $p.HasExited) {
    $windowProcess.Refresh()
    $h = if ($windowProcess.HasExited) { [IntPtr]::Zero } else { $windowProcess.MainWindowHandle }
    if ($h -eq 0) {
      $childWindow = Get-ReplayChildren | Where-Object MainWindowHandle -ne 0 | Select-Object -First 1
      if ($childWindow) { $h = $childWindow.MainWindowHandle }
    }
    if ($h -ne [IntPtr]::Zero -and [W]::PostMessage($h, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) -and $p.WaitForExit(5000)) {
      Write-Output "test closed with exit code $($p.ExitCode)"
    } elseif (-not $p.HasExited) {
      $children = @(Get-ReplayChildren | Sort-Object StartTime -Descending)
      foreach ($child in $children) {
        if (-not $child.HasExited) { $child.Kill(); $child.WaitForExit() }
      }
      if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() }
      Write-Output "test process stopped after it did not close normally"
    }
  }
}
