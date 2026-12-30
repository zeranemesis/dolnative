"""The registers a function saves and gives back (r14-r31, f14-f31) become C variables of its translation.

The console's compilers save them on the stack at each call and read them back; translated as it stands, that is up to 36
stores and loads a call, and every one of them written to the context before each call. recomp.py passes its functions'
text here. A register is changed only when the text shows that nothing else sees it:
- saved in the first block, before any other use, and given back from the same place of the stack before every return;
- that place not touched otherwise, nor its address taken, and the stack pointer moved only at both ends (no alloca);
- no path uses it before the function gives it a value: a variable the programmer forgot to set holds what the caller left
  there (Melee clears its players' displays only when that is not 0);
- no function called reads it from its caller: pieces of functions, hand-written code, setjmp, thread switches, natives
  that look at it (from their source). Such a need goes up through the callers until one that saves the register.
In a game with C++ catch blocks the stack is still written (a throw reads the registers back from there): the context
then holds what the catching function, never changed, has in them.

The flags (each field of the condition register, the carry) become variables too, in the functions where none outlives a
call or the function: the compiler then keeps only the comparison a branch uses. Every function is looked at for that, as
hand-written code may hand a flag to the function it calls or back to its caller:
- needed: a path from its first line reads the flag before setting it, or calls a function that needs it;
- wanted: some caller, after the call, may read it before setting it, or returns to one that does.
A flag needed or wanted by the function, needed by one it calls, or read after a call without being set since, stays in
the context. A call by address needs what any function that no other names reads itself, and cr1's third bit (floating-point
arguments follow); what is read after such calls, in the same function, counts for all functions. A copy of the whole
register, but for known bits, counts for neither: compilers make one to give cr2 to cr4 back, the console's system to change
threads or in its exception handlers, that never run here.

DOLN_SAVED_REGISTERS=console at translation leaves everything as on the console; =check keeps both: the stack is written
as before, the context holds a mark while the variable is in use, and each return says if either was changed.
"""
import collections
import glob
import os
import re

SLOT = re.compile(r"\s*/\*\w+\*/ \{ uint32_t ea = c->r\[1\] \+ \(uint32_t\)(-?\d+); (.*) \}$")
CALL = re.compile(r"\b(g_\w+)\(c\)")
END = re.compile(r"\*/ (?:.*\{ )?return;(?: \})?$")
R11 = re.compile(r"\{ uint32_t ea = c->r\[11\] \+ \(uint32_t\)(-?\d+); ([^{}]*) \}")
HELPER = re.compile(r"(\s*/\*\w+\*/ )(c->lr = \w+;) ((?:" + R11.pattern.replace("(-?", "(?:-?").replace("([^", "(?:[^") + r" ?)+)$")
EVERY = frozenset([("r", n) for n in range(14, 32)] + [("f", n) for n in range(14, 32)])
BIT = {x: 1 << n for n, x in enumerate(sorted(EVERY))}  # sets of registers are numbers here: a bit for each
ALL = (1 << len(BIT)) - 1
NONE = {}
NAMED = re.compile(r"c->r\[(\d+)\]|c->(?:f|ps1)\[(\d+)\]|psq_(?:st|l)\(c, (\d+),")
ADDRESS = re.compile(r"= c->r\[1\] \+ (\d+)u;")
SET = re.compile(r"c->(r|f)\[(\d+)\](?:\.[du])? = ([^;]*);")
LABEL = re.compile(r"(L_\w+):")


FLAGS = (1 << 33) - 1  # the condition register, bit n of its numbering here 1 << n, and the carry
CARRY = 1 << 32
KEPT_FIELDS = 0xFFF << 8  # cr2 to cr4, that a function gives back as it found them
FLOATS_FOLLOW = 1 << 6


def field(n):
    return 15 << 4 * n


def in_fields(mask):
    """the flags of a mask on the register itself"""
    return sum(field(n) for n in range(8) if mask >> 28 - 4 * n & 15)


