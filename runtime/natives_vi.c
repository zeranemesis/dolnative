/* Native video interface: the retrace is a host clock at the console's field rate, and a frame that the
   game copied out (GXCopyDisp) is presented by Aurora at the retrace that follows, like the VI shows it. */
#include <math.h>
#include <windows.h>
#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include <aurora/event.h>
#include <SDL3/SDL_video.h>
#include "gx_bridge.h"
#include "xfb.h"

void aurora_set_game_name(const char* id); /* aurora_region.cpp */

static uint32_t retrace_count, pre_cb, post_cb, next_fb, current_fb;
uint32_t vi_retrace_count(void) { return retrace_count; }
static int black; /* VISetBlack: nothing of the picture in memory is shown */
static int vi_high_fps_active = 0;
static int vi_high_fps_pace_once = 0;
static double vi_target_fps_val = -1.0;
static void (*vi_fps_change_cb)(double fps);
static double field_hz;
void vi_wait_target_fps(PPCContext* c, double target_fps);
void vi_set_high_fps_mode(int active) { vi_high_fps_active = active; }
void vi_pace_next_retrace(int on) { vi_high_fps_pace_once = on; }
void vi_register_fps_callback(void (*cb)(double fps)) { vi_fps_change_cb = cb; }
double vi_field_hz(void) { return field_hz > 0.0 ? field_hz : (ld32(0x800000CC) == 1 ? 50.0 : 59.94005994); }
double vi_target_fps(void) {
    if (vi_target_fps_val < 0.0) {
        const char* s = getenv("DOLN_TARGET_FPS");
        if (!s || !*s) s = getenv("DOLN_SMS_FPS");
        int v = s && *s ? atoi(s) : 0;
        vi_target_fps_val = (v >= 30 && v <= 240) ? (double)v : 0.0;
        if (vi_target_fps_val > 0.0)
            fprintf(stderr, "dolnative: high-FPS target = %.0f FPS\n", vi_target_fps_val);
    }
    return vi_target_fps_val;
}
void vi_set_target_fps(double fps) {
    if (fps < 30.0) fps = 0.0;
    else if (fps > 240.0) fps = 240.0;
    if (vi_target_fps_val == fps) return;
    vi_target_fps_val = fps;
    if (fps <= 0.0) vi_high_fps_active = 0;
    if (vi_fps_change_cb) vi_fps_change_cb(fps);
    if (fps > 0.0) fprintf(stderr, "dolnative: target FPS changed live to %.0f FPS\n", fps);
    else fprintf(stderr, "dolnative: target FPS reset to native console rate\n");
}

static GXRenderModeObj render_mode_from_guest(uint32_t a) {
    GXRenderModeObj m;
    m.viTVmode = (VITVMode)ld32(a);
    m.fbWidth = ld16(a + 4);
    m.efbHeight = ld16(a + 6);
    m.xfbHeight = ld16(a + 8);
    m.viXOrigin = ld16(a + 0x0A);
    m.viYOrigin = ld16(a + 0x0C);
    m.viWidth = ld16(a + 0x0E);
    m.viHeight = ld16(a + 0x10);
    m.xFBmode = (VIXFBMode)ld32(a + 0x14);
    m.field_rendering = ld8(a + 0x18);
    m.aa = ld8(a + 0x19);
    memcpy(m.sample_pattern, ppc_host(a + 0x1A), sizeof m.sample_pattern);
    memcpy(m.vfilter, ppc_host(a + 0x32), sizeof m.vfilter);
    return m;
}

PPC_NATIVE(VIInit) { (void)c; }
static uint32_t xfb_w, xfb_h, efb_h = 480; /* the picture in memory VIConfigure describes */
static void set_field_rate(uint32_t tv_format);
static GXRenderModeObj vi_mode;
static uint32_t copied_h, copied_lines; /* the last vi_disp_copy */
static float copied_scale;
void vi_disp_copy(uint32_t src_h, float yscale, uint32_t lines);
static int vi_panned; /* the game shows a part of its picture only */
static int trace_vi(void);
PPC_NATIVE(VIConfigure) {
    GXRenderModeObj m = vi_mode = render_mode_from_guest(c->r[3]);
    xfb_w = (m.fbWidth + 15) & ~15, xfb_h = m.xfbHeight, efb_h = m.efbHeight > 528 ? 528 : m.efbHeight;
    set_field_rate((uint32_t)m.viTVmode >> 2);
    if (trace_vi()) fprintf(stderr, "vi: mode %ux%u, %u lines shown\n", m.fbWidth, m.efbHeight, m.xfbHeight);
    VIConfigure(&m);
    vi_panned = 0;
    if (copied_h) vi_disp_copy(copied_h, copied_scale, copied_lines); /* Pikmin sets its copy up before the mode */
}
static int trace_vi(void) { /* DOLN_TRACE_VI: read once */
    static int on = -1;
    if (on < 0) on = getenv("DOLN_TRACE_VI") != NULL;
    return on;
}
/* Fewer lines copied out, stretched over the whole picture: those are the picture (Luigi's Mansion at 50 Hz copies 480 of
   the mode's 528: shown whole, a black band stayed at the bottom) */
void vi_disp_copy(uint32_t src_h, float yscale, uint32_t lines) {
    copied_h = src_h, copied_scale = yscale, copied_lines = lines;
    uint32_t h = vi_mode.efbHeight > 528 ? 528 : vi_mode.efbHeight;
    if (trace_vi()) fprintf(stderr, "vi: copies %u lines, x %.4f = %u, of %u, shown %u\n", src_h, yscale, lines, h, xfb_h);
    /* or stretched past it, the end never shown (Sonic Adventure 2 at 50 Hz: 480 become 593, of which 528 are) */
    if (yscale > 1.f && src_h >= 200 && src_h < h && lines > src_h && lines <= xfb_h * 5 / 4) h = (src_h * xfb_h + lines / 2) / lines;
    if (!xfb_h || h == efb_h || h > 528) return;
    GXRenderModeObj m = vi_mode;
    m.efbHeight = (u16)(efb_h = h);
    VIConfigure(&m);
}
PPC_NATIVE(VIConfigurePan) {
    VIConfigurePan((u16)c->r[3], (u16)c->r[4], (u16)c->r[5], (u16)c->r[6]);
    vi_panned = (c->r[5] & 0xFFFF) < vi_mode.fbWidth;
}
PPC_NATIVE(VIFlush) { (void)c; }
PPC_NATIVE(VISetBlack) {
    if (trace_vi()) fprintf(stderr, "vi: black %u at retrace %u\n", c->r[3], retrace_count);
    black = c->r[3] != 0;
}
PPC_NATIVE(VISetNextFrameBuffer) {
    next_fb = c->r[3];
    if (trace_vi()) fprintf(stderr, "vi: next %08X at retrace %u\n", next_fb, retrace_count);
}
PPC_NATIVE(VIGetNextFrameBuffer) { c->r[3] = next_fb; }
PPC_NATIVE(VIGetCurrentFrameBuffer) { c->r[3] = current_fb; }
/* polled in a loop until it moves (Skies of Arcadia, 9 -> 50 i/s): a call right after the last one waits for an interrupt */
int vi_in_retrace(void);
PPC_NATIVE(VIGetRetraceCount) {
    static long long seen[5];
    if (!vi_in_retrace()) ppc_ask(c, seen); /* a retrace callback has nothing to wait for */
    c->r[3] = retrace_count;
}
PPC_NATIVE(VIGetNextField) { c->r[3] = (retrace_count + 1) & 1; }
static uint32_t tv_format = (uint32_t)-1;
PPC_NATIVE(VIGetTvFormat) { c->r[3] = tv_format == (uint32_t)-1 ? ld32(0x800000CC) : tv_format; }
PPC_NATIVE(VIGetDTVStatus) { c->r[3] = 0; } /* no progressive cable */
PPC_NATIVE(VISetPreRetraceCallback) { uint32_t old = pre_cb; pre_cb = c->r[3]; c->r[3] = old; }
PPC_NATIVE(VISetPostRetraceCallback) { uint32_t old = post_cb; post_cb = c->r[3]; c->r[3] = old; }

/* The retrace is one clock shared by every thread: field n happens at start + n * period. */
static LARGE_INTEGER freq, start;
static double field_hz;
static uint32_t field_base; /* field number at `start` */
static LONGLONG field_time(uint32_t n) { return start.QuadPart + (LONGLONG)((double)(n - field_base) * freq.QuadPart / field_hz); }
static void clock_init(void) {
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        field_hz = ld32(0x800000CC) == 1 ? 50.0 : 59.94005994;
    }
}
/* PAL fields are 50 Hz; NTSC, MPAL and EURGB60 are 59.94 Hz. The clock restarts from the current field. */
static void set_field_rate(uint32_t format) {
    double hz = format == 1 ? 50.0 : 59.94005994;
    tv_format = format;
    clock_init();
    if (hz == field_hz) return;
    start.QuadPart = field_time(retrace_count);
    field_base = retrace_count;
    field_hz = hz;
}

