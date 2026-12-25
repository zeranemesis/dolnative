"""Camelot's code modules (Mario Power Tennis): disc files that start with type 2 and a 24-bit size, an LZ stream,
then (8-aligned) a relocation table the game applies itself (its CamelotRelocate) wherever its heap put the module.
Each one becomes a REL-like dict for recomp.load_rels: the whole module as data section 1, its runs of code as
code sections 2.., one base for all of them (RB(m, s) = load address + start of the section)."""
import struct

PREFIX = 64  # zero bytes before the module, where a REL has its header (recomp reads one there)


def decompress(d, limit=None):
    """(data, end of the stream): header type << 24 | size, then flag bytes from +4. A clear flag bit is a literal
    byte, a set one a copy: 12-bit distance, length 2-16 or (a third byte) 17-272; distance 0 ends the stream."""
    out, i = bytearray(), 4
    while True:
        if limit and len(out) >= limit:
            return bytes(out), i
        flag = d[i]
        i += 1
        if flag == 0:  # eight literals
            out += d[i:i + 8]
            i += 8
            continue
        bits = (flag << 24) | 0x800000
        while True:
            z = 32 - bits.bit_length()
            out += d[i:i + z]
            i += z
            bits = (bits << (z + 1)) & 0xFFFFFFFF
            if not bits:
                break
            b0, b1 = d[i], d[i + 1]
            dist = b1 | (b0 << 4 & 0xF00)
            if not dist:
                return bytes(out), i + 2
            if b0 & 15:
                n, i = (b0 & 15) + 1, i + 2
            else:
                n, i = d[i + 2] + 17, i + 3
            s = len(out) - dist
            if s < 0:
                raise ValueError("copy before the start")
            if dist >= n:
                out += out[s:s + n]
            else:  # overlapping: a run repeated
                for k in range(n):
                    out.append(out[s + k])


def relocations(d, end):
    """[(type, offset, value)] and the table's FNV-1a hash (how the runtime knows the module)"""
    p, out, h = (end + 7) & ~7, [], 0x811C9DC5
    while p + 8 <= len(d):
        w0, w1 = struct.unpack_from(">II", d, p)
        if w0 >> 24 == 0xFF:
            break
        for b in d[p:p + 8]:
            h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
        out.append((w0 >> 24, w0 & 0xFFFFFF, w1))
        p += 8
    return out, h


# Camelot type -> REL type: ADDR32, REL24, ADDR16_HA, ADDR16_LO (4-7: the same against an absolute address), REL32
TYPES = {0: 1, 1: 10, 2: 6, 3: 4, 9: 26}


