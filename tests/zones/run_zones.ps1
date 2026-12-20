# Non-regression pass over every zone the engine can reach directly, for every installed game:
# Mario Party 4-7 boards and minigames, Mario Kart courses, Twilight Princess and Wind Waker rooms, Sunshine levels,
# Melee stages; the games without a zone jump are booted and pushed through their menus.
# Each game runs in its own PowerShell (the sweeps leave variables behind). Pictures and logs under $Out\<game>,
# one verdict line per game in $Out\report.txt, black pictures listed. Run after every runtime, Aurora or recomp change.
# Never two at once: the games share the graphics cache. TP and TWW start from saves in $L\test-cards.
param([string]$Out = "$env:TEMP\zones", [string[]]$Only = @(), [string]$Aspect = "wide-hud")
$Z = $PSScriptRoot; $L = "$env:LOCALAPPDATA\dolnative"; $G = "$L\games"; $D = "$L\discs"
New-Item -ItemType Directory -Force $Out | Out-Null
function Exe($prefix) { (Get-ChildItem $G -Directory -Filter "$prefix-*" | Where-Object { Test-Path "$($_.FullName)\dolnative.exe" } | Select-Object -First 1).FullName + "\dolnative.exe" }
function Disc($like) { (Get-ChildItem $D -Filter $like | Where-Object Extension -eq ".iso" | Select-Object -First 1).FullName }
function Report([string]$line) { # another program may be reading it
  for ($t = 0; $t -lt 50; $t++) { try { Add-Content "$Out\report.txt" $line -ErrorAction Stop; return } catch { Start-Sleep -Milliseconds 200 } } }
function Child([string]$script, [string[]]$a) { & powershell -NoProfile -File "$Z\$script" @a 2>&1 | Select-Object -Last 3 }

$push = "wait 500;start 10;" + ("wait 120;a 6;" * 50) + "wait 99999"
# Left out, developers' test modules the game never loads: MP6 5, 112, 121 (jbtestdll, empty, prolog 0: jumps to 0 on the
# console too), MP7 117 (safdll "Motion Check", maths printed to the log, nothing drawn).
$party3 = "wait 1000;a 10;wait 250;a 10;wait 250;a 10;wait 99999"
$tpSc = "wait 1500;" + ("a 10;wait 300;" * 4) + "start 10;wait 120;a 10;wait 300;start 10;wait 120;a 10;wait 300;a 10;wait 300;" + ("a 10;wait 300;" * 400) + "wait 99999"
$twwSc = "wait 600;start 10;wait 200;a 6;wait 200;a 6;wait 120;a 6;wait 900;start 6;wait 400;start 6;wait 300;sup 40;wait 99999"
$smsSc = "wait 960;start 10;wait 360;start 10;wait 360;" + ("a 10;wait 180;" * 8) + ("start 10;wait 180;" * 4) + "wait 99999"

