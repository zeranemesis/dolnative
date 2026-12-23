"""Every zone of a game (runtime/zones.c), each seen in 4:3 and in widescreen with the adaptive HUD.

python tour.py <dolnative.exe> <disc.iso> <list.zones> <out folder> [--secs 14] [--from N] [--to N] [--card FILE.raw]
               [--env NAME=VALUE] [--cardname MemoryCardA.EUR.raw] [--real]

The games' waits are skipped (DOLN_SKIP_IDLE: same logic, several times faster), their windows out of the screen and silent.
--real: at the console's speed, for the sound of games on MusyX and to measure how fast the PC really is.

The game is started again after a zone that crashes, hangs or stays black. In <out>: <n>_<name>_fit.png and _wide.png,
zones.csv (verdict, images/s, retraces/s, longest gap, sound, what the widescreen picture lost), sheet-<k>.png (4:3 and wide
side by side, 8 zones a page), run<k>/stderr.txt. Exit code: the number of zones not ok.
A zone is "ok" when it loaded, shows a picture that is not black in both shapes and is not the previous zone's (PAS CHANGE:
the teleport did nothing; not asked of a list that checks the level in memory), and the game still runs at its end. The sheets must still be looked at."""
import argparse
import csv
import os
import re
import shutil
import subprocess
import sys
import time

import numpy as np
from PIL import Image, ImageDraw

BAD = re.compile(r"not a function|abort in|host exception|fatal|OSPanic|heap corruption|gave up on")


def names(path):
    return [line.split(None, 1)[1].strip() for line in open(path, encoding="utf-8") if re.match(r"\s*zone\s+\S", line)]


def shot(folder, picture, seconds=12, size=None):
    """Asks the game for its own picture; the raw .ppm becomes a .png (size: made smaller)."""
    ppm = os.path.join(folder, "shot.ppm")
    if os.path.exists(ppm):
        os.remove(ppm)
    with open(os.path.join(folder, "shot.tmp"), "w") as f:
        f.write(ppm)
    os.replace(os.path.join(folder, "shot.tmp"), os.path.join(folder, "shot.req"))
    end = time.time() + seconds
    while time.time() < end:
        if os.path.exists(ppm):
            try:  # an error: still being written
                im = Image.open(ppm).convert("RGB")
                im.load()
                im = im.resize(size, Image.BOX) if size else im
                im.save(picture, compress_level=1)
                return float(np.asarray(im).mean())
            except (OSError, ValueError):
                pass
        time.sleep(0.02)
    return None


def shape(folder, wide, pause=time.sleep):
    with open(os.path.join(folder, "aspect.tmp"), "w") as f:
        f.write("1" if wide else "0")
    req = os.path.join(folder, "aspect.req")
    os.replace(os.path.join(folder, "aspect.tmp"), req)
    end = time.time() + 10  # the game reads it at its next image: late while it loads
    while os.path.exists(req) and time.time() < end:
        time.sleep(0.05)
    pause(0.5)


class Frames:
    """frames.csv as it grows: presentation times and retraces since the last call."""

    def __init__(self, path):
        self.path, self.pos, self.rows = path, 0, []

    def read(self):
        try:
            with open(self.path, "rb") as f:
                f.seek(self.pos)
                data = f.read()
        except OSError:
            return
        cut = data.rfind(b"\n") + 1
        self.pos += cut
        for line in data[:cut].decode("ascii", "replace").splitlines():
            p = line.split(",")
            if p[0].isdigit():
                self.rows.append((int(p[0]) / int(p[1]), int(p[2])))

    def speed(self, a, b):
        r = [x for x in self.rows if a <= x[0] <= b]
        if len(r) < 5:
            return 0, 0, 0
        t = r[-1][0] - r[0][0]
        return (len(r) - 1) / t, (r[-1][1] - r[0][1]) / t, max(y[0] - x[0] for x, y in zip(r, r[1:])) * 1000

    def now(self):
        self.read()
        return self.rows[-1][0] if self.rows else 0


