#!/bin/sh
# run_tests.ps1 for Linux: the tools' tests, then the engine's snippets compiled with clang and run.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$root/build/tests}
export DOLN_LANG=fr PYTHONDONTWRITEBYTECODE=1 # the messages the tests expect
mkdir -p "$out"
python3 "$root/tests/test_semantics.py" "$out"
for t in cpu_profile xdelta mods langues programs cvm zone_flaws ea_sounds benchmark audit_native texture_symbols shader_seeds camelot zone_audit pipe; do
    python3 "$root/tests/test_$t.py"
done
clang=$(python3 -c "import sys; sys.path.insert(0, sys.argv[1]); import system; print(system.clang()[0])" "$root/tools")
c="$clang -O2 -w -fms-extensions -fno-strict-aliasing -ffp-contract=off -include $root/runtime/linux/crt.h -I$root/runtime -I$root/runtime/linux"
windows="$root/runtime/linux/windows.c -lm -lpthread -ldl"
run() { # NAME SOURCES AND FLAGS...
    name=$1; shift
    $c "$@" $windows -o "$out/$name"
    "$out/$name"
}
case $(python3 -c "import sys; sys.path.insert(0, sys.argv[1]); import dolnative; print(dolnative.host_cpu_profile())" "$root/tools") in
    avx512) profiles="sse2 avx2 avx512" ;;
    avx2) profiles="sse2 avx2" ;;
    *) profiles=sse2 ;;
esac
for p in $profiles; do
    case $p in
        sse2) flags= ;;
        avx2) flags="-mavx2 -mfma" ;;
        avx512) flags="-mavx2 -mfma -mavx512f -mavx512bw -mavx512dq -mavx512vl -mavx512cd" ;;
    esac
    run "xfb-$p" $flags "$root/tests/test_xfb.c"
done
run thread_context "$root/tests/test_thread_context.c"
run rel_stale "$root/tests/test_rel_stale.c"
run flush "$root/tests/test_texture_flush.c"
cpp="${clang%clang*}clang++${clang##*clang} -std=c++20 -O2 -w -include $root/runtime/linux/crt.h -I$root/runtime/linux"
if [ -f "$root/extern/aurora/lib/gfx/copy_history.hpp" ]; then # the patch is applied by the first build
    $cpp "$root/tests/test_copy_history.cpp" -o "$out/copy_history" && "$out/copy_history"
fi
$c -c "$root/runtime/linux/windows.c" -o "$out/windows.o"
$cpp "$root/tests/test_card.cpp" "$out/windows.o" -lm -lpthread -ldl -o "$out/card" && "$out/card"
run semantics "$out/semantics.c" "$root/runtime/runtime.c"
