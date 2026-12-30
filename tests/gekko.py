"""A small interpreter of the Gekko's user instructions, for the tests: what each one does, written from the PowerPC
architecture's description (PowerPC Microprocessor Family: The Programming Environments, and the 750CL user's manual for
the paired singles), in whole numbers and exact fractions. Nothing of it comes from tools/recomp.py, which it checks.

Left out: exceptions, so the FPSCR's status bits; estimates (fres, frsqrte: test_semantics.py bounds their error); numbers
that are not finite in arithmetic. Undefined results are in State.free.
"""
import math
import struct
from fractions import Fraction

M32, M64 = 0xFFFFFFFF, 0xFFFFFFFFFFFFFFFF


def bits(x):
    return struct.unpack("<Q", struct.pack("<d", x))[0]


def double(u):
    return struct.unpack("<d", struct.pack("<Q", u))[0]


def single(u):
    return struct.unpack("<f", struct.pack("<I", u))[0]


def signed(v, n=32):
    v &= (1 << n) - 1
    return v - (1 << n) if v >> (n - 1) else v


def rounded(x, digits, lowest, highest):
    """The binary floating-point number nearest to the fraction x, the even one of two (x is not 0)."""
    a = abs(x)
    e = a.numerator.bit_length() - a.denominator.bit_length()
    if a < Fraction(2) ** e:
        e -= 1
    unit = Fraction(2) ** (max(e, lowest) - digits + 1)
    q, r = divmod(a / unit, 1)
    if r > Fraction(1, 2) or r == Fraction(1, 2) and q & 1:
        q += 1
    a = q * unit
    y = math.inf if a >= Fraction(2) ** (highest + 1) else a.numerator / a.denominator
    return -y if x < 0 else y


def to_single(x):
    return rounded(x, 24, -126, 127)


def to_double(x):
    return rounded(x, 53, -1022, 1023)


def negative(x):
    return math.copysign(1.0, x) < 0


def muladd(a, c, b, fit):
    """a * c + b, rounded once"""
    x = Fraction(a) * Fraction(c) + Fraction(b)
    if x:
        return fit(x)
    down = negative(a) != negative(c)
    return -0.0 if down and negative(b) else 0.0


def times(a, c, fit):
    x = Fraction(a) * Fraction(c)
    return fit(x) if x else -0.0 if negative(a) != negative(c) else 0.0


def plus(a, b, fit):
    x = Fraction(a) + Fraction(b)
    return fit(x) if x else -0.0 if negative(a) and negative(b) else 0.0


def over(a, b, fit):
    x = Fraction(a) / Fraction(b)
    return fit(x) if x else -0.0 if negative(a) != negative(b) else 0.0


def to_word(x, truncate):
    if math.isnan(x):
        return 0x80000000
    if math.isinf(x) or abs(x) > 1e12:
        return 0x80000000 if x < 0 else 0x7FFFFFFF
    n = math.trunc(x) if truncate else round(Fraction(x))  # (round: to the even one)
    return min(max(n, -(1 << 31)), (1 << 31) - 1) & M32


class State:
    """r, f (bits of the first single or of the double), g (bits of the second one), memory (address: byte)"""
    def __init__(self):
        self.r, self.f, self.g = [0] * 32, [0] * 32, [0] * 32
        self.cr = self.lr = self.ctr = self.ca = self.so = self.fpscr = self.msr = self.count = 0
        self.gqr, self.sr, self.memory, self.free = [0] * 8, [0] * 16, {}, set()

    def copy(self):
        s = State()
        s.__dict__.update(self.__dict__)
        for k in ("r", "f", "g", "gqr", "sr"):
            setattr(s, k, list(getattr(self, k)))
        s.memory, s.free = dict(self.memory), set()
        return s

    # ---- memory: big-endian
    def load(self, a, n):
        return int.from_bytes(bytes(self.memory[(a + i) & M32] for i in range(n)), "big")

    def store(self, a, v, n):
        for i, b in enumerate((v & (1 << 8 * n) - 1).to_bytes(n, "big")):
            assert (a + i) & M32 in self.memory
            self.memory[(a + i) & M32] = b

    # ---- the condition register
    def field(self, n, v):
        shift = 28 - 4 * n
        self.cr = self.cr & ~(15 << shift) | v << shift

    def bit(self, n):
        return self.cr >> 31 - n & 1

    def compare(self, n, a, b):
        self.field(n, (8 if a < b else 4 if a > b else 2) | self.so)

    def record(self, v):
        self.compare(0, signed(v), 0)

    def carry(self, *terms):
        self.ca = sum(t & M32 for t in terms) >> 32
        return sum(terms) & M32