def module(d):
    """A REL-like dict and its data, or None for a file that is no code module"""
    if len(d) < 8 or d[0] != 2:
        return None
    o, end = decompress(d)
    rel, h = relocations(d, end)
    if not any(t & ~4 == 1 for t, _, _ in rel):  # no call: data the game relocates (models)
        return None
    # code runs: from one code relocation to the next data one, the code ending on its last blr or b
    sites = sorted((a & ~3, t & ~4 in (1, 2, 3)) for t, a, v in rel)
    runs = []
    for a, code in sites:
        if runs and runs[-1][2] == code:
            runs[-1][1] = a
        else:
            runs.append([a, a, code])
    word = lambda x: struct.unpack_from(">I", o, x)[0]  # noqa: E731
    prologue = lambda x: word(x) >> 16 == 0x9421 or word(x) == 0x7C0802A6  # noqa: E731
    segs = []
    pointed = {v for t, _, v in rel if t == 0}
    for k, (a, b, code) in enumerate(runs):
        if not code:
            continue
        # back to the frame setup of the function holding the first relocation, and of those before it that end
        # where it starts (data before the run is not a word that blr ends)
        floor = runs[k - 1][1] + 4 if k else 0
        start = next((x for x in range(a, floor - 1, -4) if prologue(x)), a)
        if start - 4 >= floor and word(start - 4) >> 16 == 0x9421:  # stwu before its mflr
            start -= 4
        while start - 4 >= floor and word(start - 4) == 0x4E800020:
            q = next((x for x in range(start - 8, floor - 1, -4) if prologue(x)), None)
            if q is None:  # leaves alone before it: those a table points at
                start = min((x for x in pointed if max(floor, start - 64) <= x < start), default=start)
                break
            start = q - 4 if q - 4 >= floor and word(q - 4) >> 16 == 0x9421 else q
        # on to the last blr before the next data relocation (floats such as 0x48000000 look like a b)
        limit = runs[k + 1][0] if k + 1 < len(runs) else len(o) & ~3
        e = next((x for x in range(limit - 4, b - 1, -4) if word(x) == 0x4E800020), b) + 4
        # and the leaves past it that end on a b back into the run, each pointed at by a table (Mario Classic's court:
        # "return 1, 0xFFFF" through its caller's end)
        while e in pointed and e < limit:
            x = next((x for x in range(e, min(e + 64, limit), 4) if word(x) >> 26 == 18 and not word(x) & 3), None)
            if x is None or not start <= x + ((word(x) & 0x03FFFFFC ^ 0x02000000) - 0x02000000) < x:
                break
            e = x + 4
        segs.append([start, e])
    if segs:
        segs[0][0] = min(segs[0][0], 8)  # the entry point at +8
    while len(segs) > 30:  # recomp's sections per module: the closest runs merge, the data between them with them
        k = min(range(len(segs) - 1), key=lambda k: segs[k + 1][0] - segs[k][1])
        segs[k:k + 2] = [[segs[k][0], segs[k + 1][1]]]
    sections = [(0, 0, 0), (PREFIX, len(o), 0)] + [(PREFIX + a, b - a, 1) for a, b in segs]
    # a switch table's type 9 words hold the case minus the word's own address, but the code adds the table's
    # start: the case reached is the value less the word's distance from the start
    # (tables end to end: a new one starts where code points)
    built = {v for t, a, v in rel if t == 3}
    start, prev = {}, None
    for t, a, v in sorted((x for x in rel if x[0] & ~4 == 9), key=lambda x: x[1]):
        start[a] = start[prev] if prev is not None and a == prev + 4 and a not in built else a
        prev = a
    rel = [(t, a, v - (a - start[a]) if t & ~4 == 9 else v) for t, a, v in rel]
    relocs = []
    for t, a, v in rel:
        rt = TYPES.get(t & ~4)
        if rt is None:
            continue  # SDA21: the game patches it, nothing to translate against
        sec = next((2 + k for k, (s, e) in enumerate(segs) if s <= a < e), 1)
        pos = a - (segs[sec - 2][0] if sec > 1 else 0)
        if t & 4 or v >> 31:  # an absolute address (the DOL's)
            relocs.append((sec, pos, rt, 0, 0, v))
        else:
            relocs.append((sec, pos, rt, h, 1, v))
    return {"id": h, "sections": sections, "relocs": relocs, "size": PREFIX + len(o), "camelot": True}, \
        bytes(PREFIX) + o


def prologue(o, x):
    return 0 <= x <= len(o) - 4 and (o[x:x + 2] == b"\x94\x21" or o[x:x + 4] == b"\x7c\x08\x02\xa6")


