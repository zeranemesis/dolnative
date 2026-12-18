"""Audit a native run. Frame pairs must depict the same instant at the same resolution."""
import argparse
import csv
from array import array
import json
from pathlib import Path
import re
import sys

from benchmark import summarize, audio_summary


def pcm(path):
    """Streaming signed 16-bit stereo capture, with exact digital silence counted in sample frames."""
    peak = frames = longest = run = 0
    with path.open("rb") as stream:
        while block := stream.read(65536):
            if len(block) % 4:
                raise ValueError(f"incomplete stereo sample in {path}")
            samples = array("h", block)
            if sys.byteorder == "big":
                samples.byteswap()
            peak = max(peak, max(samples), -min(samples))
            frames += len(block) // 4
            if run == 0 and b"\0\0\0\0" not in block:
                continue
            for i in range(0, len(samples), 2):
                run = 0 if samples[i] or samples[i + 1] else run + 1
                if run > longest:
                    longest = run
    return dict(sample_frames=frames, peak=peak, longest_silence_frames=longest,
                signal="empty" if not frames else "present" if peak else "silent")


def compare_frame(native, reference):
    from PIL import Image, ImageChops, ImageStat
    with Image.open(native) as left, Image.open(reference) as right:
        if left.size != right.size:
            raise ValueError("match frame sizes before comparing")
        diff = ImageChops.difference(left.convert("RGB"), right.convert("RGB"))
        r, g, b = diff.split()
        hist = ImageChops.lighter(r, ImageChops.lighter(g, b)).histogram()
        return dict(size=list(left.size), changed_pixels=sum(hist[1:]),
                    mean_abs_rgb=ImageStat.Stat(diff).mean, bounds=diff.getbbox())


def disc_queries(lines):
    # Games often probe multiple directories. A later successful open of
    # the same filename is a possible fallback, not proof of file identity.
    opened = set()
    failed = []
    alternatives = []
    for line in reversed(lines):
        match = re.fullmatch(r"dvd: (?:open )?(.+) -> (-?\d+)", line)
        if not match:
            continue
        path, code = match.groups()
        if path.startswith("read "):
            continue
        name = path.rsplit("/", 1)[-1].casefold()
        if code == "-1" or (path.startswith("entry ") and code == "0"):
            (alternatives if name in opened else failed).append(line)
        elif line.startswith("dvd: open "):
            opened.add(name)
    return failed[::-1], alternatives[::-1]


def melee_window(root, start, duration, stage):
    """GALE01 rev 2. Require watch samples throughout every overlapping perf period."""
    if duration is None or duration <= 0 or stage < 0:
        raise ValueError("specify a positive duration and a stage")
    with (root / "frames.csv").open(encoding="ascii", newline="") as stream:
        first = lo = hi = None
        for row in csv.DictReader(stream):
            tick = int(row["qpc_ticks"])
            if first is None:
                first = tick
            elapsed = (tick - first) / int(row["frequency"])
            if elapsed <= start:
                lo = int(row["retrace"])
            if elapsed >= start + duration:
                hi = int(row["retrace"])
                break
    if lo is None or hi is None or hi <= lo:
        raise ValueError("incomplete Melee timing window")

    prev = total = periods = 0
    samples = []
    trophy_archive = False
    with (root / "runtime.log").open(encoding="utf-8", errors="replace") as log:
        for line in log:
            if stage == 83:
                # The debug fight has no solo trophy list. Require Classic's actual
                # bonus scene, a live trophy entry and the corresponding archive.
                if line.startswith("melee warp:"):
                    trophy_archive = False
                if re.match(r"^dvd: open entry \d+ \(Gr\w+\.\w+\) -> 1$", line):
                    trophy_archive = "(GrNFg.dat)" in line
            if line.startswith("watch:"):
                state = re.search(r"\[80479D30\]=([0-9A-Fa-f]{8})", line)
                if stage == 83:
                    trophy = re.search(r"\[8049EDAC\]=([0-9A-Fa-f]{8})", line)
                    samples.append(bool(trophy_archive and state and state[1][:4] == "0303"
                                        and state[1][-2:] == "29" and trophy and int(trophy[1], 16) != 0xFFFFFFFF))
                else:
                    arena = re.search(r"\[803FA260\]=([0-9A-Fa-f]{8})", line)
                    samples.append(bool(state and arena and state[1][:4] == "0606"
                                        and state[1][-2:] == "04" and int(arena[1], 16) == stage))
            match = re.match(r"perf: .*?retrace (\d+),", line)
            if not match:
                continue
            end = int(match[1])
            if end > lo:
                if not samples or not all(samples) or end <= prev or end - prev > 90:
                    raise ValueError(f"unverified Melee mode or stage {stage} at retraces {prev} to {end}")
                periods += 1
                total += len(samples)
                if end >= hi:
                    return dict(stage=stage, first_retrace=lo, last_retrace=hi, samples=total, periods=periods)
            prev = end
            samples.clear()
    raise ValueError("Melee log ends before the timing window")


