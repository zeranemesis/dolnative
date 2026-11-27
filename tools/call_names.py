"""Name functions by what they call: an SDK function keeps the same sequence of calls across SDK versions
even when its code changed. A function of the target is given a reference function's name when the named
functions it calls, in order, are those the reference function calls (at least two, matching no other).

python call_names.py target.dol target_symbols.txt out_symbols.txt ref1.dol ref1_symbols.txt [ref2.dol ...]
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


def run(target_dol, lines, refs):
    ref_keys = {}
    for dol, rlines in refs:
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
        total += added
        if not added:
            return out, total


if __name__ == "__main__":
    if len(sys.argv) < 6 or len(sys.argv) % 2:
        sys.exit(__doc__)
    lines = open(sys.argv[2], encoding="utf-8").read().splitlines()
    refs = [(open(sys.argv[i], "rb").read(), open(sys.argv[i + 1], encoding="utf-8").read().splitlines())
            for i in range(4, len(sys.argv), 2)]
    out, named = run(open(sys.argv[1], "rb").read(), lines, refs)
    open(sys.argv[3], "w", encoding="utf-8").write("\n".join(out) + "\n")
    print(f"{named} functions named from their calls")
