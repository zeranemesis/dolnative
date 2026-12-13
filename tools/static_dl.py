"""Static translation of the display lists a game keeps in its own data (zero emulation): at recompilation,
every list the symbols name (l_matDL, l_shadowSealDL, jpa_dl...) in the DOL and the RELs is turned into a C
function of GX calls. The runtime finds a list the game calls by its address and runs that function: its
commands are never read while the game runs.

python static_dl.py main.dol symbols.txt out.c [--iso game.iso --config config.yml]

What a list holds is read from its bytes here, once: register writes (BP, XF, CP) become the GX calls that set
the same state; primitives become draws of the list's own vertex bytes. Two things are read where the list is
when it runs: texture addresses (the module loader relocates them, or the game writes them) and the vertex
bytes. A list that holds something this tool does not translate is left out (the command processor still
reads it, and says so).
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import recomp  # noqa: E402

# also material lists (The Wind Waker's l_shadowVolMat, l_frontZMat...), numbered (l_matDL2) or with a C++ scope
# (l_matDL__Q25dWood...): a symbol that is no list is never called as one
NAME = re.compile(r"(DL\d*|_dl)(\$\d+)?$|_dl_\w+$|Mat$|DL__\w")


class Unsupported(Exception):
    pass


def f32(bits):
    return struct.unpack(">f", struct.pack(">I", bits & 0xFFFFFFFF))[0]


def cfloat(v):
    if v != v or v in (float("inf"), float("-inf")):
        raise Unsupported("float out of range")
    return repr(float(v)) + "f"


def field(v, n, s):
    return (v >> s) & ((1 << n) - 1)


FILT = {0: 0, 4: 1, 1: 2, 5: 3, 2: 4, 6: 5}  # hardware min filter -> GXTexFilter
CULL = ["GX_CULL_NONE", "GX_CULL_BACK", "GX_CULL_FRONT", "GX_CULL_ALL"]  # hardware -> GX
R2C = ["GX_COLOR0A0", "GX_COLOR1A1", "GX_COLOR0A0", "GX_COLOR1A1", "GX_COLOR0A0", "GX_ALPHA_BUMP", "GX_ALPHA_BUMPN",
       "GX_COLOR_ZERO"]
ROW_SRC = ["GX_TG_POS", "GX_TG_NRM", "GX_TG_COLOR0", "GX_TG_BINRM", "GX_TG_TANGENT"] + [f"GX_TG_TEX{i}" for i in range(8)]
TEX_MODE0, TEX_MODE1, TEX_IMAGE0, TEX_IMAGE3 = 0x80, 0x84, 0x88, 0x94


def tex_map(reg):
    """(kind, map) of a texture register of maps 0-3 (0x80-0x9B) or 4-7 (0xA0-0xBB)"""
    base = 0x80 if reg < 0xA0 else 0xA0
    off = reg - base
    return off // 4 * 4 + 0x80, off % 4 + (0 if base == 0x80 else 4)


def tev_op(v):
    bias, sub, clamp, scale, dest = field(v, 2, 16), field(v, 1, 18), field(v, 1, 19), field(v, 2, 20), field(v, 2, 22)
    if bias == 3:  # a comparison, named by scale and sub
        return f"(GXTevOp){8 + scale * 2 + sub}, GX_TB_ZERO, GX_CS_SCALE_1, {clamp}, (GXTevRegID){dest}"
    return f"(GXTevOp){sub}, (GXTevBias){bias}, (GXTevScale){scale}, {clamp}, (GXTevRegID){dest}"


class Translator:
    def __init__(self, data):
        self.data = data
        self.out = []      # C statements
        self.read = []     # (offset, length) of bytes read when the list runs (not checked)
        self.tex = {}      # map -> {kind: (value, offset)}
        self.fog = {}      # reg -> value
        self.draws = []    # (offset, opcode, count)
        self.vsize = None

    def emit(self, s):
        self.out.append("    " + s + ";")

    def flush_tex(self):
        for m, regs in sorted(self.tex.items()):
            if set(regs) != {TEX_MODE0, TEX_MODE1, TEX_IMAGE0, TEX_IMAGE3}:
                raise Unsupported(f"texture map {m} set in part")
            m0, m1, i0 = regs[TEX_MODE0][0], regs[TEX_MODE1][0], regs[TEX_IMAGE0][0]
            ptr_off = regs[TEX_IMAGE3][1] + 2  # the 24-bit value after the 0x61 and the register number
            self.read.append((ptr_off, 3))
            minf = FILT.get(field(m0, 3, 5))
            if minf is None:
                raise Unsupported("texture min filter")
            mip = 0 if minf in (0, 1) else 1
            bias = field(m0, 8, 9)
            bias = (bias - 256 if bias & 0x80 else bias) / 32.0
            self.emit(f"{{ GXTexObj o; memset(&o, 0, sizeof o); "
                      f"GXInitTexObj(&o, image(l, {ptr_off}), {field(i0, 10, 0) + 1}, {field(i0, 10, 10) + 1}, "
                      f"(GXTexFmt){field(i0, 4, 20)}, (GXTexWrapMode){field(m0, 2, 0)}, (GXTexWrapMode){field(m0, 2, 2)}, {mip}); "
                      f"GXInitTexObjLOD(&o, (GXTexFilter){minf}, (GXTexFilter){field(m0, 1, 4)}, {cfloat(field(m1, 8, 0) / 16.0)}, "
                      f"{cfloat(field(m1, 8, 8) / 16.0)}, {cfloat(bias)}, {field(m0, 1, 21)}, {1 - field(m0, 1, 8)}, "
                      f"(GXAnisotropy){field(m0, 2, 19)}); GXLoadTexObj(&o, (GXTexMapID){m}); }}")
        self.tex = {}

    def flush_fog(self):
        if not self.fog:
            return
        if set(self.fog) != {0xEE, 0xEF, 0xF0, 0xF1, 0xF2}:
            raise Unsupported("fog set in part")
        f0, f1, f2, f3, col = (self.fog[r] for r in (0xEE, 0xEF, 0xF0, 0xF1, 0xF2))
        shift = field(f2, 5, 0)
        a = f32((field(f0, 1, 19) << 31) | (field(f0, 8, 11) << 23) | (field(f0, 11, 0) << 12)) * 2.0 ** shift
        b = field(f1, 24, 0) / 8388638.0 * 2.0 ** (shift - 1)
        c = f32((field(f3, 1, 19) << 31) | (field(f3, 8, 11) << 23) | (field(f3, 11, 0) << 12))
        self.emit(f"GXSetFogParams((GXFogType){field(f3, 3, 21)}, {cfloat(a)}, {cfloat(b)}, {cfloat(c)}, "
                  f"(GXColor){{{field(col, 8, 16)}, {field(col, 8, 8)}, {field(col, 8, 0)}, 0}})")
        self.fog = {}

    def bp(self, reg, v, off):
        if reg != 0xFE and not (0x80 <= reg <= 0xBB) and not (0xEE <= reg <= 0xF2):
            self.flush_tex()
            self.flush_fog()
        if reg == 0x00:  # gen mode
            self.emit(f"GXSetNumTexGens({field(v, 4, 0)})")
            self.emit(f"GXSetNumChans({field(v, 3, 4)})")
            self.emit(f"GXSetNumTevStages({field(v, 4, 10) + 1})")
            self.emit(f"GXSetCullMode({CULL[field(v, 2, 14)]})")
            self.emit(f"GXSetNumIndStages({field(v, 3, 16)})")
        elif 0x28 <= reg <= 0x2F:  # tev orders of two stages
            s = (reg - 0x28) * 2
            for k, sh in ((0, 0), (1, 12)):
                tmap = field(v, 3, sh) if field(v, 1, sh + 6) else "GX_TEXMAP_NULL"
                self.emit(f"GXSetTevOrder((GXTevStageID){s + k}, (GXTexCoordID){field(v, 3, sh + 3)}, "
                          f"(GXTexMapID){tmap}, {R2C[field(v, 3, sh + 7)]})")
        elif 0x30 <= reg <= 0x3F:  # texture coordinate scale (indirect texturing works in its texels), bias,
            # cylindrical wrap, line and point offsets
            coord = (reg - 0x30) // 2
            if not reg & 1:
                self.su_s = (coord, v)
            else:
                if getattr(self, "su_s", (None,))[0] != coord:
                    raise Unsupported("texture coordinate scale set in part")
                sv = self.su_s[1]
                self.emit(f"GXSetTexCoordScale((GXTexCoordID){coord}, {field(sv, 16, 0) + 1}, {field(v, 16, 0) + 1})")
                self.emit(f"GXSetTexCoordBias((GXTexCoordID){coord}, {field(sv, 1, 16)}, {field(v, 1, 16)})")
                self.emit(f"GXSetTexCoordCylWrap((GXTexCoordID){coord}, {field(sv, 1, 17)}, {field(v, 1, 17)})")
                self.emit(f"GXEnableTexOffsets((GXTexCoordID){coord}, {field(sv, 1, 18)}, {field(sv, 1, 19)})")
        elif reg == 0x40:
            self.emit(f"GXSetZMode({field(v, 1, 0)}, (GXCompare){field(v, 3, 1)}, {field(v, 1, 4)})")
        elif reg == 0x41:  # blend mode, dither, colour and alpha update
            mode = ("GX_BM_SUBTRACT" if field(v, 1, 11) else "GX_BM_LOGIC" if field(v, 1, 1)
                    else "GX_BM_BLEND" if field(v, 1, 0) else "GX_BM_NONE")
            self.emit(f"GXSetBlendMode({mode}, (GXBlendFactor){field(v, 3, 8)}, (GXBlendFactor){field(v, 3, 5)}, "
                      f"(GXLogicOp){field(v, 4, 12)})")
            self.emit(f"GXSetDither({field(v, 1, 2)})")
            self.emit(f"GXSetColorUpdate({field(v, 1, 3)})")
            self.emit(f"GXSetAlphaUpdate({field(v, 1, 4)})")
        elif reg == 0x43:  # pixel engine control: the z compare location (the pixel format is the PC's own)
            self.emit(f"GXSetZCompLoc({field(v, 1, 6)})")
        elif 0x80 <= reg <= 0xBB and tex_map(reg)[0] in (TEX_MODE0, TEX_MODE1, TEX_IMAGE0, TEX_IMAGE3):
            kind, m = tex_map(reg)
            self.tex.setdefault(m, {})[kind] = (v, off)
        elif 0xC0 <= reg <= 0xDF:
            s = (reg - 0xC0) // 2
            if reg & 1 == 0:
                self.emit(f"GXSetTevColorIn((GXTevStageID){s}, (GXTevColorArg){field(v, 4, 12)}, "
                          f"(GXTevColorArg){field(v, 4, 8)}, (GXTevColorArg){field(v, 4, 4)}, (GXTevColorArg){field(v, 4, 0)})")
                self.emit(f"GXSetTevColorOp((GXTevStageID){s}, {tev_op(v)})")
            else:
                self.emit(f"GXSetTevAlphaIn((GXTevStageID){s}, (GXTevAlphaArg){field(v, 3, 13)}, "
                          f"(GXTevAlphaArg){field(v, 3, 10)}, (GXTevAlphaArg){field(v, 3, 7)}, (GXTevAlphaArg){field(v, 3, 4)})")
                self.emit(f"GXSetTevAlphaOp((GXTevStageID){s}, {tev_op(v)})")
                self.emit(f"GXSetTevSwapMode((GXTevStageID){s}, (GXTevSwapSel){field(v, 2, 0)}, (GXTevSwapSel){field(v, 2, 2)})")
        elif 0xE0 <= reg <= 0xE7:  # tev colour registers: red/alpha, then blue/green (written last: applied there)
            r = (reg - 0xE0) // 2
            if reg & 1 == 0:
                self.ra = v
            else:
                ra = getattr(self, "ra", None)
                if ra is None:
                    raise Unsupported("tev colour set in part")
                rr, aa, bb, gg = field(ra, 11, 0), field(ra, 11, 12), field(v, 11, 0), field(v, 11, 12)
                if field(v, 1, 23):  # konstant colour
                    self.emit(f"GXSetTevKColor((GXTevKColorID){r}, (GXColor){{{rr & 255}, {gg & 255}, {bb & 255}, {aa & 255}}})")
                else:
                    sx = lambda x: x - 2048 if x & 0x400 else x  # noqa: E731
                    self.emit(f"GXSetTevColorS10((GXTevRegID){r}, (GXColorS10){{{sx(rr)}, {sx(gg)}, {sx(bb)}, {sx(aa)}}})")
        elif 0xEE <= reg <= 0xF2:
            self.fog[reg] = v
        elif reg == 0xF3:
            self.emit(f"GXSetAlphaCompare((GXCompare){field(v, 3, 16)}, {field(v, 8, 0)}, (GXAlphaOp){field(v, 2, 22)}, "
                      f"(GXCompare){field(v, 3, 19)}, {field(v, 8, 8)})")
        else:
            raise Unsupported(f"BP register 0x{reg:02X}")

    def mtx_index(self, v):
        texes = ", ".join(str(field(v, 6, 6 + 6 * i)) for i in range(4))
        self.emit(f"{{ static const u8 t[8] = {{{texes}, 0xFF, 0xFF, 0xFF, 0xFF}}; GXSetCurrentMtxIndices({field(v, 6, 0)}, t); }}")

    def xf(self, addr, v):
        if addr == 0x1009:
            self.emit(f"GXSetNumChans({v & 3})")
        elif addr == 0x103F:
            self.emit(f"GXSetNumTexGens({v & 15})")
        elif addr in (0x100A, 0x100B, 0x100C, 0x100D):
            fn = "GXSetChanAmbColor" if addr < 0x100C else "GXSetChanMatColor"
            ch = "GX_COLOR0A0" if addr in (0x100A, 0x100C) else "GX_COLOR1A1"
            self.emit(f"{fn}({ch}, (GXColor){{{field(v, 8, 24)}, {field(v, 8, 16)}, {field(v, 8, 8)}, {field(v, 8, 0)}}})")
        elif 0x100E <= addr <= 0x1011:
            ch = ["GX_COLOR0", "GX_COLOR1", "GX_ALPHA0", "GX_ALPHA1"][addr - 0x100E]
            attn = "GX_AF_NONE" if not field(v, 1, 9) else "GX_AF_SPOT" if field(v, 1, 10) else "GX_AF_SPEC"
            mask = field(v, 4, 2) | field(v, 4, 11) << 4
            self.emit(f"GXSetChanCtrl({ch}, {field(v, 1, 1)}, (GXColorSrc){field(v, 1, 6)}, (GXColorSrc){field(v, 1, 0)}, "
                      f"{mask}, (GXDiffuseFn){field(v, 2, 7)}, {attn})")
        elif addr == 0x1018:
            self.mtx_index(v)
        elif 0x1040 <= addr <= 0x1047:
            i, tg = addr - 0x1040, field(v, 3, 4)
            row = field(v, 5, 7)
            if tg == 0:
                typ, src = ("GX_TG_MTX3x4" if field(v, 1, 1) else "GX_TG_MTX2x4"), ROW_SRC[row]
            elif tg == 1:
                typ, src = f"(GXTexGenType)(GX_TG_BUMP0 + {field(v, 3, 15)})", f"(GXTexGenSrc)(GX_TG_TEXCOORD0 + {field(v, 3, 12)})"
            else:
                typ, src = "GX_TG_SRTG", "GX_TG_COLOR0" if tg == 2 else "GX_TG_COLOR1"
            self.emit(f"GXSetTexCoordGenReg((GXTexCoordID){i}, {typ}, {src}, GX_FALSE, 0xFFFFFFFFu)")
        else:
            raise Unsupported(f"XF register 0x{addr:04X}")

    def run(self):
        b, pos = self.data, 0
        while pos < len(b):
            op = b[pos]
            if op == 0:
                pos += 1
            elif op == 0x61:
                if pos + 5 > len(b):
                    raise Unsupported("truncated")
                v = struct.unpack_from(">I", b, pos + 1)[0]
                self.bp(v >> 24, v & 0xFFFFFF, pos)
                pos += 5
            elif op == 0x08:
                reg, v = b[pos + 1], struct.unpack_from(">I", b, pos + 2)[0]
                if reg != 0x30:  # 0x30: the matrix indices the transform unit also gets (XF 0x1018)
                    raise Unsupported(f"CP register 0x{reg:02X}")
                pos += 6
            elif op == 0x10:
                n, addr = struct.unpack_from(">HH", b, pos + 1)
                for k in range(n + 1):
                    self.flush_tex()
                    self.flush_fog()
                    self.xf(addr + k, struct.unpack_from(">I", b, pos + 5 + 4 * k)[0])
                pos += 5 + 4 * (n + 1)
            elif 0x80 <= op <= 0xBF:
                self.flush_tex()
                self.flush_fog()
                self.draws_from(pos)
                return
            else:
                raise Unsupported(f"command 0x{op:02X}")
        self.flush_tex()
        self.flush_fog()

    def draws_from(self, start):
        """The primitives to the end: the smallest vertex size that splits them exactly (the vertex
        descriptor is the game's when it calls the list; the runtime checks it gives that size)"""
        b = self.data
        for vs in range(1, 128):
            pos, prims = start, []
            while pos < len(b):
                op = b[pos]
                if op == 0:
                    pos += 1
                    continue
                if op & 0xF8 not in (0x80, 0x90, 0x98, 0xA0, 0xA8, 0xB0, 0xB8) or pos + 3 > len(b):
                    break
                n = struct.unpack_from(">H", b, pos + 1)[0]
                if n == 0 or pos + 3 + n * vs > len(b):
                    break
                prims.append((pos, op, n))
                pos += 3 + n * vs
            else:
                if prims:
                    self.vsize = vs
                    self.draws = prims
                    for p, op, n in prims:
                        self.read.append((p + 3, n * vs))
                        self.emit(f"dolnative_draw_vertices((GXPrimitive){op & 0xF8}, (GXVtxFmt){op & 7}, {n}, l + {p + 3}, {n * vs})")
                    return
        raise Unsupported("primitives of no vertex size")


def lists_of(symbols, sections):
    """(name, section name, offset, size) of the data objects the symbols name as display lists"""
    for name, sec, off, size, rest in recomp.rel_symbols(symbols):
        if "type:object" in rest and size and sec in sections and NAME.search(name):
            yield name, sec, off, size


def called_lists(img, symbols):
    """(address, size) of the lists the DOL's code calls with constant arguments: GXCallDisplayList(list, size)
    with r3 from lis/addi (or r2/r13 plus an offset) and r4 from li, a few instructions before the call"""
    funcs = {name: addr for name, sec, addr, size, rest in recomp.rel_symbols(symbols) if "type:function" in rest}
    target = funcs.get("GXCallDisplayList")
    if target is None:
        return []

    def run(start, n, regs):
        for k in range(n):
            w = img.word(start + 4 * k)
            if w is None:
                return
            op, d, a, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
            simm = imm - 0x10000 if imm & 0x8000 else imm
            if op == 15:  # lis / addis
                regs[d] = ((imm << 16) + (regs[a] if a else 0)) & 0xFFFFFFFF if (a == 0 or regs.get(a) is not None) else None
            elif op == 14:  # li / addi
                regs[d] = (simm + (regs[a] if a else 0)) & 0xFFFFFFFF if (a == 0 or regs.get(a) is not None) else None
            elif op == 24:  # ori
                regs[a] = (regs[d] | imm) if regs.get(d) is not None else None
            elif op == 31 and (w >> 1) & 0x3FF == 444 and d == (w >> 11) & 31:  # mr
                regs[a] = regs.get(d)
            elif op == 18 or op == 16 or op == 19:  # a branch: what was known before is not any more
                for r in list(regs):
                    if r not in (2, 13):
                        regs[r] = None
            elif op in (32, 33, 34, 35, 40, 41, 42, 43, 46, 7, 12, 13, 28, 29, 20, 21, 23) or op == 31:
                regs[d if op not in (24, 28, 29, 20, 21, 23) else a] = None  # other writes: unknown

    base = {}
    if "__init_registers" in funcs:  # the small data bases
        r = {}
        run(funcs["__init_registers"], 16, r)
        base = {k: v for k, v in r.items() if k in (2, 13) and v is not None}
    found = set()
    for seg_base, data in img.segs:
        for off in range(0, len(data) - 3, 4):
            w = struct.unpack_from(">I", data, off)[0]
            if w >> 26 != 18 or w & 3 != 1:
                continue
            li = w & 0x3FFFFFC
            li = li - 0x4000000 if li & 0x2000000 else li
            if seg_base + off + li != target:
                continue
            regs = dict(base)
            run(seg_base + off - 4 * 12, 12, regs)
            addr, size = regs.get(3), regs.get(4)
            if addr and size and 0 < size <= 0x4000 and addr & 31 == 0:
                found.add((addr, size))
    # a table of lists (TP's and MKDD's JParticle: GXCallDisplayList(p_dl[type], size)): the words next to a pointer
    # to a list found above that point at other 32-byte-aligned data of the program, with the same size
    known = {a: n for a, n in found}
    for seg_base, data in img.segs:
        for off in range(0, len(data) - 3, 4):
            if struct.unpack_from(">I", data, off)[0] not in known:
                continue
            size = known[struct.unpack_from(">I", data, off)[0]]
            for k in (-2, -1, 1, 2):
                o = off + 4 * k
                if 0 <= o <= len(data) - 4:
                    a = struct.unpack_from(">I", data, o)[0]
                    if a & 31 == 0 and a not in known and any(b <= a < b + len(d) for b, d in img.segs):
                        found.add((a, size))
    return sorted(found)


def collect(dol, symbols, iso, config):
    img = recomp.load_dol(dol)
    out = []  # (module, section, address or offset, name, bytes)
    seen = set()
    for name, sec, addr, size in lists_of(symbols, (".data", ".rodata", ".sdata", ".sdata2")):
        data = next((d[addr - base:addr - base + size] for base, d in img.segs if base <= addr < base + len(d)), None)
        if data and len(data) == size:
            out.append((0, 0, addr, name, data))
            seen.add(addr)
    for addr, size in called_lists(img, symbols):
        data = next((d[addr - base:addr - base + size] for base, d in img.segs if base <= addr < base + len(d)), None)
        if addr not in seen and data and len(data) == size:
            out.append((0, 0, addr, f"list_{addr:08X}", data))
    if iso and config:
        import disc
        import rarc
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(config))))
        files = disc.list_files(iso)
        on_disc = {f.lower(): f for f in files}
        archives, index = {}, 0
        for m in recomp.read_config_modules(config):  # same order and numbering as recomp.load_rels
            obj, inner = m["object"].replace("\\", "/"), None
            if ".arc:" in obj.lower():
                obj, inner = obj.split(":", 1)
            path = on_disc.get("files/" + obj.split("files/", 1)[-1].lower())
            if path is None:
                continue
            if inner is None:
                data = disc.read_file(iso, path, files)
            else:
                if path not in archives:
                    archives[path] = {k.lower(): v for k, v in rarc.files(disc.read_file(iso, path, files)).items()}
                data = archives[path].get(inner.lower())
                if data is None:
                    continue
            index += 1
            wanted = list(lists_of(os.path.join(root, m["symbols"]), (".data", ".rodata")))
            if not wanted:
                continue
            data = rarc.yaz0(data)
            rel = recomp.parse_rel(data)
            names = recomp.split_sections(os.path.join(root, m["splits"]))
            secmap = dict(zip(names, [i for i, (o, s, e) in enumerate(rel["sections"]) if s]))
            mod = os.path.splitext(os.path.basename(m["object"]))[0]
            for name, sec, off, size in wanted:
                si = secmap.get(sec)
                if si is None:
                    continue
                o = rel["sections"][si][0]
                out.append((index, si, off, f"{mod}:{name}", data[o + off:o + off + size]))
    return out


