"""tools/cvm.py on a made-up volume and ELF: the files found with their place, only the functions the data leads to kept."""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import cvm  # noqa: E402


def entry(name, block, size, folder=False):
    n = 33 + len(name) + (len(name) + 1) % 2
    return (bytes([n, 0]) + struct.pack("<I", block) + bytes(4) + struct.pack("<I", size) + bytes(11)
            + bytes([2 * folder]) + bytes(6) + bytes([len(name)]) + name).ljust(n, b"\0")


# header of 0x1800 bytes, then ISO 9660 blocks 16 (its descriptor), 20 (root), 21 (a folder), 22 (a file)
base = 0x1800
v = bytearray(base + 23 * 2048)
v[:4] = b"CVMH"
at = lambda block: base + block * 2048  # noqa: E731
v[at(16):at(16) + 6] = b"\x01CD001"
root = entry(b"\0", 20, 2048, True)
v[at(16) + 156:at(16) + 156 + len(root)] = root
for block, entries in ((20, root + entry(b"\1", 20, 2048, True) + entry(b"DIR", 21, 2048, True)), (21, entry(b"A.ELF;1", 22, 5))):
    v[at(block):at(block) + len(entries)] = entries
read = lambda o, n: bytes(v[o:o + n])  # noqa: E731
assert cvm.volume(read, len(v)) == {"DIR/A.ELF": (at(22), 5)}, cvm.volume(read, len(v))
assert cvm.volume(lambda o, n: bytes(n), 0x10000) == {}

# main calls used; nothing leads to unused; the data points to main
CODE, DATA = 0x80100000, 0x80100040
strings, names = b"\0.data\0", b"\0main\0used\0unused\0"
symbols = bytes(16) + b"".join(struct.pack(">3I2BH", names.index(n), a, 16, 2, 0, 1) for n, a in
                               ((b"main", CODE), (b"used", CODE + 16), (b"unused", CODE + 32)))
parts = [struct.pack(">16I", *range(16)), struct.pack(">I", CODE), symbols, names,
         struct.pack(">IIi", CODE + 4, 2 << 8 | 10, 0), struct.pack(">IIi", DATA, 1 << 8 | 1, 0), strings]
place, body = [], b""
for p in parts:
    place.append(52 + len(body))
    body += p
section = lambda name, kind, flags, addr, i, link=0, info=0: (  # noqa: E731
    struct.pack(">10I", name, kind, flags, addr, place[i], len(parts[i]), link, info, 0, 0))
table = bytes(40) + section(0, 1, 6, CODE, 0) + section(1, 1, 3, DATA, 1) + section(0, 2, 0, 0, 2, 4) \
    + section(0, 3, 0, 0, 3) + section(0, 4, 0, 0, 4, 3, 1) + section(0, 4, 0, 0, 5, 3, 2) + section(0, 3, 0, 0, 6)
head = b"\x7fELF\x01\x02".ljust(16, b"\0") + struct.pack(">HHIIIIIHHHHHH", 2, 20, 1, CODE, 0, 52 + len(body), 0, 52, 0, 0, 40, 8, 7)
rel, image = cvm.program(head + body + table)
assert rel["functions"] == [(CODE, 16, "main"), (CODE + 16, 16, "used")], rel["functions"]
assert rel["fixed"] == CODE and rel["id"] == cvm.digest(parts[0]) and image[cvm.PREFIX:] == parts[0] + parts[1]
assert cvm.digest(parts[0]) != cvm.digest(parts[0][:-4] + b"\0\0\0\0")
assert cvm.program(b"not an ELF") is None
print("cvm: OK")
