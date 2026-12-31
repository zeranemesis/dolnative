"""The SDK's own archives ("U8", arc.h): Chibi-Robo's code modules (RELs) are inside one, files/qp.bin.

Header: 0x55AA382D, offset and size of the file table, offset of the data. Entry (12 bytes): type (1 a folder) and
name offset, then a file's offset from the archive's start and size, or a folder's parent and the entry after its last.
Entry 0 is the root, its last word the entry count; the names follow the entries.
"""
import struct

MAGIC = b"\x55\xAA\x38\x2D"


def files(read):
    """{path: (offset, size)} of an archive; read(offset, length) reads it. {} when it is not one."""
    head = read(0, 16)
    if len(head) < 16 or head[:4] != MAGIC:
        return {}
    at, size = struct.unpack(">2I", head[4:12])
    table = read(at, size) if 12 <= size < 0x1000000 else b""
    count = struct.unpack_from(">I", table, 8)[0] if len(table) == size and size >= 12 else 0
    if not 0 < count <= size // 12:
        return {}
    found, folders = {}, [(count, "")]  # the folders open here: the entry they end at, their path
    for i in range(1, count):
        name, a, b = struct.unpack_from(">3I", table, 12 * i)
        while len(folders) > 1 and i >= folders[-1][0]:
            folders.pop()
        path = folders[-1][1] + table[12 * count + (name & 0xFFFFFF):].split(b"\0", 1)[0].decode("latin-1")
        if name >> 24:
            folders.append((b, path + "/"))
        else:
            found[path] = (a, b)
    return found


def rels(read):
    """[(name, data)] of the RELs in an archive"""
    return [(path, read(at, size)) for path, (at, size) in files(read).items() if path.lower().endswith(".rel")]
