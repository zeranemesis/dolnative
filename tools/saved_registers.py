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

The registers that no function gives back (r0, r3-r12, f0-f13, ctr) and the flags (condition register, carry) are variables
everywhere: the context gets their value before a call or a return only for those that somebody may read, and gives it back
after a call only for those read there. The compiler then forgets the rest, such as every comparison but for the branch that
follows it. Which ones are read is looked up through all the functions, as hand-written code may hand over any of them:
- needed: a path from a function's first line reads it before setting it, or calls a function that needs it;
- wanted: some caller, after the call, may read it before setting it, or returns to one that does.
A native needs all the arguments' registers, whatever its source seems to read (it may do so in a macro, a function it hands
the context to, a structure that holds it), and the others that its source names. A call by address needs the arguments'
registers, and what any function that no other names reads itself; a jump by address, all that its function has; what is read
after such calls counts for all functions, and so do the registers of a result. But a flag so read counts only in the function that made the call, and a
copy of the whole condition register, but for known bits, counts for neither: compilers make one to give cr2 to cr4 back,
the console's system to change threads or in its exception handlers, that never run here.

The stack pointer is a variable too in each function that moves it as compilers do (Text.stack()): down once by a constant, up
by as much before it returns. The context has it at all times, for what looks at it there; the variable only saves reading it
again after each store and call. It is taken back after a call of anything that is not shown to leave it where it was.

