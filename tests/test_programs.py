"""Discs with several programs: which ones the main program hands over to, and their code (a DOL, or a TGC's)."""
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import disc  # noqa: E402
import dolnative  # noqa: E402


def dol(text):
    """One section of code at 0x100."""
    head = bytearray(0x100)
    struct.pack_into(">I", head, 0, 0x100)
    struct.pack_into(">I", head, 0x48, 0x80003100)
    struct.pack_into(">I", head, 0x90, len(text))
    return bytes(head) + text


main, other, inner = dol(b"exec OTHER.DOL then tgc/inner.tgc"), dol(b"other"), dol(b"inside a tgc")
tgc = struct.pack(">14I", 0xAE0F38A2, 0, 0x40, 0, 0, 0, 0, 0x80, len(inner), 0, 0, 0, 0, 0).ljust(0x80, b"\0") + inner
files = [("other.dol", other), ("inner.tgc", tgc), ("unused.dol", dol(b"never named"))]
image, names, entries, at = bytearray(0x10000), b"", b"", 0x4000
image[0x1000:0x1000 + len(main)] = main
where = {}
for name, data in files:
    entries += struct.pack(">3I", len(names), at, len(data))
    names += name.encode() + b"\0"
    image[at:at + len(data)] = data
    where[name] = at
    at += 0x1000
fst = struct.pack(">3I", 1 << 24, 0, len(files) + 1) + entries + names
image[0x2000:0x2000 + len(fst)] = fst
struct.pack_into(">3I", image, 0x420, 0x1000, 0x2000, len(fst))
with tempfile.TemporaryDirectory() as d:
    iso = os.path.join(d, "disc.iso")
    with open(iso, "wb") as f:
        f.write(image)
    found = dolnative.other_programs(iso, disc.dol_bytes(iso))
    assert {a: os.path.basename(n) for a, n in found.items()} == {where["other.dol"]: "other.dol", where["inner.tgc"]: "inner.tgc"}, found
    assert dolnative.program_dol(iso, where["other.dol"]) == other
    assert dolnative.program_dol(iso, where["inner.tgc"]) == inner
    # names made while playing ("%s.dol"): each program of the disc
    text = dol(b"exec %s.dol")
    image[0x1000:0x1000 + 0x100 + 0x40] = text.ljust(0x140, b"\0")
    with open(iso, "wb") as f:
        f.write(image)
    found = dolnative.other_programs(iso, disc.dol_bytes(iso))
    assert sorted(os.path.basename(n) for n in found.values()) == ["other.dol", "unused.dol"], found
assert dolnative.is_main("/sys/Main.dol", main, main)  # the same code again: built once
assert not dolnative.is_main("other.dol", other, main) and not dolnative.is_main("inner.tgc", main, main)
print("programs: OK")
