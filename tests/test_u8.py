"""tools/u8.py on a made-up archive: the files with their folder, a folder's end, only the RELs taken, nothing from another file."""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
import u8  # noqa: E402

names = b"\0rel\0a.rel\0deep\0b.REL\0c.dat\0d.rel\0"
at = {n: names.index(b"\0" + n.encode() + b"\0") + 1 for n in ("rel", "a.rel", "deep", "b.REL", "c.dat", "d.rel")}
# root(rel(a.rel, deep(b.REL)), c.dat, d.rel): "deep" and "rel" end at the same entry
entries = [(1 << 24, 0, 7), (1 << 24 | at["rel"], 0, 5), (at["a.rel"], 0x100, 3), (1 << 24 | at["deep"], 1, 5),
           (at["b.REL"], 0x110, 2), (at["c.dat"], 0x120, 4), (at["d.rel"], 0x130, 1)]
table = b"".join(struct.pack(">3I", *e) for e in entries) + names
data = bytearray(0x140)
data[:0x20 + len(table)] = u8.MAGIC + struct.pack(">3I", 0x20, len(table), 0x100) + bytes(16) + table
data[0x100:0x103], data[0x110:0x112], data[0x130:0x131] = b"AAA", b"BB", b"D"


def read(d):
    return lambda o, n: bytes(d[o:o + n])


assert u8.files(read(data)) == {"rel/a.rel": (0x100, 3), "rel/deep/b.REL": (0x110, 2), "c.dat": (0x120, 4), "d.rel": (0x130, 1)}
assert u8.rels(read(data)) == [("rel/a.rel", b"AAA"), ("rel/deep/b.REL", b"BB"), ("d.rel", b"D")]
assert u8.files(read(b"RARC" + data[4:])) == {} and u8.files(read(data[:12])) == {} and u8.files(read(b"")) == {}
assert u8.files(read(data[:0x40])) == {}  # cut short
print("u8: OK")
