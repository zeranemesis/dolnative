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
python -B "$root\tests\test_xdelta.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_mods.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_langues.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_programs.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_cvm.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_zone_flaws.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_ea_sounds.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_benchmark.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_audit_native.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_texture_symbols.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_shader_seeds.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_camelot.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_zone_audit.py"
if ($LASTEXITCODE) { exit 1 }
python "$root\tests\test_pipe.py"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 /fp:precise -Wno-unused-label -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "$out\semantics.c" "$root\runtime\runtime.c" "/Fe$out\semantics.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
$cpu = python -B -c "import sys; sys.path.insert(0, sys.argv[1]); import dolnative; print(dolnative.host_cpu_profile())" "$root\tools"
if ($LASTEXITCODE) { exit 1 }
$profiles = @("sse2")
if ($cpu -in "avx2", "avx512") { $profiles += "avx2" }
if ($cpu -eq "avx512") { $profiles += "avx512" }
foreach ($profile in $profiles) {
    $flags = @()
    if ($profile -eq "avx2") { $flags = @("-mavx2", "-mfma") }
    if ($profile -eq "avx512") { $flags = @("-mavx2", "-mfma", "-mavx512f", "-mavx512bw", "-mavx512dq", "-mavx512vl", "-mavx512cd") }
    clang-cl /nologo /O2 /fp:precise /clang:-ffp-contract=off @flags "/I$root\runtime" "$root\tests\test_xfb.c" "/Fe$out\xfb.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\xfb.exe"
    if ($LASTEXITCODE) { exit 1 }
}
clang-cl /nologo /O2 "/I$root\runtime" "$root\tests\test_thread_context.c" "/Fe$out\thread_context.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\thread_context.exe"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 "/I$root\runtime" "$root\tests\test_texture_flush.c" "/Fe$out\flush.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\flush.exe"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /std:c++20 /EHsc /O2 /utf-8 -D_CRT_SECURE_NO_WARNINGS "$root\tests\test_card.cpp" "/Fe$out\card.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\card.exe"
if ($LASTEXITCODE) { exit 1 }
& "$out\semantics.exe"
exit $LASTEXITCODE
