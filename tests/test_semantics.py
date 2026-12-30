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
    ("mtsrin/mfsrin pick the segment by rB's top bits, tlbsync does nothing",
     [x31(3, 0, 4, 242), x31(5, 0, 4, 659), x31(0, 0, 0, 566), BLR],
     "c.r[3] = 0x12345; c.r[4] = 0x70000000;", "c.sr[7] == 0x12345 && c.r[5] == 0x12345"),
    ("stswi then lswi: 10 bytes, from r30 on to r0, the rest of the last register cleared",
     [x31(30, 3, 10, 725), x31(5, 3, 10, 597), BLR],
     "c.r[3] = 0x80000700; c.r[30] = 0x01020304; c.r[31] = 0x05060708; c.r[0] = 0x090A0B0C; st32(0x80000708, 0xEEEEEEEE);",
     "c.r[5] == 0x01020304 && c.r[6] == 0x05060708 && c.r[7] == 0x090A0000 && ld32(0x80000708) == 0x090AEEEE"),
    ("divw by zero does not trap",
     [x31(3, 4, 5, 491), BLR],
     "c.r[4] = (uint32_t)-5; c.r[5] = 0;", "c.r[3] == 0xFFFFFFFF"),
    ("stwu stores the old stack pointer",
     [(37 << 26) | (1 << 21) | (1 << 16) | (-16 & 0xFFFF), BLR],
     "c.r[1] = 0x80000600;", "c.r[1] == 0x800005F0 && ld32(0x800005F0) == 0x80000600"),
    ("frsqrte gives Gekko's estimate, not the exact root",
     [(63 << 26) | (3 << 21) | (4 << 11) | (26 << 1), BLR],
     "c.f[4].d = 1.0;", "c.f[3].u == 0x3FEFFE8000000000ull"),
    ("fres gives Gekko's estimate, sign kept",
     [(59 << 26) | (3 << 21) | (4 << 11) | (24 << 1), BLR],
     "c.f[4].d = -1.0;", "c.f[3].u == 0xBFEFFF0000000000ull"),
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

    # a wait that also stores a constant (Pokemon Colosseum's ARAM read) lets the interrupts in, a count in memory does not
    for words, waits in (([0x80160024, 0x2C000001, 0x4182000C, 0x38000000, 0x901D0020, 0x801D0020, 0x2C000000, 0x4082FFE4, BLR], True),
                         ([0x80640000, addi(3, 3, 1), 0x90640000, 0x2C03000A, 0x4082FFF0, BLR], False)):
        img = recomp.Image()
        img.add(0x80001000, b"".join(struct.pack(">I", w) for w in words))
        fn = recomp.Func(0x80001000, len(words) * 4, "wait", "wait")
        assert ("ppc_loop" in recomp.Recompiler(img, [fn], []).function(fn)) == waits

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
/* fx35 and fx40 share the low byte of their FNV-1a hash. */
const PPCFuncEntry ppc_funcs[] = {{
    {{0x80000010u, NULL, "fx35"}},
    {{0x80000020u, NULL, "fx40"}},
    {{0x80000030u, NULL, "fx35"}}
}};
const unsigned ppc_func_count = sizeof ppc_funcs / sizeof *ppc_funcs;
const PPCVar ppc_vars[1];
const unsigned ppc_var_count = 0;
const PPCRelSection ppc_rel_sections[1];
const unsigned ppc_rel_section_count = 0;
const PPCRelModule ppc_rel_modules[1];
const unsigned ppc_rel_module_count = 0;
uint32_t ppc_rel_bases[256 * PPC_REL_MAX_SECTIONS];
int ppc_rel_overlay_hit;
int ppc_redrawing, console_mode;
volatile long long host_skipped;
int ppc_made_call(PPCContext* c, uint32_t a) {{ (void)c; (void)a; return 0; }}
int ea_sound_call(PPCContext* c, uint32_t a) {{ (void)c; (void)a; return 0; }}
uint32_t ppc_rel_stale(uint32_t a, unsigned* module) {{ (void)a; (void)module; return 0; }}
void ppc_rel_stale_call(PPCContext* ctx, void (*fn)(PPCContext*), unsigned module) {{ abort(); }}
void ppc_rel_dump(uint32_t a) {{ (void)a; }}
uint32_t ppc_rel_virtual(uint32_t a) {{ (void)a; return 0; }}
void ppc_gx_pipe(uint32_t a, uint64_t v, int size) {{ (void)v; (void)size; ppc_hardware_access(a); }}
/* natives_thread.c's yield at a loop's back-edge: one thread here, nothing to yield to */
void ppc_loop(PPCContext* c, long long seen[2]) {{ (void)c; (void)seen; }}
void ppc_clock_read(PPCContext* c, uint64_t now) {{ (void)c; (void)now; }}
static int failed;
static void check(int ok, const char* name) {{ printf("%s  %s\\n", ok ? "ok  " : "FAIL", name); failed += !ok; }}

{chr(10).join(funcs_c)}

#ifdef _WIN32
#include <windows.h>
#include "runtime.h"
static DWORD WINAPI mixer(void* arg) {{
    (void)arg;
    ppc_guest_enter();
    int waiting = ppc_guest_waiting();
    ppc_idle_signal();
    ppc_guest_leave();
    return waiting;
}}

static void test_guest_lock(void) {{
    ppc_guest_lock_init();
    check(!ppc_guest_waiting(), "no guest waiter at startup");
    HANDLE worker = CreateThread(NULL, 0, mixer, NULL, 0, NULL);
    if (!worker) {{ check(0, "create mixer thread"); return; }}
    ULONGLONG deadline = GetTickCount64() + 3000;
    while (!ppc_guest_waiting() && GetTickCount64() < deadline) Sleep(1);
    check(ppc_guest_waiting() && WaitForSingleObject(worker, 0) == WAIT_TIMEOUT,
          "mixer waits while game owns the guest");
    HANDLE wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    check(wake != NULL, "create scheduler wake event");
    ppc_idle_arm(wake);
    ppc_park();
    DWORD result = 1;
    check(WaitForSingleObject(worker, 3000) == WAIT_OBJECT_0 &&
          GetExitCodeThread(worker, &result) && result == 0 && !ppc_guest_waiting(),
          "mixer clears its wait on acquisition");
    CloseHandle(worker);
    ppc_unpark();
    ppc_idle_arm(NULL);
    ppc_park();
    if (wake) {{
        check(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0,
              "callback completing before the scheduler waits preserves its signal");
        check(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT, "wake event resets after one wait");
        ppc_guest_enter();
        ppc_idle_arm(wake);
        ppc_guest_leave();
        check(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT, "mixing without new work leaves scheduler asleep");
        ppc_guest_enter();
        ppc_idle_arm(NULL);
        ppc_idle_signal();
        ppc_guest_leave();
        check(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT, "no wake after scheduler disarms event");
        CloseHandle(wake);
    }}
}}
#endif

int main(void) {{
#ifdef _WIN32
    test_guest_lock();
    char symbol[] = "fx35";
    check(ppc_func_addr(symbol) == 0x80000010u, "first matching function wins");
    memcpy(symbol, "fx40", sizeof symbol);
    check(ppc_func_addr(symbol) == 0x80000020u && ppc_func_addr("fx35") == 0x80000010u &&
          ppc_func_addr("fx35") == 0x80000010u && !ppc_func_addr("missing"),
          "name cache handles collisions, reused buffers and misses");
#endif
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
