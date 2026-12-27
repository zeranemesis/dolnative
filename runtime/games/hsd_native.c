/* HAL's sysdolphin library (Melee): the loops that spin until an interrupt has moved a load on (interrupt callbacks
   run at wait points here, and these have none). */
#include <windows.h> /* before runtime.h: its clock */
#include "../runtime.h"

extern void g_HSD_SynthSFXLoad_orig(PPCContext* c);
extern void g_HSD_SynthSFXBankDeflagSync_orig(PPCContext* c);
PPC_NATIVE(HSD_SynthSFXLoad) { /* waits for a free place among 6 */
    PPCContext saved = *c;
    ppc_run_deferred(c);
    *c = saved;
    g_HSD_SynthSFXLoad_orig(c);
}
PPC_NATIVE(HSD_SynthSFXBankDeflagSync) {
    ppc_run_deferred(c);
    g_HSD_SynthSFXBankDeflagSync_orig(c);
}
/* the memory card's command queue, polled until a command is over */
extern void g_hsd_803AAA48_orig(PPCContext* c);
PPC_NATIVE(hsd_803AAA48) {
    ppc_run_deferred(c);
    g_hsd_803AAA48_orig(c);
}

/* Melee's main loop polls this count of pad samples, which a 60 Hz alarm adds to: a real wait when there are none. */
extern void g_lb_80019894_orig(PPCContext* c);
PPC_NATIVE(lb_80019894) {
    extern void thread_sleep_until(PPCContext* c, LONGLONG deadline);
    g_lb_80019894_orig(c);
    if (c->r[3]) return;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    thread_sleep_until(c, now.QuadPart + freq.QuadPart / 1000);
    g_lb_80019894_orig(c);
}

/* Melee's loops that wait for a load: alarms move its memory about meanwhile, so the wait has to let them come (the
   game froze loading a fight now and then). */
extern void g_lb_800195D0_orig(PPCContext* c);
PPC_NATIVE(lb_800195D0) {
    extern void thread_sleep_until(PPCContext* c, LONGLONG deadline);
    static LONGLONG slept;
    unsigned run = ppc_deferred_run; /* counted from here: the game's function asks for the drive's state, which already runs what is due */
    g_lb_800195D0_orig(c);
    PPCContext saved = *c;
    ppc_run_deferred(c);
    *c = saved;
    LARGE_INTEGER now, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    /* a read has just ended: the loop looks at once. It slept 2 ms after each file, and a scene reads some twenty of them
       one after the other. The alarms still come every 8 ms */
    if (ppc_deferred_run != run && now.QuadPart - slept < freq.QuadPart / 125) return;
    thread_sleep_until(c, now.QuadPart + freq.QuadPart / 1000);
    QueryPerformanceCounter(&now);
    slept = now.QuadPart;
}

/* a movie's end: waits for its last read */
extern void g_fn_8001F294_orig(PPCContext* c);
PPC_NATIVE(fn_8001F294) {
    /* a name made of an address: in Melee's decomp only, any other game may have some function there */
    if (!memcmp(ppc_host(0x80000000), "GAL", 3)) ppc_run_deferred(c);
    g_fn_8001F294_orig(c);
}

/* a copy from audio memory: waits for its end */
extern void g_lbArq_80014ABC_orig(PPCContext* c);
PPC_NATIVE(lbArq_80014ABC) {
    ppc_run_deferred(c);
    g_lbArq_80014ABC_orig(c);
}
/* waits for the frame to be shown without giving way to other threads; this machine needs the one that does */
PPC_NATIVE(HSD_VIWaitXFBFlushNoYield) { ppc_call_name(c, "HSD_VIWaitXFBFlush"); }

/* a music starts: its voices got their addresses when its header was read, then one by one here. On the console the
   disc leaves audio frames in between; here both can come in one frame, where AX forgets the loop flag and the music
   stopped at the end of its first block. Setting the addresses again as a whole keeps them all. */
extern void g_HSD_SynthPStreamFirstHakoDataCallback_orig(PPCContext* c);
PPC_NATIVE(HSD_SynthPStreamFirstHakoDataCallback) {
    g_HSD_SynthPStreamFirstHakoDataCallback_orig(c);
    uint32_t id = ld32(ppc_var("HSD_Synth_804D7760")), node = ppc_var("hsd_SynthSFXNodes") + (id & 0x3F) * 0x50;
    if ((int32_t)id <= 0 || ld32(node) != id) return;
    for (uint32_t i = 0; i < ld8(node + 0x0A); i++) {
        c->r[3] = ld32(node + 0x0C + 4 * i);
        c->r[4] = c->r[3] + 0x1A6; /* its own addresses */
        ppc_call_name(c, "AXSetVoiceAddr");
    }
}

/* Melee's HUD is drawn in 3D, so Aurora does not place it in widescreen: it sits in the 4:3 middle. Each player's
   damage, stocks and name follow one position, spread here to the wider picture; so does the magnifier of a fighter
   off the screen. shortcut: read when a match sets its HUD up, so changing the shape during one shows at the next */
#include <string.h>
extern float vi_wide_k(void);
static void scale_f32(uint32_t at, float by) {
    uint32_t u = ld32(at);
    float f;
    memcpy(&f, &u, 4);
    f *= by;
    memcpy(&u, &f, 4);
    st32(at, u);
}
extern void g_ifAll_802F343C_orig(PPCContext* c);
PPC_NATIVE(ifAll_802F343C) {
    int count = (int)c->r[3];
    g_ifAll_802F343C_orig(c);
    uint32_t pos = ppc_var("ifAll_804A0FD8") + 0x18; /* Vec3[6], as many as players just set */
    for (int i = 0; i < count && i < 6; i++) scale_f32(pos + 12 * i, 1 / vi_wide_k());
}
extern void g_ifMagnify_802FB73C_orig(PPCContext* c);
PPC_NATIVE(ifMagnify_802FB73C) {
    uint32_t edge = c->r[5];
    g_ifMagnify_802FB73C_orig(c);
    scale_f32(edge, 1 / vi_wide_k());
}
