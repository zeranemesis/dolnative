"""Give names to a decomp version whose functions are unnamed (fn_XXXXXXXX), from another version of the same game.

python port_symbols.py ref.dol ref_symbols.txt target.dol target_symbols.txt out_symbols.txt

A function gets the reference name when its code, with addresses masked out, is found exactly once in each DOL
at the same size. The SDK and most of the game are identical between regions, only moved.
"""
import bisect
import hashlib
import re
import struct
import sys

LINE = re.compile(r"^(\S+) = \.[\w.]+:0x([0-9A-Fa-f]+); // (.*)$")
UNNAMED = re.compile(r"^(fn|func)_[0-9A-Fa-f]{8}$")


def dol_reader(data):
    offs = struct.unpack(">18I", data[0:72])
    addrs = struct.unpack(">18I", data[72:144])
    sizes = struct.unpack(">18I", data[144:216])
    secs = [(a, o, s) for o, a, s in zip(offs, addrs, sizes) if s]

    def read(addr, size):
        for a, o, s in secs:
            if a <= addr and addr + size <= a + s:
                return data[o + addr - a:o + addr - a + size]
        return None
    return read


def masked(code):
    """Instruction words with what moves between versions masked: branch targets, and the 16-bit immediates
    of addresses (built by lis/addi pairs, or SDA offsets from r2/r13). A field offset from another register
    (stfs f1, 0x28(r3)) is kept: GXInitLightPos and GXInitLightAttnK differ only there."""
    out = bytearray()
    lis_regs = set()  # registers set by lis/addis: what is added to them is part of an address
    for (w,) in struct.iter_unpack(">I", code):
        op = w >> 26
        rd, ra = (w >> 21) & 31, (w >> 16) & 31
        moving = ra in (0, 2, 13) or ra in lis_regs
        if op == 18:                                   # b/bl: target moves
            w &= 0xFC000003
        elif op == 15:                                 # lis / addis
            w &= 0xFFFF0000
            lis_regs.add(rd)
        elif op in (24, 25):                           # ori, oris: low half of a constant or address
            w &= 0xFFFF0000
        elif op == 14 or 32 <= op <= 55:               # addi, loads and stores
            if moving:
                w &= 0xFFFF0000
            if op == 14 and moving:                    # addi rD, lis_reg, lo: rD holds the address
                lis_regs.add(rd)
            elif op == 14 or 32 <= op <= 35 or 40 <= op <= 43:  # rD overwritten by something else
                lis_regs.discard(rd)
        elif op in (56, 57, 60, 61):                   # psq_l/psq_st: 12-bit offset
            if moving:
                w &= 0xFFFFF000
        out += struct.pack(">I", w)
    return hashlib.sha1(out).digest()


def functions(lines):
    for i, line in enumerate(lines):
        m = LINE.match(line.strip())
        if m and "type:function" in m.group(3):
            size = re.search(r"size:0x([0-9A-Fa-f]+)", m.group(3))
            if size:
                yield i, m.group(1), int(m.group(2), 16), int(size.group(1), 16)


def signatures(read, lines):
    sigs = {}
    for i, name, addr, size in functions(lines):
        code = read(addr, size)
        if code and size % 4 == 0:
            sigs.setdefault((size, masked(code)), []).append((i, name))
    return sigs


def port(ref_dol, ref_lines, dol, lines):
    ref = signatures(dol_reader(ref_dol), ref_lines)
    tgt = signatures(dol_reader(dol), lines)
    ref_fn = {i: (name, addr) for i, name, addr, _ in functions(ref_lines)}
    tgt_fn = {i: (name, addr) for i, name, addr, _ in functions(lines)}
    pairs = {}  # ref line -> target line, for functions of identical code
    for key, entries in tgt.items():
        refs = ref.get(key)
        if refs and len(refs) == 1 and len(entries) == 1:
            pairs[refs[0][0]] = entries[0][0]
    # Identical code that appears several times (small getters, wrappers): a function sits at the same distance
    # from the nearest matched function before it in both versions, since a file's code moves as a block.
    groups = [(r, t) for key, t in tgt.items() for r in [ref.get(key)] if r and (len(r) > 1 or len(t) > 1)]
    while True:
        anchors = sorted((ref_fn[r][1], tgt_fn[t][1]) for r, t in pairs.items())
        ref_addrs = [a for a, _ in anchors]
        used = set(pairs.values())
        added = 0
        for refs, entries in groups:
            by_addr = {tgt_fn[i][1]: i for i, _ in entries}
            for r, _ in refs:
                if r in pairs:
                    continue
                k = bisect.bisect_left(ref_addrs, ref_fn[r][1]) - 1
                if k < 0:
                    continue
                t = by_addr.get(anchors[k][1] + ref_fn[r][1] - anchors[k][0])
                if t is not None and t not in used:
                    pairs[r] = t
                    used.add(t)
                    added += 1
        if not added:
            break
    taken = {name for name, _ in tgt_fn.values()}
    out = list(lines)
    named = 0
    for r, t in pairs.items():
        old, new = tgt_fn[t][0], ref_fn[r][0]
        if not UNNAMED.match(old) or UNNAMED.match(new) or new in taken:
            continue
        out[t] = out[t].replace(old, new, 1)
        taken.add(new)
        named += 1
    return out, named


def _selftest():
    blr, li = struct.pack(">I", 0x4E800020), struct.pack(">I", 0x38600001)
    bl = lambda t: struct.pack(">I", 0x48000001 | t)  # noqa: E731
    lis = lambda v: struct.pack(">I", 0x3C600000 | v)  # noqa: E731
    assert masked(lis(0x8030) + bl(0x100) + blr) == masked(lis(0x8031) + bl(0x2000) + blr)
    assert masked(li + blr) != masked(lis(1) + blr)

    def dol(at, code):
        hdr = bytearray(0x100)
        struct.pack_into(">I", hdr, 0, 0x100)
        struct.pack_into(">I", hdr, 72, at)
        struct.pack_into(">I", hdr, 144, len(code))
        return bytes(hdr) + code
    ref = dol(0x80003000, li + blr + lis(5) + blr)
    tgt = dol(0x80004000, lis(9) + blr + li + blr)
    ref_lines = ["OSFoo = .text:0x80003000; // type:function size:0x8", "OSBar = .text:0x80003008; // type:function size:0x8"]
    lines = ["fn_80004000 = .text:0x80004000; // type:function size:0x8", "fn_80004008 = .text:0x80004008; // type:function size:0x8"]
    out, n = port(ref, ref_lines, tgt, lines)
    assert n == 2 and out[0].startswith("OSBar =") and out[1].startswith("OSFoo ="), out


if __name__ == "__main__":
    _selftest()
    if len(sys.argv) != 6:
        sys.exit(__doc__)
    ref_lines = open(sys.argv[2], encoding="utf-8").read().splitlines()
    lines = open(sys.argv[4], encoding="utf-8").read().splitlines()
    out, named = port(open(sys.argv[1], "rb").read(), ref_lines, open(sys.argv[3], "rb").read(), lines)
    open(sys.argv[5], "w", encoding="utf-8").write("\n".join(out) + "\n")
    print(f"{named} functions named from {sys.argv[2]}")
