"""tools/saved_registers.py: which saved registers become C variables."""
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import recomp  # noqa: E402
import saved_registers  # noqa: E402
from saved_registers import in_variables, read_natives  # noqa: E402


def body(name, *middle, ret=("return;",)):
    code = ["{ uint32_t ea = c->r[1] + (uint32_t)-16; st32(ea, c->r[1]); c->r[1] = ea; }",
            "{ uint32_t ea = c->r[1] + (uint32_t)12; st32(ea, c->r[31]); }", "c->r[31] = c->r[3];", *middle,
            "{ uint32_t ea = c->r[1] + (uint32_t)12; c->r[31] = ld32(ea); }", "c->r[1] = c->r[1] + 16u;", *ret]
    return f"/* {name} */\nvoid g_{name}(PPCContext* __restrict c) {{\n" + "\n".join(f"    /*80001000*/ {l}" for l in code) + "\n}"


def small(name, *code):
    return f"/* {name} */\nvoid g_{name}(PPCContext* __restrict c) {{\n" + "\n".join(f"    /*80002000*/ {l}" for l in code) + "\n    /*80002004*/ return;\n}"


def kept(*bodies, natives=((), ())):
    return in_variables(list(bodies), natives)[1]


leaf = small("leaf", "c->r[3] = c->r[4];")
piece = small("piece", "c->r[3] = c->r[31];")  # reads its caller's register
between = small("between", "c->lr = 0x80001004u; g_piece(c);")
plain = body("plain", "c->lr = 0x80001004u; g_leaf(c);")

text, n = in_variables([plain, leaf])
assert n == 1 and "r_31 = r_3;" in text[0] and "c->r[31]" not in text[0] and "+ (uint32_t)12" not in text[0]
assert in_variables([plain, leaf], mode="console") == ([plain, leaf], 0)
checked = in_variables([plain, leaf], mode="check")[0][0]
assert checked.count("ppc_saved_register(") == 2 and "st32(c->r[1] + (uint32_t)12, was_r31);" in checked

assert kept(body("a", "c->lr = 0x80001004u; g_piece(c);"), piece) == 0
assert kept(body("a", "c->lr = 0x80001004u; g_between(c);"), between, piece) == 0  # through another function
assert kept(body("a", "c->lr = 0x80001004u; g_look(c);"), natives=({"g_look"}, ())) == 0
replaced = small("done_orig", "c->r[3] = c->r[31];")  # a native's translation: counts only when the native calls it
assert kept(body("a", "c->lr = 0x80001004u; g_done(c);"), replaced) == 1
assert kept(body("a", "c->lr = 0x80001004u; g_done(c);"), replaced, natives=((), {"g_done_orig"})) == 0
assert kept(body("a", "c->r[3] = c->r[1] + 12u;")) == 0  # its place's address taken
assert kept(body("a", "{ uint32_t ea = c->r[1] + (uint32_t)12; st32(ea, c->r[4]); }")) == 0  # its place written
# lswi names each register it fills: the variable, not the caller's r31 (Mario Power Tennis froze entering Exhibition)
lswi = recomp.Recompiler(recomp.Image(), [], []).op31(None, 0x80001000, (31 << 26) | (597 << 1), 30, 9, 8, 0, "")
lswi = in_variables([body("a", lswi)])[0][0]
assert "c->r[31]" not in lswi and "r_31 = ld32(ea + 4);" in lswi
for what in ("c->r[i] = ld32(ea);", "st32(ea, c->r[i]);"):  # lmw, stmw of a structure
    assert kept(body("a", "{ uint32_t ea = c->r[5] + (uint32_t)0; for (int i = 30; i < 32; i++, ea += 4) " + what + " }")) == 0
assert kept(body("a", "c->r[1] = c->r[1] + c->r[4];")) == 0  # alloca
assert kept(body("a", "if (cr_bit(c, 2)) return;")) == 0  # a return that does not give it back
assert kept(body("a", ret=("return;", "g_leaf(c); /* falls through */")), leaf) == 1  # never reached
# used before it is set (Melee's player displays): what the caller left there counts, all the way up
forgot = body("a", "c->r[3] = 0 + 1u;").replace("c->r[31] = c->r[3];", "cmp_s(c, 0, (int32_t)c->r[31], 0);")
assert kept(forgot) == 0
assert kept(body("up", "c->lr = 0x80001004u; g_a(c);"), forgot) == 0
some = "if (cr_bit(c, 2)) { goto L_80001010; }\n    /*80001000*/ c->r[31] = 0 + 1u;\nL_80001010:\n    /*80001010*/ c->r[3] = c->r[31];"
assert kept(body("a", some).replace("c->r[31] = c->r[3];", "c->r[0] = 0 + 0u;")) == 0  # set on one path only
assert kept(body("a", some)) == 1
throws = in_variables([plain, leaf, small("catches", "ppc_catch_slot(c->r[1]);")])[0][0]
assert "+ (uint32_t)12; st32(ea, c->r[31]);" in throws and "c->r[31] = ld32" not in throws
helper = [plain.replace("{ uint32_t ea = c->r[1] + (uint32_t)12; " + what + " }", "c->r[11] = c->r[1] + 16u;\n    /*80001000*/ c->lr = 0x80001000u; "
          "{ uint32_t ea = c->r[11] + (uint32_t)-4; " + what + " }") for what in ("st32(ea, c->r[31]);", "c->r[31] = ld32(ea);")]
