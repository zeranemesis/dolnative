/* Native video interface: the retrace is a host clock at the console's field rate, and a frame that the
   game copied out (GXCopyDisp) is presented by Aurora at the retrace that follows, like the VI shows it. */
#include <windows.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include "gx_bridge.h"
#include "xfb.h"

void aurora_set_game_name(const char* id); /* aurora_region.cpp */


static uint32_t retrace_count, pre_cb, post_cb, next_fb, current_fb;
uint32_t vi_retrace_count(void) { return retrace_count; }
static int black = 1;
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
PPC_NATIVE(VIConfigure) {
    GXRenderModeObj m = render_mode_from_guest(c->r[3]);
    xfb_w = (m.fbWidth + 15) & ~15, xfb_h = m.xfbHeight, efb_h = m.efbHeight > 528 ? 528 : m.efbHeight;
    set_field_rate((uint32_t)m.viTVmode >> 2);
    VIConfigure(&m);
}
PPC_NATIVE(VIConfigurePan) { (void)c; }
PPC_NATIVE(VIFlush) { (void)c; }
PPC_NATIVE(VISetBlack) { black = (int)c->r[3]; }
PPC_NATIVE(VISetNextFrameBuffer) { next_fb = c->r[3]; }
PPC_NATIVE(VIGetNextFrameBuffer) { c->r[3] = next_fb; }
PPC_NATIVE(VIGetCurrentFrameBuffer) { c->r[3] = current_fb; }
/* polled in a loop until it moves (Skies of Arcadia, 9 -> 50 i/s): a call right after the last one waits for an interrupt */
PPC_NATIVE(VIGetRetraceCount) { static long long seen[2]; ppc_idle(c, seen); c->r[3] = retrace_count; }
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
void overlay_draw(void);
void ra_start(const char* disc_path); /* achievements.cpp */
void ra_frame(uint32_t retraces);
void ra_idle(void);

static void window_events(void) {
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
            aurora_shutdown();
#ifdef DOLN_TRAIN
            /* ExitProcess bypasses the profiler's atexit handler. */
            extern int __llvm_profile_write_file(void);
            (void)__llvm_profile_write_file();
#endif
            ExitProcess(0);
        }
        if (e->type == AURORA_SDL_EVENT) overlay_event(&e->sdl);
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
/* DOLN_PERF: time the game thread spends handing images to Aurora (end/begin frame, waits for a free frame
   included) and asleep until the next retrace, over each second */
static LONGLONG perf_render, perf_sleep, perf_events;
LONGLONG vi_last_pad;
volatile LONGLONG vi_profile_present;
LONGLONG vi_perf_pad, vi_perf_audio; /* PADRead (natives_pad.c), audio out (natives_ai_dsp.c) */
LONGLONG qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

