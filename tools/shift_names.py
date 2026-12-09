"""Names a game's functions from the decomp of another release of it whose DOL is not at hand (Mario Party 5 PAL
from the US decomp): both link the same objects in the same order, the PAL code only moved by a few bytes here and
there. Functions named alike in both (found in the PAL DOL by discover/os_names/dsy) are anchors; between two anchors
moved by the same amount every US function moved by it too. Where the amount changes, functions are placed from
each side while their boundaries look like boundaries in the PAL code; what is left keeps the discovered names.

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


def shift(mem, tgt, ref):
    starts = {f[0] for f in tgt}

    def fits(addr, size, need_start):
        if addr not in mem or addr + size - 4 not in mem:
            return False
        if not is_end(mem[addr + size - 4]) or not is_end(mem.get(addr - 4, 0)):
            return False
        return addr in starts or not need_start

    by_name = {}
    for f in tgt:
        if not unnamed(f[2]):
            by_name.setdefault(f[2], []).append(f)
    ref_count = {}
    for f in ref:
        ref_count[f[2]] = ref_count.get(f[2], 0) + 1
    pairs = sorted((r[0], by_name[r[2]][0][0]) for r in ref
                   if ref_count[r[2]] == 1 and len(by_name.get(r[2], [])) == 1 and by_name[r[2]][0][1] == r[1])
    anchors = lis(pairs)
    anchor_delta = {us: pal - us for us, pal in anchors}
    placed = {}  # ref index -> (pal addr, size)

    def run_fits(j, d, n=3):
        """the n functions from j all land on boundaries when moved by d"""
        return all(fits(ref[k][0] + d, ref[k][1], False) for k in range(j, min(j + n, len(ref))))

    def resync(j, d):
        """the amount the functions from j moved by, nearest to d; None if none within reach"""
        for step in range(0, 0x1000, 4):
            for nd in ((d + step, d - step) if step else (d,)):
                if run_fits(j, nd):
                    return nd
        return None

    # walk the reference in order: same amount while it fits; where it stops fitting, the amount is found again
    # on the next functions, and the function in between takes what the change left (it grew or shrank)
    d = anchors[0][1] - anchors[0][0] if anchors else 0
    j = 0
    while j < len(ref):
        if ref[j][0] in anchor_delta:
            d = anchor_delta[ref[j][0]]
        start, size = ref[j][0] + d, ref[j][1]
        if fits(start, size, False) and (j + 1 >= len(ref) or run_fits(j + 1, d, 1)):
            placed[j] = (start, size)
            j += 1
            continue
        k, nd = next(((k, nd) for k in range(j + 1, min(j + 6, len(ref)))
                      for nd in [resync(k, d)] if nd is not None), (None, None))
        if k is None:
            if fits(start, size, False):
                placed[j] = (start, size)
            j += 1
            continue
        # functions j..k-1 lie between start and where k landed: from the front while their sizes fit, the
        # last one takes what is left (it grew or shrank), unless the discovery starts something right after it
        end = ref[k][0] + nd - (ref[k][0] - (ref[k - 1][0] + ref[k - 1][1]))
        # the discovered starts first, if there are exactly as many: a size from the reference can end on a
        # branch inside the function that grew (MP5 PAL's PauseWatchProc)
        found = sorted(a for a in starts if start <= a < end)
        if len(found) == k - j and found and found[0] == start:
            for n, a in enumerate(found):
                e = found[n + 1] if n + 1 < len(found) else end
                if fits(a, e - a, False):
                    placed[j + n] = (a, e - a)
            d, j = nd, k
            continue
        s, i = start, j
        while i < k:
            gap = ref[i + 1][0] - (ref[i][0] + ref[i][1])
            if i == k - 1 and end > s and not (s + ref[i][1] + gap in starts and fits(s, ref[i][1], False)):
                if fits(s, end - s, False):
                    placed[i] = (s, end - s)
                    i += 1
                break
            if not fits(s, ref[i][1], False):
                break
            placed[i] = (s, ref[i][1])
            s += ref[i][1] + gap
            i += 1
        # several changed in a row: the discovered starts, if there are exactly as many
        found = sorted(a for a in starts if s <= a < end)
        if i < k and len(found) == k - i and found[0] == s:
            for n, a in enumerate(found):
                e = found[n + 1] if n + 1 < len(found) else end
                if fits(a, e - a, False):
                    placed[i + n] = (a, e - a)
        d, j = nd, k
    return anchors, placed


def main():
    dol, tgt_path, ref_path, out_path = sys.argv[1:5]
    mem, tgt, ref = code_words(dol), read_funcs(tgt_path), read_funcs(ref_path)
    anchors, placed = shift(mem, tgt, ref)
    # an SDK name the discovery found (byte signatures) beats the decomp's: MP5's calls GXInitLightAttnA "...K"
    sdk = {f[0]: f[2] for f in tgt if SDK.match(f[2])}
    out = sorted((pal, size, sdk.get(pal, ref[j][2]), ref[j][3], ref[j][4]) for j, (pal, size) in placed.items())
    # overlapping placements: neither is trusted
    bad = {i for i in range(1, len(out)) if out[i][0] < out[i - 1][0] + out[i - 1][1]}
    bad |= {i - 1 for i in bad}
    out = [f for i, f in enumerate(out) if i not in bad]
    # a name given twice is given to neither
    count = {}
    for f in out:
        count[f[2]] = count.get(f[2], 0) + 1
    out = [f for f in out if count[f[2]] == 1]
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
    print(f"{len(anchors)} anchors, {len(out)} of {len(ref)} reference functions placed "
          f"({len(bad)} overlapping dropped), {len(kept)} discovered kept, {named} named, {len(objs)} variables")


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
    for a, w in words[:0x100]:  # __init_registers: lis/ori r2 and r13
        if w >> 26 == 15 and (w >> 16) & 31 == 0 and (w >> 21) & 31 in (2, 13):
            sda[(w >> 21) & 31] = (w & 0xFFFF) << 16
        elif w >> 26 == 24 and (w >> 21) & 31 in (2, 13) and (w >> 21) & 31 == (w >> 16) & 31:
            sda[(w >> 21) & 31] = sda.get((w >> 21) & 31, 0) | (w & 0xFFFF)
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
    # two functions moved by +8 after a 8-byte longer one: anchors a, c (each side), b shifted in between
    blr = 0x4E800020
    mem = {a: 0x60000000 for a in range(0x1000, 0x1100, 4)}
    for end in (0x1010, 0x1038, 0x1050):
        mem[end - 4] = blr
    mem[0x0FFC] = blr
    tgt = [[0x1000, 0x10, "a", "text", ""], [0x1010, 0x28, "fn_1010", "text", ""], [0x1038, 0x18, "c", "text", ""]]
    ref = [[0x1000, 0x10, "a", "text", ""], [0x1010, 0x20, "b", "text", ""], [0x1030, 0x18, "c", "text", ""]]
    anchors, placed = shift(mem, tgt, ref)
    assert placed[1] == (0x1010, 0x28), placed


if __name__ == "__main__":
    if sys.argv[1:] == ["--selftest"]:
        _selftest()
        print("ok")
    else:
        main()
