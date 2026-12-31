"""tools/recomp.py is_spin: a loop that only reads waits for an interrupt; a branch back to a shared end is no loop."""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import recomp  # noqa: E402


def li(d, v): return 14 << 26 | d << 21 | v & 0xFFFF
def load(op, d, a, off=0): return op << 26 | d << 21 | a << 16 | off & 0xFFFF
def cmpwi(a, v): return 11 << 26 | a << 16 | v & 0xFFFF
def cmpw(a, b): return 31 << 26 | a << 16 | b << 11
def b(words): return 18 << 26 | 4 * words & 0x3FFFFFC
def beq(words): return 0x41820000 | 4 * words & 0xFFFC
def bne(words): return 0x40820000 | 4 * words & 0xFFFC


LBZ, LWZ, LBZU, ADDI, BLR = 34, 32, 35, 14, 0x4E800020


def waits(words):
    img = recomp.Image()
    img.add(0x80001000, b"".join(struct.pack(">I", w) for w in words))
    fn = recomp.Func(0x80001000, len(words) * 4, "f", "f")
    body = recomp.Recompiler(img, [fn], []).function(fn)
    assert not fn.errors, fn.errors
    return body.count("ppc_spin(c)")


# a word that an interrupt changes, alone, then with a way over the middle of the loop
assert waits([load(LWZ, 0, 13, 8), cmpwi(0, 0), beq(-2), BLR]) == 1
assert waits([load(LWZ, 0, 13, 8), cmpwi(0, 3), beq(3), cmpwi(0, 0), beq(-4), BLR]) == 1
assert waits([load(LWZ, 0, 13, 8), cmpwi(0, 3), beq(3), b(4), li(9, 1), load(LBZ, 0, 13, 9), cmpwi(0, 0), beq(-7), BLR]) == 1

# Call of Duty 2: Big Red One's string comparison: "return 0" comes before the loop, whose exit branches back to it
compare = [load(LWZ, 3, 3), load(LWZ, 4, 4), cmpwi(3, 0), bne(3), li(3, 0), b(11),
           load(LBZ, 9, 3), cmpwi(9, 0), beq(7), load(LBZ, 0, 4), cmpw(9, 0), bne(-7),
           load(LBZU, 9, 3, 1), load(ADDI, 4, 4, 1), b(-7), li(3, 1), BLR]
assert waits(compare) == 0, waits(compare)
# the same with a "blr" there
assert waits([li(3, 0), BLR, load(LBZ, 9, 3), load(LBZ, 0, 4), cmpw(9, 0), bne(-5), li(3, 1), BLR]) == 0
print("waits: ok")
