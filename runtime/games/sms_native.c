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
static void sms_fps_reset(void);
extern void aurora_copy_to_ram_at(const void* dest);
PPC_NATIVE(setup__12TMarDirectorFPQ26JDrama8TDisplayPP13TMarioGamePadUcUc) {
    static int done;
    sms_fps_reset();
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

/* ---- Super Mario Sunshine high-FPS mode (DOLN_SMS_FPS=60|120|144) ----
   Decouples rendering/presentation (at target_fps, e.g. 144 Hz) from the game's fixed 30 Hz simulation:
   - TVideo::waitForRetrace paces frames at target_fps via vi_wait_target_fps while keeping VI retraces,
     OSAlarms, THP movies and JAudio1 on the authentic 50/59.94 Hz real-time clock.
   - TMarDirector::direct runs simulation ticks at exactly 30.0 Hz (0 physics/timer drift) and re-runs
     only the pure JDrama draw pass on intermediate visual frames.
   - J3DModel::viewCalc already double-buffers previous (mpDrawMtxBuf[0]) and current (mpDrawMtxBuf[1])
     view-space matrices; on intermediate frames we interpolate mpDrawMtxBuf[1] / mpNrmMtxBuf[1] and
     j3dSys.mViewMtx at alpha in (0, 1), and restore curr before the next simulation tick. */

extern double vi_target_fps(void);
extern void vi_register_fps_callback(void (*cb)(double fps));
static void sms_on_fps_change(double fps) { (void)fps; sms_fps_reset(); }

static double sms_target_fps(void) {
    static int registered;
    if (!registered) {
        vi_register_fps_callback(sms_on_fps_change);
        registered = 1;
    }
    return vi_target_fps();
}

typedef struct {
    uint32_t prev_draw, curr_draw;
    uint32_t prev_nrm, curr_nrm;
    uint16_t n_mtx;
    uint8_t dirty;
    uint32_t draw_off; /* offset in floats inside saved_draw */
    uint32_t nrm_off;  /* offset in floats inside saved_nrm */
} SmsModelSnap;

#define SMS_MAX_MODELS 2048
static SmsModelSnap sms_models[SMS_MAX_MODELS];
static uint32_t sms_model_count;
static float* sms_saved_draw;
static uint32_t sms_saved_draw_cap, sms_saved_draw_len;
static float* sms_saved_nrm;
static uint32_t sms_saved_nrm_cap, sms_saved_nrm_len;
static int sms_matrices_interpolated;
static int sms_matrices_snapped;

static float sms_view_prev[12], sms_view_curr[12];
static int sms_view_valid;
static uint32_t sms_j3dsys_addr;

static double sms_sim_accum = 1.0;
static int sms_is_sim_frame = 1;
static int sms_in_mar_director = 0;
static float sms_cur_alpha = 1.0f;
static uint32_t sms_last_direct_ret = 1;
extern void vi_set_high_fps_mode(int active);

static void sms_restore_matrices(void) {
    if (!sms_matrices_interpolated) return;
    for (uint32_t i = 0; i < sms_model_count; i++) {
        SmsModelSnap* m = &sms_models[i];
        if (!m->dirty) continue;
        uint32_t nf_draw = (uint32_t)m->n_mtx * 12u;
        uint32_t nf_nrm = (uint32_t)m->n_mtx * 9u;
        if (m->curr_draw >= 0x80000000u && m->curr_draw + nf_draw * 4u <= 0x81800000u) {
            const float* src = sms_saved_draw + m->draw_off;
            for (uint32_t k = 0; k < nf_draw; k++) st32(m->curr_draw + k * 4u, f2u(src[k]));
        }
        if (m->curr_nrm >= 0x80000000u && m->curr_nrm + nf_nrm * 4u <= 0x81800000u) {
            const float* src = sms_saved_nrm + m->nrm_off;
            for (uint32_t k = 0; k < nf_nrm; k++) st32(m->curr_nrm + k * 4u, f2u(src[k]));
        }
    }
    if (sms_view_valid && sms_j3dsys_addr) {
        for (uint32_t k = 0; k < 12; k++) st32(sms_j3dsys_addr + k * 4u, f2u(sms_view_curr[k]));
    }
    sms_matrices_interpolated = 0;
}

static void sms_fps_reset(void) {
    sms_restore_matrices();
    sms_model_count = 0;
    sms_saved_draw_len = 0;
    sms_saved_nrm_len = 0;
    sms_matrices_snapped = 0;
    sms_view_valid = 0;
    sms_sim_accum = 1.0;
    sms_is_sim_frame = 1;
    sms_in_mar_director = 0;
    sms_cur_alpha = 1.0f;
    sms_last_direct_ret = 1;
    vi_set_high_fps_mode(0);
}

static void sms_ensure_float_buf(float** buf, uint32_t* cap, uint32_t need) {
    if (need <= *cap) return;
    uint32_t ncap = *cap ? *cap * 2 : 65536;
    while (ncap < need) ncap *= 2;
    *buf = (float*)realloc(*buf, (size_t)ncap * sizeof(float));
    *cap = ncap;
}

extern void gx_slerp_mtx34(const float pf[12], const float cf[12], float alpha, float out[12]);
static inline void sms_interp_mtx34(const float pf[12], const float cf[12], float alpha, float out[12]) {
    gx_slerp_mtx34(pf, cf, alpha, out);
}

static void sms_apply_interpolation(float alpha) {
    sms_cur_alpha = alpha;
    if (!sms_matrices_snapped) {
        sms_saved_draw_len = 0;
        sms_saved_nrm_len = 0;
        for (uint32_t i = 0; i < sms_model_count; i++) {
            SmsModelSnap* m = &sms_models[i];
            uint32_t nf_draw = (uint32_t)m->n_mtx * 12u;
            uint32_t nf_nrm = (uint32_t)m->n_mtx * 9u;
            int draw_valid = (m->prev_draw >= 0x80000000u && m->prev_draw + nf_draw * 4u <= 0x81800000u &&
                              m->curr_draw >= 0x80000000u && m->curr_draw + nf_draw * 4u <= 0x81800000u);
            if (!draw_valid) {
                m->dirty = 0;
                continue;
            }
            int nrm_valid = (m->prev_nrm >= 0x80000000u && m->prev_nrm + nf_nrm * 4u <= 0x81800000u &&
                             m->curr_nrm >= 0x80000000u && m->curr_nrm + nf_nrm * 4u <= 0x81800000u);
            /* Fast static-model skip: ~85-90% of Delfino Plaza models don't move between 30 Hz ticks */
            if (memcmp(ppc_host_rd(m->prev_draw), ppc_host_rd(m->curr_draw), (size_t)nf_draw * 4u) == 0 &&
                (!nrm_valid || memcmp(ppc_host_rd(m->prev_nrm), ppc_host_rd(m->curr_nrm), (size_t)nf_nrm * 4u) == 0)) {
                m->dirty = 0;
                continue;
            }
            m->dirty = 1;
            sms_ensure_float_buf(&sms_saved_draw, &sms_saved_draw_cap, sms_saved_draw_len + nf_draw);
            sms_ensure_float_buf(&sms_saved_nrm, &sms_saved_nrm_cap, sms_saved_nrm_len + nf_nrm);
            m->draw_off = sms_saved_draw_len;
            m->nrm_off = sms_saved_nrm_len;
            float* dst = sms_saved_draw + m->draw_off;
            for (uint32_t k = 0; k < nf_draw; k++) dst[k] = u2f(ld32(m->curr_draw + k * 4u));
            if (nrm_valid) {
                float* ndst = sms_saved_nrm + m->nrm_off;
                for (uint32_t k = 0; k < nf_nrm; k++) ndst[k] = u2f(ld32(m->curr_nrm + k * 4u));
            }
            sms_saved_draw_len += nf_draw;
            sms_saved_nrm_len += nf_nrm;
        }
        sms_matrices_snapped = 1;
    }
    for (uint32_t i = 0; i < sms_model_count; i++) {
        SmsModelSnap* m = &sms_models[i];
        if (!m->dirty) continue;
        uint32_t nf_draw = (uint32_t)m->n_mtx * 12u;
        uint32_t nf_nrm = (uint32_t)m->n_mtx * 9u;
        const float* curr_all = sms_saved_draw + m->draw_off;
        for (uint16_t j = 0; j < m->n_mtx; j++) {
            uint32_t p_off = m->prev_draw + (uint32_t)j * 48u;
            uint32_t c_off = m->curr_draw + (uint32_t)j * 48u;
            const float* cf = curr_all + (uint32_t)j * 12u;
            float pf[12];
            int non_zero = 0;
            for (int k = 0; k < 12; k++) {
                pf[k] = u2f(ld32(p_off + (uint32_t)k * 4u));
                if (pf[k] != 0.0f) non_zero = 1;
            }
            if (!non_zero || memcmp(pf, cf, 48) == 0) {
                continue;
            }
            float dx = cf[3] - pf[3], dy = cf[7] - pf[7], dz = cf[11] - pf[11];
            if (fabsf(dx) > 300.0f || fabsf(dy) > 300.0f || fabsf(dz) > 300.0f) {
                for (int k = 0; k < 12; k++) st32(c_off + (uint32_t)k * 4u, f2u(cf[k]));
            } else {
                float out[12];
                sms_interp_mtx34(pf, cf, alpha, out);
                for (int k = 0; k < 12; k++) st32(c_off + (uint32_t)k * 4u, f2u(out[k]));
            }
        }
        if (m->prev_nrm >= 0x80000000u && m->prev_nrm + nf_nrm * 4u <= 0x81800000u &&
            m->curr_nrm >= 0x80000000u && m->curr_nrm + nf_nrm * 4u <= 0x81800000u) {
            const float* cn_all = sms_saved_nrm + m->nrm_off;
            for (uint32_t k = 0; k < nf_nrm; k++) {
                float p = u2f(ld32(m->prev_nrm + k * 4u));
                float q = cn_all[k];
                if (p == q) continue;
                float v = (fabsf(q - p) > 1.5f) ? q : (p + (q - p) * alpha);
                st32(m->curr_nrm + k * 4u, f2u(v));
            }
        }
    }
    sms_matrices_interpolated = 1;
}

extern void g_viewCalc__8J3DModelFv_orig(PPCContext* c);
PPC_NATIVE(viewCalc__8J3DModelFv) {
    if (sms_target_fps() > 0.0 && sms_in_mar_director && !sms_is_sim_frame) return;
    uint32_t model = c->r[3];
    g_viewCalc__8J3DModelFv_orig(c);
    if (sms_target_fps() <= 0.0 || !sms_in_mar_director || !sms_is_sim_frame) return;
    if (sms_model_count >= SMS_MAX_MODELS) return;
    uint32_t model_data = ld32(model + 4);
    if (model_data < 0x80000000u || model_data >= 0x81800000u) return;
    uint16_t n_mtx = ld16(model_data + 152);
    if (!n_mtx || n_mtx > 256) return;
    uint32_t view_no = ld32(model + 124);
    if (view_no > 8) return;
    uint32_t buf0_arr = ld32(model + 96), buf1_arr = ld32(model + 100);
    uint32_t nrm0_arr = ld32(model + 104), nrm1_arr = ld32(model + 108);
    if (buf0_arr < 0x80000000u || buf1_arr < 0x80000000u) return;
    uint32_t prev_draw = ld32(buf0_arr + view_no * 4u);
    uint32_t curr_draw = ld32(buf1_arr + view_no * 4u);
    uint32_t prev_nrm = nrm0_arr >= 0x80000000u ? ld32(nrm0_arr + view_no * 4u) : 0;
    uint32_t curr_nrm = nrm1_arr >= 0x80000000u ? ld32(nrm1_arr + view_no * 4u) : 0;
    if (prev_draw == curr_draw) return;
    /* Deduplicate if the same buffer was already recorded this sim tick */
    for (uint32_t i = 0; i < sms_model_count; i++) {
        if (sms_models[i].curr_draw == curr_draw) return;
    }
    SmsModelSnap* m = &sms_models[sms_model_count++];
    m->prev_draw = prev_draw;
    m->curr_draw = curr_draw;
    m->prev_nrm = prev_nrm;
    m->curr_nrm = curr_nrm;
    m->n_mtx = n_mtx;
    m->draw_off = 0;
    m->nrm_off = 0;
}

/* Pure render pass of TMarDirector::direct (L_80291AC0): calls perform(-1, &graphics) on the stage's
   draw perform lists (+64, +56, +60, +28, +32, +36) without touching simulation or game state. */
static void sms_call_perform(PPCContext* c, uint32_t obj, uint32_t graphics_ea) {
    if (obj < 0x80000000u || obj >= 0x81800000u) return;
    uint32_t vt = ld32(obj);
    if (vt < 0x80000000u || vt >= 0x81800000u) return;
    uint32_t fn = ld32(vt + 32);
    if (fn < 0x80000000u || fn >= 0x81800000u) return;
    c->r[3] = obj;
    c->r[4] = 0xFFFFFFFCu; /* clear MOVE (0x1) & CALC_ANIM (0x2): pure draw/entry, zero particle/anim speedup */
    c->r[5] = graphics_ea;
    ppc_call_indirect(c, fn);
}

static void sms_render_only_pass(PPCContext* c, uint32_t dir) {
    uint32_t saved_r1 = c->r[1];
    uint32_t sp = (saved_r1 - 384u) & ~15u;
    c->r[1] = sp;
    uint32_t gfx = sp + 88u;
    memset(ppc_host(gfx), 0, 260);
    /* Initialize JDrama::TGraphics identical to TMarDirector::direct (0x8029175C..0x802917CC):
       3x zero JUTRect at +68/+84/+100, 4x4 identity at +116, 3x4 identity at +180, -1 at +244 */
    uint32_t one = f2u(1.0f);
    st32(gfx + 116u + 0u * 4u, one);
    st32(gfx + 116u + 5u * 4u, one);
    st32(gfx + 116u + 10u * 4u, one);
    st32(gfx + 116u + 15u * 4u, one);
    st32(gfx + 180u + 0u * 4u, one);
    st32(gfx + 180u + 5u * 4u, one);
    st32(gfx + 180u + 10u * 4u, one);
    st32(gfx + 244u, 0xFFFFFFFFu);
    st16(gfx + 252u, 0);
    st16(gfx, 0);

    sms_call_perform(c, ld32(dir + 64u), gfx);
    sms_call_perform(c, ld32(dir + 56u), gfx);
    sms_call_perform(c, ld32(dir + 60u), gfx);
    sms_call_perform(c, ld32(dir + 28u), gfx);
    /* Replicate TMarDirector::direct's exact guard before dir+32 (mirror/special effect pass, 0x80291B38) */
    {
        int run32 = 0;
        uint32_t p0 = ld32(c->r[13] - 25096u);
        if (p0 >= 0x80000000u && p0 < 0x81800000u) {
            float f0 = u2f(ld32(p0 + 72u));
            float f31 = u2f(ld32(c->r[2] - 1904u));
            if (f0 > f31) run32 = 1;
        }
        if (!run32) {
            uint32_t p1 = ld32(c->r[13] - 29016u);
            if (p1 >= 0x80000000u && p1 < 0x81800000u && (int16_t)ld16(p1 + 712u) != -1) run32 = 1;
        }
        if (run32) sms_call_perform(c, ld32(dir + 32u), gfx);
    }
    sms_call_perform(c, ld32(dir + 36u), gfx);
    extern void g_GXInvalidateTexAll(PPCContext* c);
    g_GXInvalidateTexAll(c);
    /* Re-populate J3DDrawBuffers and shadow/effect queues (dir+44/72 + dir+52) so every
       frame (visual or sim) has every actor, prop and shadow cleanly submitted. */
    st16(gfx, 0);
    uint32_t gx_list = (ld16(dir + 78u) & 1u) ? ld32(dir + 72u) : ld32(dir + 44u);
    sms_call_perform(c, gx_list, gfx);
    sms_call_perform(c, ld32(dir + 52u), gfx);
    c->r[1] = saved_r1;
}

/* Intercept TJ3DSysSetViewMtx::perform so the interpolated camera view matrix is applied to BOTH
   TGraphics::mViewMtx (gfx+180) and j3dSys.mViewMtx during intermediate 144 FPS frames — keeping water,
   goop, shadows, skybox and particles 100% locked to J3D models. */
extern void g_perform__17TJ3DSysSetViewMtxFUlPQ26JDrama9TGraphics_orig(PPCContext* c);
PPC_NATIVE(perform__17TJ3DSysSetViewMtxFUlPQ26JDrama9TGraphics) {
    uint32_t flags = c->r[4], gfx = c->r[5];
    if (sms_target_fps() <= 0.0 || !sms_in_mar_director || !(flags & 4u)) {
        g_perform__17TJ3DSysSetViewMtxFUlPQ26JDrama9TGraphics_orig(c);
        return;
    }
    if (!sms_j3dsys_addr) sms_j3dsys_addr = ppc_var("j3dSys");
    if (sms_is_sim_frame) {
        g_perform__17TJ3DSysSetViewMtxFUlPQ26JDrama9TGraphics_orig(c);
        if (sms_j3dsys_addr) {
            if (sms_view_valid) memcpy(sms_view_prev, sms_view_curr, sizeof sms_view_prev);
            for (int k = 0; k < 12; k++) sms_view_curr[k] = u2f(ld32(sms_j3dsys_addr + (uint32_t)k * 4u));
            if (!sms_view_valid) { memcpy(sms_view_prev, sms_view_curr, sizeof sms_view_prev); sms_view_valid = 1; }
        }
    } else if (sms_view_valid && sms_j3dsys_addr) {
        float dx = sms_view_curr[3] - sms_view_prev[3];
        float dy = sms_view_curr[7] - sms_view_prev[7];
        float dz = sms_view_curr[11] - sms_view_prev[11];
        float out[12];
        if (fabsf(dx) > 300.0f || fabsf(dy) > 300.0f || fabsf(dz) > 300.0f) {
            memcpy(out, sms_view_curr, sizeof out);
        } else {
            sms_interp_mtx34(sms_view_prev, sms_view_curr, sms_cur_alpha, out);
        }
        for (int k = 0; k < 12; k++) {
            uint32_t u = f2u(out[k]);
            st32(gfx + 180u + (uint32_t)k * 4u, u);
            st32(sms_j3dsys_addr + (uint32_t)k * 4u, u);
        }
    } else {
        g_perform__17TJ3DSysSetViewMtxFUlPQ26JDrama9TGraphics_orig(c);
    }
}

extern void g___dt__12TMarDirectorFv_orig(PPCContext* c);
PPC_NATIVE(__dt__12TMarDirectorFv) {
    sms_fps_reset();
    g___dt__12TMarDirectorFv_orig(c);
}

extern void g_direct__12TMarDirectorFv_orig(PPCContext* c);
PPC_NATIVE(direct__12TMarDirectorFv) {
    double tfps = sms_target_fps();
    if (tfps <= 0.0) {
        g_direct__12TMarDirectorFv_orig(c);
        return;
    }
    uint32_t dir = c->r[3];
    uint8_t loaded = ld8(dir + 608u);
    uint16_t flag = ld16(dir + 76u);
    if (!loaded || !(flag & 0x4000u)) {
        sms_in_mar_director = 0;
        sms_is_sim_frame = 1;
        g_direct__12TMarDirectorFv_orig(c);
        sms_last_direct_ret = c->r[3];
        return;
    }
    if (!sms_j3dsys_addr) sms_j3dsys_addr = ppc_var("j3dSys");
    sms_in_mar_director = 1;
    vi_set_high_fps_mode(1);
    sms_sim_accum += 30.0 / tfps;

    if (sms_sim_accum >= 1.0) {
        sms_sim_accum -= 1.0;
        if (sms_sim_accum >= 1.0) sms_sim_accum = 0.0;
        sms_restore_matrices();
        sms_model_count = 0;
        sms_matrices_snapped = 0;
        sms_is_sim_frame = 1;
        sms_cur_alpha = 1.0f;
        /* Force exact 1 simulation tick (r25 = 20 via 600/30, mAccum = 0) = 120 Hz internal sub-ticks */
        st32(dir + 84u, 0);
        c->r[3] = dir;
        g_direct__12TMarDirectorFv_orig(c);
        sms_last_direct_ret = c->r[3];
        if (sms_last_direct_ret != 1) sms_fps_reset();
    } else {
        sms_is_sim_frame = 0;
        float alpha = (float)sms_sim_accum;
        sms_apply_interpolation(alpha);
        sms_render_only_pass(c, dir);
        c->r[3] = sms_last_direct_ret;
    }
}

extern void g_SMSGetVSyncTimesPerSec__Fv_orig(PPCContext* c);
PPC_NATIVE(SMSGetVSyncTimesPerSec__Fv) {
    if (sms_target_fps() > 0.0 && sms_in_mar_director) {
        /* 600 / 30 = 20 -> 4 internal 120 Hz sub-ticks per 30.0 Hz simulation frame = exact 1.00x speed */
        c->f[1].d = 30.0;
        c->ps1[1] = 30.0;
        return;
    }
    g_SMSGetVSyncTimesPerSec__Fv_orig(c);
}

extern void g_SMSGetRealVSyncTimesPerSec__Fv_orig(PPCContext* c);
PPC_NATIVE(SMSGetRealVSyncTimesPerSec__Fv) {
    if (sms_target_fps() > 0.0 && sms_in_mar_director) {
        /* Matches 30.0 Hz sim rate so SMSGetAnmFrameRate() = 60 / (60 * 0.5) = 2.0 on both PAL & NTSC */
        c->f[1].d = 60.0;
        c->ps1[1] = 60.0;
        return;
    }
    g_SMSGetRealVSyncTimesPerSec__Fv_orig(c);
}

extern void g_waitForRetrace__Q26JDrama6TVideoFUs_orig(PPCContext* c);
extern void vi_wait_target_fps(PPCContext* c, double target_fps);
extern uint32_t vi_retrace_count(void);
PPC_NATIVE(waitForRetrace__Q26JDrama6TVideoFUs) {
    double tfps = sms_target_fps();
    uint32_t video = c->r[3];
    if (tfps <= 0.0 || !sms_in_mar_director ||
        ld32(video + 120u) != ld32(video + 124u) ||
        memcmp(ppc_host(video), ppc_host(video + 60u), 60) != 0) {
        g_waitForRetrace__Q26JDrama6TVideoFUs_orig(c);
        return;
    }
    vi_wait_target_fps(c, tfps);
    st32(video + 128u, (uint32_t)ppc_timebase(c)); /* OSGetTick: the game's own is not in every game (Crash) */
    st32(video + 132u, vi_retrace_count() + 1u);
}

extern void g_mainLoop__6MSoundFv_orig(PPCContext* c);
PPC_NATIVE(mainLoop__6MSoundFv) {
    if (sms_target_fps() > 0.0 && sms_in_mar_director && !sms_is_sim_frame) return;
    g_mainLoop__6MSoundFv_orig(c);
}

extern void g_read__13TMarioGamePadFv_orig(PPCContext* c);
PPC_NATIVE(read__13TMarioGamePadFv) {
    if (sms_target_fps() > 0.0 && sms_in_mar_director && !sms_is_sim_frame) return;
    g_read__13TMarioGamePadFv_orig(c);
}

extern void g_updateMeaning__13TMarioGamePadFv_orig(PPCContext* c);
PPC_NATIVE(updateMeaning__13TMarioGamePadFv) {
    if (sms_target_fps() > 0.0 && sms_in_mar_director && !sms_is_sim_frame) return;
    g_updateMeaning__13TMarioGamePadFv_orig(c);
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