/* the in-game menu (overlay.cpp) */
void overlay_imgui_init(const AuroraWindowSize* size);
void overlay_start(SDL_Window* window);
int overlay_event(const SDL_Event* e);
int overlay_is_open(void);
void overlay_close(void);
int overlay_restarts(void);
extern uint64_t card_written; /* natives_card.c */
void overlay_draw(void);
void ra_start(const char* disc_path); /* achievements.cpp */
void ra_frame(uint32_t retraces);
void ra_idle(void);
void codes_frame(void); /* codes.cpp */

static void window_events(void) {
    static uint64_t leaving; /* when the player asked to close */
    static int trace = -1;
    if (trace < 0) trace = getenv("DOLN_TRACE_EVENTS") != NULL;
    LARGE_INTEGER before, polled, done;
    if (trace) QueryPerformanceCounter(&before);
    const AuroraEvent* events = aurora_update();
    if (trace) QueryPerformanceCounter(&polled);
    unsigned count = 0;
    for (const AuroraEvent* e = events; e && e->type != AURORA_NONE; e++) {
        ++count;
        if (e->type == AURORA_EXIT) {
            if (!leaving) leaving = GetTickCount64(), fprintf(stderr, "dolnative: the window was closed\n");
            if (overlay_is_open()) overlay_close(), card_written = leaving; /* paused: it may have been saving */
        }
        if (e->type == AURORA_SDL_EVENT) overlay_event(&e->sdl);
    }
    /* not between two writes of a save: a second after the last one, ten at most */
    if (leaving && (GetTickCount64() - card_written > 1000 || GetTickCount64() - leaving > 10000)) {
        aurora_shutdown();
#ifdef DOLN_TRAIN
        /* ExitProcess bypasses the profiler's atexit handler. */
        extern int __llvm_profile_write_file(void);
        (void)__llvm_profile_write_file();
#endif
        if (overlay_restarts()) boot_next(ppc_current, 0, 0, 0, 0, 0, 0); /* the disc from its beginning (tools/dolnative.py) */
        ExitProcess(0);
    }
    if (trace && freq.QuadPart) {
        QueryPerformanceCounter(&done);
        double ms = 1000.0 / freq.QuadPart;
        if ((done.QuadPart - before.QuadPart) * ms >= 2.0)
            fprintf(stderr, "events: retrace %u, poll %.3f ms, overlay %.3f ms, count %u\n",
                    retrace_count, (polled.QuadPart - before.QuadPart) * ms,
                    (done.QuadPart - polled.QuadPart) * ms, count);
    }
}
static void pause(void);
static int hud_centre; /* images left with the HUD kept in the middle (vi_hud_centre) */
static void widescreen_update(void);
void vi_set_aspect(int mode);
/* DOLN_PERF: time the game thread spends handing images to Aurora (end/begin frame, waits for a free frame
   included) and asleep until the next retrace, over each second */
static LONGLONG perf_render, perf_sleep, perf_events;
LONGLONG vi_last_pad;
volatile LONGLONG vi_profile_present;
LONGLONG vi_perf_pad, vi_perf_audio; /* PADRead (natives_pad.c), audio out (natives_ai_dsp.c) */
LONGLONG qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

/* An image was handed over, and the next begun after waiting for a free place, from `from` to `now`: the graphics card is
   late when that is long. Told once a second (overlay.cpp: the resolution follows the card) */
static void fit_image(LONGLONG from, LONGLONG now) {
    extern void overlay_second(double waited, double images, int compiling);
    static LONGLONG since, waited;
    static unsigned images;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    if (!since || now - since > 3 * f.QuadPart) since = now, waited = images = 0; /* the start, a loading */
    waited += now - from, images++;
    if (now - since < f.QuadPart) return;
    const double length = (double)(now - since);
    overlay_second(waited / length, images * (double)f.QuadPart / length, aurora_get_stats()->queuedPipelines != 0);
    since = now, waited = images = 0;
}

static int adding; /* the image is one added between two steps (redraw.c) */
/* Frame boundary for Aurora: present what was copied, read window events, open the next frame. */
static void present(void) {
    static unsigned frames;
    extern volatile unsigned vi_frames_shown;
    extern void redraw_tick(void);
    vi_frames_shown++;
    redraw_tick();
    /* DOLN_HEAPCHECK: check the host heap once per image, to find the image where something overruns a buffer */
    static int heapcheck = -1;
    if (heapcheck < 0) heapcheck = getenv("DOLN_HEAPCHECK") != NULL;
    if (heapcheck) {
        HANDLE heaps[64];
        DWORD n = GetProcessHeaps(64, heaps);
        for (DWORD i = 0; i < n && i < 64; i++)
            if (!HeapValidate(heaps[i], 0, NULL)) {
                fprintf(stderr, "dolnative: heap %lu of %lu corrupted\n", i, n);
                ppc_fatal(ppc_current, 0, "host heap corrupted during the last image");
            }
    }
    if (gx_frame_copied) {
        extern size_t gx_pipe_bytes;
        static int trace = -1;
        static uint32_t last_present;
        if (trace < 0) trace = getenv("DOLN_TRACE_GX") != NULL;
        if (trace && gx_pipe_bytes > 256 * 1024)
            fprintf(stderr, "gx: %zu KB through the pipe over %u retraces\n",gx_pipe_bytes / 1024, retrace_count - last_present);
        gx_pipe_bytes = 0;
        ra_frame(retrace_count - last_present);
        last_present = retrace_count;
        overlay_draw();
        LONGLONG t0 = qpc();
        if (console_mode && !host_skips_idle()) { /* (tests: that clock is ahead) at the first retrace that finds it handed over (VISetNextFrameBuffer), not as soon as it is drawn */
            extern void aurora_show_at(int64_t when);
            extern uint32_t vi_last_copy;
            extern int vi_in_retrace(void);
            int handed = vi_in_retrace() && (!next_fb || !((next_fb ^ vi_last_copy) & 0x3FFFFFFF));
            aurora_show_at(field_time(retrace_count + !handed));
        }
        aurora_end_frame();
        LONGLONG submitted = qpc();
        vi_profile_present = submitted;
        perf_render += submitted - t0;
        gx_frame_copied = 0;
        if (++frames == 1 || frames % 600 == 0) fprintf(stderr, "dolnative: frame %u presented\n", frames);
        /* DOLN_PERF: once a second, images shown, the longest gap between two, and the retrace count */
        static int perf = -1;
        static LARGE_INTEGER t_sec, t_prev;
        static unsigned n_sec;
        static double worst;
        static FILE* timings;
        if (perf < 0) {
            const wchar_t* path = _wgetenv(L"DOLN_FRAME_TIMES");
            if (path && *path) {
                timings = _wfopen(path, L"wx");
                if (!timings) fprintf(stderr, "dolnative: cannot create frame timing file\n");
                else fputs("qpc_ticks,frequency,retrace,pad_ticks,cycles\n", timings);
            }
            perf = timings || getenv("DOLN_PERF") != NULL;
        }
        if (perf) {
            LARGE_INTEGER now, f;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&f);
            if (timings) {
                ULONG64 cycles = 0; /* of the game's thread: what an image costs, its waits left out */
                QueryThreadCycleTime(GetCurrentThread(), &cycles);
                fprintf(timings, "%lld,%lld,%u,%lld,%llu\n", now.QuadPart, f.QuadPart, retrace_count, vi_last_pad, cycles);
                vi_last_pad = 0; /* no new PADRead means no sample on the next frame */
            }
            if (!t_sec.QuadPart) t_sec = t_prev = now;
            double gap = (double)(now.QuadPart - t_prev.QuadPart) * 1000.0 / f.QuadPart;
            if (gap > worst) worst = gap;
            t_prev = now;
            n_sec++;
            if (now.QuadPart - t_sec.QuadPart >= f.QuadPart) {
                extern unsigned aurora_textures_created; /* GPU textures made over that second (Aurora) */
                double ms = 1000.0 / f.QuadPart;
                fprintf(stderr, "perf: %u img/s, worst gap %.1f ms, retrace %u, %u textures made, render %.0f ms, "
                        "retrace sleep %.0f ms, events %.1f ms, pad %.1f ms, audio out %.1f ms\n", n_sec, worst, retrace_count,
                        aurora_textures_created, perf_render * ms, perf_sleep * ms, perf_events * ms, vi_perf_pad * ms,
                        vi_perf_audio * ms);
                if (timings) fflush(timings);
                aurora_textures_created = 0;
                extern void thread_idle_report(void);
                thread_idle_report();
                perf_render = perf_sleep = perf_events = vi_perf_pad = vi_perf_audio = 0;
                t_sec = now;
                n_sec = 0;
                worst = 0;
            }
        }
        /* debugging: DOLN_POSWATCH=<address of a pointer to 3 floats> prints them with the time at every image (a
           game's speed in real seconds); DOLN_POKE8=<address>:<bits> ORs bits into a byte at every image */
        static const char* watch = (const char*)1;
        static const char* poke;
        if (watch == (const char*)1) watch = getenv("DOLN_POSWATCH"), poke = getenv("DOLN_POKE8");
        if (poke) {
            unsigned a = 0, bits = 0;
            if (sscanf(poke, "%x:%x", &a, &bits) == 2) st8(a, ld8(a) | bits);
        }
        if (watch) {
            uint32_t p = ld32(strtoul(watch, NULL, 16));
            if (p >= 0x80000000u && p < 0x81800000u)
                fprintf(stderr, "pos: %.4f %u %.3f %.3f %.3f\n", (double)qpc() / freq.QuadPart, retrace_count,
                        u2f(ld32(p)), u2f(ld32(p + 4)), u2f(ld32(p + 8)));
        }
    }
    LONGLONG t0 = qpc();
    window_events();
    LONGLONG t1 = qpc();
    while (!aurora_begin_frame()) window_events();
    fit_image(t1, qpc());
    extern void aurora_wait_copy_readbacks(int step); /* copies to RAM of the frame just ended, in the game's memory */
    aurora_wait_copy_readbacks(!adding);
    perf_events += t1 - t0;
    perf_render += qpc() - t1;
    if (overlay_is_open()) pause();
    codes_frame();
    if (hud_centre) hud_centre--;
    static const char* shape = (const char*)1;
    if (shape == (const char*)1) shape = getenv("DOLN_ASPECT_REQ");
    if (shape) { /* tests: a file holding 0 (4:3) or 1 (wide) changes the shape now: one screen, both ways */
        FILE* f = fopen(shape, "rb");
        if (f) {
            int mode = fgetc(f) == '1';
            fclose(f);
            remove(shape);
            vi_set_aspect(mode);
        }
    }
    widescreen_update(); /* the window may have changed shape */
}

