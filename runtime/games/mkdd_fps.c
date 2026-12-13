/* High-FPS mode (60/120/144/240 FPS) for Mario Kart: Double Dash!! (GM4*).
   System::run() cleanly separates AppMgr::draw() (rendering) from AppMgr::calc() (simulation),
   GameAudio::Main::frameWork(), PadMgr::framework(), and Clock::move().
   On intermediate visual frames we skip simulation/audio/pad/clock and re-run AppMgr::draw() with
   universal 3D GX matrix interpolation (gx_bridge.c), paced via vi_wait_target_fps in JFWDisplay::beginRender. */
#include <string.h>
#include "../gx_bridge.h"

extern double vi_target_fps(void);
extern double vi_field_hz(void);
extern void vi_set_high_fps_mode(int active);
extern void vi_pace_next_retrace(int on);
extern void vi_register_fps_callback(void (*cb)(double fps));
extern void gx_interp_begin_sim(void);
extern void gx_interp_begin_visual(float alpha);
extern void gx_interp_end(void);
extern void gx_interp_reset(void);

static int is_mkdd(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GM4", 3);
    return s;
}

static int is_tp(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GZ2", 3);
    return s;
}

static int is_tww(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GZL", 3);
    return s;
}

static int is_zelda(void) {
    return is_tp() || is_tww();
}

static double mkdd_sim_accum = 1.0;
static int mkdd_is_sim_frame = 1;
static int mkdd_active = 0;

static void mkdd_fps_reset(double fps) {
    (void)fps;
    mkdd_sim_accum = 1.0;
    mkdd_is_sim_frame = 1;
    mkdd_active = 0;
    gx_interp_reset();
    vi_set_high_fps_mode(0);
}

static double mkdd_fps(void) {
    static int reg;
    if (!is_mkdd() && !is_zelda()) return 0.0;
    if (!reg) {
        vi_register_fps_callback(mkdd_fps_reset);
        reg = 1;
    }
    return vi_target_fps();
}

extern void vi_wait_target_fps(PPCContext* c, double target_fps);
extern void g_waitForTick__FUlUs_orig(PPCContext* c);
PPC_NATIVE(waitForTick__FUlUs) {
    if (mkdd_active) {
        double tfps = mkdd_fps();
        if (tfps > 0.0) {
            vi_wait_target_fps(c, tfps);
            return;
        }
    }
    g_waitForTick__FUlUs_orig(c);
}

extern void g_waitRetraceIfNeed__8JUTVideoFv_orig(PPCContext* c);
PPC_NATIVE(waitRetraceIfNeed__8JUTVideoFv) {
    if (mkdd_active) return;
    g_waitRetraceIfNeed__8JUTVideoFv_orig(c);
}

extern void g_beginRender__10JFWDisplayFv_orig(PPCContext* c);
PPC_NATIVE(beginRender__10JFWDisplayFv) {
    double tfps = mkdd_fps();
    if (tfps > 0.0) {
        uint32_t disp = c->r[3];
        uint32_t div = 1u;
        if (disp >= 0x80000000u && disp < 0x81800000u) {
            if (is_tp()) div = ld16(disp + 28u);
            else if (is_tww()) div = ld16(disp + 32u);
            else div = ld32(disp + 56u);
        }
        if (div < 1u || div > 4u) div = 1u;
        double sim_hz = vi_field_hz() / (double)div;
        if (tfps > sim_hz + 1.0) {
            mkdd_active = 1;
            vi_set_high_fps_mode(1);
            /* Mark the previously copied XFB as already displayed by Aurora so JFWDisplay::beginRender
               does not skip GXCopyDisp waiting for the 50/60 Hz JUTVideo post-retrace callback. */
            uint32_t xfb = 0;
            if (is_mkdd()) {
                xfb = ld32(c->r[13] - 26288u);
            } else if (is_tp()) {
                xfb = ld32(c->r[13] - 28712u);
            } else if (is_tww()) {
                xfb = ld32(c->r[13] - 26576u);
            }
            if (!(xfb >= 0x80000000u && xfb < 0x81800000u)) {
                static uint32_t xfb_var;
                if (!xfb_var) xfb_var = ppc_var("sManager__6JUTXfb");
                if (xfb_var) xfb = ld32(xfb_var);
            }
            if (xfb >= 0x80000000u && xfb < 0x81800000u && ld32(xfb + 16u) <= 3u) {
                int16_t drawn = (int16_t)ld16(xfb + 22u);
                int16_t drawing = (int16_t)ld16(xfb + 20u);
                if (drawn >= 0) st16(xfb + 24u, (uint16_t)drawn);
                if (drawing < 0) st16(xfb + 20u, (uint16_t)((drawn >= 0 ? drawn : 0) ^ 1));
            }
            g_beginRender__10JFWDisplayFv_orig(c);
            mkdd_sim_accum += sim_hz / tfps;
            if (mkdd_sim_accum >= 1.0) {
                mkdd_sim_accum -= 1.0;
                if (mkdd_sim_accum >= 1.0) mkdd_sim_accum = 0.0;
                mkdd_is_sim_frame = 1;
            } else {
                mkdd_is_sim_frame = 0;
            }
            return;
        }
    }
    if (mkdd_active) mkdd_fps_reset(0.0);
    g_beginRender__10JFWDisplayFv_orig(c);
}

