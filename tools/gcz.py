"""GCZ (Dolphin's compressed GameCube image) to ISO, without Dolphin.

Header (little-endian): magic 0xB10BC001, sub type, compressed data size (u64), data size (u64), block size,
block count; then a u64 pointer per block (bit 63: stored uncompressed), a u32 Adler-32 per block, then the blocks,
each a zlib stream.
usage: gcz.py <disc.gcz> <out.iso>
"""
import struct
import sys
import zlib

MAGIC = 0xB10BC001


def to_iso(src, dst):
    with open(src, "rb") as f, open(dst, "wb") as out:
        magic, _, csize, dsize, bsize, count = struct.unpack("<IIQQII", f.read(32))
        if magic != MAGIC:
            raise ValueError(f"{src}: not a GCZ")
        ptrs = struct.unpack(f"<{count}Q", f.read(8 * count))
        f.read(4 * count)  # Adler-32 of each block: zlib checks its own data
        base = 32 + 12 * count
        for k, p in enumerate(ptrs):
            raw = not p & (1 << 63)
            p &= ~(1 << 63)
            end = ptrs[k + 1] & ~(1 << 63) if k + 1 < count else csize
            f.seek(base + p)
            data = f.read(end - p)
            block = zlib.decompress(data) if raw else data
            out.write(block[:min(bsize, dsize - k * bsize)])


def _selftest():
    import os
    import tempfile
    disc = bytes(range(256)) * 300 + b"\0" * 1000  # 77800 bytes: two 32 KiB blocks and a short one
    bsize, blocks = 0x8000, []
    for k in range(0, len(disc), bsize):
        chunk = disc[k:k + bsize].ljust(bsize, b"\0")
        blocks.append((zlib.compress(chunk), True) if k == 0 else (chunk, False))
    ptrs, off = [], 0
    for data, z in blocks:
        ptrs.append(off | (0 if z else 1 << 63))
        off += len(data)
    with tempfile.TemporaryDirectory() as d:
        src, dst = os.path.join(d, "a.gcz"), os.path.join(d, "a.iso")
        with open(src, "wb") as f:
            f.write(struct.pack("<IIQQII", MAGIC, 0, off, len(disc), bsize, len(blocks)))
            f.write(struct.pack(f"<{len(ptrs)}Q", *ptrs) + b"\0" * 4 * len(ptrs))
            f.write(b"".join(data for data, _ in blocks))
        to_iso(src, dst)
        assert open(dst, "rb").read() == disc


if __name__ == "__main__":
    _selftest()
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    to_iso(sys.argv[1], sys.argv[2])
