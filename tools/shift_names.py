"""Names a game's functions from the decomp of another release of it whose DOL is not at hand (Mario Party 5 PAL
from the US decomp): both link the same objects in the same order and most functions keep their size, so the two lists
of sizes are aligned like two versions of a text: runs of sizes found once in each, then what lies between them. A
function that grew or shrank is alone between two aligned neighbours. What does not line up keeps the discovered names.

python shift_names.py game.dol discovered_symbols.txt reference_symbols.txt out_symbols.txt
"""
import bisect
import re
import struct
import sys

SDK = re.compile(r"^(GX|OS|VI|PAD|DVD|AI|AR|DSP|CARD|EXI|SI)[A-Z]")
FUNC = re.compile(r"^(\S+) = \.(\w+):0x([0-9A-Fa-f]+); // type:function size:0x([0-9A-Fa-f]+)(.*)$")


def read_funcs(path):
    out = []
    for line in open(path, encoding="utf-8"):
        m = FUNC.match(line.strip())
        if m:
            out.append([int(m.group(3), 16), int(m.group(4), 16), m.group(1), m.group(2), m.group(5)])
    return sorted(out)


def code_words(dol_path):
    d = open(dol_path, "rb").read()
    off, addr, size = (struct.unpack(">18I", d[i:i + 72]) for i in (0, 72, 144))
    mem = {}
    for i in range(7):  # text sections
        for k in range(0, size[i], 4):
            mem[addr[i] + k] = struct.unpack_from(">I", d, off[i] + k)[0]
    return mem


def is_end(w):
    """an instruction a function can end with: blr, bctr, rfi, b (no link), padding"""
    return w in (0x4E800020, 0x4E800420, 0x4C000064, 0) or (w >> 26 == 18 and w & 3 == 0)


def unnamed(n):
    return n.startswith(("fn_", "zz_", "func_"))


def lis(pairs):
    """longest chain of (us, pal) pairs increasing in both"""
    tails, idx, prev = [], [], [None] * len(pairs)
    for k, (_, p) in enumerate(pairs):
        i = bisect.bisect_left(tails, p)
        if i == len(tails):
            tails.append(p)
            idx.append(k)
        else:
            tails[i], idx[i] = p, k
        prev[k] = idx[i - 1] if i else None
    out, k = [], idx[-1] if idx else None
    while k is not None:
        out.append(pairs[k])
        k = prev[k]
    return out[::-1]


def align(a, b):
    """pairs (i, j), increasing in both, of equal items of the sequences a and b: the longest runs found exactly once in
    each side first, then the same between them"""
    out, todo = [], [(0, len(a), 0, len(b))]
    while todo:
        a0, a1, b0, b1 = todo.pop()
        while a0 < a1 and b0 < b1 and a[a0] == b[b0]:
            out.append((a0, b0))
            a0, b0 = a0 + 1, b0 + 1
        while a0 < a1 and b0 < b1 and a[a1 - 1] == b[b1 - 1]:
            a1, b1 = a1 - 1, b1 - 1
            out.append((a1, b1))
        for n in (12, 8, 6, 5, 4, 3, 2, 1):
            runs = ({}, {})
            for side, seq, lo, hi in ((0, a, a0, a1), (1, b, b0, b1)):
                for i in range(lo, hi - n + 1):
                    runs[side].setdefault(tuple(seq[i:i + n]), []).append(i)
            once = lis(sorted((v[0], runs[1][k][0]) for k, v in runs[0].items()
                              if len(v) == 1 and len(runs[1].get(k, ())) == 1))
            if once:
                break
        for i, j in once if a0 < a1 and b0 < b1 else ():
            if i < a0 or j < b0:
                continue  # inside the run before
            todo.append((a0, i, b0, j))
            while i < a1 and j < b1 and a[i] == b[j]:
                out.append((i, j))
                i, j = i + 1, j + 1
            a0, b0 = i, j
        if once:
            todo.append((a0, a1, b0, b1))
    return sorted(out)


