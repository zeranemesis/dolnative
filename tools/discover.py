"""Find the functions of a DOL without a decomp, and write them as a decomp-toolkit symbols.txt.

python discover.py main.dol out_symbols.txt [--names addr_names.txt]

A function starts where code is called (bl), where a function pointer in the data points to code, at the
entry point, and after the end of a function (blr / b / padding) where a stack frame is set up. It ends where
the next one starts (padding dropped). Wrong splits are harmless for the translation: a jump into another
"function" becomes a tail call, and code entered in the middle gets its own entry. Names: fn_XXXXXXXX,
or from --names ("0x80001234 name" lines, e.g. a partial decomp), then from other games by port_symbols.py.
"""
import argparse
import struct


def sections(dol):
    offs = struct.unpack_from(">18I", dol, 0)
    addrs = struct.unpack_from(">18I", dol, 0x48)
    sizes = struct.unpack_from(">18I", dol, 0x90)
    entry = struct.unpack_from(">I", dol, 0xE0)[0]
    text = [(addrs[i], dol[offs[i]:offs[i] + sizes[i]]) for i in range(7) if sizes[i]]
    data = [(addrs[i], dol[offs[i]:offs[i] + sizes[i]]) for i in range(7, 18) if sizes[i]]
    return text, data, entry


def words(base, blob):
    for i in range(0, len(blob) - 3, 4):
        yield base + i, struct.unpack_from(">I", blob, i)[0]


PROLOGUE = lambda w: (w & 0xFFFF0000) == 0x94210000 or w == 0x7C0802A6  # noqa: E731  stwu r1,-n(r1) / mflr r0
ENDS = lambda w: w == 0x4E800020 or (w >> 26 == 18 and not w & 1) or w == 0x4C000064 or w == 0  # noqa: E731


