"""Name the few OS functions the runtime calls by name that signatures and calls cannot tell apart.

- OSGetArenaHi, OSGetArenaLo, OSSetArenaHi, OSSetArenaLo: four 8-byte functions in that order (OSArena.c),
  lwz r3,d(r13) / blr twice then stw r3,d(r13) / blr twice on the same two variables. Identical code apart
  from the offsets, so the signature database gives them no name.
- OSInit: the unnamed function that calls __OSInterruptInit and OSInitAlarm (Melee, Luigi's Mansion).
- DSPCheckMailToDSP, DSPCheckMailFromDSP: the two 16-byte functions right before DSPReadMailFromDSP.
- JAudio1_DSPSendCommands: the unnamed function that only waits for the mailbox and posts each word;
  JAudio1_DspBootTask: what DspBoot calls before waiting for, reading and checking a mail (our names).
- AIGetDMALength: the unnamed 16-byte function right after AIGetDMAStartAddr.
- GXBeginDisplayList: the unnamed function right before GXEndDisplayList.
- GXSetCPUFifo: the unnamed function between GXInitFifoLimits and GXSetGPFifo.
- GXInit: the unnamed function that calls __GXInitGX (or else __GXPEInit).
- ARGetBaseAddress, ARGetSize: the two 8-byte functions right before __ARHandler (Metroid Prime).
- __OSReadROM:the unnamed function that starts with DCInvalidateRange and waits for an EXIDma (the fonts).

python os_names.py main.dol symbols.txt out_symbols.txt
"""
import struct
import sys

import port_symbols

BLR = 0x4E800020


def sda_access(word, op):
    """offset d of `lwz/stw r3, d(r13)` (op 32 / 36), else None"""
    if word >> 26 != op or (word >> 21) & 31 != 3 or (word >> 16) & 31 != 13:
        return None
    return word & 0xFFFF


