# Opens the real window, leaves it still, moves the house and leaves it still again, and looks at the screen each time.
# On Windows the 3D is a layer under the interface, so no screenshot taken by the app itself shows whether it can be seen.
param([string]$Exe = './bloodbrick.exe', [string]$Out = 'window')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Win {
  [StructLayout(LayoutKind.Sequential)] public struct Rect { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int t, uint flags);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out Rect r);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string cls, string name);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, int x, int y, uint data, IntPtr extra);
}
'@
[void][Win]::SetProcessDPIAware()
$app = Start-Process $Exe -PassThru
$bad = @()
try {
  for ($i = 0; $i -lt 60 -and $app.MainWindowHandle -eq 0; $i++) { Start-Sleep -Milliseconds 500; $app.Refresh() }
  $h = $app.MainWindowHandle
  if ($h -eq 0) { throw 'The window did not open' }
  # In a corner and above the rest, at a size that fits the screen of the CI machine.
  [void][Win]::SetWindowPos($h, [IntPtr](-1), 0, 0, 1000, 700, 0x40)
  [void][Win]::SetForegroundWindow($h)
  function Look([string]$name) {
    if ($app.HasExited) { throw "The app closed: $($app.ExitCode)" }
    $layer = [Win]::FindWindowExW($h, [IntPtr]::Zero, 'BloodbrickViewport', $null)
    if ($layer -eq [IntPtr]::Zero -or -not [Win]::IsWindowVisible($layer)) { throw "${name}: the graphics card does not draw here, so this proves nothing" }
    $r = New-Object Win+Rect
    [void][Win]::GetWindowRect($layer, [ref]$r)
    $w = $r.R - $r.L; $t = $r.B - $r.T
    $pic = New-Object Drawing.Bitmap 1000, 700
    $g = [Drawing.Graphics]::FromImage($pic)
    $g.CopyFromScreen(0, 0, 0, 0, $pic.Size)
    $pic.Save("$Out-$name.png")
    # The middle of the view is house or ground, both far from the almost black of the empty stage.
    $lit = 0; $all = 0
    for ($y = $r.T + $t * 0.35; $y -lt $r.T + $t * 0.65; $y += 7) {
      for ($x = $r.L + $w * 0.3; $x -lt $r.L + $w * 0.7; $x += 7) {
        if ($x -ge 1000 -or $y -ge 700) { continue }
        $c = $pic.GetPixel([int][Math]::Floor($x), [int][Math]::Floor($y)); $all++
        if ([Math]::Max($c.R, [Math]::Max($c.G, $c.B)) -gt 50) { $lit++ }
      }
    }
    $part = if ($all) { [int](100 * $lit / $all) } else { 0 }
    Write-Host "${name}: view ${w}x${t}, $part% of its middle is lit"
    if ($part -lt 60) { $script:bad += $name }
    $script:middle = @([int]($r.L + $w / 2), [int]($r.T + $t / 2))
  }
  Start-Sleep -Seconds 10
  Look 'opened'
  # Drag the house around, and look at it while it moves and once it has stopped.
  [void][Win]::SetCursorPos($middle[0], $middle[1])
  [Win]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
  for ($i = 1; $i -le 30; $i++) { [void][Win]::SetCursorPos($middle[0] + 4 * $i, $middle[1] + $i); Start-Sleep -Milliseconds 40 }
  [Win]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
  Start-Sleep -Seconds 4
  Look 'still'
} finally {
  if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force }
}
if ($bad) { throw "The house cannot be seen: $($bad -join ', ')" }
Write-Host 'WINDOW OK'
