"""Name the SDK functions of another build of the SDK than the references': between two functions named alike in the
game and in a reference, the functions come in the same order, so the run in between is aligned on how alike their
instructions are (registers, addresses and offsets put aside), where order_names.py wants them equal.

python like_names.py target.dol symbols.txt out_symbols.txt ref.dol ref_symbols.txt [ref2.dol ref2_symbols.txt ...]
"""
import difflib
import re
import struct
import sys

import port_symbols

SDK = re.compile(r"^_*(GX|VI|PAD|DVD|AI|AR|DSP|CARD|AX)[A-Z]\w*$")
ALIKE, SHORT = 0.7, 5  # less alike, or fewer instructions, proves nothing


def shape(code):
    out = []
    for (w,) in struct.iter_unpack(">I", code[:len(code) & ~3]):
        op = w >> 26
        if op in (19, 31, 59, 63):
            out.append((op, w >> 1 & 0x3FF))
        elif op in (20, 21):  # the fields a register is made of
            out.append((op, w & 0xFFFE))
        elif op in (10, 11, 24, 25, 28, 29) or op == 14 and not w >> 16 & 31:
            out.append((op, w & 0xFFFF))
        else:
            out.append((op,))
    return out


def alike(a, b):
    if min(len(a), len(b)) < SHORT or max(len(a), len(b)) > 2 * min(len(a), len(b)):
        return 0.0
    m = difflib.SequenceMatcher(None, a, b, autojunk=False)
    return m.ratio() if m.quick_ratio() >= ALIKE else 0.0


def listing(dol, lines):
    read = port_symbols.dol_reader(dol)
    return [(i, n, shape(read(a, s) or b""), a) for i, n, a, s in sorted(port_symbols.functions(lines), key=lambda f: f[2])]


def align(tgt, ref):
    """[(index in tgt, index in ref, likeness)], in order"""
    like = [[alike(t[2], r[2]) for r in ref] for t in tgt]
    like = [[s if s >= ALIKE else 0 for s in row] for row in like]
    best = [[0.0] * (len(ref) + 1) for _ in range(len(tgt) + 1)]
    for i in range(len(tgt) - 1, -1, -1):
        for j in range(len(ref) - 1, -1, -1):
            best[i][j] = max(best[i + 1][j], best[i][j + 1], best[i + 1][j + 1] + like[i][j])
    out, i, j = [], 0, 0
    while i < len(tgt) and j < len(ref):
        if like[i][j] and best[i][j] == best[i + 1][j + 1] + like[i][j]:
            out.append((i, j, like[i][j]))
            i, j = i + 1, j + 1
        elif best[i][j] == best[i + 1][j]:
            i += 1
        else:
            j += 1
    return out


def name(tgt, ref, found):
    """found: {target index: (likeness, name)}, made better"""
    pos = {n: k for k, (_, n, _, _) in enumerate(ref) if SDK.match(n)}
    taken = {n for _, n, _, _ in tgt}
    anchors = [(k, pos[n]) for k, (_, n, _, _) in enumerate(tgt) if n in pos]
    for (t0, r0), (t1, r1) in zip(anchors, anchors[1:]):
        if not (1 < t1 - t0 <= 60 and 1 < r1 - r0 <= 60):
            continue
        for i, j, s in align(tgt[t0 + 1:t1], ref[r0 + 1:r1]):
            t, n = t0 + 1 + i, ref[r0 + 1 + j][1]
            if port_symbols.UNNAMED.match(tgt[t][1]) and SDK.match(n) and n not in taken and s > found.get(t, (0,))[0]:
                found[t] = (s, n)


def _selftest():
    f = lambda n, *w: (0, n, [(x,) for x in w], 0)  # noqa: E731
    ref = [f("GXInit", 1), f("GXSetA", 1, 2, 3, 4, 5, 6), f("GXSetB", 7, 8, 9, 10, 11, 12), f("GXEnd", 2)]
    tgt = [f("GXInit", 1), f("fn_80000001", 7, 8, 9, 10, 3, 12), f("GXEnd", 2)]
    found = {}
    name(tgt, ref, found)
    assert found[1][1] == "GXSetB", found


if __name__ == "__main__":
    _selftest()
    if len(sys.argv) < 6:
        sys.exit(__doc__)
    lines = open(sys.argv[2], encoding="utf-8").read().splitlines()
    tgt = listing(open(sys.argv[1], "rb").read(), lines)
    found = {}
    for i in range(4, len(sys.argv) - 1, 2):
        name(tgt, listing(open(sys.argv[i], "rb").read(), open(sys.argv[i + 1], encoding="utf-8").read().splitlines()), found)
    used = set()
    for t, (s, n) in sorted(found.items(), key=lambda x: -x[1][0]):
        if n in used:
            continue
        used.add(n)
        lines[tgt[t][0]] = lines[tgt[t][0]].replace(tgt[t][1], n, 1)
        print(f"0x{tgt[t][3]:08X} {n} ({s:.2f})")
    open(sys.argv[3], "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"{len(used)} functions named by their likeness")
