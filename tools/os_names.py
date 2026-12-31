"""Name the few OS functions the runtime calls by name that signatures and calls cannot tell apart.

- OSGetArenaHi, OSGetArenaLo, OSSetArenaHi, OSSetArenaLo: four 8-byte functions in that order (OSArena.c),
  lwz r3,d(r13) / blr twice then stw r3,d(r13) / blr twice on the same two variables. Identical code apart
  from the offsets, so the signature database gives them no name.
- OSInit: the unnamed function that calls __OSInterruptInit and OSInitAlarm (Melee, Luigi's Mansion).
- DSPCheckMailToDSP, DSPCheckMailFromDSP: the two 16-byte functions right before DSPReadMailFromDSP.
- JAudio1_DSPSendCommands: the unnamed function that only waits for the mailbox and posts each word;
  JAudio1_DspBootTask: what DspBoot calls before waiting for, reading and checking a mail (our names).
- AIGetDMALength: the unnamed 16-byte function right after AIGetDMAStartAddr.
- GXPeekARGB, GXPeekZ: by their code, whatever their name: they differ by one bit (F-Zero GX, Paper Mario).
- GXBeginDisplayList: the unnamed function right before GXEndDisplayList.
- GXSetCPUFifo: the unnamed function between GXInitFifoLimits and GXSetGPFifo.
- GXRedirectWriteGatherPipe, GXRestoreWriteGatherPipe: the two unnamed functions after GXGetGPFifo (Metroid Prime).
- GXInit: the unnamed function that calls __GXInitGX (or else __GXPEInit).
- ARGetBaseAddress, ARGetSize: the two 8-byte functions right before __ARHandler (Metroid Prime).
  In games that leave other functions in between, ARGetSize is the one that reads a variable right after ARGetBaseAddress
  (Call of Duty: Finest Hour).
- VMInit: the unnamed function that calls VMBASEInit (Call of Duty: Finest Hour: translated, it set the MMU up).
- GXGetFifoPtrs: by its last words (Call of Duty 2: translated, it read the write pointer in the console's registers,
  the breakpoint never matched and the game waited for ever for its first frame).
- OSReport: emptied, the function that OSInit calls again and again (Chibi-Robo).
- __OSReadROM:the unnamed function that starts with DCInvalidateRange and waits for an EXIDma (the fonts).
- GSTaskResume, GSTaskYield: Genius Sonority's tasks (Pokemon XD; our names), the two unnamed functions that call both
  the save (stw r0,0(r3) .. stw r31,124(r3)) and the restore (lwz) of a task's registers and take r1 from +4: the
  one that leaves by bctr resumes, the other yields (runtime/games/gs_task.c).
- GXReadBoundingBox: the unnamed function that stores the pixel engine's halfwords +16, +20, +18, +22 (Paper Mario).
- __OSShutdownDevices: the unnamed function that calls __OSStopAudioSystem and __PADDisableRecalibration, OSExec's way
  out (Sonic Gems); TGCBoot: the unnamed function of 0x68 bytes that counts its second parameter's strings, within
  0x400 bytes after the check of a TGC's first word (Zelda Collector's Edition; our name).
- StackTaskSwitch, StackTaskLeave: a game's own coroutines that come back by blr (DBZ Sagas; our names): the first saves the
  registers on its stack, ends on stw r1,4(r4) and runs on into the second, which takes r1 from 4(r3) (runtime/longjmp.c).
- CARDSetAttributesAsync: the unnamed function after CARDSetStatusAsync that answers CARD_RESULT_NOPERM (-10)
  twice (CARDAttributes.c; Budokai): its translated copy reads a card control block the native card never mounts.
- ARQGetChunkSize: the unnamed 8-byte function right after ARQSetChunkSize, reading the variable it sets (Pokemon XD:
  translated, it read the variable the native ARQInit never set, and its file system divided by 0 and never started).
  Without ARQSetChunkSize, the one after ARQInit that reads what ARQInit sets to 4096 (Pokemon Colosseum: a buffer of 0
  bytes to load its samples through, so no sound group was ever pushed: no music, no effect).
- CARDFastOpen: a function named CARDOpen that does not call __CARDGetFileNo but checks its second parameter as a
  file number (cmpwi 127) is CARDFastOpen (Pokemon XD: the native CARDOpen got a NULL name and Aurora threw).
- CARDGetAttributes, CARDSetAttributesAsync: as older SDKs wrote them, on a private copy of the directory entry on the
  stack (Pokemon Colosseum): found by their code, whatever their name (likeness called the first one
  CARDSetStatus). Translated, the second answered -128 on a card never mounted there, and the new save was given up.
- HSD_VICopyXFBAsync: HAL's library outside Melee (Pokemon Colosseum, Kirby Air Ride): the small function that starts by
  waiting for a retrace, calls a neighbour that copies the EFB out in up to three pieces, and ends on a draw done.
  natives_vi.c shows such a game's image at its copy; without the name, a later retrace showed the next one half drawn.
- CARDProbe, CARDGetResultCode, CARDFastOpen, CARDFastDeleteAsync, CARDRenameAsync: the unnamed functions near the card
  library with their code. Translated, they read a card the natives never mounted there: "no card" (Luigi's Mansion),
  "may have been removed" (Paper Mario), "could not be created" (Melee), "insufficient free space" (Crazy Taxi).
- CARDFastDelete, CARDFastDeleteAsync: functions named CARDDelete(Async) that check a file number (cmpwi 127), or call
  the one that does (Bomberman Land 2 overwriting its save: file number 0 was taken as a NULL name).
- GXInitTexObjWrapMode, GXInitTexObjTlut: the unnamed 0x1C-byte function that puts r4 and r5 in bits 0-1 and 2-3 of
  the object's first word, and the 8-byte `stw r4,0x18(r3)` right after it (Pokemon XD: translated, they wrote over
  the native object's tag and its text and logos were drawn with a blank texture).
- __setjmp, __longjmp: unnamed copies of the C library's (Kirby Air Ride's HSD): mflr r5 / mfcr r6 / stw r5,0(r3) /
  stw r6,4(r3) / stw r1,8(r3), and lwz r5,0(r3) / lwz r6,4(r3) / mtlr r5 / mtcrf / lwz r1,8(r3). Translated as
  plain code, longjmp came back to its caller on the setjmp's stack (runtime/natives_setjmp.c). SN Systems' too (Call of
  Duty 2, which then ended in its own abort at each mission's start).
- not GXSetViewport: a function named so, away from GXSetViewportJitter and not calling it, loses the name; then
  GXSetViewport is the small unnamed function right after GXSetViewportJitter calling what it calls (__GXSetViewport). AXInit has the same
  code (li r3,n / bl AXInitEx), and Harry Potter's got the name: the native drew instead and AX never started, so its
  films waited forever for their sound; its own GXSetViewport, translated, left GXGetViewportv at 640x480 and its
  subtitles and black bars were drawn 48 lines too high.
- GXSetZScaleOffset: the small function that writes XF 0x101C and 0x101F, whatever its name (Sonic The Fighters, Four
  Swords: likeness called it GXGetViewportv, whose native wrote six floats over the display list r3 still pointed at).
- not SIProbe, OSCreateAlarm, OSLink, OSGetThreadPriority, OSGetSaveRegion: code so plain that games have it too (NEAR
  below). Away from every function of its SDK file, such a name goes, to the same code beside them if it is there
  (Sunshine's map was loaded by SIProbe's native, its file select had no wall; Pac-Man World 3's own getter answered a
  thread's priority).
- GXSetTevColor, not GXSetTevKColor, and the other neighbours of one size that the shipped lists (size_names.py) cannot
  tell apart when a game leaves one of them out: TWINS below, by what each one alone does (Capcom vs. SNK 2: its texts, stages
  and portraits were black). GXGetCurrentGXThread, GXGetCPUFifo, GXGetGPFifo: by the variables they read, side by side.

python os_names.py main.dol symbols.txt out_symbols.txt
"""
import re
import struct
import sys

import port_symbols

BLR = 0x4E800020
AI_EXACT = {struct.pack(f">{len(ws)}I", *ws): n for n, ws in [
    ("AIResetStreamSampleCount", (0x3C60CC00, 0x80036C00, 0x540006F2, 0x60000020, 0x90036C00, BLR)),
    ("AISetStreamTrigger", (0x3C80CC00, 0x90646C0C, BLR)),
    ("AIGetStreamSampleCount", (0x3C60CC00, 0x80636C08, BLR)),
    ("AIGetStreamSampleCount", (0x3C60CC00, 0x38636C00, 0x80630008, BLR)),  # Crazy Taxi's compiler
    ("AIGetStreamPlayState", (0x3C60CC00, 0x80036C00, 0x540307FE, BLR)),
    ("AIGetDSPSampleRate", (0x3C60CC00, 0x80036C00, 0x5400D7FE, 0x68030001, BLR)),
    ("AIGetStreamSampleRate", (0x3C60CC00, 0x80036C00, 0x5403FFFE, BLR)),
    ("AIGetStreamVolLeft", (0x3C60CC00, 0x80036C04, 0x5403063E, BLR)),
    ("AIGetStreamVolRight", (0x3C60CC00, 0x80036C04, 0x5403C63E, BLR)),
]}
# (name, smallest, largest size) in the order of their source file
SDK_ORDER = [
    [("GXInitFifoLimits", 0, 0x10), ("GXSetCPUFifo", 0xE0, 0x120), ("GXSetGPFifo", 0x140, 0x190)],
    [("SetInterruptMask", 0, 0x400), ("__OSMaskInterrupts", 0x60, 0xB0), ("__OSUnmaskInterrupts", 0x60, 0xB0),
     ("__OSDispatchInterrupt", 0x200, 0x400), ("ExternalInterruptHandler", 0x30, 0x60)],
    [("OSInitMessageQueue", 0, 0x80), ("OSSendMessage", 0xA0, 0x100), ("OSReceiveMessage", 0xB0, 0x110),
     ("OSJamMessage", 0xA0, 0x100)],
    [("OSInitMutex", 0, 0x50), ("OSLockMutex", 0xC0, 0x100), ("OSUnlockMutex", 0xA0, 0xE0),
     ("__OSUnlockAllMutex", 0x50, 0x90), ("OSTryLockMutex", 0xA0, 0xE0), ("OSInitCond", 0x10, 0x30),
     ("OSWaitCond", 0xB0, 0x110), ("OSSignalCond", 0x10, 0x30)],
    # GXAttr.c: the list forms follow their one-attribute forms (Metroid Prime: left translated, its vertex format
    # never reached the renderer)
    [("GXSetVtxDesc", 0, 0x400), ("GXSetVtxDescv", 0x300, 0x400)],
    [("GXSetVtxAttrFmt", 0, 0x400), ("GXSetVtxAttrFmtv", 0x300, 0x400)],
]
DVD_COMMANDS = {1: "DVDReadAbsAsyncPrio", 2: "DVDSeekAbsAsyncPrio", 4: "DVDReadAbsAsyncForBS", 5: "DVDReadDiskID", 6: "DVDPrepareStreamAbsAsync",
                7: "DVDCancelStreamAsync", 8: "DVDStopStreamAtEndAsync", 9: "DVDGetStreamErrorStatusAsync",
                10: "DVDGetStreamPlayAddrAsync", 14: "DVDInquiryAsync"}
# the forms that sleep until the answer (Street Hoops froze at its title in DVDStopStreamAtEnd)
DVD_WAITS = {7: "DVDCancelStream", 8: "DVDStopStreamAtEnd", 9: "DVDGetStreamErrorStatus", 10: "DVDGetStreamPlayAddr"}


def _facts(words):
    """What the instructions do, whatever their registers: opcode and constant (rlwinm, rlwimi: shift and mask; 31: its operation)."""
    out = {}
    for w in words:
        op = w >> 26
        k = w & (0xFC00FFFE if op in (20, 21) else 0xFC0007FE if op in (19, 31, 59, 63) else 0xFC00FFFF)
        out[k] = out.get(k, 0) + 1
    return out


def _has(*sets):
    """all the facts of one of the sets"""
    return lambda f: any(all(k in f for k in (s if isinstance(s, tuple) else (s,))) for s in sets)


