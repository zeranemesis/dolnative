"""Names a game's functions from another build of the same game whose decomp names everything (MKDD PAL from
the MarioClub kiosk build): both link the same objects in the same order, so between two functions known in
both (anchors), the functions follow each other in the same order with nearly the same sizes.

python align_names.py target_symbols.txt reference_symbols.txt anchors.yml out_symbols.txt

target_symbols.txt / reference_symbols.txt: decomp-toolkit symbols ("name = .text:0xADDR; // type:function
size:0x..."). anchors.yml: a ppcdis symbols.yml of the target ("  0xADDR: name"), its objects are added too.
"""
import re
import sys

FUNC = re.compile(r"^(\S+) = \.(\w+):0x([0-9A-Fa-f]+); // type:function size:0x([0-9A-Fa-f]+)(.*)$")
YML = re.compile(r"^\s+0x([0-9A-Fa-f]+):\s*(\S+)")


def read_funcs(path):
    out = []
    for line in open(path, encoding="utf-8"):
        m = FUNC.match(line.strip())
        if m:
            out.append([int(m.group(3), 16), int(m.group(4), 16), m.group(1), m.group(2), m.group(5)])
    return sorted(out)


def similar(a, b):
    return 1.0 - abs(a - b) / max(a, b, 1)


def align(tgt, ref):
    """Needleman-Wunsch on sizes: pairs (i, j) of matched positions"""
    n, m = len(tgt), len(ref)
    if n == 0 or m == 0:
        return []
    if n * m > 4_000_000:
        return []
    gap = -0.6
    score = [[0.0] * (m + 1) for _ in range(n + 1)]
    for i in range(1, n + 1):
        score[i][0] = i * gap
    for j in range(1, m + 1):
        score[0][j] = j * gap
    for i in range(1, n + 1):
        for j in range(1, m + 1):
            s = similar(tgt[i - 1], ref[j - 1])
            score[i][j] = max(score[i - 1][j - 1] + (s * 2 - 1), score[i - 1][j] + gap, score[i][j - 1] + gap)
    pairs, i, j = [], n, m
    while i and j:
        s = similar(tgt[i - 1], ref[j - 1])
        if score[i][j] == score[i - 1][j - 1] + (s * 2 - 1):
            pairs.append((i - 1, j - 1, s))
            i, j = i - 1, j - 1
        elif score[i][j] == score[i - 1][j] + gap:
            i -= 1
        else:
            j -= 1
    return pairs[::-1]


def lis(pairs):
    """the longest chain of anchors increasing in both builds"""
    best, prev = [], [None] * len(pairs)
    import bisect
    tails, idx = [], []
    for k, (_, r) in enumerate(pairs):
        p = bisect.bisect_left(tails, r)
        if p == len(tails):
            tails.append(r)
            idx.append(k)
        else:
            tails[p] = r
            idx[p] = k
        prev[k] = idx[p - 1] if p else None
    k = idx[-1] if idx else None
    while k is not None:
        best.append(pairs[k])
        k = prev[k]
    return best[::-1]


def main():
    tgt_path, ref_path, yml_path, out_path = sys.argv[1:5]
    tgt, ref = read_funcs(tgt_path), read_funcs(ref_path)
    ref_index = {}
    for j, f in enumerate(ref):
        ref_index.setdefault(f[2], []).append(j)
    tgt_at = {f[0]: i for i, f in enumerate(tgt)}
    known, objects = {}, []
    for line in open(yml_path, encoding="utf-8"):
        m = YML.match(line)
        if m:
            addr, name = int(m.group(1), 16), m.group(2)
            if addr in tgt_at:
                known[tgt_at[addr]] = name
            elif addr >= 0x80300000:
                objects.append((addr, name))
    anchors = sorted((i, ref_index[n][0]) for i, n in known.items() if len(ref_index.get(n, [])) == 1)
    names, quality = dict(known), {i: 1.0 for i in known}
    # the two builds link whole libraries in other places: each stretch between two neighbouring anchors that
    # follow each other in both builds, with about as many functions between them, is aligned by itself
    for (i0, j0), (i1, j1) in zip(anchors, anchors[1:]):
        if not (j1 > j0 and (j1 - j0) <= 2 * (i1 - i0) + 16 and (i1 - i0) <= 2 * (j1 - j0) + 16):
            continue
        seg_t, seg_r = [f[1] for f in tgt[i0 + 1:i1]], [f[1] for f in ref[j0 + 1:j1]]
        for a, b, s in align(seg_t, seg_r):
            if s >= 0.8:
                names.setdefault(i0 + 1 + a, ref[j0 + 1 + b][2])
                quality.setdefault(i0 + 1 + a, s)
    # a name given twice is given to neither
    count = {}
    for n in names.values():
        count[n] = count.get(n, 0) + 1
    renamed = 0
    for i, n in names.items():
        if count[n] == 1 and (tgt[i][2].startswith("fn_") or i in known or quality[i] >= 0.97):
            if tgt[i][2] != n:
                renamed += 1
            tgt[i][2] = n
    # variables next to a variable named in both builds (the same object file's .sbss / .bss): same distance
    ref_objs = []
    for line in open(ref_path, encoding="utf-8"):
        m = re.match(r"^(\S+) = \.(\w+):0x([0-9A-Fa-f]+); // type:object", line.strip())
        if m:
            ref_objs.append((int(m.group(3), 16), m.group(1)))
    ref_obj_at = {n: a for a, n in ref_objs}
    have = {n for a, n in objects}
    for addr, name in list(objects):
        base = ref_obj_at.get(name)
        if base is None:
            continue
        for a, n in ref_objs:
            if n not in have and 0 < abs(a - base) <= 0x20:
                objects.append((addr + a - base, n))
                have.add(n)
    with open(out_path, "w", encoding="utf-8") as f:
        for addr, size, name, sec, rest in tgt:
            f.write(f"{name} = .{sec}:0x{addr:08X}; // type:function size:0x{size:X}{rest}\n")
        for addr, name in objects:
            f.write(f"{name} = .data:0x{addr:08X}; // type:object\n")
    print(f"{len(anchors)} anchors, {renamed} functions named or renamed, {len(objects)} objects")


if __name__ == "__main__":
    main()