def c_ident(name):
    return re.sub(r"\W", "_", name)


def write(lists, path):
    funcs, table, left = [], [], []
    for mod, sec, addr, name, data in lists:
        t = Translator(data)
        try:
            t.run()
        except Unsupported as e:
            left.append(f"{name}: {e}")
            continue
        ident = f"dl_{c_ident(name)}_{mod}_{addr:X}"
        check = bytearray(data)
        for off, n in t.read:
            check[off:off + n] = bytes(n)
        body = "\n".join(t.out)
        # the primitives were split for this vertex size: the game's vertex format must give it
        check_vs = "".join(f"    if (dolnative_vertex_size((GXVtxFmt){f}) != {t.vsize}) return false;\n"
                           for f in sorted({op & 7 for p, op, n in t.draws}))
        funcs.append(f"/* {name}, {len(data)} bytes */\nstatic const u8 {ident}_bytes[{len(data)}] = {{"
                     + ", ".join(str(x) for x in check) + "};\n"
                     f"static const u16 {ident}_read[] = {{{', '.join(f'{o}, {n}' for o, n in t.read) or '0, 0'}}};\n"
                     f"static bool {ident}(const u8* l) {{\n{check_vs}{body}\n    return true;\n}}\n")
        table.append(f"    {{{mod}, {sec}, 0x{addr:08X}u, {len(data)}, {t.vsize or 0}, {ident}_bytes, {ident}_read, "
                     f"{len(t.read)}, {ident}}},")
    with open(path, "w", encoding="utf-8") as f:
        f.write("/* Display lists of the game's data, translated by tools/static_dl.py. Generated. */\n"
                '#include "static_dl.h"\n\n' + "\n".join(funcs)
                + "\nconst StaticDL static_dls[] = {\n" + "\n".join(table) + "\n    {0, 0, 0, 0, 0, 0, 0, 0, 0}\n};\n"
                f"const unsigned static_dl_count = {len(table)};\n")
    return len(table), left


def _selftest():
    t = Translator(bytes([0x61, 0xF3, 0x3F, 0x00, 0x80, 0x98, 0, 2, 1, 2, 3, 4, 0, 0]))
    t.run()
    assert "GXSetAlphaCompare((GXCompare)7, 128, (GXAlphaOp)0, (GXCompare)7, 0)" in t.out[0], t.out
    assert t.vsize == 2 and t.draws == [(5, 0x98, 2)]
    t = Translator(bytes([0x61, 0x12, 0, 0, 0]))
    try:
        t.run()
        raise AssertionError("an unknown register must be refused")
    except Unsupported:
        pass


def main():
    _selftest()
    ap = argparse.ArgumentParser()
    ap.add_argument("dol")
    ap.add_argument("symbols")
    ap.add_argument("out")
    ap.add_argument("--iso")
    ap.add_argument("--config")
    args = ap.parse_args()
    n, left = write(collect(args.dol, args.symbols, args.iso, args.config), args.out)
    print(f"{n} display lists translated" + (f", {len(left)} not:" if left else ""))
    for line in left:
        print("  " + line)


if __name__ == "__main__":
    main()
