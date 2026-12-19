"""Average and 1% low per zone from a zone pass (run_zones.ps1): each run directory's frames.csv (DOLN_FRAME_TIMES)
cut at the sweep's zone lines in stderr.txt, the "perf:" lines counting the images in between. The first seconds of
each zone (loading) are left out. Slowest zones first.
usage: python zone_perf.py <zones dir> [--skip 3] [--csv out.csv]"""
import argparse
import csv
import math
import re
import statistics
import sys
from pathlib import Path

MARK = re.compile(r"warp overlay \S+ -> (\S+)|zelda sweep \d+ (\S+ point \S+ room \S+)|melee warp: mode \d+ state \d+ stage (\d+)")
PERF = re.compile(r"^perf: (\d+) img/s")
END = re.compile(r"sweep return")  # the way back to the menu and the next zone's loading are not the zone


def segments(run):
    """(zone, first row, end row) from the stderr lines; a run without zone lines is one zone, its directory"""
    count, cuts = 0, []
    for line in (run / "stderr.txt").read_text(errors="replace").splitlines():
        if m := PERF.match(line):
            count += int(m.group(1))
        elif m := MARK.search(line):
            cuts.append((next(g for g in m.groups() if g), count))
        elif END.search(line):
            cuts.append((None, count))
    if not cuts:
        cuts = [(run.name, 0)]
    return [(z, a, cuts[i + 1][1] if i + 1 < len(cuts) else None) for i, (z, a) in enumerate(cuts) if z]


def stats(ticks, freq, skip):
    t0 = ticks[0]
    ticks = [t for t in ticks if t - t0 >= skip * freq]
    gaps = sorted(1000 * (b - a) / freq for a, b in zip(ticks, ticks[1:]))
    if len(gaps) < 30:
        return None
    low = lambda f: 1000 / statistics.mean(gaps[-math.ceil(len(gaps) * f):])
    return {"fps": len(gaps) * 1000 / sum(gaps), "low1": low(.01), "low01": low(.001), "max_ms": gaps[-1]}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("zones", type=Path)
    p.add_argument("--skip", type=float, default=3)
    p.add_argument("--csv", type=Path)
    a = p.parse_args()
    rows = []
    for frames in sorted(a.zones.rglob("frames.csv")):
        run = frames.parent
        if not (run / "stderr.txt").exists():
            continue
        with frames.open(newline="") as f:
            data = [(int(r["qpc_ticks"]), int(r["frequency"])) for r in csv.DictReader(f)]
        if not data:
            continue
        game = run.relative_to(a.zones).parts[0]
        for zone, first, end in segments(run):
            part = data[first:end]
            if s := part and stats([t for t, _ in part], part[0][1], a.skip):
                rows.append({"game": game, "zone": zone, "run": str(run.relative_to(a.zones)), **s})
    rows.sort(key=lambda r: r["low1"])
    for r in rows:
        print(f'{r["game"]:8} {r["zone"]:28} {r["fps"]:6.1f} i/s  1% low {r["low1"]:6.1f}  0.1% low {r["low01"]:6.1f}  '
              f'max {r["max_ms"]:6.1f} ms')
    if a.csv:
        with a.csv.open("w", newline="") as f:
            w = csv.DictWriter(f, rows[0].keys() if rows else ["game"])
            w.writeheader()
            w.writerows(rows)
    return 0 if rows else 1


if __name__ == "__main__":
    sys.exit(main())
