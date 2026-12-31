"""tools/recomp.py: r2 and r13 become their value only where the program shows that they never change."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import recomp  # noqa: E402


def body(name, *lines):
    return f"/* {name} */\nvoid g_{name}(PPCContext* __restrict c) {{\n" + "".join(f"    {x}\n" for x in lines) + "}"


def built(n, high, low):
    return f"c->r[{n}] = 0 + 0x{high:04X}0000u;", f"c->r[{n}] = c->r[{n}] | 0x0000{low:04X}u;"


def found(*bodies):
    return recomp.small_data_registers([w for b in bodies if (w := recomp.small_data_writes(b))])


START = body("__init_registers", *built(2, 0x8040, 0xE280), *built(13, 0x8040, 0xB960))
BOTH = {2: 0x8040E280, 13: 0x8040B960}
READ = "{ uint32_t ea = c->r[3] + (uint32_t)8; c->r[2] = ld32(ea); }"
assert found(START) == BOTH
assert found(START, body("OSLoadContext", READ)) == BOTH
assert found(START, body("ExPPC_LongJump", "c->r[2] = c->r[4];", "ppc_catch_jump(c);")) == BOTH
assert found(START, body("TRKInterruptHandler", "c->r[2] = ppc_sprs[273];", *built(2, 0x803F, 0x98D0))) == BOTH  # an exception's code
assert found(START, body("TRKEnable", *built(2, 0x803F, 0x98D0), "c->msr = c->r[0];")) == BOTH
assert found(START, START.replace("__init_registers", "again")) == BOTH
# a low half of zero has no second instruction; addi takes off
assert found(body("a", *built(2, 0x8029, 0x1480), built(13, 0x8029, 0)[0])) == {2: 0x80291480, 13: 0x80290000}
assert found(body("a", *built(2, 0x8029, 0x1480), built(13, 0x8029, 0)[0], "c->r[13] = c->r[13] + (uint32_t)-32;")) == {2: 0x80291480, 13: 0x8028FFE0}
# used as any register, or set twice to different values: left alone
assert found(START, body("other", "c->r[2] = c->r[3] + 1u;")) == {13: 0x8040B960}
assert found(START, body("other", "c->r[13] = c->r[3];")) == {2: 0x8040E280}
assert found(START, body("other", *built(2, 0x8041, 0))) == {13: 0x8040B960}
assert found(START, body("other", *built(2, 0x8041, 0), *built(13, 0x8040, 0xB960))) == {13: 0x8040B960}
assert found(body("start", *built(13, 0x8040, 0xB960))) == {13: 0x8040B960}  # SN's tools: small data on r13 alone
assert found(body("other", *built(2, 0x8040, 0xB960))) == {} == found()

use = body("use", "{ uint32_t ea = c->r[13] + (uint32_t)-29944; r_0 = ld32(ea); }")
assert "0x8040B960u + (uint32_t)-29944" in recomp.known_registers(use, BOTH, False) and "ppc_saved_register" not in recomp.known_registers(use, BOTH, False)
assert 'if (c->r[13] != 0x8040B960u) ppc_saved_register("g_use", 13, 1);' in recomp.known_registers(use, BOTH, True)
assert recomp.known_registers(START, BOTH, True) == START

# an access through a register put a little before the data: the whole address, which may be the memory's first
LOOP = "{ uint32_t ea = r_3 + (uint32_t)1; r_0 = ld8(ea); r_3 = ea; }"
assert "ld8o(r_3, 1)" in recomp.near(body("plain", LOOP))
for before in ("r_3 = r_3 - 1u;", "r_3 = r_4 + (uint32_t)-1;", "r_6 = r_4 - 1u;\n    r_3 = r_6;"):
    assert "ld8o" not in recomp.near(body("before", before, LOOP)), before
assert "ld8o(r_3, 1)" in recomp.near(body("far", "r_3 = r_3 - 16384u;", LOOP))  # the low half of an address
assert "ld8o(r_3, -1)" in recomp.near(body("back", "r_3 = r_3 - 1u;", LOOP.replace(")1;", ")-1;")))
print("small data: ok")
