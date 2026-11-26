"""GameCube disc image helpers. Usage: python disc.py extract-dol game.iso main.dol"""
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


if __name__ == "__main__":
    if len(sys.argv) != 4 or sys.argv[1] != "extract-dol":
        sys.exit(__doc__)
    with open(sys.argv[3], "wb") as out:
        out.write(dol_bytes(sys.argv[2]))