/* Frame boundary for Aurora: present what was copied, read window events, open the next frame. */
static void present(void) {
    static unsigned frames;
    extern volatile unsigned vi_frames_shown;
    vi_frames_shown++;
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
                else fputs("qpc_ticks,frequency,retrace,pad_ticks\n", timings);
            }
            perf = timings || getenv("DOLN_PERF") != NULL;
        }
        if (perf) {
            LARGE_INTEGER now, f;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&f);
            if (timings) {
                fprintf(timings, "%lld,%lld,%u,%lld\n", now.QuadPart, f.QuadPart, retrace_count, vi_last_pad);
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
    extern void aurora_wait_copy_readbacks(void); /* copies to RAM of the frame just ended, in the game's memory */
    aurora_wait_copy_readbacks();
    perf_events += t1 - t0;
    perf_render += qpc() - t1;
    if (overlay_is_open()) pause();
    if (hud_centre) hud_centre--;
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
static LONGLONG copy_ticks;
static int hsd_presented; /* An immediate present consumes gx_frame_copied before the retrace. */
void vi_copied_disp(void);
void vi_copied_disp_clear(int clear) {
    efb_snapshot(clear);
    vi_copied_disp();
}
void vi_copied_disp(void) {
    extern bool aurora_frame_nearly_full(void);
    if (trace_fields != 0) copy_ticks = qpc();
    gx_frame_copied = 1;
    /* HAL's library (Melee) goes on to its next image after the copy, or waits for a retrace before it with an image
       already drawn: shown at a retrace, some were incomplete or empty (a flicker). */
    static int hsd = -1;
    if (hsd < 0) hsd = ppc_func_addr("HSD_VICopyXFBAsync") != 0;
    if (hsd) { hsd_presented = 1; present(); return; }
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
    if (!aurora_frame_nearly_full()) return;
    static unsigned said;
    if (said++ < 5) fprintf(stderr, "dolnative: unshown images sent to the GPU, Aurora's frame nearly full (retrace %u)\n", retrace_count);
    show_again();
}
static void show_again(void) { /* the last image shown, again; what is being drawn goes on into the EFB */
    extern void aurora_carry_efb(void);
    extern void aurora_keep_frame(bool keep);
    extern void aurora_wait_copy_readbacks(void);
    aurora_keep_frame(true);
    aurora_end_frame();
    window_events();
    while (!aurora_begin_frame()) window_events();
    aurora_carry_efb();
    aurora_keep_frame(false);
    aurora_wait_copy_readbacks();
}

/* The in-game menu (overlay.cpp) is open: the game waits here, the menu drawn over its last image, and the
   retrace clock skips the time spent (the game does not run fast to catch it up). */
static void pause(void) {
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    extern void aurora_keep_frame(bool keep); /* patched Aurora: no clear of the game's image */
    aurora_keep_frame(true);
    while (overlay_is_open()) {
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
    /* a message repeated every draw (MP6: thousands per frame) would cost more than the game: the same text
       is shown the 1st, 10th, 100th... time only */
    static struct { uint64_t hash; uint64_t n; } seen[64];
    uint64_t h = 1469598103934665603ull;
    for (unsigned i = 0; i < len; i++) h = (h ^ (uint8_t)msg[i]) * 1099511628211ull;
    unsigned slot = (unsigned)(h % 64);
    if (seen[slot].hash != h) seen[slot].hash = h, seen[slot].n = 0;
    uint64_t n = ++seen[slot].n;
    for (uint64_t p = 1; p <= n; p *= 10) {
        if (p != n) continue;
        fprintf(stderr, "[aurora %s] [%s] %.*s%s\n", level <= LOG_FATAL ? names[level] : "?", module, (int)len, msg,
                n > 1 ? " (repeated)" : "");
        if (n > 1) fprintf(stderr, "  (%llu times so far)\n", (unsigned long long)n);
    }
}

/* Enhancements, all off unless asked (the menu sets them; without them the game looks as on the console):
     DOLN_SCALE=1..8  render at that multiple of the console's 640x480, or "window": the window's pixels
     DOLN_ASPECT=wide-hud  the picture's shape (see vi_set_aspect)
     DOLN_SIDES=fill  in widescreen, a scene kept in 4:3 has its sides drawn from its edges (else black bands)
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
static int rel_tiled; /* widened, its empty sides painted over from the picture (aurora_set_side_tiles) */
static int rel_hud_3d; /* its 2D stays with the 3D it frames, at the 4:3 scale, none carried to the edges */
extern void aurora_set_widescreen(float k, int hud);
extern void AuroraGetRenderSize(uint32_t* width, uint32_t* height);
/* the 4:3 picture's share of the widened one's width (1: shown in 4:3) */
float vi_wide_k(void) {
    uint32_t w = 0, h = 0;
    if (aspect_mode && !rel_43) AuroraGetRenderSize(&w, &h);
    return w && h && 3 * w > 4 * h ? 4.f * (float)h / (3.f * (float)w) : 1.f;
}
void vi_hud_centre(void) { hud_centre = 2; } /* the image being drawn and the next */
static void widescreen_update(void) {
    uint32_t w = 0, h = 0;
    if (aspect_mode) AuroraGetRenderSize(&w, &h);
    AuroraSetViewportPolicy(aspect_mode && !rel_43); /* the window filled, its render as wide as it */
    aurora_set_widescreen(aspect_mode && !rel_43 && w && h ? 4.f * (float)h / (3.f * (float)w) : 1.f, !rel_hud_3d && !hud_centre);
    extern void aurora_set_present_trim(float t); /* MP6 and MP7 draw 6 rows short at the top and bottom */
    aurora_set_present_trim(aspect_mode && (!memcmp(ppc_host(0x80000000), "GP6", 3) || !memcmp(ppc_host(0x80000000), "GP7", 3)) ? 0.0135f : 0.f);
    extern void aurora_set_widescreen_fill(float k); /* no black sides around a scene kept in 4:3 */
    aurora_set_widescreen_fill(aspect_mode && rel_tiled && w && h ? 4.f * (float)h / (3.f * (float)w) : 0.f);
    extern void aurora_set_widescreen_backdrops(int on);
    extern void aurora_set_widescreen_apart(int on);
    if (!memcmp(ppc_host(0x80000000), "GMS", 3)) aurora_set_widescreen_apart(1);
    if (!memcmp(ppc_host(0x80000000), "GAL", 3)) aurora_set_widescreen_backdrops(-1);
}
static int name_in(const char* name, const char* const* list, unsigned n) {
    for (unsigned i = 0; i < n; i++)
        if (!_strnicmp(name, list[i], 4)) return 1;
    return 0;
}
/* Scenes with nothing modelled past the 4:3 picture would show black at the sides: in widescreen their 3D is
   cropped instead, top and bottom cut (the HUD still placed for it), or, where that cuts the play area or the scene
   is all 2D, the whole picture stays 4:3 with bars. MP5 minigames seen so in a sweep of every zone. */
extern void aurora_set_widescreen_stretch_3d(int on);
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
    if (out != mp7_far) aurora_set_widescreen_stretch_3d(mp7_far = out);
}
void vi_rel_linked(const char* name) {
    extern void hudson_warp_linked(const char* name);
    hudson_warp_linked(name);
    static const char* const crop[] = {"m503", "m504", "m506", "m510", "m515", "m523", "m534"};
    /* cropping would cut where they play (penguins' ice, m516's floor, m521's clocks, m565's star, m573's field), and
       widened they show black past their sides (m552 is 2D); m532's stage and m539's slots are widened instead. Their
       bars painted with mirrored strips of their own edges was tried: the doubled toys, trees and panels showed */
    static const char* const bars[] = {"m505", "m516", "m521", "m552", "m565", "m573"};
    /* MP4: m434's pond has nothing modelled at the sides and builds its water from quarter-screen views copied to
       textures, its players black in it once widened; m412's snowfield ends at a top corner past the 4:3 picture, in
       play too (cropped, the pond would be cut); m415's carpet too (cropped, its painted paper vanishes) */
    static const char* const bars4[] = {"m412", "m415", "m434"};
    /* MP7: the opening's field and the file select's sea end just past the 4:3 picture */
    static const char* const crop7[] = {"boot", "file"};
    int mp6 = !memcmp(ppc_host(0x80000000), "GP6", 3), mp7 = !memcmp(ppc_host(0x80000000), "GP7", 3);
    int mp5 = !memcmp(ppc_host(0x80000000), "GP5", 3), mp4 = !memcmp(ppc_host(0x80000000), "GMP", 3);
    mp7_board = !memcmp(ppc_host(0x80000000), "GP7P", 4) && (name[0] | 32) == 'w' && name[1] >= '0' && name[1] <= '9';
    mp7_far = 0;
    aurora_set_widescreen_stretch_3d((mp5 && name_in(name, crop, sizeof crop / sizeof *crop)) ||
                                     (mp7 && name_in(name, crop7, sizeof crop7 / sizeof *crop7)) ||
                                     (mp6 && name_in(name, crop7, sizeof crop7 / sizeof *crop7))); /* MP6: a badge waiting at the side, a hole in a corner */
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
             /* the rules page: its film, drawn in the corner then covered by a 4:3 page, showed beside it */
             ((mp6 || mp7) && !_strnicmp(name, "inst", 4));
    rel_tiled = tiles != NULL;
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

void vi_set_aspect(int mode) { /* also from the in-game menu */
    aspect_mode = mode;
    widescreen_update();
}

static void apply_enhancements(void) {
    const char* aspect = getenv("DOLN_ASPECT");
    /* "wide" (HUD in the middle) was folded into it; "stretch" and anything else: 4:3 */
    vi_set_aspect(aspect && (!strcmp(aspect, "wide-hud") || !strcmp(aspect, "wide")));
    extern void aurora_set_side_fill(int on); /* DOLN_SIDES=fill: a 4:3 scene's sides drawn from its edges, else black */
    aurora_set_side_fill(getenv("DOLN_SIDES") && !strcmp(getenv("DOLN_SIDES"), "fill"));
}

/* DOLN_SHADERS=1 (tools/dolnative.py --shaders): compiles the shaders the game is known to use (the list merged
   into Aurora's pipeline cache) without a window, then stops; the menu's event stops it cleanly before the end. */
#include <aurora/gfx.h>
#include <SDL3/SDL_video.h>

static uint32_t pending_pipelines(void) {
    return (uint32_t)InterlockedCompareExchange((volatile LONG*)&aurora_get_stats()->queuedPipelines, 0, 0);
}

/* Opt in to finishing known pipelines before the game starts its clocks.
   OpenGL/WebGPU build pipelines from the frame loop and cannot wait here. */
static void wait_for_pipelines(AuroraInfo info) {
    if (info.backend != BACKEND_D3D12 && info.backend != BACKEND_D3D11 && info.backend != BACKEND_VULKAN) return;
    uint32_t total = pending_pipelines();
    if (!total) return;
    char title[512], progress[640];
    snprintf(title, sizeof title, "%s", SDL_GetWindowTitle(info.window));
    ULONGLONG started = GetTickCount64(), last_progress = started;
    uint32_t previous = total, left;
    while ((left = pending_pipelines()) != 0) {
        ULONGLONG now = GetTickCount64();
        if (left != previous) last_progress = now;
        if (now - last_progress >= 15000 || now - started >= 180000) break;
        if (left > total) total = left;
        snprintf(progress, sizeof progress, "%s - Shaders %u/%u", title, total - left, total);
        SDL_SetWindowTitle(info.window, progress);
        previous = left;
        window_events();
        Sleep(50);
    }
    SDL_SetWindowTitle(info.window, title);
    fprintf(stderr, "shaders: startup_ms=%llu total=%u remaining=%u\n",
            (unsigned long long)(GetTickCount64() - started), total, left);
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
    config.msaa = (uint32_t)env_int("DOLN_MSAA", 1);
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
    /* the game is paced by the retrace clock above; DOLN_VSYNC=1 also waits for the screen (no tearing) */
    config.vsync = env_int("DOLN_VSYNC", 0) != 0;
    /* RE:CV's title menu: its text and the backdrop drawn after it get the same depth under D3D12 (DXC and FXC alike,
       right under Vulkan), so the text is hidden there */
    if (!memcmp(ppc_host(0x80000000), "GCD", 3)) config.desiredBackend = BACKEND_VULKAN;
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
    if (getenv("DOLN_SHADERS")) compile_shaders();
    apply_enhancements();
    overlay_start(info.window);
    if (env_int("DOLN_WAIT_SHADERS", 0) == 1) wait_for_pipelines(info);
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
static uint64_t xfb_hash(int* plain) {
    const uint8_t* p = ppc_host(0x80000000u | (next_fb & 0x3FFFFFFF));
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
static void xfb_by_cpu(int copied) {
    extern void overlay_xfb(const uint8_t* rgba, uint32_t w, uint32_t h);
    static uint32_t quiet;
    static uint64_t shown;
    static int on, ever;
    /* what each picture in memory held while the GPU's copies were shown: a change since is the CPU's drawing */
    static uint32_t seen_fb[4];
    static uint64_t seen_sum[4];
    int f = 0;
    while (f < 3 && seen_fb[f] && seen_fb[f] != next_fb) f++;
    if (!xfb_w || !xfb_h || (uint64_t)xfb_w * xfb_h * 2 + (next_fb & 0x3FFFFFFF) > 0x01800000) return;
    if (copied) {
        if (!ever || seen_fb[f] != next_fb) seen_fb[f] = next_fb, seen_sum[f] = xfb_hash(NULL);
        ever = 1;
        quiet = 0;
        if (poked) { /* pixels poked into the EFB went out with this copy */
            overlay_xfb(poked_rgba, 640, efb_h), on = 1, poked = 0;
            return;
        }
        if (on) overlay_xfb(NULL, 0, 0), on = 0;
        return;
    }
    if (++quiet < 10) return;
    int plain;
    uint64_t sum = xfb_hash(&plain);
    if (quiet == 10 && ever) shown = seen_fb[f] == next_fb ? seen_sum[f] : sum; /* what was there before */
    if (plain && !on) shown = sum;
    const uint8_t* p = ppc_host(0x80000000u | (next_fb & 0x3FFFFFFF));
    uint32_t n = xfb_w * xfb_h * 2;
    if (sum == shown) {
        /* a still picture (RE:CV's language menu): shown again now and then, so the window keeps answering */
        if (quiet % 10 == 0) {
            if (on || !ever) gx_frame_copied = 1;
            else show_again();
        }
        return;
    }
    // overlay_xfb copies the pixels before returning. Reuse the conversion buffer across frames.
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
    overlay_xfb(rgba, xfb_w, xfb_h);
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
    xfb_by_cpu(gx_frame_copied || hsd_presented);
    hsd_presented = 0;
    if (gx_frame_copied && !vi_high_fps_active) present();
    mp7_board_camera();
    uint32_t r3 = c->r[3];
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
    extern void melee_warp_tick(uint32_t retrace);
    melee_warp_tick(retrace_count);
    if (post_cb) { c->r[3] = retrace_count; ppc_call_indirect(c, post_cb); }
    in_retrace--;
    c->r[3] = r3;
}

/* With every thread waiting: run the retraces that are due, as the interrupt would, and say when the next
   one is (0 before the game started the video). */
LONGLONG vi_idle(PPCContext* c) {
    clock_init();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart - field_time(retrace_count + 1) > freq.QuadPart / 10)
        start.QuadPart = now.QuadPart - (field_time(retrace_count + 1) - start.QuadPart);
    while (now.QuadPart >= field_time(retrace_count + 1)) retrace(c);
    return field_time(retrace_count + 1);
}

int vi_in_retrace(void) { return in_retrace; }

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
    extern void thread_sleep_until(LONGLONG deadline);
    clock_init();
    uint32_t target = retrace_count + 1;
    LONGLONG t0 = qpc();
    thread_sleep_until(field_time(target)); /* lets go of the guest lock while idle */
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

/* High-refresh-rate presentation clock (e.g. DOLN_SMS_FPS=144): presents rendered frames at `target_fps`
   while keeping the console's VI retrace counter, callbacks, alarms and audio on the authentic 50/59.94 Hz
   real-time clock so game timers, movies and sound never speed up. */
void vi_wait_target_fps(PPCContext* c, double target_fps) {
    extern void thread_sleep_until(LONGLONG deadline);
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
        thread_sleep_until(deadline - spin_margin);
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
