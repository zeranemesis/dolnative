"""Translates the code EA's sound banks carry (AEMS: each .abk holds the PowerPC routines of its sounds) to C, ahead of time.

  python ea_sounds.py game.iso out.c

The routines are straight lines: a fixed frame, loads and stores through r31, and calls whose target the game writes into
a lis/ori pair when it loads the bank. So each becomes a C function given the address the bank landed at, found again by
the hash of its words, those pairs left out (runtime/games/ea_sounds.c). A routine with any other instruction is left out
and named here.
"""
import mmap
import os
import re
import struct
import sys

HEAD = bytes.fromhex("9421FFD090010000")  # stwu r1,-48(r1); stw r0,0(r1)
BLR = 0x4E800020


def key(words):
    """The same as runtime/games/ea_sounds.c."""
    h = 0xCBF29CE484222325
    for w in words:
        if w >> 16 in (0x3D80, 0x618C):  # lis r12 / ori r12,r12: the call's target, set by the game
            w &= 0xFFFF0000
        h = (h ^ w) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h


def translate(words):
    """C statements, or None for an instruction these routines are not known to use."""
    out = []
    for i, w in enumerate(words):
        op, d, a, b, imm = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w & 0xFFFF
        ext, simm = w >> 1 & 0x3FF, (imm ^ 0x8000) - 0x8000
        base = f"c->r[{a}] + (uint32_t){simm}" if a else f"(uint32_t){simm}"
        if w == BLR:
            out.append("return;")
        elif w == 0x4E800421:
            out.append(f"c->lr = at + {4 * i + 4}; ppc_call_indirect(c, c->ctr);")
        elif w >> 16 == 0x3D80:
            out.append(f"c->r[12] = (uint32_t)ld16(at + {4 * i + 2}) << 16;")
        elif w >> 16 == 0x618C:
            out.append(f"c->r[12] |= ld16(at + {4 * i + 2});")
        elif op == 32:
            out.append(f"c->r[{d}] = ld32({base});")
        elif op == 36:
            out.append(f"st32({base}, c->r[{d}]);")
        elif op == 37 and a:
            out.append(f"{{ uint32_t ea = {base}; st32(ea, c->r[{d}]); c->r[{a}] = ea; }}")
        elif op == 14:
            out.append(f"c->r[{d}] = {base};")
        elif op == 31 and ext == 444 and d == b and not w & 1:
            out.append(f"c->r[{a}] = c->r[{d}];")
        elif w & 0xFC1FFFFF in (0x7C0903A6, 0x7C0803A6):
            out.append(f"c->{'ctr' if w >> 16 & 1 else 'lr'} = c->r[{d}];")
        elif w & 0xFC1FFFFF == 0x7C0802A6:
            out.append(f"c->r[{d}] = c->lr;")
        else:
            return None
    return out


def routines(data):
    """{hash: (words, C statements)} of every bank in data."""
    found, refused = {}, 0
    for bank in re.finditer(rb"ABKC\x01\x01", data):
        size = struct.unpack(">I", data[bank.start() + 0x14:bank.start() + 0x18])[0]
        code = data[bank.start():bank.start() + size]
        at = code.find(HEAD)
        while at >= 0:
            end = at
            while end + 4 <= len(code) and code[end:end + 4] != b"\x4E\x80\x00\x20":
                end += 4
            if at % 4 or end + 4 > len(code):
                at = code.find(HEAD, at + 4)
                continue
            words = struct.unpack(f">{(end + 4 - at) // 4}I", code[at:end + 4])
            body = translate(words)
            if body is None:
                refused += 1
            else:
                found[key(words)] = (words, body)
            at = code.find(HEAD, end + 4)
    return found, refused


def main():
    iso, out = sys.argv[1:3]
    found, refused = {}, 0
    with open(iso, "rb") as f:
        if f.read(6)[4:6] == b"69":  # EA's discs only: the whole disc is read
            with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
                found, refused = routines(data)
    text = '/* The code of EA\'s sound banks, translated by tools/ea_sounds.py. Generated. */\n#include "ppc.h"\n#include "ea_sounds.h"\n\n'
    order = sorted(found)
    for i, h in enumerate(order):
        text += f"static void ea_{i}(PPCContext* c, uint32_t at) {{\n    " + "\n    ".join(found[h][1]) + "\n}\n"
    text += "const EASound ea_sounds[] = {\n" + "".join(
        f"    {{0x{h:016X}ull, {len(found[h][0])}, ea_{i}}},\n" for i, h in enumerate(order)) + "    {0, 0, 0}\n};\n"
    text += f"const unsigned ea_sound_count = {len(order)};\n"
    if not os.path.exists(out) or open(out, encoding="utf-8").read() != text:
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    print(f"{len(order)} sound routines translated, {refused} left out")


if __name__ == "__main__":
    main()