static uint32_t find_func(const char* name) {
    for (unsigned i = 0; i < ppc_func_count; i++)
        if (ppc_funcs[i].name && !strcmp(ppc_funcs[i].name, name)) return ppc_funcs[i].addr;
    return 0;
}

/* ---- Zelda (Twilight Princess / Wind Waker) hooks ---- */
extern void g_fpcM_Management__FPFv_vPFv_v_orig(PPCContext* c);
PPC_NATIVE(fpcM_Management__FPFv_vPFv_v) {
    if (mkdd_active && is_zelda()) {
        if (!mkdd_is_sim_frame) {
            /* Intermediate visual frame: skip simulation (fpcEx_Handler), run only Painter + Draw list rebuild */
            static uint32_t fn_painter, fn_dw, fn_iter, fn_draw;
            static int looked_up;
            if (!looked_up) {
                fn_painter = find_func("cAPIGph_Painter__Fv");
                fn_dw      = find_func("fpcDw_Handler__FPFPFPvPv_i_iPFPvPv_i");
                fn_iter    = find_func("fpcM_DrawIterater__FPFPvPv_i");
                fn_draw    = find_func("fpcM_Draw__FPv");
                looked_up  = 1;
            }
            if (fn_painter) {
                gx_interp_begin_visual((float)mkdd_sim_accum);
                ppc_call_indirect(c, fn_painter);
                gx_interp_end();
            }
            if (fn_dw && fn_iter && fn_draw) {
                c->r[3] = fn_iter;
                c->r[4] = fn_draw;
                ppc_call_indirect(c, fn_dw);
            }
            return;
        }
        gx_interp_begin_sim();
        g_fpcM_Management__FPFv_vPFv_v_orig(c);
        gx_interp_end();
        return;
    }
    g_fpcM_Management__FPFv_vPFv_v_orig(c);
}

extern void g_mDoAud_Execute__Fv_orig(PPCContext* c);
PPC_NATIVE(mDoAud_Execute__Fv) {
    if (mkdd_active && is_zelda() && !mkdd_is_sim_frame) return;
    g_mDoAud_Execute__Fv_orig(c);
}

extern void g_draw__6AppMgrFv_orig(PPCContext* c);
PPC_NATIVE(draw__6AppMgrFv) {
    if (mkdd_active) {
        if (mkdd_is_sim_frame) gx_interp_begin_sim();
        else gx_interp_begin_visual((float)mkdd_sim_accum);
        g_draw__6AppMgrFv_orig(c);
        gx_interp_end();
        return;
    }
    g_draw__6AppMgrFv_orig(c);
}

extern void g_calc__6AppMgrFv_orig(PPCContext* c);
PPC_NATIVE(calc__6AppMgrFv) {
    if (mkdd_active && !mkdd_is_sim_frame) return;
    g_calc__6AppMgrFv_orig(c);
}

extern void g_frameWork__Q29GameAudio4MainFv_orig(PPCContext* c);
PPC_NATIVE(frameWork__Q29GameAudio4MainFv) {
    if (mkdd_active && !mkdd_is_sim_frame) return;
    g_frameWork__Q29GameAudio4MainFv_orig(c);
}

extern void g_framework__6PadMgrFv_orig(PPCContext* c);
PPC_NATIVE(framework__6PadMgrFv) {
    if (mkdd_active && !mkdd_is_sim_frame) return;
    g_framework__6PadMgrFv_orig(c);
}

extern void g_move__5ClockFv_orig(PPCContext* c);
PPC_NATIVE(move__5ClockFv) {
    if (mkdd_active && !mkdd_is_sim_frame) return;
    g_move__5ClockFv_orig(c);
}
