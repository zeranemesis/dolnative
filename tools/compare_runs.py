"""Compare two collections of native benchmark folders, matched by disc and DOL."""
import argparse
import json
import statistics
from pathlib import Path

from benchmark import audio_summary, compare, idle_summary, summarize


def collect(folder, start, duration, max_gap_ms=None):
    runs = {}
    for path in sorted(folder.rglob("summary.json")):
        meta = json.loads(path.read_text(encoding="utf-8"))
        if "dol_sha1" not in meta:
            continue
        if meta.get("exit_code") != 0 or "error" in meta:
            raise ValueError(f"{path}: incomplete run")
        stats = summarize(path.parent / "frames.csv", start, duration, max_gap_ms)
        if duration and stats["seconds"] < duration - max(0.1, duration * .01):
            raise ValueError(f"{path}: requested window unavailable")
        stats.update(audio_summary(path.parent / "audio.log"))
        stats.update(idle_summary(path.parent / "runtime.log"))
        key = meta["game"] + "-" + meta["dol_sha1"]
        runs.setdefault(key, []).append(stats)
    if not runs:
        raise ValueError(f"{folder}: no native benchmark reports")
    return runs


ERROR_COUNTERS = ("audio_low_queue", "audio_errors", "audio_empty_after_slow_mix", "idle_failures")


def aggregate(rows):
    keys = set.intersection(*(set(row) for row in rows)) - {"over_limit_by_retrace", "longest_intervals", "worst_violation_ms", "worst_violation_end_s"}
    return {key: (max if key in ERROR_COUNTERS or key == "over_limit" else statistics.median)(
        row[key] for row in rows) for key in sorted(keys)}


def evaluate(before, after, tolerance):
    results = {}
    for game in sorted(set(before) | set(after)):
        if game not in before or game not in after:
            results[game] = {"regressions": ["missing_candidate" if game in before else "missing_baseline"]}
            continue
        a, b = aggregate(before[game]), aggregate(after[game])
        item = compare(a, b, tolerance)
        if b.get("over_limit"):
            item["regressions"].append("over_limit")
        for key in ERROR_COUNTERS:
            if key in a and key not in b:
                item["regressions"].append(key + "_missing")
            elif (key in a or key == "idle_failures") and b.get(key, 0) > a.get(key, 0):
                item["regressions"].append(key)
        item.update(before=a, after=b, runs=[len(before[game]), len(after[game])])
        results[game] = item
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--start", type=float, default=0)
    parser.add_argument("--duration", type=float, required=True)
    parser.add_argument("--tolerance", type=float, default=5)
    parser.add_argument("--max-gap-ms", type=float, help="fail on any candidate interval above this limit")
    args = parser.parse_args()
    try:
        result = evaluate(collect(args.baseline, args.start, args.duration, args.max_gap_ms),
                          collect(args.candidate, args.start, args.duration, args.max_gap_ms), args.tolerance)
        print(json.dumps(result, indent=2))
        raise SystemExit(int(any(item["regressions"] for item in result.values())))
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.error(str(error))
