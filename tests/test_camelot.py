from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import mock_open, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import camelot
import recomp


def addresses(*words):
    return camelot.built_addresses(struct.pack(f">{len(words)}I", *words), scheduled=True)


class CamelotCallbacks(unittest.TestCase):
    def test_float_work_between_address_halves(self):
        # lis r9 followed by loads into f9 and arithmetic on floating registers.
        work = [0xC13F0008, 0xED29002A] * 5 + [0x397D0004]
        self.assertIn(0x80415980, addresses(0x3D208041, *work, 0x39295980))
        self.assertIn(0x8040FFE0, addresses(0x3D208041, *work, 0x3929FFE0))

    def test_new_value_and_branch_stop_scan(self):
        for stop in (0x39200001, 0x4E800020, 0x48000010, 0x41820010):
            self.assertNotIn(0x80415980, addresses(0x3D208041, stop, 0x39295980))

    def test_bounded_scan(self):
        self.assertEqual(addresses(0x3D208041, *([0xC13F0008] * 16), 0x39295980), set())


class TennisAudio(unittest.TestCase):
    emitter = (0x800BDCD8, 0x4C, "fn_800BDCD8")
    listener = (0x800BE4CC, 0x210, "fn_800BE4CC")

    def test_native_pair_for_pal_revision_only(self):
        other = (0x80001000, 4, "unrelated")
        rows = [other, self.emitter, self.listener]
        with patch("builtins.open", mock_open(read_data=b"other revision")):
            self.assertEqual(recomp.tennis_audio_symbols(rows, "fixture"), rows)
            with patch("recomp.hashlib.sha1") as sha:
                sha.return_value.hexdigest.return_value = "eac72aea5b676df0f1d05c8812a86ee138f92b2c"
                self.assertEqual(recomp.tennis_audio_symbols(rows, "fixture"), [
                    other, (0x800BDCD8, 0x4C, "sndAddEmitter2StudioEx"),
                    (0x800BE4CC, 0x210, "sndAddListener")])

    def test_partial_or_mismatched_map_is_untouched(self):
        for rows in ([self.listener], [self.emitter],
                     [self.emitter, (0x800BE4CC, 0x214, "fn_800BE4CC")]):
            self.assertEqual(recomp.tennis_audio_symbols(rows, "unused"), rows)


if __name__ == "__main__":
    unittest.main()
