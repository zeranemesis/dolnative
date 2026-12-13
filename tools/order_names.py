"""Name SDK functions by their place: between two functions named alike in the game and in a reference game, the
library's functions come in the same order, so even the tiny ones whose code is ambiguous (AX's one-load getters) are
known by walking both lists together, matching code that is equal once addresses and offsets are masked.

python order_names.py target.dol symbols.txt out_symbols.txt ref.dol ref_symbols.txt [ref2.dol ref2_symbols.txt ...]
"""
import re
import struct
import sys

import port_symbols

SDK = re.compile(r"^(__|_)?(GX|OS|VI|PAD|DVD|AI|AR|DSP|CARD|EXI|SI|AX|AXFX|MIX|THP|DC|IC|PPC|snd|SND|PSMTX|C_MTX)[A-Za-z0-9_]*$")


def masked(code):
    out = []
    for (w,) in struct.iter_unpack(">I", code[:len(code) & ~3]):
        op = w >> 26
        if op == 18:
            w &= 0xFC000003
        elif op in (14, 15, 24) or 32 <= op <= 55 and (w >> 16) & 31 != 1:
            w &= 0xFFFF0000
        out.append(w)
    return tuple(out)


def listing(dol, lines):
    read = port_symbols.dol_reader(dol)
    funcs = sorted(port_symbols.functions(lines), key=lambda f: f[2])
    return [(i, n, masked(read(a, s) or b""), a) for i, n, a, s in funcs]


def lcs(a, b):
    """index pairs of the longest common subsequence of two lists of keys"""
    n, m = len(a), len(b)
    t = [[0] * (m + 1) for _ in range(n + 1)]
    for i in range(n - 1, -1, -1):
        for j in range(m - 1, -1, -1):
            t[i][j] = t[i + 1][j + 1] + 1 if a[i] == b[j] else max(t[i + 1][j], t[i][j + 1])
    out, i, j = [], 0, 0
    while i < n and j < m:
        if a[i] == b[j]:
            out.append((i, j))
            i, j = i + 1, j + 1
        elif t[i + 1][j] >= t[i][j + 1]:
            i += 1
        else:
            j += 1
    return out


def name(tgt, ref):
    """{target index in tgt: name}"""
    pos = {n: k for k, (_, n, _, _) in enumerate(ref) if SDK.match(n)}
    taken = {n for _, n, _, _ in tgt}
    out = {}
    anchors = [(k, pos[n]) for k, (_, n, _, _) in enumerate(tgt) if n in pos]
    spans = [(a[0] + 1, b[0], a[1] + 1, b[1]) for a, b in zip(anchors, anchors[1:])
             if 0 < b[1] - a[1] <= 60 and b[0] - a[0] <= 60]
    pairs = []
    for t0, t1, r0, r1 in spans:
        pairs += [(t0 + i, r0 + j) for i, j in lcs([tgt[k][2] for k in range(t0, t1)], [ref[k][2] for k in range(r0, r1)])]
    for k, p in anchors:  # past an anchor: the functions next to it, as long as each is the reference's
        for step in (1, -1):
            d = step
            while 0 <= k + d < len(tgt) and 0 <= p + d < len(ref) and tgt[k + d][2] == ref[p + d][2] and abs(d) < 12:
                pairs.append((k + d, p + d))
                d += step
    for t, r in pairs:
        n = ref[r][1]
        if t in out or not tgt[t][2] or not port_symbols.UNNAMED.match(tgt[t][1]) or not SDK.match(n) or n in taken:
            continue
        out[t] = n
        taken.add(n)
    return out


def _selftest():
    f = lambda n, *w: (0, n, w, 0)  # noqa: E731
    ref = [f("AXInit", 1), f("__AXGetPBs", 7), f("__AXGetStudio", 7), f("AXQuit", 2)]
    tgt = [f("AXInit", 1), f("fn_80000001", 7), f("fn_80000002", 7), f("AXQuit", 2)]
    assert name(tgt, ref) == {1: "__AXGetPBs", 2: "__AXGetStudio"}


if __name__ == "__main__":
    _selftest()
    if len(sys.argv) < 6:
        sys.exit(__doc__)
    lines = open(sys.argv[2], encoding="utf-8").read().splitlines()
    dol, total = open(sys.argv[1], "rb").read(), 0
    for _ in range(2):
        for i in range(4, len(sys.argv) - 1, 2):
            ref = listing(open(sys.argv[i], "rb").read(), open(sys.argv[i + 1], encoding="utf-8").read().splitlines())
            tgt = listing(dol, lines)
            for k, n in name(tgt, ref).items():
                li, old = tgt[k][0], tgt[k][1]
                lines[li] = lines[li].replace(old, n, 1)
                total += 1
                print(f"0x{tgt[k][3]:08X} {n}")
    open(sys.argv[3], "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"{total} functions named by their place")
