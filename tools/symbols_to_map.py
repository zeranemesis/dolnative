"""Convert a decomp-toolkit symbols.txt into the "address size name" map DolRecomp reads with --map.

Only functions are kept: DolRecomp uses the map for function names and boundaries.
Usage: python symbols_to_map.py symbols.txt out.map
"""
import re
import sys

LINE = re.compile(r"^(\S+) = \.[\w.]+:0x([0-9A-Fa-f]+); // (.*)$")


def convert(lines):
    for line in lines:
        m = LINE.match(line.strip())
        if not m or "type:function" not in m.group(3):
            continue
        size = re.search(r"size:0x([0-9A-Fa-f]+)", m.group(3))
        if size:
            yield f"{int(m.group(2), 16):08X} {int(size.group(1), 16):08X} {m.group(1)}"


def _selftest():
    sample = [
        "__start = .init:0x80003140; // type:function size:0x138 scope:weak",
        "lbl_80001234 = .data:0x80001234; // type:object size:0x4",
        "nosize = .text:0x80005000; // type:function scope:local",
    ]
    assert list(convert(sample)) == ["80003140 00000138 __start"]


if __name__ == "__main__":
    _selftest()
    with open(sys.argv[1], encoding="utf-8") as src, open(sys.argv[2], "w", encoding="utf-8") as out:
        for row in convert(src):
            out.write(row + "\n")
