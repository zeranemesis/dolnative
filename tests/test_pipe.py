"""tools/recomp.py pipe_commands: whole CP / XF writes to the GX pipe become calls, cut ones stay stores."""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import recomp  # noqa: E402


def addi(d, a, v): return (14 << 26) | (d << 21) | (a << 16) | (v & 0xFFFF)
def lis(d, v): return (15 << 26) | (d << 21) | (v & 0xFFFF)
def st(op, s, a, off): return (op << 26) | (s << 21) | (a << 16) | (off & 0xFFFF)
def stb(s, a, off): return st(38, s, a, off)
def sth(s, a, off): return st(44, s, a, off)
def stw(s, a, off): return st(36, s, a, off)
def lwz(d, a, off): return st(32, d, a, off)
BLR = 0x4E800020
P = -0x8000  # 0xCC008000 from lis 0xCC01


def run(words):
    img = recomp.Image()
    img.add(0x80001000, b"".join(struct.pack(">I", w) for w in words))
    fn = recomp.Func(0x80001000, len(words) * 4, "f", "f")
    rc = recomp.Recompiler(img, [fn], [])
    body = rc.function(fn)
    assert not fn.errors, fn.errors
    return body


# J3DShape::draw (MKDD): CP 0x30, CP 0x40, XF 0x1018 with two values, interleaved with loads
body = run([addi(10, 0, 8), lis(9, 0xCC01), stb(10, 9, P), addi(0, 0, 0x30), lwz(3, 31, 64), addi(8, 0, 0x40),
            stb(0, 9, P), addi(7, 0, 0x10), lwz(11, 31, 68), addi(6, 0, 1), stw(3, 9, P), addi(5, 0, 0x1018),
            lwz(4, 31, 64), stb(10, 9, P), lwz(0, 31, 68), stb(8, 9, P), stw(11, 9, P), stb(7, 9, P), sth(6, 9, P),
            sth(5, 9, P), stw(4, 9, P), stw(0, 9, P), BLR])
assert "gx_pipe_cp(0x30u, c->r[3]);" in body, body
assert "gx_pipe_cp(0x40u, c->r[11]);" in body, body
assert "gx_pipe_xf(0x1018u, c->r[4]);" in body and "gx_pipe_xf(0x1019u, c->r[0]);" in body, body
assert "st8(" not in body.split("/*80001008*/")[1].split("\n")[0], body

# an XF write cut before its last value (a call) keeps every store
body = run([addi(10, 0, 0x10), lis(9, 0xCC01), addi(6, 0, 1), addi(5, 0, 0x1018), stb(10, 9, P), sth(6, 9, P),
            sth(5, 9, P), stw(4, 9, P), (18 << 26) | 4 | 1, stw(0, 9, P), BLR])
assert "gx_pipe" not in body and body.count("st16(") == 2, body
# J3DShape::simpleDraw (MKDD): the normal array (CP 0xA1) after a conditional branch, constants set before it
body = run([addi(12, 0, 8), lis(11, 0xCC01), (16 << 26) | (12 << 21) | (2 << 16) | 20, stb(12, 11, P),
            addi(0, 0, 0xA1), stb(0, 11, P), stw(4, 11, P), BLR])
assert "gx_pipe_cp(0xA1u, c->r[4]);" in body, body
# CALL_DL (MP6): address and size, the address register reused before the size is written
body = run([addi(10, 0, 0x40), lis(9, 0xCC01), stb(10, 9, P), stw(3, 9, P), addi(3, 0, 0), stw(4, 9, P), BLR])
assert "gx_pipe_dl_addr = c->r[3];" in body and "gx_pipe_call_dl(gx_pipe_dl_addr, c->r[4]);" in body, body
print("pipe: ok")
