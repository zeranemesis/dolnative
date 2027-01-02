"""Static recompiler: GameCube (Gekko) PowerPC -> C, one C function per guest function, direct calls.

No interpreter and no cycle counting: anything the translator cannot express natively is reported
here (and becomes ppc_fatal in the output) so the game function can be replaced by native code.

Usage: python recomp.py main.dol functions.map out_dir [--symbols symbols.txt]
  functions.map: "address size name" lines (tools/symbols_to_map.py)
  symbols.txt  : decomp-toolkit symbols, used for jumptable_* objects
"""
import argparse
import array
import bisect
import collections
import copy
import hashlib
import io
import itertools
import multiprocessing
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # disc.py
from collections import defaultdict

import pc
import saved_registers


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def mask(mb, me):
    if mb <= me:
        return (0xFFFFFFFF >> mb) & (0xFFFFFFFF << (31 - me)) & 0xFFFFFFFF
    return ((0xFFFFFFFF >> mb) | (0xFFFFFFFF << (31 - me))) & 0xFFFFFFFF


class Image:
    def __init__(self):
        self.segs = []  # (addr, bytes)
        self.base = self.size = 0  # the segment read last, as words

    def add(self, addr, data):
        self.segs.append((addr, data))
        self.sorted = None
        self.size = 0

    def word(self, addr):
        k = addr - self.base  # nearly always in the same segment as the last one
        if 0 <= k < self.size and not k & 3:
            return self.words[k >> 2]
        return self.find(addr)

    def find(self, addr):
        if not getattr(self, "sorted", None):  # thousands of segments with Camelot's modules: found by bisection
            self.sorted = sorted(self.segs, key=lambda s: s[0])
            self.bases = [b for b, _ in self.sorted]
            self.read = {}
        k = bisect.bisect_right(self.bases, addr) - 1  # segments do not overlap
        if k < 0 or addr >= self.bases[k] + len(self.sorted[k][1]) - 3:
            return None
        base, data = self.sorted[k]
        if (addr - base) & 3:
            return struct.unpack_from(">I", data, addr - base)[0]
        if k not in self.read:
            self.read[k] = array.array("I", bytes(data[:len(data) & ~3]))
            self.read[k].byteswap()
        self.base, self.size, self.words = base, len(data) & ~3, self.read[k]
        return self.words[(addr - base) >> 2]

    def span(self, start, end):
        """The words from start to end, None where there is none."""
        self.word(start)
        k = start - self.base
        if 0 <= k <= self.size - (end - start) and not k & 3:
            return self.words[k >> 2:(k + end - start + 3) >> 2]
        return [self.word(a) for a in range(start, end, 4)]


def load_dol(path):
    data = open(path, "rb").read()
    img = Image()
    offs = struct.unpack_from(">18I", data, 0)
    addrs = struct.unpack_from(">18I", data, 0x48)
    sizes = struct.unpack_from(">18I", data, 0x90)
    for i in range(18):
        if sizes[i]:
            img.add(addrs[i], data[offs[i]:offs[i] + sizes[i]])
    return img


def c_name(name, addr, used):
    n = "g_" + re.sub(r"[^A-Za-z0-9_]", "_", name)
    if n in used:
        n = f"{n}_{addr:08X}"
    used.add(n)
    return n


R = lambda n: f"c->r[{n}]"
RA0 = lambda n: "0" if n == 0 else f"c->r[{n}]"
F = lambda n: f"c->f[{n}].d"
FU = lambda n: f"c->f[{n}].u"
P1 = lambda n: f"c->ps1[{n}]"


class Unsupported(Exception):
    pass


class Func:
    def __init__(self, addr, size, name, cname):
        self.addr, self.end, self.name, self.cname = addr, addr + size, name, cname
        self.jump_targets = []
        self.labels = set()
        self.native = False  # replaced by a PPC_NATIVE in the runtime; the translation is kept as <cname>_orig
        self.entry = False   # code entered in the middle of another function (add_entry_points)
        self.resumed = ()    # where the functions it calls jump back into it (resumed_loops)
        self.resumes = False # an entry that is such a place
        self.native_reasons = set()
        self.errors = []
        self.module = 0    # REL module id (0: the DOL)
        self.section = 0   # REL section holding the code
        self.sec_vbase = 0 # virtual address of that section


Reloc = collections.namedtuple("Reloc", "type module section addend target")
R_ADDR32, R_ADDR16_LO, R_ADDR16_HI, R_ADDR16_HA, R_REL24 = 1, 4, 5, 6, 10


# opcodes whose C needs neither the place nor the function: not the branches, traps, system instructions and lis
ALONE = frozenset([4, 7, 8, 10, 11, 12, 13, 14, 20, 21, 23, *range(24, 30), *range(32, 58), 59, 60, 61, 63])


