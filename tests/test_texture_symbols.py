from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from recomp import texture_wrap_symbols


class TextureSymbols(unittest.TestCase):
    def test_wrap_and_filter(self):
        rows = [(0, 28, "fn_00000000"), (28, 56, "GXInitTexObjFilter")]
        data = bytearray.fromhex("80030000 508007BE 90030000 80030000 50A0173A 90030000 4E800020")

        class Image:
            def word(self, addr):
                return struct.unpack_from(">I", data, addr)[0]

        self.assertEqual(texture_wrap_symbols(rows, Image()), [(0, 28, "GXInitTexObjWrapMode"), rows[1]])
        for mismatch in (rows[:1], rows + [(84, 28, "GXInitTexObjWrapMode")],
                         [rows[0], (28, 56, "other")]):
            self.assertEqual(texture_wrap_symbols(mismatch, Image()), mismatch)
        for i in range(len(data)):
            data[i] ^= 1
            self.assertEqual(texture_wrap_symbols(rows, Image()), rows)
            data[i] ^= 1


if __name__ == "__main__":
    unittest.main()