DOLN_SAVED_REGISTERS=console at translation leaves everything as on the console; =check keeps both: the stack is written
as before, the context holds a mark while the variable is in use, and each return says if either was changed. The registers
that nobody gives back and the flags get worthless values in the context at each call and return that is said to read none
of them: code that reads one all the same goes wrong there and then.
"""
import collections
import glob
import os
import re

SLOT = re.compile(r"\s*/\*\w+\*/ \{ uint32_t ea = c->r\[1\] \+ \(uint32_t\)(-?\d+); (.*) \}$")
CALL = re.compile(r"\b(g_\w+)\(c\)")
HAND = re.compile(r"\b(?:g_\w+\(c\)|ppc_call_indirect\(c, [^;]*\)|ppc_(?:stack_jump|task_start|task_resume)\(c, [^;]*\));")
HAND_ALL = re.compile(HAND.pattern + r"( if \(c->lr != \w+\) return;)?")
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


# What a function may hand to another besides: a bit for each here.
FLAGS = (1 << 33) - 1  # the condition register, bit n of its numbering here 1 << n, and the carry
CARRY = 1 << 32
KEPT_FIELDS = 0xFFF << 8  # cr2 to cr4, that a function gives back as it found them
FLOATS_FOLLOW = 1 << 6
PLACE = {("r", n): 1 << 33 + k for k, n in enumerate([0, *range(3, 13)])}
PLACE |= {(t, n): 1 << at + n for t, at in (("f", 44), ("ps1", 58)) for n in range(14)}  # (a register of two singles is two places)
PLACE[("ctr", 0)] = 1 << 72
WIDTH = 73
TEMPS = sum(PLACE.values())
ARGUMENTS = sum(b for (t, n), b in PLACE.items() if t == "r" and 3 <= n <= 10 or t in ("f", "ps1") and n)
RESULTS = PLACE["r", 3] | PLACE["r", 4] | PLACE["f", 1] | PLACE["ps1", 1]
TEMP = re.compile(r"c->(r|f|ps1)\[(\d+)\]|c->(ctr)\b|psq_(?:st|l)\(c, (\d+),")
FROM = re.compile(r"for \(int i = (\d+); i < 32")
WRITTEN = re.compile(r"c->(r|f|ps1)\[(\d+)\](?:\.[du])? ?(?:[-+*/|&^]|<<|>>)?=(?!=)|c->(ctr) ?(?:=(?!=)|[-+][-+=])|psq_l\(c, (\d+),")
SETS = re.compile(r"\s*c->(?:(r|f|ps1)\[(\d+)\](?:\.[du])?|(ctr)) = ")


def temps(text):
    """The places that this C names."""
    found = 0
    for t, n, ctr, q in TEMP.findall(text):
        if q:
            found |= PLACE.get(("f", int(q)), 0) | PLACE.get(("ps1", int(q)), 0)
        else:
            found |= PLACE.get((t or ctr, int(n or 0)), 0)
    return found


def temps_of(l):
    """(places this line reads before setting them, places it always sets, places it names, places it may write)"""
    named = temps(l)
    writes = sum({PLACE.get((t or ctr or "f", int(n or q or 0)), 0) for t, n, ctr, q in WRITTEN.findall(l)}
                 | {PLACE.get(("ps1", int(q)), 0) for *_, q in WRITTEN.findall(l) if q})
    if m := FROM.search(l) if "for (" in l else None:  # lmw, stmw
        some = sum(PLACE.get(("r", n), 0) for n in range(int(m[1]), 32))
        load = "c->r[i] = " in l
        return named | (0 if load else some), some if load else 0, named | some, writes | (some if load else 0)
    if not named:
        return 0, 0, 0, 0
    reads = sets = 0
    # srawi's two cases set the same register
    if m := re.search(r"if \(n > 31\) \{ (c->r\[\d+\] = )[^{}]*\} else \{ (c->r\[\d+\] = )[^{}]*\}", l):
        if m[1] == m[2]:
            l = l[:m.start()] + m[1] + "s; " + l[m.end():]
    always = True
    for text in re.split(r"[;{}]", l[17:] if l[4:6] == "/*" else l):
        if always and re.search(r"\b(?:if|else|switch|while|for)\b", text):
            always = False
        to = 0
        while m := SETS.match(text):
            to |= PLACE.get((m[1] or m[3], int(m[2] or 0)), 0)
            text = text[m.end():]
        if m := re.match(r"\s*psq_l\(c, (\d+),", text):
            to |= PLACE.get(("f", int(m[1])), 0) | PLACE.get(("ps1", int(m[1])), 0)
            text = text[m.end():]
        reads |= temps(text) & ~sets
        if always:
            sets |= to
    assert not sets & ~writes, l
    return reads, sets, named, writes


EVERYTHING = (1 << WIDTH) - 1
AT_END = EVERYTHING << WIDTH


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
    __slots__ = ("reads", "sets", "named", "writes", "whole", "indirect", "hands", "maybe", "leaves", "label", "used", "load", "store", "place", "indexed", "ret", "jump", "stops", "calls", "test", "moves",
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
        self.stops = bool(self.label or self.jump or self.calls or "ppc_call" in l or "ppc_task_" in l
                          or ("switch" in l or "setjmp" in l) and re.search(r"\b(?:switch|setjmp)\b", l))
        self.catches = "setjmp" in l or "ppc_catch" in l
        self.indirect = "ppc_call_indirect(" in l or "ppc_stack_jump(" in l or "ppc_task_" in l and "ppc_task_slot" not in l
        self.hands = self.calls + ((None,) if self.indirect else ())
        self.maybe = self.leaves = False
        if self.hands:
            m = HAND.search(l)
            self.maybe = len(self.hands) > 1 or bool(re.search(r"\b(?:if|switch)\b", l[:m.start()]))  # it may not call, or something else
            self.leaves = l.startswith(" return;", m.end())
        self.reads, self.sets = flags(l) if "cr" in l or "cmp_" in l or "xer_ca" in l else (0, 0)
        reads, sets, self.named, writes = temps_of(l)
        self.reads |= reads
        self.sets |= sets
        for n in range(8):
            if (self.reads | self.sets) & field(n):
                self.named |= field(n)
        self.named |= (self.reads | self.sets) & CARRY
        self.writes = writes | self.sets & FLAGS  # (a line that sets a flag always does)
        for n in range(8):
            if self.sets & field(n):
                self.writes |= field(n)
        self.whole = "c->cr;" in l or "(c->xer_so << 31) | (c->xer_ca << 29)" in l  # mfcr, mfxer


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


FRAME = re.compile(r"\*/ \{ uint32_t ea = c->r\[1\] \+ \(uint32_t\)(-\d+); st32(?:_sp)?\(ea, c->r\[1\]\); c->r\[1\] = ea; \}$")
UNFRAME = re.compile(r"\*/ c->r\[1\] = c->r\[1\] \+ (\d+)u;$")


def steady(facts):
    """The functions that leave the stack pointer where it was. facts: (name, Text.stack()) of each"""
    calls = dict(facts)
    callers, wave = collections.defaultdict(list), [n for n, called in calls.items() if called is None]
    for n, called in calls.items():
        for k in called or ():
            callers[k].append(n)
    lost = set(wave)
    while wave:
        for up in callers[wave.pop()]:
            if up not in lost:
                lost.add(up)
                wave.append(up)
    return calls.keys() - lost


def stack_pointer(name, body, keeps, check):
    """The stack pointer of this function in a variable. keeps: steady()'s"""
    out = []
    for line in body.replace("c->r[1]", "sp").replace("sp = ", "c->r[1] = sp = ").split("\n"):
        if "(c" in line and (check or any(n not in keeps for n in CALL.findall(line)) or "ppc_" in line):
            line = HAND_ALL.sub(lambda m: m[0] + (f' if (c->r[1] != sp) ppc_saved_register("{name}", 1, 1);' if check else " sp = c->r[1];"), line)
        out.append(line)
    return re.sub(r"^(void g_\w+\(.*\) \{)$", r"\1\n    uint32_t sp = c->r[1];", "\n".join(out), count=1, flags=re.M)