def run(s, words, start, most=10000):
    """Runs the code (address: word) from start until it returns to s.lr's first value. The number of instructions."""
    end, s.lr = s.lr, s.lr
    at, done = start, 0
    while at != end or not done:
        at = step(s, words[at], at)
        done += 1
        assert done < most, "a loop without an end"
    return done


def step(s, w, at):
    """One instruction. The address of the next one."""
    op, d, a, b, c = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31
    imm, simm, rc = w & 0xFFFF, signed(w, 16), w & 1
    r, f, g = s.r, s.f, s.g
    base = r[a] if a else 0
    after = at + 4 & M32

    def taken():
        """BO, BI: d, a"""
        if not d & 4:
            s.ctr = s.ctr - 1 & M32
            if (s.ctr == 0) != bool(d & 2):
                return False
        return bool(d & 16) or s.bit(a) == (d >> 3 & 1)

    if op == 18:
        to = (0 if w & 2 else at) + signed(w & 0x3FFFFFC, 26) & M32
        if rc:
            s.lr = after
        return to
    if op == 16:
        go = taken()
        if rc:
            s.lr = after
        return (0 if w & 2 else at) + signed(w & 0xFFFC, 16) & M32 if go else after
    if op == 19:
        xo = w >> 1 & 0x3FF
        if xo in (16, 528):
            to = (s.lr if xo == 16 else s.ctr) & ~3
            go = taken()
            if rc:
                s.lr = after
            return to if go else after
        if xo == 0:
            s.field(d >> 2, s.cr >> 28 - 4 * (a >> 2) & 15)
        elif xo != 150:
            x, y = s.bit(a), s.bit(b)
            v = {257: x & y, 129: x & (1 - y), 289: 1 - (x ^ y), 225: 1 - (x & y), 33: 1 - (x | y), 449: x | y, 417: x | (1 - y), 193: x ^ y}[xo]
            s.cr = s.cr & ~(1 << 31 - d) | v << 31 - d
        return after
    if op in (3, 17):  # twi that does not trap, sc
        return after
    if op == 7:
        r[d] = signed(r[a]) * simm & M32
    elif op == 8:
        r[d] = s.carry(~r[a] & M32, simm & M32, 1)
    elif op == 10:
        s.compare(d >> 2, r[a], imm)
    elif op == 11:
        s.compare(d >> 2, signed(r[a]), simm)
    elif op in (12, 13):
        r[d] = s.carry(r[a], simm & M32)
        if op == 13:
            s.record(r[d])
    elif op == 14:
        r[d] = base + simm & M32
    elif op == 15:
        r[d] = base + (imm << 16) & M32
    elif op in (20, 21, 23):
        n = r[b] & 31 if op == 23 else b
        turned = (r[d] << n | r[d] >> 32 - n) & M32
        first, last = c, w >> 1 & 31
        kept, i = 0, first
        while True:  # the ones from bit "first" to bit "last", around the end if it must
            kept |= 1 << 31 - i
            if i == last:
                break
            i = i + 1 & 31
        r[a] = turned & kept | (r[a] & ~kept if op == 20 else 0)
        if rc:
            s.record(r[a])
    elif 24 <= op <= 29:
        k = imm << 16 if op & 1 else imm
        r[a] = (r[d] | k, r[d] ^ k, r[d] & k)[op - 24 >> 1]
        if op >= 28:
            s.record(r[a])
    elif 32 <= op <= 55 and op not in (46, 47):
        ea = (r[a] if op & 1 else base) + simm & M32
        memory(s, ("lwz", "lbz", "stw", "stb", "lhz", "lha", "sth", None, "lfs", "lfd", "stfs", "stfd")[op - 32 >> 1], d, ea)
        if op & 1:
            r[a] = ea
    elif op in (46, 47):
        for i in range(d, 32):
            ea = base + simm + 4 * (i - d)
            if op == 46:
                r[i] = s.load(ea, 4)
            else:
                s.store(ea, r[i], 4)
    elif op in (56, 57, 60, 61):
        ea = (r[a] if op & 1 else base) + signed(w, 12) & M32
        quantized(s, op >= 60, d, ea, w >> 15 & 1, w >> 12 & 7)
        if op & 1:
            r[a] = ea
    elif op == 31:
        extended(s, w, d, a, b, rc)
    elif op == 59:
        xo = w >> 1 & 31
        f[d] = g[d] = bits(arithmetic(xo, *(double(f[x]) for x in (a, b, c)), to_single))
        s.free.add("fpscr")
    elif op == 63:
        xo = w >> 1 & 0x3FF
        if xo & 31 >= 18:
            f[d] = f[c if double(f[a]) >= 0 else b] if xo & 31 == 23 else bits(arithmetic(xo & 31, *(double(f[x]) for x in (a, b, c)), to_double))
            s.free.add("fpscr")
        else:
            status(s, w, xo, d, a, b)
        if rc:
            s.field(1, s.fpscr >> 28)
    elif op == 4:
        paired(s, w, d, a, b, c, base)
    else:
        raise AssertionError(f"{w:08X}")
    return after


