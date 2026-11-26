/* Native video interface: the retrace is a host clock at the console's field rate.
   shortcut: no window yet; the frame buffer is not shown (GX through Aurora comes next). */
#include <windows.h>
#include "runtime.h"

#define NTSC_FIELD_HZ 59.94005994

static uint32_t retrace_count, pre_cb, post_cb, next_fb, current_fb;
static int black = 1;

PPC_NATIVE(VIInit) { (void)c; }
PPC_NATIVE(VIConfigure) { (void)c; }
PPC_NATIVE(VIConfigurePan) { (void)c; }
PPC_NATIVE(VIFlush) { (void)c; }
PPC_NATIVE(VISetBlack) { black = (int)c->r[3]; }
PPC_NATIVE(VISetNextFrameBuffer) { next_fb = c->r[3]; }
PPC_NATIVE(VIGetNextFrameBuffer) { c->r[3] = next_fb; }
PPC_NATIVE(VIGetCurrentFrameBuffer) { c->r[3] = current_fb; }
PPC_NATIVE(VIGetRetraceCount) { c->r[3] = retrace_count; }
PPC_NATIVE(VIGetNextField) { c->r[3] = (retrace_count + 1) & 1; }
PPC_NATIVE(VIGetTvFormat) { c->r[3] = 0; }  /* VI_NTSC */
PPC_NATIVE(VIGetDTVStatus) { c->r[3] = 0; } /* no progressive cable */
PPC_NATIVE(VISetPreRetraceCallback) { uint32_t old = pre_cb; pre_cb = c->r[3]; c->r[3] = old; }
PPC_NATIVE(VISetPostRetraceCallback) { uint32_t old = post_cb; post_cb = c->r[3]; c->r[3] = old; }

static void wait_next_field(void) {
    static LARGE_INTEGER freq, next;
    LARGE_INTEGER now;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&next);
    }
    next.QuadPart += (LONGLONG)(freq.QuadPart / NTSC_FIELD_HZ);
    for (;;) {
        QueryPerformanceCounter(&now);
        LONGLONG left = next.QuadPart - now.QuadPart;
        if (left <= 0) break;
        if (left * 1000 / freq.QuadPart > 2) Sleep(1);
    }
    if (now.QuadPart - next.QuadPart > freq.QuadPart / 10) next = now; /* far behind: do not race to catch up */
}

PPC_NATIVE(VIWaitForRetrace) {
    wait_next_field();
    retrace_count++;
    current_fb = next_fb;
    if (pre_cb) { c->r[3] = retrace_count; ppc_call_indirect(c, pre_cb); }
    ppc_run_deferred(c);
    if (post_cb) { c->r[3] = retrace_count; ppc_call_indirect(c, post_cb); }
}
