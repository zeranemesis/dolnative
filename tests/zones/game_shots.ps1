# One game run with its own pictures (Aurora AURORA_SHOT_REQ) every $Every s for $Secs s, a pad script (DOLN_INPUT,
# ";" between steps), widescreen window by default. Pictures in $Out\<n>.png, log in $Out\stderr.txt.
param([string]$Exe, [string]$Iso, [string]$Out, [int]$Secs = 60, [int]$Every = 5, [string]$Script = "wait 99999",
      [string]$Aspect = "wide-hud", [string[]]$Env = @(), [switch]$Pair) # -Pair: each picture in 4:3 too, <n>-fit.png
New-Item -ItemType Directory -Force $Out | Out-Null
Remove-Item env:DOLN_MP4_SWEEP, env:DOLN_MP4_SWEEP_SECS -ErrorAction SilentlyContinue # left by a sweep in this process
Remove-Item "$Out\*.png", "$Out\*.ppm" -ErrorAction SilentlyContinue
$env:DOLN_USER_DIR = $Out; $env:DOLN_PERF = "1"; Remove-Item "$Out\frames.csv" -ErrorAction SilentlyContinue; $env:DOLN_FRAME_TIMES = "$Out\frames.csv"; $env:DOLN_INPUT = "$Out\input.txt"; $env:DOLN_ASPECT = $Aspect
$env:AURORA_SHOT_REQ = "$Out\shot.req"
if ($Aspect -like "wide*") { $env:DOLN_WINDOW = "1600x900" } else { Remove-Item env:DOLN_WINDOW -ErrorAction SilentlyContinue }
if ($Pair) { $env:DOLN_ASPECT_REQ = "$Out\aspect.req" } else { Remove-Item env:DOLN_ASPECT_REQ -ErrorAction SilentlyContinue }
function Set-Shape([string]$s) { [IO.File]::WriteAllText("$Out\aspect.tmp", $s); Move-Item -Force "$Out\aspect.tmp" "$Out\aspect.req"; Start-Sleep -Milliseconds 500 }
foreach ($e in $Env) { $k, $v = $e -split "=", 2; Set-Item "env:$k" $v }
(($Script -replace ";", "`n") + "`n") | Out-File -Encoding ascii -NoNewline "$Out\input.txt"
$p = Start-Process $Exe -ArgumentList "`"$Iso`"" -WorkingDirectory (Split-Path $Exe) -PassThru -RedirectStandardOutput "$Out\stdout.txt" -RedirectStandardError "$Out\stderr.txt"
for ($t = 0; $t -lt 600 -and -not $p.HasExited -and -not (Select-String -Quiet "frame 1 presented" "$Out\stderr.txt" -ErrorAction SilentlyContinue); $t++) { Start-Sleep 1 } # shader preparation (DOLN_WAIT_SHADERS) holds the first image back
$end = (Get-Date).AddSeconds($Secs); $n = 0
$null = $p.Handle
while (-not $p.HasExited -and (Get-Date) -lt $end) {
  Start-Sleep $Every; $n++
  $ppm = "$Out\{0:d3}.ppm" -f $n
  [IO.File]::WriteAllText("$Out\shot.tmp", $ppm); Move-Item -Force "$Out\shot.tmp" "$Out\shot.req"
  for ($t = 0; $t -lt 40 -and -not (Test-Path $ppm); $t++) { Start-Sleep -Milliseconds 200 }
  if ($Pair) {
    Set-Shape 0; $ppm = $ppm -replace "\.ppm$", "-fit.ppm"
    [IO.File]::WriteAllText("$Out\shot.tmp", $ppm); Move-Item -Force "$Out\shot.tmp" "$Out\shot.req"
    for ($t = 0; $t -lt 40 -and -not (Test-Path $ppm); $t++) { Start-Sleep -Milliseconds 200 }
    Set-Shape 1
  }
}
"cpu seconds: {0:N1}" -f $p.TotalProcessorTime.TotalSeconds
$exited = $p.HasExited
if (-not $exited) { Stop-Process -Id $p.Id -Force }
python -c "import glob,os,sys; from PIL import Image; [ (Image.open(f).save(f[:-4]+'.png'), os.remove(f)) for f in glob.glob(sys.argv[1]+'/*.ppm') ]" $Out
python -c "
import glob,sys
from PIL import Image
fs=sorted(glob.glob(sys.argv[1]+'/[0-9][0-9][0-9].png'))
if fs:
    w=400 if Image.open(fs[0]).size[0]>Image.open(fs[0]).size[1]*1.5 else 300; h=225
    cols=4; s=Image.new('RGB',(w*cols,h*((len(fs)+cols-1)//cols)))
    for i,f in enumerate(fs): s.paste(Image.open(f).resize((w,h)),(w*(i%cols),h*(i//cols)))
    s.save(sys.argv[1]+'/sheet.png')
" $Out
"exited early: $exited (code $(if($exited){"{0:X}" -f $p.ExitCode})); pictures: $n"
Get-Content "$Out\stderr.txt" | Select-String "not a function|abort|exception|fatal|panic" | Select-Object -First 3 | ForEach-Object { $_.Line }