/* GXCopyDisp: images copied to the screen faster than the retraces come (TP loading a stage: six before one) pile up
   in Aurora's frame. Once past half of one of its buffers, the image just copied is shown at once. */
/* pixels the CPU wrote into the EFB, copied out with it: shown over the GPU's picture until the next copy */
static uint8_t* poked_rgba;
static int poked;
static void efb_snapshot(int clear) {
    if (!ppc_efb_poked) return;
    poked = 1;
    if (!poked_rgba) poked_rgba = malloc(640 * 528 * 4);
    for (uint32_t y = 0; y < efb_h; y++)
        for (uint32_t x = 0; x < 640; x++) {
            const uint8_t* q = ppc_efb + (y << 12 | x << 2); /* A R G B */
            uint8_t* o = poked_rgba + (y * 640 + x) * 4;
            o[0] = q[1], o[1] = q[2], o[2] = q[3], o[3] = q[0] | q[1] | q[2] | q[3] ? 255 : 0;
        }
    if (clear) memset(ppc_efb, 0, sizeof ppc_efb), ppc_efb_poked = 0;
}
/* Optional QPC trace of the last GX copy before each field, including empty fields. */
static int trace_fields = -1;
int vi_own_show; /* redraw.c says when the image copied is shown */
static LONGLONG copy_ticks;
static int at_copy; /* retraces left with images shown as soon as they are whole: the game begins the next one before the retrace */
static int hsd_presented; /* An immediate present consumes gx_frame_copied before the retrace. */
void vi_copied_disp(void);
void vi_copied_disp_clear(int clear) {
    efb_snapshot(clear);
    vi_copied_disp();
}
int gx_color_update = 1;
void vi_copied_disp(void) {
    extern bool aurora_frame_nearly_full(void), aurora_drawn_since_copy(void);
    /* a second copy with nothing drawn since the first and the colours masked only clears the depth (Sonic Mega
       Collection): shown, its empty image made one out of two black */
    if (!gx_color_update && !aurora_drawn_since_copy()) return;
    if (trace_fields != 0) copy_ticks = qpc();
    extern void thread_draws(void);
    extern int vi_in_retrace(void);
    if (!vi_in_retrace()) thread_draws(); /* Yoshi's Cookie copies in its retrace callback: the thread cut there was its idle one */
    gx_frame_copied = 1;
    /* HAL's library (Melee) goes on to its next image after the copy, or waits for a retrace before it with an image
       already drawn: shown at a retrace, some were incomplete or empty (a flicker). */
    static int hsd = -1;
    extern void aurora_mark_copy(void);
    if (vi_own_show) { aurora_mark_copy(); return; }
    if (hsd < 0) hsd = ppc_func_addr("HSD_VICopyXFBAsync") != 0;
    if (hsd || at_copy) { hsd_presented = 1; present(); aurora_mark_copy(); return; }
    aurora_mark_copy();
    if (!aurora_frame_nearly_full()) return;
    static unsigned said;
    if (said++ < 5) fprintf(stderr, "dolnative: image shown early, Aurora's frame nearly full (retrace %u)\n", retrace_count);
    present();
}

/* GXCopyTex: images drawn and never shown at all (TP after loading a stage's RELs: some 32 000 draws, its copies to
   textures the only pass ends) pile up the same. Past half, Aurora's frame is sent to the GPU with the last image shown
   again and the next drawing on into the EFB as the game left it (patched Aurora). */
static void show_again(void);
/* Also check between complete display lists. Crash Nitro Kart can fill the vertex buffer
   before the next copy. Never split a primitive or clear the EFB here. */
void vi_check_frame_capacity(void) {
    extern bool aurora_frame_nearly_full(void);
    extern int aurora_in_offscreen(void);
    if (!aurora_frame_nearly_full() || aurora_in_offscreen()) return;
    static unsigned said;
    if (said++ < 5) fprintf(stderr, "dolnative: unshown images sent to the GPU, Aurora's frame nearly full (retrace %u)\n", retrace_count);
    show_again();
}
static void show_again(void) { /* the last image shown, again; what is being drawn goes on into the EFB */
    extern void aurora_carry_efb(void);
    extern void aurora_keep_frame(bool keep);
    extern void aurora_wait_copy_readbacks(int step);
    aurora_keep_frame(true);
    aurora_end_frame();
    window_events();
    while (!aurora_begin_frame()) window_events();
    aurora_carry_efb();
    aurora_keep_frame(false);
    aurora_wait_copy_readbacks(1);
}

/* The picture as drawn so far, to the CPU (gx_bridge.c, GXPeekARGB) */
int vi_read_efb(void) {
    extern int aurora_read_efb(void);
    if (!aurora_read_efb()) return 0;
    show_again();
    return 1;
}

/* The in-game menu (overlay.cpp) is open: the game waits here, the menu drawn over its last image, and the
   retrace clock skips the time spent (the game does not run fast to catch it up). */
static void pause(void) {
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    extern void aurora_keep_frame(bool keep); /* patched Aurora: no clear of the game's image */
    aurora_keep_frame(true);
    extern void aurora_carry_efb(void); /* the scene kept too: a filter chosen in the menu is seen at once */
    while (overlay_is_open()) {
        aurora_carry_efb();
        ra_idle();
        overlay_draw();
        aurora_end_frame();
        Sleep(15);
        window_events();
        while (!aurora_begin_frame()) window_events();
    }
    aurora_keep_frame(false);
    QueryPerformanceCounter(&t1);
    start.QuadPart += t1.QuadPart - t0.QuadPart;
}

/* Aurora's messages through this program's own stderr (its default printer may not reach it). */
static void aurora_log(AuroraLogLevel level, const char* module, const char* msg, unsigned len) {
    static const char* names[] = {"debug", "info", "warning", "error", "fatal"};
    if (level == LOG_DEBUG) return;
    static int tracing = -1;
    if (tracing < 0) tracing = getenv("AURORA_TRACE_DRAWS") != NULL;
    /* a message repeated every draw (MP6: thousands per frame) would cost more than the game: the same text
       is shown the 1st, 10th, 100th... time only */
    static struct { uint64_t hash; uint64_t n; } seen[64];
    uint64_t h = 1469598103934665603ull;
    for (unsigned i = 0; i < len; i++) h = (h ^ (uint8_t)msg[i]) * 1099511628211ull;
    unsigned slot = (unsigned)(h % 64);
    if (seen[slot].hash != h) seen[slot].hash = h, seen[slot].n = 0;
    uint64_t n = ++seen[slot].n;
    for (uint64_t p = 1; p <= n; p *= 10) {
        if (p != n && !tracing) continue; /* a trace of the draws: every line */
        static char line[4096]; /* in one write: after a fatal one the program may end on another thread */
        int k = snprintf(line, sizeof line, "[aurora %s] [%s] %.*s%s\n", level <= LOG_FATAL ? names[level] : "?", module,
                         (int)len, msg, n > 1 && !tracing ? " (repeated)" : "");
        fwrite(line, 1, k < (int)sizeof line ? (size_t)k : sizeof line - 1, stderr);
        if (tracing) break;
        if (n > 1) fprintf(stderr, "  (%llu times so far)\n", (unsigned long long)n);
    }
}

/* Enhancements, all off unless asked (the menu sets them; without them the game looks as on the console):
     DOLN_SCALE=1..8  render at that multiple of the console's 640x480, or "window": the window's pixels
     DOLN_ASPECT=wide-hud  the picture's shape (see vi_set_aspect)
     DOLN_SIDES=black in widescreen, a scene kept in 4:3 has black bands (else its sides are drawn from its edges)
     DOLN_FILTER=pixels|smooth|tv  the picture's filter (overlay.cpp)
     DOLN_MSAA=2|4|8  DOLN_ANISOTROPY=2..16  DOLN_FULLSCREEN=1  DOLN_VSYNC=1  DOLN_FPS=1 (a counter) */
static int env_int(const char* name, int fallback) {
    const char* v = getenv(name);
    return v && *v ? atoi(v) : fallback;
}
extern void VISetFrameBufferScale(float scale);   /* Aurora extensions (dolphin/vi.h, dolphin/gx/GXAurora.h) */
extern void AuroraSetViewportPolicy(int policy); /* 0 fit, 1 stretch */