def pipeline_window(frames, lines, start, duration):
    """Bound untimed pipeline messages by actual VI timestamps, even after clock rebasing."""
    with frames.open(encoding="ascii", newline="") as stream:
        first = next(csv.DictReader(stream))
    origin, hz = int(first["qpc_ticks"]), int(first["frequency"])
    stop = start + duration if duration is not None else float("inf")
    prior = None
    pending = []
    intervals = []
    inside = boundary = 0

    def close_interval(end):
        nonlocal inside, boundary
        if not pending or (end is not None and end <= start) or (prior is not None and prior >= stop):
            return
        certain = prior is not None and prior >= start and end is not None and end <= stop
        if certain:
            inside += len(pending)
        else:
            boundary += len(pending)
        intervals.append(dict(from_s=prior, to_s=end, within_window=certain, pipelines=pending.copy()))

    for line in lines:
        field = re.match(r"^field: \d+ \d+ (\d+) ", line)
        if field:
            current = (int(field[1]) - origin) / hz
            if prior is not None and current < prior:
                raise ValueError("non-monotonic VI trace")
            close_interval(current)
            pending.clear()
            prior = current
        elif "waiting for draw pipeline" in line and "timed out waiting" not in line:
            wait = re.search(r"waiting for draw pipeline ([0-9a-fA-F]+)\b", line)
            if wait:
                pending.append(wait[1])
    close_interval(None)
    return dict(inside=inside, uncertain=boundary, intervals=intervals)


def audit(root, start=0, duration=None, limit=None):
    text = (root / "runtime.log").read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()
    failures, alternatives = disc_queries(lines)
    result = dict(timing=summarize(root / "frames.csv", start, duration, limit),
                  audio=audio_summary(root / "audio.log"),
                  pcm={p.name: pcm(p) for p in (root / "ai.raw", root / "musyx.raw") if p.is_file()},
                  dvd_failures=failures if any(s.startswith("dvd:") for s in lines) else None,
                  dvd_possible_fallbacks=alternatives,
                  gx_uninitialized=[line for line in lines if "GX object" in line and "used before init" in line],
                  fx_rejections=[line for line in lines if "FX allocation failed" in line],
                  sound_entry_errors=[line for line in lines if "SE Entry Error" in line],
                  pipeline_waits_logged=text.count("waiting for draw pipeline") - text.count("timed out waiting for draw pipeline"),
                  pipeline_timeouts=text.count("timed out waiting for draw pipeline"),
                  slow_event_calls=[line for line in lines if line.startswith("events: retrace ")],
                  event_peak_second_ms=max((float(m) for m in re.findall(r"^perf: .*?events ([0-9.]+) ms", text, re.M)), default=None))
    if any(line.startswith("field: ") for line in lines):
        result["pipeline_window"] = pipeline_window(root / "frames.csv", lines, start, duration)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--start", type=float, default=0)
    parser.add_argument("--duration", type=float)
    parser.add_argument("--max-gap-ms", type=float)
    parser.add_argument("--pair", nargs=2, action="append", metavar=("NATIVE", "REFERENCE"))
    parser.add_argument("--melee-stage", type=int, help="verify GALE01 rev 2 debug fight or Classic trophy bonus (83)")
    args = parser.parse_args()
    try:
        report = audit(args.run, args.start, args.duration, args.max_gap_ms)
        if args.melee_stage is not None:
            report["melee"] = melee_window(args.run, args.start, args.duration, args.melee_stage)
        report["comparisons"] = [dict(native=l, reference=r, **compare_frame(l, r)) for l, r in args.pair or []]
        print(json.dumps(report, indent=2))
        if report["timing"].get("over_limit") or report["audio"].get("audio_errors") or report["dvd_failures"]:
            raise SystemExit(1)
    except (OSError, ValueError, ImportError, KeyError, ZeroDivisionError) as error:
        parser.error(str(error))
