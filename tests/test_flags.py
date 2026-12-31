"""tools/saved_registers.py: programs made at random, whose functions hand registers and flags to one another in every way, do
the same once translated, with them in C variables, as gekko.py's interpreter. Writes flags.c in the folder
given; the program compiled from it says what differs."""
import os
import random
import struct
import sys

sys.path[:0] = [os.path.join(os.path.dirname(__file__), "..", "tools"), os.path.dirname(__file__)]
import gekko  # noqa: E402
import recomp  # noqa: E402
import saved_registers  # noqa: E402

PROGRAMS, FUNCTIONS, INPUTS = 900, 7, 4
CHECKED = 600  # more, with worthless values in the context wherever nothing is said to read it (DOLN_SAVED_REGISTERS=check)
DATA, REALS, STACK = 0x80100000, 0x80110000, 0x80200000  # sixteen words, sixteen singles
some = random.Random(2026)


def form_d(op, d, a, v): return op << 26 | d << 21 | a << 16 | v & 0xFFFF
def form_x(d, a, b, xo, rc=0): return 31 << 26 | d << 21 | a << 16 | b << 11 | xo << 1 | rc
def psq(op, d, a, v, one=0): return op << 26 | d << 21 | a << 16 | one << 15 | v & 0xFFF
def form_a(op, d, a, b, c, xo): return op << 26 | d << 21 | a << 16 | b << 11 | c << 6 | xo << 1
def rlwinm(a, s, sh, mb, me, rc=0): return 21 << 26 | s << 21 | a << 16 | sh << 11 | mb << 6 | me << 1 | rc
def spr(n): return (n & 31) << 5 | n >> 5
def mfspr(d, n): return 31 << 26 | d << 21 | spr(n) << 11 | 339 << 1
def mtspr(n, s): return 31 << 26 | s << 21 | spr(n) << 11 | 467 << 1
def mtcrf(mask, s): return 31 << 26 | s << 21 | mask << 12 | 144 << 1


MFCR, BLR, BCTRL = 19 << 1 | 31 << 26, 0x4E800020, 0x4E800421


