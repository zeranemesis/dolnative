# Build the generated code of one game into game.dll: .\tools\build.ps1 <recomp.py output dir> [build dir]
param([Parameter(Mandatory)][string]$GenDir, [string]$BuildDir = "build")
$ErrorActionPreference = "Continue" # cmake writes progress to stderr: rely on exit codes
$root = Split-Path $PSScriptRoot
. "$PSScriptRoot\env.ps1"
cmake -S $root -B "$root\$BuildDir" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl "-DGEN_DIR=$GenDir"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build "$root\$BuildDir"
exit $LASTEXITCODE