def shift(tgt, ref):
    """number of functions aligned by size, {reference index: (address, size) in the game}"""
    placed = {}

    def gaps(pairs, i0, i2, j0, j2):
        """what lies between the pairs, in ref[i0:i2] and tgt[j0:j2]"""
        for (i, j), (i1, j1) in zip([(i0 - 1, j0 - 1)] + pairs, pairs + [(i2, j2)]):
            yield i + 1, i1, j + 1, j1

    def whole(i, i1, j, j1):
        """the discovery cut one in pieces or left two in one: the reference's sizes, where both sides end together
        again; what is left of the gap"""
        k = i
        while k < i1 and j < j1:
            d = tgt[j][0] - ref[i][0]
            end = ref[k][0] + ref[k][1] + d
            k += 1
            n = next((n for n in range(j, j1) if tgt[n][0] + tgt[n][1] == end), None)
            if n is not None:
                placed.update({m: (ref[m][0] + d, ref[m][1]) for m in range(i, k)})
                i, j = k, n + 1
        return i, i1, j, j1

    pairs = align([f[1] for f in ref], [f[1] for f in tgt])
    for gap in gaps(pairs, 0, len(ref), 0, len(tgt)):
        i, i1, j, j1 = whole(*gap)
        at = {tgt[k][2]: k for k in range(j, j1) if not unnamed(tgt[k][2])}  # then the names found in both
        named = lis([(k, at[ref[k][2]]) for k in range(i, i1) if ref[k][2] in at])
        placed.update({k: (tgt[n][0], tgt[n][1]) for k, n in named})
        for gap in gaps(named, i, i1, j, j1):
            i, i1, j, j1 = whole(*gap)
            r, t = range(i, i1), tgt[j:j1]
            # as many left on both sides: their sizes changed (up to 8 times: MP5's PauseWatchProc)
            if len(r) == len(t) and all(f[1] <= 8 * ref[k][1] and ref[k][1] <= 8 * f[1] for k, f in zip(r, t)):
                placed.update({k: (f[0], f[1]) for k, f in zip(r, t)})
    placed.update({i: (tgt[j][0], tgt[j][1]) for i, j in pairs})
    return len(pairs), placed


def main():
    dol, tgt_path, ref_path, out_path = sys.argv[1:5]
    mem, tgt, ref = code_words(dol), read_funcs(tgt_path), read_funcs(ref_path)
    aligned, placed = shift(tgt, ref)
    # an SDK name the discovery found (byte signatures) beats the decomp's (MP5's calls GXInitLightAttnA "...K"; PAL
    # libraries have OSGetEuRgb60Mode where the US ones have OSGetProgressiveMode, same size), unless the decomp has
    # it at another place (Melee: a 0x24-byte game function was found to be SIRefreshSamplingRate)
    ref_names = {f[2] for f in ref}
    sdk = {f[0]: f[2] for f in tgt if SDK.match(f[2]) and f[2] not in ref_names}
    out = sorted((pal, size, sdk.get(pal, ref[j][2]), ref[j][3], ref[j][4]) for j, (pal, size) in placed.items())
    # a name given twice is given to neither, or to the only one that is not a file's own
    count, shared = {}, {}
    for f in out:
        count[f[2]] = count.get(f[2], 0) + 1
        shared[f[2]] = shared.get(f[2], 0) + ("scope:local" not in f[4])
    out = [f for f in out if count[f[2]] == 1 or shared[f[2]] == 1 and "scope:local" not in f[4]]
    # discovered functions the placed ones do not cover are kept
    cover = sorted((f[0], f[0] + f[1]) for f in out)
    starts = [c[0] for c in cover]
    kept = []
    for f in tgt:
        i = bisect.bisect_right(starts, f[0]) - 1
        if i >= 0 and cover[i][0] <= f[0] < cover[i][1]:
            continue
        nxt = starts[i + 1] if i + 1 < len(starts) else None
        size = min(f[1], nxt - f[0]) if nxt is not None else f[1]
        kept.append((f[0], size, f[2], f[3], f[4]))
    names = {f[2] for f in out}
    kept = [f if f[2] not in names else (f[0], f[1], f"fn_{f[0]:08X}", f[3], f[4]) for f in kept]
    objs = shift_objects(dol, mem, read_objects(ref_path))
    with open(out_path, "w", encoding="utf-8") as fo:
        for addr, size, name, sec, rest in sorted(out + kept):
            fo.write(f"{name} = .{sec}:0x{addr:08X}; // type:function size:0x{size:X}{rest}\n")
        for addr, name, sec, rest in objs:
            fo.write(f"{name} = .{sec}:0x{addr:08X}; // type:object{rest}\n")
    named = sum(1 for f in out + kept if not unnamed(f[2]))
    print(f"{len(out)} of {len(ref)} reference functions placed ({aligned} by size), "
          f"{len(kept)} discovered kept, {named} named, {len(objs)} variables")


OBJ = re.compile(r"^(\S+) = \.(\w+):0x([0-9A-Fa-f]+); // type:object(.*)$")
# DOL data sections by their place in the header (CodeWarrior's order); .bss, .sbss, .sbss2 from the bss start
DOL_DATA = {"ctors": 9, "dtors": 10, "rodata": 11, "data": 12, "sdata": 13, "sdata2": 14}


def read_objects(path):
    out = []
    for line in open(path, encoding="utf-8"):
        m = OBJ.match(line.strip())
        if m and m.group(2) not in ("text", "init"):
            out.append((int(m.group(3), 16), m.group(1), m.group(2), m.group(4)))
    return sorted(out)


