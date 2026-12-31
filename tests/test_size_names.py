"""The functions of a game nobody worked on, named from the shipped lists alone: each list is found again without itself."""
import lzma
import glob
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import os_names  # noqa: E402
import port_symbols  # noqa: E402
import shift_names  # noqa: E402
import size_names  # noqa: E402

size_names._selftest()
shift_names._selftest()
os_names._selftest()  # and what tells apart those of one size
# what a game cannot start without (OSInit, different in each version, is found by its calls: os_names.py)
BOOT = ("VIInit", "DVDInit", "PADInit", "GXInit", "GXCopyDisp", "OSCreateThread", "VIWaitForRetrace")
for key in ("GBGP7D", "GRSPAF", "GSOP8P"):
    truth = size_names.read_list(lzma.open(glob.glob(os.path.join(ROOT, "tools", "names", key + "-*.txt.xz"))[0], "rt", encoding="utf-8").read())
    blank = [(a, s, f"fn_{a:08X}") for a, s, _ in truth]
    others = [(g, size_names.read_list(t)) for g, t in size_names.shipped(os.path.join(ROOT, "tools", "names"), [key[:4]])]
    got = size_names.name(blank, others)
    named = {i for i, (_, _, n) in enumerate(truth) if not port_symbols.UNNAMED.match(n)}
    good = sum(truth[i][2] == got.get(i) for i in named)
    wrong = [(got[i], truth[i][2]) for i in named if i in got and got[i] != truth[i][2]]
    lost = [n for n in BOOT if any(t[2] == n and got.get(i) != n for i, t in enumerate(truth))]
    assert good > 0.85 * len(named) and len(wrong) < 0.02 * len(named) and not lost, (key, good, len(named), wrong[:9], lost)
    print(f"{key}: {good} of {len(named)} names found again, {len(wrong)} others")
