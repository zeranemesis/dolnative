"""tools/rvz.py on images made here: every way a chunk is stored, in each compression, and damaged files refused."""
import bz2
import hashlib
import lzma
import os
import random
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import nkit  # noqa: E402
import rvz  # noqa: E402

CHUNK = 0x8000
WORDS = [random.Random(1).getrandbits(32) for _ in range(17)]


def slow_padding(words, start, size):
    """The generator word by word, as its description tells it, against nkit.padding's 32 at a time."""
    w = list(words)
    for i in range(17, 521):
        w.append((w[i - 17] << 23 ^ w[i - 16] >> 9 ^ w[i - 1]) & 0xFFFFFFFF)

    def forward():
        for i in range(521):
            w[i] ^= w[i - 32] if i >= 32 else w[i + 521 - 32]
    for _ in range(4):
        forward()
    out = bytearray()
    while len(out) < start + size:
        for x in w:
            out += bytes((x >> 24, x >> 18 & 0xFF, x >> 8 & 0xFF, x & 0xFF))
        forward()
    return bytes(out[start:start + size])


def image(magic, method, original=True):
    """(the image, the disc)"""
    rnd = random.Random(2)
    head = b"GTSE01\0\0".ljust(0x80, b"\1")
    noise = rnd.randbytes(CHUNK - 0x80)
    first = head + noise
    half = rnd.randbytes(0x1234)
    packed = struct.pack(">I", len(half)) + half + struct.pack(">I", CHUNK - len(half) | 1 << 31) + struct.pack(">17I", *WORDS)
    second = half + slow_padding(WORDS, len(half), CHUNK - len(half))
    if magic == b"WIA\1":
        packed = second
    last = b"end" * 500
    disc = first + second + bytes(CHUNK) + last
    props = b""
    if method == rvz.LZMA:
        props = bytes([3 + 9 * (0 + 5 * 2)]) + struct.pack("<I", 1 << 20)
        chain = [{"id": lzma.FILTER_LZMA1, "dict_size": 1 << 20, "lc": 3, "lp": 0, "pb": 2}]
    elif method == rvz.LZMA2:
        props = bytes([16])  # 1 MiB
        chain = [{"id": lzma.FILTER_LZMA2, "dict_size": 1 << 20}]

    def pack(data):
        if method == rvz.NONE:
            return data
        if method == rvz.PURGE:
            data = data.rstrip(b"\0")
            data = struct.pack(">2I", 0, len(data)) + data
            return data + hashlib.sha1(data).digest()
        if method == rvz.BZIP2:
            return bz2.compress(data)
        if method == rvz.ZSTD:
            from compression.zstd import compress
            return compress(data)
        return lzma.compress(data, lzma.FORMAT_RAW, filters=chain)
    kept = b"NKIT  v1" + struct.pack(">I", zlib.crc32(disc)) + hashlib.md5(disc).digest() + hashlib.sha1(disc).digest() + bytes(8)
    kept = kept if original else b""
    body, groups = b"", []
    base = 0x48 + 0xDC + len(kept)
    tables = 0x400
    for data, unpacked in ((first, 0), (packed, len(packed) if packed != second else 0), (b"", 0), (last, 0)):
        stored = pack(data) if data else b""
        flag = 1 << 31
        if data is last and magic == b"RVZ\1":  # one left as it is
            stored, flag = data, 0
        place = tables + len(body)
        body += stored + bytes(-len(stored) % 4)
        groups.append((place >> 2, len(stored) | flag, unpacked) if magic == b"RVZ\1" else (place >> 2, len(stored)))
    groups[2] = (0, 0, 0)[:len(groups[2])]
    regions = pack(struct.pack(">2Q2I", 0x80, len(disc) - 0x80, 0, 4))
    table = pack(b"".join(struct.pack(f">{len(g)}I", *g) for g in groups))
    record = struct.pack(">4I", 1, method, 5, CHUNK) + head + struct.pack(">2IQ20s", 0, 0x30, 0, hashlib.sha1().digest())
    record += struct.pack(">IQIIQI", 1, base, len(regions), 4, base + len(regions), len(table)) + bytes([len(props)]) + props.ljust(7, b"\0")
    whole = tables + len(body)
    top = magic + struct.pack(">3I20s2Q", 0x01000000, 0x00030000, len(record), hashlib.sha1(record).digest(), len(disc), whole)
    front = top + hashlib.sha1(top).digest() + record + kept + regions + table
    assert len(front) <= tables
    return front.ljust(tables, b"\0") + body, disc


class Rvz(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.src, self.dst = (os.path.join(self.folder.name, n) for n in ("a.rvz", "a.iso"))

    def convert(self, data):
        with open(self.src, "wb") as f:
            f.write(data)
        said = rvz.to_iso(self.src, self.dst)
        with open(self.dst, "rb") as f:
            return f.read(), said

    def test_padding(self):
        for start, size in ((0, 0x8000), (5, 3000), (0x7FF0, 16), (0, 0x9001)):
            self.assertEqual(nkit.padding(WORDS, start + size)[start:], slow_padding(WORDS, start, size))

    def test_every_compression(self):
        for magic, methods in ((b"RVZ\1", (rvz.NONE, rvz.BZIP2, rvz.LZMA, rvz.LZMA2, rvz.ZSTD)),
                               (b"WIA\1", (rvz.NONE, rvz.PURGE, rvz.BZIP2, rvz.LZMA, rvz.LZMA2))):
            for method in methods:
                with self.subTest(magic=magic, method=method):
                    try:
                        import compression.zstd  # noqa: F401
                    except ImportError:
                        if method == rvz.ZSTD:
                            self.skipTest("this Python has no Zstandard")
                    data, disc = image(magic, method)
                    self.assertEqual(self.convert(data), (disc, True))
                    self.assertTrue(rvz.readable(self.src))
                    data, disc = image(magic, method, original=False)
                    self.assertEqual(self.convert(data), (disc, False))

    def test_damaged(self):
        data, _ = image(b"RVZ\1", rvz.NONE)
        for at in (0x10, 0x60, 0x400 + 0x100, len(data) - 5):  # the header, the record, a chunk, the last one
            broken = bytearray(data)
            broken[at] ^= 1
            with self.subTest(at=at), self.assertRaises(ValueError):
                self.convert(broken)
        with self.assertRaises(ValueError):
            self.convert(data[:-100])


if __name__ == "__main__":
    unittest.main()
