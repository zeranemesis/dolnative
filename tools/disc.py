"""GameCube disc image helpers.

  python disc.py extract-dol game.iso main.dol
As a module: dol_bytes(iso), read_file(iso, "files/dll/bootDll.rel"), list_files(iso).
"""
import os
import struct
import sys


def dol_bytes(iso):
    with open(iso, "rb") as f:
        f.seek(0x420)
        off = struct.unpack(">I", f.read(4))[0]
        f.seek(off)
        hdr = f.read(0x100)
        offs = struct.unpack_from(">18I", hdr, 0)
        sizes = struct.unpack_from(">18I", hdr, 0x90)
        end = max(o + s for o, s in zip(offs, sizes) if s)
        f.seek(off)
        return f.read(end)


def _fst(f):
    """The file table, and what to add to its places. DOLN_TGC (hexadecimal): the one of the TGC there, a disc in a file."""
    at, shift = int(os.environ.get("DOLN_TGC") or "0", 16), 0
    f.seek(at + 0x10 if at else 0x424)
    off, size = struct.unpack(">2I", f.read(8))
    if at:
        f.seek(at + 0x24)
        files, was = struct.unpack(">I12xI", f.read(20))
        shift = at + files - was
    f.seek(at + off)
    return f.read(size), shift


def list_files(iso):
    """{"files/dir/name": (disc offset, size)} with paths as the decomp's config writes them."""
    with open(iso, "rb") as f:
        fst, shift = _fst(f)
    count = struct.unpack_from(">I", fst, 8)[0]
    names = fst[12 * count:]
    out, stack = {}, [(count, "files")]

    def name(i):
        o = struct.unpack_from(">I", fst, 12 * i)[0] & 0xFFFFFF
        return names[o:names.index(b"\0", o)].decode("latin-1")

    for i in range(1, count):
        while stack and i >= stack[-1][0]:
            stack.pop()
        flags_name, a, b = struct.unpack_from(">3I", fst, 12 * i)
        path = stack[-1][1] + "/" + name(i)
        if flags_name >> 24:
            stack.append((b, path))
        else:
            out[path] = (a + shift, b)
    return out


def read_file(iso, path, files=None):
    files = files or list_files(iso)
    off, size = files[path]
    with open(iso, "rb") as f:
        f.seek(off)
        return f.read(size)


if __name__ == "__main__":
    if len(sys.argv) != 4 or sys.argv[1] != "extract-dol":
        sys.exit(__doc__)
    with open(sys.argv[3], "wb") as out:
        out.write(dol_bytes(sys.argv[2]))
