"""Keep locally learned Aurora pipeline descriptions across driver cache rebuilds."""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import tempfile


def _rows(path):
    # Read through SQLite so committed WAL pages are included. Never copy a
    # whole profile or attach its schema to the destination.
    with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True, timeout=1)) as db:
        db.execute("PRAGMA trusted_schema=OFF")
        if db.execute("SELECT value FROM aurora_schema").fetchall() != [(1,)]:
            raise ValueError(f"unknown pipeline schema in {path}")
        for row in db.execute("SELECT type, hash, config_version, config_size, config, first_frame_used "
                              "FROM pipeline_cache"):
            kind, key, version, size, data, frame = row
            if (not all(isinstance(x, int) for x in (kind, key, version, size, frame))
                    or not 0 <= kind <= 255 or not 0 <= version <= 0x7fffffff
                    or not isinstance(data, bytes) or len(data) != size or size < 4
                    or int.from_bytes(data[:4], "little") != version or not 0 <= frame <= 0xffffffff):
                raise ValueError(f"invalid pipeline in {path}")
            yield row


def merge_seed(seed, sources):
    """Atomically extend one game's seed, keeping the earliest use of each pipeline."""
    seed = Path(seed)
    rows = {}
    if seed.exists():
        rows = {r[:2]: r for r in _rows(seed)}
    changed = False
    for src in sources:
        if not Path(src).is_file():
            continue
        for row in _rows(Path(src)):
            key = row[:2]
            prior = rows.get(key)
            if prior is not None:
                if prior[2:5] != row[2:5]:
                    raise ValueError(f"conflicting pipeline {key} in {src}")
                if prior[5] <= row[5]:
                    continue
            rows[key] = row
            changed = True
    if not changed:
        return False

    # Only the two tables read by Aurora. Never include driver binaries.
    with tempfile.TemporaryDirectory(dir=seed.parent) as tmp:
        dest = Path(tmp) / seed.name
        with closing(sqlite3.connect(dest)) as db:
            db.executescript("""
                CREATE TABLE aurora_schema(value INTEGER);
                INSERT INTO aurora_schema VALUES(1);
                CREATE TABLE pipeline_cache (
                    type INTEGER NOT NULL, hash INTEGER NOT NULL, config_version INTEGER NOT NULL,
                    config_size INTEGER NOT NULL, config BLOB NOT NULL, first_frame_used INTEGER NOT NULL,
                    PRIMARY KEY (type, hash));
            """)
            db.executemany("INSERT INTO pipeline_cache VALUES (?,?,?,?,?,?)", rows.values())
            db.commit()
            if db.execute("PRAGMA quick_check").fetchall() != [("ok",)]:
                raise ValueError("invalid pipeline database")
        os.replace(dest, seed)
    return True
