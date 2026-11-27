"""Name functions by what they call: an SDK function keeps the same sequence of calls across SDK versions
even when its code changed. A function of the target is given a reference function's name when the named
functions it calls, in order, are those the reference function calls (at least two, matching no other).

Then by link order: unnamed functions between two SDK functions (named in Dolphin's database) take the names
that lie between the same two functions in a reference game, when there are as many of them (GXSetTevKColor
between GXSetTevColorS10 and GXSetTevKColorSel: too small or changed for the other ways).

python call_names.py [--dsy totaldb.dsy] target.dol target_symbols.txt out_symbols.txt ref1.dol ref1_symbols.txt [...]
Repeated until nothing changes: each new name makes more call sequences known.
"""
import struct
import sys

import port_symbols


def calls(read, addr, size):
    code = read(addr, size)
    out = []
    for k in range(0, len(code) - 3 if code else 0, 4):
        w = struct.unpack_from(">I", code, k)[0]
        if w >> 26 == 18 and w & 1:
            li = w & 0x03FFFFFC
            out.append(((li - (1 << 26) if li & 0x02000000 else li) + (0 if w & 2 else addr + k)) & 0xFFFFFFFF)
    return out


def sequences(read, lines):
    """{function index: list of callee addresses}, {address: name}"""
    funcs = list(port_symbols.functions(lines))
    name = {a: n for _, n, a, _ in funcs}
    return funcs, name, {k: calls(read, a, s) for k, (_, _, a, s) in enumerate(funcs)}


def key(seq, name):
    named = [name[t] for t in seq if t in name and not port_symbols.UNNAMED.match(name[t])]
    return tuple(named) if len(named) >= 2 and len(named) == len(seq) else None


def gaps(lines, ref_orders, sdk):
    """Names for runs of unnamed functions between two SDK names, from the references' link order."""
    funcs = list(port_symbols.functions(lines))
    taken = {n for _, n, _, _ in funcs}
    out, added = list(lines), 0
    named = [k for k, f in enumerate(funcs) if not port_symbols.UNNAMED.match(f[1])]
    for a, c in zip(named, named[1:]):
        run = c - a - 1
        A, C = funcs[a][1], funcs[c][1]
        if not run or A not in sdk or C not in sdk:
            continue
        picks = set()
        for order, index, sizes in ref_orders:
            if A in index and C in index and index[C] - index[A] - 1 == run:
                names = order[index[A] + 1:index[C]]
                # sizes close to the reference's (another library between the same two names: no)
                if all(sizes[n] <= 2 * funcs[k][3] and funcs[k][3] <= 2 * sizes[n]
                       for k, n in zip(range(a + 1, c), names)):
                    picks.add(tuple(names))
        if len(picks) != 1:
            continue
        new = next(iter(picks))
        if any(port_symbols.UNNAMED.match(n) or n in taken for n in new):
            continue
        for k, n in zip(range(a + 1, c), new):
            out[funcs[k][0]] = out[funcs[k][0]].replace(funcs[k][1], n, 1)
            taken.add(n)
            added += 1
    return out, added


def run(target_dol, lines, refs, sdk=frozenset()):
    ref_keys = {}
    ref_orders = []
    for dol, rlines in refs:
        fs = sorted(port_symbols.functions(rlines), key=lambda f: f[2])
        order = [n for _, n, _, _ in fs]
        ref_orders.append((order, {n: i for i, n in enumerate(order)}, {n: sz for _, n, _, sz in fs}))
        funcs, name, seqs = sequences(port_symbols.dol_reader(dol), rlines)
        for k, seq in seqs.items():
            fk = key(seq, name)
            n = funcs[k][1]
            if fk and not port_symbols.UNNAMED.match(n):
                ref_keys.setdefault(fk, set()).add(n)
    read = port_symbols.dol_reader(target_dol)
    out = list(lines)
    total = 0
    while True:
        funcs, name, seqs = sequences(read, out)
        taken = set(name.values())
        count = {}
        for k, seq in seqs.items():
            if port_symbols.UNNAMED.match(funcs[k][1]):
                fk = key(seq, name)
                if fk:
                    count.setdefault(fk, []).append(k)
        added = 0
        for fk, ks in count.items():
            names = ref_keys.get(fk)
            if len(ks) != 1 or not names or len(names) != 1:
                continue
            new = next(iter(names))
            if new in taken:
                continue
            i, old = funcs[ks[0]][0], funcs[ks[0]][1]
            out[i] = out[i].replace(old, new, 1)
            taken.add(new)
            added += 1
        out, more = gaps(out, ref_orders, sdk)
        added += more
        total += added
        if not added:
            return out, total


def _selftest():
    sym = lambda n, a: f"{n} = .text:0x{a:08X}; // type:function size:0x10"  # noqa: E731
    ref = [sym("A", 0x80000000), sym("B", 0x80000010), sym("C", 0x80000020), sym("D", 0x80000030)]
    order = ["A", "B", "C", "D"]
    ro = (order, {x: i for i, x in enumerate(order)}, {x: 0x10 for x in order})
    tgt = [sym("A", 0x80001000), sym("fn_80001010", 0x80001010), sym("D", 0x80001020)]
    out, n = gaps(tgt, [ro], {"A", "D"})
    assert n == 0, out  # two in the reference, one here: no name
    tgt = [sym("A", 0x80001000), sym("fn_80001010", 0x80001010), sym("C", 0x80001020)]
    out, n = gaps(tgt, [ro], {"A", "C"})
    assert n == 1 and out[1].startswith("B = "), out
    out, n = gaps(tgt, [ro], {"A"})
    assert n == 0  # C is not known SDK code


if __name__ == "__main__":
    _selftest()
    args = sys.argv[1:]
    sdk = set()
    if args[:1] == ["--dsy"]:
        import dsy_names
        sdk = {n for c in dsy_names.load_dsy(args[1]).values() for n in c}
        args = args[2:]
    if len(args) < 5 or len(args) % 2 == 0:
        sys.exit(__doc__)
    sys.argv = [sys.argv[0]] + args
    lines = open(sys.argv[2], encoding="utf-8").read().splitlines()
    refs = [(open(sys.argv[i], "rb").read(), open(sys.argv[i + 1], encoding="utf-8").read().splitlines())
            for i in range(4, len(sys.argv), 2)]
    out, named = run(open(sys.argv[1], "rb").read(), lines, refs, sdk)
    open(sys.argv[3], "w", encoding="utf-8").write("\n".join(out) + "\n")
    print(f"{named} functions named from their calls")
