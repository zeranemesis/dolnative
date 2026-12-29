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


def used(line):
    """Registers from 14 on that this line names."""
    s = {("r", int(n)) for n in re.findall(r"c->r\[(\d+)\]", line)}
    s |= {("f", int(a or b)) for a, b in re.findall(r"c->(?:f|ps1)\[(\d+)\]|psq_(?:st|l)\(c, (\d+),", line)}
    m = re.search(r"for \(int i = (\d+); i < 32", line)
    if m:
        s |= {("r", n) for n in range(int(m[1]), 32)}
    return s & EVERY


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


def one_by_one(code):
    """CodeWarrior's _savegpr_N and _restgpr_N, written in place of their call (r11: the stack pointer + n): one line each."""
    out = []
    for line in code:
        m = HELPER.match(line)
        at = m and out and re.search(r"\*/ c->r\[11\] = c->r\[1\] \+ (\d+)u;$", out[-1])
        if at:
            out.append(m[1] + m[2])
            out += [f"{m[1]}{{ uint32_t ea = c->r[1] + (uint32_t){int(at[1]) + int(k)}; {what} }}" for k, what in R11.findall(m[3])]
        else:
            out.append(line)
    return out


def unset(code, registers):
    """Those of these registers that some path through the code reads before writing them."""
    labels = {m[1]: i for i, l in enumerate(code) if (m := re.match(r"(L_\w+):", l))}
    steps = []  # line: (read, written, next lines)
    for i, l in enumerate(code):
        written = set()
        if "if (" not in l:
            written |= set(slots(l, True))
            for m in re.finditer(r"c->(r|f)\[(\d+)\](?:\.[du])? = ([^;]*);", l):  # the line's first word of it, and not from itself
                me = re.compile(rf"c->(?:{'f|ps1' if m[1] == 'f' else 'r'})\[{m[2]}\]")
                if not me.search(l, 0, m.start()) and not me.search(m[3]):
                    written.add((m[1], int(m[2])))
            if m := re.search(r"psq_l\(c, (\d+),", l):
                written.add(("f", int(m[1])))
        to = [labels[n] for n in re.findall(r"goto (L_\w+);", l) if n in labels]
        if not re.search(r"\b(?:goto|return)\b", l) or "if (" in l or "switch (" in l:
            to.append(i + 1)
        steps.append((used(l) & registers - written, written, to))
    found, state, todo = set(), {0: set(registers)}, [0]  # state: those not written yet on some path to this line
    while todo:
        i = todo.pop()
        if i >= len(code):
            continue
        read, written, to = steps[i]
        found |= read & state[i]
        left = state[i] - written
        for n in to:
            if n not in state or left - state[n]:
                state[n] = state.get(n, set()) | left
                todo.append(n)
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
        self.calls = {n for l in code for n in CALL.findall(l)}
        self.saves = collections.defaultdict(list)  # register: [(line, place)]
        seen = set()
        for i, l in enumerate(code):
            if re.match(r"L_\w+:", l) or re.search(r"\b(?:goto|return|switch|setjmp)\b", l) or CALL.search(l) or "ppc_call" in l:
                break
            for x, at in slots(l, False).items():
                if x not in seen or x in self.saves:
                    self.saves[x].append((i, at))
            seen |= used(l)
        touched = set().union(*map(used, code)) if code else set()
        self.needs = touched - set(self.saves)  # used without being saved: its caller's, or left changed for it
        if self.saves:
            saving = {i for s in self.saves.values() for i, _ in s}
            self.needs |= unset(["" if i in saving else l for i, l in enumerate(code)], set(self.saves))

    def kept(self):
        """{register: (lines that save it, lines that give it back)} for those that can be variables."""
        code, out = self.code, {}
        if self.falls or any("setjmp" in l or "ppc_catch" in l for l in code):
            return out
        moves = [i for i, l in enumerate(code) if re.search(r"c->r\[1\] = ", l)]
        addresses = [int(k) for l in code for k in re.findall(r"= c->r\[1\] \+ (\d+)u;", l) if "c->r[1] = c->r[1]" not in l]
        returns = [i for i, l in enumerate(code) if re.search(r"\breturn;", l)]
        if not returns:
            return out
        places = [m and int(m[1]) for m in map(SLOT.match, code)]
        for x, saves in self.saves.items():
            at = {k for _, k in saves}
            if len(at) != len(saves) or len(saves) > (1 if x[0] == "r" else 2) or any(min(at) <= k < max(at) + (4 if x[0] == "r" else 8) for k in addresses):
                continue
            back, safe = [], True
            for i, l in enumerate(code):
                if places[i] is None or i in [n for n, _ in saves]:
                    continue
                given, stored = slots(l, True), slots(l, False)
                if x in given and given[x] in at:
                    back.append(i)
                elif x in given or places[i] in at or at & (set(given.values()) | set(stored.values())):
                    safe = False
            # from each return back to where it is given: no label, no jump, no other use between
            reached = set()
            for r in returns if safe else ():
                got = set()
                if "if (" not in code[r]:
                    for i in range(r - 1, -1, -1):
                        if i in back:
                            got.add(i)
                        elif x in used(code[i]):
                            break
                        if re.match(r"L_\w+:", code[i]) or re.search(r"\b(?:goto|return)\b", code[i]):
                            break
                if len(got) != len(saves):
                    safe = False
                reached |= got
            # a lmw or stmw elsewhere, whose loop names its registers by a number: rewrite() would miss them
            lines = {n for n, _ in saves} | set(back)
            if any(i not in lines and "c->r[i]" in l and x in used(l) for i, l in enumerate(code)):
                safe = False
            if safe and reached == set(back) and all(i <= min(n for n, _ in saves) or i > max(back) for i in moves):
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
            line = re.sub(r"c->(r|f|ps1)\[(\d+)\]", plain, line)
            out.append(re.sub(r"psq_(st|l)\(c, (\d+),", paired, line))
        return "\n".join(self.lines[:self.first] + out + self.lines[self.last:])