class Function:
    """Some code; what branches where is known at the end."""
    def __init__(self, by_address, called, addressed, most):
        self.code, self.called, self.addressed, self.saved = [], called, addressed, sorted(some.sample(range(26, 32), some.randrange(5)))
        self.by_address, self.gives_back = by_address, some.random() < 0.4
        self.code += [form_d(37, 1, 1, -64), mfspr(0, 8), form_d(36, 0, 1, 68)]
        if self.gives_back:
            self.code += [MFCR | 12 << 21, form_d(36, 12, 1, 8)]
        self.code += [form_d(36, r, 1, 64 - 4 * (32 - r)) for r in self.saved]
        self.registers = [*range(3, 11), *self.saved]
        self.code += [form_d(14, r, some.randrange(3, 11), some.randrange(-9, 9)) for r in self.saved]
        if by_address and some.random() < 0.5:
            self.set_all()  # (then it may call what it likes)
        elif by_address:
            self.called = self.addressed = []
        for _ in range(some.randrange(1, most)):
            some.choice((self.sets, self.sets, self.reads, self.reads, self.jumps, self.jumps, self.jumps, self.loop, self.call, self.call, self.copy,
                         self.memory, self.reals, self.reals))()
        self.end()

    def r(self):
        return some.choice(self.registers)

    def sets(self):
        n, a, b, v = some.randrange(8), self.r(), self.r(), some.randrange(-20, 20)
        self.code.append(some.choice((
            form_d(11, n << 2, a, v), form_d(10, n << 2, a, v & 31), form_x(n << 2, a, b, 0), form_x(n << 2, a, b, 32),
            form_x(self.r(), a, b, 266, 1), form_d(13, self.r(), a, v), form_d(12, self.r(), a, v), form_d(28, a, self.r(), v & 0xFF),
            form_x(self.r(), a, b, 10), form_x(self.r(), a, b, 8), form_d(8, self.r(), a, v), form_x(a, self.r(), v & 31, 824, v & 1),
            rlwinm(self.r(), a, v & 31, 3, 30, 1), mtcrf(1 << some.randrange(8), a), mtcrf(some.randrange(256), a),
            19 << 26 | n << 23 | some.randrange(8) << 18)))  # mcrf

    def reads(self):
        a, b = self.r(), self.r()
        self.code += some.choice((
            [form_x(self.r(), a, b, 138)], [form_x(self.r(), a, b, 136)], [form_x(self.r(), a, 0, 202)], [form_x(self.r(), a, 0, 234)],
            [19 << 26 | some.randrange(32) << 21 | some.randrange(32) << 16 | some.randrange(32) << 11
             | some.choice((257, 129, 289, 225, 33, 449, 417, 193)) << 1],
            [MFCR, rlwinm(0, 0, some.randrange(1, 32), 31, 31), form_x(self.r(), a, 0, 266)],  # one bit, as a value
            [MFCR, rlwinm(b, 0, some.randrange(1, 32), 31, 31), form_d(14, 0, 0, 5)]))

    def set_all(self):
        self.code += [mtcrf(255, self.r()), form_x(self.r(), self.r(), self.r(), 10)]

    def copy(self):
        """a copy of the whole register, once every flag has been set"""
        self.set_all()
        self.code += some.choice((
            [MFCR | self.r() << 21], [mfspr(self.r(), 1)],
            [MFCR | 12 << 21, form_d(36, 12, 1, 12), form_d(11, 0, self.r(), 3), form_d(32, 12, 1, 12), mtcrf(some.choice((255, 0x38, 0x80)), 12)]))

    def jumps(self):
        """over a few instructions if a flag is set, or not"""
        at = len(self.code)
        self.code.append(None)
        for _ in range(some.randrange(1, 4)):
            some.choice((self.sets, self.sets, self.reads, self.memory, self.call) if len(self.code) < 60 else (self.sets,))()
        if some.random() < 0.15:
            self.end()
        self.code[at] = 16 << 26 | some.choice((4, 12)) << 21 | some.randrange(32) << 16 | len(self.code) - at << 2

    def loop(self):
        self.code += [form_d(14, 0, 0, some.randrange(1, 4)), mtspr(9, 0)]
        at = len(self.code)
        for _ in range(some.randrange(1, 4)):
            some.choice((self.sets, self.reads, self.memory))()
        self.code.append(16 << 26 | some.choice((16 << 21, 16 << 21, 8 << 21 | some.randrange(32) << 16)) | at - len(self.code) << 2 & 0xFFFC)

    def memory(self):
        if some.random() < 0.3:  # small data: r2 and r13 hold the address of the memory
            self.code.append(form_d(some.choice((36, 32, 38, 40, 44)), self.r(), some.choice((2, 13)), 4 * some.randrange(16)))
            return
        self.code += [rlwinm(11, self.r(), 0, 26, 29), form_d(15, 12, 0, DATA >> 16), form_x(11, 11, 12, 266)]
        self.code.append(form_d(*some.choice(((36, self.r()), (32, self.r()), (38, self.r()), (40, self.r()))), 11, 0))

    def reals(self):
        """f0 to f13, both halves: loads, stores, moves, sums, a comparison"""
        d, a, b, at = some.randrange(14), some.randrange(14), some.randrange(14), 4 * some.randrange(14)
        base = [form_d(15, 12, 0, REALS >> 16)]
        self.code += some.choice((
            [*base, form_d(48, d, 12, at)], [*base, form_d(52, d, 12, at)], [*base, form_d(50, d, 12, at & ~7)], [*base, form_d(54, d, 12, at & ~7)],
            [*base, psq(56, d, 12, at)], [*base, psq(60, d, 12, at)], [*base, psq(56, d, 12, at, 1)], [*base, psq(60, d, 12, at, 1)],
            [form_a(59, d, a, b, 0, 21)], [form_a(63, d, a, b, 0, 21)], [form_a(63, d, 0, b, 0, 0) | 72 << 1], [form_a(63, d, 0, b, 0, 0) | 40 << 1],
            [form_a(4, d, a, b, 0, 21)], [form_a(4, d, a, b, 0, 0) | 528 << 1], [form_a(4, d, a, b, 0, 0) | 624 << 1], [form_a(4, d, 0, b, 0, 0) | 72 << 1],
            [form_a(63, some.randrange(8) << 2, a, b, 0, 0)]))

    def call(self):
        if self.addressed and some.random() < 0.3:
            to = some.choice(self.addressed)
            self.code += [("high", to), ("low", to), mtspr(9, 12), BCTRL]
            for _ in range(some.randrange(3)):
                self.reads()
            self.set_all()  # what follows a call by address is not known to the callers
        elif self.called:
            self.code.append(("call", some.choice(self.called)))

    def end(self):
        self.code += [form_d(32, r, 1, 64 - 4 * (32 - r)) for r in self.saved]
        if self.gives_back:
            self.code += [form_d(32, 12, 1, 8), mtcrf(0x38, 12)]
        self.code += [form_d(32, 0, 1, 68), mtspr(8, 0), form_d(14, 1, 1, 64), BLR]


