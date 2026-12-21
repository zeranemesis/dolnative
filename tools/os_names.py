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
- GXRedirectWriteGatherPipe, GXRestoreWriteGatherPipe: the two unnamed functions after GXGetGPFifo (Metroid Prime).
- GXInit: the unnamed function that calls __GXInitGX (or else __GXPEInit).
- ARGetBaseAddress, ARGetSize: the two 8-byte functions right before __ARHandler (Metroid Prime).
- __OSReadROM:the unnamed function that starts with DCInvalidateRange and waits for an EXIDma (the fonts).
- GSTaskResume, GSTaskYield: Genius Sonority's tasks (Pokemon XD; our names), the two unnamed functions that call both
  the save (stw r0,0(r3) .. stw r31,124(r3)) and the restore (lwz) of a task's registers and take r1 from +4: the
  one that leaves by bctr resumes, the other yields (runtime/games/gs_task.c).
- CARDSetAttributesAsync: the unnamed function after CARDSetStatusAsync that answers CARD_RESULT_NOPERM (-10)
  twice (CARDAttributes.c; Budokai): its translated copy reads a card control block the native card never mounts.
- ARQGetChunkSize: the unnamed 8-byte function right after ARQSetChunkSize, reading the variable it sets (Pokemon XD:
  translated, it read the variable the native ARQInit never set, and its file system divided by 0 and never started).
- CARDFastOpen: a function named CARDOpen that does not call __CARDGetFileNo but checks its second parameter as a
  file number (cmpwi 127) is CARDFastOpen (Pokemon XD: the native CARDOpen got a NULL name and Aurora threw).
- GXInitTexObjWrapMode, GXInitTexObjTlut: the unnamed 0x1C-byte function that puts r4 and r5 in bits 0-1 and 2-3 of
  the object's first word, and the 8-byte `stw r4,0x18(r3)` right after it (Pokemon XD: translated, they wrote over
  the native object's tag and its text and logos were drawn with a blank texture).
- __setjmp, __longjmp: unnamed copies of the C library's (Kirby Air Ride's HSD): mflr r5 / mfcr r6 / stw r5,0(r3) /
  stw r6,4(r3) / stw r1,8(r3), and lwz r5,0(r3) / lwz r6,4(r3) / mtlr r5 / mtcrf / lwz r1,8(r3). Translated as
  plain code, longjmp came back to its caller on the setjmp's stack (runtime/natives_setjmp.c).
- not GXSetViewport: a function named so, away from GXSetViewportJitter and not calling it, loses the name; then
  GXSetViewport is the small unnamed function right after GXSetViewportJitter calling what it calls (__GXSetViewport). AXInit has the same
  code (li r3,n / bl AXInitEx), and Harry Potter's got the name: the native drew instead and AX never started, so its
  films waited forever for their sound; its own GXSetViewport, translated, left GXGetViewportv at 640x480 and its
  subtitles and black bars were drawn 48 lines too high.