MACRO = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)((?:.*\\\n)*.*)", re.M)


def with_macros(text, macros):
    """This C, and after it the macros it uses, and those that these use: LIGHT_CALL reads the r3 that no GXInitLight* names
    (left unset at the call, lights went to any address: Mario Party 5 had lost them, and memory with them)."""
    seen, new = set(), {w for w in re.findall(r"\w+", text) if w in macros}
    while new:
        seen |= new
        more = "\n".join(macros[w] for w in sorted(new))
        text += "\n" + more
        new = {w for w in re.findall(r"\w+", more) if w in macros} - seen
    return text


def read_natives(folder):
    """(natives that look at their caller's registers, translations that natives still call, {native: what it needs in the
    registers that nobody gives back}), by their C names."""
    found, called, needs, shared = set(), set(), {}, {}
    for path in glob.glob(os.path.join(folder, "**", "*.h"), recursive=True):
        with open(path, encoding="utf-8") as f:
            shared.update(MACRO.findall(f.read()))
    for path in glob.glob(os.path.join(folder, "**", "*.c"), recursive=True):
        with open(path, encoding="utf-8") as f:
            text = f.read()
        macros = {**shared, **dict(MACRO.findall(text))}
        called.update(re.findall(r"\bg_\w+_orig\b", text))
        if "##_orig" in text:  # a macro makes the name
            called.update(f"g_{word}_orig" for word in re.findall(r"\w+", text))
        for m in re.finditer(r"PPC_NATIVE(?:_LATE)?\((\w+)\)(.*?)(?=\nPPC_NATIVE|\n\}|\Z)", text, re.S):
            body = with_macros(m[2], macros)
            if re.search(r"c->r\[(?:1[4-9]|2\d|3[01])\]|int i = 1[34]; i < 32|int i = 0; i < 32|\bask\(|ppc_ask\(", body):
                found.add("g_" + m[1])
            need = ARGUMENTS | temps(body) & ~PLACE["ctr", 0] | (PLACE["ctr", 0] if "c->ctr" in body else 0)
            if re.search(r"c->(?:r|f|ps1)\[[^\]]*[^\]\d]", body):  # a register by its number
                need |= TEMPS
            if "c->cr" in body or "c->xer" in body:
                need |= FLAGS
            needs["g_" + m[1]] = needs.get("g_" + m[1], 0) | need
    return found, called, needs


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
        self.moved, self.copied = {}, 0  # {line that copies a whole register: what is used of it}, what may be used of it
        first = True
        for i, l in enumerate(info):
            if l.whole and l.reads & FLAGS:
                bits = used_of(code, info, i) if l.reads & FLAGS & ~CARRY else None
                self.moved[i] = l.reads & ~FLAGS | (bits or 0)
                if bits is None:
                    self.copied |= l.reads & FLAGS
                elif not bits:
                    self.copied |= KEPT_FIELDS if first else l.reads & FLAGS
            first = first and not (l.stops or l.sets & FLAGS & ~CARRY)
        self.bare = any("ppc_sprs[" in l and re.search(r"ppc_sprs\[2(?:[67]|7[2-5])\]", l) for l in code)
        # straight lines: (what they read before setting it, what they always set, the last one)
        self.blocks, self.writes, self.labels, reads, sets, writes = [], [], {}, 0, 0, 0
        for i, l in enumerate(info):
            if l.label:
                self.labels[l.label] = len(self.blocks)
            reads |= self.moved.get(i, l.reads) & ~sets
            sets |= l.sets
            writes |= l.writes
            if l.jump or l.hands or i + 1 == len(info) or info[i + 1].label:
                self.blocks.append((reads, sets, l))
                self.writes.append(writes)
                reads = sets = writes = 0

    def stack(self):
        """the functions called, if the stack pointer is where it was at every return as long as they leave it alone; None: not shown"""
        if not self.read:
            return None
        code, at, todo = self.read, {0: 0}, [0]  # at: how far it is from where it was, before each line
        if self.falls or any(l.catches or l.indexed and (m := FROM.search(t)) and int(m[1]) < 2 for l, t in zip(code, self.code)):
            return None
        labels = {l.label: i for i, l in enumerate(code) if l.label}
        while todo:
            i = todo.pop()
            l, here = code[i], at[i]
            if l.moves:
                m = FRAME.search(self.code[i]) or UNFRAME.search(self.code[i])
                if not m:
                    return None
                here += int(m[1])
            if l.ret and here and "switch (c->ctr" not in self.code[i]:  # (a compiler's jump table: its default is never taken)
                return None
            for n in [labels[n] for n in l.goes if n in labels] + ([i + 1] if l.falls and i + 1 < len(code) else []):
                if n not in at:
                    at[n] = here
                    todo.append(n)
                elif at[n] != here:
                    return None
        return self.calls

    def given_flags(self):
        """what it sets on every path before it returns (fields given back as they came are not)"""
        return EVERYTHING & ~self.unset_flags(lambda n: 0)[2] & ~self.copied

    def needed_flags(self, given):
        """(what is read before being set, [(function called, what is not set yet at that call)], whether it is an exception
        handler). given: {function: its given_flags()}"""
        found, calls, _ = self.unset_flags(lambda n: given.get(n, 0))
        return found, list(calls.items()), self.bare

    def unset_flags(self, given):
        """(what is read before being set, {function called: what is not set yet at that call}, what is not set at some return)"""
        blocks, found, state, todo, calls, end = self.blocks, 0, {0: EVERYTHING}, [0], {}, 0
        while todo:
            i = todo.pop()
            left = state[i]
            while left and i < len(blocks):
                reads, sets, l = blocks[i]
                found |= reads & left
                left &= ~sets
                for n in l.hands:
                    calls[n] = calls.get(n, 0) | left
                if l.hands and not l.maybe:
                    left &= ~given(l.hands[0])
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
                if i == len(blocks):
                    end |= left
                if not left & ~state.get(i, 0):
                    break
                left = state[i] = state.get(i, 0) | left
        return found, calls, end

    def exchanges(self, mine, wanted, needed, given):
        """For the places in variables (mine): (those taken from the context at the first line, [those given to it at the
        end of each block, by a call or a return], [those taken back after each call], [those that only the variable has
        there]). A place is given only if its variable
        may be newer than the context, and taken only if a line here reads it or a later call or return must give it."""
        blocks, newer, todo = self.blocks, [0] * len(self.blocks), [0]
        seen = {0}
        goes = [[self.labels[n] for n in l.goes if n in self.labels] + ([i + 1] if l.falls and i + 1 < len(blocks) else [])
                for i, (_, _, l) in enumerate(blocks)]
        while todo:
            i = todo.pop()
            l = blocks[i][2]
            v = 0 if l.hands and not l.maybe else newer[i] | self.writes[i]
            for n in goes[i]:
                if n not in seen or v & ~newer[n]:
                    seen.add(n)
                    newer[n] |= v
                    todo.append(n)
        gives = []
        for i, (_, _, l) in enumerate(blocks):
            v = 0
            if l.hands:
                after = self.after_call(i)
                v = (after | after >> WIDTH & wanted) & (EVERYTHING if l.maybe else ~given(l.hands[0])) | sum_of(map(needed, l.hands))
                if l.leaves and None in l.hands:  # a jump by address, that may lead further on in this very function: with all it has
                    v = EVERYTHING
            elif l.ret or l.falls and i + 1 == len(blocks):
                v = wanted
            gives.append(v & mine & (newer[i] | self.writes[i]))
        live, takes, again = [0] * len(blocks), [0] * len(blocks), True
        while again:
            again = False
            for i in range(len(blocks) - 1, -1, -1):
                reads, sets, l = blocks[i]
                after = sum_of(live[n] for n in goes[i])
                v = (gives[i] | (0 if l.hands and not l.maybe else after)) & ~sets | reads & mine
                if l.hands:
                    takes[i] = 0 if l.leaves else after
                if v != live[i]:
                    live[i] = v
                    again = True
        stale = [(newer[i] | self.writes[i]) & mine & ~gives[i] for i in range(len(blocks))]
        return live[0] if blocks else 0, gives, takes, stale

    def after_call(self, i):
        """what is read after the call that ends block i: the last two halves of wanted_flags()'s"""
        l = self.blocks[i][2]
        v = AT_END if l.ret else 0
        if not l.leaves:
            v |= self.live[i + 1]
        return v

    def wanted_flags(self, needed, given):
        """{function called: what may be read after a call of it}, those twice: whatever the callers of this one read, and,
        WIDTH bits further, those only if they are read after this one"""
        blocks = self.blocks
        self.live = live = [0] * len(blocks) + [AT_END]
        again = True
        while again:
            again = False
            for i in range(len(blocks) - 1, -1, -1):
                reads, sets, l = blocks[i]
                v = live[i + 1] if l.falls else 0
                for n in l.goes:
                    if n in self.labels:
                        v |= live[self.labels[n]]
                if l.hands:
                    after = self.after_call(i)
                    if not l.maybe:
                        v = 0
                        gives = given(l.hands[0])
                        after &= ~(gives | gives << WIDTH)
                    v |= after
                    for n in l.hands:
                        v |= needed(n)
                elif l.ret:
                    v |= AT_END
                v = v & ~(sets | sets << WIDTH) | reads
                if v != live[i]:
                    live[i] = v
                    again = True
        out = {}
        for i, (_, _, l) in enumerate(blocks):
            for n in l.hands:
                out[n] = out.get(n, 0) | self.after_call(i)
        return out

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

    def rewrite(self, name, kept, check, keep_stores, wanted, needed, given):
        gone = collections.defaultdict(set)
        for x, (saves, back) in kept.items():
            for i in saves + back:
                gone[i].add(x)
        order = sorted(kept)
        variable = {x: f"{x[0]}_{x[1]}" for x in order}
        head = [f"uint32_t r_{n} = 0;" if t == "r" else f"__typeof__(c->f[0]) f_{n} = {{0}}; double ps1_{n} = 0;" for t, n in order]
        # a float's mark is a whole number that a float holds: a function called may keep it with psq_st and psq_l
        mark = {x: f"0x{0xBAD00000 + x[1]:X}u" if x[0] == "r" else f"0x{0xC2D00000 + x[1]:X}00000000ull" for x in order}
        if check:
            for t, n in order:
                head.append(f"uint32_t was_r{n} = c->r[{n}]; c->r[{n}] = {mark[t, n]};" if t == "r" else
                            f"uint64_t was_f{n} = c->f[{n}].u; double was_ps{n} = c->ps1[{n}]; c->f[{n}].u = {mark[t, n]};")
        # the registers that nobody gives back, and the flags
        mine = 0
        if not any(l.catches for l in self.read):
            mine = sum_of(l.named for l in self.read)
        free = tuple(n for n in range(9) if mine & (field(n) if n < 8 else CARRY))
        flagged = mine & FLAGS
        first, gives, takes, stale = self.exchanges(mine, wanted, needed, given)
        first |= self.copied & mine
        for t, n in (x for x, b in PLACE.items() if mine & b):
            from_context = first & PLACE[t, n]
            head.append(f"uint32_t r_{n} = {f'c->r[{n}]' if from_context else 0};" if t == "r" else
                        f"__typeof__(c->f[0]) f_{n} = {f'c->f[{n}]' if from_context else '{0}'};" if t == "f" else
                        f"double ps1_{n} = {f'c->ps1[{n}]' if from_context else 0};" if t == "ps1" else
                        f"uint32_t ctr = {'c->ctr' if from_context else 0};")
        head += [f"uint32_t cr_{n} = {f'c->cr >> {28 - 4 * n} & 0xFu' if first & field(n) else 0};" if n < 8 else
                 f"uint32_t ca = {'c->xer_ca' if first & CARRY else 0};" for n in free]
        out = ["    " + " ".join(head)]
        ends, k = {}, 0  # {line: the block that it ends}
        for i, l in enumerate(self.read):
            if l.jump or l.hands or i + 1 == len(self.read) or self.read[i + 1].label:
                ends[i] = k
                k += 1
        changed = sum(BIT[x] for x in kept)

        def plain(m):
            n = int(m[2])
            return f"{m[1]}_{n}" if ("r" if m[1] == "r" else "f", n) in kept or mine & PLACE.get((m[1], n), 0) else m[0]

        def paired(m):
            return m[0] if ("f", int(m[2])) not in kept and not mine & PLACE.get(("f", int(m[2])), 0) else f"psq_{m[1]}v(c, &f_{m[2]}.d, &ps1_{m[2]},"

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
            l = self.read[i]
            if l.used & changed or l.named & mine & ~FLAGS:
                line = re.sub(r"psq_(st|l)\(c, (\d+),", paired, re.sub(r"c->(r|f|ps1)\[(\d+)\]", plain, line)).replace("c->ctr", "ctr")
                if l.indexed and (some := l.named & mine & (l.sets if l.sets else l.reads) & TEMPS):  # a loop: lmw, stmw
                    line = line + " " + get(some) if l.sets else line.replace("for (int i", put(some) + " for (int i", 1)
            if (l.reads | l.sets) & flagged:
                line = with_flags(line, free)
            if mine and l.hands:
                before = put(gives[ends[i]]) + (spoil(stale[ends[i]]) if check else "")
                if "ppc_stack_jump(" in line and mine & PLACE["ctr", 0] and "c->ctr = ctr; " not in before:
                    before += "c->ctr = ctr; "  # where a new task starts (longjmp.c)
                back = get(takes[ends[i]])
                line = HAND_ALL.sub(lambda m: before + m[0] + back, line)
            elif l.ret and (before := put(gives[ends[i]]) + (spoil(stale[ends[i]]) if check else "")):
                line = re.sub(r"\breturn;", lambda m: f"{{ {before}return; }}", line)
            out.append(line)
        if self.read and self.read[-1].falls and not self.read[-1].hands and gives[-1]:
            out.append("    " + put(gives[-1]))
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