/* The picture's shape (DOLN_ASPECT): 0 "fit" 4:3 with bars, 1 "wide-hud" (widescreen, HUD near the sides carried to
   the screen's edges). Widescreen fills the window and patched Aurora widens the 3D and places the 2D
   (aurora_set_widescreen). Never stretched: the user's rule (no "stretch", no HUD kept in the middle either). */
static int aspect_mode, rel_43; /* rel_43: the loaded REL is shown at 4:3 with bars in widescreen */
static int stf; /* Sonic The Fighters is running (Sonic Gems Collection) */
static int rel_framed; /* in 4:3, the picture itself framed in black: its sides are filled over that */
static int rel_tiled; /* widened, its empty sides painted over from the picture (aurora_set_side_tiles) */
static int rel_hud_3d; /* its 2D stays with the 3D it frames, at the 4:3 scale, none carried to the edges */
extern void aurora_set_widescreen(float k, int hud);
extern void AuroraGetRenderSize(uint32_t* width, uint32_t* height);
/* Kirby Air Ride (Europe): its title and menus are pages modelled as far as the 4:3 picture, holes and the next page
   past it; its scene (0x80528AEF) is 0x12 in a race, the city or a stadium, 0x13 in Top Ride: wide there only */
int vi_kirby = -1; /* kept: a jump of the tests wipes the id */
static SDL_Window* window;
static void kirby_scene(void) {
    if (vi_kirby < 0 && ld32(0x80000000)) vi_kirby = !memcmp(ppc_host(0x80000000), "GKYP", 4);
    if (vi_kirby == 1) rel_43 = ld8(0x80528AEF) != 0x12 && ld8(0x80528AEF) != 0x13;
}
/* the 4:3 picture's share of the widened one's width (1: shown in 4:3) */
float vi_wide_k(void) {
    uint32_t w = 0, h = 0;
    extern uint32_t dol_end;
    stf = !memcmp(ppc_host(0x80000000), "G2X", 3) && dol_end == 0x801E9C0C; /* Sonic The Fighters: its pages of tiles are 4:3, only its fights and its opening are 3D past them */
    if (stf) {
        const uint32_t o = ld32(0x801E7FB0);
        rel_43 = rel_framed = o >= 0x80000000u && o < 0x817C0000u && (ld32(o + 0x38260) || !ld32(o + 0x3826C));
    }
    if (aspect_mode && !rel_43) AuroraGetRenderSize(&w, &h);
    if (aspect_mode && vi_kirby == 1) SDL_GetWindowSizeInPixels(window, (int*)&w, (int*)&h); /* asked while a race loads, still in 4:3 */
    float k = w && h && 3 * w > 4 * h ? 4.f * (float)h / (3.f * (float)w) : 1.f;
    extern int aurora_own_wide(void); /* the game's own 16:9 mode is on: its picture is 16:9, the rest alone is widened */
    if (aurora_own_wide()) k = k * 4.f / 3.f < 1.f ? k * 4.f / 3.f : 1.f;
    return k;
}
void vi_hud_centre(void) { hud_centre = 2; } /* the image being drawn and the next */
static int vi_pikmin, vi_pikmin2; /* it clears the disc's id in memory: read at the start */
static void widescreen_update(void) {
    uint32_t w = 0, h = 0;
    if (!memcmp(ppc_host(0x80000000), "GPZ", 3)) { /* Dr. Mario: its title alone has a decor past the 4:3 edges; the menus' wood, the story's frame end there */
        const uint32_t m = ld32(0x800030C8), s = m >= 0x80000000u && m < 0x817C0000u && ld32(m) == 2 ? ld32(m + 0x10) : 0;
        const uint32_t bss = s >= 0x80000000u && s < 0x817C0000u ? ld32(s + 0x30) : 0;
        if (bss >= 0x80000000u && bss < 0x817C0000u) rel_43 = ld32(bss + 0xB164) != 3;
    }
    if (!memcmp(ppc_host(0x80000000), "GSNP8P", 6)) rel_43 = ld32(0x801CC448) == 14; /* Sonic Adventure 2: its title and menus are 4:3 pictures, their bubbles alone go past */
    if (!memcmp(ppc_host(0x80000000), "GRSPAF", 6)) rel_43 = ld32(0x80360FC0) == 10; /* Soul Calibur 2: its choice of the fighters is one 4:3 page, its captions in frames */
    if (!memcmp(ppc_host(0x80000000), "GM8", 3)) { /* Metroid Prime: its only modules are its NES game, a 4:3 picture of indexed colours */
        extern int ppc_rel_linked(unsigned module);
        rel_43 = 0;
        for (unsigned i = 0; i < ppc_rel_module_count; i++) rel_43 |= ppc_rel_linked(ppc_rel_modules[i].index);
    }
    if (vi_pikmin) rel_43 = ld32(0x803A282C) == 6; /* the map of the areas: one 4:3 picture, its title's strip past it */
    if (vi_pikmin2) { /* its menus (card, saved games) are 4:3 pages, grids and strips ending there: those with no scene behind them */
        extern int gx_page_projections, gx_scene_projections;
        static int pages, scenes; /* images in a row */
        if (gx_scene_projections) scenes++, pages = 0;
        else if (gx_page_projections) pages++, scenes = 0;
        gx_page_projections = gx_scene_projections = 0;
        if (pages > 2) rel_43 = 1;
        if (scenes > 2) rel_43 = 0;
    }
    kirby_scene();
    extern void kirby_ride_shape(int racing);
    /* Zelda Collector's Edition: its NES games, a 4:3 picture in the middle of the one drawn */
    if (!memcmp(ppc_host(0x80000000), "PZL", 3)) rel_43 = vi_panned;
    if (vi_kirby == 1) kirby_ride_shape(!rel_43);
    if (aspect_mode) AuroraGetRenderSize(&w, &h);
    AuroraSetViewportPolicy(aspect_mode && !rel_43); /* the window filled, its render as wide as it */
    aurora_set_widescreen(aspect_mode && !rel_43 && w && h ? 4.f * (float)h / (3.f * (float)w) : 1.f, !rel_hud_3d && !hud_centre);
    extern void aurora_set_present_trim(float t); /* MP6 and MP7 draw 6 rows short at the top and bottom */
    aurora_set_present_trim(aspect_mode && (!memcmp(ppc_host(0x80000000), "GP6", 3) || !memcmp(ppc_host(0x80000000), "GP7", 3)) ? 0.0135f : 0.f);
    extern void aurora_set_widescreen_fill(float k); /* no black sides around a scene kept in 4:3 */
    extern void aurora_set_side_inset(float x); /* m603 is drawn inside a black frame */
    aurora_set_side_inset(!rel_framed ? 0.f : stf ? .014f : .022f);
    aurora_set_widescreen_fill(!aspect_mode || vi_panned ? 0.f : rel_43 ? .75f /* measured when shown */ : rel_tiled && w && h ? 4.f * (float)h / (3.f * (float)w) : 0.f);
    extern void aurora_set_widescreen_backdrops(int on); extern void aurora_set_widescreen_hud_3d(int on);
    extern void aurora_set_widescreen_apart(int on);
    if (!memcmp(ppc_host(0x80000000), "GMS", 3)) aurora_set_widescreen_apart(1);
    if (!memcmp(ppc_host(0x80000000), "GVJ", 3) || !memcmp(ppc_host(0x80000000), "G2V", 3)) aurora_set_widescreen_apart(2);
    if (!memcmp(ppc_host(0x80000000), "GZE", 3)) aurora_set_widescreen_apart(3);
    if (!memcmp(ppc_host(0x80000000), "GZL", 3)) aurora_set_widescreen_apart(5);
    if (!memcmp(ppc_host(0x80000000), "G2M", 3)) aurora_set_widescreen_apart(6);
    if (!memcmp(ppc_host(0x80000000), "GM8", 3)) aurora_set_widescreen_apart(10);
    if (!memcmp(ppc_host(0x80000000), "GFZ", 3)) aurora_set_widescreen_apart(7);
    if (!memcmp(ppc_host(0x80000000), "GSA", 3)) aurora_set_widescreen_apart(8);
    if (!memcmp(ppc_host(0x80000000), "GF7", 3)) aurora_set_widescreen_apart(9);
    if (vi_kirby == 1) aurora_set_widescreen_apart(11);
    extern void aurora_set_widescreen_tunnels(int on); /* MP5's mode menus */
    aurora_set_widescreen_tunnels(!memcmp(ppc_host(0x80000000), "GP", 2) || !memcmp(ppc_host(0x80000000), "GMP", 3));
    extern void aurora_set_widescreen_corners(int on);
    if (!memcmp(ppc_host(0x80000000), "GM4", 3)) aurora_set_widescreen_corners(1);
    if (!memcmp(ppc_host(0x80000000), "GAL", 3)) aurora_set_widescreen_backdrops(-1);
    extern void aurora_set_widescreen_pictures(int on);
    extern void aurora_set_widescreen_world_2d(int on);
    if (!memcmp(ppc_host(0x80000000), "G4S", 3)) aurora_set_widescreen_world_2d(1);
    extern void aurora_set_widescreen_strip(int width, int height, int holes); /* Viewtiful Joe's film, its holes above and below the scene */
    if (!memcmp(ppc_host(0x80000000), "GVJ", 3) || !memcmp(ppc_host(0x80000000), "G2V", 3)) aurora_set_widescreen_strip(256, 40, 8);
    if (!memcmp(ppc_host(0x80000000), "GOM", 3)) aurora_set_widescreen_pictures(1);
    /* its 2D is 400 before the eye: on a court, the scores and counters go to the edges; its menus are 4:3 pages */
    if (!memcmp(ppc_host(0x80000000), "GOMP01", 6)) aurora_set_widescreen_hud_3d(ld32(0x8053BD58) >> 31 ? 400 : 0); /* a pointer there; 1 in the menus */
    extern void aurora_set_widescreen_pieces(float gap, int run, float word);
    if (!memcmp(ppc_host(0x80000000), "G5S", 3) || !memcmp(ppc_host(0x80000000), "G6S", 3)) aurora_set_widescreen_pieces(0.1f, 8, 0.12f);
    if (!memcmp(ppc_host(0x80000000), "GVC", 3)) aurora_set_widescreen_pieces(0.03f, 32, 0.03f), aurora_set_widescreen_apart(4);
    if (!memcmp(ppc_host(0x80000000), "GSN", 3)) aurora_set_widescreen_hud_3d(1), aurora_set_widescreen_pieces(0.05f, 8, 0.12f); /* the karts' "sec." by its digits */
    if (!memcmp(ppc_host(0x80000000), "GXS", 3)) aurora_set_widescreen_hud_3d(1), aurora_set_widescreen_pieces(0.05f, 8, 0.12f); /* Sonic Adventure: as the second */
    if (!memcmp(ppc_host(0x80000000), "GEZ", 3)) aurora_set_widescreen_hud_3d(1), aurora_set_widescreen_pieces(0.05f, 8, 0.12f); /* Billy Hatcher: its counters wait past the 4:3 edges */
    if (!memcmp(ppc_host(0x80000000), "G9S", 3)) aurora_set_widescreen_hud_3d(-1);
    if (vi_pikmin2) {
        aurora_set_widescreen_apart(12);
        aurora_set_widescreen_hud_3d(836); /* as below, of 448 rows */
        aurora_set_widescreen_pieces(0.02f, 128, 0.02f); /* two players: their health is drawn after all the rest */
    }
    if (vi_pikmin) { /* Pikmin: its menus' bubbles and photos wait past the 4:3 edges; only play runs at one image for two retraces */
        aurora_set_widescreen_apart(12);
        extern void aurora_set_widescreen_page(int on);
        const uint32_t sys = ld32(0x803EC9CC);
        const int menu = sys >= 0x80000000u && sys < 0x817C0000u && ld32(sys + 20) == 1;
        aurora_set_widescreen_page(menu);
        aurora_set_widescreen_hud_3d(menu ? 0 : 896); /* its 2D is drawn 895.7 before the eye: a pixel for a unit */
        aurora_set_widescreen_pieces(0.02f, 32, 0.02f); /* its three counts are one row, their strokes drawn last; Olimar's health another */
        extern void aurora_set_widescreen_crop_3d(float k);
        uint32_t film = ld32(0x803A2814); /* the film player; +16 the film playing; +4 its name */
        if (film >= 0x80000000u && film < 0x817C0000u) film = ld32(film + 16);
        const int plates = film >= 0x80000000u && film < 0x817C0000u && ld32(film + 4) == 0x802AE5F8u;
        aurora_set_widescreen_crop_3d((float)plates); /* demo02, the wreck falling: its skies are plates as wide as 4:3 */
    }
    if (!memcmp(ppc_host(0x80000000), "GYQ", 3)) {
        extern void aurora_set_widescreen_page(int on);
        aurora_set_widescreen_hud_3d(511); /* its 2D, 511 or 2 before the eye */
        aurora_set_widescreen_page(ld8(0x800E8702) == 1); /* its menus are laid out as one page */
    }
}
static int name_in(const char* name, const char* const* list, unsigned n) {
    for (unsigned i = 0; i < n; i++)
        if (!_strnicmp(name, list[i], 4)) return 1;
    return 0;
}
/* Scenes with nothing modelled past the 4:3 picture would show black at the sides: in widescreen their 3D is
   cropped instead, top and bottom cut (the HUD still placed for it), or, where that cuts the play area or the scene
   is all 2D, the whole picture stays 4:3 with bars. MP5 minigames seen so in a sweep of every zone. */
