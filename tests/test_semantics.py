"""Instruction semantics: hand-assembled Gekko snippets, translated by tools/recomp.py, run natively.

Writes <out>/semantics.c; tests/run_tests.ps1 compiles and runs it.
Expected values come from the PowerPC 750CL manual, not from the translator.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import recomp  # noqa: E402

BLR = 0x4E800020


def addi(d, a, v): return (14 << 26) | (d << 21) | (a << 16) | (v & 0xFFFF)
def x31(d, a, b, xo, rc=0): return (31 << 26) | (d << 21) | (a << 16) | (b << 11) | (xo << 1) | rc
def mtspr(spr, s): return x31(s, spr & 31, spr >> 5, 467)


CASES = [
    # name, words, setup C, check C (each case is its own function at 0x80001000)
    ("rlwinm extracts a byte",
     [(21 << 26) | (4 << 21) | (3 << 16) | (8 << 11) | (24 << 6) | (31 << 1), BLR],
     "c.r[4] = 0x12345678;", "c.r[3] == 0x12"),
    ("srawi sets carry when ones are shifted out",
     [x31(4, 3, 4, 824), BLR],
     "c.r[4] = 0xFFFFFFEF;", "c.r[3] == 0xFFFFFFFE && c.xer_ca == 1"),
    ("subfc/subfe make a 64-bit subtraction",
     [x31(3, 4, 5, 8), x31(6, 7, 8, 136), BLR],
     "c.r[4] = 1; c.r[5] = 0; c.r[7] = 0; c.r[8] = 1;", "c.r[3] == 0xFFFFFFFF && c.r[6] == 0"),
    ("bdnz loops ctr times",
     [addi(3, 0, 0), addi(4, 0, 5), mtspr(9, 4), addi(3, 3, 2), (16 << 26) | (16 << 21) | (-4 & 0xFFFC), BLR],
     "", "c.r[3] == 10 && c.ctr == 0"),
    ("psq_l u8 then psq_st s16 with scale",
     [(56 << 26) | (1 << 21) | (3 << 16) | (2 << 12), (60 << 26) | (1 << 21) | (5 << 16) | (3 << 12), BLR],
     "c.r[3] = 0x80000200; st8(0x80000200, 10); st8(0x80000201, 20); c.r[5] = 0x80000300;"
     " c.gqr[2] = 4u << 16; c.gqr[3] = (1u << 8) | 7u;",
     "c.f[1].d == 10.0 && c.ps1[1] == 20.0 && ld16(0x80000300) == 20 && ld16(0x80000302) == 40"),
    ("ps_merge10 swaps in place",
     [(4 << 26) | (1 << 21) | (1 << 16) | (1 << 11) | (592 << 1), BLR],
     "c.f[1].d = 1.5; c.ps1[1] = 2.5;", "c.f[1].d == 2.5 && c.ps1[1] == 1.5"),
    ("fctiwz truncates, stfiwx stores the low word",
     [(63 << 26) | (3 << 21) | (4 << 11) | (15 << 1), x31(3, 0, 5, 983), BLR],
     "c.f[4].d = -2.7; c.r[5] = 0x80000400;", "ld32(0x80000400) == 0xFFFFFFFE"),
    ("cmpwi sets the right CR field",
     [(11 << 26) | (6 << 23) | (3 << 16) | 10, x31(10, 0, 0, 19), BLR],
     "c.r[3] = 10;", "c.r[10] == 0x20"),
    ("divw by zero does not trap",
     [x31(3, 4, 5, 491), BLR],
     "c.r[4] = (uint32_t)-5; c.r[5] = 0;", "c.r[3] == 0xFFFFFFFF"),
    ("stwu stores the old stack pointer",
     [(37 << 26) | (1 << 21) | (1 << 16) | (-16 & 0xFFFF), BLR],
     "c.r[1] = 0x80000600;", "c.r[1] == 0x800005F0 && ld32(0x800005F0) == 0x80000600"),
    ("fmadds rounds once to single and fills ps1",
     [(59 << 26) | (1 << 21) | (2 << 16) | (3 << 11) | (4 << 6) | (29 << 1), BLR],
     "c.f[2].d = 1.0 / 3.0; c.f[4].d = 3.0; c.f[3].d = 1e-9;",
     "c.f[1].d == (double)(float)fma(1.0 / 3.0, 3.0, 1e-9) && c.ps1[1] == c.f[1].d"),
]

def main(out):
    funcs_c, tests_c = [], []
    for i, (name, words, setup, check) in enumerate(CASES):
        base = 0x80001000 + i * 0x100
        img = recomp.Image()
        img.add(base, b"".join(struct.pack(">I", w) for w in words))
        fn = recomp.Func(base, len(words) * 4, f"case{i}", f"case{i}")
        rc = recomp.Recompiler(img, [fn], [])
        body = rc.function(fn)
        assert not fn.errors, (name, fn.errors)
        funcs_c.append(body)
        tests_c.append(f'    {{ PPCContext c; memset(&c, 0, sizeof c); {setup} case{i}(&c); '
                       f'check({check}, "{name}"); }}')

    # call case: caller at A, callee at A+0x10
    a = 0x80002000
    caller = [(18 << 26) | 0x10 | 1, addi(3, 3, 1), BLR, 0]
    callee = [addi(3, 0, 41), BLR]
    img = recomp.Image()
    img.add(a, b"".join(struct.pack(">I", w) for w in caller + callee))
    f1 = recomp.Func(a, 12, "caller", "caller")
    f2 = recomp.Func(a + 0x10, 8, "callee", "callee")
    rc = recomp.Recompiler(img, [f1, f2], [])
    funcs_c.append("void callee(PPCContext* __restrict c);")
    funcs_c += [rc.function(f1), rc.function(f2)]
    assert not f1.errors and not f2.errors
    tests_c.append('    { PPCContext c; memset(&c, 0, sizeof c); caller(&c); check(c.r[3] == 42, "bl calls a function and comes back"); }')

    src = f"""#include <stdio.h>
#include <stdlib.h>
#include "ppc.h"
const PPCFuncEntry ppc_funcs[1] = {{0}};
const unsigned ppc_func_count = 0;
const PPCVar ppc_vars[1];
const unsigned ppc_var_count = 0;
const PPCRelSection ppc_rel_sections[1];
const unsigned ppc_rel_section_count = 0;
const PPCRelModule ppc_rel_modules[1];
const unsigned ppc_rel_module_count = 0;
uint32_t ppc_rel_bases[256 * PPC_REL_MAX_SECTIONS];
int ppc_rel_overlay_hit;
uint32_t ppc_rel_virtual(uint32_t a) {{ (void)a; return 0; }}
void ppc_gx_pipe(uint32_t a, uint64_t v, int size) {{ (void)v; (void)size; ppc_hardware_access(a); }}
static int failed;
static void check(int ok, const char* name) {{ printf("%s  %s\\n", ok ? "ok  " : "FAIL", name); failed += !ok; }}

{chr(10).join(funcs_c)}

int main(void) {{
    ppc_mem = calloc(1, 0x01900000);
{chr(10).join(tests_c)}
    printf("%d failed\\n", failed);
    return failed != 0;
}}
"""
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "semantics.c"), "w", encoding="utf-8") as f:
        f.write(src)


if __name__ == "__main__":
    main(sys.argv[1])
