"""tools/recomp.py: the C files are the same whatever the number of processes that write them, and one function more changes its own
file alone."""
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import recomp  # noqa: E402

BASE, SIZE, COUNT = 0x80003000, 12, 40  # functions of twelve instructions
WINDOW = 3 * 4 * SIZE  # three functions in each file, or two at the ends


def function(i):
    """Saves r31, calls the next function, gives r31 back. Every third reads its caller's r31 first; one cannot be translated."""
    call = 0x48000001 | 4 * SIZE - 4 * 6 & 0x3FFFFFC if i + 1 < COUNT else 0x60000000
    odd = 0x7FE4FB78 if i % 3 == 2 else 0x14000000 if i == 13 else 0x60000000  # mr r4,r31; no such opcode
    return [0x9421FFF0, 0x7C0802A6, 0x90010014, odd, 0x93E1000C, 0x7C7F1B78, call, 0x7FE3FB78, 0x83E1000C, 0x80010014, 0x38210010,
            0x4E800020]


def written(funcs, img):
    with tempfile.TemporaryDirectory() as out:
        files = recomp.translate(recomp.Recompiler(img, funcs, []), out, WINDOW, ((), ()))
        assert sorted(files) == sorted(os.listdir(out))
        return {name: open(os.path.join(out, name)).read() for name in files}


def main():
    words = [w for i in range(COUNT) for w in function(i)]
    texts = []
    how_many = recomp.processes
    for mode in ("", "check", "console"):
        os.environ["DOLN_SAVED_REGISTERS"] = mode
        for n in (1, 2, 3, 6):
            img = recomp.Image()
            img.add(BASE, struct.pack(f">{len(words)}I", *words))
            funcs = [recomp.Func(BASE + 4 * SIZE * i, 4 * SIZE, f"f{i}", f"g_f{i}") for i in range(COUNT)]
            recomp.processes = lambda files, n=n: n
            files = written(funcs, img)
            assert len(files) == len({f.addr // WINDOW for f in funcs})
            texts.append([files[x] for x in sorted(files)] + [(f.errors, f.native_reasons) for f in funcs])
            assert texts[-1] == texts[-n if n < 4 else -4], (mode, n)  # as with one process
    recomp.processes = how_many
    os.environ["DOLN_SAVED_REGISTERS"] = ""
    # a function that the list missed (nothing calls it: a callback), then a module put after the program
    img.add(BASE + 0x100000, struct.pack(f">{SIZE}I", *function(COUNT - 1)))
    every = [recomp.Func(BASE + 4 * SIZE * i, 4 * SIZE, f"f{i}", f"g_f{i}") for i in range(COUNT)]
    late = recomp.Func(BASE + 0x100000, 4 * SIZE, "late", "g_late")
    before, after = written(every[1:], img), written(every + [late], img)
    assert sorted(n for n in after if after[n] != before.get(n)) == sorted({recomp.file_of(every[0], WINDOW), recomp.file_of(late, WINDOW)})
    assert "r_31" in texts[0][0] and "r_31" not in texts[8][0] and "was_r31" in texts[4][0]
    assert texts[0][-COUNT + 13][0] and not texts[0][-1][0]
    assert 1 <= recomp.processes(100) <= 6 and recomp.processes(3) == 1
    print("translate: ok")


if __name__ == "__main__":
    main()
