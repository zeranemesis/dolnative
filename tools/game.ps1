# Translate, build and run a game in one go.
#   .\tools\game.ps1 -Iso game.iso -Symbols <decomp>\config\<id>\symbols.txt -Work <dir> [-Config <decomp>\config\<id>\config.yml] [-NoRun]
# -Config also translates the game's RELs.
param([Parameter(Mandatory)][string]$Iso, [Parameter(Mandatory)][string]$Symbols,
      [Parameter(Mandatory)][string]$Work, [string]$Config, [switch]$NoRun)
$ErrorActionPreference = "Continue" # cmake writes progress to stderr: rely on exit codes
$root = Split-Path $PSScriptRoot
New-Item -ItemType Directory -Force $Work | Out-Null
if (-not (Test-Path "$Work\disc\sys\main.dol")) {
    New-Item -ItemType Directory -Force "$Work\disc\sys" | Out-Null
    python "$root\tools\disc.py" extract-dol $Iso "$Work\disc\sys\main.dol"
    if ($LASTEXITCODE) { exit 1 }
}
python "$root\tools\symbols_to_map.py" $Symbols "$Work\main.map"
if ($LASTEXITCODE) { exit 1 }
$rels = @()
if ($Config) { $rels = @("--iso", $Iso, "--config", $Config) }
python "$root\tools\recomp.py" "$Work\disc\sys\main.dol" "$Work\main.map" "$Work\out" --symbols $Symbols --natives "$root\runtime" @rels
if ($LASTEXITCODE) { exit 1 }
& "$root\tools\build.ps1" "$Work\out"
if ($LASTEXITCODE) { exit 1 }
if (-not $NoRun) { & "$root\build\dolnative.exe" $Iso; exit $LASTEXITCODE }
