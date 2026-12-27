"""The free program demo.c as a disc, with the names of its functions: python make.py OUT

OUT/demo.iso, OUT/main.dol, OUT/symbols.txt and OUT/functions.map, then what tools/recomp.py makes of it in OUT/gen.
Needs clang with its PowerPC target, and lld.
"""
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, "..", "..", "tools")
BASE = 0x80003100


def main():
    out = os.path.abspath(sys.argv[1])
    os.makedirs(out, exist_ok=True)
    target = ["clang", "--target=powerpc-unknown-eabi", "-mcpu=750", "-c"]
    subprocess.run(target + [os.path.join(HERE, "sdk.s"), "-o", os.path.join(out, "sdk.o")], check=True)
    subprocess.run(target + ["-O2", "-ffreestanding", "-fno-pic", "-fno-unroll-loops", "-Wall", os.path.join(HERE, "demo.c"), "-o", os.path.join(out, "demo.o")], check=True)
    elf = os.path.join(out, "demo.elf")
    subprocess.run(["ld.lld", "-m", "elf32ppc", "-static", f"--image-base={BASE - 0x100:#x}", f"--section-start=.text={BASE + 0x700:#x}",
                    "-z", "norelro", "--no-warnings", "-e", "__start", "-o", elf, os.path.join(out, "sdk.o"), os.path.join(out, "demo.o")], check=True)
    d = open(elf, "rb").read()
    entry, _, sections = struct.unpack_from(">III", d, 24)
    size, count, names = struct.unpack_from(">HHH", d, 46)
    heads = [struct.unpack_from(">10I", d, sections + i * size) for i in range(count)]
    text = lambda table, at: d[heads[table][4] + at:].split(b"\0", 1)[0].decode()
    # the program: code first, then data, 32 bytes at a time
    code, data, bss = [], [], []
    for h in heads:
        if h[2] & 2 and h[5]:
            (bss if h[1] == 8 else code if h[2] & 4 else data).append((h[3], h[5], b"" if h[1] == 8 else d[h[4]:h[4] + h[5]]))
    head, body = bytearray(0x100), b""
    for slot, part in [(i, p) for i, p in enumerate(code)] + [(7 + i, p) for i, p in enumerate(data)]:
        at, blob = part[0], part[2]
        blob = b"\0" * (at % 32) + blob  # a section begins on a multiple of 32
        blob += b"\0" * (-len(blob) % 32)
        for field, v in ((0, 0x100 + len(body)), (0x48, at - at % 32), (0x90, len(blob))):
            struct.pack_into(">I", head, field + 4 * slot, v)
        body += blob
    low, high = min(b[0] for b in bss), max(b[0] + b[1] for b in bss)
    struct.pack_into(">III", head, 0xD8, low, high - low, entry)
    dol = bytes(head) + body
    open(os.path.join(out, "main.dol"), "wb").write(dol)
    # the disc: its header, the program, and a list of files with nothing in it
    disc = bytearray(0x2440)
    disc[:6] = b"DEMO01"
    struct.pack_into(">I", disc, 0x1C, 0xC2339F3D)
    disc[0x20:0x29] = b"dolnative"
    files = (len(disc) + len(dol) + 31) & ~31
    struct.pack_into(">4I", disc, 0x420, len(disc), files, 12, 12)
    disc += dol
    disc += b"\0" * (files - len(disc)) + struct.pack(">3I", 0x01000000, 0, 1)
    open(os.path.join(out, "demo.iso"), "wb").write(disc)
    symbols = []
    for h in heads:
        for at in range(h[4], h[4] + h[5], 16) if h[1] == 2 else ():
            name, value, length, kind = struct.unpack_from(">IIIB", d, at)
            if kind & 15 == 2 and length:
                symbols.append((value, length, text(h[6], name)))
    with open(os.path.join(out, "symbols.txt"), "w") as f:
        for value, length, name in sorted(symbols):
            f.write(f"{name} = .text:0x{value:08X}; // type:function size:0x{length:X} scope:global\n")
    run = lambda tool, *a: subprocess.run([sys.executable, os.path.join(TOOLS, tool), *a], check=True)
    run("symbols_to_map.py", os.path.join(out, "symbols.txt"), os.path.join(out, "functions.map"))
    run("recomp.py", os.path.join(out, "main.dol"), os.path.join(out, "functions.map"), os.path.join(out, "gen"),
        "--symbols", os.path.join(out, "symbols.txt"), "--natives", os.path.join(HERE, "..", "..", "runtime"))
    run("static_dl.py", os.path.join(out, "main.dol"), os.path.join(out, "symbols.txt"), os.path.join(out, "gen", "static_dl.c"),
        "--iso", os.path.join(out, "demo.iso"))
    run("ea_sounds.py", os.path.join(out, "demo.iso"), os.path.join(out, "gen", "ea_sounds.c"))


if __name__ == "__main__":
    main()
