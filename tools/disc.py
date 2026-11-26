"""GameCube disc image helpers.

  python disc.py extract-dol game.iso main.dol
As a module: dol_bytes(iso), read_file(iso, "files/dll/bootDll.rel"), list_files(iso).
"""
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
    f.seek(0x424)
    off, size = struct.unpack(">2I", f.read(8))
    f.seek(off)
    return f.read(size)


def list_files(iso):
    """{"files/dir/name": (disc offset, size)} with paths as the decomp's config writes them."""
    with open(iso, "rb") as f:
        fst = _fst(f)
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
            out[path] = (a, b)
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
