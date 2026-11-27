"""Name functions from Dolphin's signature database (Sys/totaldb.dsy of a Dolphin install: the Nintendo SDK
and common libraries of many versions), by Dolphin's code checksum and size.

python dsy_names.py totaldb.dsy main.dol symbols.txt out_symbols.txt

Only unnamed functions (fn_XXXXXXXX) whose checksum and size match exactly one name are renamed. The
database is read where the user installed Dolphin; nothing of it is copied into this project.
"""
import os
import re
import struct
import sys

import port_symbols


def checksum(code):
    """Dolphin's HashSignatureDB::ComputeCodeChecksum: opcode fields only, no registers nor addresses."""
    s = 0
    for (w,) in struct.iter_unpack(">I", code):
        op = w & 0xFC000000
        aux = op >> 26
        op2 = op3 = 0
        if aux == 4:
            op2 = w & 0x3F
            if op2 in (0, 8, 16, 21, 22):
                op3 = w & 0x7C0
        elif aux in (7, 8, 10, 11, 12, 13, 14, 15):
            op2 = w & 0x03FF0000
        elif aux in (19, 31, 63):
            op2 = w & 0x7FF
        elif aux == 59:
            op2 = w & 0x3F
            if op2 < 16:
                op3 = w & 0x7C0
        elif 32 <= aux < 56:
            op2 = w & 0x03FF0000
        s = ((s << 17) & 0xFFFE0000) | ((s >> 15) & 0x0001FFFF)
        s ^= op | op2 | op3
    return s


def load_dsy(path):
    d = open(path, "rb").read()
    n = struct.unpack_from("<I", d, 0)[0]
    db = {}
    for i in range(n):
        cs, size = struct.unpack_from("<II", d, 4 + i * 136)
        raw = d[12 + i * 136:4 + (i + 1) * 136].split(b"\0")[0].decode("latin1")
        name, _, obj = raw.partition("\t")
        name = name.strip()
        if not size or "(" in name or " " in name:  # C names only: the natives are C functions
            continue
        db.setdefault((cs, size), {})[name] = obj.strip()  # name -> object file ("os.a OSThread.o")
    return db


# natives whose code is byte for byte another SDK function's: the code cannot tell them apart, only their
# position can (port_symbols.py, from a game with a decomp)
TWINS = {"AIRegisterDMACallback", "VISetPreRetraceCallback", "VISetPostRetraceCallback", "sndSeqContinue",
         "sndSeqPause", "OSGetProgressiveMode", "OSGetEuRgb60Mode",
         # three float stores at different offsets: MKDD's GXInitLightPos was named GXInitLightAttnK
         "GXInitLightAttnA", "GXInitLightAttnK", "GXInitLightPos"}
MIN_ALONE = 24  # smaller functions (getters...) also exist in game code: named only next to their file


def rename(db, dol, lines, natives=frozenset()):
    read = port_symbols.dol_reader(dol)
    funcs = list(port_symbols.functions(lines))
    taken = {n for _, n, _, _ in funcs}
    out = list(lines)
    cands, obj_of = {}, {}  # index in funcs -> candidates; index -> object file once named
    for k, (i, name, addr, size) in enumerate(funcs):
        code = read(addr, size)
        if code and port_symbols.UNNAMED.match(name):
            c = db.get((checksum(code), size))
            if c:
                cands[k] = c
    named = 0

    def give(k, new, twin_ok=False):
        nonlocal named
        i, name = funcs[k][0], funcs[k][1]
        if new in taken or (new in TWINS and not twin_ok) or not re.match(r"^[A-Za-z_]\w*$", new):
            return False
        out[i] = out[i].replace(name, new, 1)
        taken.add(new)
        obj_of[k] = cands[k][new]
        named += 1
        return True

    for k, c in cands.items():
        if len(c) == 1 and funcs[k][3] >= MIN_ALONE:
            give(k, next(iter(c)))
    # functions already named (by a game with a decomp) count as evidence too: their file, from the database
    file_of = {}
    for c in db.values():
        for n, o in c.items():
            file_of.setdefault(n, o)
    for k, (i, name, addr, size) in enumerate(funcs):
        if not port_symbols.UNNAMED.match(name) and name in file_of:
            obj_of[k] = file_of[name]
    strong = dict(obj_of)  # named on their own: the only evidence a native's name may rest on
    for _ in range(3):  # small or ambiguous ones: the candidate from the same object file as a neighbour
        for k, c in cands.items():
            if k in obj_of:
                continue
            near = {obj_of[j] for j in (k - 1, k + 1) if j in obj_of}
            pick = [n for n, o in c.items() if o in near and n not in taken]
            if len(pick) == 1:  # twins: by elimination, the other one already named inside its own file
                give(k, pick[0], twin_ok=True)
    # identical code in two files (AIRegisterDMACallback / VISetPreRetraceCallback): a small function whose
    # named neighbours all come from another file than its name's loses it
    # a name with a native replacement must be confirmed by a neighbour from its file: a wrong one would
    # swap a game function for SDK code
    for k in [k for k in obj_of if k in cands]:  # only what this pass named
        near = {obj_of[j] for j in (k - 1, k + 1) if j in obj_of}
        new = out[funcs[k][0]].split(" ", 1)[0]
        # natives: their file must be the commonest among the functions named on their own around them
        window = [strong[j] for j in range(k - 8, k + 9) if j != k and j in strong]
        top = max(set(window), key=window.count) if window else None
        # or at a file boundary: the functions on one side all from its file
        sides = [[strong[j] for j in rng if j in strong] for rng in (range(k - 4, k), range(k + 1, k + 5))]
        edge = any(len(s) >= 2 and all(o == obj_of[k] for o in s) for s in sides)
        if (funcs[k][3] < 64 and near and obj_of[k] not in near) or (new in natives and obj_of[k] != top and not edge):
            i, name = funcs[k][0], funcs[k][1]
            out[i] = lines[i]
            del obj_of[k]
            named -= 1
    return out, named


if __name__ == "__main__":
    assert checksum(struct.pack(">I", 0x4E800020)) == 0x4C000020  # blr: opcode 19, xo 16
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    db = load_dsy(sys.argv[1])
    lines = open(sys.argv[3], encoding="utf-8").read().splitlines()
    import recomp
    natives = recomp.read_natives(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "runtime"))
    out, named = rename(db, open(sys.argv[2], "rb").read(), lines, natives)
    open(sys.argv[4], "w", encoding="utf-8").write("\n".join(out) + "\n")
    print(f"{named} functions named from {sys.argv[1]}")