_FIFO = 0x98008000  # stb rX, -0x8000(rY): a command to the graphics processor
_LWZ, _LHZ, _LBZ, _LHA, _ADDI, _ORI = (n << 26 for n in (32, 40, 34, 42, 14, 24))
_CACHE = {"dcbst": 0x7C00006C, "dcbf": 0x7C0000AC, "dcbi": 0x7C0003AC, "dcbz": 0x7C0007EC}
_SC = 0x44000002
# functions of one library file, of one size in some of its versions: name -> what its code has and the others' lack
TWINS = [
    {"GXSetTevColor": lambda f: f.get(_FIFO) == 4 and (0x5000463E in f or any(k >> 26 == 34 for k in f)),
     "GXSetTevColorS10": lambda f: f.get(_FIFO) == 4 and not any(k >> 26 == 34 for k in f) and (0x5000857E in f or any(k >> 26 == 42 for k in f)),
     "GXSetTevKColor": lambda f: f.get(_FIFO) == 2 and (0x64000080 in f or 0x5000A216 in f)},
    {"GXSetTevColorIn": _has((_ADDI | 0x130, 0x54006026), (_LWZ | 0x130, 0x50006426)),
     "GXSetTevAlphaIn": _has((_ADDI | 0x170, 0x54006824), (_LWZ | 0x170, 0x50006C24)),
     "GXSetTevColorOp": _has((_ADDI | 0x130, 0x5000935A), (_LWZ | 0x130, 0x5000935A)),
     "GXSetTevAlphaOp": _has((_ADDI | 0x170, 0x5000935A), (_LWZ | 0x170, 0x5000935A))},
    {"GXSetTevKColorSel": _has((_ADDI | 0x1B0, 0x54007022), (_ADDI | 0x1B0, 0x50007362)),
     "GXSetTevKAlphaSel": _has((_ADDI | 0x1B0, 0x54009818), (_ADDI | 0x1B0, 0x50009A18))},
    {"GXSetColorUpdate": _has((0x54001D78, _LWZ | 0x1D0), (0x50001F38, _LWZ | 0x1D0)),
     "GXSetAlphaUpdate": _has((0x54002536, _LWZ | 0x1D0), (0x500026F6, _LWZ | 0x1D0)),
     "GXSetDither": _has((0x540015BA, _LWZ | 0x1D0), (0x5000177A, _LWZ | 0x1D0)),
     "GXSetZCompLoc": _has((0x540034B2, _LWZ | 0x1DC), (0x50003672, _LWZ | 0x1DC))},
    {"GXSetChanAmbColor": _has((_LWZ | 0xA8, _LWZ | 0xAC)), "GXSetChanMatColor": _has((_LWZ | 0xB0, _LWZ | 0xB4))},
    {"GXPixModeSync": _has((_LWZ | 0x1DC, _FIFO)), "GXTexModeSync": _has((0x3C006300, _FIFO))},
    {"GXGetTexObjWidth": _has((_LWZ | 8, 0x540005BE)), "GXGetTexObjHeight": _has((_LWZ | 8, 0x5400B5BE)),
     "GXInitLightPos": _has((0xD0000028, 0xD000002C, 0xD0000030)),
     "GXInitLightAttnA": _has((0xD0000010, 0xD0000014, 0xD0000018)), "GXInitLightAttnK": _has((0xD000001C, 0xD0000020, 0xD0000024))},
    {"GXInitLightDir": _has((0xD0000034, 0xD0000038, 0xD000003C)), "GXGetLightAttnK": _has((0xC000001C, 0xC0000020, 0xC0000024))},
    {"GXSetTevDirect": lambda f: _ADDI in f and _ADDI | 6 not in f, "GXSetTevIndRepeat": _has((_ADDI | 6, _ADDI | 1))},
    # bits of the console's settings: progressive scan, European 60 Hz, stereo
    {"OSGetProgressiveMode": _has((_LBZ | 0x13, 0x5400CFFE)), "OSGetEuRgb60Mode": _has((_LBZ | 0x11, 0x5400D7FE))},
    {"OSSetProgressiveMode": _has((_LBZ | 0x13, 0x54003E30)), "OSSetEuRgb60Mode": _has((_LBZ | 0x11, 0x54003672)),
     "OSSetSoundMode": _has((_LBZ | 0x13, 0x5400177A))},
    {"OSFillFPUContext": _has((0xD8000090, 0xD8000098, 0x60002000)), "OSPanic": lambda f: any(k >> 26 == 18 and k & 1 for k in f)},
    {"DSPCheckMailToDSP": _has(_LHZ | 0x5000), "DSPCheckMailFromDSP": _has(_LHZ | 0x5004)},
    {"GXGetTexObjFmt": _has(_LWZ | 0x14), "GXGetTexObjTlut": _has(_LWZ | 0x18)},
    {"GXGetTexObjWrapS": _has((_LWZ, 0x540007BE)), "GXGetTexObjWrapT": _has((_LWZ, 0x5400F7BE))},
    {"DCFlushRange": _has((_CACHE["dcbf"], _SC)), "DCStoreRange": _has((_CACHE["dcbst"], _SC)),
     "DCFlushRangeNoSync": lambda f: _CACHE["dcbf"] in f and _SC not in f,
     "DCStoreRangeNoSync": lambda f: _CACHE["dcbst"] in f and _SC not in f,
     "DCInvalidateRange": _has(_CACHE["dcbi"]), "DCZeroRange": _has(_CACHE["dcbz"])},
    {"LCLoadBlocks": _has(_ORI | 0x12), "LCStoreBlocks": _has(_ORI | 2)},
    {"AIStartDMA": _has((_ORI | 0x8000, _LHZ | 0x36), (_ORI | 0x8000, _LHZ | 0x5036)),
     "AIStopDMA": _has((0x5400045E, _LHZ | 0x36), (0x5400045E, _LHZ | 0x5036))},
    {"CARDGetSectorSize": _has((_LWZ | 0x0C, _LWZ | 0x10)), "CARDGetMemSize": _has((_LHZ | 8, _LWZ | 0x10))},
]


def twins(read, funcs, new):
    """The names of TWINS, each on the code that does it: {line index: name} added to new."""
    names, wanted = {i: new.get(i, n) for i, n, _, _ in funcs}, {}
    addr = {i: a for i, _, a, _ in funcs}

    def words(a, s):
        code = read(a, s & ~3) or b""
        return struct.unpack(f">{len(code) // 4}I", code[:len(code) & ~3])
    for family in TWINS:
        for i, _, a, s in funcs:
            if names[i] in family:
                facts = _facts(words(a, s))
                if family[names[i]](facts):
                    wanted.setdefault(names[i], []).insert(0, i)  # its own: before those that would take it
                else:
                    others = [n for n, test in family.items() if test(facts)]
                    if len(others) == 1:
                        wanted.setdefault(others[0], []).append(i)
    # an unnamed one between two named functions of the same library, whose code only one of its family has (CvS2's
    # GXSetTevColor, once the wrong name is gone)
    given = set(names.values()) | set(wanted)
    prefix = lambda k: m[0] if 0 <= k < len(funcs) and (m := re.match(r"GX|DC|LC|AI|CARD|OS|DSP", names[funcs[k][0]])) else None  # noqa: E731
    for k, (i, _, a, s) in enumerate(funcs):
        if port_symbols.UNNAMED.match(names[i]) and 8 < s <= 0x200 and prefix(k - 1) and prefix(k - 1) == prefix(k + 1):
            facts = _facts(words(a, s))
            hits = [n for family in TWINS for n, test in family.items() if n.startswith(prefix(k - 1)) and test(facts)]
            if len(hits) == 1 and hits[0] not in given and hits[0] not in ("OSPanic", "GXSetTevDirect"):  # any code passes those two
                wanted[hits[0]] = [i]
    # GXFifo.c ends on three getters of three variables side by side, CPU FIFO, GP FIFO, thread, the thread's first:
    # with one left out, two in a row still tell which
    getter = {}  # position: (register, offset) of `lwz r3,d(r13 or r2); blr`
    for k, (i, _, a, s) in enumerate(funcs):
        w = words(a, 8) if s == 8 else ()
        if len(w) == 2 and w[1] == BLR and w[0] & 0xFFE00000 == 0x80600000 and (w[0] >> 16) & 31 in (2, 13):
            getter[k] = (w[0] >> 16) & 31, ((w[0] & 0xFFFF) ^ 0x8000) - 0x8000
    fifo = ("GXGetCurrentGXThread", "GXGetCPUFifo", "GXGetGPFifo")
    at = {names[i]: (k, a, s) for k, (i, _, a, s) in enumerate(funcs)}
    thread = None
    if "GXSetCurrentGXThread" in at:
        kept = {((w >> 16) & 31, ((w & 0xFFFF) ^ 0x8000) - 0x8000) for w in words(*at["GXSetCurrentGXThread"][1:]) if w >> 26 == 36 and (w >> 16) & 31 in (2, 13)}
        thread = kept.pop() if len(kept) == 1 else None
    for k in sorted({at[n][0] for n in fifo if n in at} & set(getter)):
        r, d = getter[k]
        if thread:
            name = {0: fifo[0], -8: fifo[1], -4: fifo[2]}.get(d - thread[1]) if r == thread[0] else None
        else:
            before, after = getter.get(k - 1), getter.get(k + 1)
            step = after[1] - d if after and after[0] == r else None
            back = d - before[1] if before and before[0] == r else None
            name = fifo[0] if step in (-8, -4) else fifo[1] if step == 4 or back == -8 else fifo[2] if back in (4, -4) else None
        if name:
            i = funcs[k][0]
            wanted[name] = [i] + wanted.get(name, []) if names[i] == name else wanted.get(name, []) + [i]
    for name, places in wanted.items():
        for j, i in enumerate(places):
            if j == 0 and names[i] != name:
                new[i] = name
            elif j:
                new[i] = f"fn_{addr[i]:08X}"
    for i, n in names.items():  # one that kept such a name with code no test knows, when its true holder is found
        if n in wanted and i not in wanted[n]:
            new[i] = new.get(i) if new.get(i) not in (None, n) else f"fn_{addr[i]:08X}"


def sda_access(word, op):
    """offset d of `lwz/stw r3, d(r13)` (op 32 / 36), else None"""
    if word >> 26 != op or (word >> 21) & 31 != 3 or (word >> 16) & 31 != 13:
        return None
    return word & 0xFFFF


def calls_of(read, funcs):
    return [__import__("call_names").calls(read, a, s) for _, n, a, s in funcs if port_symbols.UNNAMED.match(n)]


def musyx_names(read, funcs, by_name, new):
    """MusyX's API left unnamed, or misnamed, by what each function calls and its place in its source file. The host
    library replaces the guest's whole: one function left translated calls the allocator sndSetHooks never stored."""
    if "sndPushGroup" not in by_name:
        return
    calls = __import__("call_names").calls
    names = [new.get(i, n) for i, n, _, _ in funcs]
    at = {n: k for k, n in enumerate(names)}
    addr = {f[2]: k for k, f in enumerate(funcs)}
    words = lambda k: struct.unpack(f">{funcs[k][3] // 4}I", read(funcs[k][2], funcs[k][3] & ~3) or b"\0" * (funcs[k][3] & ~3))  # noqa: E731
    called = lambda k: [names[addr[t]] if t in addr else "" for t in calls(read, funcs[k][2], funcs[k][3])]  # noqa: E731
    unnamed = lambda k: port_symbols.UNNAMED.match(names[k])  # noqa: E731

    def put(k, name):
        if name in at:
            return
        at.pop(names[k], None)
        by_name.pop(names[k], None)
        new[funcs[k][0]] = names[k] = name
        at[name], by_name[name] = k, funcs[k][2]

    # the two reverbs' callbacks are the same code but for the place of the "off" flag they read: Super Monkey Ball 1 and
    # 2 have only ReverbHI, named ReverbSTD by likeness, and its settings were then read, and freed, as the other's
    for k in [at[n] for n in ("sndAuxCallbackReverbSTD", "sndAuxCallbackReverbHI") if n in at]:
        for fx, flag in (("ReverbSTD", 0x13C), ("ReverbHI", 0x1C4)):
            if 0x88050000 | flag in words(k):  # lbz r0, flag(r5)
                put(k, "sndAuxCallback" + fx)

    # an effect's file: its callback, UpdateSettings (stores its "off" flag twice), Prepare (once), Shutdown (only frees).
    # Their code is that of other small functions: Shutdown was DVDClose in Wario World, "Finished" in Puzzle Collection
    for fx, flag in (("ReverbSTD", 0x13C), ("ReverbHI", 0x1C4), ("Chorus", 0)):
        first = at.get("sndAuxCallback" + fx, len(funcs)) + 1
        found = []
        for k in range(first, min(first + 3, len(funcs))):
            to = called(k)
            if not flag:
                part = "Prepare" if "salMalloc" in to else "Shutdown" if to == ["salFree"] else \
                    "UpdateSettings" if k == first and not to and 0x90 <= funcs[k][3] <= 0xA0 else None
            elif len(to) != 1:
                break
            else:
                part = {1: "Prepare", 2: "UpdateSettings"}.get(sum(w & 0xFC00FFFF == 0x98000000 | flag for w in words(k)),
                                                               "Shutdown" if funcs[k][3] == 0x24 else None)
            if part and names[k] != f"sndAuxCallback{part}{fx}":
                found.append((k, f"sndAuxCallback{part}{fx}"))
        for _, name in found:  # held by its neighbour
            if name in at:
                k = at.pop(name)
                new[funcs[k][0]] = names[k] = f"fn_{funcs[k][2]:08X}"
        for k, name in found:
            put(k, name)

    for k in range(1, len(funcs) - 1):
        size, prev, nxt = funcs[k][3], names[k - 1], names[k + 1]
        if size == 0x14 and prev in ("sndInit", "sndQuit"):  # lis, addi, stb r3,maxMusic, stb r4,maxSFX, blr
            w = words(k)
            if w[2] >> 21 == 0x98600000 >> 21 and w[3] == w[2] + 0x200001 and w[4] == BLR:
                put(k, "sndSetMaxVoices")
        elif not unnamed(k):
            continue
        elif prev == "sndPushGroup" and 0x100 <= size <= 0x380:
            put(k, "sndPopGroup")
        elif prev == "sndSilence" and 0x90 <= size <= 0xA0:
            put(k, "sndIsIdle")
        elif prev == "sndMasterVolume" and nxt == "sndSetAuxProcessingCallbacks" and 0x70 <= size <= 0x100:
            put(k, "sndOutputMode")
        elif nxt == "sndFXCtrl14" and "synthFXSetCtrl" in called(k):
            put(k, "sndFXCtrl")
        elif size in (0x2C, 0x30) and 0 < at.get("sndSeqStop", 0) - k < 6 and called(k) == ["seqGetPrivateId"]:
            put(k, "sndSeqGetValid")
        elif size <= 0x2C and prev == "sndUpdateEmitter" and (0x80030010, 0x540003DE) in zip(words(k), words(k)[1:]):  # flags & 0x10000
            put(k, "sndCheckEmitter")
        elif size <= 0x30 and prev == "sndAddListenerEx" and called(k) == [prev]:
            put(k, "sndAddListener")
        elif size <= 0x30 and prev == "sndAuxCallbackUpdateSettingsDelay" and called(k) == [prev]:
            put(k, "sndAuxCallbackPrepareDelay")

    # stream.c after sndStreamAllocLength, by what is done to the voice: the older build's functions, a third of the
    # size of the references', are like none of theirs
    k = at.get("sndStreamAllocLength", len(funcs)) + 1
    while k < len(funcs) and (unnamed(k) or names[k].startswith("sndStream")):
        if unnamed(k):
            to, w = called(k), words(k)
            if "hwSetVolume" in to:  # Ex alone has a sixth parameter, r8, saved at once
                put(k, "sndStreamMixParameterEx" if any(x & 0xFC1FFFFF == 0x38080000 for x in w[:24]) else "sndStreamMixParameter")
            elif "hwSetPitch" in to:
                put(k, "sndStreamFrq")
            elif "voiceBlock" in to:
                put(k, "sndStreamActivate")
            elif "voiceUnblock" in to:
                put(k, "sndStreamDeactivate")
            elif "sndStreamDeactivate" in to:
                put(k, "sndStreamFree")
            elif sum(x >> 26 == 44 for x in w) >= 16:  # the 16 coefficients
                put(k, "sndStreamADPCMParameter")
        k += 1


