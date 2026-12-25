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
#include <math.h>
extern void g_setup__12TMarDirectorFPQ26JDrama8TDisplayPP13TMarioGamePadUcUc_orig(PPCContext* c);
extern void aurora_copy_to_ram_at(const void* dest);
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
    aurora_copy_to_ram_at(NULL); /* the last level's goop maps */
    g_setup__12TMarDirectorFPQ26JDrama8TDisplayPP13TMarioGamePadUcUc_orig(c);
}

/* ---- The goop. Each layer is an 8-bit map in RAM that the game redraws through the EFB every frame (stamps, fading),
   copies back, and whose polluted texels it counts with the GPU's pixel counter: GXReadPixMetric at the draw sync, less
   one quad per triangle. No such counter here: it read 0, the game took every layer for clean and removed the goop.
   The count is made from the map itself, which the copy also brings back to RAM (the game walks on it: isPolluted). */
extern void g_initTexImage__15TPollutionLayerFPCc_orig(PPCContext* c);
PPC_NATIVE(initTexImage__15TPollutionLayerFPCc) {
    uint32_t layer = c->r[3];
    g_initTexImage__15TPollutionLayerFPCc_orig(c);
    aurora_copy_to_ram_at(ppc_host(ld32(layer + 84)));
}
/* Bowser's bath: its waves are the depths of what is drawn from above, copied (Z24X8) and read back by makeHeightMap */
extern void g_prerender__22TBathWaterMeshRendererFPQ26JDrama9TGraphicsRC12TBathtubDataPP10TBathWaterPP16TBathWaterParamsi_orig(PPCContext* c);
PPC_NATIVE(prerender__22TBathWaterMeshRendererFPQ26JDrama9TGraphicsRC12TBathtubDataPP10TBathWaterPP16TBathWaterParamsi) {
    aurora_copy_to_ram_at(ppc_host(ld32(c->r[3] + 0x800A4)));
    g_prerender__22TBathWaterMeshRendererFPQ26JDrama9TGraphicsRC12TBathtubDataPP10TBathWaterPP16TBathWaterParamsi_orig(c);
}
/* Is Mario hidden? The game draws him with the alpha 0x10, stops the GPU here and reads the pixel in his middle
   (TMario::drawSyncCallback): anything else shows his silhouette, the "?" of the hidden enemies, and moves the camera. */
extern void g_perform__11TAlphaCatchFUlPQ26JDrama9TGraphics_orig(PPCContext* c);
PPC_NATIVE(perform__11TAlphaCatchFUlPQ26JDrama9TGraphics) {
    extern void aurora_peek_here(uint16_t x, uint16_t y);
    extern int ppc_redrawing;
    if (ppc_redrawing) return; /* it only asks, and an image added has no answer */
    uint32_t mario = c->r[4] & 8 ? ld32(ppc_var("gpMarioOriginal")) : 0;
    if (mario) {
        float x = u2f(ld32(mario + 1104)), y = u2f(ld32(mario + 1108));
        if (x >= 0 && y >= 0 && x < 640 && y < 528) aurora_peek_here((uint16_t)x, (uint16_t)y);
    }
    g_perform__11TAlphaCatchFUlPQ26JDrama9TGraphics_orig(c);
}
/* The console's EFB always has 528 lines; the picture's here has the game's (448): a 512x512 map (the airport's, Delfino's)
   was cut and stretched back at every image, and slid out of itself in a second. Drawn apart, at its own size. */