both = helper[0].replace("{ uint32_t ea = c->r[1] + (uint32_t)12; c->r[31] = ld32(ea); }", helper[1].split("st32(ea, c->r[31]); }")[1].split("c->lr = 0x80001004u; g_leaf(c);\n")[1].split("\n    /*80001000*/ c->r[1]")[0].strip()[len("/*80001000*/ "):])
assert kept(both, leaf) == 1  # _savegpr_31, _restgpr_31
# a new coroutine starts at the context's ctr (runtime/longjmp.c)
switch = small("switch", "c->ctr = c->r[0];", "ppc_stack_jump(c, c->ctr, 1, entry_sp, entry_lr); return;")
switch = in_variables([switch])[0][0]
assert "ctr = r_0;" in switch and switch.index("c->ctr = ctr;") < switch.index("ppc_stack_jump(c, ctr, 1")
# what only its callers read is given back, and nothing else
second = small("second", "c->r[3] = 0 + 1u;", "c->r[11] = 0 + 2u;", "c->r[12] = 0 + 3u;")
first = small("first", "c->lr = 0x80001004u; g_second(c);", "c->r[3] = c->r[3] + c->r[11];")
first, second = in_variables([first, second])[0]
assert "c->r[11] = r_11;" in second and "c->r[12] = " not in second and "r_11 = c->r[11];" in first.split("g_second(c);")[1]
# a native reached by its address: its arguments are given, whatever they are for
pointed = in_variables([small("pointed", "c->r[5] = 0 + 1u;", "c->r[11] = 0 + 2u;", "ppc_call_indirect(c, c->ctr);")])[0][0]
assert "c->r[5] = r_5;" in pointed.split("ppc_call_indirect")[0] and "c->r[11] = " not in pointed
# a function that gives cr3 back as it found it needs its caller's: it does not set it
keeps = small("keeps", "c->r[12] = c->cr;", "cmp_u(c, 3, c->r[3], 0x1u);", "c->cr = (c->cr & 0xFFF0FFFFu) | (c->r[12] & 0x000F0000u);")
calls = small("calls", "cmp_u(c, 3, c->r[4], 0x2u);", "c->lr = 0x80001004u; g_keeps(c);", "c->r[3] = cr_bit(c, 12);")
calls = in_variables([calls, keeps])[0][0]
assert "cr_set(c, 3, cr_3);" in calls.split("g_keeps(c);")[0].split("cmp_uv")[1] and "cr_3 = c->cr >> 16" in calls.split("g_keeps(c);")[1]
print("saved registers: ok")

# a native that reads its argument through a macro of its file (GXInitLightSpot's r3 in LIGHT_CALL: the call left it unset, and the
# light was written anywhere: Mario Party 5 in the dark), or of a header, or in a way nobody finds: its translation tells
with tempfile.TemporaryDirectory() as folder:
    with open(os.path.join(folder, "a.c"), "w") as f:
        f.write("#define INNER(x) use(c->r[3], x)\n#define OUTER(x) do { \\\n    INNER(x); \\\n} while (0)\n"
                "PPC_NATIVE(light) { OUTER((float)c->f[1].d); }\nPPC_NATIVE(other) { SHARED; }\nPPC_NATIVE(plain) { use(c->r[4]); }\n")
    with open(os.path.join(folder, "a.h"), "w") as f:
        f.write("#define SHARED use(c->r[5])\n")
    natives = read_natives(folder)
P = saved_registers.PLACE
assert natives[2] == {"g_light": P["r", 3] | P["f", 1], "g_other": P["r", 5], "g_plain": P["r", 4]}, natives[2]
sets = small("sets", "c->r[3] = 0 + 1u;", "c->r[6] = 0 + 2u;", "c->lr = 0x80002004u; g_plain(c);", "c->r[3] = 0 + 0u;", "c->r[6] = 0 + 0u;")
told = in_variables([sets, small("plain_orig", "c->r[4] = c->r[3];")], natives)[0][0]
assert "c->r[3] = r_3; g_plain(c)" in told or "c->r[3] = r_3;" in told.split("g_plain(c)")[0], told
assert "c->r[6] = r_6" not in told.split("g_plain(c)")[0], told
