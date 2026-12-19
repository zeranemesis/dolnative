# Every stage of $Stages ("name,point,room") in TP or TWW through zelda_warp.c (DOLN_ZELDA_SWEEP), window captures
# <i>_<name>_1/2.png in $Out, restarted past a stage that crashes. A line per stage in $Out\summary.txt.
param([string]$Exe, [string]$StageList, [string]$Iso, [string]$Card, [string]$Script, [string[]]$Stages, [int]$Start = 7000,
      [int]$Secs = 16, [string]$Out, [string]$Aspect = "wide-hud", [string]$CardName = "MemoryCardA.EUR.raw")
if ($StageList) { $Stages = $StageList -split "\|" } # from another PowerShell (-File passes one string)
New-Item -ItemType Directory -Force $Out | Out-Null
# the game writes its own picture (AURORA_SHOT_REQ): a window capture is black once the session is locked
function Shot([string]$ppm) {
  [IO.File]::WriteAllText("$o\shot.tmp", $ppm); Move-Item -Force "$o\shot.tmp" "$o\shot.req"
  for ($t = 0; $t -lt 40 -and -not (Test-Path $ppm); $t++) { Start-Sleep -Milliseconds 200 }
}
# a black picture: a stage whose arrival never ends (TP's fields, TWW's test rooms) leaves the game deaf to the next warps
function Black([string]$ppm) {
  (Test-Path $ppm) -and [double](python -c "import sys; from PIL import Image, ImageStat; print(ImageStat.Stat(Image.open(sys.argv[1]).convert('L')).mean[0])" $ppm) -lt 2
}
$todo = [System.Collections.ArrayList]@(0..($Stages.Count - 1)); $run = 0
while ($todo.Count -and $run -lt 60) {
  $run++; $o = "$Out\run$run"; New-Item -ItemType Directory -Force $o | Out-Null
  if ($Card) { Copy-Item $Card "$o\$CardName" }
  $env:DOLN_USER_DIR = $o; $env:DOLN_INPUT = "$o\input.txt"; $env:DOLN_ASPECT = $Aspect; $env:DOLN_PERF = "1"; Remove-Item "$o\frames.csv" -ErrorAction SilentlyContinue; $env:DOLN_FRAME_TIMES = "$o\frames.csv"
  $env:AURORA_SHOT_REQ = "$o\shot.req"
  if ($Aspect -like "wide*") { $env:DOLN_WINDOW = "1600x900" } else { $env:DOLN_WINDOW = "1200x900" }
  $env:DOLN_ZELDA_SWEEP = ($todo | ForEach-Object { $Stages[$_] }) -join ";"
  $env:DOLN_ZELDA_SWEEP_START = "$Start"; $env:DOLN_ZELDA_SWEEP_SECS = "$Secs"
  (($Script -replace ";", "`n") + "`n") | Out-File -Encoding ascii -NoNewline "$o\input.txt"
  $p = Start-Process $Exe -ArgumentList "`"$Iso`"" -WorkingDirectory (Split-Path $Exe) -PassThru -RedirectStandardOutput "$o\stdout.txt" -RedirectStandardError "$o\stderr.txt"
  $seen = -1; $black = $false; $last = Get-Date; $deadline = (Get-Date).AddSeconds(400)
  while (-not $p.HasExited) {
    Start-Sleep 2
    $m = Select-String "^zelda sweep (\d+) (\S+)" "$o\stderr.txt" -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($m -and [int]$m.Matches[0].Groups[1].Value -gt $seen) {
      $seen = [int]$m.Matches[0].Groups[1].Value; $name = $m.Matches[0].Groups[2].Value; $idx = $todo[$seen]
      $last = Get-Date
      Start-Sleep 7; if (-not $p.HasExited) { Shot ("$Out\{0:d3}_{1}_1.ppm" -f $idx, $name) }
      Start-Sleep 6; if (-not $p.HasExited) { Shot ("$Out\{0:d3}_{1}_2.ppm" -f $idx, $name) }
      if ((Black ("$Out\{0:d3}_{1}_1.ppm" -f $idx, $name)) -and (Black ("$Out\{0:d3}_{1}_2.ppm" -f $idx, $name))) { $black = $true; break }
      if ($seen -eq $todo.Count - 1) { Start-Sleep 2; break }
    }
    if ($seen -ge 0 -and ((Get-Date) - $last).TotalSeconds -gt $Secs + 60) { break } # stuck
    if ($seen -lt 0 -and (Get-Date) -gt $deadline) { break }
  }
  $crashed = $p.HasExited
  if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
  $err = (Select-String "abort|exception|fatal|not a function" "$o\stderr.txt" | Select-Object -First 2 | ForEach-Object { $_.Line }) -join " / "
  for ($i = 0; $i -le $seen; $i++) {
    $st = $Stages[$todo[$i]]
    $tag = if ($i -eq $seen -and $black) { "BLACK (restarted after it)" } elseif ($i -eq $seen -and ($crashed -or ($seen -lt $todo.Count - 1))) { "CRASH/STUCK $err" } else { "ok" }
    Add-Content "$Out\summary.txt" ("{0:d3} {1}: {2}" -f $todo[$i], $st, $tag)
  }
  if ($seen -lt 0) { Add-Content "$Out\summary.txt" ("{0:d3} {1}: never reached ({2})" -f $todo[0], $Stages[$todo[0]], $err); $todo.RemoveAt(0) }
  else { $todo.RemoveRange(0, [Math]::Min($todo.Count, $seen + 1)) }
}
python -c "import glob,os,sys; from PIL import Image; [ (Image.open(f).save(f[:-4]+'.png'), os.remove(f)) for f in glob.glob(sys.argv[1]+'/*.ppm') ]" $Out
foreach ($k in "AURORA_SHOT_REQ", "DOLN_USER_DIR","DOLN_INPUT","DOLN_ASPECT","DOLN_PERF","DOLN_FRAME_TIMES","DOLN_WINDOW","DOLN_ZELDA_SWEEP","DOLN_ZELDA_SWEEP_START","DOLN_ZELDA_SWEEP_SECS") { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
"ZELDA SWEEP DONE: $Out\summary.txt"