extern void GXCreateFrameBuffer(uint32_t width, uint32_t height);
extern void GXRestoreFrameBuffer(void);
static int goop_apart;
extern void g_countTexDegree__22TPollutionCounterLayerFi_orig(PPCContext* c);
PPC_NATIVE(countTexDegree__22TPollutionCounterLayerFi) {
    uint32_t counter = c->r[3], no = c->r[4];
    if (!goop_apart && ld8(ld32(counter + 376) + no)) {
        uint32_t map = ld32(ld32(ld32(counter + 20) + 4 * no) + 88);
        GXCreateFrameBuffer(ld16(map + 2), ld16(map + 4));
        goop_apart = 1;
    }
    g_countTexDegree__22TPollutionCounterLayerFi_orig(c);
}
extern void g_perform__Q26JDrama11TEfbCtrlTexFUlPQ26JDrama9TGraphics_orig(PPCContext* c);
PPC_NATIVE(perform__Q26JDrama11TEfbCtrlTexFUlPQ26JDrama9TGraphics) { /* its flag 8 copies what was drawn to the map */
    int copies = c->r[4] & 8;
    g_perform__Q26JDrama11TEfbCtrlTexFUlPQ26JDrama9TGraphics_orig(c);
    if (goop_apart && copies) GXRestoreFrameBuffer(), goop_apart = 0;
}
static uint8_t goop_texel(const uint8_t* map, uint32_t w, int x, int y) { /* GX_TF_I8: tiles of 8x4 */
    return map[((uint32_t)y / 4 * (w / 8) + (uint32_t)x / 8) * 32 + (uint32_t)(y & 3) * 8 + (uint32_t)(x & 7)];
}
/* what initGXforPollutionLayer's stages leave above 0, with this frame's fading */
static int32_t goop_in_layer(uint32_t layer) {
    uint32_t n = ld32(layer + 92) * ld32(layer + 96), type = ld16(layer + 48), least = ld8(layer + 133), fade = ld8(layer + 132);
    const uint8_t* map = ppc_host(ld32(layer + 84));
    int32_t count = 0;
    if (type == 7) least = 0, fade = 0;             /* grows back */
    else if (ld16(layer + 50) & 2) least = 256, fade = 2;
    for (uint32_t i = 0; i < n; i++) count += map[i] > (map[i] < least ? fade : 0);
    return count;
}
static uint32_t goop_call(PPCContext* c, uint32_t object, uint32_t slot, float f1) {
    c->r[3] = object;
    c->f[1].d = c->ps1[1] = f1;
    ppc_call_indirect(c, ld32(ld32(object) + slot));
    return c->r[3];
}
/* the polluted texels under a buried object's shapes: its triangles seen from above, one pixel for 32 units */
static int32_t goop_on_object(PPCContext* c, uint32_t object) {
    uint32_t layer = ld32(object + 52), origin = ld32(object + 12) + 64, points = ld32(ld32(layer + 36) + 76);
    uint32_t w = ld32(layer + 92), h = ld32(layer + 96);
    const uint8_t* map = ppc_host(ld32(layer + 84));
    float ox = u2f(ld32(origin)), oz = u2f(ld32(origin + 8));
    float s0 = (float)(int32_t)goop_call(c, layer, 56, 0.f), s1 = (float)(int32_t)goop_call(c, layer, 56, 32000.f);
    float t0 = (float)(int32_t)goop_call(c, layer, 60, 0.f), t1 = (float)(int32_t)goop_call(c, layer, 60, 32000.f);
    int32_t count = 0;
    for (uint32_t k = 0; k < ld32(object + 24); k++) {
        uint32_t shape = ld32(ld32(object + 28) + 4 * k), stride = 0, at = 0, type = 0;
        static const uint8_t size[4] = {0, 1, 1, 2};
        for (uint32_t d = ld32(shape + 44); ld32(d) != 255; d += 8) {
            if (ld32(d) == 9) at = stride, type = ld32(d + 4);
            stride += size[ld32(d + 4) & 3];
        }
        if (type < 2 || type > 3) continue;
        for (uint32_t m = 0; m < ld16(shape + 6); m++) {
            uint32_t draw = ld32(ld32(shape + 56) + 4 * m), p = ld32(draw + 8), end = p + ld32(draw + 4);
            while (p + 3 <= end && ((ld8(p) & 0xF8) == 0x98 || (ld8(p) & 0xF8) == 0xA0)) {
                int fan = (ld8(p) & 0xF8) == 0xA0;
                uint32_t n = ld16(p + 1);
                float x[3], y[3];
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t v = p + 3 + i * stride + at, q = points + 12 * (type == 2 ? ld8(v) : ld16(v));
                    if (i > 2) {
                        if (!fan) x[0] = x[1], y[0] = y[1];
                        x[1] = x[2], y[1] = y[2];
                    }
                    uint32_t j = i < 2 ? i : 2;
                    x[j] = (u2f(ld32(q)) - ox) / 32.f, y[j] = (u2f(ld32(q + 8)) - oz) / 32.f;
                    if (i < 2) continue;
                    float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
                    if (area == 0.f) continue;
                    int x0 = (int)fmaxf(0.f, fminf(x[0], fminf(x[1], x[2]))), x1 = (int)fminf(639.f, fmaxf(x[0], fmaxf(x[1], x[2])));
                    int y0 = (int)fmaxf(0.f, fminf(y[0], fminf(y[1], y[2]))), y1 = (int)fminf(527.f, fmaxf(y[0], fmaxf(y[1], y[2])));
                    for (int b = y0; b <= y1; b++)
                        for (int a = x0; a <= x1; a++) {
                            float X = (float)a + .5f, Y = (float)b + .5f, sign = area > 0.f ? 1.f : -1.f;
                            int in = 1;
                            for (int e = 0; e < 3; e++) {
                                int f = e == 2 ? 0 : e + 1;
                                in &= ((x[f] - x[e]) * (Y - y[e]) - (X - x[e]) * (y[f] - y[e])) * sign > 0.f;
                            }
                            if (!in) continue;
                            int s = (int)floorf(s0 + (s1 - s0) * (X * 32.f + ox) / 32000.f);
                            int t = (int)floorf(t0 + (t1 - t0) * (Y * 32.f + oz) / 32000.f);
                            if (s >= 0 && t >= 0 && s < (int)w && t < (int)h) count += goop_texel(map, w, s, t) > 0;
                        }
                }
                p += 3 + n * stride;
            }
        }
    }
    return count;
}
PPC_NATIVE(drawSyncCallback__21TPollutionCounterBaseFUs) {
    uint32_t counter = c->r[3], objects = ld32(ld32(counter) + 12) == ppc_func_addr("getCounterNo__20TPollutionCounterObjCFUl");
    c->r[4] &= 0xFFFF;
    ppc_call_indirect(c, ld32(ld32(counter) + 12));
    uint32_t no = c->r[3], what = ld32(ld32(counter + 20) + 4 * no);
    int32_t n = objects ? goop_on_object(c, what) : goop_in_layer(what);
    static int trace = -1;
    if (trace < 0) trace = getenv("DOLN_TRACE_GOOP") != NULL;
    if (trace && (int32_t)ld32(ld32(ld32(counter + 12) + 4 * no)) != n) {
        fprintf(stderr, "goop: %s %u: %d", objects ? "object" : "layer", no, n);
        if (!objects && n > 0) { /* and where: the polluted texel nearest their middle */
            uint32_t w = ld32(what + 92), h = ld32(what + 96);
            const uint8_t* map = ppc_host(ld32(what + 84));
            double ms = 0, mt = 0, best = 1e30;
            int s = 0, t = 0;
            for (int pass = 0; pass < 2; pass++)
                for (int i = 0; i < (int)(w * h); i++)
                    if (goop_texel(map, w, i % (int)w, i / (int)w) > 0) {
                        double a = i % (int)w, b = i / (int)w, d = (a - ms) * (a - ms) + (b - mt) * (b - mt);
                        if (!pass) ms += a / n, mt += b / n;
                        else if (d < best) best = d, s = (int)a, t = (int)b;
                    }
            float s0 = (float)(int32_t)goop_call(c, what, 56, 0.f), s1 = (float)(int32_t)goop_call(c, what, 56, 32000.f);
            float t0 = (float)(int32_t)goop_call(c, what, 60, 0.f), t1 = (float)(int32_t)goop_call(c, what, 60, 32000.f);
            fprintf(stderr, " at x %.0f z %.0f (map %ux%u)", ((float)s - s0) * 32000.f / (s1 - s0), ((float)t - t0) * 32000.f / (t1 - t0), w, h);
        }
        fprintf(stderr, "\n");
    }
    st32(ld32(ld32(counter + 12) + 4 * no), (uint32_t)n);
}