def arithmetic(xo, a, b, c, fit):
    return {18: lambda: over(a, b, fit), 20: lambda: plus(a, -b, fit), 21: lambda: plus(a, b, fit), 25: lambda: times(a, c, fit),
            28: lambda: muladd(a, c, -b, fit), 29: lambda: muladd(a, c, b, fit), 30: lambda: -muladd(a, c, -b, fit),
            31: lambda: -muladd(a, c, b, fit)}[xo]()


def compared(s, n, x, y):
    s.field(n, 1 if math.isnan(x) or math.isnan(y) else 8 if x < y else 4 if x > y else 2)
    s.free.add("fpscr")


def status(s, w, xo, d, a, b):
    f, x = s.f, double(s.f[b])
    if xo in (0, 32):
        compared(s, d >> 2, double(f[a]), x)
    elif xo == 12:
        f[d] = s.g[d] = bits(to_single(Fraction(x)) if x and math.isfinite(x) else x)
        s.free.add("fpscr")
    elif xo in (14, 15):
        f[d] = 0xFFF80000 << 32 | to_word(x, xo == 15)
        s.free |= {"fpscr", ("high", d)}
    elif xo == 72:
        f[d] = f[b]
    elif xo == 40:
        f[d] = f[b] ^ 1 << 63
    elif xo == 136:
        f[d] = f[b] | 1 << 63
    elif xo == 264:
        f[d] = f[b] & ~(1 << 63)
    elif xo == 583:
        f[d] = s.fpscr
        s.free.add(("high", d))
    elif xo == 711:
        mask = sum(15 << 28 - 4 * i for i in range(8) if w >> 17 & 0x80 >> i)
        s.fpscr = s.fpscr & ~mask | f[b] & mask
    elif xo == 38:
        s.fpscr |= 1 << 31 - d
    elif xo == 70:
        s.fpscr &= ~(1 << 31 - d)
    elif xo == 134:
        s.fpscr = s.fpscr & ~(15 << 28 - 4 * (d >> 2)) | (w >> 12 & 15) << 28 - 4 * (d >> 2)
    elif xo == 64:
        s.field(d >> 2, s.fpscr >> 28 - 4 * (a >> 2) & 15)
        s.free.add("fpscr")  # the exceptions it copies are cleared
    else:
        raise AssertionError(f"{w:08X}")


SIZES = {"lwz": 4, "lbz": 1, "lhz": 2, "lha": 2, "lfs": 4, "lfd": 8, "stw": 4, "stb": 1, "sth": 2, "stfs": 4, "stfd": 8, "stfiwx": 4,
         "lwbrx": 4, "lhbrx": 2, "stwbrx": 4, "sthbrx": 2}


def narrowed(u):
    """The single stfs writes for a register that holds a single's value."""
    x = double(u)
    return struct.unpack("<I", struct.pack("<f", x))[0]


def swapped(v, n):
    return int.from_bytes((v & (1 << 8 * n) - 1).to_bytes(n, "big"), "little")


def memory(s, kind, d, ea):
    n = SIZES[kind]
    if kind[0] == "l":
        v = s.load(ea, n)
        if kind == "lfs":
            s.f[d] = s.g[d] = bits(single(v))
        elif kind == "lfd":
            s.f[d] = v
        else:
            s.r[d] = signed(v, 16) & M32 if kind == "lha" else swapped(v, n) if "brx" in kind else v
    else:
        s.store(ea, narrowed(s.f[d]) if kind == "stfs" else s.f[d] if kind in ("stfd", "stfiwx") else
                swapped(s.r[d], n) if "brx" in kind else s.r[d], n)