def sum_of(sets):
    found = 0
    for x in sets:
        found |= x
    return found


def put(places):
    """C that gives these places' values to the context."""
    out = "".join(f"c->{t}[{n}] = {t}_{n}; " if t != "ctr" else "c->ctr = ctr; " for (t, n), b in PLACE.items() if places & b)
    out += "".join(f"cr_set(c, {n}, cr_{n}); " for n in range(8) if places & field(n))
    return out + ("c->xer_ca = ca; " if places & CARRY else "")


def spoil(places):
    """C that leaves worthless values of these places in the context."""
    out = "".join(f"c->{t}[{n}]{'.u' * (t == 'f')} = {'0x7FF8BAD0BAD00000ull' if t == 'f' else '-1.5e300' if t == 'ps1' else f'0x{0xBAD00000 + n:X}u'}; "
                  if t != "ctr" else "c->ctr = 0xBAD00040u; " for (t, n), b in PLACE.items() if places & b)
    # (each flag for itself: the others of its field have just been given)
    out += "".join(f"cr_set(c, {n}, cr_{n} ^ 0x{sum(8 >> b for b in range(4) if places >> 4 * n + b & 1):X}u); " for n in range(8) if places & field(n))
    return out + ("c->xer_ca = !ca; " if places & CARRY else "")