extern void aurora_set_widescreen_crop_3d(float k);
extern void aurora_set_widescreen_rows(int on);
/* MP7 boards (w01-w06, w10): the opening flies over a board modelled only as far as the 4:3 picture (Windmillville,
   Pyramid Park, Neon Heights black past it), so the 3D is cropped while the board camera (PAL 0x8030C7E0) is far:
   its zoom (+0x68) is 15000-26000 there, 1500 in play */
static int mp7_board, mp7_far;
static void mp7_board_camera(void) {
    if (!mp7_board || !aspect_mode) return;
    uint32_t u = ld32(0x8030C848);
    float zoom;
    memcpy(&zoom, &u, 4);
    int out = zoom > 4000.f; /* not "far": a Windows macro */
    if (out != mp7_far) aurora_set_widescreen_crop_3d((float)(mp7_far = out));
}
/* Luigi's Mansion: the rooms modelled only a little past the 4:3 picture, black beyond: cropped just as much as it takes */
static void luigi_room(void) {
    static const struct { uint8_t room; float k; } crop[] = {{17, .82f}, {27, .81f}, {40, .82f}, {42, .82f}, {44, .78f}, {62, .82f}};
    if (!aspect_mode || memcmp(ppc_host(0x80000000), "GLMP01", 6)) return;
    uint32_t p = ld32(0x804C5850); /* r13+560: the room being drawn */
    unsigned room = p >= 0x80000000u && p < 0x81800000u ? ld32(p + 12) >> 24 : 255;
    float k = 0;
    for (unsigned i = 0; i < sizeof crop / sizeof *crop; i++)
        if (crop[i].room == room) k = crop[i].k;
    static float set;
    if (k != set) aurora_set_widescreen_crop_3d(set = k);
}
void vi_rel_linked(const char* name) {
    extern void hudson_warp_linked(const char* name);
    hudson_warp_linked(name);
    /* how much of the screen's width the 3D may still fill beside the 4:3 picture, by where the models end in a sweep of
       every zone: 1 crops to what 4:3 shows, less crops less (1/k of the 4:3 width is seen). MP7's opening and file
       select, MP6's: a badge waiting at the side, a hole in a corner */
    static const struct { char game, name[8]; float k; } crop[] = {
        {'P', "m424", .93f}, {'P', "m434", 1}, /* the pond's water is made of views copied to textures: black players once widened */
        {'5', "m503", 1}, {'5', "m504", 1}, {'5', "m506", 1}, {'5', "m510", 1}, {'5', "m515", 1}, {'5', "m523", 1}, {'5', "m534", 1},
        {'6', "boot", 1}, {'6', "file", 1}, {'6', "m662", .86f}, {'6', "m671", .87f}, {'6', "m675", .96f},
        {'6', "mdbank", .86f}, {'6', "mdmic", .86f}, {'6', "mdmini", .86f}, {'6', "mdparty", .86f}, {'6', "mdpresu", .86f}, {'6', "mdsing", .86f}, {'6', "option", .86f},
        {'7', "boot", 1}, {'7', "file", 1}, {'7', "m701", .95f}, {'7', "m716", .88f}, {'7', "m726", .95f}, {'7', "m727", .9f},
        {'7', "m731", .94f}, {'7', "m745", .91f}, {'7', "m770", .91f}, {'7', "m772", .95f}, {'7', "m774", 1},
        {'7', "m749", .89f}, {'7', "m776", .87f}, {'7', "m780", 1}, {'7', "m782", 1}, {'7', "m784", .945f}, {'7', "m785", .91f}, {'7', "results", .91f},
        {'7', "mdmini7", .87f}, {'7', "mggachi", .93f}, {'7', "mgriver", .91f}};
    /* cropping would cut where they play (penguins' ice, m516's floor, m521's clocks, m565's star, m573's field), and
       widened they show black past their sides (m552 is 2D); m532's stage and m539's slots are widened instead. Their
       bars painted with mirrored strips of their own edges was tried: the doubled toys, trees and panels showed */
    static const char* const bars[] = {"m505", "m516", "m521", "m552", "m565", "m573"};
    /* MP4: m412's snowfield ends at a top corner past the 4:3 picture, in
       play too (cropped, the pond would be cut); m415's carpet too (cropped, its painted paper vanishes) */
    static const char* const bars4[] = {"m412", "m415"};
    int mp6 = !memcmp(ppc_host(0x80000000), "GP6", 3), mp7 = !memcmp(ppc_host(0x80000000), "GP7", 3);
    int mp5 = !memcmp(ppc_host(0x80000000), "GP5", 3), mp4 = !memcmp(ppc_host(0x80000000), "GMP", 3);
    mp7_board = !memcmp(ppc_host(0x80000000), "GP7P", 4) && (name[0] | 32) == 'w' && name[1] >= '0' && name[1] <= '9';
    mp7_far = 0;
    char game = ((const char*)ppc_host(0x80000000))[2];
    float cropped = 0;
    for (unsigned i = 0; i < sizeof crop / sizeof *crop; i++)
        if (crop[i].game == game && !_strnicmp(name, crop[i].name, strnlen(crop[i].name, sizeof crop[i].name))) cropped = crop[i].k;
    const char* essai = getenv("DOLN_CROP"); /* debugging: this crop for every scene, none kept in 4:3 */
    if (essai) cropped = (float)atof(essai);
    aurora_set_widescreen_crop_3d(cropped);
    extern void aurora_set_widescreen_hudson(int on);
    aurora_set_widescreen_hudson(mp6 || mp7);
    aurora_set_widescreen_rows(mp5); /* its minigames' four score panels in a row */
    extern void aurora_set_widescreen_backdrops(int on);
    aurora_set_widescreen_backdrops(mp5); /* its round backdrops and skies write depth; MP4's grounds do too */
    /* the pinball table (m574) ends at the 4:3 edges: widened, its sides carry on its own starry sky, purple wall and flowers (each band:
       rows 0..1 of the picture, strip offset and width from its edge, rows it is taken from) instead of a blur */
    static const float pinball[] = {0.f, .37f, .008f, .16f, .012f, .09f, .37f, .71f, .008f, .03f, .43f, .27f,
                                    .71f, 1.f, .008f, .17f, .86f, .14f};
    extern void aurora_set_side_tiles(const float* bands, int count);
    const float* tiles = mp5 && !_strnicmp(name, "m574", 4) ? pinball : NULL;
    int ntiles = tiles ? 3 : 0;
    rel_43 = (mp5 && name_in(name, bars, sizeof bars / sizeof *bars)) ||
             (mp4 && name_in(name, bars4, sizeof bars4 / sizeof *bars4)) ||
             /* Panel de Pon, Yoshi's Cookie: all 2D, blocks and counters lie on a board drawn in the backdrop */
             (!memcmp(ppc_host(0x80000000), "GPZ", 3) && (!_strnicmp(name, "panepon", 7) || !_strnicmp(name, "ycookie", 7))) ||
             /* the rules page: its film, drawn in the corner then covered by a 4:3 page, showed beside it */
             ((mp6 || mp7) && !_strnicmp(name, "inst", 4)) ||
             /* m603: four views in a drawn frame, made for 4:3; m759's walls and m738's table end at the corners or
                sides, cropped they lost a side of the track, the score */
             (mp6 && !_strnicmp(name, "m603", 4)) || (mp7 && (!_strnicmp(name, "m759", 4) || !_strnicmp(name, "m738", 4)));
    if (essai) rel_43 = 0;
    rel_tiled = tiles != NULL;
    rel_framed = mp6 && !_strnicmp(name, "m603", 4);
    aurora_set_side_tiles(tiles, ntiles);
    /* MP5's file select: each save's box holds a 3D bubble; carried to the edges the boxes left their bubbles */
    rel_hud_3d = mp5 && !_strnicmp(name, "filesel", 7);
    /* Pushy Penguins reads its baked penguin copies back with the CPU and turns their black into transparency */
    extern void aurora_set_copy_to_ram(int on);
    aurora_set_copy_to_ram(mp5 && !_strnicmp(name, "m505", 4));
    extern void gx_forget_part_copies(void);
    if (mp5) gx_forget_part_copies();
    widescreen_update();
}