/* 16:9: the file select's labels and menus sit over its 3D blocks and sign, near the sides of the 4:3 picture: carried
   to the screen's edges they left the blocks behind ("New" off file A, the OPTIONS arrow off its sign). */
extern void vi_hud_centre(void);
extern void g_perform__9TCardLoadFUlPQ26JDrama9TGraphics_orig(PPCContext* c);
/* added after the other games were translated: their table.c has no "not in this game" stub for it yet, so the linker
   falls back to this one (shortcut: drop it once every game is translated again) */
void sms_no_cardload(PPCContext* c) { ppc_fatal(c, 0, "a Super Mario Sunshine function is not in this game"); }
#pragma comment(linker, "/alternatename:g_initTexImage__15TPollutionLayerFPCc_orig=sms_no_cardload")
#pragma comment(linker, "/alternatename:g_prerender__22TBathWaterMeshRendererFPQ26JDrama9TGraphicsRC12TBathtubDataPP10TBathWaterPP16TBathWaterParamsi_orig=sms_no_cardload")
#pragma comment(linker, "/alternatename:g_perform__11TAlphaCatchFUlPQ26JDrama9TGraphics_orig=sms_no_cardload")
#pragma comment(linker, "/alternatename:g_countTexDegree__22TPollutionCounterLayerFi_orig=sms_no_cardload")
#pragma comment(linker, "/alternatename:g_perform__Q26JDrama11TEfbCtrlTexFUlPQ26JDrama9TGraphics_orig=sms_no_cardload")
#pragma comment(linker, "/alternatename:g_perform__9TCardLoadFUlPQ26JDrama9TGraphics_orig=sms_no_cardload")
PPC_NATIVE(perform__9TCardLoadFUlPQ26JDrama9TGraphics) {
    vi_hud_centre();
    g_perform__9TCardLoadFUlPQ26JDrama9TGraphics_orig(c);
}
