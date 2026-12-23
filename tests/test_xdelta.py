"""Hand-made VCDIFF patches, good and broken, against tools/xdelta.py; a padding block and a small NKit image."""
import lzma
import os
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
import nkit  # noqa: E402
import xdelta  # noqa: E402

SOURCE = bytes(range(200)) * 5


def num(n):
    out = [n & 127]
    while n := n >> 7:
        out.append(n & 127 | 128)
    return bytes(reversed(out))


def window(target, data=b"", inst=b"", addr=b"", source=None, check=None, packed=0, length=None, kind=1):
    body = num(len(target) if length is None else length) + bytes([packed]) + num(len(data)) + num(len(inst)) + num(len(addr))
    body += struct.pack(">I", zlib.adler32(target) if check is None else check) + data + inst + addr
    where = num(source[0]) + num(source[1]) if source else b""
    return bytes([4 | (kind if source else 0)]) + where + num(len(body)) + body


def patch(*windows, flags=0, extra=b""):
    return xdelta.MAGIC + bytes([flags]) + extra + b"".join(windows)


ADD0, RUN0, COPY_SELF, COPY_HERE = 1, 0, 19, 19 + 16  # opcodes whose size follows (copies: modes 0 and 1)
GOOD = b"Bonjour" + SOURCE[50:250] + b"zz" * 10
GOOD_WINDOW = window(GOOD, b"Bonjourz", bytes([ADD0, 7, COPY_SELF]) + num(200) + bytes([RUN0, 20]), num(10), (300, 40))


