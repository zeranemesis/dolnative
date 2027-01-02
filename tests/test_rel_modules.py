"""Two modules under one id (Capcom vs. SNK 2: game.rel and an older build of it, snk2.rel): a third links to the one where
what it calls starts a function."""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
import recomp  # noqa: E402


def module(*words):
    return {"sections": [(0, 0, 0), (0, 4 * len(words), 1)]}, struct.pack(f">{len(words)}I", *words)


LI, BLR = 0x38600001, 0x4E800020
new, old = module(LI, BLR, LI, LI, BLR, LI, BLR), module(LI, LI, LI, BLR, LI, LI, BLR)
menu = {"name": "menu", "relocs": [(1, 0, recomp.R_REL24, 1, 1, 8), (1, 4, recomp.R_REL24, 1, 1, 20), (1, 8, recomp.R_REL24, 0, 0, 0x80003100)]}
assert recomp.exporter(menu, 1, [old, new]) is new and recomp.exporter(menu, 1, [new, old]) is new
assert recomp.exporter(menu, 1, [old]) is old and recomp.exporter(menu, 1, []) is None
assert recomp.exporter(menu, 1, [new, new]) is None  # nothing tells them apart: left as the REL has it


def build(*calls):  # of one module, each calling the program at these places
    rel = {"id": 1, "conf": {"auto": True}, "sections": [(0, 0, 0), (0x4C, 16, 1)], "relocs": [(1, 4 * i, recomp.R_REL24, 0, 0, a) for i, a in enumerate(calls)]}
    return rel, bytes(0x4C)


here, american = build(0x80003100, 0x80003200), build(0x803B6C30, 0x803B6C40)
starts = {0x80003100, 0x80003200}
assert recomp.of_this_program([american, here], starts) == [here]
assert recomp.of_this_program([american], starts) == [american]  # alone: kept
assert recomp.of_this_program([here, build(0x80003100)], starts) == [here, build(0x80003100)]  # both could be it

branch = {"id": 1, "sections": [(0, 0, 0), (4, 16, 1)], "relocs": [(1, 8, 11, 1, 1, 0), (1, 0, recomp.R_REL24, 1, 1, 8)]}
code = recomp.settle_branches(branch, struct.pack(">5I", 0, LI, LI, 0x41820000, BLR))
assert code == struct.pack(">5I", 0, LI, LI, 0x4182FFF8, BLR) and len(branch["relocs"]) == 1  # beq 8 bytes back

# an interpreter in a REL: its handlers are known by a table of records (pointer, number), two of them in the middle of code
BASE, BCTR = recomp.REL_VBASE, 0x4E800420
img = recomp.Image()
img.add(BASE, struct.pack(">6I", LI, BCTR, LI, LI, LI, BLR))
data_relocs = {0x1000: recomp.Reloc(recomp.R_ADDR32, 1, 1, 8, BASE + 8), 0x1008: recomp.Reloc(recomp.R_ADDR32, 1, 1, 12, BASE + 12),
               0x2000: recomp.Reloc(recomp.R_ADDR32, 1, 1, 16, BASE + 16), 0x2004: recomp.Reloc(recomp.R_ADDR32, 1, 1, 16, BASE + 16)}
funcs = [recomp.Func(BASE, 24, "all", "all")]
recomp.Recompiler(img, funcs, [], pointers=recomp.code_pointers(data_relocs))
assert [f.addr - BASE for f in funcs] == [0, 8, 12]  # not the two in a row: a switch's

# and once its loop is known (handlers jumping back into it), its tables of pointers in a row too, in that module only
LOOP = [LI, 0x4E800021, LI, LI, BLR, 0, 0, 0]
JUMPS = [0x48000000 | (8 - 0x20 - 4 * i) & 0x03FFFFFC for i in range(8)]
for module, found in (1, [0, 8, 0x20, 0x44]), (0, [0, 8, 0x20]):
    img = recomp.Image()
    img.add(BASE, struct.pack(">19I", *LOOP, *JUMPS, LI, LI, BLR))
    funcs = [recomp.Func(BASE, 20, "loop", "loop"), recomp.Func(BASE + 0x20, 44, "handlers", "handlers")]
    for f in funcs:
        f.module = module
    recomp.Recompiler(img, funcs, [], pointers={0x400: BASE + 0x44, 0x401: BASE + 0x44})
    assert [f.addr - BASE for f in funcs] == found, found
print("modules under one id: ok")
