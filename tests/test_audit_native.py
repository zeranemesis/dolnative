from pathlib import Path
import tempfile
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from audit_native import audit, pcm, compare_frame, disc_queries, melee_window


class NativeAudit(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.raw = self.root / "ai.raw"

    def test_silence_crosses_block(self):
        self.raw.write_bytes(b"\x00\x80\x00\x00" + bytes(65536 + 4) + b"\x00\x00\x01\x00")
        stats = pcm(self.raw)
        self.assertEqual(stats["longest_silence_frames"], 16385)
        self.assertEqual(stats["peak"], 32768)
        self.assertEqual(stats["signal"], "present")

    def test_empty_silent_and_truncated(self):
        for data, state in ((b"", "empty"), (bytes(8), "silent")):
            self.raw.write_bytes(data)
            self.assertEqual(pcm(self.raw)["signal"], state)
        self.raw.write_bytes(b"xx")
        with self.assertRaises(ValueError):
            pcm(self.raw)

    def test_log_counters(self):
        (self.root / "frames.csv").write_text("qpc_ticks,frequency\n0,1000\n20,1000\n70,1000\n")
        log = self.root / "runtime.log"
        log.write_text("perf: events 4.5 ms\n[MusyX] FX allocation failed fx=226\nSE Entry Error\n")
        result = audit(self.root, limit=25)
        self.assertEqual(result["event_peak_second_ms"], 4.5)
        self.assertEqual(result["timing"]["over_limit"], 1)
        self.assertEqual(len(result["fx_rejections"]), 1)
        self.assertEqual(len(result["sound_entry_errors"]), 1)
        self.assertIsNone(result["dvd_failures"])
        log.write_text("dvd: open /missing -> -1\ndvd: open /file -> 20\n")
        self.assertEqual(len(audit(self.root)["dvd_failures"]), 1)

    def test_pipeline_waits_scoped_by_actual_field_times(self):
        (self.root / "frames.csv").write_text("qpc_ticks,frequency\n100,1000\n120,1000\n140,1000\n160,1000\n")
        (self.root / "runtime.log").write_text(
            "field: 1 101 105 0 0 0 1\nwaiting for draw pipeline a\n"
            "field: 2 110 120 0 0 0 1\nwaiting for draw pipeline b\ntimed out waiting for draw pipeline b\n"
            "field: 3 115 135 0 0 0 1\nwaiting for draw pipeline c\n"
            "field: 4 120 145 0 0 0 1\nwaiting for draw pipeline d\n")
        report = audit(self.root, .02, .02)
        self.assertEqual(report["pipeline_waits_logged"], 4)
        self.assertEqual(report["pipeline_timeouts"], 1)
        window = report["pipeline_window"]
        self.assertEqual((window["inside"], window["uncertain"]), (1, 1))
        self.assertEqual([x["pipelines"] for x in window["intervals"]], [["b"], ["c"]])

    def test_probe_followed_by_other_directory(self):
        missing = "dvd: /cut/foo.sfd -> -1"
        success = "dvd: open ./intro/FOO.SFD -> 113"
        self.assertEqual(disc_queries([missing, success]), ([], [missing]))
        self.assertEqual(disc_queries([success, missing]), ([missing], []))

    def test_melee_rejects_demo_wrong_stage_and_missing_samples(self):
        (self.root / "frames.csv").write_text(
            "qpc_ticks,frequency,retrace\n0,1000,1\n1000,1000,60\n2000,1000,120\n")
        log = self.root / "runtime.log"
        sample = "watch: [80479D30]=06061804 [803FA260]=00000002\n"
        first = sample + "perf: 60 img/s, retrace 60, ...\n"
        last = "perf: 60 img/s, retrace 120, ...\n"
        log.write_text(first + sample + last)
        self.assertEqual(melee_window(self.root, 0, 2, 2)["periods"], 2)
        for bad in ("", sample.replace("06061804", "18180001"),
                    sample.replace("00000002", "00000003"), sample.replace("06061804", "06061801") + sample):
            log.write_text(first + bad + last)
            with self.assertRaises(ValueError):
                melee_window(self.root, 0, 2, 2)

    def test_melee_trophy_requires_classic_archive_and_valid_trophy(self):
        (self.root / "frames.csv").write_text("qpc_ticks,frequency,retrace\n0,1000,1\n1000,1000,60\n")
        log = self.root / "runtime.log"
        entry = "dvd: open entry 407 (GrNFg.dat) -> 1\n"
        sample = "watch: [80479D30]=03031829 [8049EDAC]=00000087\n"
        period = "perf: 60 img/s, retrace 60, ...\n"
        log.write_text(entry + sample + period)
        self.assertEqual(melee_window(self.root, 0, 1, 83)["samples"], 1)
        for bad in (sample, entry + sample.replace("00000087", "FFFFFFFF"),
                    entry + "melee warp: mode 3 state 40 stage -1\n" + sample,
                    entry + entry.replace("GrNFg", "GrIz") + sample,
                    entry + "watch: [80479D30]=06061804 [803FA260]=00000053\n"):
            log.write_text(bad + period)
            with self.assertRaises(ValueError):
                melee_window(self.root, 0, 1, 83)

    def test_pair(self):
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("optional Pillow")
        native, ref = self.root / "a.png", self.root / "b.png"
        img = Image.new("RGB", (4, 3))
        img.save(native)
        img.putpixel((1, 2), (1, 2, 3))
        img.save(ref)
        self.assertEqual(compare_frame(native, ref)["changed_pixels"], 1)
        img.resize((2, 2)).save(ref)
        with self.assertRaises(ValueError):
            compare_frame(native, ref)


if __name__ == "__main__":
    unittest.main()