NEAR = {  # a plain function: others of its SDK file, one of them within 0x1800 bytes in the 82 programs built
    "SIProbe": ("SIGetType", "SITransfer", "SIInit", "SIGetTypeAsync", "SISetXY"),
    "OSCreateAlarm": ("OSSetAlarm", "OSCancelAlarm", "OSSetPeriodicAlarm", "OSSetAbsAlarm", "__OSInitAlarm", "OSInitAlarm", "InsertAlarm"),
    "OSLink": ("OSUnlink", "OSSetStringTable", "__OSModuleInit", "OSLinkFixed"),
    "OSGetThreadPriority": ("OSSetThreadPriority", "OSCreateThread", "OSResumeThread", "OSSuspendThread"),
    "OSGetSaveRegion": ("OSSetSaveRegion", "OSResetSystem", "OSGetResetCode", "OSReboot", "__OSReboot"),
}


def misplaced(read, funcs, by_name, new):
    def shape(a, s):  # the code, its calls aside
        return [w & 0xFC000003 if w >> 26 == 18 else w for (w,) in struct.iter_unpack(">I", (read(a, s) or b"")[:s & ~3])]
    for name, mates in NEAR.items():
        held, near = by_name.get(name), [by_name[m] for m in mates if m in by_name]
        if held is None or not near or min(abs(held - m) for m in near) < 0x1800:
            continue
        i, _, _, size = next(f for f in funcs if f[2] == held)
        new[i] = f"fn_{held:08X}"
        twins = [k for k, n, a, s in funcs if s == size and port_symbols.UNNAMED.match(n) and k not in new
                 and min(abs(a - m) for m in near) < 0x1800 and shape(a, s) == shape(held, size)]
        if len(twins) == 1:
            new[twins[0]] = name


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
    # AI.c register accessors by their exact code. Some are dead-stripped from the reference games, and the 2016
    # signature database calls AISetStreamTrigger "SetTRKConnected": a wrong name goes too (Ace Golf's DTK init
    # reached the AICR translated and stopped)
    for i, n, a, s in funcs:
        code = read(a, s & ~3) or b""
        name = AI_EXACT.get(code)
        held = by_name.get(name)
        if not name or n == name or (held is not None and read(held, len(code)) == code):
            continue
        if held is not None:  # the name sits on other code: it goes
            k, _, b, _ = next(f for f in funcs if f[2] == held)
            new[k] = f"fn_{b:08X}"
        new[i] = name
        by_name[name] = a
    # GXMisc.c: GXSetDrawDoneCallback, the unnamed callback swap (interrupts off) right before GXFinishInterruptHandler.
    # Translated, it kept the game's callback where the native draw done never looks (Bomberman Jetters waited for it
    # after its first image, forever)
    fin = by_name.get("GXFinishInterruptHandler")
    if fin and "GXSetDrawDoneCallback" not in by_name:
        for i, n, a, s in funcs:
            if port_symbols.UNNAMED.match(n) and a + s == fin and s <= 0x60 \
                    and by_name.get("OSDisableInterrupts") in __import__("call_names").calls(read, a, s):
                new[i] = "GXSetDrawDoneCallback"
    # OSLink/OSUnlink unnamed (Mario Party 5's later SDK: OSLink(m, bss) is Link(m, bss, 0), OSLinkFixed passes 1):
    # Link is what calls OSNotifyLink, OSUnlink what calls OSNotifyUnlink. Unnamed, no REL was ever seen linked
    cn = __import__("call_names")
    if ("OSLink" not in by_name or "OSLinkFixed" not in by_name) and "OSNotifyLink" in by_name \
            and "OSNotifyUnlink" in by_name:
        unnamed = [(i, a, s) for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and s <= 0x400]
        link = [(i, a) for i, a, s in unnamed if by_name["OSNotifyLink"] in cn.calls(read, a, s)]
        unlink = [(i, a) for i, a, s in unnamed if by_name["OSNotifyUnlink"] in cn.calls(read, a, s)]
        if len(link) == 1:
            wrappers = {}
            for i, a, s in unnamed:  # OSLinkFixed first checks the module's version: up to 0x3C (Crash Nitro Kart)
                ws = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
                li5 = [w & 0xFFFF for w in ws if w >> 16 == 0x38A0]  # li r5,n
                if s <= 0x48 and cn.calls(read, a, s) == [link[0][1]] and len(li5) == 1 and li5[0] in (0, 1):
                    wrappers.setdefault(("OSLink", "OSLinkFixed")[li5[0]], []).append(i)
            for name, found in wrappers.items():
                if len(found) == 1 and name not in by_name:
                    new[found[0]] = name
            if not wrappers and "OSLink" not in by_name:  # the older SDK: OSLink does the work itself
                new[link[0][0]] = "OSLink"
        if len(unlink) == 1 and "OSUnlink" not in by_name:
            new[unlink[0][0]] = "OSUnlink"
    # Link named, not its wrapper: OSLink(m, bss) is the next function, Link(m, bss, 0), a body so common that a C++
    # constructor of a reference gave it its name (Animal Crossing, whose module was then never seen linked)
    if "Link" in by_name and not {"OSLink", "OSLinkFixed"} & (set(by_name) | set(new.values())):
        k = next(k for k, f in enumerate(funcs) if f[1] == "Link") + 1
        if k < len(funcs) and funcs[k][3] == 0x24 and cn.calls(read, *funcs[k][2:]) == [by_name["Link"]] \
                and b"\x38\xa0\x00\x00" in (read(funcs[k][2], 0x24) or b""):
            new[funcs[k][0]] = "OSLink"
    # a debug SDK's OSCreateThread, which fills the new thread's floating point registers too (Animal Crossing's first
    # program): unnamed, the native OSResumeThread was given a thread it had never seen
    if "OSCreateThread" not in by_name and "OSDisableInterrupts" in by_name and "OSRestoreInterrupts" in by_name:
        off_on = [by_name["OSDisableInterrupts"], by_name["OSRestoreInterrupts"]]
        hits = []
        for i, n, a, s in funcs:
            if port_symbols.UNNAMED.match(n) and 0x100 <= s <= 0x300 and cn.calls(read, a, s)[1:] == off_on:
                ws = struct.unpack(f">{s // 4}I", read(a, s) or b"\0" * s)
                if any(w & 0xFC1FFFFF == 0x3C00DEAE for w in ws) and any(w >> 26 == 14 and w & 0xFFFF == 0xBABE for w in ws):
                    hits.append((i, a))  # 0xDEADBABE at the stack's end
        if len(hits) == 1:
            new[hits[0][0]], by_name["OSCreateThread"] = "OSCreateThread", hits[0][1]
    # OSThread.c and PADSetSamplingRate as an early SDK compiled them (Pac-Man World 2, Crazy Taxi, SSX Tricky): the same
    # sizes as everywhere, other registers, so no signature. Translated, OSResumeThread took the native OSCreateThread's
    # thread from the guest's run queue and loaded its empty context (rfi to 0)
    if "OSCreateThread" in by_name and "OSDisableInterrupts" in by_name \
            and "OSRestoreInterrupts" in by_name:
        off_on = [by_name["OSDisableInterrupts"], by_name["OSRestoreInterrupts"]]
        sizes = {0xE4: "OSExitThread", 0x1BC: "OSCancelThread", 0x140: "OSJoinThread", 0xA0: "OSDetachThread",
                 0x288: "OSResumeThread", 0x170: "OSSuspendThread", 0xEC: "OSSleepThread", 0x104: "OSWakeupThread"}
        for i, n, a, s in funcs:
            at = a - by_name["OSCreateThread"]
            if not port_symbols.UNNAMED.match(n) or not -0x1000 < at < 0x1000 or s not in (0x40, *sizes):
                continue
            ws, bls = struct.unpack(f">{s // 4}I", read(a, s) or b"\0" * s), cn.calls(read, a, s)
            if s == 0x40 and at < 0 and bls == off_on:  # the counter lwz r4,d(r13) / addi r0,r4,1 or -1 / stw r0,d(r13)
                step = {0x38040001: "OSDisableScheduler", 0x3804FFFF: "OSEnableScheduler"}.get(ws[6])
                if step and step not in by_name and ws[5] >> 16 == 0x808D and ws[7] == 0x900D0000 | ws[5] & 0xFFFF:
                    new[i] = step
                    by_name[step] = a
            elif s != 0x40 and at > 0 and bls and [bls[0], bls[-1]] == off_on and sizes[s] not in by_name \
                    and any(w >> 26 in (32, 36, 40, 44) and w & 0xFFFF in (0x2C8, 0x2CC) for w in ws):  # OSThread state, suspend
                new[i] = sizes[s]
                by_name[sizes[s]] = a
    if "SISetSamplingRate" not in by_name and "VIGetTvFormat" in by_name and "SISetXY" in by_name:
        hits = [i for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and s <= 0x140
                and {by_name["VIGetTvFormat"], by_name["SISetXY"]} <= set(cn.calls(read, a, s))]
        if len(hits) == 1:
            new[hits[0]] = "SISetSamplingRate"
    # OSSetThreadPriority/OSGetThreadPriority unnamed after OSWakeupThread (Budokai 2): translated, they moved threads
    # in the guest's run queue behind the native scheduler, and the game's threads never ran
    for k, (i, n, a, s) in enumerate(funcs[:-2]):
        (i1, n1, a1, s1), (i2, n2, a2, s2) = funcs[k + 1], funcs[k + 2]
        if n == "OSWakeupThread" and "OSSetThreadPriority" not in by_name and port_symbols.UNNAMED.match(n1) \
                and (port_symbols.UNNAMED.match(n2) or n2 == "OSGetThreadPriority") and s1 <= 0x100 and read(a2, 8) == bytes.fromhex("806302d44e800020"):
            new[i1], new[i2] = "OSSetThreadPriority", "OSGetThreadPriority"
    # arq.c between ARQInit and ARQSetChunkSize, in source order (Crazy Taxi): translated, ARQPostRequest queued into
    # the queues the native ARQInit never set up, and its callback never came
    if "ARQInit" in by_name and "ARQSetChunkSize" in by_name:
        between = [f for f in funcs if by_name["ARQInit"] < f[2] < by_name["ARQSetChunkSize"]]
        order = ["ARQReset", "ARQPostRequest", "ARQRemoveRequest", "ARQRemoveOwnerRequest", "ARQFlushQueue"]
        if len(between) == 5 and all(port_symbols.UNNAMED.match(n) or n == want for (_, n, _, _), want in zip(between, order)) \
                and not any(want in by_name and by_name[want] != f[2] for f, want in zip(between, order)):
            for (i, n, _, _), want in zip(between, order):
                if n != want:
                    new[i] = want
    # OSMemory.c: OSProtectRange is the one function between MEMIntrruptHandler and Config24MB/RealMode (Metroid Prime 1
    # and 2): translated, it wrote the memory interface's protection registers
    if "OSProtectRange" not in by_name and "MEMIntrruptHandler" in by_name:
        k = next(j for j, f in enumerate(funcs) if f[2] == by_name["MEMIntrruptHandler"])
        if k + 1 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) and 0x80 <= funcs[k + 1][3] <= 0x100 \
                and any(w == 0x3CA0CC00 or (w >> 16 & ~0x3E0) == 0x3C00 and w & 0xFFFF == 0xCC00 for w in struct.unpack(
                    f">{funcs[k + 1][3] // 4}I", read(funcs[k + 1][2], funcs[k + 1][3] & ~3) or b"\0" * (funcs[k + 1][3] & ~3))):
            new[funcs[k + 1][0]] = "OSProtectRange"
    # GXMisc.c's draw syncs unnamed (Mario Power Tennis): GXDrawDone is bl GXSetDrawDone then b GXWaitDrawDone;
    # GXSetDrawSync writes the token BP registers 0x48 and 0x47 (oris rX,rY,0x4800/0x4700) and calls GXFlush, and
    # GXReadDrawSync is the 0xC-byte one after it. Translated, the game's frame queue never saw its token come back
    if "GXWaitDrawDone" in by_name:
        wait = by_name["GXWaitDrawDone"]
        for k, (i, n, a, s) in enumerate(funcs):
            if not port_symbols.UNNAMED.match(n) or s > 0x100:
                continue
            ws = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
            tails = [(a + 4 * j + ((w & 0x3FFFFFC) ^ 0x2000000) - 0x2000000) & 0xFFFFFFFF
                     for j, w in enumerate(ws) if w >> 26 == 18 and w & 3 == 0]
            bls = cn.calls(read, a, s)
            if "GXDrawDone" not in by_name and s <= 0x30 and tails == [wait] and len(bls) == 1:
                new[i] = "GXDrawDone"
                j = next((j for j, f in enumerate(funcs) if f[2] == bls[0]), None)
                if j is not None and port_symbols.UNNAMED.match(funcs[j][1]) and "GXSetDrawDone" not in by_name:
                    new[funcs[j][0]] = "GXSetDrawDone"
            if "GXSetDrawSync" not in by_name and "GXFlush" in by_name and by_name["GXFlush"] in bls \
                    and any(w >> 26 == 25 and w & 0xFFFF == 0x4800 for w in ws) \
                    and any(w >> 26 == 25 and w & 0xFFFF == 0x4700 for w in ws):
                new[i] = "GXSetDrawSync"
                if k + 1 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) and funcs[k + 1][3] == 0xC \
                        and "GXReadDrawSync" not in by_name:
                    new[funcs[k + 1][0]] = "GXReadDrawSync"
    # GXInitFifoBase: calls GXInitFifoLimits and GXInitFifoPtrs (Mario Power Tennis switches FIFOs every frame: with
    # these translated, the runtime never saw the switch)
    if "GXInitFifoLimits" in by_name and "GXInitFifoBase" not in by_name:
        lim = by_name["GXInitFifoLimits"]
        hits = [f for f in funcs if port_symbols.UNNAMED.match(f[1]) and 0x50 <= f[3] <= 0x90
                and lim in cn.calls(read, f[2], f[3])]
        if len(hits) == 1:
            other = [t for t in cn.calls(read, hits[0][2], hits[0][3]) if t != lim]
            new[hits[0][0]] = "GXInitFifoBase"
            by_name["GXInitFifoBase"] = hits[0][2]
            k = next((f for f in funcs if len(other) == 1 and f[2] == other[0]), None)
            if k and port_symbols.UNNAMED.match(k[1]) and "GXInitFifoPtrs" not in by_name:
                new[k[0]] = "GXInitFifoPtrs"
                by_name["GXInitFifoPtrs"] = k[2]
    # SDK files in source order (the linker keeps it): from a named function, the unnamed ones that follow take the
    # next names while their sizes fit (Pac-Man World 2: the interrupt masks, messages and mutexes after their anchors)
    # the two mailbox checks, by the register they read (Crazy Taxi: the upstream names had them swapped, and a native
    # in the wrong place breaks the DSP handshake): lis r3,0xCC00 / lhz r0,0x5000 or 0x5004(r3) / rlwinm r3,r0,17,31,31
    mail = {0x5000: "DSPCheckMailToDSP", 0x5004: "DSPCheckMailFromDSP"}
    for i, n, a, s in funcs:
        if s == 0x10:
            w = read(a, 16)
            if w and w[:4] == b"\x3c\x60\xcc\x00" and w[4:6] == b"\xa0\x03" and w[8:] == b"\x54\x03\x8f\xfe\x4e\x80\x00\x20":
                want = mail.get(int.from_bytes(w[6:8], "big"))
                if want and n != want:
                    new[i] = want
    # VISetPre/PostRetraceCallback (vi.c): twins but for their variable, so the other tools leave them unnamed or take
    # one for the other. Unnamed, the callback is never called: in JSystem games it is what shows the picture (Mario
    # Kart: Double Dash at 6 img/s). PostCB follows PreCB in memory and the retrace handler reads both
    di, re_ = by_name.get("OSDisableInterrupts"), by_name.get("OSRestoreInterrupts")
    vi = by_name.get("__VIRetraceHandler") or by_name.get("VIWaitForRetrace") or by_name.get("VIInit") or by_name.get("VIFlush")
    if di and re_ and vi:
        def sda_vars(at, size, ops):
            code = read(at, size & ~3) or b""
            return [w & 0xFFFF for (w,) in struct.iter_unpack(">I", code) if w >> 26 in ops and (w >> 16) & 31 == 13]
        setters = {}  # variable -> function, those that swap one variable with the interrupts off
        for f in funcs:
            if f[3] == 0x44 and abs(f[2] - vi) < 0x1800 and cn.calls(read, f[2], 0x44) == [di, re_] \
                    and (port_symbols.UNNAMED.match(f[1]) or f[1] in ("VISetPreRetraceCallback", "VISetPostRetraceCallback")):
                v = set(sda_vars(f[2], 0x44, (32, 36)))
                if len(v) == 1:
                    setters[v.pop()] = f
        handler = next((f for f in funcs if f[1] == "__VIRetraceHandler"), None)
        if not handler and setters:  # unnamed: the big function linked just before them, which reads their variable
            first = min(f[2] for f in setters.values())
            handler = next((f for f in reversed(funcs) if first - 0x600 < f[2] < first and f[3] >= 0x180
                            and set(sda_vars(f[2], f[3], (32,))) & set(setters)), None)
        loads = set(sda_vars(handler[2], handler[3], (32,))) if handler else set()
        pairs = [v for v in setters if v + 4 in setters and setters[v + 4][2] == setters[v][2] + 0x44
                 and (not loads or {v, v + 4} <= loads)]
        if len(pairs) == 1:
            new[setters[pairs[0]][0]], new[setters[pairs[0] + 4][0]] = "VISetPreRetraceCallback", "VISetPostRetraceCallback"
        elif not pairs and loads:  # one of the two is not in the game
            one = [v for v in setters if v in loads]
            if len(one) == 1 and (one[0] + 4 in loads) != (one[0] - 4 in loads):
                new[setters[one[0]][0]] = "VISetPreRetraceCallback" if one[0] + 4 in loads else "VISetPostRetraceCallback"
    # GXGetGPStatus: the CP status register (lhz 0) spread bit by bit in five bytes, r3 to r7. Translated, it reads a GPU
    # that is never idle: F-Zero GX waits for it before its first menu
    if "GXGetGPStatus" not in by_name:
        hits = []
        for i, n, a, s in funcs:
            if s == 0x50 and port_symbols.UNNAMED.match(n):
                w = struct.unpack(">20I", read(a, 0x50) or b"\0" * 0x50)
                if w[19] == BLR and w[2] & 0xFFE0FFFF == 0xA0000000 \
                        and [x for x in w if x >> 26 == 38] == [0x98000000 | r << 16 for r in range(3, 8)]:
                    hits.append(i)
        if len(hits) == 1:
            new[hits[0]] = "GXGetGPStatus"
    for seq in SDK_ORDER:
        names = [n for n, _, _ in seq]
        for k, (i, n, a, s) in enumerate(funcs):
            if n not in names:
                continue
            p = names.index(n)
            for j in range(1, len(seq) - p):
                if k + j >= len(funcs):
                    break
                fi, fn_, fa, fs = funcs[k + j]
                want, lo, hi = seq[p + j]
                if fn_ == want:
                    continue
                if not port_symbols.UNNAMED.match(fn_) or not lo <= fs <= hi or want in by_name:
                    break
                if want.startswith("GXSetVtx") and not 0x10 <= fs - funcs[k + j - 1][3] <= 0x30:
                    break  # the list form is its one-attribute form plus a loop (Pac-Man World 2's differ)
                new[fi] = want
                by_name[want] = fa
    # GXFifo.c's breakpoints, the three functions right before __GXFifoInit in the later SDKs (Metroid Prime counts its
    # frames in flight down in the breakpoint callback: translated, it never came and the game waited for ever)
    if "__GXFifoInit" in by_name and "GXEnableBreakPt" not in by_name:
        k = next(j for j, f in enumerate(funcs) if f[2] == by_name["__GXFifoInit"])
        want = [("GXSetBreakPtCallback", 0x38, 0x50), ("GXEnableBreakPt", 0x70, 0xA0), ("GXDisableBreakPt", 0x40, 0x60)]
        prev = funcs[k - 3:k] if k >= 3 else []
        dis = by_name.get("OSDisableInterrupts")
        # the callback setter and the enabler disable interrupts; GXGetGPStatus, of the same size, only reads
        # registers (F-Zero GX: it was taken for the setter and the game waited for ever)
        if len(prev) == 3 and dis and all(port_symbols.UNNAMED.match(f[1]) and lo <= f[3] <= hi and w not in by_name
                                          for f, (w, lo, hi) in zip(prev, want)) \
                and all(dis in cn.calls(read, f[2], f[3]) for f in prev[:2]):
            for f, (w, _, _) in zip(prev, want):
                new[f[0]] = w
    # JAudio's DSPAddPriorTask: the small unnamed function that boots a task straight away (__DSPHandler, the other
    # caller of __DSP_boot_task, is far larger); translated, it waited for a DSP that is not there (Mario Kart DD)
    if "__DSP_boot_task" in by_name and "DSPAddPriorTask" not in by_name:
        boot = by_name["__DSP_boot_task"]
        hits = [f for f in funcs if port_symbols.UNNAMED.match(f[1]) and f[3] <= 0x90 and boot in cn.calls(read, f[2], f[3])]
        if len(hits) == 1:
            new[hits[0][0]] = "DSPAddPriorTask"
    # JAudio's dsptask.c without symbols (Mario Kart DD), for runtime/games/jsystem_dsp.c: DspBoot calls DSPInit then
    # DSPAddPriorTask, after DspInitWork; DspStartWork and DspFinishWork follow DspInitWork in the source;
    # DSPSendCommands2 posts mails and may halt the DSP; it reads Dsp_Running_Check, followed by Dsp_Running_Start
    names_ = {f[2]: f for f in funcs}
    pos = {f[2]: j for j, f in enumerate(funcs)}
    def take(addr, name):
        f = names_.get(addr)
        if f and port_symbols.UNNAMED.match(f[1]) and name not in by_name:
            new[f[0]] = name
            by_name[name] = addr
            return True
    if all(n in by_name for n in ("DSPInit", "DSPAddPriorTask")) and "DspStartWork__FUlPFUs_v" not in by_name:
        ini, prior = by_name["DSPInit"], by_name["DSPAddPriorTask"]
        boots = [f for f in funcs if (port_symbols.UNNAMED.match(f[1]) or f[1] == "DspBoot__FPFPv_v") and f[3] <= 0x100
                 and [x for x in cn.calls(read, f[2], f[3]) if x in (ini, prior)] == [ini, prior]]
        if len(boots) == 1 and (boots[0][1] == "DspBoot__FPFPv_v" or take(boots[0][2], "DspBoot__FPFPv_v")):
            first = cn.calls(read, boots[0][2], boots[0][3])[0]
            if first not in (ini, prior) and (take(first, "DspInitWork__Fv") or by_name.get("DspInitWork__Fv") == first):
                k = pos[first]
                if k + 2 < len(funcs):
                    take(funcs[k + 1][2], "DspStartWork__FUlPFUs_v")
                    take(funcs[k + 2][2], "DspFinishWork__FUs")
    mb = [by_name.get(n) for n in ("DSPCheckMailToDSP", "DSPSendMailToDSP", "DSPHalt")]
    if None not in mb and "DspBoot__FPFPv_v" in by_name and "Dsp_Running_Check__Fv" not in by_name:
        send2 = "DSPSendCommands2__FPUlUlPFUs_v"  # maybe named already, from another game
        sends = [f for f in funcs if (port_symbols.UNNAMED.match(f[1]) or f[1] == send2) and f[3] <= 0x180
                 and all(x in cn.calls(read, f[2], f[3]) for x in mb)]
        if len(sends) == 1 and (sends[0][1] == send2 or take(sends[0][2], send2)):
            cl = cn.calls(read, sends[0][2], sends[0][3])  # tested first, just before the interrupts go off
            small = [x for x, y in zip(cl, cl[1:]) if y == by_name.get("OSDisableInterrupts") and x in names_
                     and 0x10 <= names_[x][3] <= 0x1C and port_symbols.UNNAMED.match(names_[x][1])]
            if len(small) == 1 and take(small[0], "Dsp_Running_Check__Fv"):
                k = pos[small[0]]
                if k + 1 < len(funcs) and funcs[k + 1][3] <= 0x1C:
                    take(funcs[k + 1][2], "Dsp_Running_Start__Fv")
    # JASDSPChannel::killActiveChannel without symbols (Mario Kart DD): updateDSP reads OSGetTick, compares the interval
    # since the last DSP interrupt (fcmpo) and, when it looks late, reports then kills (bge over two calls, the kill
    # second); here the interrupts come back to back, every voice was killed as it started and the music was silent
    tick = by_name.get("OSGetTick")
    if tick and "DspBoot__FPFPv_v" in by_name and "killActiveChannel__13JASDSPChannelFv" not in by_name:
        kills = set()
        for f in funcs:
            if f[3] > 0x400 or tick not in cn.calls(read, f[2], f[3]):
                continue
            code = read(f[2], f[3])
            words = [int.from_bytes(code[k:k + 4], "big") for k in range(0, len(code) - 3, 4)]
            for k in range(len(words) - 3):
                w = words[k]
                if w >> 26 == 63 and (w >> 1) & 0x3FF == 32 and words[k + 1] & 0xFFE00003 == 0x40800000:  # fcmpo; bge
                    d = words[k + 1] & 0xFFFC
                    tgt = k + 1 + (d - 0x10000 if d & 0x8000 else d) // 4
                    j = tgt - 1  # the instruction the branch skips last: the kill
                    if k + 2 < j < len(words) and words[j] >> 26 == 18 and words[j - 1] >> 26 == 18 and words[j] & 3 == 1:
                        off = words[j] & 0x3FFFFFC
                        kills.add(f[2] + 4 * j + (off - 0x4000000 if off & 0x2000000 else off))
        g = [f for f in funcs if f[2] in kills and port_symbols.UNNAMED.match(f[1])]
        if len(kills) == 1 and len(g) == 1:
            new[g[0][0]] = "killActiveChannel__13JASDSPChannelFv"
    # what runtime/games/ax_native.c calls by name, read from __AXNextFrame's calls (AX of 2003 on, Crash Nitro Kart):
    # its two 12-byte getters, __AXGetStudio (AXSPB.c) linked before __AXGetPBs (AXVPB.c); the aux inputs, which check
    # their callback (lwz/cmplwi/beq), A then B; each output is the 28-byte getter of the same buffer and the cycle
    # variable the A output uses
    if "__AXNextFrame" in by_name and not all("__AXGet" + n in by_name for n in ("PBs", "Studio", "AuxAInput", "AuxAOutput", "AuxBInput", "AuxBOutput")):
        nf = by_name["__AXNextFrame"]
        info = {f[2]: f for f in funcs}
        callees = []
        for a in cn.calls(read, nf, info[nf][3] if nf in info else 0x800):
            if a in info and a not in callees and (port_symbols.UNNAMED.match(info[a][1]) or info[a][1].startswith("__AXGet")):
                callees.append(a)  # some may be named already, from other games
        word = lambda a, k: int.from_bytes(read(a + 4 * k, 4), "big")  # noqa: E731
        getters = sorted(a for a in callees if info[a][3] == 0xC)
        if len(getters) == 2:
            new[info[getters[0]][0]], new[info[getters[1]][0]] = "__AXGetStudio", "__AXGetPBs"
        ins = sorted(a for a in callees if info[a][3] == 0x34 and word(a, 1) >> 16 == 0x2800)  # cmplwi r0,0
        outs = [a for a in callees if info[a][3] == 0x1C]
        if len(ins) == 2:
            base = lambda a, k: word(a, k) & 0xFFFF  # noqa: E731  the buffer's addi
            # an input: lwz cb / cmplwi / beq / lwz cycle / lis / addi base; an output: lwz cycle / lis / addi base
            a_out = [o for o in outs if base(o, 2) == base(ins[0], 5)]
            if len(a_out) == 1:
                cyc = word(a_out[0], 0)
                b_out = [o for o in outs if base(o, 2) == base(ins[1], 5) and word(o, 0) == cyc]
                if len(b_out) == 1:
                    for a, n in ((ins[0], "__AXGetAuxAInput"), (a_out[0], "__AXGetAuxAOutput"),
                                 (ins[1], "__AXGetAuxBInput"), (b_out[0], "__AXGetAuxBOutput")):
                        new[info[a][0]] = n
    # DVDInit unnamed (Crazy Taxi): the one that calls __DVDInitWA and writes the DI status register (lis rX,0xCC00 /
    # stw rY,0x6000(rX)). Translated, it reached the drive's registers during OSInit
    if "DVDInit" not in by_name and "__DVDInitWA" in by_name:
        for i, n, a, s in funcs:
            if not port_symbols.UNNAMED.match(n) or s > 0x200:
                continue
            ws = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
            hw = {(w >> 21) & 31 for w in ws if w >> 26 == 15 and w & 0xFFFF == 0xCC00 and not (w >> 16) & 31}
            if any(w >> 26 == 36 and (w >> 16) & 31 in hw and w & 0xFFFF == 0x6000 for w in ws) \
                    and by_name["__DVDInitWA"] in __import__("call_names").calls(read, a, s):
                new[i] = "DVDInit"
                break
    # DVDChangeDir unnamed (no reference game links it): it calls DVDConvertPathToEntrynum and stores the current
    # directory that one starts from (its first load off r13). Translated, it moved the game's directory and not the
    # natives': every relative path after it was not found (Sonic Adventure 2's event files, F-Zero GX's livecams)
    conv = next((f for f in funcs if f[1] == "DVDConvertPathToEntrynum"), None)
    if conv and "DVDChangeDir" not in by_name:
        r13 = lambda f, op: [w & 0xFFFF for (w,) in struct.iter_unpack(">I", read(f[2], f[3] & ~3) or b"")  # noqa: E731
                             if w >> 26 == op and (w >> 16) & 31 == 13]
        cur = r13(conv, 32)[:1]
        hits = [f for f in funcs if cur and port_symbols.UNNAMED.match(f[1]) and f[3] <= 0x80 and r13(f, 36) == cur
                and conv[2] in __import__("call_names").calls(read, f[2], f[3])]
        if len(hits) == 1:
            new[hits[0][0]] = "DVDChangeDir"
    # newlib's sbrk (games built with SN's tools: Pac-Man World 2, Crazy Taxi) takes memory from the arena, or from the
    # heap once the arena is too small; its name tells OSInit that printing allocates (natives_os.c)
    arena = [by_name.get(n) for n in ("OSGetArenaLo", "OSGetArenaHi", "OSAllocFromHeap", "OSSetArenaLo")]
    if all(arena) and "sbrk" not in by_name:
        hits = [i for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and s == 0x70
                and __import__("call_names").calls(read, a, s) == arena]
        if len(hits) == 1:
            new[hits[0]] = "sbrk"
    # dvd.c's command senders by the drive command they put in the block (li rX,n / stw rX,8(r3)) before
    # issueCommand: dead-stripped from the reference games, they stayed unnamed and ran the translated drive state
    # machine (Bomberman Generation: DVDGetStreamErrorStatusAsync reached the DI registers). They are also nearly the same
    # code, and like_names.py took one for another: the command decides (Super Monkey Ball: a stream's play address asked
    # for as DVDInquiryAsync, whose callback is another argument)
    dvd = by_name.get("DVDReadAbsAsyncPrio") or by_name.get("DVDReadDiskID") or by_name.get("DVDGetDriveStatus")
    if dvd:
        hits, waits = {}, {}
        for i, n, a, s in funcs:
            if not (port_symbols.UNNAMED.match(n) or n in DVD_COMMANDS.values()) or s > 0x100 or abs(a - dvd) > 0x1000:
                continue
            li, cmds, block = {}, [], None
            for w in struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3)):
                if w & 0xFC1FFFFF == 0x38030000 or w >> 26 == 31 and w & 0x7FF == 0x378 and (w >> 21) & 31 == 3 == (w >> 11) & 31:
                    block = block or (w >> 21 if w >> 26 == 14 else w >> 16) & 31  # addi rX,r3,0 or mr rX,r3: kept over a wait
                elif block and w >> 26 == 36 and (w >> 16) & 31 == block and w & 0xFFFF == 8 and li.get((w >> 21) & 31) in DVD_WAITS:
                    waits.setdefault(DVD_WAITS[li[(w >> 21) & 31]], []).append((i, n, a, s))
                if w >> 26 == 14 and not (w >> 16) & 31:
                    li[(w >> 21) & 31] = w & 0xFFFF
                elif w >> 26 == 36 and (w >> 16) & 31 == 3 and w & 0xFFFF == 8 and (w >> 21) & 31 in li:
                    cmds.append(li[(w >> 21) & 31])
            if len(cmds) == 1 and cmds[0] in DVD_COMMANDS:
                hits.setdefault(DVD_COMMANDS[cmds[0]], []).append((i, n))
        senders = {found[0][1] for found in hits.values() if len(found) == 1}  # a name one of them holds goes to its own command
        for name, found in hits.items():
            if len(found) == 1 and found[0][1] != name and (name not in by_name or name in senders):
                new[found[0][0]] = name
        for name, found in waits.items():
            if len(found) == 1 and name not in by_name and port_symbols.UNNAMED.match(found[0][1]) and by_name.get(
                    "OSSleepThread") in __import__("call_names").calls(read, *found[0][2:]):
                new[found[0][0]] = name
    # DVDSeekAsyncPrio named DVDReadPrio (Micro Machines, which links no DVDReadPrio): it sends the seek
    if "DVDSeekAbsAsyncPrio" in by_name and "DVDReadPrio" in by_name:
        i, _, a, s = next(f for f in funcs if f[2] == by_name["DVDReadPrio"])
        if by_name["DVDSeekAbsAsyncPrio"] in __import__("call_names").calls(read, a, s):
            new[i] = "DVDSeekAsyncPrio"
    # the card's size in megabits and its encoding, asked by SSX: they read their 16 bits at +8 and +36 of the card's block
    if "__CARDGetControlBlock" in by_name:
        for i, n, a, s in funcs:
            if not port_symbols.UNNAMED.match(n) or not 0x60 <= s <= 0xA0:
                continue
            if by_name["__CARDGetControlBlock"] in __import__("call_names").calls(read, a, s):
                lhz = [w & 0xFFFF for w in struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3)) if w >> 26 == 40]
                name = {(8,): "CARDGetMemSize", (36,): "CARDGetEncoding"}.get(tuple(lhz))
                if name and name not in by_name:
                    new[i] = name
    # Amusement Vision's own cull mode setter, over the SDK's copy of genMode (runtime/games/av_native.c): its first words
    for i, n, a, s in funcs:
        w = struct.unpack(">12I", read(a, 48) or b"\0" * 48) if s == 0x48 and port_symbols.UNNAMED.match(n) else ()
        if w[3:] and w[7] == 0x54607022 and w[9:] == (0x80640204, 0x5463049E, 0x7C630378) and w[3] >> 16 == 0x800D:
            new[i] = "AvSetHwCullMode"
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
    other = by_name.get("OSInitAlarm") or by_name.get("OSExceptionInit")  # Crash: OSInitAlarm unnamed too
    if "OSInit" not in by_name and "__OSInterruptInit" in by_name and other:
        want = {by_name["__OSInterruptInit"], other}
        hits = [i for i, n, a, s in funcs
                if port_symbols.UNNAMED.match(n) and want <= set(__import__("call_names").calls(read, a, s))]
        if len(hits) == 1:
            new[hits[0]] = "OSInit"
    # OSInit calls OSInitAlarm between __OSInitSystemCall and __OSModuleInit (native OSInit calls it by name; Crash)
    osinit = by_name.get("OSInit") or next((a for i, n, a, s in funcs if new.get(i) == "OSInit"), None)
    if osinit and "OSInitAlarm" not in by_name and "__OSInitSystemCall" in by_name and "__OSModuleInit" in by_name:
        info = {f[2]: f for f in funcs}
        cl = __import__("call_names").calls(read, osinit, info[osinit][3])
        sc, mi = by_name["__OSInitSystemCall"], by_name["__OSModuleInit"]
        if sc in cl and mi in cl and cl.index(mi) == cl.index(sc) + 2:
            a = cl[cl.index(sc) + 1]
            if a in info and port_symbols.UNNAMED.match(info[a][1]):
                new[info[a][0]] = "OSInitAlarm"
    # OSInit prints the console's description: a game that emptied OSReport for its release still calls it (Chibi-Robo)
    if osinit and "OSReport" not in by_name:
        said = __import__("call_names").calls(read, osinit, next(s for _, _, a, s in funcs if a == osinit))
        often = max(said, key=said.count, default=0)
        i, n = next(((i, n) for i, n, a, _ in funcs if a == often), (None, ""))
        if said.count(often) >= 4 and port_symbols.UNNAMED.match(n):
            new[i] = "OSReport"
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
    # AXOut.c's __AXOutNewFrame takes the command list from __AXGetCommandListAddress, then mails it to the DSP
    # (DSPSendMailToDSP, DSPCheckMailToDSP, DSPSendMailToDSP): without it the native AX mixer never ran, and the games
    # whose videos follow the sound (Crash Nitro Kart's Sofdec) stood still
    snd, chk = by_name.get("DSPSendMailToDSP"), by_name.get("DSPCheckMailToDSP")
    if snd and chk and "__AXGetCommandListAddress" not in by_name:
        sizes = {f[2]: f for f in funcs}
        found = set()
        for f in funcs:
            c = cn.calls(read, f[2], f[3])
            for k in range(1, len(c) - 2):
                g = sizes.get(c[k - 1])
                if c[k:k + 3] == [snd, chk, snd] and g and 0x20 <= g[3] <= 0x40 and port_symbols.UNNAMED.match(g[1]):
                    found.add(g)  # not MusyX's PPCSync before the same mails (8 bytes, Star Fox Adventures)
        if len(found) == 1:
            g = found.pop()
            new[g[0]] = "__AXGetCommandListAddress"
            by_name["__AXGetCommandListAddress"] = g[2]
    if "__AXNextFrame" not in by_name and "__AXGetCommandListAddress" in by_name:  # AXCL.c: the function right after it
        k = next(j for j, f in enumerate(funcs) if f[2] == by_name["__AXGetCommandListAddress"])
        for f in funcs[k + 1:k + 3]:  # a small one may come between (Crazy Taxi)
            if not port_symbols.UNNAMED.match(f[1]):
                break
            if f[3] > 0x200:
                new[f[0]] = "__AXNextFrame"
                break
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
    # GXPokeZMode's neighbours: the same code but for the bit that asks for the depth (li r0,1). F-Zero GX's lights read
    # the colour for the depth, and the depth in no memory at all
    peeks = {i: "GXPeekZ" if w[3] & 1 else "GXPeekARGB" for i, n, a, s in funcs if s == 0x24
             for w in [struct.unpack(">9I", read(a, 0x24) or b"\0" * 0x24)]
             if w[:3] + w[4:] == (0x5460043E, 0x3C60C800, 0x5003153A, 0x508362A6, 0x5003B212, 0x80030000, 0x90050000, BLR)
             and w[3] >> 1 == 0x38000000 >> 1}
    if peeks:
        for i, n, a, s in funcs:
            if i in peeks and n != peeks[i]:
                new[i] = peeks[i]
            elif i not in peeks and n in peeks.values():
                new[i] = f"fn_{a:08X}"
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
    if "GXSetVtxDesc" not in by_name and "__GXSetVCD" in by_name:
        # Harry Potter Quidditch: GXAttr.c comes before GXFifo.c there; with the list form in one piece, right before __GXSetVCD
        k = next(j for j, f in enumerate(funcs) if f[2] == by_name["__GXSetVCD"])
        if k and (read(funcs[k - 1][2], 4) or b"") == b"\x28\x03\x00\x19" and port_symbols.UNNAMED.match(funcs[k - 1][1]):
            new[funcs[k - 1][0]] = "GXSetVtxDesc"
    for before, name, first in (("__GXXfVtxSpecs", "GXSetVtxDesc", 0x28030019),  # cmplwi r3,25
                                ("GXClearVtxDesc", "GXSetVtxAttrFmt", 0x3804FFF7)):  # addi r0,r4,-9 (GX_VA_POS)
        # GXAttr.c, each right after the other: translated, Micro Machines' vertices (20 bytes) went out in a format of 10,
        # the rest was read as commands and nothing was ever drawn
        k = next((j for j, f in enumerate(funcs) if f[2] == by_name.get(before)), len(funcs))
        if name not in by_name and k + 1 < len(funcs) and port_symbols.UNNAMED.match(funcs[k + 1][1]) \
                and first in struct.unpack(">8I", read(funcs[k + 1][2], 32) or b"\0" * 32):
            new[funcs[k + 1][0]] = name
    if "AIResetStreamSampleCount" in by_name:  # ai.c: AIRegisterStreamCallback (a twin of AIRegisterDMACallback) comes
        # before it, sometimes AIGetStreamSampleCount between; AISetStreamTrigger (lis; stw; blr) right after
        k = next(j for j, f in enumerate(funcs) if f[2] == by_name["AIResetStreamSampleCount"])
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
    if "ARGetBaseAddress" in by_name and "ARGetSize" not in by_name:  # lwz r3,d(r13), right after it
        k = next(j for j, f in enumerate(funcs) if f[1] == "ARGetBaseAddress") + 1
        if k < len(funcs) and funcs[k][3] == 8 and port_symbols.UNNAMED.match(funcs[k][1]) \
                and sda_access(struct.unpack(">I", read(funcs[k][2], 4))[0], 32) is not None:
            new[funcs[k][0]] = "ARGetSize"
    if "VMBASEInit" in by_name and "VMInit" not in by_name:
        hits = [i for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and s < 0x200
                and by_name["VMBASEInit"] in __import__("call_names").calls(read, a, s)]
        if len(hits) == 1:
            new[hits[0]] = "VMInit"
    if "CARDSetAttributesAsync" not in by_name and "CARDSetStatusAsync" in by_name:
        st = by_name["CARDSetStatusAsync"]
        hits = [i for i, n, a, s in funcs if port_symbols.UNNAMED.match(n) and 0 < a - st < 0x800 and 0xC0 <= s <= 0x140
                and struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3)).count(0x3860FFF6) >= 2]  # li r3,-10
        if len(hits) == 1:
            new[hits[0]] = "CARDSetAttributesAsync"
    for i, n, a, s in funcs:  # addi r5,r1,20 / ... / lbz r0,72(r1) / stb r0,0(r31), and addi r5,r1,24 / ... / stb r30,76(r1)
        for size, name, at in ((0x40, "CARDGetAttributes", {5: 0x38A10014, 9: 0x88010048, 10: 0x981F0000}),
                               (0x78, "CARDSetAttributesAsync", {6: 0x3BC50000, 7: 0x38A10018, 16: 0x9BC1004C})):
            if s == size and name not in by_name and all(read(a + 4 * k, 4) == struct.pack(">I", w) for k, w in at.items()):
                new[i] = name
    if "HSD_VICopyXFBAsync" not in by_name and {"GXCopyDisp", "GXSetCopyClamp"} <= set(by_name):
        called = lambda a, s: [name_at.get(t) or t for t in __import__("call_names").calls(read, a, s)]  # noqa: E731
        name_at = {a: n for n, a in by_name.items()}
        copies = [a for _, n, a, s in funcs if port_symbols.UNNAMED.match(n) and 0x100 <= s <= 0x400
                  and "GXSetCopyClamp" in (c := called(a, s)) and c.count("GXCopyDisp") >= 3]
        for i, n, a, s in funcs:
            if copies and port_symbols.UNNAMED.match(n) and s <= 0x300 and abs(a - copies[0]) < 0x1000:
                c = called(a, s)
                if c and c[0] == "VIWaitForRetrace" and "GXWaitDrawDone" in c and c[-1] in ("GXDrawDone", "GXSetDrawDone") \
                        and {copies[0], name_at.get(copies[0])} & set(c):
                    new[i] = "HSD_VICopyXFBAsync"
    if "ARQSetChunkSize" in by_name and "ARQGetChunkSize" not in by_name:  # arq.c: ARQSetChunkSize, ARQGetChunkSize
        k = next(j for j, f in enumerate(funcs) if f[1] == "ARQSetChunkSize")
        st, get = read(funcs[k][2], funcs[k][3] & ~3) or b"", k + 1 < len(funcs) and read(funcs[k + 1][2], 8)
        if get and funcs[k + 1][3] == 8 and port_symbols.UNNAMED.match(funcs[k + 1][1]):
            d = sda_access(struct.unpack(">I", get[:4])[0], 32)
            stw = {(w & 0xFFFF) for w in struct.unpack(f">{len(st) // 4}I", st) if w >> 26 == 36 and (w >> 16) & 31 == 13}
            if d is not None and d in stw and get[4:] == struct.pack(">I", BLR):
                new[funcs[k + 1][0]] = "ARQGetChunkSize"
    if "ARQInit" in by_name and not {"ARQSetChunkSize", "ARQGetChunkSize"} & set(by_name):
        k = next(j for j, f in enumerate(funcs) if f[1] == "ARQInit")
        ws, rd, var = struct.unpack(f">{funcs[k][3] // 4}I", read(funcs[k][2], funcs[k][3] & ~3) or b"\0" * (funcs[k][3] & ~3)), None, None
        for w in ws:
            if w & 0xFC1FFFFF == 0x38001000:  # li rD,4096
                rd = (w >> 21) & 31
            elif rd is not None and w >> 16 == 0x9000 | rd << 5 | 13:  # stw rD,var(r13)
                var = w & 0xFFFF
                break
        for i, n, a, s in funcs[k + 1:k + 9]:
            if var is not None and s == 8 and port_symbols.UNNAMED.match(n) and read(a, 8) == struct.pack(">II", 0x806D0000 | var, BLR):
                new[i] = "ARQGetChunkSize"
    if "CARDFastOpen" not in by_name and "CARDOpen" in by_name and "__CARDGetFileNo" in by_name:
        i, _, a, sz = next(f for f in funcs if f[1] == "CARDOpen")
        ws = struct.unpack(f">{sz // 4}I", read(a, sz & ~3) or b"\0" * (sz & ~3))
        if by_name["__CARDGetFileNo"] not in __import__("call_names").calls(read, a, sz) \
                and any(w >> 26 == 11 and w & 0xFFFF == 0x7F for w in ws[:12]):  # cmpwi rX,127
            new[i] = "CARDFastOpen"
    if "CARDInit" in by_name:
        card = {a: n for n, a in by_name.items() if n.startswith(("CARD", "__CARD"))}
        found = {}
        for i, n, a, s in funcs:
            if not port_symbols.UNNAMED.match(n) or not 0x30 <= s <= 0x240 or not min(card) - 0x8000 <= a <= max(card) + 0x8000:
                continue
            w = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
            c = [card.get(t) for t in __import__("call_names").calls(read, a, s)]
            block, writes = "__CARDGetControlBlock" in c, "__CARDUpdateDir" in c
            file_no = any(x & 0xFFE0FFFF == 0x2C00007F for x in w[:16])  # cmpwi rX,127
            if s == 0x38 and 0x880430E3 in w and len(c) == 1:  # lbz r0,0x30E3(r4), then EXIProbe
                found.setdefault("CARDProbe", []).append(i)
            elif s == 0x30 and w[0] == 0x2C030000 and {0x1C830110, 0x3860FF80} <= set(w) and w[-2:] == (0x80630004, BLR):
                found.setdefault("CARDGetResultCode", []).append(i)
            elif block and file_no and writes and {0x388000FF, 0x38A00040} <= set(w):  # memset(entry, 0xFF, 64)
                found.setdefault("CARDFastDeleteAsync", []).append(i)
            elif block and file_no and not writes and 0x3800FFFF in w[:20] and s >= 0xD0:  # fileInfo->chan = -1
                found.setdefault("CARDFastOpen", []).append(i)
            elif block and writes and c.count("__CARDCompareFileName") == 2:
                found.setdefault("CARDRenameAsync", []).append(i)
        new.update({hits[0]: n for n, hits in found.items() if len(hits) == 1 and n not in by_name and n not in new.values()})
        deletes = [(i, n, a, s) for i, n, a, s in funcs if new.get(i, n) in ("CARDDeleteAsync", "CARDFastDeleteAsync")]
        fast = [(i, n, a) for i, n, a, s in deletes  # cmpwi rX,127: a file number, not a name
                if any(x & 0xFFE0FFFF == 0x2C00007F for x in struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))[:16])]
        if len(fast) == 1:
            i, n, addr = fast[0]
            if n != "CARDFastDeleteAsync":
                new[i] = "CARDFastDeleteAsync"
            for i, n, a, s in funcs:
                if n == "CARDDelete" and "CARDFastDelete" not in by_name and addr in __import__("call_names").calls(read, a, s):
                    new[i] = "CARDFastDelete"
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
    if "GXReadBoundingBox" not in by_name:  # GXMisc.c: four halfwords of the pixel engine, left, top, right, bottom
        body = [0xA0070010, 0xB0030000, 0xA0030014, 0xB0040000, 0xA0030012, 0xB0050000, 0xA0030016, 0xB0060000]
        for i, n, a, s in funcs:
            if s == 0x34 and port_symbols.UNNAMED.match(n):
                w = struct.unpack(">13I", read(a, 0x34) or b"\0" * 0x34)
                if [w[k] for k in (1, 2, 4, 5, 7, 8, 10, 11)] == body and w[12] == BLR:
                    new[i] = "GXReadBoundingBox"
    if "__OSShutdownDevices" not in by_name:
        need = {by_name.get("__OSStopAudioSystem"), by_name.get("__PADDisableRecalibration")}
        hits = [i for i, n, a, s in funcs if None not in need and port_symbols.UNNAMED.match(n) and s < 0x400
                and need <= set(__import__("call_names").calls(read, a, s))]
        if len(hits) == 1:
            # an older SDK's OSResetSystem does that work itself: the later function is 0x1B0 bytes, that one 0x200 or more
            old = "OSResetSystem" not in by_name and next(s for i, n, a, s in funcs if i == hits[0]) >= 0x200
            new[hits[0]] = "OSResetSystem" if old else "__OSShutdownDevices"
    if "DVDOpen" not in by_name and "DVDConvertPathToEntrynum" in by_name:
        # the function after it, that calls it first and copies the entry's place and size (a debug SDK's, Animal
        # Crossing's first program): translated, it read the file table the native DVDInit keeps to itself
        conv = by_name["DVDConvertPathToEntrynum"]
        k = next(k for k, f in enumerate(funcs) if f[2] == conv) + 1
        if k < len(funcs) and port_symbols.UNNAMED.match(funcs[k][1]) and 0x60 <= funcs[k][3] <= 0x100:
            i, n, a, s = funcs[k]
            ws = struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))
            if __import__("call_names").calls(read, a, s)[:1] == [conv] and any(w >> 26 == 7 and w & 0xFFFF == 12 for w in ws) \
                    and {0x30, 0x34, 0x38} <= {w & 0xFFFF for w in ws if w >> 26 == 36}:
                new[i] = "DVDOpen"
    if "TGCBoot" not in by_name:
        words = lambda a, s: struct.unpack(f">{s // 4}I", read(a, s & ~3) or b"\0" * (s & ~3))  # noqa: E731
        magic = [a for _, _, a, s in funcs if 0x80 < s < 0x400 and {0x3C0351F1, 0x280038A2} <= set(words(a, s))]
        hits = [i for i, n, a, s in funcs if s == 0x68 and port_symbols.UNNAMED.match(n)
                and any(m < a < m + 0x400 for m in magic) and {0x38C60004, 0x38840001} <= set(words(a, s))]
        if len(hits) == 1:
            new[hits[0]] = "TGCBoot"
    if "StackTaskSwitch" not in by_name:
        ends = lambda a, s: struct.unpack(">2I", (read(a, 4) or b"\0" * 4) + (read(a + s - 4, 4) or b"\0" * 4))  # noqa: E731
        for (i, n, a, s), (j, m, b, t) in zip(funcs, funcs[1:]):
            if a + s == b and s >= 0x80 and t >= 0x80 and ends(a, s)[1] == 0x90240004 and ends(b, t) == (0x80230004, BLR) \
                    and port_symbols.UNNAMED.match(n) and port_symbols.UNNAMED.match(m):
                new[i], new[j] = "StackTaskSwitch", "StackTaskLeave"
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
        head = lambda a, n: struct.unpack(f">{n}I", read(a, 4 * n) or bytes(4 * n))  # noqa: E731
        for n, jmp in ((5, {(0x7CA802A6, 0x7CC00026, 0x90A30000, 0x90C30004, 0x90230008): "__setjmp",
                            (0x80A30000, 0x80C30004, 0x7CA803A6, 0x7CCFF120, 0x80230008): "__longjmp"}),
                       # SN Systems' (Call of Duty 2): the buffer aligned, then r1 and the others by stwu, lwzu
                       (4, {(0x38630007, 0x54630038, 0x90230000, 0x94430004): "__setjmp",
                            (0x38630007, 0x54630038, 0x80230000, 0x84430004): "__longjmp"})):
            hits = [(i, jmp[head(a, n)]) for i, m, a, s in funcs if port_symbols.UNNAMED.match(m) and s >= 4 * n and head(a, n) in jmp]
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
    if "__GXSetViewport" in by_name:
        # later SDKs: the 0x48-byte function in the two after __GXSetViewport that calls it. AXInit (li r3,0 / bl
        # AXInitEx) had its name in six games (Street Racing Syndicate, Spyro, DBZ Sagas...): AX was never started
        inner = by_name["__GXSetViewport"]
        k = next(k for k, f in enumerate(funcs) if f[2] == inner)
        for i, n, a, s in funcs[k + 1:k + 3]:
            if s == 0x48 and port_symbols.UNNAMED.match(n) and inner in __import__("call_names").calls(read, a, s):
                new[i] = "GXSetViewport"
                if vp:
                    new[next(f[0] for f in funcs if f[2] == vp)] = "AXInit" if "AXInit" not in by_name else f"fn_{vp:08X}"
            # GXSetViewportJitter, right before it. Translated, it sent the depth range the native GXInit never put in the
            # game's memory, 0: all at one depth, the last drawn over the rest (Budokai 2's fighters under their black outline)
            elif s == 0x58 and not jitter and port_symbols.UNNAMED.match(n) and inner in __import__("call_names").calls(read, a, s):
                new[i] = "GXSetViewportJitter"
    if "GXGetFifoPtrs" not in by_name:  # its last words: the two pointers of the object, read back and given to the game
        end = struct.pack(">5I", 0x80030014, 0x90040000, 0x80030018, 0x90050000, BLR)
        hits = [i for i, n, a, s in funcs if s == 0x98 and port_symbols.UNNAMED.match(n) and read(a + s - 20, 20) == end]
        if len(hits) == 1:
            new[hits[0]] = "GXGetFifoPtrs"
    for i, n, a, s in funcs:
        if 0x40 <= s <= 0xA0 and {0x3800101C, 0x3800101F} <= {w & 0xFC1FFFFF for (w,) in struct.iter_unpack(">I", (read(a, s) or b"")[:s & ~3])}:
            new[i] = "GXSetZScaleOffset"
    misplaced(read, funcs, by_name, new)
    twins(read, funcs, new)
    musyx_names(read, funcs, by_name, new)
    out = list(lines)
    for i, n in new.items():
        out[i] = n + out[i][out[i].index(" ="):]
    return out, len(new)


