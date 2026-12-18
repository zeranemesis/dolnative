"""Report native frame intervals from DOLN_FRAME_TIMES, optionally over a time window."""
import argparse
import csv
import heapq
import json
import math
import re
import statistics
from pathlib import Path


def snapshot_shaders(source, state):
    """Snapshot only graphics databases, including any committed WAL pages."""
    import sqlite3
    import time
    from contextlib import closing

    copied = []
    for name in ("pipeline_cache.db", "dawn_cache.db"):
        src = source / name
        if not src.is_file():
            continue
        dest = state / name
        # The timed launch creates a new, private state directory.
        dest.touch(exist_ok=False)
        deadline = time.monotonic() + 15

        def progress(status, remaining, total):
            if remaining and time.monotonic() > deadline:
                raise TimeoutError(f"shader snapshot timed out: {src}")
            if status in (sqlite3.SQLITE_BUSY, sqlite3.SQLITE_LOCKED) and time.monotonic() > deadline:
                raise TimeoutError(f"shader cache busy: {src}")

        try:
            with closing(sqlite3.connect(src.resolve().as_uri() + "?mode=ro", uri=True)) as db:
                with closing(sqlite3.connect(dest)) as target:
                    db.backup(target, pages=512, progress=progress, sleep=.05)
                    if target.execute("pragma quick_check").fetchall() != [("ok",)]:
                        raise ValueError(f"invalid shader cache: {src}")
            copied.append(name)
        except (OSError, sqlite3.Error, ValueError) as error:
            dest.unlink(missing_ok=True)
            raise ValueError(f"unable to copy shader cache {name}: {error}") from error
    return copied


def summarize(path, start=0, duration=None, max_gap_ms=None):
    if max_gap_ms is not None and (not math.isfinite(max_gap_ms) or max_gap_ms <= 0):
        raise ValueError("invalid maximum frame interval")
    last_tick = None
    violations = 0
    worst = None
    if not math.isfinite(start) or start < 0 or duration is not None and (not math.isfinite(duration) or duration <= 0):
        raise ValueError("invalid time window")
    gaps, pad_age, peaks = [], [], []
    by_retrace = {"same": 0, "one": 0, "multiple": 0, "unknown": 0}
    last_retrace = None
    first = prev = freq = None
    with Path(path).open(encoding="ascii", newline="") as stream:
        for row in csv.DictReader(stream):
            tick = int(row["qpc_ticks"])
            hz = int(row["frequency"])
            if first is None:
                first, freq = tick, hz
            if hz != freq or hz <= 0 or last_tick is not None and tick < last_tick:
                raise ValueError("inconsistent performance counter")
            elapsed = (tick - first) / hz
            retrace = int(row["retrace"]) if row.get("retrace") else None
            step = None if retrace is None or last_retrace is None else (retrace - last_retrace) & 0xFFFFFFFF
            last_retrace = retrace
            # The strict check also covers a stall straddling a window boundary.
            if max_gap_ms is not None and last_tick is not None and elapsed > start:
                if duration is None or (last_tick - first) / hz < start + duration:
                    delta = 1000 * (tick - last_tick) / hz
                    if delta > max_gap_ms:
                        violations += 1
                        # Count VI callbacks, not physical monitor refreshes. Some games target two per image.
                        category = "unknown" if step is None else "same" if step == 0 else "one" if step == 1 else "multiple"
                        by_retrace[category] += 1
                        if worst is None or delta > worst[0]:
                            worst = (delta, elapsed)
            last_tick = tick
            if duration is not None and elapsed > start + duration:
                break
            if elapsed >= start:
                pad = int(row.get("pad_ticks") or 0)
                age = 1000 * (tick - pad) / hz if 0 < pad <= tick else None
                if age is not None:
                    pad_age.append(age)
                if prev is not None:
                    gap = 1000 * (tick - prev) / hz
                    gaps.append(gap)
                    # Keep only five timestamps even for long recordings.
                    entry = (gap, len(gaps), elapsed, step, age)
                    if len(peaks) < 5:
                        heapq.heappush(peaks, entry)
                    elif gap > peaks[0][0]:
                        heapq.heapreplace(peaks, entry)
                prev = tick
    if max_gap_ms is not None and duration is not None and (first is None or (last_tick - first) / freq < start + duration):
        raise ValueError("recording ends before requested window")
    seconds = sum(gaps) / 1000
    if not seconds:
        raise ValueError("not enough frames in this window")
    gaps.sort()
    median = statistics.median(gaps)

    def low(fraction):
        slowest = gaps[-math.ceil(len(gaps) * fraction):]
        return round(1000 / statistics.mean(slowest), 3)

    result = {
        "low_1pct_fps": low(.01), "low_0_1pct_fps": low(.001),
        "intervals": len(gaps), "seconds": round(seconds, 3),
        "fps": round(len(gaps) / seconds, 3), "median_ms": round(median, 3),
        "p95_ms": round(gaps[math.ceil(0.95 * len(gaps)) - 1], 3),
        "p99_ms": round(gaps[math.ceil(0.99 * len(gaps)) - 1], 3),
        "max_ms": round(gaps[-1], 3), "over_1_5x_median": sum(g > median * 1.5 for g in gaps),
    }
    if max_gap_ms is not None:
        result.update(gap_limit_ms=max_gap_ms, over_limit=violations, over_limit_by_retrace=by_retrace)
        if worst:
            result.update(worst_violation_ms=round(worst[0], 4), worst_violation_end_s=round(worst[1], 4))
    result["longest_intervals"] = [
        {"end_s": round(end, 4), "gap_ms": round(gap, 3), "retrace_delta": step,
         "pad_to_submit_ms": round(age, 3) if age is not None else None}
        for gap, _, end, step, age in sorted(peaks, reverse=True)
    ]
    if pad_age:
        pad_age.sort()
        result.update(pad_samples=len(pad_age), pad_to_submit_median_ms=round(statistics.median(pad_age), 3),
                      pad_to_submit_p99_ms=round(pad_age[math.ceil(.99 * len(pad_age)) - 1], 3))
    return result


