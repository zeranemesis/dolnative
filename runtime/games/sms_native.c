/* Super Mario Sunshine's own GX writers, as GX calls: functions of the game (not the SDK or J3D) that write
   registers straight into the write-gather pipe. Layouts read from the translated code (no game source in
   the decomp). */
#include <string.h>
#include "../gx_bridge.h"

static GXColor color_at(uint32_t a) { GXColor k = {ld8(a), ld8(a + 1), ld8(a + 2), ld8(a + 3)}; return k; }
static GXColorS10 color_s10_at(uint32_t a) {
    GXColorS10 k = {(int16_t)ld16(a), (int16_t)ld16(a + 2), (int16_t)ld16(a + 4), (int16_t)ld16(a + 6)};
    return k;
}

/* FifoSetFog(type, startZ, endZ, nearZ, farZ, GXColor*) and FifoSetFogRangeAdj(enable, center, table): GXSetFog's */
static void fog(uint32_t type, float s, float e, float n, float f, uint32_t color) {
    GXSetFog((GXFogType)type, s, e, n, f, color_at(color));
}
static void fog_range(uint8_t enable, uint16_t center, uint32_t table) {
    GXFogAdjTable t;
    for (int k = 0; k < 10; k++) t.r[k] = ld16(table + 2 * k);
    GXSetFogRangeAdj(enable, center, &t);
}
PPC_NATIVE(FifoSetFog__F10_GXFogTypeffff8_GXColor) {
    fog(c->r[3], (float)c->f[1].d, (float)c->f[2].d, (float)c->f[3].d, (float)c->f[4].d, c->r[4]);
}
PPC_NATIVE(FifoSetFogRangeAdj__FUcUsP14_GXFogAdjTable) { fog_range((uint8_t)c->r[3], (uint16_t)c->r[4], c->r[5]); }
/* a fog block { type, adjEnable, u16 center, startZ, endZ, nearZ, farZ, color @0x14, adj table @0x18 } */
static void fog_block(uint32_t b) {
    fog(ld8(b), u2f(ld32(b + 4)), u2f(ld32(b + 8)), u2f(ld32(b + 0xC)), u2f(ld32(b + 0x10)), b + 0x14);
    fog_range(ld8(b + 1), ld16(b + 2), b + 0x18);
}

/* ShapePacketCallBackFunc(J3DCallBackPacket*, int when): the material animations of the game's shapes. The
   packet's command { u32 kind; u32 a, b, c, d, e, f } (at packet + 12) names registers and points to values;
   when 1 (after the shape) undoes the fog the kinds 5 and 8 set. */
static void tev_s10(uint32_t reg, uint32_t p) { GXSetTevColorS10((GXTevRegID)reg, color_s10_at(p)); }
static void tev_k(uint32_t reg, uint32_t p) { GXSetTevKColor((GXTevKColorID)reg, color_at(p)); }
PPC_NATIVE(ShapePacketCallBackFunc__FP17J3DCallBackPacketi) {
    uint32_t d = ld32(c->r[3] + 12), when = c->r[4], kind = ld32(d);
    uint32_t a = ld32(d + 4), b = ld32(d + 8), cc = ld32(d + 12), dd = ld32(d + 16), e = ld32(d + 20), f = ld32(d + 24);
    c->r[3] = 1;
    if (when == 1) {
        if (kind == 5 || kind == 8) { /* GX_FOG_NONE, with the game's constants (small data 2) */
            float z = u2f(ld32(c->r[2] - 5932));
            fog(GX_FOG_NONE, z, z, z, z, c->r[2] - 5936);
        }
        return;
    }
    if (when != 0 || kind > 10) return;
    switch (kind) {
    case 0: GXSetChanMatColor((GXChannelID)(GX_COLOR0A0 + (a & 1)), color_at(b)); break;
    case 1: tev_s10(a, b); break;
    case 2: tev_s10(a, cc); tev_s10(b, dd); break;
    case 3: tev_s10(a, dd); tev_s10(b, e); tev_s10(cc, f); break;
    case 4: GXCallDisplayList(ppc_host(a), b); break;
    case 5: fog_block(a); break;
    case 6: tev_k(a, b); break;
    case 7: tev_k(a, cc); tev_k(b, dd); break;
    case 8: tev_k(b, cc); fog_block(e); break;
    case 9: tev_s10(a, b); tev_k(0, cc); break;
    case 10: tev_s10(a, cc); tev_s10(b, dd); tev_k(0, e); break;
    }
}

/* TDLTexQuad::draw: textured quads requested this frame { u16 buffer @4, count @8; positions[2] @20 (4 vertices
   of 3 floats per quad) }, which the game draws through a list it rewrites each frame (8 null vertices, then the
   indices 4i+k with texture coordinates k from a table of small data). The same quads, begun here. */
PPC_NATIVE(draw__10TDLTexQuadFv) {
    uint32_t q = c->r[3], n = ld16(q + 8);
    if (!n) return;
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_INDEX16);
    GXSetVtxDesc(GX_VA_TEX0, GX_INDEX8);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_U8, 7);
    GXSetArray(GX_VA_POS, ppc_host(ld32(q + 20 + 4 * ld16(q + 4))), n * 48, 12, false);
    GXSetArray(GX_VA_TEX0, ppc_host(c->r[13] - 30560), 8, 2, false);
    GXBegin(GX_QUADS, GX_VTXFMT0, (u16)(n * 4));
    for (uint32_t i = 0; i < n * 4; i++) {
        GXPosition1x16((u16)i);
        GXTexCoord1x8((u8)(i & 3));
    }
    GXEnd();
}

/* DOLN_SMS_STAGE=area[,episode] (testing): the first level the game starts is that one instead. Areas are the
   tables of data/stageArc.bin (0 airport, 1 dolpic, 2 bianco, 3 ricco, 4 mamma, 5 pinnaBeach, 6 sirena,
   7 delfino, 8 monte, 9 mare, 13 pinnaParco, 14 casino, 16 mareUndersea, 20-52 the secret levels, 55-60 the
   bosses); episodes index the area's scenes. TApplication (gpApplication) keeps the area at +0xE, the episode
   at +0xF; TMarDirector::setup(display, pads, area, episode) is given them and mounts the stage from them. */
#include <stdio.h>
#include <stdlib.h>
extern void g_setup__12TMarDirectorFPQ26JDrama8TDisplayPP13TMarioGamePadUcUc_orig(PPCContext* c);
PPC_NATIVE(setup__12TMarDirectorFPQ26JDrama8TDisplayPP13TMarioGamePadUcUc) {
    static int done;
    const char* s = getenv("DOLN_SMS_STAGE");
    if (!done && s && *s) {
        unsigned area = 0, episode = 0;
        sscanf(s, "%u,%u", &area, &episode);
        uint32_t app = ppc_var("gpApplication");
        fprintf(stderr, "sms: stage %u,%u instead of %u,%u\n", area, episode, c->r[6] & 0xFF, c->r[7] & 0xFF);
        if (app) { st8(app + 0xE, (uint8_t)area); st8(app + 0xF, (uint8_t)episode); }
        c->r[6] = area;
        c->r[7] = episode;
        done = 1;
    }
    g_setup__12TMarDirectorFPQ26JDrama8TDisplayPP13TMarioGamePadUcUc_orig(c);
}
