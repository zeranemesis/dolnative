"""NKit GameCube image (.nkit.iso: a disc whose padding was taken out) back to the disc it came from.

  python nkit.py game.nkit.iso game.iso

Between two files the image keeps, instead of the padding, its size in a word. The padding Nintendo's tools wrote is the
output of a generator that starts again every 0x8000 bytes from the game's ID and the place on the disc. The image also
keeps the CRC-32 of the whole original disc: the result is that disc, byte for byte, or refused.
"""
import os
import struct
import sys
import zlib

import disc

from texts import T

M32 = 0xFFFFFFFF
BLOCK = 0x8000
_MASKS = b"\xff\x00\xff\xff", b"\x00\xff\x00\x00"
_KEEP, _SHIFTED = (int.from_bytes(m * (16 * 521), "big") for m in _MASKS)


def is_nkit(path):
    with open(path, "rb") as f:
        f.seek(0x200)
        return f.read(8) == b"NKIT v01"


def padding_block(game, number, index):
    """The 0x8000 bytes of padding at index * 0x8000. game: the ID's first four bytes; number: of the disc (0, 1)."""
    a, b, c, d = game
    s = ((c << 24 | b << 16 | (c + d << 8) + a + b) ^ number) * 0x260BCD5 & M32 ^ index * 0x1EF29123 & M32
    w, top = [], 0
    for _ in range(17):
        for _ in range(32):
            s = s * 0x5D588B65 + 1 & M32
            top = top >> 1 | s & 0x80000000
        w.append(top)
    w[16] ^= w[0] >> 9 ^ w[16] << 23 & M32
    return padding(w, BLOCK)


def padding(words, size):
    """The generator's first bytes from its 17 first words (an RVZ image keeps these: rvz.py)."""
    w = list(words)
    for i in range(1, 505):
        w.append(w[i - 1] << 23 & M32 ^ w[i] >> 9 ^ w[i + 15])
    # word n is then word n-521 ^ word n-32: 32 words at a time, in 16 integers of 32 words and one of 9
    raw = struct.pack(">521I", *w)
    n = [int.from_bytes(raw[i:i + 128], "big") for i in range(0, 2084, 128)]
    low, out, whole = (1 << 23 * 32) - 1, [], -(-size // 2084)
    for turn in range(3 + whole):
        n[0] ^= (n[15] & low) << 288 | n[16]
        for i in range(1, 16):
            n[i] ^= n[i - 1]
        n[16] ^= n[15] >> 23 * 32
        if turn >= 3:
            out += [x.to_bytes(128, "big") for x in n[:16]] + [n[16].to_bytes(36, "big")]
    keep, shifted = (_KEEP, _SHIFTED) if whole == 16 else (int.from_bytes(m * (whole * 521), "big") for m in _MASKS)
    x = int.from_bytes(b"".join(out), "big")
    return (x & keep | x >> 2 & shifted).to_bytes(whole * 2084, "big")[:size]


def restore(src, dst):
    # the padding begins with 28 zeros, after some files only: by the FST alone in Sunshine, everywhere in others
    # shortcut: two rules tried against the CRC-32, any other mix refused
    if not any(_write(src, dst, rule) for rule in ((lambda gaps: gaps == 0), (lambda gaps: True))):
        os.remove(dst)
        raise ValueError(f"{src}: " + T("le disque d'origine n'a pas pu être retrouvé (somme de contrôle différente)"))


def _write(src, dst, zeros_at):
    """Whether dst is the original disc, by its CRC-32."""
    with open(src, "rb") as f:
        head = f.read(0x440)
        crc, _, size = struct.unpack_from(">3I", head, 0x208)
        fst_at, fst_size = struct.unpack_from(">2I", head, 0x424)
        f.seek(fst_at)
        fst = bytearray(f.read(fst_size))
        count = struct.unpack_from(">I", fst, 8)[0]
        files = sorted((*struct.unpack_from(">2I", fst, 12 * i + 4), i) for i in range(1, count) if not fst[12 * i])
        # what to write: (from the image, size) or (None, size of the padding)
        plan, out, at = [(0, fst_at), (fst_at, fst_size)], fst_at + fst_size, fst_at + fst_size
        for start, length, i in files + [(os.path.getsize(src), 0, 0)]:
            end = at + 3 & ~3
            if start - end == 4 or not i and start - end > 4:  # the image's own end is rounded up
                f.seek(end)
                gap = int.from_bytes(f.read(4), "big")
                plan.append((at, end - at))
                plan.append((None, gap))
                out += end - at + gap
            elif start >= at and start - at < 4:
                plan.append((at, start - at))
                out += start - at
            else:  # shortcut: padding with pieces of data or already emptied; to write the day such an image turns up
                raise ValueError(f"{src}: " + T("forme de NKit non prise en charge"))
            if out > size:
                raise ValueError(f"{src}: " + T("NKit abîmé"))
            if i:
                struct.pack_into(">I", fst, 12 * i + 4, out)
            plan.append((start, length))
            out, at = out + length, start + length
        head = bytearray(head)
        head[0x200:0x21C] = bytes(0x1C)
        check = done = gaps = 0
        with open(dst, "wb") as o:
            def put(data):
                nonlocal check, done
                o.write(data)
                check, done = zlib.crc32(data, check), done + len(data)
            for start, length in plan:
                if start is None:
                    zeros = min(length, 0x1C if zeros_at(gaps) else 0)
                    gaps += 1
                    put(bytes(zeros))
                    length -= zeros
                    while length:
                        inside = done % BLOCK
                        piece = padding_block(head[:4], head[6], done // BLOCK)[inside:inside + length]
                        put(piece)
                        length -= len(piece)
                    continue
                if start == fst_at:
                    put(fst)
                    continue
                f.seek(start)
                while length:
                    data = f.read(min(length, 1 << 22))
                    if not data:
                        raise ValueError(f"{src}: " + T("NKit incomplet"))
                    length -= len(data)
                    if f.tell() - len(data) == 0:
                        data = bytes(head) + data[len(head):]
                    put(data)
    return done == size and check == crc


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    restore(sys.argv[1], sys.argv[2])


if __name__ == "__main__":
    main()
