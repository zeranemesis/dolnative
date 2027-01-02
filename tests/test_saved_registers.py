"""tools/saved_registers.py: which saved registers become C variables."""
import glob
import os
import re
import struct
import sys
import tempfile
import types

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

# the mark of a float stays whole through a function that keeps it with psq_st and psq_l (Finest Hour: 17 false alarms)
floats = small("floats", "{ uint32_t ea = c->r[1] + (uint32_t)-16; st32(ea, c->r[1]); c->r[1] = ea; }",
               "{ uint32_t ea = c->r[1] + (uint32_t)8; st64(ea, c->f[30].u); }", "c->f[30].d = 1.0;", "c->lr = 0x80001004u; g_leaf(c);",
               "{ uint32_t ea = c->r[1] + (uint32_t)8; c->f[30].u = ld64(ea); }", "c->r[1] = c->r[1] + 16u;")
marks = re.findall(r"c->f\[30\]\.u = 0x(\w+)u(?:ll)?;", in_variables([floats, leaf], mode="check")[0][0])
assert marks and all(struct.unpack(">f", struct.pack(">f", d))[0] == d != 0 for m in marks for d in struct.unpack(">d", bytes.fromhex(m.zfill(16))))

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
                "PPC_NATIVE(light) { OUTER((float)c->f[1].d); }\nPPC_NATIVE(other) { SHARED; }\nPPC_NATIVE(plain) { use(c->r[4]); }\n"
                "PPC_NATIVE(report) { Args a = {c, 4, 1}; format(c->r[3], &a); }\nPPC_NATIVE(odd) { use(c->r[11], c->cr); }\n")
    with open(os.path.join(folder, "a.h"), "w") as f:
        f.write("#define SHARED use(c->r[12])\n")
    natives = read_natives(folder)
P = saved_registers.PLACE
A = saved_registers.ARGUMENTS
assert natives[2] == {"g_light": A, "g_other": A | P["r", 12], "g_plain": A, "g_report": A, "g_odd": A | P["r", 11] | saved_registers.FLAGS}, natives[2]
# OSReport takes its values from a structure that holds the context: whatever a native's source names, all its arguments are given,
# with or without its translation (an empty OSReport reads none of them itself)
for others in ([small("report_orig", "c->r[4] = c->r[3];")], [small("report_orig", "")], []):
    sets = small("sets", "c->r[3] = 0 + 1u;", "c->r[6] = 0 + 2u;", "c->r[11] = 0 + 2u;", "c->lr = 0x80002004u; g_report(c);",
                 "c->r[3] = 0 + 0u;", "c->r[6] = 0 + 0u;", "c->r[11] = 0 + 0u;")
    told = in_variables([sets, *others], natives)[0][0].split("g_report(c)")[0]
    assert "c->r[3] = r_3;" in told and "c->r[6] = r_6;" in told and "c->r[11] = r_11;" not in told, told

# a jump by address may go on in a piece of this very function, that reads whatever it had: nothing stays behind in variables
leaves = in_variables([small("leaves", "c->r[0] = 0 + 1u;", "c->f[0].d = c->f[1].d;", "cmp_u(c, 0, c->r[4], 0x2u);", "c->ctr = c->r[5];",
                             "ppc_call_indirect(c, c->ctr); return;")])[0][0].split("ppc_call_indirect")[0]
assert all(x in leaves for x in ("c->r[0] = r_0;", "c->f[0] = f_0;", "cr_set(c, 0, cr_0);", "c->ctr = ctr;")), leaves

# the runtime's own natives, read another way: with the functions they hand the context to, whatever the name it has there. None
# reads a register that the analysis does not know of (r0, r11, r12, f0, f9 to f13, ctr, the flags; r14 on: their caller's)
runtime = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "runtime")
texts, shared, functions = {}, {}, {}
for path in glob.glob(os.path.join(runtime, "**", "*.[ch]"), recursive=True):
    with open(path, encoding="utf-8") as f:
        texts[path] = re.sub(r"/\*.*?\*/|//[^\n]*", " ", f.read(), flags=re.S)
    if path.endswith(".h"):
        shared.update(saved_registers.MACRO.findall(texts[path]))
for path, text in texts.items():
    macros = {**shared, **dict(saved_registers.MACRO.findall(text))}
    if "##_orig" not in text:
        text = re.sub(r"PPC_NATIVE(?:_LATE)?\((\w+)\)", r"void g_\1(PPCContext* c)", text)
    else:
        text = re.sub(r"PPC_NATIVE(?:_LATE)?\((\w+)\)(?= *\{)", r"void g_\1(PPCContext* c)", text)
    for m in re.finditer(r"^(?![#\s])[^\n;{}#=]*?\b(\w+)\(([^;{}]*)\)\s*\{", text, re.M):
        deep, end = 1, m.end()
        while deep and end < len(text):
            deep += {"{": 1, "}": -1}.get(text[end], 0)
            end += 1
        if path.endswith("ppc.h") or m[1] in ("ppc_fatal", "ppc_watch_eval"):
            continue  # (its registers are in the lines translated; the other two only print)
        body = saved_registers.with_macros(text[m.end():end], macros)
        functions.setdefault(m[1], []).append((body, "PPCContext" in m[2] or "GuestArgs" in m[2]))
