"""Instruction semantics: hand-assembled Gekko snippets, translated by tools/recomp.py, run natively.

Writes <out>/semantics.c; tests/run_tests.ps1 compiles and runs it, once for each kind of processor.
Expected values come from the PowerPC 750CL manual, not from the translator: written here for the snippets of CASES; for
the others, every instruction the translator knows with several registers and values, worked out by gekko.py.
"""
import os
import random
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import gekko  # noqa: E402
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


# ---- every instruction, against gekko.py
WINDOW, WIDE = 0x80004000, 512  # the memory the tests see
RETURN = 0x80000100
INTS = [0, 1, 2, 31, 32, 33, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFF8000, 0xFFFFFFFE, 0xFFFFFFFF]
rnd = random.Random(750)


def an_int():
    return rnd.choice(INTS) if rnd.random() < 0.5 else rnd.getrandbits(32)


def a_single():
    """bits of a double that a single holds too, finite"""
    if rnd.random() < 0.15:
        return gekko.bits(rnd.choice([0.0, -0.0, 1.0, -1.0, 0.5, 2.0 ** -126, 2.0 ** -149, 1.5 * 2.0 ** 127]))
    return gekko.bits(gekko.single(rnd.getrandbits(1) << 31 | rnd.randint(90, 165) << 23 | rnd.getrandbits(23)))


def a_double():
    if rnd.random() < 0.15:
        return gekko.bits(rnd.choice([0.0, -0.0, 1.0, -1.0, 2.0 ** -1022, 5e-324]))
    return rnd.getrandbits(1) << 63 | rnd.randint(900, 1150) << 52 | rnd.getrandbits(52)


def any_double():
    return rnd.choice([a_double, a_single, lambda: gekko.bits(rnd.choice([float("inf"), float("-inf"), float("nan")]))])()


def near_words():
    """what fctiw rounds: halves, the ends of the 32-bit numbers"""
    n = rnd.choice([0, 1, -1, 2, -3, 1000001, 2 ** 31 - 1, 2 ** 31, -2 ** 31, -2 ** 31 - 1, 2 ** 40])
    return gekko.bits(n + rnd.choice([0.0, 0.5, -0.5, 0.25, -0.75])) if rnd.random() < 0.8 else any_double()


def a_state():
    s = gekko.State()
    s.r, s.f, s.g = [an_int() for _ in range(32)], [a_single() for _ in range(32)], [a_single() for _ in range(32)]
    s.cr, s.ctr, s.lr = rnd.getrandbits(32), rnd.choice([1, 2, 3, rnd.getrandbits(32)]), RETURN
    s.ca, s.so, s.count, s.msr = rnd.getrandbits(1), rnd.getrandbits(1), rnd.getrandbits(7), rnd.getrandbits(32)
    s.gqr, s.sr = [0] * 8, [rnd.getrandbits(32) for _ in range(16)]
    s.memory = {WINDOW + i: rnd.getrandbits(8) for i in range(WIDE)}
    return s


STATES = [a_state() for _ in range(24)]


def flat(s):
    """the state as {place: value}, as the C reads it"""
    out = dict(enumerate(s.r + s.f + s.g + [s.cr, s.lr, s.ctr, s.ca, s.so, s.fpscr, s.msr, s.count] + s.gqr + s.sr))
    out.update((128 + a - WINDOW, v) for a, v in s.memory.items())
    return out


def reg(*but):
    return rnd.choice([n for n in range(32) if n not in but])


def three():
    """rD, rA, rB: often different, sometimes the same"""
    d, a, b = reg(), reg(), reg()
    return rnd.choice([(d, a, b), (d, a, b), (d, d, b), (d, a, d), (d, a, a), (d, d, d)])


