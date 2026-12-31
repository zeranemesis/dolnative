"""Scripts that wait by copying their stack away and go on by returning into the copy put back (Call of Duty 2: Big Red One):
a small console program does so, written here as that game's compiler writes it, translated by tools/recomp.py whole.
Writes stack_copy/ in the folder given; tests/test_stack_copy.c runs it.

runner(task): setjmp, then calls script(task) 0x2000 bytes further down, or puts a waiting one's stack back and returns
with its registers. script(task): five times, waits and adds; its numbers are in registers and on its stack."""
import os
import struct
import subprocess
import sys

TOOLS = os.path.join(os.path.dirname(__file__), "..", "tools")
sys.path.insert(0, TOOLS)
import recomp  # noqa: E402

BASE, BUFFER, CURRENT, HANDLER = 0x80003000, 0x80100000, 0x80100200, 0x80100204


def d(op, t, a, v): return op << 26 | t << 21 | a << 16 | v & 0xFFFF
def x(t, a, b, xo): return 31 << 26 | t << 21 | a << 16 | b << 11 | xo << 1
def addi(t, a, v): return d(14, t, a, v)
def lis(t, v): return d(15, t, 0, v)
def lwz(t, v, a): return d(32, t, a, v)
def stw(t, v, a): return d(36, t, a, v)
def stwu(t, v, a): return d(37, t, a, v)
def lmw(t, v, a): return d(46, t, a, v)
def stmw(t, v, a): return d(47, t, a, v)
def cmpwi(a, v): return d(11, 0, a, v)
def mr(a, s): return x(s, a, s, 444)
def add(t, a, b): return x(t, a, b, 266)
def subf(t, a, b): return x(t, a, b, 40)


MFLR0, MTLR0, MFCR0, BLR = 0x7C0802A6, 0x7C0803A6, 0x7C000026, 0x4E800020


def leave(first):
    """GCC's epilogue: r{first} to r31, the link register and the stack back"""
    return [lwz(11, 0, 1), lwz(0, 4, 11), MTLR0, lmw(first, 4 * (first - 32), 11), mr(1, 11), BLR]


def enter(size, first):
    return [stwu(1, -size, 1), MFLR0, stmw(first, size - 4 * (32 - first), 1), stw(0, size + 4, 1)]


def copy(to, source, left, name):
    return [name + ":", lwz(0, 0, source), addi(left, left, -4), stw(0, 0, to), addi(source, source, 4), addi(to, to, 4),
            cmpwi(left, 0), "bgt " + name]


# task: state (0 new, 1 runs or waits, 2 to go on, 9 over), seed, result, the stack it started from, bytes copied, ..., copy
CODE = {
    "__setjmp": [0x7CA802A6, stw(5, 0, 3), stw(1, 8, 3), stmw(13, 20, 3), addi(3, 0, 0), BLR],
    "__longjmp": [lwz(5, 0, 3), 0x7CA803A6, lwz(1, 8, 3), lmw(13, 20, 3), addi(3, 0, 1), BLR],
    "runner": enter(24, 30) + [
        mr(31, 1), stw(3, 8, 31), lis(9, 0x8010), stw(3, CURRENT & 0xFFFF, 9), lis(3, 0x8010), "bl __setjmp",
        lwz(10, 8, 31), lwz(9, 0, 10), addi(11, 0, 1), cmpwi(9, 0), "bne waited",
        stw(11, 0, 10), mr(3, 10), addi(1, 1, -0x2000), mr(9, 1), stw(9, 12, 10), "bl script", addi(1, 1, 0x2000),
        lwz(10, 8, 31), addi(0, 0, 9), stw(0, 0, 10), "b end",
        "waited:", cmpwi(9, 2), "bne end", stw(11, 0, 10), lwz(9, 16, 10), lwz(30, 12, 10), subf(30, 9, 30), mr(8, 30),
        addi(7, 10, 0x40)] + copy(8, 7, 9, "again") + [
        mr(1, 30), lwz(14, 0xD8, 1), 0x7DCFF120, lwz(14, 0xDC, 1), 0x7DC803A6, lmw(14, 0, 1), addi(1, 1, 0xE0), BLR,
        "end:"] + leave(30),
    "script": [stwu(1, -48, 1), MFLR0, *(stw(r, 4 * r - 80, 1) for r in range(28, 32)), stw(0, 52, 1),
        mr(31, 3), lwz(30, 4, 3), addi(29, 0, 0), addi(28, 0, 5), add(0, 30, 30), stw(0, 8, 1),
        "turn:", mr(3, 30), "bl pause", add(29, 29, 30), lwz(0, 8, 1), add(30, 30, 0), addi(28, 28, -1),
        cmpwi(28, 0), "bgt turn", stw(29, 8, 31), lwz(0, 52, 1),
        *(lwz(r, 4 * r - 80, 1) for r in range(28, 32)), MTLR0, addi(1, 1, 48), BLR],  # as CodeWarrior gives them back
    "pause": enter(96, 14) + [cmpwi(3, 0), "blt stop", "bl wait", lwz(0, 100, 1), lmw(14, 24, 1), MTLR0, addi(1, 1, 96), BLR,
        "stop:", lis(3, 0x8010), "bl __longjmp", BLR],  # stopped by the game: it never goes on
    "wait": enter(16, 30) + [
        mr(31, 1), lwz(1, 0, 1), addi(1, 1, -0xE0), stmw(14, 0, 1), MFCR0, stw(0, 0xD8, 1), MFLR0, stw(0, 0xDC, 1),
        mr(3, 1), addi(1, 1, -0x80), "bl keep", addi(1, 1, 0x80)] + leave(30),
    "keep": [lis(9, 0x8010), lwz(10, CURRENT & 0xFFFF, 9), lwz(9, 12, 10), subf(9, 3, 9), stw(9, 16, 10), addi(8, 10, 0x40)]
    + copy(8, 3, 9, "more") + [lis(3, 0x8010), "bl __longjmp", BLR],
    # GCC's older C++ exceptions: guard(n) is n + 7 when what it calls threw, else 1; throw is __sjthrow
    "guard": enter(144, 14) + [
        mr(31, 1), stw(3, 8, 31), addi(9, 31, 32), addi(5, 31, 24), stw(5, 0, 9), "lis 11 pad", "addi 11 pad", lwz(7, 0, 1),
        stw(11, 4, 9), stw(7, 8, 9), stw(1, 12, 9), "b try",
        "pad:", addi(31, 31, -24), lwz(3, 8, 31), addi(3, 3, 7), "b caught",
        "try:", lis(8, 0x8010), stw(9, HANDLER & 0xFFFF, 8), "bl throw", addi(3, 0, 1),
        "caught:", lwz(0, 148, 1), lmw(14, 72, 1), MTLR0, addi(1, 1, 144), BLR],
    "throw": enter(144, 14) + [
        mr(31, 1), cmpwi(3, 0), "beq calm", addi(9, 31, 32), addi(5, 31, 24), stw(5, 0, 9), "lis 11 mine", "addi 11 mine",
        stw(11, 4, 9), stw(1, 12, 9), *(addi(r, 0, 99) for r in range(14, 31)),
        lis(8, 0x8010), lwz(9, HANDLER & 0xFFFF, 8), lwz(31, 0, 9), lwz(11, 4, 9), lwz(0, 8, 9), lwz(1, 12, 9),
        0x7D6903A6, stw(0, 0, 1), 0x4E800420, "mine:", BLR, "calm:", lwz(0, 148, 1), lmw(14, 72, 1), MTLR0, addi(1, 1, 144), BLR],
}