$plan = [ordered]@{
  GMPE01 = { Child party_sweep.ps1 @("-Exe", (Exe GMPE01), "-Iso", (Disc "Mario Party 4*"), "-Out", "$Out\GMPE01", "-Ids", ((9..69) + (89..95) -join ","), "-Sel", "86", "-Secs", "14", "-Every", "6", "-Aspect", $Aspect, "-Script", "wait 300;start 10;wait 300;start 10;wait 300;a 10;wait 300;a 10;wait 99999") }
  GP5P01 = { Child party_sweep.ps1 @("-Exe", (Exe GP5P01), "-Iso", (Disc "Mario Party 5*"), "-Out", "$Out\GP5P01", "-Ids", ((15..90) + 6, 96, 97, 115, 118, 119 -join ","), "-Secs", "14", "-Every", "6", "-Aspect", $Aspect) }
  GP6P01 = { Child party_sweep.ps1 @("-Exe", (Exe GP6P01), "-Iso", (Disc "Mario Party 6*"), "-Out", "$Out\GP6P01", "-Ids", (((2..117) + (119..130) | Where-Object { $_ -notin 5, 112, 121 }) -join ","), "-Sel", "118", "-Secs", "12", "-Every", "5", "-Aspect", $Aspect, "-Script", $party3) }
  GP7P01 = { Child party_sweep.ps1 @("-Exe", (Exe GP7P01), "-Iso", (Disc "Mario-Party-7*"), "-Out", "$Out\GP7P01", "-Ids", ((@(4) + (6..116) + (119..128)) -join ","), "-Sel", "118", "-Secs", "12", "-Every", "5", "-Aspect", $Aspect, "-Script", $party3) }
  # 55, 57 (arenas) and 68 (award stage) left out: the warp loads them into a GP race, which has no data for them
  GM4P01 = { foreach ($c in ((33..38) + (40..45) + 47 + (49..54) + 56 + 58 + 59 + 69)) {
      "course $c " + (Child game_shots.ps1 @("-Exe", (Exe GM4P01), "-Iso", (Disc "Mario Kart*"), "-Out", "$Out\GM4P01\$c", "-Secs", "85", "-Every", "20", "-Script", $push, "-Aspect", $Aspect, "-Env", "DOLN_MKDD_COURSE=$c") | Select-Object -Last 1) } }
  GZ2P01 = { Child zelda_sweep.ps1 @("-Exe", (Exe GZ2P01), "-Iso", (Disc "*Twilight Princess (Europe)*"), "-Card", "$L\test-cards\tp.raw", "-Script", $tpSc, "-StageList", ((Get-Content "$Z\tp_stages.txt") -join "|"), "-Out", "$Out\GZ2P01", "-Aspect", $Aspect) }
  GZLP01 = { Child zelda_sweep.ps1 @("-Exe", (Exe GZLP01), "-Iso", (Disc "*Wind Waker*"), "-Card", "$L\test-cards\tww.raw", "-Script", $twwSc, "-StageList", ((Get-Content "$Z\tww_stages.txt") -join "|"), "-Out", "$Out\GZLP01", "-Aspect", $Aspect) }
  GMSP01 = { $st = @(); foreach ($a in 0..9) { $st += "$a,0", "$a,1" }; foreach ($a in 10..61) { $st += "$a,0" }
    foreach ($s in $st) { "level $s " + (Child game_shots.ps1 @("-Exe", (Exe GMSP01), "-Iso", (Disc "Super-Mario-Sunshine*"), "-Out", "$Out\GMSP01\$($s -replace ',', '_')", "-Secs", "60", "-Every", "20", "-Script", $smsSc, "-Aspect", $Aspect, "-Env", "DOLN_SMS_STAGE=$s") | Select-Object -Last 1) } }
  GALE01 = { Child melee_sweep.ps1 @("-Exe", (Exe GALE01), "-Iso", (Disc "Super Smash Bros. Melee (USA)*"), "-Out", "$Out\GALE01", "-Aspect", $Aspect,
      "-Stages", "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,22,23,24,25,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,63,66,73,82,83,84,85,215,227,248") }
}
# no zone jump yet: boot and push through the menus
$boot = [ordered]@{ G2MP01 = "Metroid-Prime-2*"; G8MP01 = "Paper Mario*"; G8SJAF = "Battle Stadium*"; GALP01 = "Super-Smash-Bros.-Melee-Europe*"
  GCDP08 = "Resident Evil*"; GCNP7D = "Crash Nitro*"; GD7PB2 = "Dragon-Ball-Z-Budokai-Europe*"; GLMP01 = "Luigis*"; GM8P01 = "Metroid-Prime-Europe*"
  GOMP01 = "Mario Power Tennis*"; GVJP08 = "Viewtiful*"; GXSP8P = "Sonic*"; GZ2E01 = "The Twilight Princess - Hero*"; GZ3PB2 = "Dragon-Ball-Z-Budokai-2*" }
foreach ($k in $boot.Keys) { $like = $boot[$k]; $id = $k
  $plan[$k] = [scriptblock]::Create("Child game_shots.ps1 @('-Exe', (Exe $id), '-Iso', (Disc '$like'), '-Out', '$Out\$id', '-Secs', '120', '-Every', '15', '-Script', `$push, '-Aspect', `$Aspect)") }

foreach ($k in $plan.Keys) {
  if ($Only.Count -and $Only -notcontains $k) { continue }
  $t = Get-Date; "== $k $(Get-Date -f HH:mm)"
  $lines = & $plan[$k]; $lines
  $bad = @(Get-ChildItem "$Out\$k" -Recurse -Filter summary.txt -ErrorAction SilentlyContinue | Get-Content | Where-Object { $_ -match "CRASH|BLACK|never" })
  $crash = @($lines | Where-Object { $_ -match "exited early: True|abort|fatal|panic" })
  $black = python -B -c "import glob,sys; from PIL import Image, ImageStat; print(' '.join(f[len(sys.argv[1])+1:] for f in sorted(glob.glob(sys.argv[1]+'/**/*.png', recursive=True)) if 'sheet' not in f and ImageStat.Stat(Image.open(f).convert('L')).mean[0] < 2))" "$Out\$k"
  $n = @(Get-ChildItem "$Out\$k" -Recurse -Filter *.png -ErrorAction SilentlyContinue).Count
  Report ("{0} {1} min, {2} pictures, {3} failed zones, {4} early exits; black: {5}" -f $k, [int]((Get-Date) - $t).TotalMinutes, $n, $bad.Count, $crash.Count, $(if ($black) { $black } else { "none" }))
  $bad | ForEach-Object { Report "   $_" }
}
"ZONES DONE: $Out\report.txt"