class Recompiler:
    def __init__(self, img, funcs, jumptables, setjmp_names=(), code_relocs=None, pointers=None):
        """jumptables: lists of target addresses; code_relocs: {instruction address: Reloc} (RELs); pointers: code_pointers()."""
        self.img = img
        self.trace = None  # regex: matching functions print their name on entry (--trace)
        self.setjmp_names = set(setjmp_names)
        self.same = {}  # instruction: its C (insn)
        self.code_relocs = code_relocs or {}
        self.funcs = funcs
        self.by_addr = {f.addr: f for f in funcs}
        # a game that reads the class of an FP result back with mcrfs (Monkey Ball's sqrt tests "positive normal" that way)
        # gets FPRF written after every scalar FP op; the others never read it
        self.fprf = any((w := img.word(a)) is not None and w >> 26 == 63 and (w >> 1) & 0x3FF == 64 and (w >> 18) & 7 in (3, 4)
                        for f in funcs for a in range(f.addr, f.end, 4))
        self.add_entry_points(funcs, jumptables, pointers or {})
        import bisect
        addrs = [f.addr for f in funcs]  # funcs are sorted by address
        targets = {}
        for entries in jumptables:
            if not entries or None in entries:
                continue
            # each case in every function holding it: an entry point's own function overlaps its host's end and
            # runs the same switch (Tennis's A/O/T); a table found among other code pointers may reach several
            for e in entries:
                i = bisect.bisect_right(addrs, e) - 1
                while i >= 0 and funcs[i].end > e:
                    targets.setdefault(id(funcs[i]), (funcs[i], set()))[1].add(e)
                    i -= 1
        for f, es in targets.values():
            f.jump_targets = sorted(set(f.jump_targets) | es)

    def add_entry_points(self, funcs, jumptables=(), pointers={}):
        """Code entered in the middle from another function (CodeWarrior's _savegpr_N / _restgpr_N,
        hand-written assembly) gets one extra C function per entry, translated from there to the end."""
        starts = sorted(self.by_addr)
        import bisect
        new = set()
        for f in funcs:
            for addr in range(f.addr, f.end, 4):
                w = self.img.word(addr)
                if w is None:
                    break
                if w >> 26 not in (16, 18):
                    continue
                t = self.branch_target(addr, w)
                inside_self = f.addr < t < f.end
                if t in self.by_addr or (inside_self and not w & 1) or t == addr + 4:
                    continue
                i = bisect.bisect_right(starts, t) - 1
                if i >= 0 and t < self.by_addr[starts[i]].end:
                    new.add((t, self.by_addr[starts[i]]))
        # a handler of a dispatch table right after another's bctr (the NES games of Zelda Collector's Edition): discovery
        # leaves it inside the function before, as it cannot tell it from the first case of a switch it does not know
        # (once one is known, the words around it too, wherever they point)
        cases = {t for table in jumptables for t in table}
        tables = [(base, ((k, t) for k, (t,) in enumerate(struct.iter_unpack(">I", bytes(seg[:len(seg) // 4 * 4]))) if t >> 24 in (0x80, 0x81)))
                  for base, seg in self.img.segs if base < REL_VBASE]
        for base, words in [*tables, (0, [(a, t) for a, t in pointers.items() if a - 1 not in pointers and a + 1 not in pointers])]:
            # (the same interpreter in a REL, Metroid Prime's NES game: pointers with no other beside them, fields of a table
            # of records. A switch's stand in a row: what its cases are was settled in rel_functions)
            inside = {}  # place of the word: (target, its function)
            for k, t in words:
                if t & 3 or t in self.by_addr or t in cases:
                    continue
                i = bisect.bisect_right(starts, t) - 1
                if i >= 0 and t < self.by_addr[starts[i]].end:
                    inside[k] = t, self.by_addr[starts[i]]
            i = bisect.bisect_right(starts, base) - 1
            code = i >= 0 and base < self.by_addr[starts[i]].end or base in self.by_addr
            sure = [k for k, (t, _) in inside.items() if self.img.word(t - 4) == 0x4E800420]
            new.update(inside[k] for k in sure)
            while sure and not code:
                k = sure.pop()
                near = [n for n in range(k - 16, k + 17) if n in inside and inside[n] not in new]
                new.update(inside[n] for n in near)
                sure += near
        self.add_entries(funcs, new)
        if self.resumed_loops(funcs):
            self.add_entries(funcs, self.built_handlers(funcs))
            # its other tables, in a row as a switch's (one handler for each register of the machine), are read by handlers
            # outside the function they lead to
            loops = {f.module for f in funcs if f.resumed} - {0}
            starts = sorted(self.by_addr)
            hosts = ((t, self.by_addr[starts[bisect.bisect_right(starts, t) - 1]]) for t in pointers.values()
                     if t not in self.by_addr and t >= starts[0])
            self.add_entries(funcs, [(t, h) for t, h in hosts if t < h.end and h.module in loops])
            self.resumed_loops(funcs)
            while back := set(self.jumps_back(funcs)):
                self.add_entries(funcs, back)
        funcs.sort(key=lambda f: f.addr)

    def built_handlers(self, funcs):
        """The handlers of such a loop whose address the code makes itself (lis, then ori or addi): (place, its function)"""
        starts = sorted(self.by_addr)
        for f in funcs:
            high = {}
            for addr in range(f.addr, f.end, 4) if not f.entry else ():
                w = self.img.word(addr) or 0
                op, d, a = w >> 26, w >> 21 & 31, w >> 16 & 31
                rel = self.code_relocs.get(addr)  # in a REL the two halves are still empty, the address is here
                if op == 15 and not a:
                    high[d] = w << 16 & 0xFFFFFFFF
                elif op in (14, 24) and (a if op == 14 else d) in high and (not rel or rel.target is not None):
                    t = rel.target if rel else high[a] + s16(w & 0xFFFF) if op == 14 else high[d] | w & 0xFFFF
                    i = bisect.bisect_right(starts, t) - 1
                    if t & 3 or t in self.by_addr or i < 0 or t >= self.by_addr[starts[i]].end:
                        continue
                    before = self.img.word(t - 4) or 0
                    if before in (0x4E800020, 0x4E800420) or before >> 26 == 18 and not before & 1:
                        yield t, self.by_addr[starts[i]]

    def jumps_back(self, funcs):
        """The places an entry's code jumps to before itself, inside its host: (place, host)"""
        starts = sorted(f.addr for f in funcs if not f.entry)
        for f in funcs:
            for addr in range(f.addr, f.end, 4) if f.entry and not f.resumes else ():
                w = self.img.word(addr)
                if w is None or w >> 26 not in (16, 18) or w & 1:
                    continue
                t = self.branch_target(addr, w)
                host = starts[bisect.bisect_right(starts, f.addr) - 1]
                if host < t < f.addr and t not in self.by_addr:
                    yield t, self.by_addr[host]

    def add_entries(self, funcs, new):
        """one more C function for each (place, function holding it), from there to that function's end"""
        used = {f.cname for f in funcs}
        for t, host in sorted(set(new), key=lambda x: x[0]):
            e = Func(t, host.end - t, f"{host.name}+0x{t - host.addr:X}", c_name(f"{host.name}_{t:08X}", t, used))
            e.entry = True
            for k in ("module", "section", "sec_vbase"):  # a REL's: its switches are on offsets too
                if hasattr(host, k):
                    setattr(e, k, getattr(host, k))
            funcs.append(e)
            self.by_addr[t] = e
        funcs.sort(key=lambda f: f.addr)

    def resumed_loops(self, funcs):
        """A dispatch loop (blrl) whose handlers, other functions, mostly end by a jump into the loop instead of a return
        (the 6502 of Zelda Collector's Edition's NES games). As calls, each one would start the loop again on top of the
        last: a jump there returns to the loop instead, with the place in lr."""
        jumps, calls = collections.Counter(), set()
        for f in funcs:
            for addr in range(f.addr, f.end, 4) if not f.entry else ():
                w = self.img.word(addr)
                if w is None or w >> 26 not in (16, 18):
                    continue
                e = self.by_addr.get(self.branch_target(addr, w))
                if e and e.entry and not f.addr <= e.addr < f.end:
                    jumps[e.addr] += 1
                    if w & 1:
                        calls.add(e.end)
        for f in funcs:
            words = [] if f.entry or f.end in calls else [self.img.word(a) for a in range(f.addr, f.end, 4)]
            if 0x4E800021 not in words or sum(w is not None and w & 0xFC0007FF == 0x4C000020 for w in words) != 1:
                continue
            at = [e for e in funcs if e.entry and f.addr < e.addr < f.end and jumps[e.addr]]
            if sum(jumps[e.addr] for e in at) >= 8:
                f.resumed = [e.addr for e in at]
                for e in at:
                    e.resumes = True
        return any(f.resumed for f in funcs)

    @staticmethod
    def resume(fn, back=None):
        """after a call (that returns to back) or a jump out of fn: where the callee asks to go on, if it does. A handler
        may also set lr itself to go to another one, by a blr"""
        fn.labels.update(fn.resumed)
        go = " switch (c->lr) { " + " ".join(f"case 0x{t:08X}u: goto L_{t:08X};" for t in fn.resumed) + " }" if fn.resumed else ""
        return f" while (c->lr != 0x{back:08X}u) {{{go} ppc_call_indirect(c, c->lr); }}" if go and back else go

    # ---- branches -------------------------------------------------------
    def branch_target(self, addr, w):
        rel = self.code_relocs.get(addr)
        if rel and rel.type == R_REL24:
            return rel.target
        if w >> 26 == 18:
            off = w & 0x03FFFFFC
            off = off - 0x04000000 if off & 0x02000000 else off
        else:
            off = s16(w & 0xFFFC)
        return (off if w & 2 else addr + off) & 0xFFFFFFFF

    def inline_save_restore(self, target):
        """Inline CodeWarrior's _savegpr/_restgpr/_savefpr/_restfpr helpers (pure stw/lwz/stfd/lfd + blr)."""
        if not hasattr(self, "_sr_cache"):
            self._sr_cache = {}
        if target in self._sr_cache:
            return self._sr_cache[target]
        g = self.by_addr.get(target)
        if not g or g.native or g.name in self.setjmp_names:
            self._sr_cache[target] = None
            return None
        ops = {32: "lwz", 36: "stw", 50: "lfd", 54: "stfd"}
        stmts = []
        a = target
        for _ in range(20):
            if a in self.code_relocs:
                stmts = None
                break
            w = self.img.word(a)
            if w is None:
                stmts = None
                break
            if w == 0x4E800020:  # blr
                break
            op = w >> 26
            ra = (w >> 16) & 31
            rd = (w >> 21) & 31
            if op not in ops or ra != 11 or rd < 14:
                stmts = None
                break
            simm = s16(w & 0xFFFF)
            stmts.append(self.memop(ops[op], rd, f"{R(ra)} + (uint32_t){simm}", None))
            a += 4
        else:
            stmts = None
        res = " ".join(stmts) if stmts else None
        self._sr_cache[target] = res
        return res

    def call(self, fn, target, addr):
        g = self.by_addr.get(target)
        if g and g.name in self.setjmp_names:
            # longjmp must come back here, in this C frame: a host setjmp at the call site (runtime/longjmp.c)
            return (f"c->lr = 0x{addr + 4:08X}u; {{ jmp_buf* hb = ppc_setjmp_slot(c, c->r[3]); "
                    f"if (setjmp(*hb)) ppc_setjmp_resumed(c); else {{ PPC_SETJMP_TAKEN(hb); {g.cname}(c); }} }}")
        if g:
            sr = self.inline_save_restore(target)
            if sr:
                return f"c->lr = 0x{addr + 4:08X}u; {sr}"
            # a hand-written subroutine may leave by its host's epilogue, straight to the host's caller (Star Fox
            # Adventures' modelAnimBuildJointMatrices): the frame is gone then, and this function is over too
            left = f" if (c->lr != 0x{addr + 4:08X}u) return;" if g.entry else ""
            return f"c->lr = 0x{addr + 4:08X}u; {g.cname}(c);{self.resume(fn, addr + 4)}{left}"
        if target == addr + 4:  # bl $+4 / bcl 20,31,$+4: reads its own address
            return f"c->lr = 0x{addr + 4:08X}u;"
        if any(lo <= target < hi for lo, hi in OVERLAYS):
            return f"c->lr = 0x{addr + 4:08X}u; ppc_call_indirect(c, 0x{target:08X}u);"
        raise Unsupported(f"call into the middle of a function 0x{target:08X}")

    def jump(self, fn, target):
        g = self.by_addr.get(target)
        if fn.addr <= target < fn.end and not (fn.entry and g and g.resumes):
            fn.labels.add(target)
            return f"goto L_{target:08X};"
        if g:
            sr = self.inline_save_restore(target)
            if sr:
                return f"{sr} return;"
            return f"{g.cname}(c);{self.resume(fn)} return;"
        if any(lo <= target < hi for lo, hi in OVERLAYS):
            return f"ppc_call_indirect(c, 0x{target:08X}u); return;"
        raise Unsupported(f"jump into the middle of a function 0x{target:08X}")

    @staticmethod
    def cond(bo, bi, allow_ctr=True):
        pre, parts = "", []
        if not bo & 4:
            if not allow_ctr:
                raise Unsupported("bcctr with CTR decrement")
            pre = "c->ctr--; "
            parts.append("c->ctr == 0" if bo & 2 else "c->ctr != 0")
        if not bo & 0x10:
            parts.append(f"cr_bit(c, {bi})" if bo & 8 else f"!cr_bit(c, {bi})")
        return pre, " && ".join(parts)

    def wrap(self, pre, cond, body):
        return f"{pre}if ({cond}) {{ {body} }}" if cond else pre + body

    # ---- one instruction ------------------------------------------------
    def reloc_field(self, addr, w):
        """A REL relocation on this instruction's 16-bit field: against the DOL its value is known and
        patched in now; against a REL it depends on where the game loaded it, so it becomes a C
        expression on the section's base (RB, filled by the OSLink native)."""
        rel = self.code_relocs.get(addr)
        if not rel or rel.type == R_REL24:
            return w, None
        if rel.type not in (R_ADDR16_LO, R_ADDR16_HI, R_ADDR16_HA):
            raise Unsupported(f"relocation type {rel.type} in code")
        if rel.module == 0:
            v = rel.addend
            f = {R_ADDR16_LO: v & 0xFFFF, R_ADDR16_HI: v >> 16, R_ADDR16_HA: ((v + 0x8000) >> 16) & 0xFFFF}[rel.type]
            return (w & 0xFFFF0000) | f, None
        t = f"(RB({rel.module}, {rel.section}) + 0x{rel.addend:X}u)"
        f = {R_ADDR16_LO: f"({t} & 0xFFFFu)", R_ADDR16_HI: f"({t} >> 16)",
             R_ADDR16_HA: f"((({t}) + 0x8000u) >> 16)"}[rel.type]
        return w, f

    def insn(self, fn, addr, w):
        """The C of one instruction. Most depend on their 32 bits alone, and the same ones come back all the time."""
        if addr in self.code_relocs:
            return self.translate(fn, addr, w)
        code = self.same.get(w)
        if code is None:
            code = self.translate(fn, addr, w)
            op = w >> 26
            if op in ALONE or op == 31 and (w >> 1) & 0x3FF not in (4, 83, 146, 339, 371, 467):  # (trap, msr, spr)
                self.same[w] = code
        return code

    def translate(self, fn, addr, w):
        w, field = self.reloc_field(addr, w)
        op = w >> 26
        d, a, b, cc = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31
        rc = w & 1
        imm, simm = w & 0xFFFF, s16(w & 0xFFFF)
        rec = lambda dst: f" cmp_s(c, 0, (int32_t){dst}, 0);" if rc else ""
        if field:
            lo = f"(uint32_t)(int16_t){field}"
            if op == 14:
                return f"{R(d)} = {RA0(a)} + {lo};"
            if op in (12, 13):  # addic[.] (TWW d_a_agbsw0::MoveCheck)
                out = f"{{ uint32_t s = {R(a)}; {R(d)} = s + {lo}; c->xer_ca = {R(d)} < s; }}"
                return out + (f" cmp_s(c, 0, (int32_t){R(d)}, 0);" if op == 13 else "")
            if op == 15:
                return f"{R(d)} = {RA0(a)} + ({field} << 16);"
            if op == 24:
                return f"{R(a)} = {R(d)} | {field};"
            if op not in (32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 48, 49, 50, 51, 52, 53, 54, 55):
                raise Unsupported(f"relocated field on opcode {op}")

        if op == 18:
            target = self.branch_target(addr, w)
            if w & 1:
                return self.call(fn, target, addr)
            return self.poll(fn, target, addr) + self.jump(fn, target)
        if op == 16:
            target = self.branch_target(addr, w)
            pre, cnd = self.cond(d, a)
            body = self.call(fn, target, addr) if w & 1 else self.jump(fn, target)
            if not w & 1:
                body = self.poll(fn, target, addr) + body
            return self.wrap(pre, cnd, body)
        if op == 19:
            xo = (w >> 1) & 0x3FF
            if xo == 16:  # bclr
                pre, cnd = self.cond(d, a)
                if w & 1:
                    body = f"{{ uint32_t t = c->lr; c->lr = 0x{addr + 4:08X}u; ppc_call_indirect(c, t);{self.resume(fn, addr + 4)} }}"
                else:
                    body = "ppc_catch_jump(c); return;" if getattr(fn, "catch_jump", False) else "return;"
                return self.wrap(pre, cnd, body)
            if xo == 528:  # bcctr
                pre, cnd = self.cond(d, a, allow_ctr=False)
                if w & 1:
                    body = f"c->lr = 0x{addr + 4:08X}u; ppc_call_indirect(c, c->ctr);{self.resume(fn, addr + 4)}"
                elif fn.jump_targets and fn.module:
                    # a REL's jump table holds addresses where the game loaded it: switch on the offset
                    cases = " ".join(f"case 0x{t - fn.sec_vbase:X}u: goto L_{t:08X};" for t in fn.jump_targets)
                    fn.labels.update(fn.jump_targets)
                    at = f"0x{OVERLAY_MAP[fn.module][0]:08X}u" if fn.module in OVERLAY_MAP else f"RB({fn.module}, {fn.section})"
                    body = (f"switch (c->ctr - {at}) {{ {cases} "  # an overlay: at its own address, never relocated
                            f"default: ppc_call_indirect(c, c->ctr); return; }}")
                elif fn.jump_targets:
                    cases = " ".join(f"case 0x{t:08X}u: goto L_{t:08X};" for t in fn.jump_targets)
                    fn.labels.update(fn.jump_targets)
                    body = f"switch (c->ctr) {{ {cases} default: ppc_call_indirect(c, c->ctr);{self.resume(fn)} return; }}"
                elif (saves := self.stack_switch(fn)) is not None and getattr(fn, "catch_pads", None):
                    # GCC's __sjthrow: it lands in a function that called this one, which it lets catch its own throws too
                    body = "c->lr = c->ctr; ppc_catch_jump(c); return;"
                elif saves is not None:
                    fn.stack_switch = True
                    body = f"ppc_stack_jump(c, c->ctr, {int(saves)}, entry_sp, entry_lr); return;"
                else:
                    body = f"ppc_call_indirect(c, c->ctr);{self.resume(fn)} return;"
                return self.wrap(pre, cnd, body)
            crops = {257: "{A} & {B}", 129: "{A} & ~{B}", 289: "~({A} ^ {B})", 225: "~({A} & {B})",
                     33: "~({A} | {B})", 449: "{A} | {B}", 417: "{A} | ~{B}", 193: "{A} ^ {B}"}
            if xo in crops:
                e = crops[xo].format(A=f"cr_bit(c, {a})", B=f"cr_bit(c, {b})")
                return f"cr_put(c, {d}, {e});"
            if xo == 0:
                return f"cr_set(c, {d >> 2}, (c->cr >> {28 - 4 * (a >> 2)}) & 0xF);"
            if xo in (150,):
                return "/* isync */"
            if xo == 50:
                fn.native_reasons.add("rfi")
                return f'ppc_fatal(c, 0x{addr:08X}u, "rfi"); return;'
            raise Unsupported(f"op19 xo {xo}")

        if op == 14:
            return f"{R(d)} = {RA0(a)} + {simm}u;" if simm >= 0 else f"{R(d)} = {RA0(a)} - {-simm}u;"
        if op == 15:
            if imm in (0xCC00, 0xCC01, 0xCD00, 0xCD80, 0xCC00):
                fn.native_reasons.add("hardware register")
            return f"{R(d)} = {RA0(a)} + 0x{(imm << 16) & 0xFFFFFFFF:08X}u;"
        if op == 12 or op == 13:
            out = f"{{ uint32_t s = {R(a)}; {R(d)} = s + (uint32_t){simm}; c->xer_ca = {R(d)} < s; }}"
            return out + (f" cmp_s(c, 0, (int32_t){R(d)}, 0);" if op == 13 else "")
        if op == 8:
            return f"{{ uint32_t s = {R(a)}; {R(d)} = (uint32_t){simm} - s; c->xer_ca = (uint32_t){simm} >= s; }}"
        if op == 7:
            return f"{R(d)} = {R(a)} * (uint32_t){simm};"
        if op == 11:
            return f"cmp_s(c, {d >> 2}, (int32_t){R(a)}, {simm});"
        if op == 10:
            return f"cmp_u(c, {d >> 2}, {R(a)}, 0x{imm:X}u);"
        if op in (24, 25, 26, 27, 28, 29):
            sh = 16 if op in (25, 27, 29) else 0
            k = (imm << sh) & 0xFFFFFFFF
            o = {24: "|", 25: "|", 26: "^", 27: "^", 28: "&", 29: "&"}[op]
            if op in (24, 25) and k == 0 and d == a:
                return "/* nop */"
            out = f"{R(a)} = {R(d)} {o} 0x{k:08X}u;"
            return out + (f" cmp_s(c, 0, (int32_t){R(a)}, 0);" if op in (28, 29) else "")
        if op in (20, 21, 23):
            mb, me = (w >> 6) & 31, (w >> 1) & 31
            m = mask(mb, me)
            n = b if op != 23 else f"{R(b)}"
            rot = f"rotl32({R(d)}, {n})"
            if op == 20:
                out = f"{R(a)} = ({rot} & 0x{m:08X}u) | ({R(a)} & 0x{(~m) & 0xFFFFFFFF:08X}u);"
            else:
                out = f"{R(a)} = {rot} & 0x{m:08X}u;"
            return out + rec(R(a))
        if op == 3:
            return self.trap(fn, addr, d, R(a), f"{simm}")
        if op == 17:  # the SDK's only system call (__OSSystemCall) syncs the pipeline: nothing to do here
            return "/* sc */"

        mem = {32: ("lwz", 0), 33: ("lwz", 1), 34: ("lbz", 0), 35: ("lbz", 1), 40: ("lhz", 0), 41: ("lhz", 1),
               42: ("lha", 0), 43: ("lha", 1), 36: ("stw", 0), 37: ("stw", 1), 38: ("stb", 0), 39: ("stb", 1),
               44: ("sth", 0), 45: ("sth", 1), 48: ("lfs", 0), 49: ("lfs", 1), 50: ("lfd", 0), 51: ("lfd", 1),
               52: ("stfs", 0), 53: ("stfs", 1), 54: ("stfd", 0), 55: ("stfd", 1)}
        if op in mem:
            kind, upd = mem[op]
            off = f"(uint32_t)(int16_t){field}" if field else f"(uint32_t){simm}"
            ea = f"{RA0(a)} + {off}" if not upd else f"{R(a)} + {off}"
            return self.memop(kind, d, ea, a if upd else None)
        if op == 46:
            return f"{{ uint32_t ea = {RA0(a)} + (uint32_t){simm}; for (int i = {d}; i < 32; i++, ea += 4) c->r[i] = ld32(ea); }}"
        if op == 47:
            return f"{{ uint32_t ea = {RA0(a)} + (uint32_t){simm}; for (int i = {d}; i < 32; i++, ea += 4) st32(ea, c->r[i]); }}"
        if op in (56, 57, 60, 61):
            off = w & 0xFFF
            off = off - 0x1000 if off & 0x800 else off
            wbit, i = (w >> 15) & 1, (w >> 12) & 7
            base = RA0(a) if op in (56, 60) else R(a)
            fnc = "psq_l" if op in (56, 57) else "psq_st"
            out = f"{{ uint32_t ea = {base} + (uint32_t){off}; {fnc}(c, {d}, ea, {wbit}, {i});"
            return out + (f" {R(a)} = ea; }}" if op in (57, 61) else " }")
        if op == 31:
            return self.op31(fn, addr, w, d, a, b, rc, rec)
        if op == 59:
            return self.op59(w, d, a, b, cc, rc)
        if op == 63:
            return self.op63(fn, w, d, a, b, cc, rc)
        if op == 4:
            return self.op4(w, d, a, b, cc, rc)
        if w == 0:
            return f'ppc_fatal(c, 0x{addr:08X}u, "zero word"); return;'
        raise Unsupported(f"opcode {op}")

    def trap(self, fn, addr, to, ra, rb):
        if to == 31:
            return f'ppc_fatal(c, 0x{addr:08X}u, "trap"); return;'
        conds = []
        if to & 16: conds.append(f"(int32_t){ra} < (int32_t)({rb})")
        if to & 8: conds.append(f"(int32_t){ra} > (int32_t)({rb})")
        if to & 4: conds.append(f"{ra} == (uint32_t)({rb})")
        if to & 2: conds.append(f"{ra} < (uint32_t)({rb})")
        if to & 1: conds.append(f"{ra} > (uint32_t)({rb})")
        if not conds:
            return "/* trap never */"
        return f'if ({" || ".join(conds)}) {{ ppc_fatal(c, 0x{addr:08X}u, "trap"); return; }}'

    def memop(self, kind, d, ea, upd):
        loads = {"lwz": f"{R(d)} = ld32(ea);", "lbz": f"{R(d)} = ld8(ea);", "lhz": f"{R(d)} = ld16(ea);",
                 "lha": f"{R(d)} = (uint32_t)(int16_t)ld16(ea);",
                 "lfs": f"{F(d)} = u2f(ld32(ea)); {P1(d)} = {F(d)};", "lfd": f"{FU(d)} = ld64(ea);",
                 "stw": f"st32(ea, {R(d)});", "stb": f"st8(ea, (uint8_t){R(d)});",
                 "sth": f"st16(ea, (uint16_t){R(d)});", "stfs": f"st32(ea, f2u((float){F(d)}));",
                 "stfd": f"st64(ea, {FU(d)});", "stfiwx": f"st32(ea, (uint32_t){FU(d)});",
                 "lwbrx": f"{R(d)} = __builtin_bswap32(ld32(ea));", "lhbrx": f"{R(d)} = __builtin_bswap16(ld16(ea));",
                 "stwbrx": f"st32(ea, __builtin_bswap32({R(d)}));", "sthbrx": f"st16(ea, __builtin_bswap16((uint16_t){R(d)}));"}
        # store with update where d == a must store the old base: compute everything from ea first
        return f"{{ uint32_t ea = {ea}; {loads[kind]}" + (f" {R(upd)} = ea; }}" if upd is not None else " }")

    def op31(self, fn, addr, w, d, a, b, rc, rec):
        xo = (w >> 1) & 0x3FF
        xo9 = (w >> 1) & 0x1FF
        A, B, D = R(a), R(b), R(d)
        idx = {23: ("lwz", 0), 55: ("lwz", 1), 87: ("lbz", 0), 119: ("lbz", 1), 279: ("lhz", 0), 311: ("lhz", 1),
               343: ("lha", 0), 375: ("lha", 1), 151: ("stw", 0), 183: ("stw", 1), 215: ("stb", 0), 247: ("stb", 1),
               407: ("sth", 0), 439: ("sth", 1), 535: ("lfs", 0), 567: ("lfs", 1), 599: ("lfd", 0), 631: ("lfd", 1),
               663: ("stfs", 0), 695: ("stfs", 1), 727: ("stfd", 0), 759: ("stfd", 1), 983: ("stfiwx", 0),
               534: ("lwbrx", 0), 790: ("lhbrx", 0), 662: ("stwbrx", 0), 918: ("sthbrx", 0)}
        if xo in idx:
            kind, upd = idx[xo]
            return self.memop(kind, d, f"{RA0(a) if not upd else A} + {B}", a if upd else None)
        if xo == 20:
            return f"{D} = ld32({RA0(a)} + {B});"
        if xo == 150:  # stwcx.: no other CPU can break the reservation
            return f"st32({RA0(a)} + {B}, {D}); cr_set(c, 0, 2u | c->xer_so);"
        logic = {28: "{S} & {B}", 60: "{S} & ~{B}", 124: "~({S} | {B})", 284: "~({S} ^ {B})", 316: "{S} ^ {B}",
                 412: "{S} | ~{B}", 444: "{S} | {B}", 476: "~({S} & {B})"}
        if xo in logic:
            if xo == 444 and d == b and not rc:
                return f"{A} = {D};" if a != d else "/* mr */"
            return f"{A} = {logic[xo].format(S=D, B=B)};" + rec(A)
        if xo == 24:
            return f"{{ uint32_t n = {B} & 63; {A} = n > 31 ? 0 : {D} << n; }}" + rec(A)
        if xo == 536:
            return f"{{ uint32_t n = {B} & 63; {A} = n > 31 ? 0 : {D} >> n; }}" + rec(A)
        if xo == 792:
            return (f"{{ uint32_t n = {B} & 63; int32_t s = (int32_t){D}; "
                    f"if (n > 31) {{ {A} = (uint32_t)(s >> 31); c->xer_ca = s < 0; }} "
                    f"else {{ {A} = (uint32_t)(s >> n); c->xer_ca = s < 0 && n && (s & ((1u << n) - 1)); }} }}") + rec(A)
        if xo == 824:
            m = (1 << b) - 1
            return (f"{{ int32_t s = (int32_t){D}; {A} = (uint32_t)(s >> {b}); "
                    f"c->xer_ca = s < 0 && (s & 0x{m:X}); }}") + rec(A)
        if xo == 26:
            return f"{A} = {D} ? (uint32_t)__builtin_clz({D}) : 32;" + rec(A)
        if xo == 922:
            return f"{A} = (uint32_t)(int16_t){D};" + rec(A)
        if xo == 954:
            return f"{A} = (uint32_t)(int8_t){D};" + rec(A)
        if xo == 0:
            return f"cmp_s(c, {d >> 2}, (int32_t){A}, (int32_t){B});"
        if xo == 32:
            return f"cmp_u(c, {d >> 2}, {A}, {B});"
        if xo == 4:
            return self.trap(fn, addr, d, A, B)
        if xo == 19:
            return f"{D} = c->cr;"
        if xo == 144:
            crm = (w >> 12) & 0xFF
            m = 0
            for i in range(8):
                if crm & (0x80 >> i):
                    m |= 0xF << (28 - 4 * i)
            return f"c->cr = (c->cr & 0x{(~m) & 0xFFFFFFFF:08X}u) | ({D} & 0x{m:08X}u);"
        if xo == 512:
            return f"cr_set(c, {d >> 2}, (c->xer_so << 3) | (c->xer_ca << 1)); c->xer_so = 0; c->xer_ca = 0;"
        if xo in (339, 467, 371):
            spr = a | (b << 5)
            return self.spr(fn, addr, xo, spr, d)
        if xo == 83:
            fn.native_reasons.add("msr")
            return f"{D} = c->msr;"
        if xo == 146:
            fn.native_reasons.add("msr")
            return f"c->msr = {D};"
        if xo == 595:
            return f"{D} = c->sr[{a & 15}];"
        if xo == 210:
            return f"c->sr[{a & 15}] = {D};"
        if xo == 242:  # mtsrin: the segment by rB's top 4 bits (F-Zero GX's page table set-up)
            return f"c->sr[{B} >> 28] = {D};"
        if xo == 659:  # mfsrin
            return f"{D} = c->sr[{B} >> 28];"
        if xo in (54, 86, 470, 982, 278, 246, 598, 854, 306, 566):  # 566 tlbsync, as tlbie (306): the host maps memory
            return "/* cache/sync: no meaning natively */"
        if xo == 1014:
            return f"memset(ppc_host(({RA0(a)} + {B}) & ~31u), 0, 32);"
        if xo in (597, 725):  # lswi, stswi: each register named (saved_registers.py looks for them)
            code = f"uint32_t ea = {RA0(a)};"
            for at in range(0, b or 32, 4):
                r, size = f"c->r[{(d + at // 4) & 31}]", min(4, (b or 32) - at)
                if size == 4:
                    code += f" {r} = ld32(ea + {at});" if xo == 597 else f" st32(ea + {at}, {r});"
                elif xo == 597:
                    code += f" {r} = " + " | ".join(f"(uint32_t)ld8(ea + {at + i}) << {24 - 8 * i}" for i in range(size)) + ";"
                else:
                    code += "".join(f" st8(ea + {at + i}, (uint8_t)({r} >> {24 - 8 * i}));" for i in range(size))
            return "{ " + code + " }"
        if (w >> 10) & 1 and xo9 in (266, 10, 138, 234, 202, 491, 459, 235, 104, 40, 8, 136, 232, 200):
            raise Unsupported(f"overflow form xo {xo9}")
        arith = {
            266: f"{D} = {A} + {B};",
            40: f"{D} = {B} - {A};",
            104: f"{D} = 0u - {A};",
            235: f"{D} = {A} * {B};",
            75: f"{D} = (uint32_t)(((int64_t)(int32_t){A} * (int32_t){B}) >> 32);",
            11: f"{D} = (uint32_t)(((uint64_t){A} * {B}) >> 32);",
            491: (f"{{ int32_t x = (int32_t){A}, y = (int32_t){B}; "
                  f"{D} = (y == 0 || (x == INT32_MIN && y == -1)) ? (x < 0 ? 0xFFFFFFFFu : 0u) : (uint32_t)(x / y); }}"),
            459: f"{{ uint32_t y = {B}; {D} = y ? {A} / y : 0; }}",
            10: f"{{ uint64_t t = (uint64_t){A} + {B}; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
            138: f"{{ uint64_t t = (uint64_t){A} + {B} + c->xer_ca; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
            8: f"{{ uint64_t t = (uint64_t)(uint32_t)~{A} + {B} + 1; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
            136: f"{{ uint64_t t = (uint64_t)(uint32_t)~{A} + {B} + c->xer_ca; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
            202: f"{{ uint64_t t = (uint64_t){A} + c->xer_ca; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
            234: f"{{ uint64_t t = (uint64_t){A} + c->xer_ca + 0xFFFFFFFFu; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
            200: f"{{ uint64_t t = (uint64_t)(uint32_t)~{A} + c->xer_ca; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
            232: f"{{ uint64_t t = (uint64_t)(uint32_t)~{A} + c->xer_ca + 0xFFFFFFFFu; {D} = (uint32_t)t; c->xer_ca = (uint32_t)(t >> 32); }}",
        }
        if xo9 in arith and not (w >> 10) & 1:
            return arith[xo9] + rec(D)
        raise Unsupported(f"op31 xo {xo}")

    def spr(self, fn, addr, xo, spr, d):
        D = R(d)
        named = {8: "c->lr", 9: "c->ctr"}
        if xo == 371 or spr in (268, 269):
            if xo == 467:
                return f"ppc_sprs[{spr}] = {D}; /* timebase write ignored */"
            tb = 269 if (xo == 371 and spr == 269) or (xo == 339 and spr == 269) else 268
            return f"{D} = (uint32_t)(ppc_timebase(c) >> {32 if tb == 269 else 0});"
        if spr == 1:
            if xo == 339:
                return f"{D} = (c->xer_so << 31) | (c->xer_ca << 29) | (c->spr[1] & 0x7F);"
            return f"c->xer_so = {D} >> 31; c->xer_ca = ({D} >> 29) & 1; c->spr[1] = {D} & 0x7F;"
        if 912 <= spr <= 919:
            reg = f"c->gqr[{spr - 912}]"
        elif spr in named:
            reg = named[spr]
        else:
            fn.native_reasons.add(f"spr {spr}")
            reg = f"ppc_sprs[{spr}]"  # CPU-wide (HID, WPAR, DMA...), not part of a thread
        if spr == 923 and xo == 467:  # the locked cache's DMA, started by its T bit
            return f"{reg} = {D}; ppc_lc_dma();"
        return f"{D} = {reg};" if xo == 339 else f"{reg} = {D};"

    def set_fprf(self, d, single):
        return f" c->fpscr = fprf(c->fpscr, {F(d)}, {single});" if self.fprf else ""

    def fp_rec(self, rc):
        return " cr_set(c, 1, (c->fpscr >> 28) & 0xF);" if rc else ""

    def op59(self, w, d, a, b, cc, rc):
        xo = (w >> 1) & 31
        A, B, C = F(a), F(b), F(cc)
        e = {18: f"{A} / {B}", 20: f"{A} - {B}", 21: f"{A} + {B}", 24: f"fres({B})", 25: f"{A} * {C}",
             28: f"fma({A}, {C}, -{B})", 29: f"fma({A}, {C}, {B})",
             30: f"-fma({A}, {C}, -{B})", 31: f"-fma({A}, {C}, {B})"}.get(xo)
        if e is None:
            raise Unsupported(f"op59 xo {xo}")
        return f"{F(d)} = rs({e}); {P1(d)} = {F(d)};" + self.set_fprf(d, 1) + self.fp_rec(rc)

    def op63(self, fn, w, d, a, b, cc, rc):
        xo5 = (w >> 1) & 31
        A, B, C, D = F(a), F(b), F(cc), F(d)
        if xo5 >= 18:
            e = {18: f"{A} / {B}", 20: f"{A} - {B}", 21: f"{A} + {B}", 23: f"fsel({A}, {C}, {B})",
                 25: f"{A} * {C}", 26: f"frsqrte({B})", 28: f"fma({A}, {C}, -{B})", 29: f"fma({A}, {C}, {B})",
                 30: f"-fma({A}, {C}, -{B})", 31: f"-fma({A}, {C}, {B})"}.get(xo5)
            if e is None:
                raise Unsupported(f"op63 xo5 {xo5}")
            return f"{D} = {e};" + (self.set_fprf(d, 0) if xo5 != 23 else "") + self.fp_rec(rc)
        xo = (w >> 1) & 0x3FF
        if xo in (0, 32):
            return f"cmp_f(c, {d >> 2}, {A}, {B});"
        simple = {12: f"{D} = rs({B}); {P1(d)} = {D};", 14: f"{FU(d)} = fctiw({B}, 0);",
                  15: f"{FU(d)} = fctiw({B}, 1);", 40: f"{D} = -{B};", 72: f"{FU(d)} = {FU(b)};",
                  136: f"{D} = -fabs({B});", 264: f"{D} = fabs({B});", 583: f"{FU(d)} = c->fpscr;"}
        if xo in simple:
            return simple[xo] + (self.set_fprf(d, 1) if xo == 12 else "") + self.fp_rec(rc)
        # FPSCR writes: rounding mode / exception enables are not applied to the host (shortcut: default rounding only)
        if xo == 711:
            fm = (w >> 17) & 0xFF
            m = 0
            for i in range(8):
                if fm & (0x80 >> i):
                    m |= 0xF << (28 - 4 * i)
            return f"c->fpscr = (c->fpscr & 0x{(~m) & 0xFFFFFFFF:08X}u) | ((uint32_t){FU(b)} & 0x{m:08X}u);"
        if xo == 38:
            return f"c->fpscr |= 1u << {31 - d};"
        if xo == 70:
            return f"c->fpscr &= ~(1u << {31 - d});"
        if xo == 134:
            u = (w >> 12) & 15
            sh = 28 - 4 * (d >> 2)
            return f"c->fpscr = (c->fpscr & ~(0xFu << {sh})) | ({u}u << {sh});"
        if xo == 64:
            sh = 28 - 4 * (a >> 2)
            return f"cr_set(c, {d >> 2}, (c->fpscr >> {sh}) & 0xF);"
        raise Unsupported(f"op63 xo {xo}")

    def op4(self, w, d, a, b, cc, rc):
        xo5 = (w >> 1) & 31
        A0, B0, C0 = F(a), F(b), F(cc)
        A1, B1, C1 = P1(a), P1(b), P1(cc)

        def pair(e0, e1, single=True):
            r = "rs" if single else ""
            return f"{{ double t0 = {r}({e0}), t1 = {r}({e1}); {F(d)} = t0; {P1(d)} = t1; }}"

        if xo5 >= 10 and xo5 not in (16, 17, 19, 22, 27):
            e = {
                10: (f"{A0} + {B1}", C1, "s0"), 11: (C0, f"{A0} + {B1}", "s1"),
                12: (f"{A0} * {C0}", f"{A1} * {C0}", ""), 13: (f"{A0} * {C1}", f"{A1} * {C1}", ""),
                14: (f"fma({A0}, {C0}, {B0})", f"fma({A1}, {C0}, {B1})", ""),
                15: (f"fma({A0}, {C1}, {B0})", f"fma({A1}, {C1}, {B1})", ""),
                18: (f"{A0} / {B0}", f"{A1} / {B1}", ""), 20: (f"{A0} - {B0}", f"{A1} - {B1}", ""),
                21: (f"{A0} + {B0}", f"{A1} + {B1}", ""), 23: (f"fsel({A0}, {C0}, {B0})", f"fsel({A1}, {C1}, {B1})", "x"),
                24: (f"fres({B0})", f"fres({B1})", ""), 25: (f"{A0} * {C0}", f"{A1} * {C1}", ""),
                26: (f"frsqrte({B0})", f"frsqrte({B1})", ""),
                28: (f"fma({A0}, {C0}, -{B0})", f"fma({A1}, {C1}, -{B1})", ""),
                29: (f"fma({A0}, {C0}, {B0})", f"fma({A1}, {C1}, {B1})", ""),
                30: (f"-fma({A0}, {C0}, -{B0})", f"-fma({A1}, {C1}, -{B1})", ""),
                31: (f"-fma({A0}, {C0}, {B0})", f"-fma({A1}, {C1}, {B1})", ""),
            }[xo5]
            if e[2] == "s0":
                return f"{{ double t0 = rs({e[0]}), t1 = {e[1]}; {F(d)} = t0; {P1(d)} = t1; }}" + self.fp_rec(rc)
            if e[2] == "s1":
                return f"{{ double t0 = {e[0]}, t1 = rs({e[1]}); {F(d)} = t0; {P1(d)} = t1; }}" + self.fp_rec(rc)
            return pair(e[0], e[1], e[2] != "x") + self.fp_rec(rc)
        xo = (w >> 1) & 0x3FF
        moves = {40: (f"-{B0}", f"-{B1}"), 72: (B0, B1), 136: (f"-fabs({B0})", f"-fabs({B1})"),
                 264: (f"fabs({B0})", f"fabs({B1})"), 528: (A0, B0), 560: (A0, B1), 592: (A1, B0), 624: (A1, B1)}
        if xo in moves:
            return pair(*moves[xo], single=False) + self.fp_rec(rc)
        if xo in (0, 32):
            return f"cmp_f(c, {d >> 2}, {A0}, {B0});"
        if xo in (64, 96):
            return f"cmp_f(c, {d >> 2}, {A1}, {B1});"
        if xo == 1014:
            return f"memset(ppc_host(({RA0(a)} + {R(b)}) & ~31u), 0, 32);"
        xo6 = (w >> 1) & 0x3F
        if xo6 in (6, 7, 38, 39):
            wbit, i = (w >> 10) & 1, (w >> 7) & 7
            base = RA0(a) if xo6 in (6, 7) else R(a)
            fnc = "psq_l" if xo6 in (6, 38) else "psq_st"
            out = f"{{ uint32_t ea = {base} + {R(b)}; {fnc}(c, {d}, ea, {wbit}, {i});"
            return out + (f" {R(a)} = ea; }}" if xo6 in (38, 39) else " }")
        raise Unsupported(f"op4 xo {xo}")

    # ---- register writes the game inlined into the GX pipe --------------
    def pipe_commands(self, fn):
        """{address: C} for the stores of whole CP (0x08 reg value), XF (0x10 n-1 addr values) and CALL_DL (0x40 addr size)
        commands written
        to 0xCC008000 in a straight line, with the opcode, register and address bytes constant (li / lis / addi):
        they become gx_pipe_cp / gx_pipe_xf calls (GX calls), the header stores nothing. Anything else (a command
        cut by a label or a call, vertex data) stays a pipe store."""
        out, consts, pending = {}, {}, []
        STORES = {38: 1, 44: 2, 36: 4}  # stb sth stw (update forms are left alone)
        if not any(w is not None and w & 0xFFFF == 0x8000 and w >> 26 in STORES for w in self.img.span(fn.addr, fn.end)):
            return out

        def flush():
            pending.clear()

        def match():
            """True while the pending stores can still be a command (or one was just taken)."""
            v0 = pending[0][3]
            if pending[0][1] != 1 or v0 not in (0x08, 0x10, 0x40):
                return False
            if len(pending) == 1:
                return True
            if v0 == 0x40:  # CALL_DL: physical address, size
                if pending[-1][1] != 4:
                    return False
                if len(pending) == 3:
                    out[pending[0][0]] = "/* pipe: CALL_DL */"
                    out[pending[1][0]] = f"gx_pipe_dl_addr = {R(pending[1][2])};"
                    out[pending[2][0]] = f"gx_pipe_call_dl(gx_pipe_dl_addr, {R(pending[2][2])});"
                    flush()
                return True
            if v0 == 0x08:
                if len(pending) == 2:
                    return pending[1][1] == 1 and pending[1][3] is not None
                (_, _, _, reg), (a2, s2, r2, _) = pending[1], pending[2]
                if s2 != 4:
                    return False
                for a1, *_ in pending[:2]:
                    out[a1] = f"/* pipe: CP 0x{reg:02X} */"
                out[a2] = f"gx_pipe_cp(0x{reg:02X}u, {R(r2)});"
                flush()
                return True
            if len(pending) in (2, 3):
                return pending[-1][1] == 2 and pending[-1][3] is not None
            n, addr = pending[1][3] + 1, pending[2][3]
            if pending[-1][1] != 4:
                return False
            if len(pending) - 3 == n:  # whole: replaced only now, a cut command keeps all its stores
                for a3, *_ in pending[:3]:
                    out[a3] = f"/* pipe: XF 0x{addr:04X} */"
                for i, (a4, _, r4, _) in enumerate(pending[3:]):
                    out[a4] = f"gx_pipe_xf(0x{addr + i:04X}u, {R(r4)});"
                flush()
            return True

        def add(store):
            pending.append(store)
            if pending and not match():  # not a command: the last store may begin the next one
                del pending[:-1]
                if not match():
                    flush()

        for addr in range(fn.addr, fn.end, 4):
            w = self.img.word(addr)
            if w is None:
                break
            if addr in fn.labels or addr in self.code_relocs:
                consts.clear()
                flush()
            op = w >> 26
            d, a = (w >> 21) & 31, (w >> 16) & 31
            simm = s16(w & 0xFFFF)
            if op in STORES and consts.get(a) == 0xCC010000 and simm == -0x8000:
                add((addr, STORES[op], d, consts.get(d)))
                continue
            if op in (52, 53, 54, 55) and consts.get(a) == 0xCC010000:  # floats: data, not a register write
                flush()
                continue
            if op in STORES or op in (52, 53, 54, 55) or op == 11 or op == 10:  # other stores, compares: nothing written
                continue
            if op == 14:  # addi / li
                v = simm if a == 0 else (consts[a] + simm if a in consts else None)
            elif op == 15:  # addis / lis
                v = (w & 0xFFFF) << 16 if a == 0 else (consts[a] + ((w & 0xFFFF) << 16) if a in consts else None)
            else:
                v = None
            if op in (14, 15):
                if v is None:
                    consts.pop(d, None)
                else:
                    consts[d] = v & 0xFFFFFFFF
                continue
            if op in (16, 18, 19):  # a command never spans a branch; a call leaves only r1, r2 and r13-r31 known
                flush()
                if w & 1:
                    for r in [0] + list(range(3, 13)):
                        consts.pop(r, None)
                continue
            # anything else may write rD or rA (and a pipe store in between keeps its place: no reordering)
            consts.pop(d, None)
            consts.pop(a, None)
        # a command left unfinished at the end keeps its stores (only finished ones are in out)
        return out

    def branch_targets_in(self, fn):
        """where the branches of fn (and its switch tables) can land"""
        out = list(fn.jump_targets)
        for a in range(fn.addr, fn.end, 4):
            w = self.img.word(a)
            if w is not None and w >> 26 in (16, 18):
                out.append(self.branch_target(a, w))
        return out

    # ---- waits for an interrupt ------------------------------------------
    WAIT_CALLS = {"OSYieldThread", "VIGetRetraceCount", "DVDGetCommandBlockStatus", "DVDGetDriveStatus",
                  "CARDGetResultCode", "GXReadDrawSync", "ARGetDMAStatus", "AIGetDMABytesLeft"}

    def poll(self, fn, target, addr):
        """what a branch back does before it jumps: a loop that calls functions may be waiting, through them, for
        what an interrupt changes"""
        if self.is_spin(fn, target, addr) or self.is_tick_wait(target, addr):
            return "ppc_spin(c); "
        if fn.addr <= target <= addr and self.img.word(addr) is not None and self.img.word(addr) >> 26 == 18 \
                and not self.img.word(addr) & 1 and self.endless(fn) and not self.leaves(target, addr):
            return "{ static long long seen_[2]; ppc_idle(c, seen_); } "  # a pass with no wait in it waits for an interrupt
        calls = lambda w: w is not None and (w & 0xFC000001 == 0x48000001 or w & 0xFC0007FF in (0x4C000421, 0x4C000021))  # noqa: E731
        if fn.addr <= target <= addr and any(calls(self.img.word(a)) for a in range(target, addr, 4)):
            return "PPC_POLL(c); "
        if fn.addr <= target <= addr and (not any(self.stores(self.img.word(a)) for a in range(target, addr + 4, 4))
                                          or self.is_spin(fn, target, addr, constants=True)):
            return "{ static long long seen_[2]; ppc_loop(c, seen_); } "  # ends only when an interrupt writes what it reads
        return ""

    def is_tick_wait(self, target, addr):
        """Soulcalibur II's wait for the next frame: it draws random numbers until a volatile s8 counter, read through a
        copy on the stack, moves: bl, lbz, stb (r1), lbz (r1), extsb, cmpw with a saved register, beq back. It kept a core busy"""
        if addr - target != 24:  # (a branch back to another module of Mario Golf: hundreds of MB to read)
            return False
        w = [self.img.word(a) for a in range(target, addr + 4, 4)]
        return None not in w and (
            w[0] & 0xFC000003 == 0x48000001 and w[1] >> 26 == 34 and (w[1] >> 16) & 31 >= 14
            and w[2] >> 16 == 0x9801 and w[3] >> 16 == 0x8801 and w[2] & 0xFFFF == w[3] & 0xFFFF
            and w[4] == 0x7C000774 and w[5] & 0xFFFF07FF == 0x7C000000 and (w[5] >> 11) & 31 >= 14 and w[6] >> 16 == 0x4182)

    def leaves(self, start, end):
        """a loop with a way out: work inside the endless one (Mario Superstar Baseball's list of what to draw, taken for
        a wait, slept at each object: 20 images a second)"""
        words = ((a, self.img.word(a)) for a in range(start, end, 4))
        return any(w is not None and w >> 26 in (16, 18) and not w & 1 and not start <= self.branch_target(a, w) <= end
                   for a, w in words)

    @staticmethod
    def stores(w):
        """an instruction that may write memory (or one not known: paired singles' indexed forms, op 4)"""
        if w is None:
            return True
        op = w >> 26
        return op in (4, 36, 37, 38, 39, 44, 45, 47, 52, 53, 54, 55, 60, 61) or op == 31 and (w >> 1) & 0x3FF in (
            150, 151, 183, 215, 247, 407, 439, 661, 662, 663, 695, 725, 727, 759, 918, 983, 1014)

    def endless(self, fn):
        """a function that never returns (no blr, no bctr): a thread's main loop, as Sonic Mega Collection's task loop that
        polls without waiting, which the console's interrupts break into"""
        return not any(w is not None and w >> 26 == 19 and (w >> 1) & 0x3FF in (16, 528) and not w & 1
                       for w in (self.img.word(a) for a in range(fn.addr, fn.end, 4)))

    def stack_switch(self, fn):
        """A game's own coroutines (Sonic Adventure's njSwitchTask): the function takes r1 from a task's
        structure and leaves by bctr. None if it is not one, else whether it saves the stack it leaves."""
        words = [self.img.word(a) for a in range(fn.addr, fn.end, 4)]
        other = lambda op: any(w >> 26 == op and (w >> 21) & 31 == 1 and (w >> 16) & 31 not in (0, 1) for w in words)
        return other(36) if other(32) and 0x4E800420 in words else None

    @staticmethod
    def stack_task(words):
        """The function that runs a game's scripts and puts back the stack of those that waited (Call of Duty 2: Big Red
        One): it calls a script from further down the stack (addi r1,r1,-N / bl / addi r1,r1,N) and, elsewhere, reads all
        the registers from a stack it made (lmw r14,0(r1)) and returns with them. The words' places of that call and of
        that return, or None."""
        back = words.index(0xB9C10000)
        leave = next((i for i in range(back, len(words)) if words[i] == 0x4E800020), None)
        if leave is None or not any(w & 0xFC1FFFFF == 0x7C0803A6 for w in words[max(back - 8, 0):leave]):  # its lr too
            return None
        for i in range(1, len(words) - 1):
            w = words[i]
            if w >> 26 == 18 and w & 3 == 1 and words[i + 1] >> 16 == 0x3821 and not words[i + 1] & 0x8000 and \
                    any(0x38210000 | -words[i + 1] & 0xFFFF == x for x in words[max(i - 8, 0):i]):
                return i, leave
        return None

    @staticmethod
    def stack_copy(words):
        """The function by which such a script waits: over its own frame it writes all the registers, then the condition
        and link registers (lwz r1,0(r1) / addi r1,r1,-F / stmw r14,0(r1) ... stw r0,F-4(r1)) for them to be copied."""
        at = words.index(0xBDC10000)
        if at < 2 or words[at - 2] != 0x80210000 or words[at - 1] >> 16 != 0x3821 or not words[at - 1] & 0x8000:
            return False
        lr = 0x90010000 | (-words[at - 1] & 0xFFFF) - 4
        return any(words[i] == 0x7C0802A6 and words[i + 1] == lr for i in range(at, len(words) - 1))

    def is_spin(self, fn, target, addr, constants=False):
        """True when the code from target to the branch back at addr only reads: memory, then its own registers,
        each pass the same as the one before. Such a loop ends only when an interrupt writes what it reads.
        constants: it may also store what never changes (Pokemon Colosseum's ARAM read clears its request's flag while it
        waits for it); such a loop may end by itself after a pass or two, so poll() does not make it wait."""
        if not (fn.addr <= target <= addr and addr - target <= 64 and self.comes_back(target, addr)):
            return False
        written, live, loads = set(), set(), False
        stored, known = set(), set()  # registers stored; those that hold a constant here, whatever the way taken
        joins = {self.branch_target(a, w) for a in range(target, addr, 4)
                 for w in (self.img.word(a),) if w is not None and w >> 26 in (16, 18)}
        for a in range(target, addr + 4, 4):
            w = self.img.word(a)
            if w is None or a in self.code_relocs and w >> 26 == 18:
                return False
            if a in joins:
                known.clear()
            op, d, ra, rb = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
            src, dst = [], []
            if op in (32, 34, 40, 42):
                loads, src, dst = True, [ra], [d]
            elif constants and op in (36, 38, 44):  # stw, stb, sth
                src = [ra]
                if d not in known:
                    stored.add(d)
            elif op in (14, 15):
                src, dst = ([ra] if ra else []), [d]
            elif op in (10, 11):
                src = [ra]
            elif op in (21, 24, 28):
                src, dst = [d], [ra]
            elif op == 16:
                if w & 1 or not d & 4 or a != addr and self.branch_target(a, w) <= a and self.branch_target(a, w) != target:
                    return False
            elif op == 18 and not w & 1:
                if a != addr and self.branch_target(a, w) <= a and self.branch_target(a, w) != target:
                    return False
            elif op == 18:
                callee = self.by_addr.get(self.branch_target(a, w))
                if callee is None or not (callee.name in self.WAIT_CALLS or self.is_getter(callee)):
                    return False
                loads, dst = True, [0] + list(range(3, 13))
            elif op == 19 and (w >> 1) & 0x3FF in (16, 150):
                if w & 1 or (w >> 1) & 0x3FF == 16 and d & 0x14 == 0x14:  # blr: the "loop" returns (Pikmin's empty-queue check)
                    return False
            elif op == 31:
                xo = (w >> 1) & 0x3FF
                if xo in (0, 32):
                    src = [ra, rb]
                elif xo in (23, 87, 279):
                    loads, src, dst = True, [ra, rb], [d]
                elif xo in (28, 444, 316):
                    src, dst = [d, rb], [ra]
                elif xo in (26, 922, 954):
                    src, dst = [d], [ra]
                elif xo in (40, 266):
                    src, dst = [ra, rb], [d]
                elif xo != 598:  # sync
                    return False
            else:
                return False
            live |= {r for r in src if r not in written}
            written |= set(dst)
            known -= set(dst)
            if op in (14, 15) and not ra:
                known.add(d)
        return loads and not (live | stored) & written

    def comes_back(self, target, addr):
        """True when the code from target reaches the branch back at addr without leaving the two: a loop. A branch back to
        an end that a function shares ("return 0" laid out before the loop that finds the difference) is none: each of
        Call of Duty 2: Big Red One's string comparisons slept a millisecond there, and two missions never ended loading"""
        seen, todo = set(), [target]
        while todo:
            a = todo.pop()
            if a == addr:
                return True
            if a in seen or not target <= a < addr:
                continue
            seen.add(a)
            w = self.img.word(a)
            if w is None:
                continue
            op, always = w >> 26, (w >> 21) & 0x14 == 0x14
            if op in (16, 18) and not w & 1:
                todo.append(self.branch_target(a, w))
            if w & 1 or not (op == 18 or op == 16 and always or op == 19 and always and (w >> 1) & 0x3FF in (16, 528)):
                todo.append(a + 4)
        return False

    def is_getter(self, f):
        """a few loads and a return (OSGetCurrentThread-like)"""
        if f.end - f.addr > 24:
            return False
        ops = [self.img.word(a) for a in range(f.addr, f.end, 4)]
        return None not in ops and ops[-1] == 0x4E800020 and all(
            w >> 26 in (14, 15, 21, 32, 34, 40, 42, 28, 24) or w >> 26 == 31 and (w >> 1) & 0x3FF == 444 for w in ops[:-1])

    # ---- one function ---------------------------------------------------
    def function(self, fn):
        if fn.resumes:
            # on lines of its own, as every function: saved_registers.py reads lines, and took one without any for a function that
            # sets every register (Metroid Prime's NES emulator; its translation stopped there)
            return f"/* {fn.name} */\nvoid {fn.cname}(PPCContext* __restrict c) {{ /* resumed_loops */\n    /*{fn.addr:08X}*/ c->lr = 0x{fn.addr:08X}u;\n    /*{fn.addr:08X}*/ return;\n}}"
        lines, targets, words = [], None, []
        for addr in range(fn.addr, fn.end, 4):
            w = self.img.word(addr)
            words.append(w)
            if w is None:
                fn.errors.append(f"0x{addr:08X}: outside the DOL")
                break
            try:
                lines.append((addr, self.insn(fn, addr, w)))
            except Unsupported as e:
                prev = self.img.word(addr - 4) if addr > fn.addr else None
                if prev is not None and (prev == 0x4E800020 or (prev >> 26 == 18 and not prev & 1)) \
                        and targets is None:
                    targets = self.branch_targets_in(fn)
                if prev is not None and (prev == 0x4E800020 or (prev >> 26 == 18 and not prev & 1)) \
                        and not any(addr <= t < fn.end for t in targets):
                    break  # unreachable bytes after the end (CodeWarrior's AltiVec _restvr next to _restgpr in MP7)
                if w and w < 0x100 and prev is not None:
                    # an assertion as some studios wrote it: an illegal instruction (.long 1, .long 2) stops the console
                    # there. The rest of the function is sound (Spider-Man 2, DBZ Sagas)
                    lines.append((addr, f'ppc_fatal(c, 0x{addr:08X}u, "an assertion of the game failed"); return;'))
                    continue
                fn.errors.append(f"0x{addr:08X} ({w:08X}): {e}")
                lines.append((addr, f'ppc_fatal(c, 0x{addr:08X}u, "untranslated: {e}"); return;'))
        pipe = self.pipe_commands(fn)
        if pipe:
            lines = [(a, pipe.get(a, c)) for a, c in lines]
        task = self.stack_task(words) if 0xB9C10000 in words and None not in words else None
        if task:
            call, leave = (fn.addr + 4 * i for i in task)
            over = call + 4  # where the script's end comes back, whichever call of this function it goes on from
            fn.labels.add(over)
            put_in = {call: f"c->lr = 0x{over:08X}u; ppc_task_start(c, task, 0x{self.branch_target(call, words[task[0]]):08X}u);",
                      leave: f"ppc_task_resume(c, task); goto L_{over:08X};"}
            lines = [(a, put_in.get(a, c)) for a, c in lines]
        suffix = "_orig" if fn.native else ""
        out = [f"/* {fn.name} */", f"void {fn.cname}{suffix}(PPCContext* __restrict c) {{"]
        if fn.errors:  # never half-translated: the whole function must be replaced by native code
            fn.native_reasons.add("untranslatable: " + fn.errors[0])
            return "\n".join(out + [f'    ppc_fatal(c, 0x{fn.addr:08X}u, "untranslatable, needs native code");', "}"])
        if getattr(fn, "stack_switch", False):
            out.append("    const uint32_t entry_sp = c->r[1], entry_lr = c->lr;")
        if task:
            out.append("    const uint32_t task = c->r[3];")
        elif 0xBDC10000 in words and None not in words and self.stack_copy(words):  # it returns when the script goes on
            out.append("    { jmp_buf* hb = ppc_task_slot(c); if (setjmp(*hb)) return; PPC_SETJMP_TAKEN(hb); }")
        if getattr(fn, "catch_pads", None):  # a throw lands here: ExPPC_LongJump's host longjmp (runtime/longjmp.c)
            cases = " ".join(f"case 0x{p:08X}u: goto L_{p:08X};" for p in fn.catch_pads)
            out.append(f"    {{ jmp_buf* hb = ppc_catch_slot(c->r[1]); if (setjmp(*hb)) switch (ppc_catch_pc) {{ {cases} "
                       f'default: ppc_fatal(c, ppc_catch_pc, "no catch block there"); return; }} PPC_SETJMP_TAKEN(hb); }}')
        if self.trace and self.trace.search(fn.name):
            once = "static int traced; if (!traced++) " if os.environ.get("DOLN_TRACE_ONCE") else ""  # each function once
            out.append(f'    {once}fprintf(stderr, "call {fn.name} r3=%08X r4=%08X r5=%08X lr=%08X\\n", c->r[3], c->r[4], c->r[5], c->lr);')
        for addr, code in lines:
            if addr in fn.labels:
                out.append(f"L_{addr:08X}:")
            out.append(f"    /*{addr:08X}*/ {code}")
        nxt = self.by_addr.get(fn.end)
        out.append(f"    {nxt.cname}(c); /* falls through */" if nxt else
                   f'    ppc_fatal(c, 0x{fn.end:08X}u, "fell off the end");')
        out.append("}")
        return "\n".join(out)


# ---- REL modules --------------------------------------------------------
OVERLAYS = []  # [(start, end)] of Camelot's overlays: code there is called through the runtime (which one is loaded)
OVERLAY_MAP = {}  # module index -> (its real address, where it was translated)
REL_VBASE = 0x90000000  # RELs are translated from here up, one after the other (never a guest address)


def parse_rel(data):
    h = struct.unpack_from(">12I4B3I", data, 0)
    mid, nsec, secoff, imp_off, imp_size = h[0], h[3], h[4], h[10], h[11]
    sections = []
    for i in range(nsec):
        off, size = struct.unpack_from(">2I", data, secoff + 8 * i)
        sections.append((off & ~1, size, off & 1))
    relocs = []  # (source section, offset in it, type, target module, target section, addend)
    if nsec > 32 or secoff + 8 * nsec > len(data) or imp_off + imp_size > len(data):
        raise struct.error("not a REL")
    for i in range(imp_size // 8):
        target_module, p = struct.unpack_from(">2I", data, imp_off + 8 * i)
        sec = pos = 0
        while True:
            off, t, ts, addend = struct.unpack_from(">HBBI", data, p)
            p += 8
            pos += off
            if t == 203:
                break
            if t == 202:
                sec, pos = ts, 0
                continue
            if t != 201:
                relocs.append((sec, pos, t, target_module, ts, addend))
    return {"id": mid, "sections": sections, "relocs": relocs, "size": len(data)}


def settle_branches(rel, data):
    """The conditional branches relocated inside their own section (R_PPC_REL14 and its two hinted kinds), written in the
    code now: how far they go does not depend on where the game loads the module (Metroid Prime's NES, in assembly)"""
    data, left = bytearray(data), []
    for r in rel["relocs"]:
        sec, pos, t, tm, ts, addend = r
        if t in (11, 12, 13) and tm == rel["id"] and ts == sec:
            at = rel["sections"][sec][0] + pos
            struct.pack_into(">I", data, at, struct.unpack_from(">I", data, at)[0] & ~0xFFFC | (addend - pos) & 0xFFFC)
        else:
            left.append(r)
    rel["relocs"] = left
    return bytes(data)


def exporter(rel, mid, found):
    """Which of the modules found under that id `rel` was linked with: the one where all it calls starts right after
    another function's end. (Capcom vs. SNK 2 leaves an older build of its game module on the disc, snk2.rel, under the
    id of game.rel; its menu and its characters call into the latter.)"""
    if len(found) < 2:
        return found[0] if found else None
    calls = {(ts, addend) for _, _, t, tm, ts, addend in rel["relocs"] if tm == mid and t == R_REL24}

    def good(module):
        r, data = module
        n = 0
        for ts, addend in calls:
            off, size, _ = r["sections"][ts] if ts < len(r["sections"]) else (0, 0, 0)
            if addend < size and (not addend or struct.unpack_from(">I", data, off + addend - 4)[0] in (0x4E800020, 0x4E800420, 0)):
                n += 1
        return n
    best = sorted(found, key=good)
    n = good(best[-1])
    return best[-1] if n > 0.9 * len(calls) and n > good(best[-2]) else None


def of_this_program(mods, starts):
    """Without the builds of a module linked with another edition's program, when one linked with this one (functions at
    `starts`) is there too: under the same id and sizes the runtime took the first for the one the game loads. (Metroid
    Prime Europe: NESPALemu.rel, the American program's calls in it, beside NESPALemuP.rel.)"""
    twins = {}
    for rel, data in mods:
        if not rel["conf"].get("camelot"):
            text = next((size for off, size, ex in rel["sections"] if ex and size), 0)
            twins.setdefault((rel["id"], text, data[0x20:0x24]), []).append(rel)
    out = []
    for found in twins.values():
        good = {}
        for rel in found if len(found) > 1 else []:
            calls = {addend for _, _, t, tm, _, addend in rel["relocs"] if tm == 0 and t == R_REL24}
            good[id(rel)] = sum(a in starts for a in calls) / len(calls) if calls else 1
        if good and max(good.values()) > 0.9:
            out += [k for k, v in good.items() if v < 0.5]
    return [m for m in mods if id(m[0]) not in out]


def read_config_modules(config):
    """RELs of a decomp-toolkit config.yml: object, symbols, splits (paths relative to the decomp)."""
    mods, cur = [], None
    for line in open(config, encoding="utf-8"):
        m = re.match(r"\s*(-\s*)?(object|symbols|splits):\s*(\S+)", line)
        if not m:
            continue
        if m.group(2) == "object" and m.group(1):
            cur = {"object": m.group(3)}
            mods.append(cur)
        elif cur is not None:
            cur[m.group(2)] = m.group(3)
    return [m for m in mods if m["object"].endswith(".rel")]


def split_sections(path):
    names, inside = [], False
    for line in open(path, encoding="utf-8"):
        if line.startswith("Sections:"):
            inside = True
        elif inside and line.startswith("\t"):
            names.append(line.split()[0])
        elif inside:
            break
    return names


def rel_symbols(path):
    rx = re.compile(r"^(\S+) = (\.[\w.]+):0x([0-9A-Fa-f]+); // (.*)$")
    for line in open(path, encoding="utf-8"):
        m = rx.match(line.strip())
        if m:
            size = re.search(r"size:0x([0-9A-Fa-f]+)", m.group(4))
            yield m.group(1), m.group(2), int(m.group(3), 16), int(size.group(1), 16) if size else 0, m.group(4)


def load_rels(iso, config, img, funcs, used, saved=None):
    """Adds every REL of the decomp config: code at its virtual address, functions, relocations."""
    import camelot
    import cvm
    import disc
    import fsys
    import rarc
    import u8
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(config)))) if config else None
    files = disc.list_files(iso)
    on_disc = {f.lower(): f for f in files}
    archives = {}
    mods = []
    next_vb = REL_VBASE
    if config:
        listed = read_config_modules(config)
    else:  # every REL on the disc, and those in archives named for them (TWW, TP: files/RELS.arc)
        listed = [{"object": f, "auto": True} for f in files if f.lower().endswith((".rel", ".rel.szs"))]
        for f in files:
            if f.lower().endswith(".arc") and "rel" in os.path.basename(f).lower():
                try:
                    inner = rarc.files(disc.read_file(iso, f, files))
                except Exception as e:  # noqa: BLE001  not an archive this reader knows
                    print(f"warning: {f}: {e}", file=sys.stderr)
                    continue
                listed += [{"object": f"{f}:{n}", "auto": True} for n in inner if n.lower().endswith(".rel")]
        fsys_rels = {}  # Genius Sonority's archives (Pokemon XD): its RELs, LZSS-packed inside (fsys.py)
        with open(iso, "rb") as fh:
            for f in files:
                if f.lower().endswith(".fsys"):
                    def read(o, k, base=files[f][0]):
                        fh.seek(base + o)
                        return fh.read(k)
                    for name, data in fsys.rels(read):
                        if data not in fsys_rels.values():  # the same module in several archives
                            fsys_rels[f"{f}:{name}"] = data
        listed += [{"object": k, "auto": True, "data": v} for k, v in fsys_rels.items()]
        with open(iso, "rb") as fh:  # the SDK's archives, whatever their name (Chibi-Robo's files/qp.bin), told by their magic
            for f in files:
                def read(o, k, base=files[f][0]):
                    fh.seek(base + o)
                    return fh.read(k)
                listed += [{"object": f"{f}:{name}", "auto": True, "data": data} for name, data in u8.rels(read)]
        with open(iso, "rb") as fh:  # Sonic Adventure 2's Chao: modules in SEGA's compression, known by their header
            for f in files:
                if not f.lower().endswith(".prs"):
                    continue
                fh.seek(files[f][0])
                packed = fh.read(files[f][1])
                try:
                    head = rarc.prs(packed[:256], 0x40)
                    nsec, info, version = (struct.unpack_from(">I", head, o)[0] for o in (0x0C, 0x10, 0x1C))
                    if not (0 < nsec <= 32 and 0x40 <= info <= 0x4C and 1 <= version <= 3):
                        continue
                    data = rarc.prs(packed)
                except (ValueError, IndexError, struct.error):
                    continue
                # an older build of it may be left beside it unpacked (ChaoStgLobby.rel, its id another module's)
                listed = [m for m in listed if m["object"].lower() != f.lower()[:-4] + ".rel"]
                listed.append({"object": f"{f}:{os.path.basename(f)[:-4]}", "auto": True, "data": data})
        if any(f.name == "CamelotRelocate" for f in funcs):  # Camelot's own modules (camelot.py), every file a candidate
            with open(iso, "rb") as fh:
                def kind(f):
                    fh.seek(files[f][0])
                    return fh.read(1)
                listed += [{"object": f, "auto": True, "camelot": True, "overlay": kind(f) == b"\x01"} for f in files
                           if f.lower().startswith("files/") and files[f][1] > 8 and kind(f) in (b"\x01", b"\x02")]
        dol = b"".join(bytes(seg) for _, seg in img.segs).upper()
        with open(iso, "rb") as fh:  # Sonic CD's levels: ELF programs in the CRI volume this program names (cvm.py)
            for f in files:
                if f.lower().endswith(".cvm") and os.path.basename(f).upper().encode() in dol:
                    def part(o, k, base=files[f][0]):
                        fh.seek(base + o)
                        return fh.read(k)
                    for name, (at, size) in cvm.volume(part, files[f][1]).items():
                        found = cvm.program(part(at, size)) if name.lower().endswith(".elf") else None
                        if found:
                            listed.append({"object": f"{f}:{os.path.basename(name)}", "auto": True, "camelot": True, "data": found})
    if saved and os.path.isdir(saved):  # F-Zero GX's main module, deciphered by the game: not on the disc as a REL
        for n in sorted(os.listdir(saved)):
            if n.lower().endswith(".rel"):
                with open(os.path.join(saved, n), "rb") as fh:
                    data = fh.read()
                if all(m.get("data") != data for m in listed):  # saved before this program knew where the disc has it
                    listed.append({"object": f"saved:{n[:-4]}", "auto": True, "data": data})
    seen_ids = set()
    for m in listed:
        # "files/dll/x.rel" or "orig/<version>/files/dll/x.rel"; disc names are case-insensitive like the DVD API
        obj = m["object"].replace("\\", "/")
        inner = None
        if ".arc:" in obj.lower():
            obj, inner = obj.split(":", 1)  # a file inside a RARC archive (TP: files/RELS.arc:rels/mmem/x.rel)
        path = on_disc.get("files/" + obj.split("files/", 1)[-1].lower())
        if "data" in m:  # already read out of its archive (FSYS)
            data = m["data"]
        elif path is None:
            print(f"warning: {m['object']} is not on the disc", file=sys.stderr)
            continue
        elif inner is None:
            data = disc.read_file(iso, path, files)
        else:
            if path not in archives:
                archives[path] = {k.lower(): v for k, v in rarc.files(disc.read_file(iso, path, files)).items()}
            data = archives[path].get(inner.lower())
            if data is None:
                print(f"warning: {m['object']} is not in the archive", file=sys.stderr)
                continue
        if m.get("camelot"):
            try:
                found = data if "data" in m else camelot.overlay(data) if m["overlay"] else camelot.module(data)
            except (ValueError, IndexError) as e:
                print(f"warning: {m['object']}: {e}", file=sys.stderr)
                found = None
            if found is None or found[0]["id"] in seen_ids:  # not code, or the same module again
                continue
            rel, data = found
            seen_ids.add(rel["id"])
        else:
            data = rarc.sacomp(rarc.yaz0(data))
            try:
                rel = parse_rel(data)
                data = settle_branches(rel, data)
            except struct.error:
                rel = None
        if rel is None or not 0 < len(rel["sections"]) <= 32:
            if not m.get("auto"):
                raise SystemExit(f"{m['object']}: not a REL")
            print(f"warning: {m['object']} is not a REL", file=sys.stderr)  # SADX has such files
            continue
        rel["name"] = os.path.basename(m["object"].split(":")[-1]) if "data" in m else \
            os.path.basename(m["object"]).split(".")[0] if not m.get("camelot") else \
            "cam_" + m["object"].split("files/", 1)[-1].replace("/", "_")
        rel["conf"] = m
        # module ids are not unique (MP4: almost every REL is module 1), so a REL is known by its index here
        rel["index"] = len(mods) + 1
        # modules sit one after the other (TP has 623 of them: fixed slots would not fit in 32 bits)
        vb = rel["begin"] = next_vb
        rel["vbase"] = {i: vb + (off if off else (rel["size"] + 31) & ~31)
                        for i, (off, size, ex) in enumerate(rel["sections"]) if size}
        end = max([rel["vbase"][i] + size for i, (off, size, ex) in enumerate(rel["sections"]) if size] + [vb])
        next_vb = (end + 0x10000) & ~0xFFFF
        if next_vb > 0xFFFF0000:
            raise SystemExit("the RELs do not fit in the translation's address space")
        mods.append((rel, data))
    if not config:
        mods = of_this_program(mods, {f.addr for f in funcs})
        for i, (rel, _) in enumerate(mods):
            rel["index"] = i + 1
    code_relocs, data_relocs, jumptables, sections, modules = {}, {}, [], [], []
    missing = set()
    by_id = {}
    for rel, data in mods:
        by_id.setdefault(rel["id"], []).append((rel, data))
    linked_with = {}
    for rel, data in mods:
        for sec, pos, t, tm, ts, addend in rel["relocs"]:
            if sec not in rel["vbase"]:
                continue
            trel = rel
            if tm not in (0, rel["id"]):
                # a link to another REL (TP): known by its module id; of several, the one it was linked with
                if (rel["name"], tm) not in linked_with:
                    linked_with[rel["name"], tm] = exporter(rel, tm, by_id.get(tm, []))
                if linked_with[rel["name"], tm] is None:
                    if not rel["conf"].get("auto"):
                        raise SystemExit(f"{rel['name']} imports from module {tm}, which is not one REL of the config")
                    missing.add((rel["name"], tm))  # without a config: that link stays as the REL has it
                    continue
                trel = linked_with[rel["name"], tm][0]
            target = addend if tm == 0 else (trel["vbase"][ts] + addend if ts in trel["vbase"] else None)
            src = rel["vbase"][sec] + pos
            r = Reloc(t, 0 if tm == 0 else trel["index"], ts, addend, target)
            if rel["sections"][sec][2]:
                code_relocs[src & ~3] = r  # ADDR16 relocations point at the immediate, 2 bytes in
            else:
                data_relocs[src] = r
    for name, tm in sorted(missing):
        print(f"warning: {name} imports from module {tm}, found in no REL or in several", file=sys.stderr)
    if any(rel.get("fixed") for rel, _ in mods):  # overlays: entered from the DOL and the modules at their real address
        outside = set()
        for base, seg in img.segs:  # the DOL's calls and pointers
            for x in range(0, len(seg) - 3, 4):
                w = struct.unpack_from(">I", seg, x)[0]
                if w >> 26 == 18 and w & 3 == 1:
                    li = w & 0x03FFFFFC
                    outside.add((base + x + (li - 0x04000000 if li & 0x02000000 else li)) & 0xFFFFFFFF)
                elif w >> 28 == 8:
                    outside.add(w)
        outside |= {r.target for r in code_relocs.values() if r.module == 0 and r.target is not None}
        outside |= {r.target for r in data_relocs.values() if r.module == 0 and r.target is not None}
        for rel, data in mods:
            if rel.get("fixed"):
                b, n = rel["fixed"], rel["sections"][1][1]
                if "functions" in rel:  # an ELF program names its own
                    OVERLAYS.append((b, b + n))
                    OVERLAY_MAP[rel["index"]] = (b, rel["vbase"][1])
                    continue
                inside = {int.from_bytes(data[k:k + 4], "big") for k in range(camelot.PREFIX, len(data) - 3, 4)}
                inside |= camelot.built_addresses(data[camelot.PREFIX:])  # lis/addi pairs (callbacks it passes)
                ow = lambda a, b=b, n=n, data=data: (int.from_bytes(data[camelot.PREFIX + a - b:camelot.PREFIX + a - b + 4], "big")  # noqa: E731
                                                    if b <= a < b + n else None)

                # A longer scan also finds data addresses. Only consider additional
                # callbacks immediately after a return, then check the boundary below.
                inside.update(t for t in camelot.built_addresses(data[camelot.PREFIX:], scheduled=True)
                              if ow(t - 4) == 0x4E800020)

                def free(t, b=b, ow=ow):  # a leaf without a frame (a constructor): where the function before it ends
                    s = next((x for x in range(t - 4, max(b, t - 0x2000) - 4, -4)
                              if camelot.prologue(data, camelot.PREFIX + x - b)), None)
                    if ow(t - 4) == 0 and ow(t) not in (0, None):  # after padding
                        return True
                    w = ow(t - 4) or 0
                    if b <= w < b + n and not b <= (ow(t) or 0) < b + n:  # after a table of its own addresses (data)
                        return True  # (Tennis's cam_A_N_V: a leaf called through a pointer)
                    if not (w == 0x4E800020 or w >> 26 == 18 and not w & 3) or s is None:  # after a blr or a tail b
                        return False
                    while s < t:  # the functions from there, each ending where the next starts (leaves in a row)
                        e = camelot.function_end(ow, s, t + 4)
                        if e <= s:
                            return False
                        s = e
                    return s == t
                # a table of callbacks or a vtable (not a switch's cases: close together, none a frame setup): an entry
                # right after a blr or a b starts a function even where code before it also branches there (Mario
                # Golf's shared tail "r3 = 1, r4 = 0xFFFF" at 0x80416D8C, its vtables of leaves in cam_D_F_V)
                spread = set()
                ws = [int.from_bytes(data[k:k + 4], "big") for k in range(camelot.PREFIX, len(data) - 3, 4)]
                k = 0
                while k < len(ws):
                    e = k
                    while e < len(ws) and b <= ws[e] < b + n and not ws[e] & 3:
                        e += 1
                    run = ws[k:e]
                    if len(run) >= 3 and (max(run) - min(run) > 0x2000
                                          or any(camelot.prologue(data, camelot.PREFIX + x - b) for x in run)):
                        spread.update(run)
                    k = e + 1
                ends = lambda t: ow(t - 4) == 0x4E800020 or (ow(t - 4) or 0) >> 26 == 18 and not ow(t - 4) & 3  # noqa: E731
                tail = {t for t in spread if ends(t)}
                # a thunk: one b after a blr or a b (Mario Golf's cam_D_F_V at 0x8049256C, an address it builds)
                tail |= {t for t in inside if b <= t < b + n and (ow(t) or 0) >> 26 == 18 and not ow(t) & 3 and ends(t)}
                rel["entries"] = {rel["vbase"][1] + t - b for t in outside | inside if b <= t < b + n and not t & 3
                                  and (camelot.prologue(data, camelot.PREFIX + t - b) or t in tail or free(t))}
                # its table of branches at +8 (the DOL builds those addresses with lis/addi, not as words)
                x = b + 8
                while ow(x) is not None and ow(x) >> 26 == 18 and not ow(x) & 3:
                    rel["entries"].add(rel["vbase"][1] + x - b)
                    x += 4
                OVERLAYS.append((b, b + n))
                OVERLAY_MAP[rel["index"]] = (b, rel["vbase"][1])
    sorted_relocs = []
    # the relocations that concern each module: in it, or to it (MP4 has a hundred modules, each looked at all of them)
    begins = [rel["begin"] for rel, _ in mods]
    near = [({}, {}) for _ in mods]
    for which, relocs in enumerate((code_relocs, data_relocs)):
        for a, r in relocs.items():
            for x in (a, r.target):
                if x is not None and x >= REL_VBASE:
                    near[bisect.bisect_right(begins, x) - 1][which][a] = r
    for rel, data in mods:
        mid = rel["index"]
        text = next((size for off, size, ex in rel["sections"] if ex and size), 0)
        bss = next((size for off, size, ex in rel["sections"] if size and not off), 0)
        if rel.get("camelot"):  # known by its relocation table's hash; its size, and where section 1 was translated
            text, bss = rel["sections"][1][1], rel["vbase"][1]
        modules.append((mid, rel["id"], text, bss, rel["name"], rel.get("fixed", 0) | ("functions" in rel)))
        for i, (off, size, ex) in enumerate(rel["sections"]):
            if size and ex:
                img.add(rel["vbase"][i], data[off:off + size])
                sections.append((mid, i, rel["vbase"][i], size))
        if "functions" in rel:
            if rel["sections"][2:]:
                img.add(rel["vbase"][2], data[rel["sections"][2][0]:])  # its switch tables
            for a, size, name in rel["functions"]:
                va = rel["vbase"][1] + a - rel["fixed"]
                f = Func(va, size & ~3, f"{rel['name']}:{name}", c_name(f"{rel['name']}_{name}", va, used))
                f.module, f.section, f.sec_vbase = mid, 1, rel["vbase"][1]
                funcs.append(f)
            continue
        if rel["conf"].get("auto"):
            cr, dr = near[mid - 1]
            if rel.get("camelot"):  # hundreds of modules linked only to the DOL: each one's relocations alone
                lo, hi = rel["vbase"][1], rel["vbase"][1] + rel["sections"][1][1]
                if not sorted_relocs:
                    sorted_relocs.extend((sorted(code_relocs), sorted(data_relocs)))
                ck, dk = sorted_relocs
                cr = {a: code_relocs[a] for a in ck[bisect.bisect_left(ck, lo):bisect.bisect_left(ck, hi)]}
                dr = {a: data_relocs[a] for a in dk[bisect.bisect_left(dk, lo):bisect.bisect_left(dk, hi)]}
            for va, size in rel_functions(rel, data, dr, cr, jumptables):
                if rel.get("camelot"):  # data follows code inside its sections: up to the function's last blr
                    size = camelot.function_end(img.word, va, va + size) - va
                f = Func(va, size, f"{rel['name']}:fn_{va:08X}", c_name(f"{rel['name']}_fn_{va:08X}", va, used))
                sec = next(i for i, b in rel["vbase"].items() if b <= va < b + rel["sections"][i][1])
                f.module, f.section, f.sec_vbase = mid, sec, rel["vbase"][sec]
                funcs.append(f)
            continue
        names = split_sections(os.path.join(root, rel["conf"]["splits"]))
        index = [i for i, (off, size, ex) in enumerate(rel["sections"]) if size]
        if len(names) != len(index):
            raise SystemExit(f"{rel['name']}: {len(names)} sections in splits.txt, {len(index)} in the REL")
        secmap = dict(zip(names, index))
        for name, secname, off, size, rest in rel_symbols(os.path.join(root, rel["conf"]["symbols"])):
            sec = secmap.get(secname)
            if sec is None:
                continue
            va = rel["vbase"][sec] + off
            if "type:function" in rest and size and rel["sections"][sec][2]:
                f = Func(va, size, f"{rel['name']}:{name}", c_name(f"{rel['name']}_{name}", va, used))
                f.module, f.section, f.sec_vbase = mid, sec, rel["vbase"][sec]
                funcs.append(f)
            elif size >= 8 and size % 4 == 0 and not rel["sections"][sec][2]:
                # jump tables: "jumptable_..." in some decomps, "@1234" in others; any table of code
                # addresses qualifies, the translator keeps those that all land in one function
                entries = [data_relocs.get(va + k) for k in range(0, size, 4)]
                if all(e is not None and e.target is not None for e in entries):
                    jumptables.append([e.target for e in entries])
    funcs.sort(key=lambda f: f.addr)
    return code_relocs, jumptables, sections, modules, code_pointers(data_relocs)


def code_pointers(data_relocs):
    """{word index: target} of the RELs' pointers"""
    return {a // 4: r.target for a, r in data_relocs.items() if r.type == R_ADDR32 and r.target is not None and not a & 3}


def jumps_on(word, x):
    """True when the entry loaded at x goes to the next bctr in a straight line: mtctr, then whatever the compiler moved
    before the jump (Mario Power Tennis's cam_A_U_R: seven instructions). Not after a frame is closed: a tail call"""
    ctr = False
    for y in range(x + 4, x + 0x80, 4):
        w = word.get(y)
        if w is None or w == 0x4E800420:
            return w is not None and ctr
        if w >> 26 in (16, 18, 19) or w & 0xFC1FFFFF == 0x7C0803A6:  # a branch, mtlr
            return False
        ctr |= w & 0xFC1FFFFF == 0x7C0903A6
    return False


def kept_switch(word, src, rd):
    """True when the address put in rd at src is a switch table loaded further on (lwzx rY, rd, rI; mtctr; bctr),
    before the function ends (blr) or rd is written again: past that, it is another table (TWW's actor methods)"""
    for x in range(src + 4, src + 0x2000, 4):
        w = word.get(x)
        if w is None or w == 0x4E800020:
            return False
        if (w & 0xFC1F07FF) == (0x7C00002E | rd << 16) and (
                0x4E800420 in [word.get(x + 4 * k) for k in range(1, 5)] or jumps_on(word, x)):
            return True
        if w & 0xFFFF0000 == 0x90010000 | rd << 21:  # put on the stack, read back for the switch (Puzzle Collection's Dr. Mario)
            for y in range(x + 4, x + 0x2000, 4):
                v = word.get(y)
                if v is None or v == 0x4E800020 or v & 0xFC1FFFFF == 0x90010000 | w & 0xFFFF:
                    break
                if v & 0xFC1FFFFF == 0x80010000 | w & 0xFFFF and kept_switch(word, y, v >> 21 & 31):
                    return True
        op = w >> 26
        if op in (14, 15, 32, 33, 34, 35, 40, 41, 42, 43, 46) and (w >> 21) & 31 == rd \
                or op in (21, 24, 25, 28, 29) and (w >> 16) & 31 == rd:
            return False
    return False


assert kept_switch({0: 0, 4: 0x7C63202E, 8: 0x7C6903A6, 12: 0x4E800420}, 0, 3)  # lwzx r3,r3,r4; mtctr; bctr
assert kept_switch({**{4 * k: 0x60000000 for k in range(0x540 // 4)}, 0x540: 0x7C1F002E, 0x544: 0x7C0903A6, 0x548: 0x4E800420}, 0, 31)
_MOVED = {0: 0, 4: 0x7C63202E, 8: 0x7C6903A6, **{12 + 4 * k: 0x60000000 for k in range(7)}, 40: 0x4E800420}
assert kept_switch(_MOVED, 0, 3) and not kept_switch({**_MOVED, 16: 0x7C0803A6}, 0, 3)
assert not kept_switch({0: 0, 4: 0x4E800020, 8: 0x7C63202E, 12: 0x7C6903A6, 16: 0x4E800420}, 0, 3)  # blr first
# stw r0,136(r1); li r0,0; lwz r5,136(r1); lwzx r0,r5,r0; mtctr; bctr, then the slot written again before it is read
_STACKED = {0: 0, 4: 0x90010088, 8: 0x38000000, 12: 0x80A10088, 16: 0x7C05002E, 20: 0x7C0903A6, 24: 0x4E800420}
assert kept_switch(_STACKED, 0, 0)
assert not kept_switch({**_STACKED, 8: 0x90610088}, 0, 0)


def rel_functions(rel, data, data_relocs, code_relocs, jumptables):
    """[(address, size)] of a REL's functions without a decomp: section starts, the module's entry points,
    every relocated call or jump into its code, function pointers that land on a frame setup, unrelocated
    calls inside a section, and code after a function's end; switch tables (runs of code addresses in the
    data landing in one place) are added to jumptables and their cases are not functions."""
    PROLOGUE = lambda w: (w & 0xFFFF0000) == 0x94210000 or w == 0x7C0802A6  # noqa: E731
    ENDS = lambda w: w == 0x4E800020 or (w >> 26 == 18 and not w & 1) or w == 0x4C000064 or w == 0  # noqa: E731
    vb, secs = rel["vbase"], rel["sections"]
    word = {}
    for i, (off, size, ex) in enumerate(secs):
        if size and ex and off:
            for k in range(0, size - 3, 4):
                word[vb[i] + k] = struct.unpack_from(">I", data, off + k)[0]
    starts = {vb[i] for i, (off, size, ex) in enumerate(secs) if size and ex and off}
    starts |= rel.get("entries", set())
    if rel.get("camelot") and word:  # a module's table of branches at +8 (Mario Golf's cam_B_G_U: three of them)
        x = min(word)
        while x in word and word[x] >> 26 == 18 and not word[x] & 3:
            starts.add(x)
            x += 4
    h = struct.unpack_from(">12I4B3I", data, 0)
    for sec, off in zip(h[12:15], h[16:19]):  # prolog, epilog, unresolved
        if sec in vb and secs[sec][2] and vb[sec] + off in word:
            starts.add(vb[sec] + off)
    own = lambda r: r.target is not None and r.target in word  # noqa: E731
    lo, hi = min(word, default=0), max(word, default=0) + 4
    for src, r in code_relocs.items():
        if lo - 0x100000 < src < hi + 0x100000 and own(r) and r.type == R_REL24:
            starts.add(r.target)
        elif own(r) and (PROLOGUE(word[r.target]) or ENDS(word.get(r.target - 4, 0))) \
                and r.type in (R_ADDR16_LO, R_ADDR16_HA):  # leaf callbacks have no frame (CNK's constructors)
            starts.add(r.target)
    # data: tables of code addresses. Several lie end to end (MP5's minigames: switch tables, function pointers,
    # vtables), so a table starts where the code points into the data; it is a switch table when that code loads
    # an entry and jumps to it (lwzx, mtctr, bctr), cases then being no functions
    switch, cuts = {}, set()
    for src, r in code_relocs.items():
        if src in word and r.type == R_ADDR16_LO and r.target is not None and r.target not in word:
            ahead = [word.get(src + 4 * k, 0) for k in range(1, 8)]
            switch[r.target] = switch.get(r.target, False) or any(
                (w & 0xFC1FFFFF) == 0x7C0903A6 and 0x4E800420 in ahead[i + 1:i + 3] for i, w in enumerate(ahead))
            if word[src] >> 26 == 14:  # the table kept in a register, loaded further (a switch in a loop: CNK's inflate)
                switch[r.target] |= kept_switch(word, src, word[src] >> 21 & 31)
            # its case count, from the bound checked before (cmplwi rS, N): a table of other pointers may follow it
            # end to end (TWW's d_a_kn: an actor's methods)
            n = next((word[src - 4 * k] & 0xFFFF for k in range(2, 7) if word.get(src - 4 * k, 0) >> 26 == 10
                      and word.get(src - 4 * k + 4, 0) >> 26 == 16), None)  # cmplwi rS, N; bgt default
            if n is not None and switch[r.target]:
                cuts.add(r.target + 4 * (n + 1))
    ptrs = sorted(a for a, r in data_relocs.items() if own(r))
    run = []
    for a in ptrs + [None]:
        if run and (a is None or a != run[-1] + 4 or a in switch or a in cuts):
            targets = [data_relocs[x].target for x in run]
            known = switch.get(run[0])
            if known is None:
                # inside a vtable: the nearest start the code builds before it is not a switch's (MP7's m701:
                # vtable at +0xF4, two null slots, then three thunks taken for a switch table)
                # (Harvest Moon's wlp1: vtables 0x170-0x1F0 past their start; a switch table's own start is nearest, True)
                before = max((k for k in switch if run[0] - 0x800 < k <= run[0]), default=None)
                if before is not None and switch[before] is False:
                    known = False
            # without code pointing at it: a run landing in one place with no stack frame opened is a switch
            # (Camelot's switches are always found from the code that loads them: unknown runs are vtables of leaves)
            if known or (known is None and not rel.get("camelot") and len(run) >= 3
                         and max(targets) - min(targets) < 0x4000 and not any(PROLOGUE(word[t]) for t in targets)):
                jumptables.append(targets)
            else:  # function pointers, vtables (a this-adjusting thunk has no frame: it follows a blr)
                starts.update(t for t in targets if PROLOGUE(word[t]) or ENDS(word.get(t - 4, 0)))
            run = []
        if a is not None:
            run.append(a)
    relocated = set(code_relocs)
    cases = {t for table in jumptables for t in table}
    tails = set()
    for a, w in word.items():
        if w >> 26 == 18 and w & 1 and a not in relocated:  # bl inside the section
            li = w & 0x03FFFFFC
            t = (a + (li - (1 << 26) if li & 0x02000000 else li)) & 0xFFFFFFFF
            if t in word:
                starts.add(t)
        elif w >> 26 == 18 and not w & 3 and rel.get("camelot"):  # a tail call to a leaf (Camelot's overlays)
            li = w & 0x03FFFFFC
            t = (a + (li - (1 << 26) if li & 0x02000000 else li)) & 0xFFFFFFFF
            if t in word and ENDS(word.get(t - 4, 0)) and not t - 4 <= a <= t:
                tails.add(t)
        if ENDS(w) and a + 4 in word and (PROLOGUE(word[a + 4]) or w == word[a + 4] == 0x4E800020 and a + 4 not in cases):
            starts.add(a + 4)  # (a blr after a blr: an empty callback, Tennis's cam_A_N_V; not a switch's empty case: WarioWare's Tidal Cave)
        if w == 0 and a + 4 in word and word[a + 4] != 0 and ENDS(word.get(a - 4, 0)):
            starts.add(a + 4)
        # the runtime's _savevr/_restorevr (blr; li r12,-0xC0; stvx/lvx...; blr), never called on the Gekko: apart from
        # the __save_fpr/__restore_fpr before them and the code after, which they would leave untranslatable (MP7's m703)
        if w >> 16 == 0x3980 and word.get(a - 4) == 0x4E800020 \
                and (word.get(a + 4, 0) & 0xFC0007FE) in (0x7C0001CE, 0x7C0000CE):
            starts.add(a)
            e = next((x for x in range(a, a + 0x100, 4) if word.get(x) == 0x4E800020), None)
            if e is not None and e + 4 in word:
                starts.add(e + 4)
    # a tail call's target branching back before itself up to the next start is a block of the caller (Tennis's
    # cam_A_O_R: a loop's blocks after unconditional branches)
    known = sorted(starts)
    for t in tails - starts:
        i = bisect.bisect_right(known, t)
        lo, hi = known[i - 1] if i else 0, known[i] if i < len(known) else t + 0x1000
        back = False
        for x in range(t, hi, 4):
            w = word.get(x)
            if w is None:
                break
            if w >> 26 in (16, 18) and not w & 3:
                off = w & (0xFFFC if w >> 26 == 16 else 0x03FFFFFC)
                off -= (0x10000 if w >> 26 == 16 else 0x04000000) if off & (0x8000 if w >> 26 == 16 else 0x02000000) else 0
                if lo <= x + off < t:
                    back = True
                    break
        # nor one a branch before it jumps past (a switch's default beyond its cases: Tennis's A/N/V)
        for x in range(max(lo, t - 0x20000), t, 4) if not back else ():
            w = word.get(x, 0)
            if w >> 26 in (16, 18) and not w & 3:
                off = w & (0xFFFC if w >> 26 == 16 else 0x03FFFFFC)
                off -= (0x10000 if w >> 26 == 16 else 0x04000000) if off & (0x8000 if w >> 26 == 16 else 0x02000000) else 0
                if x + off > t and (w >> 26 == 16 or x + off < hi):
                    back = True
                    break
        if not back:
            starts.add(t)
    ordered = sorted(x for x in starts if word.get(x, 0) != 0)
    sec_end = lambda x: next(vb[i] + secs[i][1] for i in vb if vb[i] <= x < vb[i] + secs[i][1])  # noqa: E731
    out = []
    for k, x in enumerate(ordered):
        e = min(ordered[k + 1] if k + 1 < len(ordered) else sec_end(x), sec_end(x))
        while e - 4 > x and word.get(e - 4) == 0:
            e -= 4
        out.append((x, e - x))
    return out


def _empty_cases():  # lis r3; addi r3; lwzx r0,r3,r0; mtctr; bctr; three cases: blr; blr; li r3,1 blr
    code = [0x3C600000, 0x38630000, 0x7C03002E, 0x7C0903A6, 0x4E800420, 0x4E800020, 0x4E800020, 0x38600001, 0x4E800020]
    data = bytes(76) + struct.pack(">9I", *code)
    rel = {"vbase": {1: 0x90000000, 2: 0x90000100}, "sections": [(0, 0, 0), (76, 36, 1), (0, 12, 0)]}
    tables = []
    funcs = rel_functions(rel, data, {0x90000100 + 4 * k: Reloc(R_ADDR32, 1, 1, 0, 0x90000014 + 4 * k) for k in range(3)},
                          {0x90000004: Reloc(R_ADDR16_LO, 1, 2, 0, 0x90000100)}, tables)
    return funcs, tables


assert _empty_cases() == ([(0x90000000, 36)], [[0x90000014, 0x90000018, 0x9000001C]])


def find_jumptables(img, funcs):
    """Switch tables the symbols do not name, from CodeWarrior's pattern:
    cmplwi rS, N; bgt default; lis rA, hi; addi rA, rA, lo; slwi rI, rS, 2; lwzx rY, rA, rI; mtctr rY; bctr.
    Or SN's."""
    tables = []
    for f in funcs:
        # REL tables come from their relocations; an overlay has none: its tables hold real addresses
        fixed, vb = OVERLAY_MAP.get(getattr(f, "module", 0), (0, 0))
        if getattr(f, "module", 0) and not fixed:
            continue
        for addr in range(f.addr + 4, f.end, 4):
            if img.word(addr) != 0x4E800420:
                continue
            # the base may be set far before (Melee PAL: loaded once, 357 instructions above, in a loop)
            prev = [img.word(addr - 4 * k) or 0 for k in range(1, 512) if addr - 4 * k >= f.addr]
            # or at the head of a longer function (Nintendo Puzzle Collection's N64 display lists: 1782 above, on the
            # stack), never past a blr: discovery scans whole sections, another function's registers mean nothing
            for k in range(512, 0 if 0x4E800020 in prev else 4096):
                w = img.word(addr - 4 * k) if addr - 4 * k >= f.addr else None
                if w in (None, 0x4E800020):
                    break
                prev.append(w)
            if len(prev) < 4 or (prev[0] & 0xFC1FFFFF) != 0x7C0903A6:
                continue
            ry = (prev[0] >> 21) & 31
            # SN's compiler keeps offsets from the table (Mario Power Tennis): lwzx rY, rA, rI; add rY, rY, rA
            add = prev[1]
            relative = add >> 26 == 31 and (add >> 1) & 0x3FF == 266 and (add >> 21) & 31 == ry
            if relative:
                prev = prev[1:]
                # instructions scheduled between the lwzx and the add (Mario Golf's overlays: a lis r8 there)
                ins = (add >> 16) & 31, (add >> 11) & 31
                while len(prev) > 2 and not (prev[1] >> 26 == 31 and (prev[1] >> 1) & 0x3FF == 23) \
                        and (prev[1] >> 21) & 31 not in ins and len(prev) > 1 and prev[1] >> 26 in (14, 15, 24, 25):
                    prev = prev[:1] + prev[2:]
            lwzx = prev[1]
            if relative:
                ry = (lwzx >> 21) & 31
                if ry not in ((add >> 16) & 31, (add >> 11) & 31):
                    continue
            if lwzx >> 26 != 31 or (lwzx >> 1) & 0x3FF != 23 or (lwzx >> 21) & 31 != ry:
                continue
            for ra in ((lwzx >> 16) & 31, (lwzx >> 11) & 31):  # the table in either register (MPT: lwzx r0, rI, rA)
                lo = hi = count = None
                far = near_cmp = False
                slot = None
                for j, w in enumerate(prev[2:]):
                    op = w >> 26
                    if op == 10 and count is None:  # cmplwi: the last case
                        count = (w & 0xFFFF) + 1
                        near_cmp = j < 8
                    if slot is not None:  # the base kept on the stack (Melee PAL): the store that put it there
                        if op == 36 and (w >> 16) & 31 == 1 and w & 0xFFFF == slot:
                            ra, slot = (w >> 21) & 31, None
                    elif hi is None and op == 32 and (w >> 21) & 31 == ra and (w >> 16) & 31 == 1:
                        slot = w & 0xFFFF  # lwz ra, d(r1): the base, or its lis (Sonic Adventure 2)
                    elif op == 31 and (w >> 1) & 0x3FF == 444 and (w >> 16) & 31 == ra and (w >> 21) & 31 == (w >> 11) & 31:
                        ra = (w >> 21) & 31  # mr ra, rs: the table address was built in rs
                    elif lo is None and op == 14 and (w >> 21) & 31 == ra and (w >> 16) & 31:
                        lo = w & 0xFFFF
                        lo -= 0x10000 if lo & 0x8000 else 0
                        ra = (w >> 16) & 31  # addi ra, rb, lo: lis set rb
                    elif lo is not None and hi is None and op == 14 and (w >> 21) & 31 == ra and (w >> 16) & 31:
                        lo += (w & 0xFFFF) - (0x10000 if w & 0x8000 else 0)  # in two steps (Tetris Worlds' yacc parser)
                        ra = (w >> 16) & 31
                    elif lo is not None and hi is None and op == 15 and (w >> 21) & 31 == ra and not (w >> 16) & 31:
                        hi = w & 0xFFFF
                        far = j > 157
                if lo is not None and hi is not None:
                    break
            # found, but in the function before (discovery scans whole sections; SSX Tricky's r25): no code addresses there
            wrong = lo is not None and hi is not None and not (
                f.addr <= (img.word(((hi << 16) + lo) & 0xFFFFFFFF) or 0) < f.end)
            if (lo is None or hi is None or wrong) and count and near_cmp and not relative and not fixed:
                # the base set below, at the head of a loop the compiler moved after its body (Melee PAL's fighter
                # scripts): a lis/addi there whose table has exactly the cases, all near
                for ra in ((lwzx >> 16) & 31, (lwzx >> 11) & 31):
                    for a2 in range(addr + 4, min(f.end, addr + 4096), 4):
                        w = img.word(a2) or 0
                        if w >> 26 != 14 or (w >> 21) & 31 != ra or not (w >> 16) & 31:
                            continue
                        h = next((img.word(a2 - 4 * k) for k in range(1, 16) if (img.word(a2 - 4 * k) or 0) >> 16
                                  == (15 << 10 | ((w >> 16) & 31) << 5)), None)
                        if h is None:
                            continue
                        b = ((h & 0xFFFF) << 16) + (w & 0xFFFF) - (0x10000 if w & 0x8000 else 0) & 0xFFFFFFFF
                        es = [img.word(b + 4 * i) for i in range(count)]
                        if all(e is not None and f.addr <= e < f.end and abs(e - addr) < 0x10000 for e in es):
                            lo, hi, far = (b & 0xFFFF) - (0x10000 if b & 0x8000 else 0), (b + 0x8000) >> 16 & 0xFFFF, False
                            break
                    if lo is not None and hi is not None:
                        break
            if lo is None or hi is None or (far and not near_cmp):
                continue  # far from its base, only a switch (cmplwi; bgt right above): not a table of callbacks
            base = ((hi << 16) + lo) & 0xFFFFFFFF
            entries = []
            for i in range(count or 1024):
                e = img.word(base + 4 * i + (vb - fixed if fixed else 0))
                if relative and e is not None:
                    e = (e + base) & 0xFFFFFFFF
                if fixed and e is not None:
                    e = (e + vb - fixed) & 0xFFFFFFFF
                if e is None or not f.addr <= e < f.end:
                    break
                entries.append(e)
            if entries and (count is None or len(entries) == count):
                tables.append(entries)
    return tables


def _far_switch(gap):  # lis r3; addi r3; stw r3,8(r1); [gap]; cmplwi r0,1; bgt; lwz r3,8(r1); slwi; lwzx; mtctr; bctr
    code = [0x3C608001, 0x38630000, 0x90610008] + gap + [0x28000001, 0x41810010, 0x80610008, 0x5400103A, 0x7C03002E,
                                                         0x7C0903A6, 0x4E800420]
    img, f = Image(), type("F", (), {"addr": 0x80000000, "end": 0x80000000 + 4 * len(code)})
    img.add(0x80000000, struct.pack(f">{len(code)}I", *code))
    img.add(0x80010000, struct.pack(">2I", 0x80000000, 0x80000004))
    return find_jumptables(img, [f])


def _switch_two_addi():  # lis r9; addi r8, r9; addi r12, r8
    code = [0x28000001, 0x41810028, 0x3D208001, 0x39090000, 0x39880000, 0x540A103A, 0x7D8C502E, 0x7D8903A6, 0x4E800420]
    img, f = Image(), type("F", (), {"addr": 0x80000000, "end": 0x80000000 + 4 * len(code)})
    img.add(0x80000000, struct.pack(f">{len(code)}I", *code))
    img.add(0x80010000, struct.pack(">2I", 0x80000000, 0x80000004))
    return find_jumptables(img, [f])


assert _switch_two_addi() == [[0x80000000, 0x80000004]]
assert _far_switch([0x60000000] * 2000) == [[0x80000000, 0x80000004]]
assert _far_switch([0x60000000] * 1000 + [0x4E800020] + [0x60000000] * 999) == []  # another function's base


def _switch_after_another():  # lis r4; addi r4 (the function before's); blr; a switch on r4, set after its body
    code = [0x3C808002, 0x38840000, 0x4E800020, 0x28000001, 0x41810010, 0x5400103A, 0x7C04002E, 0x7C0903A6, 0x4E800420,
            0x3CA08001, 0x38850000, 0x4BFFFFE0]
    img, f = Image(), type("F", (), {"addr": 0x80000000, "end": 0x80000000 + 4 * len(code)})
    img.add(0x80000000, struct.pack(f">{len(code)}I", *code))
    img.add(0x80010000, struct.pack(">2I", 0x80000024, 0x80000028))
    return find_jumptables(img, [f])


assert _switch_after_another() == [[0x80000024, 0x80000028]]


def _shared_epilogue():  # f: stwu; bl sub; b out; sub: nop; out: addi r1; blr. sub returns to f's caller, not into f
    img, f = Image(), Func(0x80000000, 24, "f", "g_f")
    img.add(0x80000000, struct.pack(">6I", 0x9421FFF0, 0x48000009, 0x48000008, 0x60000000, 0x38210010, 0x4E800020))
    return Recompiler(img, [f], []).function(f)


def _resumed_loop():  # f: loop: blrl; b loop; blr. Eight handlers jump to the loop, the last one returns
    img, fs = Image(), [Func(0x80000000, 16, "f", "g_f")] + [Func(0x80000010 + 4 * i, 4, f"h{i}", f"g_h{i}") for i in range(9)]
    img.add(0x80000000, struct.pack(">13I", 0x60000000, 0x4E800021, 0x4BFFFFFC, 0x4E800020,
                                    *(0x48000000 | (-12 - 4 * i) & 0x3FFFFFC for i in range(8)), 0x4E800020))
    r = Recompiler(img, fs, [])
    return [r.function(r.by_addr[a]) for a in (0x80000000, 0x80000004, 0x80000010, 0x80000030)]


_loop = _resumed_loop()
assert ("ppc_call_indirect(c, t); while (c->lr != 0x80000008u) { switch (c->lr) { case 0x80000004u: goto L_80000004; } "
        "ppc_call_indirect(c, c->lr); } }") in _loop[0]
assert "c->lr = 0x80000004u;\n" in _loop[1] and "g_f_80000004(c); return;" in _loop[2] and "g_f" not in _loop[3]
assert "g_f_8000000C(c); if (c->lr != 0x80000008u) return;" in _shared_epilogue()


def texture_wrap_symbols(entries, img):
    # Budokai PAL has an unnamed GXInitTexObjWrapMode directly before
    # GXInitTexObjFilter. Guest writes to mode0 overwrite the host object tag.
    words = (0x80030000, 0x508007BE, 0x90030000, 0x80030000,
             0x50A0173A, 0x90030000, 0x4E800020)
    for i, (addr, size, name) in enumerate(entries[:-1]):
        if (size == 28 and name.startswith("fn_")
                and entries[i + 1] == (addr + size, 56, "GXInitTexObjFilter")
                and all(img.word(addr + j * 4) == word for j, word in enumerate(words))
                and not any(n == "GXInitTexObjWrapMode" for _, _, n in entries)):
            return entries[:i] + [(addr, size, "GXInitTexObjWrapMode")] + entries[i + 1:]
    return entries


def tennis_audio_symbols(entries, dol_path):
    # Mario Power Tennis PAL uses these anonymous 3D entry points. Both
    # must share the native mixer state with sndInit and sndUpdateEmitter.
    tennis_audio = {(0x800BDCD8, 0x4C, "fn_800BDCD8"): "sndAddEmitter2StudioEx",
                    (0x800BE4CC, 0x210, "fn_800BE4CC"): "sndAddListener"}
    if all(key in entries for key in tennis_audio):
        with open(dol_path, "rb") as dol:
            if hashlib.sha1(dol.read()).hexdigest() == "eac72aea5b676df0f1d05c8812a86ee138f92b2c":
                entries = [(a, size, tennis_audio.get((a, size, name), name))
                           for a, size, name in entries]
    return entries


def read_map(path):
    rows = []
    for line in open(path, encoding="utf-8"):
        p = line.split()
        if len(p) >= 3:
            rows.append((int(p[0], 16), int(p[1], 16), p[2]))
    return sorted(set(rows))


OWN_GX_STATE = re.compile(r"GX(SetVtxDesc|GetVtxDesc|GetTexObj\w*|InitTexObj\w*|InitLight\w*|SetDispCopy\w*)$")


def catch_pads(img, funcs):
    """C++ catch blocks, from the exception tables __init_cpp_exceptions registers: {function: [handler]}.
    Index entries (function, size | flags, table); a table: a 4-byte header, (start, size, action) ranges up to
    a zero word, then actions; CATCHBLOCK (12) and CATCHBLOCK32 (16) hold the handler's offset in the function."""
    init = next((f.addr for f in funcs if f.name == "__init_cpp_exceptions"), None)
    if init is None:
        return {}
    hi, info = {}, None
    for a in range(init, init + 64, 4):  # lis rX,hi / addi r3,rX,lo: _eti_init_info
        w = img.word(a) or 0
        if w >> 26 == 15:
            hi[(w >> 21) & 31] = (w & 0xFFFF) << 16
        elif w >> 26 == 14 and (w >> 21) & 31 == 3 and (w >> 16) & 31 in hi:
            info = (hi[(w >> 16) & 31] + s16(w & 0xFFFF)) & 0xFFFFFFFF
            break
    if info is None or img.word(info) is None:
        return {}
    start, end = img.word(info), img.word(info + 4)
    ents = sorted((img.word(e), img.word(e + 4), img.word(e + 8)) for e in range(start, end, 12))
    tables = sorted({t for _, _, t in ents}) + [start]
    sizes = {0: 0, 1: 2, 2: 6, 3: 10, 4: 6, 5: 10, 6: 10, 7: 10, 8: 14, 9: 18, 10: 6, 11: 10, 12: 10, 13: 2, 14: 0, 16: 14}
    out = {}
    for fa, fs, t in ents:
        lim = tables[tables.index(t) + 1]
        b = b"".join((img.word(x) or 0).to_bytes(4, "big") for x in range(t, lim, 4))
        off = 4
        while off + 4 <= len(b) and int.from_bytes(b[off:off + 4], "big"):
            off += 8
        off += 4
        while off + 2 <= len(b):
            typ = b[off] & 0x7F
            if typ == 15:
                size = 10 + 4 * int.from_bytes(b[off + 2:off + 4], "big")
            elif typ in sizes:
                size = sizes[typ]
            else:
                break
            if typ in (12, 16):
                pc = int.from_bytes(b[off + 8:off + (10 if typ == 12 else 12)], "big")
                if pc < fs & ~3:
                    out.setdefault(fa, set()).add(fa + pc)
            off += 2 + size
    return out


def landing_pads(words, base):
    """Where a throw lands in a function of GCC's older C++ (exceptions by setjmp and longjmp: Call of Duty 2: Big Red One).
    Before what may throw, it keeps four words: its r31, the address to land on, its back chain, its stack pointer (lis,
    addi rN / stw rN,4(rB) ... stw r1,12(rB)); __sjthrow puts r31 and r1 back and jumps there."""
    out, high, low = set(), {}, {}
    for i, w in enumerate(words):
        op, t, a = w >> 26, w >> 21 & 31, w >> 16 & 31
        if op == 36 and w & 0xFFFF == 4 and t in low and base < low[t] < base + 4 * len(words) and not low[t] & 3 \
                and 0x9020000C | a << 16 in words[i + 1:i + 12]:
            out.add(low[t])
        if op == 15 and not a:
            high[t] = (w & 0xFFFF) << 16
            low.pop(t, None)
        elif op == 14 and a in high:
            low[t] = (high[a] + s16(w & 0xFFFF)) & 0xFFFFFFFF
            if t != a:
                high.pop(t, None)
        elif op in (14, 32, 33, 34, 35, 40, 41, 42, 43, 7, 8, 12, 13):
            high.pop(t, None), low.pop(t, None)
        elif op in (10, 11) or 36 <= op <= 39 or 44 <= op <= 55:
            pass
        elif op in (16, 18):
            if w & 1:
                for r in (0, *range(3, 13)):
                    high.pop(r, None), low.pop(r, None)
        else:
            for r in (t, a):
                high.pop(r, None), low.pop(r, None)
    return out


def read_natives(directory):
    names = set()
    for root, _, files in os.walk(directory):
        for name in files:
            if name.endswith((".c", ".cpp")):
                text = open(os.path.join(root, name), encoding="utf-8").read()
                names.update(re.findall(r"PPC_NATIVE(?:_LATE)?\((\w+)\)", text))
    return names


def read_jumptables(path):
    # "jumptable_..." in most decomps, an anonymous "@804" in Sunshine's: the translator keeps only the tables
    # whose entries all land in one function
    rx = re.compile(r"^(?:jumptable_\w+|@\d+) = \.(?:data|rodata)\w*:0x([0-9A-Fa-f]+); // .*size:0x([0-9A-Fa-f]+)")
    out = []
    for line in open(path, encoding="utf-8"):
        m = rx.match(line)
        if m and "data:string" not in line and int(m.group(2), 16) >= 8 and int(m.group(2), 16) % 4 == 0:
            out.append((int(m.group(1), 16), int(m.group(2), 16)))
    return out


def put(path, text):
    """Write a generated file only when its text changes: ninja then rebuilds only what the change touched."""
    try:
        with open(path, encoding="utf-8") as old:
            if old.read() == text:
                return
    except OSError:
        pass
    with open(path, "w", encoding="utf-8") as out:
        out.write(text)


class Unchanged(io.StringIO):
    """A generated file written through put() when the with block ends."""
    def __init__(self, path):
        super().__init__()
        self.path = path

    def __exit__(self, *exc):
        if exc[0] is None:
            put(self.path, self.getvalue())
        return super().__exit__(*exc)


def processes(files):
    """How many translate at once: a processor and half a gigabyte of the memory left for each."""
    return max(1, min(pc.processors(), 6, pc.memory()[1] >> 29, files // 4))  # shortcut: beyond 6, what one process does alone is most of the time


def file_of(f, window):
    """The C file of a function: by its address, not by its rank. One function more (a module met while playing, a better list)
    then changes its own file, where a rank would move every function after it to another file and compile them all again.
    Modules are a few to a file: small, each starts at a round address (load_rels)."""
    window *= 4 if f.addr >= REL_VBASE else 1
    return f"code_{f.addr // window * window:08X}.c"


CALLED = re.compile(r"\b(g_\w+)\(c\)")


class Part:
    """Some of the C files: translated here, then written once all the functions are known."""
    def __init__(self, rc, funcs, out, window, mode):
        self.rc, self.funcs, self.out, self.window, self.mode = rc, funcs, out, window, mode

    def read(self):
        """what saved_registers.refusals() needs of each function, {function: flags it always sets}, and whether one catches C++ exceptions"""
        self.bodies = [self.rc.function(f) for f in self.funcs]
        self.set = [w for b in self.bodies if (w := small_data_writes(b))]
        self.names = [saved_registers.name_of(b) for b in self.bodies]
        throws = any("ppc_catch_slot" in b for b in self.bodies)
        if self.mode == "console":
            return [], {}, throws
        self.texts = [saved_registers.Text(b) for b in self.bodies]
        return ([(n, t.needs, t.saved, t.calls) for n, t in zip(self.names, self.texts)],
                {n: g for n, t in zip(self.names, self.texts) if (g := t.given_flags())}, throws)

    def needs(self, given):
        """what saved_registers.needed_flags() needs of each function"""
        return [] if self.mode == "console" else [(n, *t.needed_flags(given)) for n, t in zip(self.names, self.texts)]

    def stack(self, _):
        """what saved_registers.steady() needs of each function"""
        return [] if self.mode == "console" else [(n, t.stack()) for n, t in zip(self.names, self.texts)]

    def after(self, both):
        """what saved_registers.wanted_flags() needs of each function"""
        if self.mode == "console":
            return []
        self.known = saved_registers.lookups(*both)
        return [(n, t.wanted_flags(*self.known)) for n, t in zip(self.names, self.texts)]

    def write(self, refused, wanted, throws, small_data, stacks):
        bodies = self.bodies
        if self.mode != "console":
            bodies = saved_registers.rewritten(self.names, bodies, self.texts, refused, self.mode, throws, wanted, *self.known)[0]
        keeps, unknown = stacks
        bodies = [plain_stores(b) if self.mode == "console" else finished(b, small_data, self.mode == "check", None if n in unknown else keeps)
                  for n, b in zip(self.names, bodies)]
        no_fpcc = "" if self.rc.fprf or self.mode == "console" else "#define PPC_NO_FPCC\n"
        for name, some in itertools.groupby(zip(self.funcs, bodies), lambda p: file_of(p[0], self.window)):
            text = "\n\n".join(b for _, b in some)
            # what this file calls and nothing else: a list of all the functions would compile it again for each one that changes
            calls = "".join(f"void {n}(PPCContext* __restrict c);\n" for n in sorted(set(CALLED.findall(text))))
            put(os.path.join(self.out, name), f'#include <stdio.h>\n#define PPC_GENERATED\n{no_fpcc}#include "ppc.h"\n{calls}\n{text}\n')


IN_MEMORY = re.compile(r"(ea = c->r\[(1|2|13)\] \+ \(uint32_t\)-?\d+; )(st8|st16|st32|st64|psq_st|psq_stv)\(")


def plain_stores(body):
    """The stores next to the stack pointer, or to the two addresses of small data that the program's start sets for good (r2,
    r13), need no look for the hardware's registers (ppc.h). Not where a function (an exception handler) uses r2 as any other"""
    other = {n for n in ("2", "13") if f"c->r[{n}] = " in body}
    return IN_MEMORY.sub(lambda m: m[0] if m[2] in other else f"{m[1]}{m[3]}_sp(", body)


NEAR = re.compile(r"\{ uint32_t ea = (\w+|c->r\[\d+\]) \+ \(uint32_t\)(-?\d+); ([^{}]*) \}")
ACCESS = re.compile(r"\b((?:ld|st)(?:8|16|32|64)|psq_(?:lv|stv))((?:_sp)?)\(((?:c, &[^,]+, &[^,]+, )?)ea\b")


LITTLE_BEFORE = re.compile(r"(?<![\w\]])(r_\d+|c->r\[\d+\]) = (?:r_\d+|c->r\[\d+\]) (?:- |\+ \(uint32_t\)-)(\d+)u?;")
COPIED = re.compile(r"(?<![\w\]])(r_\d+|c->r\[\d+\]) = (r_\d+|c->r\[\d+\]);")


def near(body):
    """An access through a register and a distance: said so to the C (ppc.h), which sees that others go through the same register.
    Not the bytes after a register put a little before what it is for (a copy that starts with addi r4,r4,-4 and lwzu 4(r4)): with the
    first address of the memory it is still under it, and only the whole address is in it."""
    before = {m[1] for m in LITTLE_BEFORE.finditer(body) if int(m[2]) <= 64}
    while before and (more := {m[1] for m in COPIED.finditer(body) if m[2] in before} - before):
        before |= more

    def one(m):
        base, distance, rest = m.groups()
        if base in before and int(distance) > 0:
            return m[0]
        last = max((x.end() for x in ACCESS.finditer(rest)), default=0)
        if base.isdigit() or not last or "for (" in rest or f"{base} = " in rest[:last]:
            return m[0]
        rest = ACCESS.sub(lambda x: f"{x[1]}o{x[2]}({x[3]}{base}, {distance}", rest)
        return f"{{ uint32_t ea = {base} + (uint32_t){distance}; {rest} }}" if re.search(r"\bea\b", rest) else f"{{ {rest} }}"
    return NEAR.sub(one, body)


SMALL_DATA = 2, 13


def small_data_writes(body):
    """What this function does of these two registers: ({2 or 13: the constant it builds there}, those it writes as any register)"""
    built, other = {}, set()
    for n in SMALL_DATA:
        value, plain = None, False
        for t in re.findall(rf"c->r\[{n}\] = ([^;]*);", body):
            if m := re.fullmatch(r"0 \+ 0x(\w+)0000u", t):  # lis
                value = int(m[1], 16) << 16
            elif value is not None and (m := re.fullmatch(rf"c->r\[{n}\] (?:\| 0x(\w+)u|\+ (?:\(uint32_t\))?(-?\d+)u?)", t)):  # ori, addi
                value = value + (int(m[1], 16) if m[1] else int(m[2])) & 0xFFFFFFFF
            else:
                value, plain = None, plain or t != "ld32(ea)"  # (a context read back: OSLoadContext, longjmp)
        if value is not None and not plain:
            built[n] = value
        # an exception's code, which never runs here, uses r2 as any register: it reads or writes the machine's own registers;
        # ExPPC_LongJump gives r2 the value it saved
        if (value is not None or plain) and "ppc_sprs[" not in body and "c->msr" not in body and "ppc_catch_jump(" not in body:
            other.add(n)
    return (built, other) if built or other else None


def small_data_registers(writes):
    """{2 or 13: its value} where the program shows that it never changes: the functions that build both (the start of the
    program) agree, and no function writes it as any other register (a compiler that uses r2 so)"""
    starts = [built for built, _ in writes if len(built) == 2] or [built for built, other in writes if 13 in built and 13 in other]
    found = {}
    for n in SMALL_DATA:
        values = {b.get(n) for b in starts}
        if len(values) == 1 and None not in values and 0x80000000 <= min(values) < 0x81800000 \
                and all(built.get(n) in values for built, other in writes if n in other):
            found[n] = values.pop()
    return found


def known_registers(body, small_data, check):
    """Their value in the place of the registers that point at small data: an address known when compiling, not read from the
    context at each use. Not in a function that sets one"""
    for n, value in small_data.items():
        reg = f"c->r[{n}]"
        if reg in body and f"{reg} = " not in body:
            body = body.replace(reg, f"0x{value:08X}u")
            if check:
                name = saved_registers.name_of(body)
                body = body.replace(") {\n", f") {{\n    if ({reg} != 0x{value:08X}u) ppc_saved_register(\"{name}\", {n}, 1);\n", 1)
    return body


def finished(body, small_data, check=False, keeps=None):
    """What is said to the compiler once the registers are variables. keeps: the functions that leave the stack pointer where it
    was (None: this one's own is not understood)"""
    body = plain_stores(body)
    if keeps is not None and "c->r[1]" in body:
        body = saved_registers.stack_pointer(saved_registers.name_of(body), body, keeps, check)
    return known_registers(near(body), small_data, check)


def elsewhere(pipe):
    """A Part in a process of its own: read, then written with what the others found."""
    part, OVERLAYS[:], overlays = pipe.recv()
    OVERLAY_MAP.update(overlays)
    pipe.send((*part.read(), [(f.errors, f.native_reasons) for f in part.funcs], part.set))
    pipe.send(part.needs(pipe.recv()))
    pipe.send(part.after(pipe.recv()))
    pipe.send(part.stack(pipe.recv()))
    part.write(*pipe.recv())
    pipe.send(True)


def translate(rc, out, window, natives):
    """The code_*.c files, on several processors. Their names."""
    funcs, mode = rc.funcs, os.environ.get("DOLN_SAVED_REGISTERS", "")
    first = [i for i, f in enumerate(funcs) if not i or file_of(f, window) != file_of(funcs[i - 1], window)]  # of each file
    n = processes(len(first))
    ends = list(itertools.accumulate(f.end - f.addr for f in funcs))  # shared out by the size of the code
    cuts = sorted({0, len(funcs)} | {min(first, key=lambda i: abs(i - bisect.bisect_left(ends, ends[-1] * k / n))) for k in range(1, n)})
    parts, pipes = [Part(rc, funcs[a:b], out, window, mode) for a, b in itertools.pairwise(cuts)], []
    spawn = multiprocessing.get_context("spawn")
    for part in parts[1:]:
        part.rc = copy.copy(rc)
        lo, hi = part.funcs[0].addr, max(f.end for f in part.funcs)
        part.rc.code_relocs = {a: r for a, r in rc.code_relocs.items() if lo - 4 <= a < hi}
        here, there = spawn.Pipe()
        spawn.Process(target=elsewhere, args=(there,), daemon=True).start()
        there.close()
        pipes.append(here)
        here.send((part, OVERLAYS, OVERLAY_MAP))
    facts, given, throws = parts[0].read() if parts else ([], {}, False)
    shares, writes = [len(facts)], list(parts[0].set) if parts else []
    for part, pipe in zip(parts[1:], pipes):
        more, gives, catches, found, some = pipe.recv()  # (EOFError: it stopped, and has said why)
        writes += some
        shares.append(len(more))
        facts += more
        given.update(gives)
        throws |= catches
        for f, (f.errors, f.native_reasons) in zip(part.funcs, found):
            pass
    refused = saved_registers.refusals(facts, natives)
    small_data = {} if mode == "console" else small_data_registers(writes)

    def ask(question, what):
        """what each part answers, in order"""
        for pipe in pipes:
            pipe.send(what)
        found = getattr(parts[0], question)(what) if parts else []
        for pipe in pipes:
            found += pipe.recv()
        return found
    needs = saved_registers.needed_flags(ask("needs", given), natives)
    after = ask("after", (needs, given))
    wanted = saved_registers.wanted_flags(after, natives)
    stacks = ask("stack", None)
    stacks = saved_registers.steady(stacks), {n for n, called in stacks if called is None}
    at = list(itertools.accumulate(shares, initial=0))
    for k, pipe in enumerate(pipes, 1):
        pipe.send((refused[at[k]:at[k + 1]], wanted, throws, small_data, stacks))
    if parts:
        parts[0].write(refused[:shares[0]], wanted, throws, small_data, stacks)
    for pipe in pipes:
        pipe.recv()
    return [file_of(funcs[i], window) for i in first]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dol")
    ap.add_argument("map")
    ap.add_argument("out")
    ap.add_argument("--symbols")
    ap.add_argument("--natives", help="directory of runtime sources declaring PPC_NATIVE(name)")
    ap.add_argument("--setjmp", default="gcsetjmp,__setjmp",
                    help="comma-separated setjmp-like functions (their longjmp returns to the call site)")
    ap.add_argument("--iso", help="disc image, to translate the RELs that --config lists")
    ap.add_argument("--config", help="decomp-toolkit config.yml (REL list, their symbols and splits)")
    ap.add_argument("--saved-rels", help="folder of modules the game made itself, saved by the runtime at OSLink")
    ap.add_argument("--window", type=lambda n: int(n, 0), default=0x10000, help="bytes of the game's addresses in each C file")
    ap.add_argument("--trace", help="regex of function names that print a line when called (debugging)")
    args = ap.parse_args()

    img = load_dol(args.dol)
    used = set()
    entries = read_map(args.map)
    # MP7 PAL's imported symbols leave the music ring upload anonymous. Its caller
    # must upload into the same native MusyX buffer created by sndStreamAllocEx.
    if (0x800DDCB4, 0x494, "fn_800D8E44") in entries:
        with open(args.dol, "rb") as dol:
            if hashlib.sha1(dol.read()).hexdigest() == "1acac55e5a2bb127cb32f9e4d5117dc9d335f9a1":
                entries = [(a, size, "sndStreamARAMUpdate" if a == 0x800DDCB4 else name)
                           for a, size, name in entries]
    entries = tennis_audio_symbols(entries, args.dol)
    entries = texture_wrap_symbols(entries, img)
    funcs = [Func(a, s, n, c_name(n, a, used)) for a, s, n in entries]
    jumptables = []
    for base, size in (read_jumptables(args.symbols) if args.symbols else []):
        jumptables.append([img.word(base + i) for i in range(0, size, 4)])
    code_relocs, rel_sections, rel_modules, pointers = {}, [], [], {}
    if args.iso:  # with a config, the RELs it lists; without, every REL on the disc
        code_relocs, rel_jt, rel_sections, rel_modules, pointers = load_rels(args.iso, args.config, img, funcs, used, args.saved_rels)
        jumptables += rel_jt
    jumptables += find_jumptables(img, funcs)
    natives = read_natives(args.natives) if args.natives else set()
    for f in funcs:
        f.native = f.cname[2:] in natives  # by C name: a REL's "m406Dll:fn_1_6A44" is g_m406Dll_fn_1_6A44
    # A game with its own GX library (its calls inlined, Mario Power Tennis: GXInit named, GXLoadTexObj not) keeps
    # its state in its own variables and writes it to the pipe itself: the few calls it still makes that only set
    # or read that state run as the game wrote them (renamed, the native of that name staying unused)
    names = {f.name for f in funcs}
    if "GXInit" in names and "GXLoadTexObj" not in names:
        for f in funcs:
            if f.native and OWN_GX_STATE.match(f.name):
                f.native, f.cname = False, f.cname + "_game"
    pads = catch_pads(img, funcs)
    for f in funcs:
        if not f.native and not f.module:
            words = [img.word(a) for a in range(f.addr, f.end, 4)]
            if None not in words and (land := landing_pads(words, f.addr)):
                pads.setdefault(f.addr, set()).update(land)
        if f.addr in pads:
            f.catch_pads = sorted(p for p in pads[f.addr] if f.addr <= p < f.end)
            f.labels.update(f.catch_pads)
        # ExPPC_LongJump: puts back the catching function's registers and returns to its handler (mr r8,r5; mr r2,r4)
        f.catch_jump = img.word(f.addr) == 0x7CA82B78 and img.word(f.addr + 4) == 0x7C822378
    rc = Recompiler(img, funcs, jumptables, args.setjmp.split(","), code_relocs, pointers)
    rc.trace = re.compile(args.trace) if args.trace else None
    os.makedirs(args.out, exist_ok=True)

    files = translate(rc, args.out, args.window, saved_registers.read_natives(args.natives) if args.natives else ((), ()))
    for name in set(os.listdir(args.out)) - set(files):  # left by an earlier run: the build compiles every .c here
        if re.fullmatch(r"code_\w+\.c", name):
            os.remove(os.path.join(args.out, name))
    put(os.path.join(args.out, "funcs.h"), "#pragma once\n#include \"ppc.h\"\n" + "".join(
        f"void {f.cname}(PPCContext* __restrict c); /* 0x{f.addr:08X} {f.name.replace('*/', '* /')} */\n" for f in funcs))
    with Unchanged(os.path.join(args.out, "table.c")) as out:
        out.write('#include "funcs.h"\n\nconst PPCFuncEntry ppc_funcs[] = {\n')
        for f in funcs:
            cstr = f.name.replace("\\", "\\\\").replace('"', '\\"')  # names from other decomps may hold these
            out.write(f'    {{0x{f.addr:08X}u, {f.cname}, "{cstr}"}},\n')
        out.write(f"}};\nconst unsigned ppc_func_count = {len(funcs)};\n")
        out.write("\nconst PPCRelSection ppc_rel_sections[] = {\n")
        for mid, sec, vb, size in rel_sections:
            out.write(f"    {{{mid}, {sec}, 0x{vb:08X}u, 0x{size:X}u}},\n")
        out.write(f"    {{0, 0, 0, 0}}\n}};\nconst unsigned ppc_rel_section_count = {len(rel_sections)};\n")
        # how the runtime recognises a REL the game links: its id, code size and bss size
        out.write("\nconst PPCRelModule ppc_rel_modules[] = {\n")
        for index, mid, text, bss, name, fixed in rel_modules:
            out.write(f'    {{{index}, {mid}u, 0x{text:X}u, 0x{bss:X}u, "{name}", 0x{fixed:X}u}},\n')
        out.write(f'    {{0, 0, 0, 0, "", 0}}\n}};\nconst unsigned ppc_rel_module_count = {len(rel_modules)};\n')
        # natives that wrap a function this game does not have (another engine's): the wrapper is never
        # reached, but the C compiler still wants the translation it would call
        have = {f.cname for f in funcs if f.native}
        wanted = set()
        for root, _, names in os.walk(args.natives) if args.natives else []:
            for name in names:
                if name.endswith((".c", ".cpp")):
                    text = open(os.path.join(root, name), encoding="utf-8").read()
                    wanted.update(re.findall(r"\b(g_\w+)_orig\b", text))
        wanted.update("g_" + n for n in natives)  # a native made by a macro names its translation with ##
        # global variables the natives ask for by name (ppc_var("name")), from the symbols file when it names them
        var_names, var_addrs = set(), {}
        for root, _, names in os.walk(args.natives) if args.natives else []:
            for name in names:
                if name.endswith((".c", ".cpp")):
                    var_names.update(re.findall(r'ppc_var\("(\w+)"\)', open(os.path.join(root, name), encoding="utf-8").read()))
        for line in open(args.symbols, encoding="utf-8") if args.symbols and var_names else []:
            m = re.match(r"^(\w+) = \.\w+:0x([0-9A-Fa-f]+);", line)
            if m and m.group(1) in var_names:
                var_addrs[m.group(1)] = int(m.group(2), 16)
        out.write("\nconst PPCVar ppc_vars[] = {\n")
        for n in sorted(var_addrs):
            out.write(f'    {{"{n}", 0x{var_addrs[n]:08X}u}},\n')
        out.write(f'    {{"", 0}}\n}};\nconst unsigned ppc_var_count = {len(var_addrs)};\n')
        for cname in sorted(wanted - have):
            out.write(f'\nvoid {cname}_orig(PPCContext* __restrict c) '
                      f'{{ ppc_fatal(c, 0, "{cname[2:]} is not in this game"); }}\n')

    bad = [f for f in funcs if f.errors]
    native = [f for f in funcs if f.native_reasons and not f.native]
    with open(os.path.join(args.out, "report.txt"), "w", encoding="utf-8") as out:
        out.write(f"functions: {len(funcs)}\nreplaced by natives: {sum(f.native for f in funcs)}\n")
        out.write(f"untranslatable functions: {len(bad)}\n")
        for f in bad:
            for e in f.errors:
                out.write(f"  {f.name}: {e}\n")
        out.write(f"\nstill need a native replacement (touch hardware or privileged state): {len(native)}\n")
        for f in native:
            out.write(f"  0x{f.addr:08X} {f.name}: {', '.join(sorted(f.native_reasons))}\n")
    print(f"{len(funcs)} functions, {len(files)} files, {len(bad)} untranslatable, {len(native)} need native code")
    return 0


if __name__ == "__main__":
    sys.exit(main())
