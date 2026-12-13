/* High-FPS mode (60/120/144/240 FPS) for Hudson's Mario Party 4/5/6/7 (GMP*, GP5*, GP6*, GP7*).
   The main loop cleanly separates HuPadRead + HuPrcCall + MGSeqMain + WipeExecAlways (game logic)
   from Hu3DExec (3D/2D rendering) and SwapBuffers (VI pacing).
   On intermediate visual frames we skip logic/pad/motion ticks and re-run Hu3DExec with universal 3D GX
   matrix interpolation (gx_bridge.c), paced via vi_wait_target_fps inside SwapBuffers. */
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

static int is_hudson_mp(void) {
    static int s = -1;
    if (s < 0) {
        const char* id = (const char*)ppc_host(0x80000000);
        s = !memcmp(id, "GMP", 3) || !memcmp(id, "GP5", 3) || !memcmp(id, "GP6", 3) || !memcmp(id, "GP7", 3);
    }
    return s;
}

static double mp_sim_accum = 1.0;
static int mp_is_sim_frame = 1;
static int mp_active = 0;

static void mp_fps_reset(double fps) {
    (void)fps;
    mp_sim_accum = 1.0;
    mp_is_sim_frame = 1;
    mp_active = 0;
    gx_interp_reset();
    vi_set_high_fps_mode(0);
}

static double mp_fps(void) {
    static int reg;
    if (!is_hudson_mp()) return 0.0;
    if (!reg) {
        vi_register_fps_callback(mp_fps_reset);
        reg = 1;
    }
    return vi_target_fps();
}

extern void g_SwapBuffers_orig(PPCContext* c);
PPC_NATIVE(SwapBuffers) {
    double tfps = mp_fps();
    if (tfps > 0.0) {
        double sim_hz = vi_field_hz();
        if (tfps > sim_hz + 1.0) {
            mp_active = 1;
            vi_set_high_fps_mode(1);
            vi_pace_next_retrace(1);
            g_SwapBuffers_orig(c);
            vi_pace_next_retrace(0);
            mp_sim_accum += sim_hz / tfps;
            if (mp_sim_accum >= 1.0) {
                mp_sim_accum -= 1.0;
                if (mp_sim_accum >= 1.0) mp_sim_accum = 0.0;
                mp_is_sim_frame = 1;
            } else {
                mp_is_sim_frame = 0;
            }
            return;
        }
    }
    if (mp_active) mp_fps_reset(0.0);
    g_SwapBuffers_orig(c);
}

extern void g_Hu3DExec_orig(PPCContext* c);
PPC_NATIVE(Hu3DExec) {
    if (mp_active) {
        if (mp_is_sim_frame) gx_interp_begin_sim();
        else gx_interp_begin_visual((float)mp_sim_accum);
        g_Hu3DExec_orig(c);
        gx_interp_end();
        return;
    }
    g_Hu3DExec_orig(c);
}

extern void g_HuPadRead_orig(PPCContext* c);
PPC_NATIVE(HuPadRead) {
    if (mp_active && !mp_is_sim_frame) return;
    g_HuPadRead_orig(c);
}

extern void g_HuPrcCall_orig(PPCContext* c);
PPC_NATIVE(HuPrcCall) {
    if (mp_active && !mp_is_sim_frame) return;
    g_HuPrcCall_orig(c);
}

extern void g_MGSeqMain_orig(PPCContext* c);
PPC_NATIVE(MGSeqMain) {
    if (mp_active && !mp_is_sim_frame) return;
    g_MGSeqMain_orig(c);
}

extern void g_WipeExecAlways_orig(PPCContext* c);
PPC_NATIVE(WipeExecAlways) {
    if (mp_active && !mp_is_sim_frame) return;
    g_WipeExecAlways_orig(c);
}

extern void g_Hu3DMotionExec_orig(PPCContext* c);
PPC_NATIVE(Hu3DMotionExec) {
    if (mp_active && !mp_is_sim_frame) return;
    g_Hu3DMotionExec_orig(c);
}