def flags(l):
    """(flags this line reads, flags it always sets)"""
    reads = sets = 0
    for n in re.findall(r"\bcr_bit\(c, (\d+)\)", l):
        reads |= 1 << int(n)
    for n in re.findall(r"\b(?:cmp_\w+|cr_set)\(c, (\d),", l):
        sets |= field(int(n))
    for n in re.findall(r"\bcr_put\(c, (\d+),", l):
        sets |= 1 << int(n)
    if "c->cr" in l:
        if m := re.search(r"c->cr = \(c->cr & 0x(\w+)u\)", l):  # mtcrf
            sets |= in_fields(~int(m[1], 16))
        elif m := re.search(r"\(c->cr >> (\d+)\) & 0xF", l):  # mcrf
            reads |= field((28 - int(m[1])) // 4)
        elif re.search(r"c->cr\b", l):
            reads |= FLAGS & ~CARRY
    if "c->xer_ca" in l:
        if re.search(r"c->xer_ca(?! = )", l):
            reads |= CARRY
        if "c->xer_ca = " in l:
            sets |= CARRY
    return reads, sets


def used_of(code, info, i):
    """The flags that matter of the register that line i copies: compilers copy it whole for one bit. 0: it goes to the
    stack (in the first lines of a function, to give cr2 to cr4 back at its end). None: not known"""
    everything = None
    to = re.search(r"c->r\[(\d+)\] = c->cr;$", code[i])
    if not to:
        return everything
    name = f"c->r[{to[1]}]"
    r = re.escape(name)
    found, seen, todo = 0, set(), [i + 1]
    while todo:
        n = todo.pop()
        while n < len(code) and n not in seen:
            seen.add(n)
            l, about = code[n], info[n]
            if name in l:
                if m := re.search(rf"\*/ (c->r\[\d+\]) = rotl32\({r}, (\d+)\) & 0x(\w+)u;(?! cmp.*{r})", l):
                    by, mask = int(m[2]), int(m[3], 16)
                    found |= sum(1 << b for b in range(32) if (1 << 31 - b << by | 1 << 31 - b >> 32 - by) & mask)
                    if m[1] == name:
                        break
                elif not found and len(seen) == n - i and re.search(rf" st32\(ea, {r}\); \}}$", l) and l.count(name) == 1:
                    return 0
                elif re.search(rf"\*/ {r} = [^;]*;$", l) and l.count(name) == 1:  # another value
                    break
                else:
                    return everything
            elif about.stops and "0" != to[1] and (about.calls or about.indirect or about.ret or "switch" in l or "ppc_" in l):
                return everything  # (r0 is worth nothing after a call or a return)
            if about.calls or about.indirect:
                break
            for g in about.goes:
                todo += [k for k, x in enumerate(info) if x.label == g]
            if not about.falls:
                break
            n += 1
    return found or None


def used(line):
    """Registers from 14 on that this line names."""
    s = 0
    for r, f, q in NAMED.findall(line):
        s |= BIT.get(("r", int(r)) if r else ("f", int(f or q)), 0)
    if m := "for (" in line and re.search(r"for \(int i = (\d+); i < 32", line):
        for n in range(int(m[1]), 32):
            s |= BIT.get(("r", n), 0)
    return s


def slots(line, load):
    """{register: place on the stack} this line saves (load: gives back)."""
    m = SLOT.match(line)
    if not m:
        return {}
    at, what = int(m[1]), m[2]
    q = re.fullmatch(r"c->r\[(\d+)\] = ld32\(ea\);" if load else r"st32\(ea, c->r\[(\d+)\]\);", what)
    if q:
        got = {("r", int(q[1])): at}
    elif q := re.fullmatch(r"for \(int i = (\d+); i < 32; i\+\+, ea \+= 4\) " + (r"c->r\[i\] = ld32\(ea\);" if load else r"st32\(ea, c->r\[i\]\);"), what):
        got = {("r", n): at + 4 * (n - int(q[1])) for n in range(int(q[1]), 32)}
    elif q := re.fullmatch(r"(?:c->f\[(\d+)\]\.u = ld64\(ea\);|psq_l\(c, (\d+), ea, 0, 0\);)" if load else
                           r"(?:st64\(ea, c->f\[(\d+)\]\.u\);|psq_st\(c, (\d+), ea, 0, 0\);)", what):
        got = {("f", int(q[1] or q[2])): at}
    else:
        return {}
    return {x: k for x, k in got.items() if x in EVERY}


class Line:
    """What the passes below look for in a line of C. The same few thousand lines make most of a game: each text is read
    once (read())."""
    __slots__ = ("reads", "sets", "whole", "indirect", "test_before", "plain", "label", "used", "load", "store", "place", "indexed", "ret", "jump", "stops", "calls", "test", "moves",
                 "address", "catches", "written", "goes", "falls")

    def __init__(self, l):
        m = l[0:2] == "L_" and LABEL.match(l)
        self.label = m[1] if m else None
        self.load = self.store = NONE
        self.place = None
        self.address = self.goes = ()
        self.indexed = self.moves = False
        self.used = self.written = 0
        self.test = "if (" in l
        if "c->" in l or "psq_" in l or "for (" in l:
            self.used = used(l)
            m = "ea = c->r[1] + " in l and SLOT.match(l)
            if m:
                self.place = int(m[1])
                self.load, self.store = slots(l, True) or NONE, slots(l, False) or NONE
            self.indexed = "c->r[i]" in l
            self.moves = "c->r[1] = " in l
            if "= c->r[1] + " in l and "c->r[1] = c->r[1]" not in l:
                self.address = tuple(map(int, ADDRESS.findall(l)))
            if self.used and not self.test:
                for x in self.load:
                    self.written |= BIT[x]
                for m in SET.finditer(l):  # the line's first word of it, and not from itself
                    bit = BIT.get((m[1], int(m[2])), 0)
                    if bit & ~self.written and not used(l[:m.start()]) & bit and not used(m[3]) & bit:
                        self.written |= bit
                if m := re.search(r"psq_l\(c, (\d+),", l):
                    self.written |= BIT.get(("f", int(m[1])), 0)
        leaves = "goto" in l or "return" in l
        self.jump = leaves and bool(re.search(r"\b(?:goto|return)\b", l))
        self.ret = leaves and bool(re.search(r"\breturn;", l))
        if leaves:
            self.goes = tuple(re.findall(r"goto (L_\w+);", l))
        self.falls = not self.jump or self.test or "switch (" in l  # may go on to the next line
        self.calls = tuple(CALL.findall(l)) if "(c)" in l else ()
        self.stops = bool(self.label or self.jump or self.calls or "ppc_call" in l
                          or ("switch" in l or "setjmp" in l) and re.search(r"\b(?:switch|setjmp)\b", l))
        self.catches = "setjmp" in l or "ppc_catch" in l
        self.test_before = bool(self.calls) and "if (" in l[:l.index(self.calls[0] + "(")]
        self.indirect = "ppc_call_indirect(" in l or "ppc_stack_jump(" in l
        self.reads, self.sets = flags(l) if "cr" in l or "cmp_" in l or "xer_ca" in l else (0, 0)
        self.whole = "c->cr;" in l or "(c->xer_so << 31) | (c->xer_ca << 29)" in l  # mfcr, mfxer
        self.plain = not (self.reads or self.sets or self.label or leaves or self.calls or self.indirect)


known = {}
PLACED = "    /*80000000*/ "  # what comes before each instruction
RETURN_TO = "c->lr = 0x80000000u;"


def read(line):
    if line[4:6] == "/*" and line[14:17] == "*/ ":
        line = line[17:]
        if line.startswith("c->lr = 0x") and line[19:20] == ";":  # the only addresses that most lines have
            line = line[20:]
            place = PLACED + RETURN_TO
        else:
            place = PLACED
    else:
        place = ""
    found = known.get((place, line))
    if found is None:
        found = known[place, line] = Line(place + line)
    return found


def one_by_one(code):
    """CodeWarrior's _savegpr_N and _restgpr_N, written in place of their call (r11: the stack pointer + n): one line each."""
    out = []
    for line in code:
        m = "c->r[11]" in line and HELPER.match(line)
        at = m and out and re.search(r"\*/ c->r\[11\] = c->r\[1\] \+ (\d+)u;$", out[-1])
        if at:
            out.append(m[1] + m[2])
            out += [f"{m[1]}{{ uint32_t ea = c->r[1] + (uint32_t){int(at[1]) + int(k)}; {what} }}" for k, what in R11.findall(m[3])]
        else:
            out.append(line)
    return out


def unset(code, registers):
    """Those of these registers that some path through the code (its Lines) reads before writing them."""
    labels = {l.label: i for i, l in enumerate(code) if l.label}
    found, state, todo = 0, {0: registers}, [0]  # state: those not written yet on some path to this line
    while todo:
        i = todo.pop()
        left = state[i]
        while left and i < len(code):
            l = code[i]
            found |= l.used & ~l.written & left
            left &= ~l.written
            for n in l.goes:
                n = labels.get(n)
                if n is not None and left & ~state.get(n, 0):
                    state[n] = state.get(n, 0) | left
                    todo.append(n)
            i += 1
            if not l.falls or not left & ~state.get(i, 0):
                break
            left = state[i] = state.get(i, 0) | left
    return found


def read_natives(folder):
    """(natives that look at their caller's registers, translations that natives still call), by their C names."""
    found, called = set(), set()
    for path in glob.glob(os.path.join(folder, "**", "*.c"), recursive=True):
        with open(path, encoding="utf-8") as f:
            text = f.read()
        called.update(re.findall(r"\bg_\w+_orig\b", text))
        if "##_orig" in text:  # a macro makes the name
            called.update(f"g_{word}_orig" for word in re.findall(r"\w+", text))
        for m in re.finditer(r"PPC_NATIVE(?:_LATE)?\((\w+)\)(.*?)(?=\nPPC_NATIVE|\n\}|\Z)", text, re.S):
            if re.search(r"c->r\[(?:1[4-9]|2\d|3[01])\]|int i = 1[34]; i < 32|int i = 0; i < 32|\bask\(|ppc_ask\(", m[2]):
                found.add("g_" + m[1])
    return found, called


NOTHING = Line("")


class Text:
    def __init__(self, body):
        self.lines = body.split("\n")
        self.first = next(i for i, l in enumerate(self.lines) if l.startswith("void g_")) + 1
        self.last = max((i for i, l in enumerate(self.lines) if l == "}"), default=self.first)  # (none: a function of one line)
        code = self.lines[self.first:self.last]
        while code and not code[-1].strip():
            code.pop()
        # what follows a last return is never reached
        self.falls = bool(code) and "falls through" in code[-1]
        if self.falls and len(code) > 1 and END.search(code[-2]) and "if (" not in code[-2]:
            code.pop()
            self.falls = False
        self.code = code = one_by_one(code)
        self.read = info = [read(l) for l in code]
        self.calls = {n for l in info for n in l.calls}
        self.saves = collections.defaultdict(list)  # register: [(line, place)]
        seen = 0
        for i, l in enumerate(info):
            if l.stops:
                break
            for x, at in l.store.items():
                if not seen & BIT[x] or x in self.saves:
                    self.saves[x].append((i, at))
            seen |= l.used
        touched = 0
        for l in info:
            touched |= l.used
        self.saved = sum(BIT[x] for x in self.saves)
        self.needs = touched & ~self.saved  # used without being saved: its caller's, or left changed for it
        if self.saves:
            saving = {i for s in self.saves.values() for i, _ in s}
            self.needs |= unset([NOTHING if i in saving else l for i, l in enumerate(info)], self.saved)
        self.steps = [l for l in info if not l.plain]
        self.labels = {l.label: i for i, l in enumerate(self.steps) if l.label}
        self.moved, self.copied = {}, 0  # {line of the steps that copies a whole register: what is used of it}, what may be used of it
        k, first = -1, True
        for i, l in enumerate(info):
            k += not l.plain
            if l.whole and l.reads:
                bits = used_of(code, info, i) if l.reads & ~CARRY else None
                self.moved[k] = bits or 0
                if bits is None:
                    self.copied |= l.reads
                elif not bits:
                    self.copied |= KEPT_FIELDS if first else l.reads
            first = first and not (l.stops or l.sets & ~CARRY)
        self.bare = any("ppc_sprs[" in l and re.search(r"ppc_sprs\[2(?:[67]|7[2-5])\]", l) for l in code)

    def reads(self, i):
        """the flags line i of the steps reads. A copy of the whole register, unless the bits used of it are known, reads none:
        to give it back, or for the flags just set; no compiler looks there for what a call or the caller left"""
        return self.moved.get(i, self.steps[i].reads)

    def given_flags(self):
        """the flags it sets on every path before it returns"""
        return FLAGS & ~self.unset_flags(lambda n: 0)[2]

    def needed_flags(self, given):
        """(flags read before they are set, [(function called, flags not set yet at that call)], whether it is an exception
        handler). given: {function: its given_flags()}"""
        found, calls, _ = self.unset_flags(lambda n: given.get(n, 0))
        return found, list(calls.items()), self.bare

    def unset_flags(self, given):
        """(flags read before they are set, {function called: flags not set yet at that call}, flags not set at some return)"""
        steps, found, state, todo, calls, end = self.steps, 0, {0: FLAGS}, [0], {}, 0
        while todo:
            i = todo.pop()
            left = state[i]
            while left and i < len(steps):
                l = steps[i]
                found |= self.reads(i) & left
                for n in l.calls + ((None,) if l.indirect else ()):
                    calls[n] = calls.get(n, 0) | left
                left &= ~l.sets
                if len(l.calls) == 1 and not l.indirect and not l.test_before:
                    left &= ~given(l.calls[0])
                if l.ret:
                    end |= left
                for n in l.goes:
                    n = self.labels.get(n)
                    if n is not None and left & ~state.get(n, 0):
                        state[n] = state.get(n, 0) | left
                        todo.append(n)
                i += 1
                if not l.falls:
                    break
                if i == len(steps):
                    end |= left
                if not left & ~state.get(i, 0):
                    break
                left = state[i] = state.get(i, 0) | left
        return found, calls, end

    def wanted_flags(self, needed):
        """{function called: flags that may be read after a call of it}, those twice: whatever the callers of this one read, and,
        33 bits further, those only if they are read after this one. The key "": before its first line, and in the calls"""
        steps = self.steps
        after_all = FLAGS << 33  # at the end: what the callers want
        live, again = [0] * len(steps) + [after_all], True
        while again:
            again = False
            for i in range(len(steps) - 1, -1, -1):
                l = steps[i]
                v = live[i + 1] if l.falls else 0
                for n in l.goes:
                    if n in self.labels:
                        v |= live[self.labels[n]]
                if l.ret:
                    v |= after_all
                r = self.reads(i)
                for n in l.calls + ((None,) if l.indirect else ()):
                    r |= needed(n)
                v = v & ~(l.sets | l.sets << 33) | r | r << 33
                if v != live[i]:
                    live[i] = v
                    again = again or bool(l.label)
        out = {"": live[0] if steps else after_all}
        for i, l in enumerate(steps):
            v = live[i + 1] if l.falls else 0
            if l.ret:
                v |= after_all
            if l.calls or l.indirect:
                for n in l.calls + ((None,) if l.indirect else ()):
                    out[n] = out.get(n, 0) | v
                    r = needed(n)
                    out[""] |= r | r << 33
        return out

    def free_flags(self, wanted, after):
        """The fields (0 to 7) and the carry (8) that can be variables. after: wanted_flags()"""
        if any(l.catches for l in self.read):
            return ()
        kept = wanted | self.copied
        for v in after.values():
            kept |= v & FLAGS
        changed = 0
        for l in self.steps:
            changed |= l.sets
        return tuple(n for n in range(9) if changed & (field(n) if n < 8 else CARRY) and not kept & (field(n) if n < 8 else CARRY))

    def kept(self, refused=0):
        """{register: (lines that save it, lines that give it back)} for those that can be variables."""
        code, out = self.read, {}
        if self.falls or not self.saved & ~refused or any(l.catches for l in code):
            return out
        moves = [i for i, l in enumerate(code) if l.moves]
        addresses = [k for l in code for k in l.address]
        returns = [i for i, l in enumerate(code) if l.ret]
        if not returns:
            return out
        touch, gives = collections.defaultdict(list), collections.defaultdict(list)  # {place: lines}, {register: lines}
        for i, l in enumerate(code):
            if l.place is not None:
                for k in {l.place, *l.load.values(), *l.store.values()}:
                    touch[k].append(i)
                for x in l.load:
                    gives[x].append(i)
        indexed = [i for i, l in enumerate(code) if l.indexed]
        for x, saves in self.saves.items():
            bit = BIT[x]
            if bit & refused:
                continue
            at = {k for _, k in saves}
            if len(at) != len(saves) or len(saves) > (1 if x[0] == "r" else 2) or any(min(at) <= k < max(at) + (4 if x[0] == "r" else 8) for k in addresses):
                continue
            back, safe, saving = [], True, {n for n, _ in saves}
            for i in sorted({i for k in at for i in touch[k]}.union(gives[x]) - saving):
                if code[i].load.get(x) not in at:  # its place used otherwise, or read from another
                    safe = False
                    break
                back.append(i)
            # from each return back to where it is given: no label, no jump, no other use between
            reached = set()
            for r in returns if safe else ():
                got = set()
                if not code[r].test:
                    for i in range(r - 1, -1, -1):
                        l = code[i]
                        if i in back:
                            got.add(i)
                        elif bit & l.used:
                            break
                        if l.label or l.jump:
                            break
                if len(got) != len(saves):
                    safe = False
                    break
                reached |= got
            # a lmw or stmw elsewhere, whose loop names its registers by a number: rewrite() would miss them
            if safe and any(bit & code[i].used and i not in saving and i not in back for i in indexed):
                safe = False
            if safe and reached == set(back) and all(i <= min(saving) or i > max(back) for i in moves):
                out[x] = ([n for n, _ in saves], back)
        return out

    def rewrite(self, name, kept, check, keep_stores, free=()):
        gone = collections.defaultdict(set)
        for x, (saves, back) in kept.items():
            for i in saves + back:
                gone[i].add(x)
        order = sorted(kept)
        variable = {x: f"{x[0]}_{x[1]}" for x in order}
        head = [f"uint32_t r_{n} = 0;" if t == "r" else f"__typeof__(c->f[0]) f_{n} = {{0}}; double ps1_{n} = 0;" for t, n in order]
        mark = {x: f"0x{0xBAD00000 + x[1]:X}u" for x in order}
        if check:
            for t, n in order:
                head.append(f"uint32_t was_r{n} = c->r[{n}]; c->r[{n}] = {mark[t, n]};" if t == "r" else
                            f"uint64_t was_f{n} = c->f[{n}].u; double was_ps{n} = c->ps1[{n}]; c->f[{n}].u = {mark[t, n]};")
        head += [f"uint32_t cr_{n} = 0;" if n < 8 else "uint32_t ca = 0;" for n in free]
        out = ["    " + " ".join(head)]
        flagged = sum(field(n) if n < 8 else CARRY for n in free)
        changed = sum(BIT[x] for x in kept)

        def plain(m):
            x = ("r" if m[1] == "r" else "f", int(m[2]))
            return m[0] if x not in kept else f"{m[1]}_{m[2]}"

        def paired(m):
            return m[0] if ("f", int(m[2])) not in kept else f"psq_{m[1]}v(c, &f_{m[2]}.d, &ps1_{m[2]},"

        for i, line in enumerate(self.code):
            if i in gone:
                load = bool(slots(line, True))
                if keep_stores and not load and not check:
                    out.append(line)
                    continue
                for x, at in slots(line, load).items():
                    t, n = x
                    ea = f"c->r[1] + (uint32_t){at}"
                    if x not in kept:  # (one of a stmw)
                        out.append(f"    c->r[{n}] = ld32({ea});" if load else f"    st32({ea}, c->r[{n}]);")
                    elif check and t == "r":
                        out.append(f"    if (ld32({ea}) != was_r{n}) ppc_saved_register(\"{name}\", {n}, 0);" if load else f"    st32({ea}, was_r{n});")
                    elif check and "st64" in line:
                        out.append(f"    st64({ea}, was_f{n});")
                    elif check and "ld64" in line:
                        out.append(f"    if (ld64({ea}) != was_f{n}) ppc_saved_register(\"{name}\", {32 + n}, 0);")
                continue
            if check and re.search(r"\breturn;", line):
                for t, n in order:
                    out.append(f"    if (c->r[{n}] != {mark[t, n]}) ppc_saved_register(\"{name}\", {n}, 1); c->r[{n}] = was_r{n};" if t == "r" else
                               f"    if (c->f[{n}].u != {mark[t, n]}) ppc_saved_register(\"{name}\", {32 + n}, 1); c->f[{n}].u = was_f{n}; c->ps1[{n}] = was_ps{n};")
            if self.read[i].used & changed:
                line = re.sub(r"psq_(st|l)\(c, (\d+),", paired, re.sub(r"c->(r|f|ps1)\[(\d+)\]", plain, line))
            if (self.read[i].reads | self.read[i].sets) & flagged:
                line = with_flags(line, free)
            out.append(line)
        return "\n".join(self.lines[:self.first] + out + self.lines[self.last:])


def refusals(facts, natives=((), ())):
    """For each function, the registers that cannot be variables of it because a function it calls, or itself, takes them
    from its caller. facts: (name, needs, saved, calls) of each."""
    needs = [need for _, need, _, _ in facts]
    by_name = {name: i for i, (name, _, _, _) in enumerate(facts)}
    for n, i in by_name.items():
        if n.endswith("_orig") and n not in natives[1]:  # replaced: never run
            needs[i] = 0
    for n in natives[0]:
        i = by_name.setdefault(n + "_orig", len(needs))
        if i == len(needs):
            needs.append(0)
        needs[i] |= ALL
    find = lambda n: by_name.get(n, by_name.get(n + "_orig"))  # noqa: E731
    callees = [[k for k in map(find, calls) if k is not None] for _, _, _, calls in facts]
    callers = collections.defaultdict(list)
    for i, called in enumerate(callees):
        for k in called:
            if k != i:
                callers[k].append(i)
    # (the console's thread switch, that the runtime's threads replace: only the functions that call it are left alone)
    switch = [by_name.get("g_OSSaveContext"), by_name.get("g_OSLoadContext")]
    wave = [i for i in by_name.values() if needs[i] and i not in switch]
    while wave:  # a function that does not save it hands the need on to its callers
        i = wave.pop()
        for up in callers[i]:
            more = needs[i] & ~facts[up][2] & ~needs[up]
            if more:
                needs[up] |= more
                wave.append(up)
    out = []
    for i, called in enumerate(callees):
        refused = needs[i]
        for k in called:
            refused |= needs[k]
        out.append(refused)
    return out


def with_flags(line, free):
    """The line with these fields (8: the carry) in variables."""
    def compared(m):
        return m[0] if int(m[2]) not in free else f"cr_{m[2]} = {m[1]}v(c, "

    def put(m):
        n, k = int(m[1]) // 4, 3 - int(m[1]) % 4
        return m[0] if n not in free else f"cr_{n} = cr_{n} & ~{1 << k}u | ({m[2]} & 1u) << {k};"

    def bit(m):
        n = int(m[1])
        return m[0] if n // 4 not in free else f"(cr_{n // 4} >> {3 - n % 4} & 1u)"

    def moved(m):
        n = (28 - int(m[1])) // 4
        return m[0] if n not in free else f"cr_{n}"
    fields = [n for n in free if n < 8]
    if m := re.search(r"c->cr = \(c->cr & 0x(\w+)u\) \| \((\S+) & 0x\w+u\);", line):  # mtcrf
        return line + "".join(f" cr_{n} = {m[2]} >> {28 - 4 * n} & 0xFu;" for n in fields if not int(m[1], 16) >> 28 - 4 * n & 15)
    if fields and line.endswith(" = c->cr;"):  # mfcr
        rest = 0xFFFFFFFF & ~sum(0xF0000000 >> 4 * n for n in fields)
        return line[:-1] + f" & 0x{rest:08X}u" + "".join(f" | cr_{n} << {28 - 4 * n}" for n in fields) + ";"
    line = re.sub(r"\bcr_put\(c, (\d+), (.*)\);$", put, line)
    line = re.sub(r"\bcr_bit\(c, (\d+)\)", bit, line)
    line = re.sub(r"\(c->cr >> (\d+)\) & 0xF", moved, line)
    line = re.sub(r"\b(cmp_\w+|cr_set)\(c, (\d), ", compared, line)
    return line.replace("c->xer_ca", "ca") if 8 in free else line


def needed_flags(facts, natives=((), ())):
    """{function: flags it needs}, None: a call by address. facts: (name, *Text.needed_flags()) of each"""
    find = lambda n: n if n in needs else n + "_orig"  # noqa: E731
    # (exception handlers never run: they work on registers that only the console has)
    needs, callers = {None: FLOATS_FOLLOW}, collections.defaultdict(list)
    for name, need, _, bare in facts:
        needs[name] = 0 if name.endswith("_orig") and name not in natives[1] or name in UNSEEN or bare else need
    named = {find(callee) for name, _, calls, _ in facts for callee, _ in calls if callee and callee != name}
    for name, _, calls, _ in facts:
        for callee, left in calls:
            if callee is None or find(callee) in needs:
                callers[callee and find(callee)].append((name, left))
    for name, _, _, _ in facts:
        if name not in named:
            needs[None] |= needs[name]
    wave = [n for n, v in needs.items() if v]
    while wave:
        n = wave.pop()
        for up, left in callers[n]:
            more = needs[n] & left & ~needs[up]
            if more and up not in UNSEEN:
                needs[up] |= more
                wave.append(up)
    for n in list(needs):
        if n and n.endswith("_orig"):
            needs.setdefault(n[:-5], needs[n])
    return {n: v for n, v in needs.items() if v}


# (the console's thread switch, that the runtime's threads replace)
UNSEEN = ("g_OSSaveContext", "g_OSLoadContext", "g_OSSaveContext_orig", "g_OSLoadContext_orig")


def wanted_flags(facts):
    """{function: flags its callers may read after it}. facts: (name, Text.wanted_flags()) of each"""
    wanted, anywhere = collections.defaultdict(int), 0
    calls = {name: [(n, v) for n, v in after.items() if n != ""] for name, after in facts}
    wave = list(calls)
    while wave:
        name = wave.pop()
        for callee, v in calls.get(name, ()):
            more = v & FLAGS | v >> 33 & (wanted[name] | anywhere)
            if callee is None:
                if v & FLAGS & ~anywhere:  # of any function (but not what the callers of this one read: no code returns a flag so far)
                    anywhere |= v & FLAGS
                    wave = list(calls)
            else:
                for n in (callee, callee + "_orig"):
                    if more & ~wanted[n]:
                        wanted[n] |= more
                        wave.append(n)
    return {name: wanted[name] | anywhere for name in calls if wanted[name] | anywhere}


def in_variables(bodies, natives=((), ()), mode=""):
    """(the functions' text changed, how many registers). natives: read_natives()."""
    if mode == "console":
        return bodies, 0
    throws = any("ppc_catch_slot" in b for b in bodies)
    texts = [Text(b) for b in bodies]
    names = [name_of(b) for b in bodies]
    refused = refusals([(n, t.needs, t.saved, t.calls) for n, t in zip(names, texts)], natives)
    given = {n: t.given_flags() for n, t in zip(names, texts)}
    needs = needed_flags([(n, *t.needed_flags(given)) for n, t in zip(names, texts)], natives)
    after = [t.wanted_flags(lambda n: needs.get(n, 0)) for t in texts]
    return rewritten(names, bodies, texts, refused, mode, throws, after, wanted_flags(list(zip(names, after))))


def rewritten(names, bodies, texts, refused, mode, throws, after, wanted):
    out, count = [], 0
    for name, body, t, no, a in zip(names, bodies, texts, refused, after):
        kept, free = t.kept(no), t.free_flags(wanted.get(name, 0), a)
        count += len(kept)
        out.append(t.rewrite(name, kept, mode == "check", throws, free) if kept or free else body)
    return out, count


def name_of(body):
    return re.search(r"^void (g_\w+)\(", body, re.M)[1]