python os_names.py main.dol symbols.txt out_symbols.txt
"""
import re
import struct
import sys

import port_symbols

BLR = 0x4E800020


def sda_access(word, op):
    """offset d of `lwz/stw r3, d(r13)` (op 32 / 36), else None"""
    if word >> 26 != op or (word >> 21) & 31 != 3 or (word >> 16) & 31 != 13:
        return None
    return word & 0xFFFF


def calls_of(read, funcs):
    return [__import__("call_names").calls(read, a, s) for _, n, a, s in funcs if port_symbols.UNNAMED.match(n)]


def name_functions(read, lines):
    funcs = sorted(port_symbols.functions(lines), key=lambda f: f[2])
    by_name = {n: a for _, n, a, _ in funcs}
    new = {}  # line index -> name
    if "sndInit" not in by_name and "hwInit" in by_name:  # sndInit unnamed (Budokai, Mario Party 6): the one caller of hwInit
        callers = [(i, a) for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and s < 0x400 and any(
            w >> 26 == 18 and w & 3 == 1 and (a + 4 * j + ((w & 0x3FFFFFC) ^ 0x2000000) - 0x2000000) & 0xFFFFFFFF
            == by_name["hwInit"] for j, w in enumerate(struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))))]
        if len(callers) == 1:
            new[callers[0][0]] = "sndInit"
            by_name["sndInit"] = callers[0][1]
    if "sndInit" not in by_name and "sndPushGroup" not in by_name:  # no MusyX: its names went to unrelated tiny functions
        for i, n, a, _ in funcs:
            if re.match(r"snd[A-Z]", n):
                new[i] = f"fn_{a:08X}"
    for i, n, a, s in funcs:  # its parameter loop makes it 0xE0 or more: a short one is sndFXStartEx, named after it by place
        if n == "sndFXStartParaInfo" and s < 0xC0 and "sndFXStartEx" not in by_name:
            new[i] = "sndFXStartEx"
    # sndFXStartEx left unnamed right after sndFXKeyOff (Mario Power Tennis): its translated copy runs the guest's synth,
    # which the host MusyX replaces, and fails every sound
    for k, (i, n, a, s) in enumerate(funcs[:-1]):
        nxt = funcs[k + 1]
        if n == "sndFXKeyOff" and "sndFXStartEx" not in by_name and port_symbols.UNNAMED.match(nxt[1]) \
                and nxt[3] < 0xC0 and "synthFXStart" in by_name and any(
                    w >> 26 == 18 and w & 3 == 1 and (nxt[2] + 4 * j + ((w & 0x3FFFFFC) ^ 0x2000000) - 0x2000000) & 0xFFFFFFFF
                    == by_name["synthFXStart"] for j, w in enumerate(struct.unpack(f">{nxt[3] // 4}I", read(nxt[2], nxt[3] & ~3) or b"\0" * (nxt[3] & ~3)))):
            new[nxt[0]] = "sndFXStartEx"
    if "GXEnableBreakPt" not in by_name and "GXSetBreakPtCallback" in by_name:
        # a GX library built by the game itself (Mario Power Tennis): GXEnableBreakPt by its stores, the breakpoint
        # address to CP registers 60 and 62 off one base, then the enable bits 0x22 set
        hits = []
        for i, n, a, s in funcs:
            if not port_symbols.UNNAMED.match(n) or s > 0x100:
                continue
            words = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
            sth = {(w >> 16 & 31, w & 0xFFFF) for w in words if w >> 26 == 44}
            if any((b, 60) in sth and (b, 62) in sth for b, _ in sth) and any(w >> 26 == 24 and w & 0xFFFF == 0x22 for w in words):
                hits.append(i)
        addr = {i: a for i, _, a, _ in funcs}
        if len(hits) > 1:  # a variant never called (left in by the library) is not it
            called = set()
            for _, _, a, s in funcs:
                for k, w in enumerate(struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))):
                    if w & 0xFC000003 == 0x48000001:
                        called.add((a + 4 * k + ((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000) & 0xFFFFFFFF)
            hits = [i for i in hits if addr[i] in called]
        if len(hits) == 1:
            new[hits[0]] = "GXEnableBreakPt"
    if "GXDisableBreakPt" not in by_name and "GXEnableBreakPt" in {**by_name, **{n: 0 for n in new.values()}}:
        # GXDisableBreakPt beside it: the same two enable bits cleared, the breakpoint address left alone
        near = by_name.get("GXEnableBreakPt") or next(a for i, _, a, _ in funcs if new.get(i) == "GXEnableBreakPt")
        for i, n, a, s in funcs:
            if not port_symbols.UNNAMED.match(n) or s > 0x80 or abs(a - near) > 0x400:
                continue
            words = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
            masks = {(w >> 6 & 31, w >> 1 & 31) for w in words if w >> 26 == 21 and not w >> 11 & 31}
            sth = {w & 0xFFFF for w in words if w >> 26 == 44}
            if (31, 29) in masks and (27, 25) in masks and 2 in sth and not sth & {60, 62}:
                new[i] = "GXDisableBreakPt"
                break
    if "AIInitDMA" in by_name:
        # just before AIInitDMA in the SDK: swaps the callback with interrupts off (Mario Power Tennis's movies wait on
        # it); a name given elsewhere by likeness (Tennis: an empty symbol) goes
        for i, n, a, s in funcs:
            if port_symbols.UNNAMED.match(n) and a + s == by_name["AIInitDMA"] and s <= 0x60 \
                    and by_name.get("OSDisableInterrupts") in __import__("call_names").calls(read, a, s):
                new[i] = "AIRegisterDMACallback"
                for k, m, b, _ in funcs:
                    if m == "AIRegisterDMACallback":
                        new[k] = f"fn_{b:08X}"
    if "CamelotRelocate" not in by_name:
        # Camelot's module loader (Mario Power Tennis, camelot.py): the function that prints "REL32 %x" and "SDA21 %x %x"
        for i, n, a, s in funcs:
            if not port_symbols.UNNAMED.match(n) or not 0x100 <= s <= 0x400:
                continue
            hi, strs = {}, set()
            for w in struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3)):
                if w >> 26 == 15 and not w >> 16 & 31:  # lis
                    hi[w >> 21 & 31] = (w & 0xFFFF) << 16
                elif w >> 26 == 14 and (w >> 16 & 31) in hi:  # addi
                    t = (hi[w >> 16 & 31] + ((w & 0xFFFF) ^ 0x8000) - 0x8000) & 0xFFFFFFFF
                    strs.add((read(t, 12) or b"").split(b"\0")[0])
            if {b"REL32 %x\n", b"SDA21 %x %x\n"} <= strs:
                new[i] = "CamelotRelocate"
                break
        else:
            # without the messages (Mario Golf): the SDA21 case puts r13 or r2 in the rA field (oris 0x000D and
            # 0x0002) and the REL24 one keeps the branch's 0x03FFFFFC; exactly one function does all three
            found = []
            for i, n, a, s in funcs:
                if not port_symbols.UNNAMED.match(n) or not 0x100 <= s <= 0x400:
                    continue
                ws = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
                oris = {w & 0xFFFF for w in ws if w >> 26 == 25}
                rel24 = any(w >> 26 == 21 and (w >> 6 & 31, w >> 1 & 31) == (6, 29) for w in ws)
                if {0x000D, 0x0002} <= oris and rel24:
                    found.append(i)
            if len(found) == 1:
                new[found[0]] = "CamelotRelocate"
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
        hits = [i for i, c in calls.items() if len(c) <= 6 and [x for x in c if x in mail] == [to, frm, send, to]]  # AC: _savegpr/_restgpr around
        if len(hits) == 1:
            new[hits[0]] = "JAudio1_DSPSendCommands"
        addr = {i: a for i, _, a, _ in funcs}
        boot = {c[0] for c in calls.values() if len(c) >= 4 and c[1:4] == [frm, rd, frm]}
        boot = [i for i in calls if addr[i] in boot]
        if len(boot) == 1:
            new[boot[0]] = "JAudio1_DspBootTask"
    ctx = [by_name.get(n) for n in ("OSClearContext", "OSSetCurrentContext")]
    if None not in mail + ctx and "JAudio1_DspIrq" not in by_name:  # its DSP interrupt handler: the call in the middle
        hits = {c[2] for c in calls_of(read, funcs) if len(c) == 5 and c[:2] == ctx and c[3:] == ctx}
        hits = [i for i, n, a, _ in funcs if a in hits and port_symbols.UNNAMED.match(n)]
        if len(hits) == 1:
            new[hits[0]] = "JAudio1_DspIrq"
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
    for j in range(1, len(funcs) - 1):  # fifo.c (Metroid Prime's skinning writes its vertices to memory through the pipe)
        pair = funcs[j], funcs[j + 1]
        if funcs[j - 1][1] == "GXGetGPFifo" and [f[3] for f in pair] == [0xF4, 0x198] \
                and all(port_symbols.UNNAMED.match(f[1]) for f in pair):
            new[pair[0][0]], new[pair[1][0]] = "GXRedirectWriteGatherPipe", "GXRestoreWriteGatherPipe"
    if "__AXNextFrame" not in by_name and "__AXGetCommandListAddress" in by_name:  # AXCL.c: the function right after it
        k = next(j for j, f in enumerate(funcs) if f[1] == "__AXGetCommandListAddress")
        if k + 1 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) and funcs[k + 1][3] > 0x200:
            new[funcs[k + 1][0]] = "__AXNextFrame"
    wait = [by_name.get(n) for n in ("OSDisableInterrupts", "OSSleepThread", "OSRestoreInterrupts")]
    if "VIWaitForRetrace" not in by_name and "VIInit" in by_name and None not in wait:
        hits = [i for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and s <= 0x60
                and 0 < a - by_name["VIInit"] < 0x2000 and __import__("call_names").calls(read, a, s) == wait]
        if len(hits) == 1:
            new[hits[0]] = "VIWaitForRetrace"
    k = next((j for j, f in enumerate(funcs) if f[1] == "VIFlush"), None)
    if k is not None and k + 2 < len(funcs):  # vi.c: VIFlush, VISetNextFrameBuffer, VISetNextRightFrameBuffer (its twin)
        after = funcs[k + 1]
        if port_symbols.UNNAMED.match(after[1]) and after[3] <= 0x80:
            new[after[0]] = "VISetNextFrameBuffer"
            if funcs[k + 2][1] == "VISetNextFrameBuffer":
                new[funcs[k + 2][0]] = "VISetNextRightFrameBuffer"
    if "OSSetResetCallback" not in by_name and "__OSResetSWInterruptHandler" in by_name:  # OSResetSW.c: the one after it
        k = next(j for j, f in enumerate(funcs) if f[1] == "__OSResetSWInterruptHandler")
        if k + 2 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) and funcs[k + 2][1].startswith("OSGetReset"):
            new[funcs[k + 1][0]] = "OSSetResetCallback"
    misc = by_name.get("GXDrawDone") or by_name.get("GXSetDrawSync") or by_name.get("GXPixModeSync")
    if "GXReadDrawSync" not in by_name and misc:  # GXMisc.c: lwz r3,__peReg(r13); lhz r3,14(r3); blr
        hits = [i for i, n, a, s in funcs if abs(a - misc) < 0x400 and s == 12 for w in
                [struct.unpack(">3I", read(a, 12) or b"\0" * 12)] if sda_access(w[0], 32) is not None and w[1:] == (0xA063000E, BLR)]
        if len(hits) == 1:  # often named by its twin, JUTRomFont::getLeading
            new[hits[0]] = "GXReadDrawSync"
    if "GXSetVtxDesc" not in by_name and ("GXGetGPFifo" in by_name or "GXGetCPUFifo" in by_name):
        # GXAttr.c, after GXFifo.c: its first function is a switch on the attribute: cmplwi r3,25 (or r0: an index)
        lo = by_name.get("GXGetCPUFifo") or by_name["GXGetGPFifo"]
        hits = [i for i, n, a, s in funcs if lo < a < lo + 0x1000 and (read(a, 4) or b"") == b"\x28\x03\x00\x19"]
        if hits and port_symbols.UNNAMED.match(next(n for i, n, _, _ in funcs if i == hits[0])):
            new[hits[0]] = "GXSetVtxDesc"
    if "AIResetStreamSampleCount" in by_name:  # ai.c: AIRegisterStreamCallback (a twin of AIRegisterDMACallback) comes
        # before it, sometimes AIGetStreamSampleCount between; AISetStreamTrigger (lis; stw; blr) right after
        k = next(j for j, f in enumerate(funcs) if f[1] == "AIResetStreamSampleCount")
        for j in (k - 1, k - 2):
            if "AIRegisterStreamCallback" not in by_name and funcs[j][3] == 0x44 and port_symbols.UNNAMED.match(funcs[j][1]):
                new[funcs[j][0]] = "AIRegisterStreamCallback"
                break
        w = read(funcs[k + 1][2], 12)
        if "AISetStreamTrigger" not in by_name and w and struct.unpack(">3I", w) == (0x3C80CC00, 0x90646C0C, BLR):
            new[funcs[k + 1][0]] = "AISetStreamTrigger"
    if "__ARHandler" in by_name and "ARGetSize" not in by_name:  # ar.c: ..., ARGetBaseAddress, ARGetSize, __ARHandler
        k = next(j for j, f in enumerate(funcs) if f[1] == "__ARHandler")
        for j, name in ((k - 1, "ARGetSize"), (k - 2, "ARGetBaseAddress")):
            if j >= 0 and funcs[j][3] == 8 and port_symbols.UNNAMED.match(funcs[j][1]) and name not in by_name:
                new[funcs[j][0]] = name
    if "CARDSetAttributesAsync" not in by_name and "CARDSetStatusAsync" in by_name:
        st = by_name["CARDSetStatusAsync"]
        hits = [i for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and 0 < a - st < 0x800 and 0xC0 <= s <= 0x140
                and struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3)).count(0x3860FFF6) >= 2]  # li r3,-10
        if len(hits) == 1:
            new[hits[0]] = "CARDSetAttributesAsync"
    if "ARQSetChunkSize" in by_name and "ARQGetChunkSize" not in by_name:  # arq.c: ARQSetChunkSize, ARQGetChunkSize
        k = next(j for j, f in enumerate(funcs) if f[1] == "ARQSetChunkSize")
        st, get = read(funcs[k][2], funcs[k][3] & ~3) or b"", k + 1 < len(funcs) and read(funcs[k + 1][2], 8)
        if get and funcs[k + 1][3] == 8 and port_symbols.UNNAMED.match(funcs[k + 1][1]):
            d = sda_access(struct.unpack(">I", get[:4])[0], 32)
            stw = {(w & 0xFFFF) for w in struct.unpack(f">{len(st) // 4}I", st) if w >> 26 == 36 and (w >> 16) & 31 == 13}
            if d is not None and d in stw and get[4:] == struct.pack(">I", BLR):
                new[funcs[k + 1][0]] = "ARQGetChunkSize"
    if "CARDFastOpen" not in by_name and "CARDOpen" in by_name and "__CARDGetFileNo" in by_name:
        i, _, a, sz = next(f for f in funcs if f[1] == "CARDOpen")
        ws = struct.unpack(f">{sz // 4}I", read(a, sz & ~3) or b"\0" * (sz & ~3))
        if by_name["__CARDGetFileNo"] not in __import__("call_names").calls(read, a, sz) \
                and any(w >> 26 == 11 and w & 0xFFFF == 0x7F for w in ws[:12]):  # cmpwi rX,127
            new[i] = "CARDFastOpen"
    if "GSTaskResume" not in by_name:
        word_set = lambda a, s: set(struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3)))  # noqa: E731
        small = [(i, n, a, s) for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and 0x40 <= s <= 0x100]
        save = {a for i, n, a, s in small if {0x90030000, 0x90430008, 0x93E3007C} <= word_set(a, s)}
        load = {a for i, n, a, s in small if {0x80030000, 0x80430008, 0x83E3007C} <= word_set(a, s)}
        if len(save) == 1 and len(load) == 1:
            both = {save.pop(), load.pop()}
            for i, n, a, s in funcs:
                if port_symbols.UNNAMED.match(n) and s <= 0x100 and 0x80230004 in word_set(a, s) \
                        and both <= set(__import__("call_names").calls(read, a, s)):
                    new[i] = "GSTaskResume" if 0x4E800420 in word_set(a, s) else "GSTaskYield"
    if "GXInitTexObjWrapMode" not in by_name:  # GXTexture.c
        wrap = struct.pack(">7I", 0x80030000, 0x508007BE, 0x90030000, 0x80030000, 0x50A0173A, 0x90030000, BLR)
        hits = [k for k, f in enumerate(funcs) if f[3] == 0x1C and port_symbols.UNNAMED.match(f[1]) and read(f[2], 0x1C) == wrap]
        if len(hits) == 1:
            k = hits[0]
            new[funcs[k][0]] = "GXInitTexObjWrapMode"
            if k + 1 < len(funcs) and funcs[k + 1][3] == 8 and port_symbols.UNNAMED.match(funcs[k + 1][1]) \
                    and "GXInitTexObjTlut" not in by_name and read(funcs[k + 1][2], 8) == struct.pack(">2I", 0x90830018, BLR):
                new[funcs[k + 1][0]] = "GXInitTexObjTlut"
    if "__setjmp" not in by_name and "__longjmp" not in by_name:
        head = lambda a: struct.unpack(">5I", read(a, 20) or b"\0" * 20)  # noqa: E731
        jmp = {(0x7CA802A6, 0x7CC00026, 0x90A30000, 0x90C30004, 0x90230008): "__setjmp",
               (0x80A30000, 0x80C30004, 0x7CA803A6, 0x7CCFF120, 0x80230008): "__longjmp"}
        hits = [(i, jmp[head(a)]) for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and s >= 20 and head(a) in jmp]
        if sorted(h[1] for h in hits) == ["__longjmp", "__setjmp"]:
            new.update(hits)
    # DVDCancelAll unnamed (Doshin): the function after cbForCancelSync that calls DVDCancelAsync. Translated, it
    # waits for the drive's cancel callback, which the host's instant reads never send
    if "DVDCancelAll" not in by_name and "cbForCancelSync" in by_name and "DVDCancelAsync" in by_name:
        k = next(k for k, f in enumerate(funcs) if f[2] == by_name["cbForCancelSync"])
        if k + 1 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) \
                and by_name["DVDCancelAsync"] in __import__("call_names").calls(read, *funcs[k + 1][2:4]):
            new[funcs[k + 1][0]] = "DVDCancelAll"
    vp, jitter = by_name.get("GXSetViewport"), by_name.get("GXSetViewportJitter")
    if vp and jitter:
        i, _, a, s = next(f for f in funcs if f[2] == vp)
        if abs(a - jitter) > 0x1000 and jitter not in __import__("call_names").calls(read, a, s):  # later SDKs: its own code, next to it
            new[i] = f"fn_{a:08X}"
    elif jitter:  # unnamed: the small function right after GXSetViewportJitter that calls what it calls (__GXSetViewport)
        k = next(k for k, f in enumerate(funcs) if f[2] == jitter)
        calls = __import__("call_names").calls
        if k + 1 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) and funcs[k + 1][3] <= 0x60 \
                and set(calls(read, *funcs[k][2:4])) & set(calls(read, *funcs[k + 1][2:4])):
            new[funcs[k + 1][0]] = "GXSetViewport"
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
    read = port_symbols.dol_reader(open(sys.argv[1], "rb").read())
    out, n = name_functions(read, lines)
    for _ in range(3):  # a name found here may anchor another
        out, more = name_functions(read, out)
        n += more
    open(sys.argv[3], "w", encoding="utf-8").write("\n".join(out) + "\n")
    print(f"{n} OS functions named")