def in_variables(bodies, natives=((), ()), mode=""):
    """(the functions' text changed, how many registers). natives: read_natives()."""
    if mode == "console":
        return bodies, 0
    throws = any("ppc_catch_slot" in b for b in bodies)
    texts = [Text(b) for b in bodies]
    names = [re.search(r"^void (g_\w+)\(", b, re.M)[1] for b in bodies]
    by_name = dict(zip(names, texts))
    for n, t in by_name.items():
        if n.endswith("_orig") and n not in natives[1]:  # replaced: never run
            t.needs = set()
    for n in natives[0]:
        by_name.setdefault(n + "_orig", Text(f"void {n}_orig(PPCContext* c) {{\n}}")).needs |= EVERY
    find = lambda n: by_name.get(n) or by_name.get(n + "_orig")
    callers = collections.defaultdict(list)
    for t in texts:
        for n in t.calls:
            if (callee := find(n)) is not None and callee is not t:
                callers[id(callee)].append(t)
    # (the console's thread switch, that the runtime's threads replace: only the functions that call it are left alone)
    switch = [by_name.get("g_OSSaveContext"), by_name.get("g_OSLoadContext")]
    wave = [t for t in by_name.values() if t.needs and t not in switch]
    while wave:  # a function that does not save it hands the need on to its callers
        t = wave.pop()
        for up in callers[id(t)]:
            more = t.needs - set(up.saves) - up.needs
            if more:
                up.needs |= more
                wave.append(up)
    count = 0
    out = []
    for name, body, t in zip(names, bodies, texts):
        wanted = set().union(*[find(n).needs for n in t.calls if find(n)]) if t.calls else set()
        kept = {x: v for x, v in t.kept().items() if x not in wanted | t.needs}
        count += len(kept)
        out.append(t.rewrite(name, kept, mode == "check", throws) if kept else body)
    return out, count
