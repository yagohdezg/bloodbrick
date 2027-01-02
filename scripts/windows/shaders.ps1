# Compiles the shaders written inside app/native/viewport_win.c, as the app does when it starts.
# There, an error only means that the app falls back to the slower drawing, so nobody would notice.
$ErrorActionPreference = 'Stop'
$c = Get-Content app/native/viewport_win.c -Raw
$from = $c.IndexOf('static const char SHADERS[] =')
if ($from -lt 0) { throw 'viewport_win.c: SHADERS not found' }
$out = New-Object System.Text.StringBuilder
foreach ($line in ($c.Substring($from) -split "`n" | Select-Object -Skip 1)) {
  $t = $line.Trim()
  if ($t.StartsWith('"')) {
    $end = $t.LastIndexOf('"')
    [void]$out.Append($t.Substring(1, $end - 1).Replace('\n', "`n"))
    if ($t.EndsWith(';')) { break }
  }
}
$file = Join-Path $env:RUNNER_TEMP 'viewport.hlsl'
[IO.File]::WriteAllText($file, $out.ToString())
$fxc = (Get-Command fxc.exe -ErrorAction SilentlyContinue).Source
if (-not $fxc) { $fxc = (Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter fxc.exe | Where-Object FullName -Match 'x64' | Select-Object -Last 1).FullName }
$bad = 0
foreach ($q in 'scene_vs', 'shadow_vs', 'full_vs', 'scene_ps', 'mask_ps', 'sky_ps', 'edge_ps', 'sky_real_ps', 'tone_ps', 'scene_real_ps', 'pin_vs', 'pin_ps') {
  $target = if ($q.EndsWith('_vs')) { 'vs_4_0' } else { 'ps_4_0' }
  & $fxc /nologo /O3 /T $target /E $q /Fo "$env:RUNNER_TEMP\$q.cso" $file
  if ($LASTEXITCODE -ne 0) { $bad++; Write-Host "FAILED $q" } else { Write-Host "ok $q" }
}
if ($bad) { throw "$bad shaders do not compile" }