int vi_wide(void) { return aspect_mode; }
void vi_page_43(int on) { rel_43 = on, widescreen_update(); } /* a scene that is one 4:3 page (runtime/games) */
void vi_set_aspect(int mode) { /* also from the in-game menu */
    aspect_mode = mode;
    widescreen_update();
}

static void apply_enhancements(void) {
    const char* aspect = getenv("DOLN_ASPECT");
    vi_pikmin = !memcmp(ppc_host(0x80000000), "GPIP01", 6), vi_pikmin2 = !memcmp(ppc_host(0x80000000), "GPV", 3);
    /* "wide" (HUD in the middle) was folded into it; "stretch" and anything else: 4:3 */
    vi_set_aspect(aspect && (!strcmp(aspect, "wide-hud") || !strcmp(aspect, "wide")));
    extern void aurora_set_side_fill(int on); /* DOLN_SIDES=black: a 4:3 scene's sides left black, else drawn from its edges */
    aurora_set_side_fill(!getenv("DOLN_SIDES") || strcmp(getenv("DOLN_SIDES"), "black"));
    extern void aurora_set_side_holes(int on); /* Smash Bros. Melee: the void around its stages is black */
    aurora_set_side_holes(memcmp(ppc_host(0x80000000), "GAL", 3) != 0);
}

/* DOLN_SHADERS=1 (tools/dolnative.py --shaders): compiles the shaders the game is known to use (the list merged
   into Aurora's pipeline cache) without a window, then stops; the menu's event stops it cleanly before the end. */

static uint32_t pending_pipelines(void) {
    return (uint32_t)InterlockedCompareExchange((volatile LONG*)&aurora_get_stats()->queuedPipelines, 0, 0);
}

/* The shaders the game is known to use, finished before it starts its clocks: the game's window shows how far that is, and
   lets the player start at once. A few seconds once they have been compiled, longer the first time.
   OpenGL/WebGPU build pipelines from the frame loop and cannot wait here. */
static void wait_for_pipelines(AuroraInfo info) {
    if (info.backend != BACKEND_D3D12 && info.backend != BACKEND_D3D11 && info.backend != BACKEND_VULKAN) return;
    extern void aurora_set_preparing(int on); /* patched Aurora */
    extern int overlay_prepare(uint32_t done, uint32_t total, double left); /* 1: the player does not want to wait */
    uint32_t total = pending_pipelines();
    if (!total) return;
    ULONGLONG started = GetTickCount64(), last_progress = started;
    uint32_t previous = total, left;
    int skipped = 0;
    aurora_set_preparing(1);
    while (!skipped && (left = pending_pipelines()) != 0) {
        ULONGLONG now = GetTickCount64();
        if (left != previous) last_progress = now;
        if (now - last_progress >= 60000) break;
        if (left > total) total = left;
        previous = left;
        window_events();
        if (aurora_begin_frame()) {
            double done = total - left, spent = (now - started) / 1000.0;
            skipped = overlay_prepare(total - left, total, spent > 3 && done ? spent * left / done : -1);
            aurora_end_frame();
        }
        Sleep(15);
    }
    aurora_set_preparing(0);
    fprintf(stderr, "shaders: startup_ms=%llu total=%u remaining=%u%s\n",
            (unsigned long long)(GetTickCount64() - started), total, pending_pipelines(), skipped ? " (skipped)" : "");
}

static void compile_shaders(void) {
    HANDLE stop = OpenEventA(SYNCHRONIZE, FALSE, "Local\\dolnative-shaders-stop");
    uint32_t total = 0, left;
    while ((left = pending_pipelines()) != 0) {
        if (left > total) total = left;
        printf("shaders: %u/%u\n", total - left, total);
        if (stop ? WaitForSingleObject(stop, 250) == WAIT_OBJECT_0 : (Sleep(250), 0)) break;
    }
    aurora_shutdown();
    ExitProcess(left ? 3 : 0);
}