def data_refs(dol, mem):
    """addresses the code builds: lis + addi/ori/load/store, and r13/r2 (small data) offsets"""
    hi, refs, sda = {}, set(), {}
    words = sorted(mem.items())
    for a, w in words:  # __init_registers: lis/ori r2 and r13, set there first (Melee's is 0x2200 bytes in)
        reg = (w >> 21) & 31
        if w >> 26 == 15 and (w >> 16) & 31 == 0 and reg in (2, 13):
            sda.setdefault(reg, (w & 0xFFFF) << 16)
        elif w >> 26 == 24 and reg in sda and reg == (w >> 16) & 31 and not sda[reg] & 0xFFFF:
            sda[reg] |= w & 0xFFFF
    dform = {14, 24} | set(range(32, 56))
    for a, w in words:
        op, rd, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
        if is_end(w) and w:
            hi = {}
        elif op == 15:
            if ra == 0:
                hi[rd] = (imm << 16) & 0xFFFFFFFF
            else:
                hi.pop(rd, None)
        elif op in dform:
            base = hi.get(ra) if ra not in (2, 13) else sda.get(ra)
            if base is not None:
                refs.add((base + (imm if op == 24 else imm - 0x10000 if imm & 0x8000 else imm)) & 0xFFFFFFFF)
            if op in (14, 24):  # the destination of ori is rA
                hi.pop(ra if op == 24 else rd, None)
            elif op < 36 or 40 <= op < 44 or 48 <= op < 52:
                hi.pop(rd, None)
    return refs


def shift_objects(dol, mem, objs):
    """variables: each section starts moved as the DOL header says; along it the amount is kept while the code
    builds the moved addresses, found again on the next variables where it stops; a variable is kept if the
    code builds its address, or if it lies between two that keep the same amount"""
    d = open(dol, "rb").read()
    addr = struct.unpack(">18I", d[72:144])
    bss = struct.unpack(">I", d[216:220])[0]
    refs = data_refs(dol, mem)
    sorted_refs = sorted(refs)
    first = {}
    for a, n, sec, rest in objs:
        first.setdefault(sec, a)
    out = []
    for sec in first:
        if sec in DOL_DATA:
            d0 = addr[DOL_DATA[sec]] - first[sec]
        elif sec == "bss":
            d0 = bss - first[sec]
        else:  # .sbss after .sdata, .sbss2 after .sdata2: the delta of the section before
            d0 = None
        group = [o for o in objs if o[2] == sec]
        if d0 is None:
            prev = {"sbss": "sdata", "sbss2": "sdata2"}.get(sec)
            d0 = next((dd for (a, n, s, r, dd, hit) in reversed(out) if s == prev), 0)
        dd, placed = d0, []
        for k, (a, n, s, r) in enumerate(group):
            if a + dd not in refs:
                ahead = group[k:k + 8]
                cands = {}
                for b, *_ in ahead:
                    lo = bisect.bisect_left(sorted_refs, b + dd - 0x4000)
                    hi_ = bisect.bisect_right(sorted_refs, b + dd + 0x4000)
                    for x in sorted_refs[lo:hi_]:
                        cands[x - b] = cands.get(x - b, 0) + 1
                here = sum(b + dd in refs for b, *_ in ahead)
                best = max(cands.items(), key=lambda kv: (kv[1], -abs(kv[0] - dd)), default=(dd, 0))
                if best[1] >= 3 and best[1] > here:
                    dd = best[0]
            placed.append((a, n, s, r, dd, a + dd in refs))
        out += placed
    kept, count = [], {}
    for o in out:
        count[o[1]] = count.get(o[1], 0) + 1
    for k, (a, n, s, r, dd, hit) in enumerate(out):
        if count[n] > 1:
            continue
        before = next((o for o in reversed(out[:k]) if o[5] and o[2] == s), None)
        after = next((o for o in out[k + 1:] if o[5] and o[2] == s), None)
        if hit or (before and after and before[4] == dd == after[4]):
            kept.append((a + dd, n, s, r))
    return kept


def _selftest():
    def funcs(*sizes):
        return [[0x1000 + sum(sizes[:i]), z, f"fn_{i}", "text", ""] for i, z in enumerate(sizes)]
    # the second grew from 0x20 to 0x28; then one cut in two pieces (0x40 = 0x3C + 4)
    assert shift(funcs(0x10, 0x28, 0x18, 0x3C, 4, 0x30), funcs(0x10, 0x20, 0x18, 0x40, 0x30)) == (3, {
        0: (0x1000, 0x10), 1: (0x1010, 0x28), 2: (0x1038, 0x18), 3: (0x1050, 0x40), 4: (0x1090, 0x30)})
    # two the discovery left in one
    assert shift(funcs(8, 0x30, 12), funcs(8, 0x20, 0x10, 12))[1][2] == (0x1028, 0x10)
    # a function added in the game, equal sizes around it: the run tells where, nothing takes its place
    assert shift(funcs(8, 12, 16, 0x50, 8, 12, 20), funcs(8, 12, 16, 8, 12, 20))[1][3] == (0x1074, 8)


if __name__ == "__main__":
    if sys.argv[1:] == ["--selftest"]:
        _selftest()
        print("ok")
    else:
        main()
