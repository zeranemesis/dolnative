"""A compiler that crashes is run once more, one that finds an error is not; the files of a link that was cut are not used."""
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
    for i, (failures, says, passes, runs) in enumerate([(0, "", True, 1), (1, CRASH, True, 2), (9, CRASH, False, 2),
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
print("retry: ok")
