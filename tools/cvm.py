"""CRI's ROFS volumes (.cvm: an ISO 9660 image behind a CVMH/ZONE header) and the ELF programs inside: Sonic CD (Sonic Gems
Collection) keeps each of its levels and menus as one, linked at a fixed address and started through its entry point."""
import bisect
import struct

PREFIX = 32


def volume(read, size):
    """{path: (offset, size)} of the volume read(offset, n) gives, or {} when it is none."""
    if read(0, 4) != b"CVMH":
        return {}
    start = next((k for k in range(0x800, min(size, 0x40000), 0x800) if read(k, 6) == b"\x01CD001"), None)
    if start is None:
        return {}
    root, base, out = read(start + 156, 34), start - 16 * 2048, {}

    def folder(at, n, path, depth):
        if depth > 8 or n > 0x100000:
            raise ValueError("not an ISO 9660 folder")
        b, i = read(base + at * 2048, n), 0
        while i < len(b):
            if not b[i]:  # entries never cross a block
                i = (i // 2048 + 1) * 2048
                continue
            e = b[i:i + b[i]]
            i += b[i]
            name = e[33:33 + e[32]]
            if name in (b"\0", b"\1"):
                continue
            where, length = struct.unpack("<I", e[2:6])[0], struct.unpack("<I", e[10:14])[0]
            path_ = path + name.decode("latin1").split(";")[0]
            if e[25] & 2:
                folder(where, length, path_ + "/", depth + 1)
            else:
                out[path_] = (base + where * 2048, length)
    folder(struct.unpack("<I", root[2:6])[0], struct.unpack("<I", root[10:14])[0], "", 0)
    return out


def program(d):
    """A PowerPC ELF linked at a fixed address, as recomp.load_rels wants it: a REL-like dict (section 1 its code, section 2
    its data) with its functions [(address, size, name)], and its bytes; None for other files."""
    if d[:6] != b"\x7fELF\x01\x02" or struct.unpack(">HH", d[16:20]) != (2, 20):
        return None
    table, count = struct.unpack(">I", d[32:36])[0], struct.unpack(">H", d[48:50])[0]
    secs = [struct.unpack_from(">10I", d, table + 40 * i) for i in range(count)]
    loaded = [s for s in secs if s[2] & 2 and s[1] == 1 and s[5]]
    code = [s for s in loaded if s[2] & 4]
    if not code:
        return None
    lo, end, top = min(s[3] for s in loaded), max(s[3] + s[5] for s in code), max(s[3] + s[5] for s in loaded)
    if lo != min(s[3] for s in code) or any(s[3] > end for s in code) or not 0x80003000 <= lo < top < 0x81800000:
        return None
    if any(lo + (end - lo) // 4 // 8 * 4 < s[3] for s in code):
        raise ValueError("a code section starts past the first eighth: digest() would read a gap")
    image = bytearray(top - lo)
    for s in loaded:
        image[s[3] - lo:s[3] - lo + s[5]] = d[s[4]:s[4] + s[5]]
    functions = {}
    for s in secs:
        if s[1] != 2:
            continue
        names = secs[s[6]][4]
        for x in range(s[4], s[4] + s[5], 16):
            name, value, size, info, _, sec = struct.unpack_from(">3I2BH", d, x)
            if info & 15 == 2 and size and sec < count and secs[sec] in code:
                functions[value] = (size, d[names + name:d.index(b"\0", names + name)].decode("latin1"))
    functions = reached(d, secs, functions)
    sections = [(0, 0, 0), (PREFIX, end - lo, 1)] + ([(PREFIX + end - lo, top - end, 0)] if top > end else [])
    return {"id": digest(image[:end - lo]), "sections": sections, "relocs": [], "size": PREFIX + len(image), "camelot": True,
            "fixed": lo, "functions": [(a, *functions[a]) for a in sorted(functions)]}, bytes(PREFIX) + bytes(image)


def reached(d, secs, functions):
    """The functions the program's data points to and those they lead to, from the relocations the linker left; all of them
    without any. Half of each program is a runtime library it never calls."""
    at = sorted(functions)

    def owner(a):
        i = bisect.bisect_right(at, a) - 1
        return at[i] if i >= 0 and a < at[i] + functions[at[i]][0] else None
    links, todo = {}, []
    for s in secs:
        if s[1] != 4 or s[7] >= len(secs) or not secs[s[7]][2] & 2:
            continue
        name = secs[struct.unpack(">H", d[50:52])[0]][4] + secs[s[7]][0]
        if d[name:name + 5] in (b"extab", b".exta"):  # the exception tables name every function
            continue
        symbols = secs[s[6]][4]
        for x in range(s[4], s[4] + s[5], 12):
            where, info, addend = struct.unpack_from(">IIi", d, x)
            to = owner((struct.unpack_from(">I", d, symbols + 16 * (info >> 8) + 4)[0] + addend) & 0xFFFFFFFF)
            if to is None:
                continue
            if secs[s[7]][2] & 4:
                links.setdefault(owner(where), set()).add(to)
            else:
                todo.append(to)
    if not todo:
        return functions
    seen = set()
    while todo:
        a = todo.pop()
        if a not in seen:
            seen.add(a)
            todo += links.get(a, ())
    return {a: functions[a] for a in seen}


def digest(code):
    """FNV-1a, by words, of the code but its first eighth (it holds .init and gaps the file does not fill): how the
    runtime (rel.c, program_loaded) knows which program is in memory"""
    h, n = 0x811C9DC5, len(code) // 4
    for (w,) in struct.iter_unpack(">I", code[n // 8 * 4:n * 4]):
        h = ((h ^ w) * 0x01000193) & 0xFFFFFFFF
    return h
