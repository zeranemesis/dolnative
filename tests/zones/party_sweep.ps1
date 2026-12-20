# Mario Party 4-7: every overlay of $Ids in sweeps (hudson_warp.c, via selmenuDLL 112), restarted after a crash at the next id.
# Captures <zone>_<n>.png every $Every s, a line per zone in $Out\summary.txt (crash lines, img/s).
# The game writes its own pictures (Aurora AURORA_SHOT_REQ), which works in a locked session.
param([string]$Ids, [string]$Out = "$env:TEMP\mp5_sweep", [int]$Secs = 14, [int]$Every = 6,
      [string]$Exe, [string[]]$Env = @(), [string]$Aspect = "",
      [string]$Script = "", [string]$Iso = "", [int]$Sel = 112)
$iso = $Iso
New-Item -ItemType Directory -Force $Out | Out-Null
$todo = [System.Collections.ArrayList]@([int[]]($Ids -split ",")); $run = 0
while ($todo.Count) {
  $run++; $o = "$Out\run$run"; New-Item -ItemType Directory -Force $o | Out-Null
  $env:DOLN_USER_DIR = $o; $env:DOLN_PERF = "1"; Remove-Item "$o\frames.csv" -ErrorAction SilentlyContinue; $env:DOLN_FRAME_TIMES = "$o\frames.csv"; $env:DOLN_INPUT = "$o\input.txt"
  $env:DOLN_MP4_SWEEP = ($todo -join ","); $env:DOLN_MP4_SWEEP_SECS = "$Secs"
  foreach ($e in $Env) { $k, $v = $e -split "=", 2; Set-Item "env:$k" $v }
  $in = "wait 1500`nstart 10`nwait 200`na 10`n" + $(if ($Script) { $Script -replace ";", "`n" } else { "wait 99999" }) + "`n"
  $in | Out-File -Encoding ascii -NoNewline "$o\input.txt"
  if ($Aspect) { $env:DOLN_ASPECT = $Aspect }
  $env:AURORA_SHOT_REQ = "$o\shot.req"; if ($Aspect -like "wide*") { $env:DOLN_WINDOW = "1600x900" }
  $p = Start-Process $Exe -ArgumentList "`"$iso`"" -WorkingDirectory (Split-Path $Exe) -PassThru -RedirectStandardOutput "$o\stdout.txt" -RedirectStandardError "$o\stderr.txt"
  for ($t = 0; $t -lt 600 -and -not $p.HasExited -and -not (Select-String -Quiet "frame 1 presented" "$o\stderr.txt" -ErrorAction SilentlyContinue); $t++) { Start-Sleep 1 } # shader preparation (DOLN_WAIT_SHADERS) holds the first image back
  $limit = (Get-Date).AddSeconds(60 + $todo.Count * ($Secs + 4)); $n = @{}; $zone = $null
  while (-not $p.HasExited -and (Get-Date) -lt $limit) {
    Start-Sleep $Every
    $log = Get-Content "$o\stderr.txt" -ErrorAction SilentlyContinue
    $m = $log | Select-String "warp overlay $Sel -> (\d+)" | Select-Object -Last 1
    if ($m) { $zone = $m.Matches[0].Groups[1].Value }
    $last = $log | Select-String "sweep return|warp overlay $Sel" | Select-Object -Last 1
    if ($zone -and $last -and $last.Line -match "warp overlay" -and -not $p.HasExited) {
      $n[$zone]++; $p.Refresh()
      $ppm = "$Out\{0}_{1}.ppm" -f $zone, $n[$zone]
      [IO.File]::WriteAllText("$o\shot.tmp", $ppm); Move-Item -Force "$o\shot.tmp" "$o\shot.req"
      for ($t = 0; $t -lt 40 -and -not (Test-Path $ppm); $t++) { Start-Sleep -Milliseconds 200 }
    }
    if ($zone -eq "$($todo[-1])" -and $n[$zone] -ge 2) { break }
  }
  $p.Refresh(); $frozen = -not $p.HasExited -and -not $p.Responding
  $crashed = $p.HasExited
  Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
  $log = Get-Content "$o\stderr.txt"
  # perf per zone: lines after its warp line
  $cur = $null; $perf = @{}
  foreach ($l in $log) {
    if ($l -match "warp overlay $Sel -> (\d+)") { $cur = $Matches[1]; $perf[$cur] = @() }
    elseif ($l -match "sweep return") { $cur = $null }
    elseif ($cur -and $l -match "^perf: (\d+) img/s") { $perf[$cur] += [int]$Matches[1] }
  }
  foreach ($z in $perf.Keys) { if ($perf[$z].Count) { $st = $perf[$z] | Measure-Object -Minimum -Average
    Add-Content "$Out\summary.txt" ("zone {0}: img/s min {1} mean {2}" -f $z, $st.Minimum, [math]::Round($st.Average)) } }
  $err = ($log | Select-String "not a function|abort|exception|fatal|hardware register" | Select-Object -First 3 | ForEach-Object { $_.Line }) -join " / "
  if (-not $zone) { Add-Content "$Out\summary.txt" "run $run never reached a zone ($($todo[0])): $err"; $todo.RemoveAt(0); if ($run -gt 400) { break }; continue }
  $i = $todo.IndexOf([int]$zone)
  if ($crashed -or $frozen -or ((Get-Date) -ge $limit -and $i -lt $todo.Count - 1)) {
    Add-Content "$Out\summary.txt" "zone ${zone}: CRASH crashed=$crashed frozen=$frozen $err"
  }
  if ($i -lt 0) { break }
  $todo.RemoveRange(0, $i + 1)
}
python -c "import glob,os,sys; from PIL import Image; [ (Image.open(f).save(f[:-4]+'.png'), os.remove(f)) for f in glob.glob(sys.argv[1]+'/*.ppm') ]" $Out
"done: $Out\summary.txt"