def discover(dol):
    text, data, entry = sections(dol)
    word = {}
    for base, blob in text:
        word.update(words(base, blob))
    in_text = lambda a: a in word  # noqa: E731
    starts = {entry} | {base for base, _ in text}
    for a, w in word.items():
        if w >> 26 == 18 and w & 1:  # bl / bla
            li = w & 0x03FFFFFC
            t = (li - (1 << 26) if li & 0x02000000 else li) + (0 if w & 2 else a)
            t &= 0xFFFFFFFF
            if in_text(t):
                starts.add(t)
        if ENDS(w) and in_text(a + 4) and PROLOGUE(word[a + 4]):
            starts.add(a + 4)  # a frame set up right after a function's end
        if w >> 26 == 18 and not w & 1:  # b: a tail call when it lands where a function can start
            li = w & 0x03FFFFFC
            t = ((li - (1 << 26) if li & 0x02000000 else li) + (0 if w & 2 else a)) & 0xFFFFFFFF
            if in_text(t) and PROLOGUE(word[t]):
                starts.add(t)
        if w >> 26 == 15 and not (w >> 16) & 31:  # lis rX, hi ... addi rY, rX, lo: a code address = callback
            rx, hi = (w >> 21) & 31, w & 0xFFFF
            for k in range(1, 32):  # the compiler schedules them apart (Melee's DSP task: 15 instructions)
                n = word.get(a + 4 * k)
                if n is None:
                    break
                if n >> 26 in (12, 13, 14) and (n >> 16) & 31 == rx:  # addi, or addic[.] (SN: Budokai 2)
                    lo = n & 0xFFFF
                    t = ((hi << 16) + (lo - 0x10000 if lo & 0x8000 else lo)) & 0xFFFFFFFF
                    # not a label inside a function (the SDK takes __RAS_OSDisableInterrupts_end)
                    if in_text(t) and not t & 3 and (PROLOGUE(word[t]) or word.get(t - 4) in (0x4E800020, 0x4C000064, 0)):
                        starts.add(t)
                    break
                if (n >> 21) & 31 == rx and n >> 26 not in (36, 37, 44, 45, 52, 53, 54, 55):
                    break  # rx overwritten (stores only read it)
    # labels: a conditional branch goes there. A number in the data that looks like the address of one (Star Fox Assault's
    # 0x8000FFFC) cut its function in two, and the first half's switch lost its cases
    labels = set()
    for a, w in word.items():
        if w >> 26 == 16 and not w & 3:
            labels.add(a + ((w & 0xFFFC) - 0x10000 if w & 0x8000 else w & 0xFFFC))
    for base, blob in data:  # function pointers: vtables, callbacks, ctors
        for a, w in words(base, blob):
            if w & 3 or not in_text(w):
                continue
            prev = word.get(w - 4, 0)
            if PROLOGUE(word[w]) or (ENDS(prev) and w not in labels):  # switch cases are taken out below
                starts.add(w)
    for a, w in word.items():  # tables in a text section (MPT's .ctors): two code pointers in a row or more
        if not w & 3 and in_text(w) and (in_text(word.get(a + 4, 1)) or in_text(word.get(a - 4, 1))):
            if PROLOGUE(word[w]) or (ENDS(word.get(w - 4, 0)) and w not in labels):
                starts.add(w)
    for a, w in word.items():  # code after padding
        if w == 0 and in_text(a + 4) and word[a + 4] != 0:
            starts.add(a + 4)
    # switch cases are code addresses in the data too, often right after a blr: not functions
    import recomp

    class Section:  # the translator's jump table scan, with each text section as one "function"
        def __init__(self, addr, end):
            self.addr, self.end, self.module = addr, end, 0
    img = recomp.Image()
    for base, blob in text + data:  # the tables are in the data
        img.add(base, blob)
    called = set()
    for a, w in word.items():
        if w >> 26 == 18 and w & 1:
            li = w & 0x03FFFFFC
            called.add(((li - (1 << 26) if li & 0x02000000 else li) + (0 if w & 2 else a)) & 0xFFFFFFFF)
    tables = recomp.find_jumptables(img, [Section(b, b + len(blob)) for b, blob in text])
    for table in tables:
        for case in table:
            if case not in called and case != entry:
                starts.discard(case)
    ordered = sorted(s for s in starts if in_text(s) and word[s] != 0)
    ends = {}
    for base, blob in text:
        ends[base] = base + len(blob)
    out = []
    for i, s in enumerate(ordered):
        sec_end = max(e for b, e in ends.items() if b <= s)
        e = min(ordered[i + 1] if i + 1 < len(ordered) else sec_end, sec_end)
        while e - 4 > s and word.get(e - 4) == 0:
            e -= 4
        for p in split(word, s, e, tables):
            out.append((s, p - s))
            s = p
    return sorted(out + data_functions(data, called))


def data_functions(data, called):
    """Code the linker put in a data section and the text calls (Spider-Man 2: a small one, constructors then a routine;
    its caller could not be translated): up to the first return that no branch before it jumps over."""
    word, out = {}, []
    for base, blob in data:
        word.update(words(base, blob))
    for s in sorted(t for t in called if t in word):
        reach = s
        for a in range(s, s + 0x1000, 4):
            w = word.get(a, 0)
            if not w:
                break  # not code: filled while the game runs (Mario Power Tennis)
            if w >> 26 == 16 and not w & 3:
                reach = max(reach, a + ((w & 0xFFFC) - 0x10000 if w & 0x8000 else w & 0xFFFC))
            elif w >> 26 == 18 and not w & 3 and w & 0x03FFFFFC < 0x1000:
                reach = max(reach, a + (w & 0x03FFFFFC))
            elif w == 0x4E800020 and reach <= a:
                out.append((s, a + 4 - s))
                break
    return out


