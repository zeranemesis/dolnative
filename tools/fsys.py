"""Genius Sonority's FSYS archives (Pokemon XD, Colosseum): the game's code modules (RELs) are inside them.

Header: "FSYS", file count at 0x0C, at 0x40 the offset of a table of per-file entry offsets. Entry (0x70 bytes):
id and type at 0x00 (type = byte 2: 0x1C a REL), data offset 0x04, size 0x08, flags 0x0C (bit 31: compressed),
name offset 0x24. Compressed data: "LZSS", size, packed size (with this header), 0, then classic LZSS
(4 KiB window from 0xFEE, a flag byte per 8 items, bit set = a literal, else 12-bit position and length - 3).
"""
import struct

REL_TYPE = 0x1C


def lzss(src, size):
    out, win, r, i = bytearray(), bytearray(4096), 0xFEE, 0
    while len(out) < size and i < len(src):
        flags = src[i]
        i += 1
        for b in range(8):
            if len(out) >= size or i >= len(src):
                break
            if flags >> b & 1:
                c = src[i]
                i += 1
                out.append(c)
                win[r] = c
                r = (r + 1) & 0xFFF
            else:
                pos, n = src[i] | (src[i + 1] & 0xF0) << 4, (src[i + 1] & 0xF) + 3
                i += 2
                for k in range(n):
                    c = win[(pos + k) & 0xFFF]
                    out.append(c)
                    win[r] = c
                    r = (r + 1) & 0xFFF
    return bytes(out[:size])


def rels(read):
    """[(name, data)] of the RELs in an archive; read(offset, length) reads the archive"""
    head = read(0, 0x44)
    if len(head) < 0x44 or head[:4] != b"FSYS":
        return []
    count, table = struct.unpack(">I", head[0xC:0x10])[0], struct.unpack(">I", head[0x40:0x44])[0]
    if not 0 < count < 0x10000:
        return []
    found = []
    for e in struct.unpack(f">{count}I", read(table, 4 * count)):
        w = struct.unpack(">10I", read(e, 0x28))
        if (w[0] >> 8) & 0xFF != REL_TYPE:
            continue
        name = read(w[9], 64).split(b"\0")[0].decode("latin-1")
        if w[3] & 0x80000000:
            size, packed = struct.unpack(">II", read(w[1] + 4, 8))
            found.append((name, lzss(read(w[1] + 16, packed - 16), size)))
        else:
            found.append((name, read(w[1], w[2])))
    return found


if __name__ == "__main__":  # self-check: a literal run, then a match reaching back into it
    packed = bytes([0b00000111]) + b"abc" + bytes([0xEE, 0xF0 | 3])  # 3 literals, then 6 bytes from 0xFEE
    assert lzss(packed, 9) == b"abcabcabc", lzss(packed, 9)
    print("fsys ok")
