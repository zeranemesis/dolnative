# Melee USA rev 2: every stage of $Stages through melee_warp.c (DOLN_MELEE_WARP), the game's own debug fight
# ("6 4 <stage> <fighters>", played by the computer), two pictures each, restarted past a stage that crashes.
# A line per stage in $Out\summary.txt.
param([string]$Exe, [string]$Iso, [string]$Stages, [string]$Out, [int]$Secs = 14, [string]$Fighters = "2 9 -1 -1",
      [string]$Aspect = "wide-hud")
New-Item -ItemType Directory -Force $Out | Out-Null
$todo = [System.Collections.ArrayList]@([int[]]($Stages -split ",")); $run = 0
while ($todo.Count -and $run -lt 60) {
  $run++; $o = "$Out\run$run"; New-Item -ItemType Directory -Force $o | Out-Null
  $warp = "$o\warp.txt"
  $env:DOLN_USER_DIR = $o; $env:DOLN_ASPECT = $Aspect; $env:DOLN_PERF = "1"; Remove-Item "$o\frames.csv" -ErrorAction SilentlyContinue; $env:DOLN_FRAME_TIMES = "$o\frames.csv"; $env:DOLN_MELEE_WARP = $warp
  $env:AURORA_SHOT_REQ = "$o\shot.req"; $env:DOLN_WINDOW = if ($Aspect -like "wide*") { "1600x900" } else { "1200x900" }
  $p = Start-Process $Exe -ArgumentList "`"$Iso`"" -WorkingDirectory (Split-Path $Exe) -PassThru -RedirectStandardOutput "$o\stdout.txt" -RedirectStandardError "$o\stderr.txt"
  for ($t = 0; $t -lt 600 -and -not $p.HasExited -and -not (Select-String -Quiet "frame 1 presented" "$o\stderr.txt" -ErrorAction SilentlyContinue); $t++) { Start-Sleep 1 } # shader preparation (DOLN_WAIT_SHADERS) holds the first image back
  Start-Sleep 25 # title screen
  $done = 0
  foreach ($st in @($todo)) {
    if ($p.HasExited) { break }
    [IO.File]::WriteAllText("$warp.tmp", "6 4 $st $Fighters"); Move-Item -Force "$warp.tmp" $warp
    $shots = 0
    foreach ($k in 1, 2) {
      Start-Sleep ([int]($Secs / 2)); if ($p.HasExited) { break }
      $ppm = "$Out\{0:d3}_{1}.ppm" -f $st, $k
      [IO.File]::WriteAllText("$o\shot.tmp", $ppm); Move-Item -Force "$o\shot.tmp" "$o\shot.req"
      for ($t = 0; $t -lt 40 -and -not (Test-Path $ppm); $t++) { Start-Sleep -Milliseconds 200 }
      if (Test-Path $ppm) { $shots++ }
    }
    if ($p.HasExited -or -not $shots) { break } # no picture: frozen
    Add-Content "$Out\summary.txt" ("{0:d3}: ok" -f $st); $done++
  }
  $crashed = $p.HasExited
  if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
  if ($done -lt $todo.Count) {
    $err = (Select-String "abort|exception|fatal|not a function|assert" "$o\stderr.txt" | Select-Object -First 2 | ForEach-Object { $_.Line }) -join " / "
    Add-Content "$Out\summary.txt" ("{0:d3}: CRASH crashed=$crashed $err" -f $todo[$done])
    $done++
  }
  $todo.RemoveRange(0, [Math]::Min($todo.Count, $done))
}
python -c "import glob,os,sys; from PIL import Image; [ (Image.open(f).save(f[:-4]+'.png'), os.remove(f)) for f in glob.glob(sys.argv[1]+'/*.ppm') ]" $Out
foreach ($k in "AURORA_SHOT_REQ", "DOLN_USER_DIR", "DOLN_ASPECT", "DOLN_PERF","DOLN_FRAME_TIMES", "DOLN_WINDOW", "DOLN_MELEE_WARP") { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
"MELEE SWEEP DONE: $Out\summary.txt"