class Xdelta(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def file(self, name, data):
        path = os.path.join(self.dir.name, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def run_patch(self, data, source=SOURCE):
        p = xdelta.Patch(self.file("p", data))
        self.addCleanup(p.close)
        out = os.path.join(self.dir.name, "out")
        try:
            xdelta.apply(p, self.file("s", source), out)
        except xdelta.PatchError:
            self.assertEqual({"p", "s"}, set(os.listdir(self.dir.name)))  # nothing half-written is left
            raise
        with open(out, "rb") as f:
            return f.read()

    def refused(self, data, about, source=SOURCE):
        with self.assertRaisesRegex(xdelta.PatchError, about):
            self.run_patch(data, source)

    def test_add_copy_run(self):
        self.assertEqual(self.run_patch(patch(GOOD_WINDOW)), GOOD)

    def test_header_and_two_windows(self):
        self.assertEqual(self.run_patch(patch(GOOD_WINDOW, window(b"fin", b"fin", b"\x04"), flags=4, extra=num(3) + b"abc")), GOOD + b"fin")

    def test_overlapping_copy(self):  # "ab" then a copy of 9 from 2 back, in mode 1
        self.assertEqual(self.run_patch(patch(window(b"ab" * 5 + b"a", b"ab", bytes([3, COPY_HERE, 9]), num(2)))), b"ab" * 5 + b"a")

    def test_copy_from_source_into_target(self):  # the last 2 bytes of the segment, then what the copy has just made
        want = SOURCE[8:10] * 4
        self.assertEqual(self.run_patch(patch(window(want, b"", bytes([COPY_SELF, 8]), num(8), (10, 0)))), want)

    def test_address_caches_and_pairs(self):
        # ADD 1 + COPY 4 mode 0 (163), COPY 4 mode 2 = near[0] + 3 (52), COPY 4 mode 6 = same[5] (116)
        self.assertEqual(xdelta.TABLE[163], ((xdelta.ADD, 1, 0), (xdelta.COPY, 4, 0)))
        self.assertEqual(xdelta.TABLE[52][0], (xdelta.COPY, 4, 2))
        self.assertEqual(xdelta.TABLE[116][0], (xdelta.COPY, 4, 6))
        want = b"!" + SOURCE[5:9] + SOURCE[8:12] + SOURCE[5:9]
        self.assertEqual(self.run_patch(patch(window(want, b"!", bytes([163, 52, 116]), num(5) + num(3) + b"\5", (100, 0)))), want)

    def test_copy_from_result(self):  # VCD_TARGET: what an earlier window made
        self.assertEqual(self.run_patch(patch(GOOD_WINDOW, window(b"jour", b"", bytes([COPY_SELF, 4]), num(3), (7, 0), kind=2))), GOOD + b"jour")

    def test_lzma_sections_go_on_from_window_to_window(self):
        first, second = b"A" * 300 + bytes(range(100)), bytes(range(100)) + b"B" * 300
        # Python cannot flush an xz stream between two sections: the first one is given all of it but its end
        whole = lzma.compress(first + second, lzma.FORMAT_XZ)
        for cut in range(len(whole) - 1, 0, -1):
            d = lzma.LZMADecompressor(lzma.FORMAT_XZ)
            if len(d.decompress(whole[:cut])) >= 400:
                break
        unpack = xdelta._Lzma()
        self.assertEqual(unpack(num(400) + whole), first)
        self.assertEqual(unpack(num(400)), second)
        self.assertEqual(self.run_patch(patch(window(first, num(400) + lzma.compress(first), bytes([ADD0]) + num(400), packed=1), flags=1, extra=b"\2")), first)

    def test_zeros_take_no_room(self):  # same content, a hole in the middle and one at the end
        n = 1 << 20
        want = b"a" + bytes(n) + b"b" * 70000 + bytes(n)
        inst = b"".join(bytes([RUN0]) + num(k) for k in (1, n, 70000, n))
        got = self.run_patch(patch(window(want, b"a\0b\0", inst)))
        self.assertTrue(got == want)
        import mods
        import time
        time.sleep(1.5)  # Windows counts it a moment after
        self.assertLess(mods.on_disk(os.path.join(self.dir.name, "out")), n)

    def test_wrong_disc(self):
        self.refused(patch(GOOD_WINDOW), "pas celui", bytes(1000))
        p = xdelta.Patch(self.file("p", patch(GOOD_WINDOW)))
        self.addCleanup(p.close)
        self.assertTrue(xdelta.fits(p, self.file("s", SOURCE)))
        self.assertFalse(xdelta.fits(p, self.file("s", bytes(1000))))

    def test_source_too_small(self):
        self.refused(patch(GOOD_WINDOW), "plus petit", SOURCE[:100])

    def test_cut_short(self):
        whole = patch(GOOD_WINDOW)
        for n in range(len(whole)):
            if n != 5:  # a header alone: a patch that makes an empty file
                self.refused(whole[:n], "patch|incomplet")

    def test_bad_addresses_and_sizes(self):
        self.refused(patch(window(b"x" * 4, b"", bytes([COPY_SELF, 4]), num(300), (100, 0))), "hors du fichier")
        self.refused(patch(window(b"x" * 4, b"", bytes([COPY_HERE, 4]), num(200), (100, 0))), "hors du fichier")
        self.refused(patch(window(b"x" * 4, b"xxxx", bytes([ADD0, 5]))), "trop pleine")
        self.refused(patch(window(b"x" * 4, b"xx", bytes([ADD0, 4]))), "manquantes")
        self.refused(patch(window(b"x" * 4, b"", bytes([RUN0, 4]))), "manquantes")
        self.refused(patch(window(b"x" * 4, b"xx", bytes([3]))), "incomplète")
        self.refused(patch(window(b"x", b"x", b"\2", length=1 << 40)), "abîmé")
        self.refused(patch(window(b"x" * 4, b"", bytes([COPY_SELF, 4]), num(0), (4, 0), kind=2)), "hors du fichier")
        self.refused(patch(window(b"x" * 4, b"", bytes([COPY_SELF, 4]), b"")), "trop courte")

    def test_unknown_kinds(self):
        self.refused(patch(GOOD_WINDOW, flags=1, extra=b"\1"), "DJW")
        self.refused(patch(GOOD_WINDOW, flags=2), "table de codes")
        self.refused(b"PK\3\4" + bytes(40), "pas un patch")


class Nkit(unittest.TestCase):
    def test_padding(self):  # the American Mario Golf at 0x100000
        self.assertEqual(nkit.padding_block(b"GFTE", 0, 32)[:16].hex(), "0c329b89457e2f3e6d4e75a1cc166d78")

    def test_restore(self):
        # header, FST at 0x440 (root and two files), padding, a, padding, b
        def disc(a, b, head):
            fst = struct.pack(">9I", 1 << 24, 0, 3, 0, a, 5, 2, b, 8) + b"a\0b\0"
            h = bytearray(b"GFTE01".ljust(0x440, b"\0"))
            h[0x200:0x200 + len(head)] = head
            struct.pack_into(">2I", h, 0x424, 0x440, len(fst))
            return bytes(h) + fst
        pad = b"".join(nkit.padding_block(b"GFTE", 0, i) for i in range(4))
        start = 0x440 + 40
        for all_zeros in (False, True):
            a, b = 0x9000, 0x12000
            whole = disc(a, b, b"") + bytes(28) + pad[start + 28:a] + b"aaaaa" + bytes(3)
            whole += (bytes(28) + pad[a + 36:b] if all_zeros else pad[a + 8:b]) + b"b" * 8
            small = disc(start + 4, start + 16, b"NKIT v01" + struct.pack(">3I", zlib.crc32(whole), 0, len(whole)))
            small += struct.pack(">I", a - start) + b"aaaaa" + bytes(3) + struct.pack(">I", b - a - 8) + b"b" * 8
            with tempfile.TemporaryDirectory() as d:
                src, dst = os.path.join(d, "s"), os.path.join(d, "d")
                with open(src, "wb") as f:
                    f.write(small)
                nkit.restore(src, dst)
                with open(dst, "rb") as f:
                    self.assertEqual(f.read(), whole)
                with open(src, "r+b") as f:
                    f.seek(0x208)
                    f.write(b"\0\0\0\0")
                self.assertRaises(ValueError, nkit.restore, src, dst)
                self.assertFalse(os.path.exists(dst))


if __name__ == "__main__":
    unittest.main()