void vi_start(void) {
    AuroraConfig config = {0};
    config.msaa = env_int("DOLN_MSAA", 1) > 1 ? 4 : 1; /* WebGPU has no other: 2 and 8 stopped the game with Vulkan */
    config.maxTextureAnisotropy = (uint16_t)env_int("DOLN_ANISOTROPY", 1); /* Aurora's own default would be 16 */
    config.startFullscreen = env_int("DOLN_FULLSCREEN", 0) != 0;
    config.imGuiInitCallback = overlay_imgui_init;
    config.logCallback = aurora_log;
    config.appName = "dolnative";
    config.windowPosX = -1;
    config.windowPosY = -1;
    config.windowWidth = 1280;
    config.windowHeight = 960;
    if (getenv("DOLN_WINDOW")) /* WxH: tests opening a widescreen window without the desktop */
        sscanf(getenv("DOLN_WINDOW"), "%ux%u", &config.windowWidth, &config.windowHeight);
    if (getenv("DOLN_AWAY")) config.windowPosX = config.windowPosY = 20000; /* tests: past the screen's edge */
    /* the game is paced by the retrace clock above; DOLN_VSYNC=1 also waits for the screen (no tearing) */
    config.vsync = env_int("DOLN_VSYNC", 0) != 0;
    /* RE:CV's title menu: its text and the backdrop drawn after it get the same depth under D3D12 (DXC and FXC alike,
       right under Vulkan), so the text is hidden there */
    if (!memcmp(ppc_host(0x80000000), "GCD", 3)) config.desiredBackend = BACKEND_VULKAN;
    const char* backend = getenv("DOLN_BACKEND"); /* tried first, then the others as usual */
    if (backend) config.desiredBackend = !strcmp(backend, "d3d11") ? BACKEND_D3D11 : !strcmp(backend, "vulkan") ? BACKEND_VULKAN : BACKEND_D3D12;
    /* Aurora's user folder: settings, shader caches, memory card images */
    static char user[MAX_PATH];
    const char* appdata = getenv("APPDATA");
    if (getenv("DOLN_USER_DIR")) { /* another folder (tests running side by side) */
        snprintf(user, sizeof user, "%s", getenv("DOLN_USER_DIR"));
        CreateDirectoryA(user, NULL);
        config.userPath = user;
        config.cachePath = user; /* its own shader cache: a killed test once corrupted the shared one */
    } else if (appdata) {
        snprintf(user, sizeof user, "%s\\dolnative", appdata);
        CreateDirectoryA(user, NULL);
        config.userPath = user;
        /* each game its own shader cache: Aurora compiles all of it at every start */
        static char shaders[MAX_PATH];
        snprintf(shaders, sizeof shaders, "%s\\shaders", user);
        CreateDirectoryA(shaders, NULL);
        snprintf(shaders, sizeof shaders, "%s\\shaders\\%.6s", user, (const char*)ppc_host(0x80000000));
        CreateDirectoryA(shaders, NULL);
        config.cachePath = shaders;
    }
    aurora_set_game_name((const char*)ppc_host(0x80000000));
    /* Set the scale before Aurora allocates its first framebuffer. */
    const char* scale = getenv("DOLN_SCALE");
    if (!scale || strcmp(scale, "window")) VISetFrameBufferScale((float)env_int("DOLN_SCALE", 1));
    AuroraInfo info = aurora_initialize(0, NULL, &config);
    window = info.window;
    if (getenv("DOLN_SHADERS")) compile_shaders();
    apply_enhancements();
    overlay_start(info.window);
    /* not in the tests, which have a folder of their own, unless they ask for it */
    if (env_int("DOLN_WAIT_SHADERS", getenv("DOLN_USER_DIR") == NULL)) wait_for_pipelines(info);
    extern const char* host_disc_path;
    ra_start(host_disc_path);
    extern void aurora_set_guest_memory(const void* base, unsigned size); /* patched Aurora */
    aurora_set_guest_memory(ppc_mem, 0x01800000); /* CP array bases in display lists (J3D) */
    extern void static_dl_init(void);
    static_dl_init(); /* the game's own display lists, translated at recompilation */
    window_events(); /* Let SDL enumerate controllers before the first timed frame. */
    while (!aurora_begin_frame()) window_events();
}

/* What the retrace interrupt does, once per field whichever thread sees it pass. */
/* A picture the game draws with the CPU straight into the memory shown, without the graphics processor (Resident
   Evil Code Veronica's language menu): once no image was copied there for a while, what changes in it is shown. */
static uint64_t xfb_hash(uint32_t fb, int* plain) {
    const uint8_t* p = ppc_host(0x80000000u | (fb & 0x3FFFFFFF));
    uint64_t sum = 0, v, first;
    int same = 1;
    memcpy(&first, p, 8);
    for (uint32_t i = 0; i < xfb_w * xfb_h * 2; i += 8) {
        memcpy(&v, p + i, 8);
        same &= v == first;
        sum = (sum ^ v) * 0x9E3779B97F4A7C15ull;
        sum ^= sum >> 29;
    }
    if (plain) *plain = same;
    return sum;
}
/* a few of its words, cheap enough for every copy */
static uint64_t xfb_probe(uint32_t fb) {
    const uint8_t* p = ppc_host(0x80000000u | (fb & 0x3FFFFFFF));
    uint64_t sum = 0, v;
    for (uint32_t i = 0; i + 8 <= xfb_w * xfb_h * 2; i += 1016) memcpy(&v, p + i, 8), sum = (sum ^ v) * 0x9E3779B97F4A7C15ull;
    return sum;
}
static int xfb_in_memory(uint32_t fb) {
    return xfb_w && xfb_h && (uint64_t)xfb_w * xfb_h * 2 + (fb & 0x3FFFFFFF) <= 0x01800000;
}
/* What each picture in memory held when the GPU copied there (the sum the first time, the probe every time): a change
   since is the CPU's drawing */
static uint32_t seen_fb[4];
static uint64_t seen_sum[4], seen_probe[4];
static int seen_slot(uint32_t fb) {
    int f = 0;
    while (f < 3 && seen_fb[f] && seen_fb[f] != fb) f++;
    return f;
}
void vi_copy_to(uint32_t fb) {
    fb = 0x80000000u | (fb & 0x3FFFFFFF);
    if (!xfb_in_memory(fb)) return;
    int f = seen_slot(fb);
    if (trace_vi()) fprintf(stderr, "vi: copy to %08X at retrace %u\n", fb, retrace_count);
    if (seen_fb[f] != fb) seen_fb[f] = fb, seen_sum[f] = xfb_hash(fb, NULL);
    seen_probe[f] = xfb_probe(fb);
}
static void xfb_by_cpu(int copied) {
    extern void aurora_set_cpu_picture(const uint8_t* rgba, uint32_t w, uint32_t h);
    static uint32_t quiet;
    static uint64_t shown;
    static int on, ever;
    /* the screen black while the game loads over the picture's memory (Spyro: Enter the Dragonfly) */
    static int blacked;
    extern int aurora_in_offscreen(void);
    if (black != blacked && !aurora_in_offscreen()) {
        static const uint32_t dark[12] = {0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000,
                                          0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000};
        blacked = black, on = 0;
        aurora_set_cpu_picture(black ? (const uint8_t*)dark : NULL, black ? 4 : 0, black ? 3 : 0);
        if (!copied) show_again();
    }
    if (blacked) { quiet = 0; return; }
    if (!xfb_in_memory(next_fb)) return;
    uint32_t fb = 0x80000000u | (next_fb & 0x3FFFFFFF);
    int f = seen_slot(fb);
    if (copied) {
        ever = 1;
        quiet = 0;
        if (poked) { /* pixels poked into the EFB went out with this copy */
            aurora_set_cpu_picture(poked_rgba, 640, efb_h), on = 1, poked = 0;
            return;
        }
        if (on) aurora_set_cpu_picture(NULL, 0, 0), on = 0;
        return;
    }
    if (++quiet < 10) return;
    int plain;
    uint64_t sum = xfb_hash(fb, &plain);
    /* what was there before; the same as at the last copy: the GPU's picture went over it on the console (Spyro: Enter the
       Dragonfly uses the picture not shown as a work area, its leftovers came up as a green screen) */
    static uint32_t last_fb;
    if ((quiet == 10 || fb != last_fb) && ever) shown = seen_fb[f] == fb && seen_probe[f] != xfb_probe(fb) ? seen_sum[f] : sum;
    last_fb = fb;
    if (plain && !on) shown = sum;
    const uint8_t* p = ppc_host(fb);
    uint32_t n = xfb_w * xfb_h * 2;
    if (sum == shown) {
        /* a still picture (RE:CV's language menu): shown again now and then, so the window keeps answering */
        if (quiet % 10 == 0) {
            if (on || !ever) gx_frame_copied = 1;
            else show_again();
        }
        return;
    }
    // aurora_set_cpu_picture copies the pixels before returning. Reuse the conversion buffer across frames.
    static uint8_t* rgba;
    static uint32_t capacity;
    if (n > capacity) {
        uint8_t* larger = realloc(rgba, n * 2);
        if (!larger) return;
        rgba = larger;
        capacity = n;
    }
    shown = sum;
    xfb_convert(rgba, p, n / 2);
    { /* DOLN_XFB_DUMP=<prefix>: every 100th picture the CPU wrote as <prefix>NNN.ppm (shot.req does not see this layer) */
        static const char* dump; static int checked, count;
        if (!checked) checked = 1, dump = getenv("DOLN_XFB_DUMP");
        if (dump && count++ % 100 == 0) {
            char path[512];
            snprintf(path, sizeof path, "%s%03d.ppm", dump, count / 100);
            FILE* f = fopen(path, "wb");
            if (f) {
                fprintf(f, "P6 %u %u 255\n", xfb_w, xfb_h);
                for (uint32_t i = 0; i < xfb_w * xfb_h; i++) fwrite(rgba + 4 * i, 1, 3, f);
                fclose(f);
            }
        }
    }
    if (trace_vi()) fprintf(stderr, "vi: CPU picture at %08X, %u retraces without a copy (%u)\n", fb, quiet, retrace_count);
    aurora_set_cpu_picture(rgba, xfb_w, xfb_h);
    on = 1;
    gx_frame_copied = 1; /* shown at this retrace */
}

