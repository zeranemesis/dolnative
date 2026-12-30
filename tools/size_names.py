"""Names a game's library functions without any other game at hand, from the lists shipped in tools/names.

Those lists hold no code, only addresses, sizes and names, but the linker keeps the functions of a library's object file
together and in order: the sizes of a run of them, one after the other, are as good as a signature. A run is believed when
finding it by chance is out of the question (the rarer its sizes, the more each tells); once one is known, what follows it at
the same distance and size is too, and what lies between two known ones in the same order (a game keeps only the functions it
uses). A name must win over the others the lists propose, and what the code itself says
(os_names.py) comes after.

python size_names.py [--dol main.dol] symbols.txt out_symbols.txt [--without KEY]...
"""
import argparse
import bisect
import glob
import lzma
import math
import os
import re
import sys
import tarfile
import tempfile

import port_symbols
import shift_names

SURE = 18  # bits beyond what the number of places to look at explains by itself
REACH = 0x3000  # how far from a run the same distance still means the same object files
LINE = re.compile(r"^(\S+) = \.[\w.]+:0x([0-9A-Fa-f]+); // type:function size:0x([0-9A-Fa-f]+)", re.M)
FOREIGN = re.compile(r"^(?:fn|func|zz|sub|lbl|FUN)_|^__sinit|^@|^main$|^gap_")


def read_list(text):
    return sorted((int(a, 16), int(s, 16), n) for n, a, s in LINE.findall(text))


def runs(tgt, ref, bits):
    """maximal runs of functions of equal sizes on both sides: (information, index in tgt, index in ref, length)"""
    seeds = {}
    for i in range(len(tgt) - 2):
        seeds.setdefault((tgt[i][1], tgt[i + 1][1], tgt[i + 2][1]), []).append(i)
    done = {}  # diagonal: where its last run ends
    for j in range(len(ref) - 2):
        for i in seeds.get((ref[j][1], ref[j + 1][1], ref[j + 2][1]), ()):
            if done.get(i - j, -1) >= j:
                continue
            n = 3
            while i + n < len(tgt) and j + n < len(ref) and tgt[i + n][1] == ref[j + n][1]:
                n += 1
            done[i - j] = j + n - 1
            yield sum(bits[tgt[k][1], k > i and tgt[k][1] == tgt[k - 1][1]] for k in range(i, i + n)), i, j, n


def match(tgt, ref, bits):
    """{index in tgt: (weight, name)} for one list"""
    places = math.log2(len(tgt)) + math.log2(len(ref))
    at = {a: k for k, (a, _, _) in enumerate(tgt)}
    ref_at = [a for a, _, _ in ref]
    out, seen = {}, set()

    def follow(i, j, n, weight):
        """what lies around the run at the same distance"""
        d = tgt[i][0] - ref[j][0]
        lo = bisect.bisect_left(ref_at, ref[j][0] - REACH)
        hi = bisect.bisect_right(ref_at, ref[j + n - 1][0] + REACH)
        for r in range(lo, hi):
            t = at.get(ref[r][0] + d)
            if t is not None and (tgt[t][1] == ref[r][1] or i <= t < i + n) and out.get(t, (0,))[0] < weight:
                out[t] = (weight, r)

    found = sorted(runs(tgt, ref, bits), reverse=True)
    good = [f for f in found if f[0] >= places + SURE]
    for w, i, j, n in good:
        for k in range(n):
            if out.get(i + k, (0,))[0] < w:
                out[i + k] = (w, j + k)
        follow(i, j, n, w)
    # shorter runs beside a sure one, in the same order: a few dozen places only, so fewer bits are enough
    anchors = sorted((i, j) for _, i, j, n in good for i, j in ((i, j), (i + n - 1, j + n - 1)))
    for w, i, j, n in found:
        if w >= places + SURE or w < 14 + SURE:
            continue
        k = bisect.bisect_left(anchors, (i, 0))
        near = [a for a in anchors[max(0, k - 2):k + 2] if abs(a[0] - i) < 60 and abs(a[1] - j) < 60 and (a[0] - i) * (a[1] - j) > 0]
        if near:
            for k in range(n):
                if out.get(i + k, (0,))[0] < w:
                    out[i + k] = (w, j + k)
    return {t: (w, ref[r][2]) for t, (w, r) in out.items()}


