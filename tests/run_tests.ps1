# Translate the semantic test snippets, compile them with clang-cl and run them.
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot
$out = "$root\build\tests"
. "$root\tools\env.ps1"
python "$root\tools\symbols_to_map.py" NUL NUL
if ($LASTEXITCODE) { exit 1 }
python "$root\tests\test_semantics.py" $out
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_cpu_profile.py"
if ($LASTEXITCODE) { exit 1 }
python "$root\tests\test_pipe.py"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 /fp:precise -Wno-unused-label -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "$out\semantics.c" "$root\runtime\runtime.c" "/Fe$out\semantics.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\semantics.exe"
exit $LASTEXITCODE