INDEXED = {23: "lwz", 87: "lbz", 279: "lhz", 343: "lha", 151: "stw", 215: "stb", 407: "sth", 535: "lfs", 599: "lfd", 663: "stfs",
           727: "stfd", 983: "stfiwx", 534: "lwbrx", 790: "lhbrx", 662: "stwbrx", 918: "sthbrx", 20: "lwz"}
UPDATED = {55: "lwz", 119: "lbz", 311: "lhz", 375: "lha", 183: "stw", 247: "stb", 439: "sth", 567: "lfs", 631: "lfd", 695: "stfs", 759: "stfd"}


def extended(s, w, d, a, b, rc):
    r, xo = s.r, w >> 1 & 0x3FF
    x, y, z = r[a], r[b], r[d]
    base = x if a else 0
    spr = a | b << 5
    if xo in INDEXED:
        memory(s, INDEXED[xo], d, base + y & M32)
    elif xo in UPDATED:
        memory(s, UPDATED[xo], d, x + y & M32)
        r[a] = x + y & M32
    elif xo == 150:  # stwcx. after the lwarx of the same word
        s.store(base + y & M32, z, 4)
        s.field(0, 2 | s.so)
    elif xo == 0:
        s.compare(d >> 2, signed(x), signed(y))
    elif xo == 32:
        s.compare(d >> 2, x, y)
    elif xo in (4, 54, 86, 470, 982, 278, 246, 598, 854, 306, 566):  # tw that does not trap, caches, sync
        pass
    elif xo == 1014:
        for i in range(32):
            s.store((base + y & ~31) + i & M32, 0, 1)
    elif xo == 19:
        r[d] = s.cr
    elif xo == 144:
        mask = sum(15 << 28 - 4 * i for i in range(8) if w >> 12 & 0x80 >> i)
        s.cr = z & mask | s.cr & ~mask
    elif xo == 512:
        s.field(d >> 2, s.so << 3 | s.ca << 1)
        s.so = s.ca = 0
    elif xo == 83:
        r[d] = s.msr
    elif xo == 146:
        s.msr = z
    elif xo in (595, 659):
        r[d] = s.sr[a & 15 if xo == 595 else y >> 28]
    elif xo in (210, 242):
        s.sr[a & 15 if xo == 210 else y >> 28] = z
    elif xo in (339, 467) and spr in (1, 8, 9, *range(912, 920)):
        if xo == 339:
            r[d] = {1: s.so << 31 | s.ca << 29 | s.count, 8: s.lr, 9: s.ctr}[spr] if spr < 912 else s.gqr[spr - 912]
        elif spr == 1:
            s.so, s.ca, s.count = z >> 31, z >> 29 & 1, z & 127
        elif spr == 8:
            s.lr = z
        elif spr == 9:
            s.ctr = z
        else:
            s.gqr[spr - 912] = z
    elif xo in (597, 725):
        for i in range(b or 32):
            n, shift = d + i // 4 & 31, 24 - 8 * (i % 4)
            if xo == 725:
                s.store(base + i & M32, r[n] >> shift, 1)
            else:
                r[n] = (r[n] if i % 4 else 0) | s.load(base + i & M32, 1) << shift
    else:
        sums = {266: lambda: x + y & M32, 40: lambda: y - x & M32, 104: lambda: -x & M32, 235: lambda: signed(x) * signed(y) & M32,
                75: lambda: signed(x) * signed(y) >> 32 & M32, 11: lambda: x * y >> 32,
                10: lambda: s.carry(x, y), 138: lambda: s.carry(x, y, s.ca), 202: lambda: s.carry(x, s.ca), 234: lambda: s.carry(x, s.ca, M32),
                8: lambda: s.carry(~x & M32, y, 1), 136: lambda: s.carry(~x & M32, y, s.ca), 200: lambda: s.carry(~x & M32, s.ca),
                232: lambda: s.carry(~x & M32, s.ca, M32)}
        n = y & 63

        def shifted(n):
            v = signed(z) >> min(n, 31) & M32
            s.ca = int(z >> 31 and z & (1 << min(n, 32)) - 1 != 0)
            return v
        bitwise = {28: lambda: z & y, 60: lambda: z & ~y, 124: lambda: ~(z | y) & M32, 284: lambda: ~(z ^ y) & M32, 316: lambda: z ^ y,
                   412: lambda: z | ~y & M32, 444: lambda: z | y, 476: lambda: ~(z & y) & M32, 24: lambda: z << n & M32 if n < 32 else 0,
                   536: lambda: z >> n if n < 32 else 0, 792: lambda: shifted(n), 824: lambda: shifted(b), 26: lambda: 32 - z.bit_length(),
                   922: lambda: signed(z, 16) & M32, 954: lambda: signed(z, 8) & M32}
        if xo in sums:
            r[d] = to = sums[xo]()
        elif xo in (491, 459):
            p, q = (signed(x), signed(y)) if xo == 491 else (x, y)
            if q == 0 or (p, q) == (-(1 << 31), -1):  # undefined, and CR0 with it
                s.free |= {("r", d)} | ({("cr", 0)} if rc else set())
                return
            r[d] = to = (abs(p) // abs(q) * (1 if (p < 0) == (q < 0) else -1)) & M32
        else:
            r[a] = to = bitwise[xo]()
        if rc:
            s.record(to)


def quantized(s, storing, d, ea, one, i):
    g = s.gqr[i]
    kind, scale = (g & 7, g >> 8 & 63) if storing else (g >> 16 & 7, g >> 24 & 63)
    n = {4: 1, 6: 1, 5: 2, 7: 2}.get(kind, 4)
    scale = signed(scale, 6)
    for k, regs in enumerate((s.f,) if one else (s.f, s.g)):
        at = ea + k * n & M32
        if storing:
            if n == 4:
                s.store(at, narrowed(regs[d]), 4)
                continue
            low, high = {4: (0, 255), 5: (0, 65535), 6: (-128, 127), 7: (-32768, 32767)}[kind]
            x = double(regs[d])
            x = (high if x > 0 else low) if math.isinf(x) else math.trunc(Fraction(x) * Fraction(2) ** scale)
            s.store(at, min(max(x, low), high), n)
        elif n == 4:
            regs[d] = bits(single(s.load(at, 4)))
        else:
            v = s.load(at, n)
            regs[d] = bits(float(Fraction(signed(v, 8 * n) if kind >= 6 else v) / Fraction(2) ** scale))
    if not storing and one:
        s.g[d] = bits(1.0)


def paired(s, w, d, a, b, c, base):
    f, g, xo = s.f, s.g, w >> 1 & 0x3FF
    if xo & 63 in (6, 7, 38, 39):
        ea = (s.r[a] if xo & 32 else base) + s.r[b] & M32
        quantized(s, xo & 1, d, ea, w >> 10 & 1, w >> 7 & 7)
        if xo & 32:
            s.r[a] = ea
        return
    if xo == 1014:
        for i in range(32):
            s.store((base + s.r[b] & ~31) + i & M32, 0, 1)
        return
    if xo in (0, 32, 64, 96):
        regs = f if xo < 64 else g
        compared(s, d >> 2, double(regs[a]), double(regs[b]))
        return
    sign = 1 << 63
    both = {40: lambda: (f[b] ^ sign, g[b] ^ sign), 72: lambda: (f[b], g[b]), 136: lambda: (f[b] | sign, g[b] | sign),
            264: lambda: (f[b] & ~sign, g[b] & ~sign), 528: lambda: (f[a], f[b]), 560: lambda: (f[a], g[b]), 592: lambda: (g[a], f[b]),
            624: lambda: (g[a], g[b])}
    if xo in both:
        f[d], g[d] = both[xo]()
        if w & 1:
            s.field(1, s.fpscr >> 28)
        return
    s.free.add("fpscr")
    xo &= 31
    a0, a1, b0, b1, c0, c1 = (double(x) for x in (f[a], g[a], f[b], g[b], f[c], g[c]))
    if xo == 23:
        f[d], g[d] = f[c] if a0 >= 0 else f[b], g[c] if a1 >= 0 else g[b]
    elif xo == 10:
        f[d], g[d] = bits(plus(a0, b1, to_single)), g[c]
    elif xo == 11:
        f[d], g[d] = f[c], bits(plus(a0, b1, to_single))
    else:
        if xo in (12, 14):  # muls0, madds0
            c1 = c0
        if xo in (13, 15):
            c0 = c1
        xo = {12: 25, 13: 25, 14: 29, 15: 29}.get(xo, xo)
        f[d], g[d] = bits(arithmetic(xo, a0, b0, c0, to_single)), bits(arithmetic(xo, a1, b1, c1, to_single))