def split(word, s, e, tables=()):
    """Ends of the functions in [s, e): what follows a return that no branch crosses is another one, that nothing calls
    by name (linked but unused, or only inlined). Not between a switch and its last case, which looks the same; left whole
    with one whose table is unknown. (SX Superstar: GXClearVtxDesc, then GXSetVtxAttrFmt that nothing calls, were one
    function and took the second's name.)"""
    jumps = []
    switches = [a for a in range(s, e, 4) if word.get(a) == 0x4E800420]
    if switches:
        inside = [t for t in tables if s <= t[0] < e]
        if len(inside) < len(switches):
            return [e]
        jumps.append((min(switches[0], *map(min, inside)), max(switches[-1], *map(max, inside))))
    for a in range(s, e, 4):
        w = word.get(a, 0)
        if w >> 26 in (16, 18) and not w & 3:
            d = w & 0xFFFC if w >> 26 == 16 else w & 0x03FFFFFC
            top = 0x8000 if w >> 26 == 16 else 0x02000000
            t = a + (d - 2 * top if d & top else d)
            if s <= t < e:
                jumps.append((min(a, t), max(a, t)))
    cuts, reach = [], s
    jumps.sort()
    for a in range(s, e - 4, 4):
        reach = max([reach] + [hi for lo, hi in jumps if lo == a])
        w = word.get(a, 0)  # blr, rfi, or b (a tail call: Pikmin's ctor right after one, in __construct_new_array)
        if (w in (0x4E800020, 0x4C000064) or w >> 26 == 18 and not w & 1) and reach <= a and word.get(a + 4):
            cuts.append(a + 4)
    return cuts + [e]


def write(funcs, names, path):
    with open(path, "w", encoding="utf-8") as f:
        for a, size in funcs:
            f.write(f"{names.get(a, f'fn_{a:08X}')} = .text:0x{a:08X}; // type:function size:0x{size:X}\n")


def _selftest():
    hdr = bytearray(0x100)
    code = struct.pack(">8I", 0x48000009, 0x4E800020,  # 0: bl +8 ; blr
                       0x9421FFF0, 0x4E800020,          # 8: stwu (called) ; blr
                       0x9421FFF0, 0x4E800020,          # 16: stwu after blr: a new function
                       0, 0)
    struct.pack_into(">I", hdr, 0, 0x100)
    struct.pack_into(">I", hdr, 0x48, 0x80003000)
    struct.pack_into(">I", hdr, 0x90, len(code))
    struct.pack_into(">I", hdr, 0xE0, 0x80003000)
    got = discover(bytes(hdr) + code)
    assert got == [(0x80003000, 8), (0x80003008, 8), (0x80003010, 8)], got
    code = struct.pack(">5I", 0x80000000, 0x41820008, 0x4E800020, 0x4E800020, 7)  # a word; beq over a blr; blr; a word
    assert data_functions([(0x80005000, code)], {0x80005004, 0x80003000}) == [(0x80005004, 12)]
    code = [0x41820008, 0x4E800020, 0x4E800020, 0x38600001, 0x4E800020]  # beq over a blr; then an unused function
    assert split(dict(zip(range(0, 20, 4), code)), 0, 20) == [12, 20]
    code = [0x4E800020, 0x7C0903A6, 0x4E800420, 0x4E800020, 0x4E800020, 0x60000000]  # a blr; a switch of two cases; more
    assert split(dict(zip(range(0, 24, 4), code)), 0, 24, [[12, 16]]) == [4, 20, 24]
    assert split(dict(zip(range(0, 24, 4), code)), 0, 24) == [24]
    code = [0x3863FFF8, 0x48001000, 0x38000001, 0x4E800020]  # subi; b elsewhere (tail call); then another function
    assert split(dict(zip(range(0, 16, 4), code)), 0, 16) == [8, 16]
    code = [0x38000001, 0x4182000C, 0x4BFFFFF8, 0x60000000, 0x4E800020]  # a loop's b back, its exit jumps past it
    assert split(dict(zip(range(0, 20, 4), code)), 0, 20) == [20]


if __name__ == "__main__":
    _selftest()
    ap = argparse.ArgumentParser()
    ap.add_argument("dol")
    ap.add_argument("out")
    ap.add_argument("--names", help='"0xADDR name" lines')
    args = ap.parse_args()
    names = {}
    if args.names:
        for line in open(args.names, encoding="utf-8"):
            p = line.split()
            if len(p) >= 2:
                names[int(p[0], 16)] = p[1]
    funcs = discover(open(args.dol, "rb").read())
    write(funcs, names, args.out)
    print(f"{len(funcs)} functions")