def get(places):
    """C that takes them back from it."""
    out = "".join(f" {t}_{n} = c->{t}[{n}];" if t != "ctr" else " ctr = c->ctr;" for (t, n), b in PLACE.items() if places & b)
    out += "".join(f" cr_{n} = c->cr >> {28 - 4 * n} & 0xFu;" for n in range(8) if places & field(n))
    return out + (" ca = c->xer_ca;" if places & CARRY else "")


def needed_flags(facts, natives=((), (), {})):
    """{function: what it needs}, None: a call by address. facts: (name, *Text.needed_flags()) of each"""
    by_native = natives[2] if len(natives) > 2 else {}
    find = lambda n: n if n in needs else n + "_orig"  # noqa: E731
    needs, callers = {None: FLOATS_FOLLOW | ARGUMENTS}, collections.defaultdict(list)
    for name, need, _, bare in facts:
        # (exception handlers never run: they work on registers that only the console has)
        needs[name] = need & ~FLAGS if name in UNSEEN or bare else need
        if name.endswith("_orig") and name not in natives[1]:  # never run: a native does it
            needs[name] = ARGUMENTS
    named = {find(callee) for name, _, calls, _ in facts for callee, _ in calls if callee and callee != name}
    for name, _, calls, _ in facts:
        for callee, left in calls:
            if callee is None or find(callee) in needs:
                callers[callee and find(callee)].append((name, left))
            else:  # written by hand elsewhere
                needs[name] |= left & by_native.get(callee, ARGUMENTS)
    for name, _, _, bare in facts:
        if name not in named:
            needs[None] |= needs[name] & (ARGUMENTS if name in UNSEEN or bare else EVERYTHING)
    for name, need in by_native.items():
        if name + "_orig" in needs:
            needs[name + "_orig"] |= need
    wave = [n for n, v in needs.items() if v]
    while wave:
        n = wave.pop()
        for up, left in callers[n]:
            more = needs[n] & left & ~needs[up]
            if up in UNSEEN:
                more &= ~FLAGS
            if more:
                needs[up] |= more
                wave.append(up)
    for n in list(needs):
        if n and n.endswith("_orig"):
            needs.setdefault(n[:-5], needs[n])
    for n, need in by_native.items():
        needs.setdefault(n, need)
    return needs


