"""Regression checks for the native pipeline seed. No game files required."""
from contextlib import closing
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from shader_seeds import merge_seed


class Seeds(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.seed = Path(tmp.name) / "seed.db"
        self.src = Path(tmp.name) / "pipeline_cache.db"
        self.db = sqlite3.connect(self.src)
        self.addCleanup(self.db.close)
        self.db.executescript("""
            PRAGMA journal_mode=WAL;
            CREATE TABLE aurora_schema(value INTEGER);
            INSERT INTO aurora_schema VALUES(1);
            CREATE TABLE pipeline_cache(type, hash, config_version, config_size, config, first_frame_used);
            CREATE TABLE unrelated(payload TEXT);
            INSERT INTO unrelated VALUES('do not export');
            INSERT INTO pipeline_cache VALUES(1,-2,15,4,X'0F000000',80);
        """)

    def test_merge_wal_preserves_old_rows_and_earliest_use(self):
        self.assertTrue(merge_seed(self.seed, [self.src]))
        self.db.executescript("""
            UPDATE pipeline_cache SET first_frame_used=10;
            INSERT INTO pipeline_cache VALUES(0,7,2,4,X'02000000',9);
        """)
        self.assertTrue(merge_seed(self.seed, [self.src]))
        self.db.executescript("DELETE FROM pipeline_cache WHERE hash=7; UPDATE pipeline_cache SET first_frame_used=90;")
        before = self.seed.stat().st_mtime_ns
        self.assertFalse(merge_seed(self.seed, [self.src]))
        self.assertEqual(self.seed.stat().st_mtime_ns, before)
        with closing(sqlite3.connect(self.seed)) as db:
            self.assertEqual(db.execute("SELECT hash, first_frame_used FROM pipeline_cache ORDER BY hash").fetchall(),
                             [(-2, 10), (7, 9)])
            self.assertEqual(db.execute("SELECT name FROM sqlite_master WHERE type='table' ORDER BY name").fetchall(),
                             [('aurora_schema',), ('pipeline_cache',)])

    def test_invalid_or_conflicting_source_preserves_seed(self):
        merge_seed(self.seed, [self.src])
        original = self.seed.read_bytes()
        for sql in ("UPDATE pipeline_cache SET config_size=3",
                    "UPDATE pipeline_cache SET config_size=4,config=X'02000000'",
                    "UPDATE pipeline_cache SET config_version=2",
                    "UPDATE aurora_schema SET value=2"):
            self.db.executescript(sql)
            with self.assertRaises(ValueError):
                merge_seed(self.seed, [self.src])
            self.assertEqual(self.seed.read_bytes(), original)

    def test_out_of_range_fields_are_rejected(self):
        for field, value in (("type", -1), ("type", 256), ("first_frame_used", 2**32),
                             ("config_version", 2**32 + 15)):
            with self.subTest(field=field, value=value):
                self.db.execute(f"UPDATE pipeline_cache SET {field}=?", (value,))
                self.db.commit()
                with self.assertRaises(ValueError):
                    merge_seed(self.seed, [self.src])
                self.assertFalse(self.seed.exists())
                self.db.execute("UPDATE pipeline_cache SET type=1, config_version=15, first_frame_used=80")
                self.db.commit()

    def test_missing_source_is_a_noop(self):
        self.assertFalse(merge_seed(self.seed, [self.seed.parent / "missing.db"]))
        self.assertFalse(self.seed.exists())


if __name__ == "__main__":
    unittest.main()
