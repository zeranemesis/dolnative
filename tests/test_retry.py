"""A compiler that crashes is run again, twice at most, one that finds an error is not; the files of a link that was cut are not used."""
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import dolnative  # noqa: E402
import engine  # noqa: E402

TOOL = """import os, sys
n = os.path.getsize(sys.argv[1]) if os.path.exists(sys.argv[1]) else 0
open(sys.argv[1], "a").write("x")
if n < int(sys.argv[2]):
    print(sys.argv[3])
    sys.exit(1)
"""
CRASH = "PLEASE submit a bug report to https://github.com/llvm/llvm-project/issues/"
with tempfile.TemporaryDirectory() as d:
    tool = os.path.join(d, "tool.py")
    with open(tool, "w") as f:
        f.write(TOOL)
    for i, (failures, says, passes, runs) in enumerate([(0, "", True, 1), (1, CRASH, True, 2), (2, CRASH, True, 3), (9, CRASH, False, 3),
                                                        (1, "error: use of undeclared identifier", False, 1)]):
        kept = os.path.join(d, "kept")
        os.makedirs(kept, exist_ok=True)
        count, log = os.path.join(d, f"count{i}"), os.path.join(d, "log.txt")  # one log: an older crash in it does not count
        assert (engine.run_tool([sys.executable, tool, count, str(failures), says])[0] == 0) == passes
        assert os.path.getsize(count) == runs, (i, os.path.getsize(count))
        os.remove(count)
        engine.run_tool([sys.executable, tool, count, str(failures), says], kept)
        assert os.path.isdir(kept) == (runs == 1), i
        os.makedirs(kept, exist_ok=True)
        os.remove(count)
        try:
            dolnative.step("build", [sys.executable, tool, count, str(failures), says], log=log, crashed=engine.CRASHED, cache=kept)
            done = True
        except SystemExit:
            done = False
        assert done == passes and os.path.getsize(count) == runs and os.path.isdir(kept) == (runs == 1), i

    count = os.path.join(d, "silent")  # a tool that fails without a word crashed too
    assert engine.run_tool([sys.executable, "-c", TOOL.replace("print(sys.argv[3])", "pass"), count, "1"])[0] == 0 and os.path.getsize(count) == 2

    cache = os.path.join(d, "ltocache")

    def link(comes_to_its_end=True):
        """what a link finds in its cache, one more file each time"""
        with engine.whole_cache(cache):
            found = len(os.listdir(cache)) if os.path.isdir(cache) else 0
            os.makedirs(cache, exist_ok=True)
            open(os.path.join(cache, str(found)), "w").close()
            if not comes_to_its_end:
                sys.exit("cut")
        return found

    assert [link(), link(), link()] == [0, 1, 2]
    try:
        link(False)
    except SystemExit:
        pass
    assert [link(), link()] == [0, 1]

    # a PC that stopped at once left files with their size and nothing in them: they go, and the build is tried again, once
    built = os.path.join(d, "built")
    for name in ("sub/a.obj", "b.obj", "short.txt", "dependencies.stamp"):
        os.makedirs(os.path.dirname(os.path.join(built, name)), exist_ok=True)
        with open(os.path.join(built, name), "wb") as f:
            f.write({"sub/a.obj": bytes(5000), "short.txt": bytes(8)}.get(name, b"\x64\x86" + bytes(500)))
    tries = []

    def build(passes_at):
        tries.append(sorted(os.listdir(built)))
        if len(tries) < passes_at:
            sys.exit("undefined symbol")
        return "built"

    assert engine.mended(built, lambda: build(2)) == "built" and len(tries) == 2
    assert not os.path.exists(os.path.join(built, "sub", "a.obj")) and {"b.obj", "short.txt", "dependencies.stamp"} < set(os.listdir(built))
    tries.clear()
    try:
        engine.mended(built, lambda: build(2))
        raise AssertionError("an error of the program itself is not hidden")
    except SystemExit:
        assert len(tries) == 1
    for name in ("_deps/png-src/CMakeLists.txt", "_deps/zlib-src/zlib.h"):  # a library downloaded: all of them again
        os.makedirs(os.path.dirname(os.path.join(built, name)))
        with open(os.path.join(built, name), "wb") as f:
            f.write(bytes(900) if "png" in name else b"#define ZLIB" * 9)
    assert engine.drop_torn(built) and not os.path.exists(os.path.join(built, "_deps")) and not os.path.exists(os.path.join(built, "dependencies.stamp"))
    assert not engine.drop_torn(built)
print("retry: ok")