class Everything:
    """Each instruction with some registers: [(name, words, [(state, changes before)])]"""
    def __init__(self):
        self.tests = []

    def add(self, name, words, prepare=None, times=6):
        cases = []
        for _ in range(times):
            cases.append((rnd.randrange(len(STATES)), prepare() if prepare else {}))
        self.tests.append((name, words + [BLR], cases))

    def integers(self):
        for xo in (266, 40, 235, 75, 11, 10, 138, 8, 136, 491, 459):  # add subf mullw mulhw mulhwu addc adde subfc subfe divw divwu
            for rc in (0, 1, 0, 1):
                d, a, b = three()
                self.add(f"op 31/{xo}", [x31(d, a, b, xo, rc)])
        for xo in (104, 202, 234, 200, 232):  # neg addze addme subfze subfme
            for rc in (0, 1, 0, 1):
                d, a, _ = three()
                self.add(f"op 31/{xo}", [x31(d, a, 0, xo, rc)])
        for xo in (28, 60, 124, 284, 316, 412, 444, 476, 24, 536, 792, 824):  # and andc nor eqv xor orc or nand slw srw sraw srawi
            for rc in (0, 1, 0, 1, 0, 1):
                d, a, b = three()
                amount = (lambda b=b: {b: rnd.choice([0, 1, 5, 31, 32, 33, 63, 64, 0xFFFFFFFF])}) if xo in (24, 536, 792) else None
                self.add(f"op 31/{xo}", [x31(d, a, b, xo, rc)], amount, 8)
        self.add("mr", [x31(4, 3, 4, 444)])
        for sh in (0, 1, 31):
            self.add("srawi", [x31(4, 3, sh, 824, 1)], lambda: {4: rnd.choice([0x80000000, 0x80000001, 0xFFFFFFFF, 0x7FFFFFFF, 0])}, 8)
        for xo in (26, 922, 954):  # cntlzw extsh extsb
            for rc in (0, 1, 0, 1):
                d, a, _ = three()
                self.add(f"op 31/{xo}", [x31(d, a, 0, xo, rc)], lambda d=d: {d: rnd.getrandbits(rnd.randrange(33))}, 8)
        for op in (7, 8, 12, 13, 14, 15):  # mulli subfic addic addic. addi addis
            for v in (0, 1, 0x7FFF, 0x8000, 0xFFFF, rnd.getrandbits(16), rnd.getrandbits(16)):
                if op != 15 or v not in (0xCC00, 0xCC01):
                    d, a, _ = three()
                    self.add(f"op {op}", [op << 26 | d << 21 | a << 16 | v])
        for op in range(24, 30):  # ori oris xori xoris andi. andis.
            for v in (0, 1, 0x8000, 0xFFFF, rnd.getrandbits(16)):
                d, a, _ = three()
                self.add(f"op {op}", [op << 26 | d << 21 | a << 16 | v])
        for op in (20, 21, 23):  # rlwimi rlwinm rlwnm
            for k in range(16):
                d, a, b = three()
                first, last = (rnd.randrange(32), rnd.randrange(32)) if k > 3 else ((0, 31), (31, 0), (5, 4), (7, 7))[k]
                self.add(f"op {op}", [op << 26 | d << 21 | a << 16 | (b if op == 23 or k & 1 else 0) << 11 | first << 6 | last << 1 | k >> 1 & 1])

    def conditions(self):
        for n in range(8):
            a, b = reg(), reg()
            same = lambda a=a, b=b: {a: (v := an_int()), b: v} if rnd.random() < 0.3 else {}  # noqa: E731
            self.add("cmpw", [x31(n << 2, a, b, 0)], same)
            self.add("cmplw", [x31(n << 2, a, b, 32)], same)
            v = rnd.choice([0, 1, 0x7FFF, 0x8000, 0xFFFF, rnd.getrandbits(16)])
            near = lambda a=a, v=v: {a: rnd.choice([v, gekko.signed(v, 16) & gekko.M32, v + 1, an_int()])}  # noqa: E731
            self.add("cmpwi", [11 << 26 | n << 23 | a << 16 | v], near)
            self.add("cmplwi", [10 << 26 | n << 23 | a << 16 | v], near)
            self.add("mcrf", [19 << 26 | n << 23 | reg() >> 2 << 18])
            self.add("mcrxr", [x31(n << 2, 0, 0, 512)])
            self.add("mtcrf", [x31(reg(), rnd.getrandbits(8) >> 3, 0, 144) | rnd.getrandbits(8) << 12 & 0xFF000])
            self.add("mcrfs", [63 << 26 | n << 23 | reg() >> 2 << 18 | 64 << 1], lambda: {101: rnd.getrandbits(32)})
        for xo in (257, 129, 289, 225, 33, 449, 417, 193):
            for _ in range(6):
                self.add(f"op 19/{xo}", [19 << 26 | reg() << 21 | reg() << 16 | reg() << 11 | xo << 1])
            n = reg()
            self.add(f"op 19/{xo}", [19 << 26 | n << 21 | n << 16 | n << 11 | xo << 1])
        self.add("mfcr", [x31(5, 0, 0, 19)])
        # all the ways to branch, ahead, and to return
        for bo in (0, 2, 4, 8, 10, 12, 16, 18, 20):
            for bi in (0, 1, 2, 3, 6, 9, 31):
                self.add(f"bc {bo},{bi}", [16 << 26 | bo << 21 | bi << 16 | 12, addi(3, 0, 1), BLR, addi(3, 0, 2)])
                self.add(f"bclr {bo},{bi}", [19 << 26 | bo << 21 | bi << 16 | 16 << 1, addi(3, 0, 1)])
        for n in range(8):  # compared, then branched on: what a compiler writes
            for bo in (4, 12):
                for bit in range(4):
                    a = reg()
                    self.add("cmpwi, bc", [11 << 26 | n << 23 | a << 16 | 5, 16 << 26 | bo << 21 | (4 * n + bit) << 16 | 12, addi(3, 0, 1), BLR,
                                           addi(3, 0, 2)], lambda a=a: {a: rnd.choice([4, 5, 6, 0x80000000])}, 8)
        for words in ([0x7C000008 | 16 << 21 | 3 << 16 | 4 << 11], [3 << 26 | 1 << 21 | 3 << 16 | 0xFFFF]):  # twlt, twlgti: not taken
            self.add("trap not taken", words, lambda: {3: 7, 4: 7})
        self.add("sc", [17 << 26 | 2])

    def moves(self):
        for spr in (1, 8, 9, 912, 915, 919):
            back = [mtspr(8, 0)] if spr == 8 else []  # lr as it was, to return
            first = [x31(0, 8, 0, 339)] if spr == 8 else []
            self.add(f"mtspr {spr}", first + [mtspr(spr, 7), x31(9, spr & 31, spr >> 5, 339)] + back)
            self.add(f"mfspr {spr}", [x31(9, spr & 31, spr >> 5, 339)])
        self.add("mfmsr", [x31(9, 0, 0, 83)])
        self.add("mtmsr", [x31(9, 0, 0, 146)])
        self.add("mfsr", [x31(9, 5, 0, 595)])
        self.add("mtsr", [x31(9, 5, 0, 210)])
        self.add("mfsrin", [x31(9, 0, 4, 659)])
        self.add("mtsrin", [x31(9, 0, 4, 242)])
        for xo in (54, 86, 470, 982, 278, 246, 598, 854, 306, 566):
            self.add(f"op 31/{xo}", [x31(0, 3, 4, xo)])
        self.add("isync", [19 << 26 | 150 << 1])

    def memory(self):
        def place(n, a, b=None, v=0):
            """rA (and rB) for an address inside the window"""
            def prepare():
                ea = WINDOW + 64 + rnd.randrange(0, 256, n)
                if b is None:
                    return {a: ea - v & gekko.M32}
                if a == b:
                    return {a: ea // 2 | 0x80000000 if ea & 1 else ea >> 1}
                if a == 0:
                    return {b: ea}
                k = rnd.choice([0, 4, 0xFFFFFFFC, rnd.getrandbits(32)])
                return {b: k, a: ea - k & gekko.M32}
            return prepare
        kinds = ("lwz", "lbz", "stw", "stb", "lhz", "lha", "sth", None, "lfs", "lfd", "stfs", "stfd")
        for op in [*range(32, 46), *range(48, 56)]:
            kind = kinds[op - 32 >> 1]
            fp = op >= 48
            for v in (0, 8, -8, 0x7FF8, -0x8000):
                a = reg(0)
                d = reg() if fp or kind[0] == "s" else reg(a)
                self.add(kind + "u" * (op & 1), [op << 26 | d << 21 | a << 16 | v & 0xFFFF], place(gekko.SIZES[kind], a, v=v))
            if not op & 1 and kind[0] == "l" and not fp:  # the address register loaded
                a = reg(0)
                self.add(kind, [op << 26 | a << 21 | a << 16 | 4], place(gekko.SIZES[kind], a, v=4))
            if op & 1 and kind[0] == "s" and not fp:  # stwu r1, x(r1)
                a = reg(0)
                self.add(kind + "u", [op << 26 | a << 21 | a << 16 | 0xFFF0], place(gekko.SIZES[kind], a, v=-16))
        for table in (gekko.INDEXED, gekko.UPDATED):
            for xo, kind in table.items():
                fp = kind[:2] in ("lf", "st") and "f" in kind
                for k in range(4):
                    b = reg(0)
                    a = 0 if k == 3 and table is gekko.INDEXED else reg(0, b)
                    d = reg() if fp or kind[0] == "s" else reg(a, b)
                    self.add(kind + "x", [x31(d, a, b, xo)], place(gekko.SIZES[kind], a, b))
        self.add("lwarx, stwcx.", [x31(5, 0, 4, 20), x31(6, 0, 4, 150, 1)], place(4, 0, 4))
        for d in (14, 26, 31):
            for op in (46, 47):
                self.add("lmw, stmw", [op << 26 | d << 21 | 4 << 16 | 0xFFF8], place(4, 4, v=-8))
        for n in (0, 1, 3, 4, 7, 10, 16):
            for xo in (597, 725):
                self.add("lswi, stswi", [x31(rnd.choice([5, 28]), 3, n, xo)], place(4, 3))
        self.add("dcbz", [x31(0, 3, 4, 1014)], place(1, 3, 4))
        self.add("dcbz_l", [4 << 26 | 3 << 16 | 4 << 11 | 1014 << 1], place(1, 3, 4))

    def quantized(self):
        for op in (56, 57, 60, 61, 4):
            for kind in (0, 4, 5, 6, 7):
                for one in (0, 1):
                    for xo in ((6, 7, 38, 39) if op == 4 else (0,)):
                        a, b, d, i = reg(0), 5, reg(), rnd.randrange(8)
                        a = a if a != b else 6
                        storing = xo & 1 if op == 4 else op >= 60
                        word = 4 << 26 | d << 21 | a << 16 | b << 11 | one << 10 | i << 7 | xo << 1 if op == 4 else \
                            op << 26 | d << 21 | a << 16 | one << 15 | i << 12 | 0xFF0

                        def prepare(a=a, d=d, i=i, kind=kind, storing=storing, op=op):
                            ea, scale = WINDOW + 64 + rnd.randrange(0, 256, 4), rnd.choice([0, 0, 6, 13, 31, 32, 60, 63])
                            other = rnd.getrandbits(1)  # the other half of the GQR must not count
                            low, high = kind | scale << 8, kind << 16 | scale << 24
                            wrong = (rnd.choice([0, 4, 7]) << 16 | rnd.getrandbits(6) << 24) if storing else rnd.choice([0, 4, 7]) | rnd.getrandbits(6) << 8
                            change = {104 + i: (low if storing else high) | (wrong if other else 0), 5: 16}
                            change[a] = ea - 16 if op == 4 else ea + 16
                            if storing and kind and rnd.random() < 0.7:  # numbers near what the format holds
                                for k in (32, 64):
                                    change[k + d] = gekko.bits(gekko.to_single(gekko.Fraction(rnd.randint(-70000, 70000), 2) / gekko.Fraction(2) ** gekko.signed(scale, 6)) or 0.0)
                            return change
                        self.add(f"psq op {op}/{xo}, type {kind}", [word], prepare, 8)

    def floats(self):
        def operands(a, b, c, make, pairs=False):
            def prepare():
                out = {}
                for n in (a, b, c):
                    out[32 + n] = make()
                    if pairs:
                        out[64 + n] = make()
                return out
            return prepare

        def fits(xo, make):
            """not a division by 0"""
            def one():
                while gekko.double(u := make()) == 0:
                    pass
                return u
            return one if xo == 18 else make
        for op, make in ((59, a_single), (63, a_double)):
            for xo in (18, 20, 21, 25, 28, 29, 30, 31) + ((23,) if op == 63 else ()):
                for k in range(5):
                    d, a, b = three()
                    c = rnd.choice([a, b, reg()])
                    if xo == 18:
                        a, c = b if k == 4 else a, 0
                    self.add(f"op {op}/{xo}", [op << 26 | d << 21 | a << 16 | b << 11 | c << 6 | xo << 1], operands(a, b, c, fits(xo, make)), 10)
        cancel = [(1.0, 1.0, -1.0), (1.0, 0.0, -0.0), (-1.0, 0.0, -0.0), (3.0, 1.0 / 3, -1.0), (2.0 ** -60, 2.0 ** -60, 1.0), (2.0 ** 100, 2.0 ** 100, 0.0)]
        for op in (59, 63):
            for xo in (28, 29, 30, 31):
                for x, y, z in cancel:
                    if op == 59:
                        x, y, z = (gekko.single(struct.unpack("<I", struct.pack("<f", v))[0]) for v in (x, y, z))
                    self.add(f"op {op}/{xo}: zeros and rounding", [op << 26 | 1 << 21 | 2 << 16 | 3 << 11 | 4 << 6 | xo << 1],
                             lambda x=x, y=y, z=z: {34: gekko.bits(x), 36: gekko.bits(y), 35: gekko.bits(z)}, 1)
        for xo in (18, 20, 21, 25, 28, 29, 30, 31, 23, 10, 11, 12, 13, 14, 15):  # ps_div ... ps_madds1
            for k in range(5):
                d, a, b = three()
                c = rnd.choice([a, b, d, reg()])
                if xo == 18:
                    c = 0
                self.add(f"op 4/{xo}", [4 << 26 | d << 21 | a << 16 | b << 11 | c << 6 | xo << 1], operands(a, b, c, fits(xo, a_single), True), 10)
        for xo in (40, 72, 136, 264, 528, 560, 592, 624):  # ps_neg ps_mr ps_nabs ps_abs ps_merge
            for _ in range(3):
                d, a, b = three()
                self.add(f"op 4/{xo}", [4 << 26 | d << 21 | a << 16 | b << 11 | xo << 1])
        for n in range(8):
            for op, xo in ((63, 0), (63, 32), (4, 0), (4, 32), (4, 64), (4, 96)):
                a, b = reg(), reg()

                def prepare(a=a, b=b):
                    out = {k: any_double() for k in (32 + a, 32 + b, 64 + a, 64 + b)}
                    if rnd.random() < 0.3:
                        out[32 + a], out[64 + a] = out[32 + b], out[64 + b]
                    return out
                self.add(f"op {op}/{xo}: compare", [op << 26 | n << 23 | a << 16 | b << 11 | xo << 1], prepare, 8)
        for xo, make in ((12, a_double), (14, near_words), (15, near_words), (40, any_double), (72, any_double), (136, any_double), (264, any_double)):
            for k in range(4):
                d, b = (reg(), reg()) if k else (3, 3)
                self.add(f"op 63/{xo}", [63 << 26 | d << 21 | b << 11 | xo << 1], lambda b=b, make=make: {32 + b: make()}, 10)
        exact = lambda: {101: rnd.getrandbits(32) & 0x000000FF, 32 + 4: rnd.getrandbits(64) & ~0x60000000}  # noqa: E731
        self.add("mffs", [63 << 26 | 3 << 21 | 583 << 1], exact)
        self.add("fmr.", [63 << 26 | 3 << 21 | 4 << 11 | 72 << 1 | 1], lambda: {101: rnd.getrandbits(32)})
        for fm in (0xFF, 1, 0x80, 0x5A):
            self.add("mtfsf", [63 << 26 | fm << 17 | 4 << 11 | 711 << 1], exact)
        for n in (0, 3, 24, 31):
            self.add("mtfsb1", [63 << 26 | n << 21 | 38 << 1], exact)
            self.add("mtfsb0", [63 << 26 | n << 21 | 70 << 1], exact)
        self.add("mtfsfi", [63 << 26 | 7 << 23 | 2 << 12 | 134 << 1], exact)


def everything():
    """(the C functions, the tables, the calls)"""
    all_of_them = Everything()
    for part in (all_of_them.integers, all_of_them.conditions, all_of_them.moves, all_of_them.memory, all_of_them.quantized, all_of_them.floats):
        part()
    functions, entries, vectors, base = [], [], [], 0x80010000
    for k, (name, words, cases) in enumerate(all_of_them.tests):
        code = {base + 4 * i: w for i, w in enumerate(words)}
        img = recomp.Image()
        img.add(base, struct.pack(f">{len(words)}I", *words))
        fn = recomp.Func(base, 4 * len(words), name, f"every{k}")
        functions.append(recomp.Recompiler(img, [fn], []).function(fn))
        assert not fn.errors, (name, fn.errors)
        for state, changes in cases:
            s = STATES[state].copy()
            for place, v in changes.items():
                part = s.r if place < 32 else s.f if place < 64 else s.g if place < 96 else s.gqr
                if place == 101:
                    s.fpscr = v
                else:
                    part[place - 104 if place >= 104 else place % 32] = v
            before = flat(s)
            gekko.run(s, code, base)
            after = flat(s)
            changed = {p: v for p, v in after.items() if v != before[p]}
            free = {101 if x == "fpscr" else 96 if x[0] == "cr" else x[1] if x[0] == "r" else 0x8000 | 32 + x[1] for x in s.free}
            at = len(entries)
            entries += [*changes.items(), *changed.items(), *((p, 0) for p in sorted(free))]
            vectors.append((k, state, at, len(changes), len(changed), len(free)))
    return functions, all_of_them.tests, entries, vectors


def every_instruction():
    functions, tests, entries, vectors = everything()
    states = ",\n".join("{" + ",".join(f"0x{v:X}u" + "ll" * (v >> 32 != 0) for v in flat(s).values()) + "}" for s in STATES)
    return "\n".join(functions) + f"""
static const uint64_t states[{len(STATES)}][{128 + WIDE}] = {{
{states}
}};
/* the changes made to the state first, those expected of the instruction, then what it leaves undefined (0x8000: its high half) */
static const struct {{ uint16_t place; uint64_t v; }} entries[] = {{
{",".join(f"{{{p},0x{v:X}ull}}" for p, v in entries)}
}};
static const struct {{ uint16_t test, state; uint32_t at; uint16_t before, after, undefined; }} vectors[] = {{
{",".join("{" + ",".join(map(str, v)) + "}" for v in vectors)}
}};
static const struct {{ void (*run)(PPCContext* __restrict); const char* name; }} every[] = {{
{",".join(f'{{every{k},"{name}"}}' for k, (name, _, _) in enumerate(tests))}
}};
static uint64_t place_of(PPCContext* c, unsigned p, const uint64_t* put) {{
    uint32_t* const single[] = {{&c->cr, &c->lr, &c->ctr, &c->xer_ca, &c->xer_so, &c->fpscr, &c->msr, &c->spr[1]}};
    uint32_t* w = p < 32 ? &c->r[p] : p < 96 ? NULL : p < 104 ? single[p - 96] : p < 112 ? &c->gqr[p - 104] : p < 128 ? &c->sr[p - 112] : NULL;
    uint64_t v;
    if (w) {{ if (put) *w = (uint32_t)*put; return *w; }}
    if (p >= 128) {{ if (put) st8(0x{WINDOW:X}u + p - 128, (uint8_t)*put); return ld8(0x{WINDOW:X}u + p - 128); }}
    void* f = p < 64 ? (void*)&c->f[p - 32] : (void*)&c->ps1[p - 64];
    if (put) memcpy(f, put, 8);
    memcpy(&v, f, 8);
    return v;
}}
static int nan_bits(uint64_t v) {{ return (v & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull; }}
static void check_every(void) {{
    int wrong = 0;
    for (unsigned i = 0; i < sizeof vectors / sizeof *vectors; i++) {{
        static uint64_t want[{128 + WIDE}];
        PPCContext c;
        memset(&c, 0, sizeof c);
        memcpy(want, states[vectors[i].state], sizeof want);
        unsigned at = vectors[i].at, n = vectors[i].before, m = n + vectors[i].after, bad = 0;
        for (unsigned k = 0; k < n; k++) want[entries[at + k].place] = entries[at + k].v;
        for (unsigned p = 0; p < {128 + WIDE}; p++) place_of(&c, p, &want[p]);
        for (unsigned k = n; k < m; k++) want[entries[at + k].place] = entries[at + k].v;
        every[vectors[i].test].run(&c);
        for (unsigned p = 0; p < {128 + WIDE}; p++) {{
            uint64_t got = place_of(&c, p, NULL), expected = want[p];
            for (unsigned k = m; k < m + vectors[i].undefined; k++) {{
                if (entries[at + k].place == p) got = expected;
                else if (entries[at + k].place == (0x8000 | p)) got = got << 32, expected <<= 32;
            }}
            if (got == expected || p >= 32 && p < 96 && nan_bits(got) && nan_bits(expected)) continue;
            if (!bad++ && wrong++ < 20)
                printf("FAIL  %s, vector %u: place %u is %llX instead of %llX\\n", every[vectors[i].test].name, i, p, got, expected);
        }}
    }}
    printf("%u instructions, %u vectors\\n", (unsigned)(sizeof every / sizeof *every), (unsigned)(sizeof vectors / sizeof *vectors));
    check(!wrong, "every instruction, as gekko.py");
}}
"""


def main(out):
    funcs_c, tests_c = [], []
    for i, (name, words, setup, check) in enumerate(CASES):
        base = 0x80001000 + i * 0x100
        img = recomp.Image()
        img.add(base, b"".join(struct.pack(">I", w) for w in words))
        fn = recomp.Func(base, len(words) * 4, f"case{i}", f"case{i}")
        rc = recomp.Recompiler(img, [fn], [])
        body = recomp.near(recomp.plain_stores(rc.function(fn)))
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
{every_instruction()}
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
    check_every();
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