def name(tgt, refs, editions=None):
    """{index in tgt: name}: the lists vote, each by how sure its run is. refs: (game, its list). editions: receives
    (functions in common, index in refs) of the lists that are another edition of this game"""
    count, twice, games = {}, {}, {}
    for (_, before, _), (_, s, _) in zip([(0, 0, "")] + tgt, tgt):
        count[s] = count.get(s, 0) + 1
        twice[s] = twice.get(s, 0) + (s == before)
    # what a size tells; the same one again tells little where the game has rows of them (empty functions)
    bits = {(s, False): min(10.0, math.log2(len(tgt) / c)) for s, c in count.items()}
    bits.update({(s, True): min(bits[s, False], math.log2((c + 1) / (twice[s] + 1))) for s, c in count.items()})
    refs = list(refs)
    for game, ref in refs:
        for _, _, n in ref:
            games.setdefault(n, set()).add(game)
    votes = {}
    for k, (_, ref) in enumerate(refs):
        found = match(tgt, ref, bits)
        same = len(found) > 0.4 * max(len(tgt), len(ref))
        if same and editions is not None:
            editions.append((len(found), k))
        for t, (w, n) in found.items():
            if not FOREIGN.search(n) and (same or len(games[n]) > 1):  # else it is a game's own function, not a library's
                seen = votes.setdefault(t, {})
                seen[n] = seen.get(n, 0) + min(w, 400) ** 2  # the closest version of the library decides
    best = {}
    for t, seen in votes.items():
        n = max(seen, key=lambda n: (seen[n], n))
        if seen[n] * 3 > 2 * sum(seen.values()):
            if n not in best or best[n][0] < seen[n]:  # a name is given once: where it is the surest
                best[n] = (seen[n], t)
    return {t: n for n, (_, t) in best.items()}


def between(tgt, named, refs, passes=3):
    """The same, for the functions left between two named ones: when every one of them finds its size, in order, between the
    same two in a list (whose game links functions this one leaves out), those with a single possible place there get its
    name. named: {index in tgt: name}, filled."""
    lists = [(game, ref, {n: j for j, (_, _, n) in enumerate(ref)}) for game, ref in refs]
    games, taken = {}, set(named.values())
    for game, ref in refs:
        for _, _, n in ref:
            games.setdefault(n, set()).add(game)
    for _ in range(passes):
        votes = {}
        for game, ref, place in lists:
            known = [(t, place[n]) for t, n in sorted(named.items()) if n in place]
            for (t, j), (t2, j2) in zip(known, known[1:]):
                want = [tgt[k][1] for k in range(t + 1, t2)]
                if not 0 < len(want) <= 40 or not len(want) <= j2 - j - 1 <= 120:
                    continue
                first, k = [], j + 1  # each as early as possible, then each as late as possible
                for size in want:
                    while k < j2 and ref[k][1] != size:
                        k += 1
                    if k == j2:
                        break
                    first.append(k)
                    k += 1
                if len(first) < len(want):
                    continue
                k = j2 - 1
                for n, size in reversed(list(enumerate(want))):
                    while ref[k][1] != size:
                        k -= 1
                    if k == first[n]:
                        votes.setdefault(t + 1 + n, {}).setdefault(ref[k][2], set()).add(game)
                    k -= 1
        new = {}
        for t, seen in votes.items():
            n = max(seen, key=lambda n: (len(seen[n]), n))
            if t not in named and n not in taken and not FOREIGN.search(n) and len(games[n]) > 1 \
                    and len(seen[n]) * 4 >= 3 * sum(map(len, seen.values())):
                new.setdefault(n, []).append(t)
        new = {places[0]: n for n, places in new.items() if len(places) == 1}
        if not new:
            break
        named.update(new)
        taken |= set(new.values())
    return named