static int in_retrace; /* its callbacks are running */
static void retrace(PPCContext* c) {
    retrace_count++;
    if (trace_fields < 0) trace_fields = getenv("DOLN_TRACE_FIELDS") != NULL;
    if (trace_fields) {
        fprintf(stderr, "field: %u %lld %lld %lld %lld %d %d\n", retrace_count, field_time(retrace_count),
                qpc(), copy_ticks, vi_last_pad, gx_frame_copied, hsd_presented);
        copy_ticks = 0;
    }
    static int trace = -1;
    if (trace < 0) trace = getenv("DOLN_TRACE_VI") != NULL;
    if (trace && retrace_count % 60 == 0)
        fprintf(stderr, "vi: retrace %u pre %08X post %08X copied %d next fb %08X\n", retrace_count, pre_cb, post_cb,
                gx_frame_copied, next_fb);
    current_fb = next_fb;
    static int watch_every = -1; /* DOLN_WATCH_EVERY: retraces between two DOLN_WATCH lines (50) */
    if (watch_every < 0) watch_every = getenv("DOLN_WATCH_EVERY") ? atoi(getenv("DOLN_WATCH_EVERY")) : 50;
    if (watch_every > 0 && retrace_count % watch_every == 0) {
        extern void ppc_watch(PPCContext* c);
        ppc_watch(c);
    }
    static int threads_every = -1; /* DOLN_THREADS_EVERY: retraces between two dumps of where each thread waits */
    if (threads_every < 0) threads_every = getenv("DOLN_THREADS_EVERY") ? atoi(getenv("DOLN_THREADS_EVERY")) : 0;
    if (threads_every > 0 && retrace_count % threads_every == 0) {
        extern void thread_dump(void);
        fprintf(stderr, "threads at retrace %u (game lr 0x%08X):\n", retrace_count, c->lr);
        thread_dump();
        uint32_t sp = c->r[1];
        for (int k = 0; k < 12 && (sp & 0xFE000000u) == 0x80000000u; k++, sp = ld32(sp))
            fprintf(stderr, "    game <- %08X (%s)\n", ld32(sp + 4), ppc_func_name_at(ld32(sp + 4)));
    }
    in_retrace++;
    int copied = gx_frame_copied || hsd_presented;
    xfb_by_cpu(copied);
    hsd_presented = 0;
    /* Aurora shows the EFB, not the copy: a late game has begun its next image there, and it was shown half drawn, the
       other half alone after it (Sunshine: Mario, faces, shadows and texts missing for one image) */
    extern bool aurora_drawn_since_copy(void);
    extern int aurora_in_offscreen(void);
    int begun = copied && (aurora_in_offscreen() || aurora_drawn_since_copy());
    if (begun) at_copy = 100; /* kept a while: one image shown late out of two would halve the rate */
    else if (at_copy) at_copy--;
    if (gx_frame_copied && !vi_high_fps_active && !begun) present();
    mp7_board_camera();
    luigi_room();
    uint32_t r3 = c->r[3];
    extern void pads_poll(void);
    if (console_mode) pads_poll();
    extern uint32_t pad_sampling_cb;
    if (pad_sampling_cb) ppc_call_indirect(c, pad_sampling_cb);
    if (pre_cb) { c->r[3] = retrace_count; ppc_call_indirect(c, pre_cb); }
    ppc_run_deferred(c);
    extern LONGLONG ai_poll(PPCContext* c);
    ai_poll(c);
    extern LONGLONG alarm_poll(PPCContext* c, uint32_t thread_context);
    alarm_poll(c, 0);
    extern void hudson_warp_tick(PPCContext* c);
    hudson_warp_tick(c);
    extern void zelda_warp_tick(PPCContext* c, uint32_t retrace);
    zelda_warp_tick(c, retrace_count);
    extern void zones_tick(PPCContext* c, uint32_t retrace);
    zones_tick(c, retrace_count);
    extern void melee_warp_tick(uint32_t retrace);
    melee_warp_tick(retrace_count);
    if (post_cb) { c->r[3] = retrace_count; ppc_call_indirect(c, post_cb); }
    in_retrace--;
    c->r[3] = r3;
}

/* With every thread waiting: run the retraces that are due, as the interrupt would, and say when the next
   one is (0 before the game started the video). A thread woken by an interrupt runs before the next retrace: Space
   Raiders' takes one frame per wake-up from a queue of 5, which late retraces run in a row overflowed (OSPanic). */
LONGLONG vi_idle(PPCContext* c) {
    clock_init();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart - field_time(retrace_count + 1) > freq.QuadPart / 10)
        start.QuadPart = now.QuadPart - (field_time(retrace_count + 1) - start.QuadPart);
    extern int thread_due(void);
    while (now.QuadPart >= field_time(retrace_count + 1) && !thread_due()) retrace(c);
    return field_time(retrace_count + 1);
}

int vi_in_retrace(void) { return in_retrace; }
/* when the next retrace is due, 0 before the first one (natives_thread.c, late_watch: another host thread) */
LONGLONG vi_next_field(void) { return freq.QuadPart ? field_time(retrace_count + 1) : 0; }

/* The caller sleeps until the next field, as a thread does on the console: the game's other threads (THP
   decoding...) run in the meantime, and may wait for the same retrace. */
PPC_NATIVE(VIWaitForRetrace) {
    if (vi_high_fps_pace_once) {
        vi_high_fps_pace_once = 0;
        double tfps = vi_target_fps();
        if (tfps > 0.0) {
            vi_wait_target_fps(c, tfps);
            return;
        }
    }
    extern void thread_sleep_until(PPCContext* c, LONGLONG deadline);
    clock_init();
    uint32_t target = retrace_count + 1;
    LONGLONG t0 = qpc();
    thread_sleep_until(c, field_time(target)); /* lets go of the guest lock while idle */
    perf_sleep += qpc() - t0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart - field_time(retrace_count + 1) > freq.QuadPart / 10) {
        /* far behind (a long load): skip the missed fields instead of racing through them */
        start.QuadPart = now.QuadPart - (field_time(retrace_count + 1) - start.QuadPart);
    }
    while (retrace_count < target || now.QuadPart >= field_time(retrace_count + 1)) {
        retrace(c);
        if (retrace_count >= target && now.QuadPart < field_time(retrace_count + 1)) break;
    }
}

/* The images added between two steps (redraw.c): the image just drawn and copied is kept aside (the frame ends, unshown) */
LONGLONG vi_field_time(uint32_t retrace) { return field_time(retrace); }
extern void aurora_hold_frame(int what);
void vi_hold_image(void) {
    extern void aurora_wait_copy_readbacks(int step);
    gx_frame_copied = 0;
    aurora_hold_frame(1);
    aurora_end_frame();
    while (!aurora_begin_frame()) window_events();
    aurora_wait_copy_readbacks(0);
}
extern void aurora_show_at(int64_t when);
/* the one drawn since goes to the render thread, which shows it at `when` */
void vi_show_added(LONGLONG when) {
    aurora_show_at(when);
    aurora_hold_frame(3); /* an added one, for the pictures taken in tests */
    gx_frame_copied = 1;
    adding = 1;
    present();
    adding = 0;
}
/* and the game's own after it: the one kept, or the one just copied when none was added */
void vi_show_own(int held, LONGLONG when) {
    aurora_show_at(when);
    if (held) aurora_hold_frame(2);
    gx_frame_copied = 1;
    present();
    hsd_presented = 1; /* the retrace has nothing to show */
}

/* How much of the game's step one image shows, for the games drawn faster than they run (runtime/games/*_fps.c): the time
   really gone by, or the whole game slows down when the PC or the screen does not reach the rate chosen. Once an image. */
double vi_sim_step(double sim_hz, double target_fps) {
    static LONGLONG last;
    clock_init();
    LONGLONG now = qpc();
    double dt = last ? (double)(now - last) / (double)freq.QuadPart : 0.0;
    last = now;
    if (fabs(dt * target_fps - 1.0) < 0.03) dt = 1.0 / target_fps; /* on time: an even step */
    return dt * sim_hz > 1.0 ? 1.0 : dt * sim_hz; /* one step an image at most, as on the console */
}

/* High-refresh-rate presentation clock (e.g. DOLN_SMS_FPS=144): presents rendered frames at `target_fps`
   while keeping the console's VI retrace counter, callbacks, alarms and audio on the authentic 50/59.94 Hz
   real-time clock so game timers, movies and sound never speed up. */
void vi_wait_target_fps(PPCContext* c, double target_fps) {
    extern void thread_sleep_until(PPCContext* c, LONGLONG deadline);
    static LARGE_INTEGER vstart;
    static uint64_t vframe;
    static double vfps;
    clock_init();
    if (!vstart.QuadPart || vfps != target_fps) {
        QueryPerformanceCounter(&vstart);
        vframe = 0;
        vfps = target_fps;
    }
    vframe++;
    LONGLONG deadline = vstart.QuadPart + (LONGLONG)((double)vframe * (double)freq.QuadPart / vfps);
    LONGLONG spin_margin = freq.QuadPart / 2500; /* 0.4 ms hybrid spin-wait for rock-solid frame pacing */
    LONGLONG t0 = qpc();
    if (deadline - t0 > spin_margin)
        thread_sleep_until(c, deadline - spin_margin);
    LARGE_INTEGER now;
    do {
        QueryPerformanceCounter(&now);
        if (now.QuadPart >= deadline) break;
        YieldProcessor();
    } while (1);
    perf_sleep += now.QuadPart - t0;
    if (now.QuadPart - deadline > freq.QuadPart / 20) {
        vstart = now;
        vframe = 0;
    }
    if (gx_frame_copied) present();
    /* Advance real VI retraces that are due (50/59.94 Hz), without double-presenting. */
    if (now.QuadPart - field_time(retrace_count + 1) > freq.QuadPart / 10)
        start.QuadPart = now.QuadPart - (field_time(retrace_count + 1) - start.QuadPart);
    while (now.QuadPart >= field_time(retrace_count + 1)) retrace(c);
    extern LONGLONG ai_poll(PPCContext* c);
    ai_poll(c);
    extern LONGLONG alarm_poll(PPCContext* c, uint32_t thread_context);
    alarm_poll(c, 0);
}
