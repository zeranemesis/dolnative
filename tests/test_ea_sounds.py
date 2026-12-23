"""tools/ea_sounds.py: a routine is found in a bank, keyed without the targets of its calls, and refused if unknown."""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import ea_sounds

CODE = [0x9421FFD0, 0x90010000, 0x7C0802A6, 0x7C7F1B78, 0x3D800000, 0x618C0025, 0x7D8903A6, 0x4E800421, 0x907F002C,
        0x3BFF001C, 0x38210030, 0x4E800020]


def bank(code):
    body = struct.pack(f">{len(code)}I", *code)
    return b"ABKC\x01\x01" + bytes(14) + struct.pack(">I", 0x20 + len(body)) + bytes(8) + body


found, refused = ea_sounds.routines(b"\0" * 16 + bank(CODE))
assert refused == 0 and len(found) == 1
(words, body), = found.values()
assert list(words) == CODE
assert body[4:8] == ["c->r[12] = (uint32_t)ld16(at + 18) << 16;", "c->r[12] |= ld16(at + 22);", "c->ctr = c->r[12];",
                     "c->lr = at + 32; ppc_call_indirect(c, c->ctr);"], body
loaded = CODE[:4] + [0x3D808028, 0x618CDE60] + CODE[6:]  # as the game leaves it in memory
assert ea_sounds.key(loaded) == ea_sounds.key(CODE) != ea_sounds.key(CODE[:-2] + CODE[-1:])
found, refused = ea_sounds.routines(bank(CODE[:3] + [0x41820008] + CODE[3:]))  # a branch: not one of these
assert refused == 1 and not found
print("ok")
