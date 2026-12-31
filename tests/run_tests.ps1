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
python -B "$root\tests\test_rvz.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_xdelta.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_mods.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_langues.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_programs.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_retry.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_cvm.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_u8.py"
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
python -B "$root\tests\test_small_data.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_translate.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_size_names.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_rel_modules.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_saved_registers.py"
if ($LASTEXITCODE) { exit 1 }
python "$root\tests\test_waits.py"
if ($LASTEXITCODE) { exit 1 }
python "$root\tests\test_pipe.py"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_flags.py" $out
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 /fp:precise -Wno-unused-label -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "$out\flags.c" "/Fe$out\flags.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\flags.exe"
if ($LASTEXITCODE) { exit 1 }
# (as a game is compiled: its accesses without a look at the registers of the machine)
clang-cl /nologo /O2 /fp:precise -DDOLN_FAST_MEM -Wno-unused-label -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "$out\flags.c" "/Fe$out\flags_fast.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\flags_fast.exe"
if ($LASTEXITCODE) { exit 1 }
$cpu = python -B -c "import sys; sys.path.insert(0, sys.argv[1]); import dolnative; print(dolnative.host_cpu_profile())" "$root\tools"
if ($LASTEXITCODE) { exit 1 }
$profiles = @("sse2")
if ($cpu -in "avx2", "avx512") { $profiles += "avx2" }
if ($cpu -eq "avx512") { $profiles += "avx512" }
foreach ($profile in $profiles) {
    $flags = @("-DDOLN_FAST_MEM")  # one of them as a game is compiled, the others with a look at each address
    if ($profile -eq "avx2") { $flags = @("-mavx2", "-mfma") }
    if ($profile -eq "avx512") { $flags = @("-mavx2", "-mfma", "-mavx512f", "-mavx512bw", "-mavx512dq", "-mavx512vl", "-mavx512cd") }
    clang-cl /nologo /O2 /fp:precise /clang:-ffp-contract=off @flags "/I$root\runtime" "$root\tests\test_xfb.c" "/Fe$out\xfb.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\xfb.exe"
    if ($LASTEXITCODE) { exit 1 }
    # every instruction, as a game is compiled for this processor
    clang-cl /nologo /O2 /fp:precise /clang:-ffp-contract=off @flags -Wno-unused-label -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "$out\semantics.c" "$root\runtime\runtime.c" "/Fe$out\semantics.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\semantics.exe"
    if ($LASTEXITCODE) { exit 1 }
}
clang-cl /nologo /O2 "/I$root\runtime" "$root\tests\test_thread_context.c" "/Fe$out\thread_context.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\thread_context.exe"
if ($LASTEXITCODE) { exit 1 }
python -B "$root\tests\test_stack_copy.py" $out
if ($LASTEXITCODE) { exit 1 }
$gen = "$out\stack_copy\gen"
clang-cl /nologo /O2 /fp:precise -Wno-unused-label -Wno-unused-parameter -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "/I$gen" "$root\tests\test_stack_copy.c" "$gen\code_80000000.c" "$gen\table.c" "$root\runtime\longjmp.c" "$root\runtime\natives_setjmp.c" "$root\runtime\runtime.c" "/Fe$out\stack_copy.exe" "/Fo$out\stack_copy\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\stack_copy.exe"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 /fp:precise -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "$root\tests\test_made_code.c" "$root\runtime\games\treyarch_vertex.c" "/Fe$out\made_code.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\made_code.exe"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 -D_CRT_SECURE_NO_WARNINGS "/I$root\runtime" "$root\tests\test_rel_stale.c" "/Fe$out\rel_stale.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\rel_stale.exe"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 "/I$root\runtime" "$root\tests\test_mix16.c" "/Fe$out\mix16.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\mix16.exe"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 "/I$root\runtime" "$root\tests\test_fit.c" "/Fe$out\fit.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\fit.exe"
if ($LASTEXITCODE) { exit 1 }
clang-cl /nologo /O2 "/I$root\runtime" "$root\tests\test_texture_flush.c" "/Fe$out\flush.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\flush.exe"
if ($LASTEXITCODE) { exit 1 }
if (Test-Path "$root\extern\aurora\lib\gfx\copy_history.hpp") { # the patch is applied by the first build
    clang-cl /nologo /std:c++20 /EHsc /O2 /utf-8 "$root\tests\test_copy_history.cpp" "/Fe$out\copy_history.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\copy_history.exe"
    if ($LASTEXITCODE) { exit 1 }
}
if (Test-Path "$root\extern\aurora\lib\gfx\copy_tiles.hpp") {
    clang-cl /nologo /std:c++20 /EHsc /O2 /utf-8 "$root\tests\test_copy_tiles.cpp" "/Fe$out\copy_tiles.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\copy_tiles.exe"
    if ($LASTEXITCODE) { exit 1 }
}
if (Test-Path "$root\extern\aurora\lib\gfx\copy_encode.hpp") {
    clang-cl /nologo /std:c++20 /EHsc /O2 /utf-8 -DTARGET_PC "/I$root\extern\aurora\include" "$root\tests\test_copy_encode.cpp" "/Fe$out\copy_encode.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\copy_encode.exe"
    if ($LASTEXITCODE) { exit 1 }
}
if (Test-Path "$root\extern\aurora\lib\gx\layout_key.hpp") {
    clang-cl /nologo /std:c++20 /EHsc /O2 /utf-8 -DTARGET_PC "/I$root\extern\aurora\include" "$root\tests\test_layout_key.cpp" "/Fe$out\layout_key.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\layout_key.exe"
    if ($LASTEXITCODE) { exit 1 }
}
if (Test-Path "$root\extern\aurora\lib\gx\primitive_index.hpp") {
    clang-cl /nologo /std:c++20 /EHsc /O2 /utf-8 -DTARGET_PC "/I$root\extern\aurora\include" "$root\tests\test_primitive_index.cpp" "/Fe$out\primitive_index.exe" "/Fo$out\\"
    if ($LASTEXITCODE) { exit 1 }
    & "$out\primitive_index.exe"
    if ($LASTEXITCODE) { exit 1 }
}
clang-cl /nologo /std:c++20 /EHsc /O2 /utf-8 -D_CRT_SECURE_NO_WARNINGS "$root\tests\test_card.cpp" "/Fe$out\card.exe" "/Fo$out\\"
if ($LASTEXITCODE) { exit 1 }
& "$out\card.exe"
if ($LASTEXITCODE) { exit 1 }
# The games' own card code against the launcher's: needs the SDL3 and fmt that building a game downloads
$deps = "$env:LOCALAPPDATA\dolnative\build\_deps"
if (Test-Path "$deps\sdl3_prebuilt-src") {
    $aurora = "$root\extern\aurora"
    $card = "CardRawFile", "BlockAllocationTable", "Directory", "File", "FileIO", "SRAM", "Util" | ForEach-Object { "$aurora\lib\card\$_.cpp" }
    clang-cl /nologo /std:c++20 /EHsc /O2 /MD /utf-8 -w -DFMT_HEADER_ONLY -D_CRT_SECURE_NO_WARNINGS -DTARGET_PC "/I$aurora\include" "/I$deps\sdl3_prebuilt-src\include" "/I$deps\fmt-src\include" "$root\tests\test_card_engine.cpp" @card "/Fe$out\card_engine.exe" "/Fo$out\\" "$deps\sdl3_prebuilt-src\lib\SDL3.lib"
    if ($LASTEXITCODE) { exit 1 }
    Copy-Item (Get-ChildItem "$deps\sdl3_prebuilt-src" -Recurse -Filter SDL3.dll | Select-Object -First 1).FullName $out
    & "$out\card_engine.exe"
    if ($LASTEXITCODE) { exit 1 }
}
exit 0
