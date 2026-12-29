"""tools/saved_registers.py: which saved registers become C variables."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import recomp  # noqa: E402
from saved_registers import in_variables  # noqa: E402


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
assert n == 1 and "r_31 = c->r[3];" in text[0] and "c->r[31]" not in text[0] and "+ (uint32_t)12" not in text[0]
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
print("saved registers: ok")