found, _, needs = read_natives(runtime)


def looks(name, seen):
    """what this function and those it hands the context to read of it, and whether by a number"""
    got, callers_own, numbered = 0, False, False
    for body, _ in functions[name]:
        body = re.sub(r"\b\w+(?:->c)?->(?=(?:r|f|ps1)\[|ctr\b|cr\b|xer_ca\b)", "c->", body)
        read = re.sub(r"c->(?:r|f|ps1)\[[^][]*\](?:\.[du])? = |c->(?:ctr|cr|xer_ca) = ", " = ", body)
        got |= saved_registers.temps(read) | (saved_registers.FLAGS if re.search(r"c->(?:cr|xer_ca)\b", read) else 0)
        callers_own |= any(int(n) >= 14 for n in re.findall(r"c->(?:r|f)\[(\d+)\]", read))
        numbered |= bool(re.search(r"c->(?:r|f)\[i\]", read))
        for other in set(re.findall(r"\b(\w+)\(", body)) - seen:
            if any(with_context for _, with_context in functions.get(other, ())) and not other.startswith("g_"):
                seen.add(other)
                more = looks(other, seen)
                got, callers_own, numbered = got | more[0], callers_own | more[1], numbered | more[2]
    return got, callers_own, numbered


count = 0
for name in functions:
    if name.startswith("g_"):
        got, callers_own, numbered = looks(name, {name})
        assert not got & ~needs.get(name, saved_registers.ARGUMENTS), name
        assert not (callers_own or numbered) or name in found or needs[name] & saved_registers.TEMPS == saved_registers.TEMPS, name
        count += 1
assert count > 500, count

# the stack pointer in a variable, taken back after what may move it
frame = "{ uint32_t ea = c->r[1] + (uint32_t)-16; st32(ea, c->r[1]); c->r[1] = ea; }"
up = "c->r[1] = c->r[1] + 16u;"
good = small("good", frame, "c->lr = 0x80001004u; g_leaf(c);", "if (c->r[3]) goto L_a;", "c->r[4] = c->r[1] + 8u;", "goto L_a;\nL_a:", up)
moving = small("moving", "c->r[1] = c->r[1] - c->r[3];")  # an alloca
uses = small("uses", frame, "c->lr = 0x80001004u; g_moving(c);", "ppc_call_indirect(c, c->ctr);", up)
uneven = small("uneven", frame, "if (c->r[3]) goto L_b;", up + "\nL_b:")
table = small("table", frame, "switch (c->ctr) { case 0x80002010u: goto L_c; default: ppc_call_indirect(c, c->ctr); return; }\nL_c:", up)
early = small("early", frame, "ppc_call_indirect(c, c->ctr); return;")
assert saved_registers.Text(table).stack() is not None and saved_registers.Text(early).stack() is None
stacks = [(saved_registers.name_of(b), saved_registers.Text(b).stack()) for b in (good, leaf, moving, uses, uneven)]
assert [s is None for _, s in stacks] == [False, False, True, False, True], stacks
steady = saved_registers.steady(stacks)
assert steady == {"g_good", "g_leaf"}, steady
said = recomp.finished(good, {}, False, steady)
assert said.count("sp = c->r[1];") == 1 and said.count("c->r[1] = sp = ") == 2 and "r_4 = " not in said and "c->r[4] = sp + 8u;" in said, said
said = recomp.finished(uses, {}, False, steady)
assert "g_moving(c); sp = c->r[1];" in said and "ppc_call_indirect(c, c->ctr); sp = c->r[1];" in said, said
assert "sp" not in recomp.finished(moving, {}, False, None)

# a function that only tells its caller to go on elsewhere (resumed_loops: the NES emulator of Metroid Prime, whose translation
# stopped here): it sets no register, so its caller's value goes through it
resumed = recomp.Recompiler(recomp.Image(), [], []).function(types.SimpleNamespace(name="resumed", cname="g_resumed", addr=0x90006020, resumes=True))
caller = small("caller", "c->r[3] = c->r[4] + 1u;", "c->lr = 0x80001004u; g_resumed(c);", "c->r[3] = c->r[3] + 1u;")
assert saved_registers.Text(resumed).given_flags() == 0
for mode in ("", "check"):
    said, through = in_variables([caller, resumed], mode=mode)[0]
    assert "c->lr = 0x90006020u;" in through and re.search(r"c->r\[3\] = r_3;.* g_resumed\(c\);.*r_3 = c->r\[3\];", said), said