def assemble():
    """The words of all, and (address, bytes, name) of each function"""
    at, names, funcs = BASE, {}, []
    for name, code in CODE.items():
        names[name] = at
        start = at
        for w in code:
            if isinstance(w, str) and w.endswith(":"):
                names[w[:-1]] = at
            else:
                at += 4
        funcs.append((start, at - start, name))
    words = []
    for w in (w for code in CODE.values() for w in code):
        if not isinstance(w, str):
            words.append(w)
        elif not w.endswith(":"):
            op, *reg, to = w.split()
            if reg:  # lis, addi: a label's address
                high = names[to] + 0x8000 >> 16
                words.append(lis(int(reg[0]), high) if op == "lis" else addi(int(reg[0]), int(reg[0]), names[to]))
                continue
            far = names[to] - BASE - 4 * len(words)
            words.append({"b": 0x48000000, "bl": 0x48000001}[op] | far & 0x3FFFFFC if op in ("b", "bl") else
                         {"beq": 0x41820000, "bne": 0x40820000, "blt": 0x41800000, "bgt": 0x41810000}[op] | far & 0xFFFC)
    return words, funcs


def main(out):
    out = os.path.join(out, "stack_copy")
    os.makedirs(out, exist_ok=True)
    words, funcs = assemble()
    text = struct.pack(f">{len(words)}I", *words)
    text += bytes(-len(text) % 32)
    head = bytearray(0x100)
    struct.pack_into(">I", head, 0, 0x100)
    struct.pack_into(">I", head, 0x48, BASE)
    struct.pack_into(">I", head, 0x90, len(text))
    struct.pack_into(">I", head, 0xE0, BASE)
    with open(os.path.join(out, "main.dol"), "wb") as f:
        f.write(head + text)
    with open(os.path.join(out, "main.map"), "w") as f:
        f.writelines(f"{a:08X} {size:08X} {name}\n" for a, size, name in funcs)
    gen = os.path.join(out, "gen")
    subprocess.run([sys.executable, os.path.join(TOOLS, "recomp.py"), os.path.join(out, "main.dol"), os.path.join(out, "main.map"), gen,
                    "--natives", os.path.join(TOOLS, "..", "runtime")], check=True, stdout=subprocess.DEVNULL)
    code = open(os.path.join(gen, "code_80000000.c"), encoding="utf-8").read()
    for piece in ("ppc_task_start(c, task, ", "ppc_task_resume(c, task); goto L_", "ppc_task_slot(c)"):
        assert code.count(piece) == 1, (piece, code.count(piece))
    assert code.count("ppc_catch_slot(") == 2 and code.count("ppc_catch_jump(c)") == 1 and "ppc_stack_jump" not in code
    assert "r_29" in code  # the script's numbers are in its C frame, not only on the console's stack

    # the shapes, not only their first instruction: neither a function that only writes its registers low on the stack,
    # nor one that reads them all back without having called anything from further down
    shape = [w for w in CODE["wait"] if not isinstance(w, str)]
    assert recomp.Recompiler.stack_copy(shape)
    assert not recomp.Recompiler.stack_copy([w for w in shape if w != lwz(1, 0, 1)])
    assert not recomp.Recompiler.stack_copy([w for w in shape if w != stw(0, 0xDC, 1)])
    start = funcs[2][0]
    shape = words[(start - BASE) // 4:(start + funcs[2][1] - BASE) // 4]
    assert recomp.Recompiler.stack_task(shape)
    assert recomp.Recompiler.stack_task([w for w in shape if w != addi(1, 1, 0x2000)]) is None
    print("stack copy: translated")


if __name__ == "__main__":
    main(sys.argv[1])
