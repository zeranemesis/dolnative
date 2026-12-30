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


def names_in(bits):
    return [x for x, b in BIT.items() if bits & b]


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
    __slots__ = ("label", "used", "load", "store", "place", "indexed", "ret", "jump", "stops", "calls", "test", "moves",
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

    def rewrite(self, name, kept, check, keep_stores):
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
        out = ["    " + " ".join(head)]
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


def in_variables(bodies, natives=((), ()), mode=""):
    """(the functions' text changed, how many registers). natives: read_natives()."""
    if mode == "console":
        return bodies, 0
    throws = any("ppc_catch_slot" in b for b in bodies)
    texts = [Text(b) for b in bodies]
    names = [name_of(b) for b in bodies]
    return rewritten(names, bodies, texts, refusals([(n, t.needs, t.saved, t.calls) for n, t in zip(names, texts)], natives), mode, throws)


def rewritten(names, bodies, texts, refused, mode, throws):
    out, count = [], 0
    for name, body, t, no in zip(names, bodies, texts, refused):
        kept = t.kept(no)
        count += len(kept)
        out.append(t.rewrite(name, kept, mode == "check", throws) if kept else body)
    return out, count


def name_of(body):
    return re.search(r"^void (g_\w+)\(", body, re.M)[1]