def program(base):
    """(words, [(address, size)] of the functions, numbers of those that are called by address)"""
    addressed, functions, places = [], [], []
    most = some.choice((3, 4, 5, 12))  # little code: a flag then has few reasons to stay in the context
    for n in reversed(range(FUNCTIONS)):  # each calls those after it only
        by_address = n > FUNCTIONS - 4 and n % 2 == 0
        named = [k for k in range(n + 1, FUNCTIONS) if k not in addressed]
        functions.insert(0, Function(by_address, named, list(addressed), most))
        if by_address:
            addressed.append(n)
    at = base
    for f in functions:
        places.append((at, 4 * len(f.code)))
        at += 4 * len(f.code)
    words = []
    for f in functions:
        for w in f.code:
            if isinstance(w, tuple):
                to = places[w[1]][0]
                w = (18 << 26 | to - base - 4 * len(words) & 0x3FFFFFC | 1 if w[0] == "call" else form_d(15, 12, 0, to >> 16) if w[0] == "high"
                     else form_d(24, 12, 12, to))
            words.append(w)
    return words, places, addressed


def main(out):
    bodies, table, checks, base, count = [], [], [], 0x80010000, 0
    for p in range(PROGRAMS + CHECKED):
        words, places, addressed = program(base)
        img = recomp.Image()
        img.add(base, struct.pack(f">{len(words)}I", *words))
        funcs = [recomp.Func(at, size, f"p{p}_{n}", f"g_p{p}_{n}") for n, (at, size) in enumerate(places)]
        rc = recomp.Recompiler(img, funcs, [])
        text = [rc.function(f) for f in funcs]
        assert not any(f.errors for f in funcs), [f.errors for f in funcs]
        check = p >= PROGRAMS
        stacks = [saved_registers.Text(b).stack() for b in text]
        assert None not in stacks
        keeps = saved_registers.steady([(f.cname, s) for f, s in zip(funcs, stacks)])
        plain = [recomp.finished(b, {2: DATA, 13: DATA}, check, keeps) for b in saved_registers.in_variables(text, mode="check" if check else "")[0]]
        count += sum("uint32_t cr_" in b or "uint32_t ca = " in b for b in plain)
        bodies += [f"void {f.cname}(PPCContext* __restrict c);" for f in funcs] + plain
        table += [f'{{0x{places[n][0]:X}u, g_p{p}_{n}, "p{p}_{n}"}}' for n in addressed[::-1]]
        code = {base + 4 * i: w for i, w in enumerate(words)}
        for _ in range(INPUTS):
            s = gekko.State()
            s.r = [some.choice((some.randrange(-6, 6) & gekko.M32, some.getrandbits(32))) for _ in range(32)]
            s.r[1], s.r[2], s.r[13], s.lr = STACK, DATA, DATA, 0x80000000
            s.memory = {DATA + i: some.getrandbits(8) for i in range(64)} | dict(enumerate(
                b"".join(struct.pack(">f", some.randrange(-8, 9) / 2) for _ in range(16)), REALS)) | {a: 0 for a in range(STACK - 0x800, STACK + 16)}
            before, data = list(s.r), [s.load(at + 4 * i, 4) for at in (DATA, REALS) for i in range(16)]
            gekko.run(s, code, base)
            checks.append(f"{{g_p{p}_0, {{" + "}, {".join(",".join(f"0x{v:X}u" for v in x) for x in (
                before, data, s.r, [s.load(at + 4 * i, 4) for at in (DATA, REALS) for i in range(16)] + [s.f[1] >> 32, s.f[1] & gekko.M32])) + "}}")
        base += 4 * len(words) + 64
    assert count > PROGRAMS * 2, count  # functions with flags in variables
    with open(os.path.join(out, "flags.c"), "w", encoding="utf-8") as f:
        f.write(f"""#include <stdio.h>
#include <stdlib.h>
#include "ppc.h"
{chr(10).join(bodies)}
const PPCFuncEntry ppc_funcs[] = {{ {", ".join(table)} }};
const unsigned ppc_func_count = sizeof ppc_funcs / sizeof *ppc_funcs;
static const struct {{ void (*run)(PPCContext* __restrict); uint32_t r[32], data[32], r_after[32], data_after[34]; }} checks[] = {{
{("," + chr(10)).join(checks)}
}};
/* (the runtime's: a call by address, and what nothing here reaches) */
uint8_t* ppc_mem;
uint8_t* ppc_hardware_host(uint32_t a) {{ printf("FAIL  access to %08X\\n", a); exit(1); }}
void ppc_call_indirect(PPCContext* c, uint32_t a) {{
    for (unsigned i = 0; i < ppc_func_count; i++) if (ppc_funcs[i].addr == a) {{ ppc_funcs[i].fn(c); return; }}
    printf("FAIL  call of %08X\\n", a); exit(1);
}}
void ppc_gx_pipe(uint32_t a, uint64_t v, int size) {{ (void)v, (void)size; ppc_hardware_host(a); }}
void ppc_loop(PPCContext* c, long long seen[2]) {{ (void)c; (void)seen; }}
static int changed;
void ppc_saved_register(const char* f, int reg, int context) {{ if (changed++ < 20) printf("FAIL  %s: register %d changed in %s\\n", f, reg, context ? "the context" : "the stack"); }}
int main(void) {{
    ppc_mem = calloc(1, 0x01900000);
    int failed = 0;
    for (unsigned i = 0; i < sizeof checks / sizeof *checks; i++) {{
        PPCContext c;
        memset(&c, 0, sizeof c);
        memcpy(c.r, checks[i].r, sizeof c.r);
        c.cr = 0; c.lr = 0x80000000u;
        for (int k = 0; k < 32; k++) st32((k < 16 ? {DATA:#x}u : {REALS - 64:#x}u) + 4 * k, checks[i].data[k]);
        checks[i].run(&c);
        for (int k = 1; k < 32; k++) if ((k < 5 || k > 12) && c.r[k] != checks[i].r_after[k] && failed++ < 20) /* (the others are nobody's after a call) */
            printf("FAIL  program %u, input %u: r%d is %08X instead of %08X\\n", i / {INPUTS}, i % {INPUTS}, k, c.r[k], checks[i].r_after[k]);
        st64({REALS + 64:#x}u, c.f[1].u);
        for (int k = 0; k < 34; k++) if (ld32((k < 16 ? {DATA:#x}u : {REALS - 64:#x}u) + 4 * k) != checks[i].data_after[k] && failed++ < 20)
            printf("FAIL  program %u, input %u: word %d differs\\n", i / {INPUTS}, i % {INPUTS}, k);
    }}
    printf("flags: %u programs, %d differences\\n", (unsigned)(sizeof checks / sizeof *checks) / {INPUTS}, failed);
    return failed || changed;
}}
""")


if __name__ == "__main__":
    main(sys.argv[1])