def idle_summary(path):
    """Scheduler waits, not system-wide context switches. Ignore legacy logs."""
    if not path.is_file():
        return {}
    samples = sleeps = signals = failures = 0
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            match = re.match(r"idle: sleeps=(\d+) signals=(\d+) failures=(\d+)", line)
            if match:
                samples += 1
                sleeps += int(match[1])
                signals += int(match[2])
                failures += int(match[3])
    if not samples:
        return {}
    return {"idle_periods": samples, "idle_sleeps": sleeps, "idle_signals": signals,
            "idle_failures": failures, "idle_sleeps_per_period": round(sleeps / samples, 2)}


def audio_summary(path):
    if not path.is_file():
        return {}
    rows = []
    for line in path.read_text(errors="replace").splitlines():
        row = {key: int(value) for key, value in re.findall(r"(\w+)=(\d+)", line)}
        if {"lowQueue", "queueErrors", "putFailures", "renderMaxUs"} <= row.keys():
            rows.append(row)
    if not rows:
        return {}
    result = {"audio_low_queue": sum(r["lowQueue"] for r in rows),
              "audio_errors": sum(r["queueErrors"] + r["putFailures"] for r in rows),
              "audio_mix_max_ms": max(r["renderMaxUs"] for r in rows) / 1000}
    if all("emptyAfterSlowMix" in row for row in rows):
        result["audio_empty_after_slow_mix"] = sum(row["emptyAfterSlowMix"] for row in rows)
    return result


def compare(before, after, tolerance):
    if not math.isfinite(tolerance) or tolerance < 0:
        raise ValueError("invalid regression tolerance")
    changes, regressions = {}, []
    for key in ("fps", "low_1pct_fps", "low_0_1pct_fps", "p95_ms", "p99_ms", "max_ms"):
        delta = 100 * (after[key] / before[key] - 1) if before[key] else None
        changes[key] = round(delta, 2) if delta is not None else None
        if key != "max_ms" and delta is not None and (delta if key.endswith("_ms") else -delta) > tolerance + 1e-9:
            regressions.append(key)
    return {"change_pct": changes, "regressions": regressions}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("frames", type=Path)
    parser.add_argument("--start", type=float, default=0, help="seconds from the first presentation")
    parser.add_argument("--duration", type=float, help="seconds to include")
    parser.add_argument("--baseline", type=Path, help="reference frames.csv for the same scene")
    parser.add_argument("--tolerance", type=float, default=5, help="allowed change in percent")
    parser.add_argument("--max-gap-ms", type=float, help="fail on any interval exceeding this limit")
    args = parser.parse_args()
    try:
        report = summarize(args.frames, args.start, args.duration, args.max_gap_ms)
        if args.baseline:
            reference = summarize(args.baseline, args.start, args.duration)
            report.update(compare(reference, report, args.tolerance))
        print(json.dumps(report, indent=2))
        if report.get("regressions") or report.get("over_limit"):
            raise SystemExit(1)
    except (OSError, KeyError, ValueError, TypeError) as error:
        parser.error(str(error))
