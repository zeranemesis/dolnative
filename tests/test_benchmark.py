"""Native frame timing checks with a non-zero counter origin."""
import hashlib
import os
import pathlib
import sqlite3
from contextlib import closing
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))
from benchmark import summarize, compare, audio_summary, idle_summary, snapshot_shaders
import dolnative
from compare_runs import evaluate


class FrameTimes(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.csv = pathlib.Path(folder.name) / "frames.csv"

    def write(self, counters):
        self.csv.write_text("qpc_ticks,frequency,retrace\n" +
                            "".join(f"{n},1000,{i}\n" for i, n in enumerate(counters)), encoding="ascii")

    def test_exact_window(self):
        self.write([1000, 1300, 1320, 1340, 1360, 1800])
        stats = summarize(self.csv, 0.3, 0.06)
        self.assertEqual((stats["fps"], stats["intervals"], stats["max_ms"]), (50, 3, 20))
        self.assertEqual(summarize(self.csv)["over_1_5x_median"], 2)

    def test_percentiles(self):
        self.write([1000 + 20*i for i in range(100)] + [3100])
        stats = summarize(self.csv)
        self.assertEqual((stats["p95_ms"], stats["p99_ms"], stats["max_ms"]), (20, 20, 120))

    def test_lows_and_regression(self):
        self.write([1000 + 20*i for i in range(1000)] + [21100])
        stats = summarize(self.csv)
        self.assertEqual(stats["low_1pct_fps"], 33.333)
        self.assertEqual(stats["low_0_1pct_fps"], 8.333)
        self.assertFalse(compare(stats, stats, 0)["regressions"])
        slower = dict(stats, fps=stats["fps"] * .9, p99_ms=25)
        self.assertEqual(compare(stats, slower, 5)["regressions"], ["fps", "p99_ms"])
        with self.assertRaises(ValueError):
            compare(stats, slower, -1)

    def test_batch(self):
        self.write([1000, 1020, 1040, 1060])
        base = dict(summarize(self.csv), audio_errors=0, audio_low_queue=1)
        candidate = dict(base, audio_errors=1)
        report = evaluate({"A": [base], "B": [base]}, {"A": [candidate, base]}, 5)
        self.assertEqual(report["A"]["regressions"], ["audio_errors"])
        self.assertEqual(report["B"]["regressions"], ["missing_candidate"])

    def test_pad_age(self):
        self.csv.write_text("qpc_ticks,frequency,retrace,pad_ticks\n"
                            "1000,1000,1,996\n1020,1000,2,0\n1040,1000,3,1032\n")
        stats = summarize(self.csv)
        self.assertEqual(stats["pad_samples"], 2)
        self.assertEqual(stats["pad_to_submit_median_ms"], 6)
        self.assertEqual(stats["pad_to_submit_p99_ms"], 8)

    def test_audio(self):
        self.assertEqual(audio_summary(self.csv), {})
        self.csv.write_text("lowQueue=2 queueErrors=1 putFailures=3 renderMaxUs=5678\n"
                            "lowQueue=0 queueErrors=0 putFailures=1 renderMaxUs=3000\n")
        self.assertEqual(audio_summary(self.csv), {"audio_low_queue": 2, "audio_errors": 5,
                                                  "audio_mix_max_ms": 5.678})

    def test_scheduler_diagnostics(self):
        self.csv.write_text("perf: 50 img/s\n")
        self.assertEqual(idle_summary(self.csv), {})
        self.csv.write_text("idle: sleeps=50 signals=2 failures=0\n"
                            "perf: 50 img/s\nidle: sleeps=51 signals=1 failures=1\n")
        self.assertEqual(idle_summary(self.csv), {"idle_periods": 2, "idle_sleeps": 101,
                                                 "idle_signals": 3, "idle_failures": 1,
                                                 "idle_sleeps_per_period": 50.5})
        self.write([1000, 1020, 1040])
        base = summarize(self.csv)
        report = evaluate({"A": [base]}, {"A": [dict(base, idle_failures=1)]}, 5)
        self.assertEqual(report["A"]["regressions"], ["idle_failures"])

    def test_longest_intervals(self):
        self.csv.write_text("qpc_ticks,frequency,retrace,pad_ticks\n"
                            "1000,1000,0,0\n1300,1000,4294967295,0\n1340,1000,1,1320\n"
                            "1360,1000,2,0\n")
        peaks = summarize(self.csv, .3)["longest_intervals"]
        self.assertEqual(len(peaks), 2)
        self.assertEqual(peaks[0], {"end_s": .34, "gap_ms": 40, "retrace_delta": 2, "pad_to_submit_ms": 20})
        self.assertIsNone(peaks[1]["pad_to_submit_ms"])
        self.write(range(1000, 1500, 20))
        self.assertEqual(len(summarize(self.csv)["longest_intervals"]), 5)

    def test_shader_snapshot(self):
        source = self.csv.parent
        target = source / "state"
        target.mkdir()
        (source / "MemoryCardA.raw").write_bytes(b"untouched")
        path = source / "pipeline_cache.db"
        with closing(sqlite3.connect(path)) as db:
            db.execute("pragma journal_mode=WAL")
            db.execute("create table shaders (id integer)")
            db.execute("insert into shaders values (17)")
            db.commit()
            self.assertEqual(snapshot_shaders(source, target), [path.name])
            self.assertFalse((target / "MemoryCardA.raw").exists())
            with closing(sqlite3.connect(target / path.name)) as copy:
                self.assertEqual(copy.execute("select id from shaders").fetchone(), (17,))
            with self.assertRaises(FileExistsError):
                snapshot_shaders(source, target)
            self.assertEqual(db.execute("select id from shaders").fetchone(), (17,))

    def test_over_limit_by_retrace_includes_boundary_intervals(self):
        self.csv.write_text("qpc_ticks,frequency,retrace\n"
                            "0,1000,4294967295\n30,1000,0\n60,1000,0\n90,1000,2\n120,1000,\n")
        report = summarize(self.csv, .01, .1, max_gap_ms=25)
        self.assertEqual(report["over_limit"], 4)
        self.assertEqual(report["over_limit_by_retrace"], {"same": 1, "one": 1, "multiple": 1, "unknown": 1})

    def test_strict_budget(self):
        self.write([1000, 1025, 1050, 1075, 1101])
        self.assertEqual(summarize(self.csv, max_gap_ms=25)["over_limit"], 1)
        self.assertEqual(summarize(self.csv, max_gap_ms=26)["over_limit"], 0)
        for limit in [0, -1, float("nan"), float("inf")]:
            with self.assertRaises(ValueError):
                summarize(self.csv, max_gap_ms=limit)
        with self.assertRaises(ValueError):
            summarize(self.csv, 0, 1, 25)

    def test_strict_edges_and_batch(self):
        self.write([1000, 1200, 1220, 1240, 1440])
        bad = summarize(self.csv, .19, .06, 25)
        self.assertEqual(bad["over_limit"], 2)
        self.assertEqual(bad["worst_violation_ms"], 200)
        good = dict(bad, over_limit=0)
        result = evaluate({"A": [bad]}, {"A": [good, good, bad]}, 5)
        self.assertEqual(result["A"]["regressions"], ["over_limit"])

    def test_slow_mix(self):
        self.csv.write_text("lowQueue=0 queueErrors=0 putFailures=0 renderMaxUs=66000 emptyAfterSlowMix=1\n")
        self.assertEqual(audio_summary(self.csv)["audio_empty_after_slow_mix"], 1)

    def test_invalid(self):
        for counters in [[], [123], [1000, 999]]:
            self.write(counters)
            with self.assertRaises(ValueError):
                summarize(self.csv)


class NativeLauncher(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name)
        self.iso = self.root / "test.iso"
        self.iso.write_bytes(b"TEST01")
        digest = hashlib.sha1(b"test").hexdigest()[:12]
        self.game = self.root / "dolnative" / "games" / ("TEST01-" + digest)
        self.game.mkdir(parents=True)
        self.exe = self.game / "dolnative.exe"
        self.exe.write_bytes(b"MZ")

    @unittest.skipUnless(os.name == "nt", "Windows process priority")
    def test_game_priority(self):
        with mock.patch.dict(os.environ):
            os.environ.pop("DOLN_GAME_PRIORITY", None)
            self.assertEqual(dolnative.game_creation_flags(), dolnative.subprocess.ABOVE_NORMAL_PRIORITY_CLASS)
            os.environ["DOLN_GAME_PRIORITY"] = "normal"
            self.assertEqual(dolnative.game_creation_flags(), 0)

    def test_prepared_cache(self):
        seed = self.game / "initial_pipeline_cache.db"
        marker = self.game / "shaders.done"
        seed.touch()
        self.assertFalse(dolnative.shaders_prepared(self.game, self.exe, seed))
        marker.touch()
        self.assertTrue(dolnative.shaders_prepared(self.game, self.exe, seed))
        os.utime(marker, (1000000000, 1000000000))
        self.assertFalse(dolnative.shaders_prepared(self.game, self.exe, seed))

    def test_feature_markers(self):
        self.assertFalse(dolnative.supports(self.exe, "DOLN_FRAME_TIMES"))
        for encoding in ("ascii", "utf-16-le"):
            self.exe.write_bytes(b"MZ" + "DOLN_FRAME_TIMES".encode(encoding))
            self.assertTrue(dolnative.supports(self.exe, "DOLN_FRAME_TIMES"))

    def test_relink_latest_translation(self):
        for name, timestamp in (("gen", 1000000000), ("gen2", 1000000100)):
            table = self.game / name / "table.c"
            table.parent.mkdir()
            table.touch()
            os.utime(table, (timestamp, timestamp))
        build = self.root / "dolnative" / "build"
        build.mkdir()
        (build / "cpu-profile.txt").write_text("avx2")
        # a new build folder is configured twice (CMake writes its first build file another way), the next times once
        for configured in (2, 1):
            with mock.patch.dict(os.environ, LOCALAPPDATA=str(self.root)), \
                    mock.patch.object(sys, "argv", ["dolnative", str(self.iso), "--relink", "--no-run"]), \
                    mock.patch.object(dolnative.disc, "dol_bytes", return_value=b"test"), \
                    mock.patch.object(dolnative, "other_programs", return_value={}), \
                    mock.patch.object(dolnative, "host_cpu_profile", return_value="avx2"), \
                    mock.patch.object(dolnative, "msvc_env", return_value={}), \
                    mock.patch.object(dolnative, "step") as step:
                dolnative.main()
            self.assertEqual([call.args[0] for call in step.call_args_list], ["configuration"] * configured + ["compilation"])
            for call in step.call_args_list[:configured]:
                self.assertIn(f"-DGEN_DIR={self.game / 'gen2'}", call.args[1])
            (build / "build.ninja").touch()


if __name__ == "__main__":
    unittest.main()
