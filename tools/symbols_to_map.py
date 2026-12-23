"""Convert a decomp-toolkit symbols.txt into the "address size name" map DolRecomp reads with --map.

Only functions are kept: DolRecomp uses the map for function names and boundaries. A label of .text that no function
holds is one too, up to the next symbol: hand-written code some decomps leave without a size (Star Fox Adventures'
modelAnimBuildJointMatrices).
Usage: python symbols_to_map.py symbols.txt out.map
"""
import re
import sys

LINE = re.compile(r"^(\S+) = \.([\w.]+):0x([0-9A-Fa-f]+); // (.*)$")


def convert(lines):
    funcs, labels = [], []
    for line in lines:
        m = LINE.match(line.strip())
        if not m:
            continue
        name, section, addr, kind = m.group(1), m.group(2), int(m.group(3), 16), m.group(4)
        size = re.search(r"size:0x([0-9A-Fa-f]+)", kind)
        if "type:function" in kind and size:
            funcs.append((addr, int(size.group(1), 16), name))
        elif "type:label" in kind and section == "text":
            labels.append((addr, name))
    labels = [(a, n) for a, n in labels if not any(f <= a < f + s for f, s, _ in funcs)]
    starts = sorted({f[0] for f in funcs} | {a for a, _ in labels})
    for a, n in labels:
        after = [s for s in starts if s > a]
        if after:
            funcs.append((a, after[0] - a, n))
    if labels:
        funcs.sort(key=lambda f: f[0])
    for addr, size, name in funcs:
        yield f"{addr:08X} {size:08X} {name}"


def _selftest():
    sample = [
        "__start = .init:0x80003140; // type:function size:0x138 scope:weak",
        "lbl_80001234 = .data:0x80001234; // type:object size:0x4",
        "nosize = .text:0x80005000; // type:function scope:local",
        "vectors = .init:0x80003300; // type:label",
        "asm = .text:0x80006000; // type:label",
        "f = .text:0x80006040; // type:function size:0x20",
        "inside = .text:0x80006048; // type:label",
    ]
    assert list(convert(sample)) == ["80003140 00000138 __start", "80006000 00000040 asm", "80006040 00000020 f"]


if __name__ == "__main__":
    _selftest()
    with open(sys.argv[1], encoding="utf-8") as src, open(sys.argv[2], "w", encoding="utf-8") as out:
        for row in convert(src):
            out.write(row + "\n")