def shipped(folder, without=()):
    """(game, text of its list) of each list shipped"""
    for path in sorted(glob.glob(os.path.join(folder, "*.txt.xz"))):
        if not any(k in path for k in without):
            with lzma.open(path, "rt", encoding="utf-8") as f:
                yield os.path.basename(path)[:3], f.read()
    for path in sorted(glob.glob(os.path.join(folder, "*.config.tar.xz"))):
        if not any(k in path for k in without):
            with tarfile.open(path) as tar:
                config = tar.extractfile(tar.getnames()[0]).read().decode("utf-8")
                yield os.path.basename(path)[:3], tar.extractfile(re.search(r"^symbols: (\S+)", config, re.M)[1]).read().decode("utf-8")


def _selftest():
    import random
    r = random.Random(1)
    ref, a = [], 0x80003000
    for k in range(400):
        s = 4 * r.randrange(2, 200)
        ref.append((a, s, f"OSf{k}" if k < 200 else f"fn_{a:08X}"))
        a += s
    # another game: its own functions, the library after them, one of whose functions grew
    tgt, a = [], 0x80003000
    for k in range(300):
        s = 4 * r.randrange(2, 200)
        tgt.append((a, s, f"fn_{a:08X}"))
        a += s
    for k in range(200):
        s = ref[k][1] + (8 if k == 100 else 0)
        tgt.append((a, s, f"fn_{a:08X}"))
        a += s
    got = name(tgt, [("AAA", ref), ("BBB", ref)])
    assert got == {300 + k: f"OSf{k}" for k in range(200) if k != 100}, len(got)
    assert not name(tgt, [("AAA", ref)])  # in one game only: perhaps not a library's
    # a game that leaves two functions of three out: named between the few that others tell
    few = [f for k, f in enumerate(tgt) if k < 300 or k % 3 == 0]
    got = between(few, {300 + k: f"OSf{3 * k}" for k in range(0, 67, 6)}, [("AAA", ref), ("BBB", ref)])
    assert len(got) > 55 and all(n == f"OSf{3 * (t - 300)}" for t, n in got.items()), got
    row = [(0x80003000 + 8 * k, 8, f"empty{k}") for k in range(100)]  # a row of empty functions proves nothing
    assert not name(tgt[:300] + [(0x80100000 + 8 * k, 8, f"fn_{k}") for k in range(100)], [("AAA", row), ("BBB", row)])


if __name__ == "__main__":
    if sys.argv[1:] == ["--selftest"]:
        _selftest()
        sys.exit(print("ok"))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("symbols")
    ap.add_argument("out")
    ap.add_argument("--dol", help="the game's program: with it, the list of another edition of the game is moved onto it")
    ap.add_argument("--lists", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "names"))
    ap.add_argument("--without", action="append", default=[], metavar="KEY", help="leave these lists out (to test on their game)")
    args = ap.parse_args()
    lines = open(args.symbols, encoding="utf-8").read().splitlines()
    funcs = sorted((a, s, n, i) for i, n, a, s in port_symbols.functions(lines))
    lists, editions = list(shipped(args.lists, args.without)), []
    taken, named = {f[2] for f in funcs}, 0
    tgt, refs = [f[:3] for f in funcs], [(game, read_list(text)) for game, text in lists]
    found = {t: f[2] for t, f in enumerate(funcs) if not port_symbols.UNNAMED.match(f[2])}
    found.update((t, n) for t, n in name(tgt, refs, editions).items() if t not in found and n not in taken)
    for t, n in between(tgt, found, refs).items():
        if port_symbols.UNNAMED.match(funcs[t][2]) and n not in taken:
            lines[funcs[t][3]] = lines[funcs[t][3]].replace(funcs[t][2], n, 1)
            named += 1
    open(args.out, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"{named} functions named by the sizes of their neighbours")
    if editions and args.dol:  # the same game for another country: its whole list, variables included, moved here
        with tempfile.TemporaryDirectory() as folder:
            ref = os.path.join(folder, "symbols.txt")
            open(ref, "w", encoding="utf-8").write(lists[max(editions)[1]][1])
            print(f"another edition of {lists[max(editions)[1]][0]}:", end=" ")
            shift_names.move(args.dol, args.out, ref, args.out)
