"""compare_wide.py FIT.png WIDE.png [OUT.png]: the same screen of a game in 4:3 and in widescreen.
Each detailed tile of the 4:3 picture is looked for in the wide one, at its size and height, at any x.
Tiles found: which side they follow (left, centre, right, other). Tiles not found: enlarged, stretched, moved up or
down, covered or cut: a defect unless the picture moved between the two captures. Exit 1 over 30% not found (19% on a right MKDD screen, its header band enlarged on purpose; 57-58% on two wrong ones)."""
import sys
import numpy as np
from PIL import Image, ImageDraw
import cv2

def compare(fit, wide, out=None, tile=48, dy=5):
    w = cv2.imread(wide); W, H = w.shape[1], w.shape[0]
    n = round(H * 4 / 3)  # the 4:3 picture as the wide one shows it
    f = cv2.resize(cv2.imread(fit), (n, H), interpolation=cv2.INTER_AREA)
    room = W - n
    count = {"left": 0, "centre": 0, "right": 0, "other": 0, "lost": 0}
    marks = []
    for y in range(dy, H - tile - dy, tile):
        for x in range(0, n - tile, tile):
            t = f[y:y + tile, x:x + tile]
            if t.std(axis=(0, 1)).max() < 45: continue  # flat, or a dim backdrop (enlarged on purpose): tells nothing
            band = w[y - dy:y + tile + dy, max(0, x - 8):min(W, x + room + tile + 8)]
            r = cv2.matchTemplate(band, t, cv2.TM_CCOEFF_NORMED)
            best = float(r.max())
            # the centre first: repeated patterns match anywhere
            kind = "lost"
            if best > 0.72:
                kind = "other"
                x0 = max(0, x - 8)
                for name, at in (("centre", room // 2), ("left", 0), ("right", room)):
                    a = x + at - x0
                    if r[:, max(0, a - 6):a + 7].max() > best - 0.08: kind = name; break
            count[kind] += 1
            marks.append((x, y, kind))
    if out:
        im = Image.fromarray(f[:, :, ::-1]); d = ImageDraw.Draw(im)
        col = {"left": "cyan", "centre": "lime", "right": "yellow", "other": "orange", "lost": "red"}
        for x, y, k in marks: d.rectangle([x + 2, y + 2, x + tile - 3, y + tile - 3], outline=col[k], width=3)
        im.save(out)
    return count

if __name__ == "__main__":
    c = compare(*sys.argv[1:4]); total = max(1, sum(c.values()))
    print(" ".join(f"{k} {v}" for k, v in c.items()), f"-> {100 * c['lost'] / total:.0f}% not found")
    sys.exit(c["lost"] > 0.30 * total)