def sound(path, a, b):
    """share of the time with something to hear in dump[a:b] (16-bit stereo)"""
    try:
        with open(path, "rb") as f:
            f.seek(a & ~3)
            d = np.frombuffer(f.read(max(0, (b - a) & ~3)), "<i2").astype(np.float32)
    except OSError:
        return None
    if len(d) < 3200:
        return None
    d = d[:len(d) // 1600 * 1600].reshape(-1, 1600)
    return round(100 * float((np.sqrt((d ** 2).mean(axis=1)) > 20).mean()))


def small(picture):
    return picture if isinstance(picture, np.ndarray) else np.asarray(Image.open(picture).convert("L").resize((40, 30), Image.BOX), dtype=np.float32)


def flaws(fit, wide, burst=()):
    """What a program can see is wrong, for the eye to look at first: words, or nothing."""
    out = []
    f, w = (np.asarray(Image.open(p).convert("RGB").resize((320, 180) if p == wide else (240, 180), Image.BOX), dtype=np.float32)
            for p in (fit, wide))
    pure = np.asarray(Image.open(wide).convert("RGB"), dtype=np.int16)
    if ((pure[..., 1] > 240) & (pure[..., 0] < 16) & (pure[..., 2] < 16)).mean() > 0.0005:
        out.append("VERT")
    for name, a in (("4:3", f), ("large", w)):  # a level not there: one colour and a few figures over it
        if (np.abs(a - np.median(a, axis=(0, 1))).max(axis=2) < 4).mean() > 0.85:
            out.append(f"IMAGE VIDE {name}")
    inner = f[:, :24].mean(), f[:, -24:].mean()
    for name, side, edge in (("gauche", w[:, :24], inner[0]), ("droite", w[:, -24:], inner[1])):
        if side.mean() < 3 and edge > 12:
            out.append(f"COTE NOIR {name}")
        elif edge > 12 and "IMAGE VIDE large" not in out and (np.abs(side - np.median(side, axis=(0, 1))).max(axis=2) < 4).mean() > 0.7:
            out.append(f"COTE VIDE {name}")
        elif edge > 12 and np.abs(np.diff(side, axis=1)).mean() < 0.4 and np.abs(np.diff(side, axis=0)).mean() > 1:
            out.append(f"COTE PROLONGE {name}")
    step = (np.abs(np.diff(w, axis=1)).max(axis=2) > 12).mean(axis=0)  # share of the rows that change colour between two columns
    for name, c in (("gauche", 39), ("droite", 279)):  # where the 4:3 picture ends
        if not any(name in x for x in out) and step[c - 2:c + 3].max() > max(0.6, 2 * np.median(step[c - 12:c + 13])):
            out.append(f"COUTURE {name}")
    light = [float(np.asarray(Image.open(p).convert("L").resize((40, 30), Image.BOX), dtype=np.float32).mean()) for p in burst]
    if len(light) > 2 and any(max(light) - v > 25 and abs(light[i - 1] - light[i + 1]) < 8 and light[i - 1] - v > 25
                              for i, v in enumerate(light[1:-1], 1)):
        out.append("CLIGNOTE")
    return ", ".join(out)


def same_place(a, b):
    """The same scene twice: the teleport did nothing (a menu still shown). Two levels never match this closely; an
    animated character or a cloud does not change it."""
    x, y = small(a).ravel(), small(b).ravel()
    if x.std() < 1 or y.std() < 1:
        return False
    return float(np.corrcoef(x, y)[0, 1]) > 0.93 and float(np.abs(x - y).mean()) < 12


def sheets(out, rows):
    w, h = 400, 225
    for k in range(0, len(rows), 8):
        page = Image.new("RGB", (2 * (w + 300) + 8, 4 * (h + 14)), (30, 30, 30))
        d = ImageDraw.Draw(page)
        for j, r in enumerate(rows[k:k + 8]):
            x, y = (j % 2) * (w + 308), (j // 2) * (h + 14)
            d.text((x + 3, y + 1), f"{r['n']} {r['name']}  {r['verdict']}  {r['img_s']} img/s  son {r['sound']}%",
                   fill=(120, 255, 120) if r["verdict"] == "ok" else (255, 90, 90))
            for suffix, dx, dw in (("fit", 0, 300), ("wide", 300, w)):
                p = os.path.join(out, f"{r['file']}_{suffix}.png")
                if os.path.exists(p):
                    page.paste(Image.open(p).convert("RGB").resize((dw, h)), (x + dx, y + 14))
        page.save(os.path.join(out, f"sheet-{k // 8 + 1:02d}.png"))


def main():
    ap = argparse.ArgumentParser()
    for a in ("exe", "iso", "list", "out"):
        ap.add_argument(a)
    ap.add_argument("--secs", type=int, default=14)
    ap.add_argument("--from", dest="first", type=int, default=0)
    ap.add_argument("--to", type=int)
    ap.add_argument("--card")
    ap.add_argument("--cardname", default="MemoryCardA.EUR.raw")
    ap.add_argument("--env", action="append", default=[])
    ap.add_argument("--real", action="store_true", help="the console's speed")
    ap.add_argument("--boot", type=int, default=240, help="seconds allowed before the first zone, and for one zone to load")
    a = ap.parse_args()
    a.out = os.path.abspath(a.out)
    os.makedirs(a.out, exist_ok=True)
    zones = names(a.list)
    # zones whose statements wait for the level itself: two episodes of one place may look the same
    proved = [bool(re.search(r"^\s*(until|mash|party)", z, re.M))
              for z in re.split(r"^\s*zone\s", open(a.list, encoding="utf-8").read(), flags=re.M)[1:]]
    last = min(len(zones), a.to + 1 if a.to is not None else len(zones))
    try:
        from compare_wide import compare
    except ImportError:
        compare = None
    rows, n, run = [], a.first, 0
    with open(a.exe, "rb") as f:  # built before this mode: as it was
        fast = b"DOLN_ZONES_NEXT" in f.read() and not a.real
    while n < last and run < 200:
        run += 1
        o = os.path.join(a.out, f"run{run}")
        shutil.rmtree(o, ignore_errors=True)
        os.makedirs(o)
        if a.card:
            shutil.copy(a.card, os.path.join(o, a.cardname))
        env = {k: v for k, v in os.environ.items() if not k.startswith(("DOLN_", "AURORA_"))}
        dump = os.path.join(o, "son.raw")
        env.update(DOLN_USER_DIR=o, DOLN_PERF="1", DOLN_FRAME_TIMES=os.path.join(o, "frames.csv"), DOLN_ASPECT="wide-hud",
                   DOLN_ASPECT_REQ=os.path.join(o, "aspect.req"), AURORA_SHOT_REQ=os.path.join(o, "shot.req"),
                   DOLN_WINDOW="1600x900", DOLN_ZONES=os.path.abspath(a.list), DOLN_ZONES_FROM=str(n),
                   DOLN_ZONES_SECS=str(a.secs), DOLN_AUDIO_DUMP=dump, DOLN_RA="0",
                   SDL_AUDIO_DRIVER="dummy", SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0")  # silent, never takes the keyboard
        if fast:
            env.update(DOLN_SKIP_IDLE="1", DOLN_AWAY="1", DOLN_ZONES_NEXT=os.path.join(o, "next"), DOLN_ZONES_SECS="600")
        env.update(re.findall(r"^#env (\w+)=(\S+)", open(a.list, encoding="utf-8").read(), re.M))  # what the list needs
        env.update(e.split("=", 1) for e in a.env)
        log = os.path.join(o, "stderr.txt")
        with open(log, "wb") as err, open(os.path.join(o, "stdout.txt"), "wb") as std:
            p = subprocess.Popen([os.path.abspath(a.exe), os.path.abspath(a.iso)], cwd=os.path.dirname(os.path.abspath(a.exe)),
                                 env=env, stdout=std, stderr=err)
        frames, restart = Frames(os.path.join(o, "frames.csv")), False

        def pause(secs):
            """That long on the game's own clock (one that shows nothing any more: on ours)."""
            end, until = time.time() + 2 * secs, frames.now() + secs
            while p.poll() is None and time.time() < end and (not fast and time.time() < end - secs or fast and frames.now() < until):
                time.sleep(0.02)
        while n < last and not restart:
            verdict, limit, ready = "", time.time() + a.boot, False
            while time.time() < limit and p.poll() is None:  # its statements, its load
                if re.search(rf"^zone {n} ready", open(log, encoding="utf-8", errors="replace").read(), re.M):
                    ready = True
                    break
                time.sleep(0.25)
            t0, s0 = frames.now(), os.path.getsize(dump) if os.path.exists(dump) else 0
            file = f"{n:03d}_" + re.sub(r"[^\w-]+", "_", zones[n])[:40]
            fit, wide = os.path.join(a.out, file + "_fit.png"), os.path.join(a.out, file + "_wide.png")
            old = {p: small(p) for p in (fit, wide) if os.path.exists(p)}  # the last visit's
            bright = {}
            if ready:
                pause(max(1, a.secs * 0.45))
                for tries in range(2):  # a fade or a load the first time
                    if p.poll() is not None:
                        break
                    bright["wide"] = shot(o, wide)
                    shape(o, False, pause)
                    bright["fit"] = shot(o, fit)
                    shape(o, True, pause)
                    if min(v or 0 for v in bright.values()) >= 2:
                        break
                    pause(a.secs * 0.2)
                burst = []
                for k in range(5 if fast else 0):  # a flicker shows between two pictures
                    burst.append(os.path.join(o, f"burst{k}.png"))
                    if shot(o, burst[-1], size=(160, 90)) is None:
                        burst.pop()
                        break
                pause(a.secs * 0.15)
            if fast and ready:  # the next zone now: it loads while these pictures are looked at
                open(os.path.join(o, "next"), "wb").close()
            t1, s1 = frames.now(), os.path.getsize(dump) if os.path.exists(dump) else 0
            text = open(log, encoding="utf-8", errors="replace").read()
            begun = [m.start() for m in re.finditer(rf"^zone {n} (?!ready)", text, re.M)]  # its statements included
            part = text[begun[-1]:] if begun else text[-4000:]
            why = next((line.strip()[:150] for line in part.splitlines() if BAD.search(line)), "")
            if p.poll() is not None:
                verdict, restart = "PLANTAGE", True
            elif not ready:
                verdict, restart = "JAMAIS CHARGEE", True
            elif not bright or None in bright.values():
                verdict, restart = "FIGE", True
            elif min(bright.values()) < 2:
                verdict, restart = "NOIR", True
            elif "zones: gave up on" in part:
                verdict = "ATTENTE NON REMPLIE"
            elif not proved[n] and rows and rows[-1]["fit"] and same_place(rows[-1]["fit"], fit):
                verdict = "PAS CHANGE"
            else:
                verdict = "ok"
            img, vi, gap = frames.speed(t0, t1)
            flaw = flaws(fit, wide, burst) if ready and all(map(os.path.exists, (fit, wide))) else ""
            if [p for p in old if os.path.exists(p) and not same_place(old[p], p)]:
                flaw = ", ".join(filter(None, (flaw, "DIFFERENT DE LA DERNIERE VISITE")))
            lost = ""
            if compare and os.path.exists(fit) and os.path.exists(wide) and verdict not in ("PLANTAGE", "JAMAIS CHARGEE"):
                try:
                    c = compare(fit, wide)
                    lost = round(100 * c["lost"] / max(1, sum(c.values())))
                except Exception:  # a picture cut short
                    lost = ""
            rows.append({"n": n, "name": zones[n], "verdict": verdict, "img_s": round(img, 1), "retrace_s": round(vi, 1),
                         "gap_ms": round(gap), "sound": sound(dump, s0, s1), "wide_lost": lost, "flaws": flaw, "why": why, "file": file, "run": run,
                         "fit": fit if os.path.exists(fit) else ""})
            print(f"{n:3d} {zones[n][:34]:34} {verdict:20} {img:5.1f} img/s  son {rows[-1]['sound']}  large -{lost}%  {flaw}  {why}", flush=True)
            n += 1
        if p.poll() is None:
            p.kill()
            p.wait()
        if os.path.exists(dump):
            os.remove(dump)
        done = os.path.join(a.out, "zones.csv")
        with open(done, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, rows[0].keys())
            w.writeheader()
            w.writerows(rows)
    sheets(a.out, rows)
    bad = [r for r in rows if r["verdict"] != "ok"]
    print(f"{len(rows) - len(bad)} zones ok sur {len(rows)}")
    sys.exit(min(len(bad), 250))


if __name__ == "__main__":
    main()