# (the console's thread switch, that the runtime's threads replace)
UNSEEN = ("g_OSSaveContext", "g_OSLoadContext", "g_OSSaveContext_orig", "g_OSLoadContext_orig")


def wanted_flags(facts, natives=((), ())):
    """{function: what its callers may read after it}. facts: (name, Text.wanted_flags()) of each"""
    wanted, anywhere = collections.defaultdict(int, {n: TEMPS for n in natives[1]}), RESULTS
    calls = {name: list(after.items()) for name, after in facts}
    wave = list(calls)
    while wave:
        name = wave.pop()
        for callee, v in calls.get(name, ()):
            direct, more = v & EVERYTHING, v & EVERYTHING | v >> WIDTH & (wanted[name] | anywhere)
            if callee is None:
                more = direct | more & ~FLAGS
                if more & ~anywhere:
                    anywhere |= more
                    wave = list(calls)
            else:
                for n in (callee, callee + "_orig"):
                    if more & ~wanted[n]:
                        wanted[n] |= more
                        wave.append(n)
    return {name: wanted[name] | anywhere for name in calls}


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
    needed, gives = lookups(needs, given)
    wanted = wanted_flags([(n, t.wanted_flags(needed, gives)) for n, t in zip(names, texts)], natives)
    return rewritten(names, bodies, texts, refused, mode, throws, wanted, needed, gives)


def lookups(needs, given):
    """What a call needs and gives, for a function's name: all the arguments for one that is not known."""
    return lambda n: needs.get(n, ARGUMENTS), lambda n: given.get(n, 0)


def rewritten(names, bodies, texts, refused, mode, throws, wanted, needed, given):
    out, count = [], 0
    for name, t, no in zip(names, texts, refused):
        kept = t.kept(no)
        count += len(kept)
        out.append(t.rewrite(name, kept, mode == "check", throws, wanted.get(name, RESULTS), needed, given))
    return out, count


def name_of(body):
    return re.search(r"^void (g_\w+)\(", body, re.M)[1]