def _selftest():
    # Capcom vs. SNK 2 leaves GXSetTevKColor out, whose size GXSetTevColor has: the lists gave it that name; the same for two
    # of GXFifo.c's getters. Here, only what tells them apart of each function's code
    fifo = lambda n: [0x98A48000] * n  # noqa: E731
    blr = lambda *ws, size: struct.pack(f">{size // 4}I", *ws, *[0x60000000] * (size // 4 - len(ws) - 1), BLR)  # noqa: E731
    parts = [("GXSetTevKColor", blr(0x88040003, *fifo(4), size=0x74)), ("GXSetTevKColorSel", blr(0x38E301B0, 0x54807022, size=0x6C)),
             ("GXSetAlphaUpdate", blr(0x808401D0, 0x54602536, size=0x40)), ("GXPixModeSync", blr(0x3C806300, *fifo(1), size=0x24)),
             ("DCStoreRangeNoSync", blr(0x7C001FEC, size=0x30)), ("DCZeroRange", blr(0x7C00186C, size=0x30)),
             ("GXGetCurrentGXThread", struct.pack(">2I", 0x806DAA48, BLR)), ("GXGetCPUFifo", struct.pack(">2I", 0x806DAA4C, BLR)),
             ("OSGetProgressiveMode", blr(0x881F0011, 0x541FD7FE, size=0x70)), ("OSSetSoundMode", blr(0x887F0013, 0x547E177A, size=0xA4)),
             ("GXSetTevColorIn", blr(0x39230130, 0x54806026, size=0x80)), ("fn_80001234", blr(0x39230170, 0x54836824, size=0x84)),
             ("GXSetTevColorOp", blr(0x38630130, 0x5080935A, size=0xC0))]
    code, lines = b"", []
    for n, part in parts:
        lines.append(f"{n} = .text:0x{0x80001000 + len(code):08X}; // type:function size:0x{len(part):X}")
        code += part
    out, _ = name_functions(lambda a, s: code[a - 0x80001000:a - 0x80001000 + s], lines)
    got = [x.split(" ")[0] for x in out]
    assert got == ["GXSetTevColor", "GXSetTevKColorSel", "GXSetAlphaUpdate", "GXTexModeSync", "DCZeroRange", "DCStoreRangeNoSync",
                   "GXGetCPUFifo", "GXGetGPFifo", "OSGetEuRgb60Mode", "OSSetSoundMode", "GXSetTevColorIn", "GXSetTevAlphaIn", "GXSetTevColorOp"], got
    # GXSetViewportJitter: the unnamed 0x58-byte function that calls __GXSetViewport, right after it
    code = {0x80001000: struct.pack(">I", BLR).ljust(0x90, b"\0"), 0x80001090: struct.pack(">2I", 0x4BFFFF71, BLR).ljust(0x58, b"\0")}
    out, _ = name_functions(lambda a, s: code.get(a, b"\0" * s)[:s], [
        "__GXSetViewport = .text:0x80001000; // type:function size:0x90", "fn_80001090 = .text:0x80001090; // type:function size:0x58"])
    assert out[1].startswith("GXSetViewportJitter ="), out
    # SIProbe on a game's function with its code, far away: the one beside SIGetType gets it
    code = {0x80001000: struct.pack(">3I", 0x7C0802A6, 0x48000101, BLR), 0x80009000: struct.pack(">3I", 0x7C0802A6, 0x4BFFF001, BLR)}
    out, _ = name_functions(lambda a, s: code.get(a, b"\0" * s)[:s], [
        "SIProbe = .text:0x80001000; // type:function size:0xC", "SIGetType = .text:0x80008F00; // type:function size:0x100",
        "fn_80009000 = .text:0x80009000; // type:function size:0xC"])
    assert [x.split(" ")[0] for x in out] == ["fn_80001000", "SIGetType", "SIProbe"], out
    code = bytes(0x84) + struct.pack(">5I", 0x80030014, 0x90040000, 0x80030018, 0x90050000, BLR)
    out, _ = name_functions(lambda a, s: code[a - 0x80001000:a - 0x80001000 + s], ["fn_80001000 = .text:0x80001000; // type:function size:0x98"])
    assert out[0].startswith("GXGetFifoPtrs ="), out
    # VMInit calls VMBASEInit; ARGetSize reads its variable right after ARGetBaseAddress
    code = struct.pack(">8I", 0x48000009, BLR, BLR, 0, 0x38604000, BLR, 0x806D8000, BLR)
    out, _ = name_functions(lambda a, s: code[a - 0x80001000:a - 0x80001000 + s], [
        "fn_80001000 = .text:0x80001000; // type:function size:0x8", "VMBASEInit = .text:0x80001008; // type:function size:0x4",
        "ARGetBaseAddress = .text:0x80001010; // type:function size:0x8", "fn_80001018 = .text:0x80001018; // type:function size:0x8"])
    assert out[0].startswith("VMInit =") and out[3].startswith("ARGetSize ="), out
    lwz = lambda d: 0x806D0000 | d  # noqa: E731  lwz r3, d(r13)
    stw = lambda d: 0x906D0000 | d  # noqa: E731  stw r3, d(r13)
    words = [lwz(0x8000), BLR, lwz(0x7FFC), BLR, stw(0x8000), BLR, stw(0x7FFC), BLR]
    code = struct.pack(">8I", *words)
    read = lambda a, s: code[a - 0x80001000:a - 0x80001000 + s]  # noqa: E731
    lines = [f"fn_{0x80001000 + 8 * k:08X} = .text:0x{0x80001000 + 8 * k:08X}; // type:function size:0x8" for k in range(4)]
    out, n = name_functions(read, lines)
    assert n == 4 and out[1].startswith("OSGetArenaLo =") and out[3].startswith("OSSetArenaLo ="), out
    # AI: an unnamed sample count reset is named by its code, a misnamed trigger setter gets its name back, and the
    # 0x44-byte callback swap right before the reset is AIRegisterStreamCallback
    code = struct.pack(">17I", *[0x60000000] * 16, BLR) \
        + struct.pack(">6I", 0x3C60CC00, 0x80036C00, 0x540006F2, 0x60000020, 0x90036C00, BLR) \
        + struct.pack(">3I", 0x3C80CC00, 0x90646C0C, BLR)
    read = lambda a, s: code[a - 0x80002000:a - 0x80002000 + s]  # noqa: E731
    lines = ["fn_80002000 = .text:0x80002000; // type:function size:0x44",
             "fn_80002044 = .text:0x80002044; // type:function size:0x18",
             "SetTRKConnected = .text:0x8000205C; // type:function size:0xC"]
    out = lines
    for _ in range(3):
        out, _ = name_functions(read, out)
    names = [line.split(" ")[0] for line in out]
    assert names == ["AIRegisterStreamCallback", "AIResetStreamSampleCount", "AISetStreamTrigger"], names
    # DVD: the command put in the block names the sender (li r0,9 / stw r0,8(r3))
    code = struct.pack(">3I", 0x38000009, 0x90030008, BLR) + struct.pack(">2I", 0x38600000, BLR)
    read = lambda a, s: code[a - 0x80003000:a - 0x80003000 + s]  # noqa: E731
    out, _ = name_functions(read, ["fn_80003000 = .text:0x80003000; // type:function size:0xC",
                                   "DVDGetDriveStatus = .text:0x8000300C; // type:function size:0x8"])
    assert out[0].startswith("DVDGetStreamErrorStatusAsync ="), out
    # the waiting form: li r0,8 / addi r30,r3,0 / stw r0,8(r30) / bl OSSleepThread
    code = struct.pack(">7I", 0x38000008, 0x3BC30000, 0x901E0008, 0x48000009, BLR, 0x60000000, BLR)
    read = lambda a, s: code[a - 0x80003000:a - 0x80003000 + s]  # noqa: E731
    out, _ = name_functions(read, ["fn_80003000 = .text:0x80003000; // type:function size:0x14",
                                   "OSSleepThread = .text:0x80003014; // type:function size:0x4",
                                   "DVDGetDriveStatus = .text:0x80003018; // type:function size:0x4"])
    assert out[0].startswith("DVDStopStreamAtEnd ="), out
    # the seek, and its caller misnamed DVDReadPrio
    code = struct.pack(">3I", 0x38000002, 0x90030008, BLR) + struct.pack(">2I", 0x4BFFFFF5, BLR)
    read = lambda a, s: code[a - 0x80003000:a - 0x80003000 + s]  # noqa: E731
    out = ["fn_80003000 = .text:0x80003000; // type:function size:0xC", "DVDReadPrio = .text:0x8000300C; // type:function size:0x8",
           "DVDGetDriveStatus = .text:0x80003014; // type:function size:0x8"]
    for _ in range(2):
        out, _ = name_functions(read, out)
    assert out[0].startswith("DVDSeekAbsAsyncPrio =") and out[1].startswith("DVDSeekAsyncPrio ="), out
    # two command senders under each other's names: command 9, then 10
    code = struct.pack(">6I", 0x38000009, 0x90030008, BLR, 0x3800000A, 0x90030008, BLR)
    read = lambda a, s: code[a - 0x80003000:a - 0x80003000 + s]  # noqa: E731
    out, _ = name_functions(read, ["DVDGetStreamPlayAddrAsync = .text:0x80003000; // type:function size:0xC",
                                   "DVDInquiryAsync = .text:0x8000300C; // type:function size:0xC",
                                   "DVDGetDriveStatus = .text:0x80003018; // type:function size:0x8"])
    assert out[0].startswith("DVDGetStreamErrorStatusAsync =") and out[1].startswith("DVDGetStreamPlayAddrAsync ="), out
    # arq.c without ARQSetChunkSize: the getter of what ARQInit sets to 4096, not of its init flag; an older SDK's
    # attributes, the reader misnamed
    code = struct.pack(">9I", 0x38001000, 0x900D8010, 0x38000001, 0x900D8014, BLR, lwz(0x8014), BLR, lwz(0x8010), BLR)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["ARQInit = .text:0x80005000; // type:function size:0x14",
                                   "fn_80005014 = .text:0x80005014; // type:function size:0x8",
                                   "fn_8000501C = .text:0x8000501C; // type:function size:0x8"])
    assert out[1].startswith("fn_") and out[2].startswith("ARQGetChunkSize ="), out
    code = struct.pack(">46I", *[0] * 5, 0x38A10014, 0, 0, 0, 0x88010048, 0x981F0000, *[0] * 5,
                       *[0] * 6, 0x3BC50000, 0x38A10018, *[0] * 8, 0x9BC1004C, *[0] * 13)
    out, _ = name_functions(read, ["CARDSetStatus = .text:0x80005000; // type:function size:0x40",
                                   "fn_80005040 = .text:0x80005040; // type:function size:0x78"])
    assert [line.split(" ")[0] for line in out] == ["CARDGetAttributes", "CARDSetAttributesAsync"], out
    # DVDChangeDir: calls DVDConvertPathToEntrynum and stores the directory that one starts from
    code = struct.pack(">4I", lwz(0x8A80), BLR, 0x4BFFFFF9, stw(0x8A80)) + struct.pack(">2I", BLR, BLR)
    read = lambda a, s: code[a - 0x80003000:a - 0x80003000 + s]  # noqa: E731
    out, _ = name_functions(read, ["DVDConvertPathToEntrynum = .text:0x80003000; // type:function size:0x8",
                                   "fn_80003008 = .text:0x80003008; // type:function size:0xC"])
    assert out[1].startswith("DVDChangeDir ="), out
    # modules (Mario Party 5's SDK): Link calls OSNotifyLink, OSLink is Link(m, bss, 0), OSUnlink calls OSNotifyUnlink;
    # thread priority: the two after OSWakeupThread, the getter known by its load
    bl = lambda at, to: 0x48000001 | ((to - at) & 0x3FFFFFC)  # noqa: E731
    # newlib's sbrk: its four calls, in order
    code = struct.pack(">32I", *[BLR] * 4, *[bl(0x80003010 + 4 * k, 0x80003000 + 4 * k) for k in range(4)], *[BLR] * 24)
    read = lambda a, s: code[a - 0x80003000:a - 0x80003000 + s]  # noqa: E731
    out, _ = name_functions(read, [f"{n} = .text:0x{0x80003000 + 4 * k:08X}; // type:function size:0x4" for k, n in
                                   enumerate(("OSGetArenaLo", "OSGetArenaHi", "OSAllocFromHeap", "OSSetArenaLo"))]
                            + ["fn_80003010 = .text:0x80003010; // type:function size:0x70"])
    assert out[4].startswith("sbrk ="), out
    # MusyX: an unnamed sndPopGroup by its place, a reverb's Prepare holding UpdateSettings' name, its Shutdown another's
    code = struct.pack(">265I", *[0] * 128, BLR, 0x98030000 | 0x13C, bl(0x80005208, 0x80005400), *[0] * 13,
                       bl(0x80005240, 0x80005400), *[0] * 120)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["sndPushGroup = .text:0x80005000; // type:function size:0x100",
                                   "fn_80005100 = .text:0x80005100; // type:function size:0x100",
                                   "sndAuxCallbackReverbSTD = .text:0x80005200; // type:function size:0x4",
                                   "sndAuxCallbackUpdateSettingsReverbSTD = .text:0x80005204; // type:function size:0x3C",
                                   "DVDClose = .text:0x80005240; // type:function size:0x24",
                                   "ReverbSTDCreate = .text:0x80005400; // type:function size:0x4"])
    assert [line.split(" ")[0] for line in out[1:5]] == ["sndPopGroup", "sndAuxCallbackReverbSTD",
                                                         "sndAuxCallbackPrepareReverbSTD", "sndAuxCallbackShutdownReverbSTD"], out
    # ReverbHI's callback named ReverbSTD: the flag it reads, 0x1C4, names it and the functions after it
    code = struct.pack(">28I", *[0] * 8, 0x88050000 | 0x1C4, *[0] * 6, BLR, 0x98030000 | 0x1C4, bl(0x80005044, 0x80005080), 0,
                       bl(0x8000504C, 0x80005080), *[0] * 8)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["sndPushGroup = .text:0x80005000; // type:function size:0x4",
                                   "sndAuxCallbackReverbSTD = .text:0x80005004; // type:function size:0x3C",
                                   "sndAuxCallbackPrepareReverbHI = .text:0x80005040; // type:function size:0x8",
                                   "sndAuxCallbackShutdownReverbSTD = .text:0x80005048; // type:function size:0x24",
                                   "ReverbHICreate = .text:0x80005080; // type:function size:0x4"])
    assert [line.split(" ")[0] for line in out[1:4]] == ["sndAuxCallbackReverbHI", "sndAuxCallbackPrepareReverbHI",
                                                         "sndAuxCallbackShutdownReverbHI"], out
    code = struct.pack(">2I", BLR, BLR) + struct.pack(">2I", bl(0x80004008, 0x80004000), BLR) \
        + struct.pack(">3I", 0x38A00000, bl(0x80004014, 0x80004008), BLR) + struct.pack(">2I", bl(0x8000401C, 0x80004004), BLR) \
        + struct.pack(">2I", BLR, BLR) + struct.pack(">2I", 0x806302D4, BLR)
    read = lambda a, s: code[a - 0x80004000:a - 0x80004000 + s]  # noqa: E731
    out, _ = name_functions(read, ["OSNotifyLink = .text:0x80004000; // type:function size:0x4",
                                   "OSNotifyUnlink = .text:0x80004004; // type:function size:0x4",
                                   "fn_80004008 = .text:0x80004008; // type:function size:0x8",
                                   "fn_80004010 = .text:0x80004010; // type:function size:0xC",
                                   "fn_8000401C = .text:0x8000401C; // type:function size:0x8",
                                   "OSWakeupThread = .text:0x80004024; // type:function size:0x4",
                                   "fn_80004028 = .text:0x80004028; // type:function size:0x4",
                                   "fn_8000402C = .text:0x8000402C; // type:function size:0x8"])
    names = [line.split(" ")[0] for line in out]
    assert names[3:5] == ["OSLink", "OSUnlink"] and names[2] == "fn_80004008", names
    assert names[6:] == ["OSSetThreadPriority", "OSGetThreadPriority"], names
    # the card library: the probe by its size, its drive byte and its one call; the result code by its bounds check
    code = struct.pack(">I", BLR) + struct.pack(">14I", *[0x60000000] * 4, 0x880430E3, bl(0x80005018, 0x80005000), *[0x60000000] * 7, BLR) \
        + struct.pack(">12I", 0x2C030000, *[0x60000000] * 3, 0x3860FF80, BLR, 0x1C830110, *[0x60000000] * 3, 0x80630004, BLR)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["CARDInit = .text:0x80005000; // type:function size:0x4",
                                   "fn_80005004 = .text:0x80005004; // type:function size:0x38",
                                   "fn_8000503C = .text:0x8000503C; // type:function size:0x30"])
    assert [line.split(" ")[0] for line in out[1:]] == ["CARDProbe", "CARDGetResultCode"], out
    # an early SDK's threads: the scheduler counter's two halves before OSCreateThread, OSResumeThread after it by size
    count = lambda at, step: [0, 0, 0, 0, bl(at + 16, 0x80005000), 0x808D8000, step, 0x900D8000, 0,  # noqa: E731
                              bl(at + 36, 0x80005004)] + [0] * 6
    code = struct.pack(">196I", BLR, BLR, *count(0x80005008, 0x38040001), *count(0x80005048, 0x3804FFFF),
                       bl(0x80005088, 0x80005000), 0x809D02CC, *[0] * 159, bl(0x8000530C, 0x80005004))
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["OSDisableInterrupts = .text:0x80005000; // type:function size:0x4",
                                   "OSRestoreInterrupts = .text:0x80005004; // type:function size:0x4",
                                   "fn_80005008 = .text:0x80005008; // type:function size:0x40",
                                   "fn_80005048 = .text:0x80005048; // type:function size:0x40",
                                   "OSCreateThread = .text:0x80005084; // type:function size:0x4",
                                   "fn_80005088 = .text:0x80005088; // type:function size:0x288"])
    names = [line.split(" ")[0] for line in out]
    assert names[2:4] + names[5:] == ["OSDisableScheduler", "OSEnableScheduler", "OSResumeThread"], names
    # the card library: the probe by its size, its drive byte and its one call; the result code by its bounds check
    code = struct.pack(">I", BLR) + struct.pack(">14I", *[0x60000000] * 4, 0x880430E3, bl(0x80005018, 0x80005000), *[0x60000000] * 7, BLR) \
        + struct.pack(">12I", 0x2C030000, *[0x60000000] * 3, 0x3860FF80, BLR, 0x1C830110, *[0x60000000] * 3, 0x80630004, BLR)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["CARDInit = .text:0x80005000; // type:function size:0x4",
                                   "fn_80005004 = .text:0x80005004; // type:function size:0x38",
                                   "fn_8000503C = .text:0x8000503C; // type:function size:0x30"])
    assert [line.split(" ")[0] for line in out[1:]] == ["CARDProbe", "CARDGetResultCode"], out
    # an early SDK's threads: the scheduler counter's two halves before OSCreateThread, OSResumeThread after it by size
    count = lambda at, step: [0, 0, 0, 0, bl(at + 16, 0x80005000), 0x808D8000, step, 0x900D8000, 0,  # noqa: E731
                              bl(at + 36, 0x80005004)] + [0] * 6
    code = struct.pack(">196I", BLR, BLR, *count(0x80005008, 0x38040001), *count(0x80005048, 0x3804FFFF),
                       bl(0x80005088, 0x80005000), 0x809D02CC, *[0] * 159, bl(0x8000530C, 0x80005004))
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["OSDisableInterrupts = .text:0x80005000; // type:function size:0x4",
                                   "OSRestoreInterrupts = .text:0x80005004; // type:function size:0x4",
                                   "fn_80005008 = .text:0x80005008; // type:function size:0x40",
                                   "fn_80005048 = .text:0x80005048; // type:function size:0x40",
                                   "OSCreateThread = .text:0x80005084; // type:function size:0x4",
                                   "fn_80005088 = .text:0x80005088; // type:function size:0x288"])
    names = [line.split(" ")[0] for line in out]
    assert names[2:4] + names[5:] == ["OSDisableScheduler", "OSEnableScheduler", "OSResumeThread"], names
    # DVDOpen: calls DVDConvertPathToEntrynum, then the entry (12 bytes each) gives the file's place and size
    code = struct.pack(">26I", BLR, bl(0x80005004, 0x80005000), 0x1CA3000C, 0x909F0030, 0x909F0034, 0x901F0038, *[0] * 20)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["DVDConvertPathToEntrynum = .text:0x80005000; // type:function size:0x4",
                                   "fn_80005004 = .text:0x80005004; // type:function size:0x64"])
    assert out[1].startswith("DVDOpen "), out
    # OSLink: the wrapper right after Link, whatever name its common body was given
    code = struct.pack(">10I", BLR, 0x38A00000, bl(0x80005008, 0x80005000), *[0] * 7)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["Link = .text:0x80005000; // type:function size:0x4",
                                   "__ct__1AFv = .text:0x80005004; // type:function size:0x24"])
    assert out[1].startswith("OSLink "), out
    # a debug SDK's OSCreateThread, by the mark it leaves at the stack's end
    code = struct.pack(">68I", BLR, BLR, BLR, bl(0x8000500C, 0x80005008), 0x3C60DEAE, 0x3803BABE, bl(0x80005018, 0x80005000),
                       bl(0x8000501C, 0x80005004), *[0] * 60)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["OSDisableInterrupts = .text:0x80005000; // type:function size:0x4",
                                   "OSRestoreInterrupts = .text:0x80005004; // type:function size:0x4",
                                   "OSInitContext = .text:0x80005008; // type:function size:0x4",
                                   "fn_8000500C = .text:0x8000500C; // type:function size:0x104"])
    assert out[3].startswith("OSCreateThread "), out
    # a delete by file number and its wrapper, both holding the names of the delete by name
    code = struct.pack(">5I", BLR, 0x2C1D007F, BLR, bl(0x8000500C, 0x80005004), BLR)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["CARDInit = .text:0x80005000; // type:function size:0x4",
                                   "CARDDeleteAsync = .text:0x80005004; // type:function size:0x8",
                                   "CARDDelete = .text:0x8000500C; // type:function size:0x8"])
    assert [line.split(" ")[0] for line in out[1:]] == ["CARDFastDeleteAsync", "CARDFastDelete"], out
    # the two readings of the EFB: one named as the other, the other unnamed
    peek = lambda z: (0x5460043E, 0x3C60C800, 0x5003153A, 0x38000000 | z, 0x508362A6, 0x5003B212, 0x80030000,  # noqa: E731
                      0x90050000, BLR)
    code = struct.pack(">18I", *peek(0), *peek(1))
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["GXPeekZ = .text:0x80005000; // type:function size:0x24",
                                   "fn_80005024 = .text:0x80005024; // type:function size:0x24"])
    assert [line.split(" ")[0] for line in out] == ["GXPeekARGB", "GXPeekZ"], out
    # the depth offset under another name
    code = struct.pack(">18I", 0x3880101C, 0x3860101F, *[0x60000000] * 15, BLR)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    out, _ = name_functions(read, ["GXGetViewportv = .text:0x80005000; // type:function size:0x48"])
    assert out[0].startswith("GXSetZScaleOffset ="), out
    # SN Systems' setjmp and longjmp, one alone is not enough
    code = struct.pack(">10I", 0x38630007, 0x54630038, 0x90230000, 0x94430004, BLR, 0x38630007, 0x54630038, 0x80230000, 0x84430004, BLR)
    read = lambda a, s: code[a - 0x80005000:a - 0x80005000 + s]  # noqa: E731
    both = ["fn_80005000 = .text:0x80005000; // type:function size:0x14", "fn_80005014 = .text:0x80005014; // type:function size:0x14"]
    assert [x.split(" ")[0] for x in name_functions(read, both)[0]] == ["__setjmp", "__longjmp"]
    assert name_functions(read, both[1:])[0] == both[1:]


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