def name_functions(read, lines):
    funcs = sorted(port_symbols.functions(lines), key=lambda f: f[2])
    by_name = {n: a for _, n, a, _ in funcs}
    new = {}  # line index -> name
    if "OSGetArenaHi" not in by_name:
        for k in range(len(funcs) - 3):
            group = funcs[k:k + 4]
            if any(s != 8 for _, _, _, s in group) or any(group[j + 1][2] != group[j][2] + 8 for j in range(3)):
                continue
            code = [struct.unpack(">II", read(a, 8) or b"\0" * 8) for _, _, a, _ in group]
            if any(w[1] != BLR for w in code):
                continue
            d = [sda_access(code[j][0], 32 if j < 2 else 36) for j in range(4)]
            if None in d or d[0] != d[2] or d[1] != d[3] or d[0] == d[1]:
                continue
            if all(port_symbols.UNNAMED.match(n) for _, n, _, _ in group):
                for (i, _, _, _), n in zip(group, ("OSGetArenaHi", "OSGetArenaLo", "OSSetArenaHi", "OSSetArenaLo")):
                    new[i] = n
                break
    if "OSInit" not in by_name and "__OSInterruptInit" in by_name and "OSInitAlarm" in by_name:
        want = {by_name["__OSInterruptInit"], by_name["OSInitAlarm"]}
        hits = [i for i, n, a, s in funcs
                if port_symbols.UNNAMED.match(n) and want <= set(__import__("call_names").calls(read, a, s))]
        if len(hits) == 1:
            new[hits[0]] = "OSInit"
    if "__OSReadROM" not in by_name and all(n in by_name for n in ("DCInvalidateRange", "EXIDma", "EXISync")):
        dc, dma, sync = by_name["DCInvalidateRange"], by_name["EXIDma"], by_name["EXISync"]
        hits = []
        for i, n, a, s in funcs:
            if port_symbols.UNNAMED.match(n):
                c = __import__("call_names").calls(read, a, s)
                if c and c[0] == dc and any(c[k] == dma and c[k + 1] == sync for k in range(len(c) - 1)):
                    hits.append(i)
        if len(hits) == 1:  # synchronous: the DMA is waited for (the async one passes a callback instead)
            new[hits[0]] = "__OSReadROM"
    inner = by_name.get("__GXInitGX") or by_name.get("__GXPEInit")
    if "GXInit" not in by_name and inner:  # their only unnamed caller (DBZ Budokai, RE Code: Veronica X)
        hits = [i for i, n, a, s in funcs
                if port_symbols.UNNAMED.match(n) and inner in __import__("call_names").calls(read, a, s)]
        if len(hits) == 1:
            new[hits[0]] = "GXInit"
    if "DSPReadMailFromDSP" in by_name:  # dsp.c: DSPCheckMailToDSP, DSPCheckMailFromDSP, DSPReadMailFromDSP (DBZ 2)
        k = next(j for j, f in enumerate(funcs) if f[1] == "DSPReadMailFromDSP")
        for j, name in ((k - 1, "DSPCheckMailFromDSP"), (k - 2, "DSPCheckMailToDSP")):
            if j >= 0 and funcs[j][3] == 16 and port_symbols.UNNAMED.match(funcs[j][1]) and name not in by_name:
                new[funcs[j][0]] = name
    mail = [by_name.get(n) for n in ("DSPCheckMailToDSP", "DSPCheckMailFromDSP", "DSPSendMailToDSP", "DSPReadMailFromDSP")]
    if None not in mail and "JAudio1_DSPSendCommands" not in by_name:  # JAudio1 (LM, SMS)
        to, frm, send, rd = mail
        calls = {i: __import__("call_names").calls(read, a, s) for i, n, a, s in funcs if port_symbols.UNNAMED.match(n)}
        hits = [i for i, c in calls.items() if c == [to, frm, send, to]]
        if len(hits) == 1:
            new[hits[0]] = "JAudio1_DSPSendCommands"
        addr = {i: a for i, _, a, _ in funcs}
        boot = {c[0] for c in calls.values() if len(c) >= 4 and c[1:4] == [frm, rd, frm]}
        boot = [i for i in calls if addr[i] in boot]
        if len(boot) == 1:
            new[boot[0]] = "JAudio1_DspBootTask"
    if "AIGetDMALength" not in by_name and "AIGetDMAStartAddr" in by_name:  # ai.c (TTYD)
        k = next(j for j, f in enumerate(funcs) if f[1] == "AIGetDMAStartAddr")
        if k + 1 < len(funcs) and funcs[k + 1][3] == 16 and port_symbols.UNNAMED.match(funcs[k + 1][1]):
            new[funcs[k + 1][0]] = "AIGetDMALength"
    if "GXBeginDisplayList" not in by_name and "GXEndDisplayList" in by_name:  # GXDispList.c (MP5)
        k = next(j for j, f in enumerate(funcs) if f[1] == "GXEndDisplayList")
        if k > 0 and port_symbols.UNNAMED.match(funcs[k - 1][1]):
            new[funcs[k - 1][0]] = "GXBeginDisplayList"
    if "GXSetCPUFifo" not in by_name and "GXInitFifoLimits" in by_name:  # fifo.c: ..., GXInitFifoLimits, GXSetCPUFifo (SADX)
        k = next(j for j, f in enumerate(funcs) if f[1] == "GXInitFifoLimits")
        if k + 2 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) and funcs[k + 2][1] == "GXSetGPFifo":
            new[funcs[k + 1][0]] = "GXSetCPUFifo"
    if "__ARHandler" in by_name and "ARGetSize" not in by_name:  # ar.c: ..., ARGetBaseAddress, ARGetSize, __ARHandler
        k = next(j for j, f in enumerate(funcs) if f[1] == "__ARHandler")
        for j, name in ((k - 1, "ARGetSize"), (k - 2, "ARGetBaseAddress")):
            if j >= 0 and funcs[j][3] == 8 and port_symbols.UNNAMED.match(funcs[j][1]) and name not in by_name:
                new[funcs[j][0]] = name
    out = list(lines)
    for i, n in new.items():
        out[i] = n + out[i][out[i].index(" ="):]
    return out, len(new)


def _selftest():
    lwz = lambda d: 0x806D0000 | d  # noqa: E731  lwz r3, d(r13)
    stw = lambda d: 0x906D0000 | d  # noqa: E731  stw r3, d(r13)
    words = [lwz(0x8000), BLR, lwz(0x7FFC), BLR, stw(0x8000), BLR, stw(0x7FFC), BLR]
    code = struct.pack(">8I", *words)
    read = lambda a, s: code[a - 0x80001000:a - 0x80001000 + s]  # noqa: E731
    lines = [f"fn_{0x80001000 + 8 * k:08X} = .text:0x{0x80001000 + 8 * k:08X}; // type:function size:0x8" for k in range(4)]
    out, n = name_functions(read, lines)
    assert n == 4 and out[1].startswith("OSGetArenaLo =") and out[3].startswith("OSSetArenaLo ="), out


if __name__ == "__main__":
    _selftest()
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    lines = open(sys.argv[2], encoding="utf-8").read().splitlines()
    out, n = name_functions(port_symbols.dol_reader(open(sys.argv[1], "rb").read()), lines)
    open(sys.argv[3], "w", encoding="utf-8").write("\n".join(out) + "\n")
    print(f"{n} OS functions named")