def built_addresses(o, *, scheduled=False):
    """Addresses code builds with lis rD,hi then addi/ori rD,rD,lo (or addi to another register) a few instructions
    later: callbacks an overlay hands out"""
    out = set()
    words = struct.unpack_from(f">{len(o) // 4}I", o)
    for i, w in enumerate(words):
        if w >> 26 != 15 or (w >> 16) & 31:  # lis rD = addis rD,0,hi
            continue
        d, hi = (w >> 21) & 31, (w & 0xFFFF) << 16
        # Tennis can schedule several floating-point operations between
        # lis and addi. Their destination is an FPR, even if its number
        # matches the GPR holding the address. Bound both scans.
        slots = 7
        for v in words[i + 1:i + (17 if scheduled else 8)]:
            if scheduled and v >> 26 in (48, 50, 52, 54, 59, 63):
                continue
            if not slots or (scheduled and v >> 26 in (16, 18, 19)):
                break
            slots -= 1
            if v >> 26 in (14, 24) and (v >> 16) & 31 == d:  # addi / ori rX, rD, lo
                lo = v & 0xFFFF
                out.add((hi + (lo - 0x10000 if v >> 26 == 14 and lo & 0x8000 else lo)) & 0xFFFFFFFF)
                break
            if (v >> 21) & 31 == d and v >> 26 not in (36, 37, 38, 44, 45, 47, 52, 54):  # rD rewritten (not stored)
                break
    return out


def function_end(word, start, limit):
    """End of the function at start: its first blr or b past every forward branch inside it (data follows code here)"""
    reach = start
    for a in range(start, limit, 4):
        w = word(a)
        if w is None:
            return a
        if w == 0x4E800420:  # bctr: a switch, its cases further on (up to the next function, or the end of this code)
            return next((x for x in range(a, limit, 4) if word(x) is None), limit)
        if w >> 26 in (16, 18) and not w & 2:
            off = w & (0xFFFC if w >> 26 == 16 else 0x03FFFFFC)
            off -= (0x10000 if w >> 26 == 16 else 0x04000000) if off & (0x8000 if w >> 26 == 16 else 0x02000000) else 0
            if not w & 1 and a < a + off < limit:
                reach = max(reach, a + off)
        if (w == 0x4E800020 or (w >> 26 == 18 and not w & 1)) and a >= reach:
            return a + 4
    return limit


def overlay(d):
    """A code overlay: a type 1 file (no relocation) linked at a fixed address the game loads it at (Tennis: four of
    them at 0x80400000), its entry branches at +8 and its end address at +0. A REL-like dict (all code in section 1,
    branches out of it relocated against the DOL), its data and its address; None for other files."""
    if len(d) < 16 or d[0] != 1 or not 0x1000 <= int.from_bytes(d[1:4], "big") <= 0x800000:
        return None
    if decompress(d, 16)[0][8] & 0xFC != 0x48:
        return None
    o = decompress(d)[0]
    end = int.from_bytes(o[:4], "big")
    base = (end - len(o) + 0xFFFF) & ~0xFFFF
    if not base <= end <= base + len(o) or base >> 28 != 8:
        return None
    relocs = []
    for x in range(0, len(o) - 3, 4):
        w = int.from_bytes(o[x:x + 4], "big")
        if w >> 26 in (16, 18) and not w & 2:
            off = w & (0xFFFC if w >> 26 == 16 else 0x03FFFFFC)
            off -= (0x10000 if w >> 26 == 16 else 0x04000000) if off & (0x8000 if w >> 26 == 16 else 0x02000000) else 0
            if not 0 <= x + off < len(o):  # to the DOL, from where the overlay really is
                relocs.append((1, x, 10, 0, 0, (base + x + off) & 0xFFFFFFFF))
    return {"id": signature(o), "sections": [(0, 0, 0), (PREFIX, len(o), 1)], "relocs": relocs,
            "size": PREFIX + len(o), "camelot": True, "fixed": base}, bytes(PREFIX) + o


def signature(o):
    """FNV-1a of an overlay's first 32 bytes: the runtime tells which one is loaded by them"""
    h = 0x811C9DC5
    for b in o[:32]:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


if __name__ == "__main__":
    # a stream of literals and one copy decodes as the game's
    d = bytes([0x02, 0, 0, 10, 0x10]) + b"ABC" + bytes([0x02, 0x03]) + b"DEFG" + bytes([0x80, 0, 0])
    assert decompress(d) == (b"ABCABCDEFG", len(d)), decompress(d)
    print("ok")
