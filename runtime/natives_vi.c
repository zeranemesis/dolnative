/* Native video interface: the retrace is a host clock at the console's field rate, and a frame that the
   game copied out (GXCopyDisp) is presented by Aurora at the retrace that follows, like the VI shows it. */
#include <windows.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include "gx_bridge.h"

void aurora_set_game_name(const char* id); /* aurora_region.cpp */


static uint32_t retrace_count, pre_cb, post_cb, next_fb, current_fb;
uint32_t vi_retrace_count(void) { return retrace_count; }
static int black = 1;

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
static void set_field_rate(uint32_t tv_format);
PPC_NATIVE(VIConfigure) {
    GXRenderModeObj m = render_mode_from_guest(c->r[3]);
    set_field_rate((uint32_t)m.viTVmode >> 2);
    VIConfigure(&m);
}
PPC_NATIVE(VIConfigurePan) { (void)c; }
PPC_NATIVE(VIFlush) { (void)c; }
PPC_NATIVE(VISetBlack) { black = (int)c->r[3]; }
PPC_NATIVE(VISetNextFrameBuffer) { next_fb = c->r[3]; }
PPC_NATIVE(VIGetNextFrameBuffer) { c->r[3] = next_fb; }
PPC_NATIVE(VIGetCurrentFrameBuffer) { c->r[3] = current_fb; }
PPC_NATIVE(VIGetRetraceCount) { c->r[3] = retrace_count; }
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
void ra_frame(void);
void ra_idle(void);

static void window_events(void) {
    for (const AuroraEvent* e = aurora_update(); e && e->type != AURORA_NONE; e++) {
        if (e->type == AURORA_EXIT) {
            aurora_shutdown();
            ExitProcess(0);
        }
        if (e->type == AURORA_SDL_EVENT) overlay_event(&e->sdl);
    }
}
static void pause(void);
static void widescreen_update(void);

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
        last_present = retrace_count;
        ra_frame();
        overlay_draw();
        aurora_end_frame();
        gx_frame_copied = 0;
        if (++frames == 1 || frames % 600 == 0) fprintf(stderr, "dolnative: frame %u presented\n", frames);
        /* DOLN_PERF: once a second, images shown, the longest gap between two, and the retrace count */
        static int perf = -1;
        static LARGE_INTEGER t_sec, t_prev;
        static unsigned n_sec;
        static double worst;
        if (perf < 0) perf = getenv("DOLN_PERF") != NULL;
        if (perf) {
            LARGE_INTEGER now, f;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&f);
            if (!t_sec.QuadPart) t_sec = t_prev = now;
            double gap = (double)(now.QuadPart - t_prev.QuadPart) * 1000.0 / f.QuadPart;
            if (gap > worst) worst = gap;
            t_prev = now;
            n_sec++;
            if (now.QuadPart - t_sec.QuadPart >= f.QuadPart) {
                extern unsigned aurora_textures_created; /* GPU textures made over that second (Aurora) */
                fprintf(stderr, "perf: %u img/s, worst gap %.1f ms, retrace %u, %u textures made\n", n_sec, worst,
                        retrace_count, aurora_textures_created);
                aurora_textures_created = 0;
                t_sec = now;
                n_sec = 0;
                worst = 0;
            }
        }
    }
    window_events();
    while (!aurora_begin_frame()) window_events();
    extern void aurora_wait_copy_readbacks(void); /* copies to RAM of the frame just ended, in the game's memory */
    aurora_wait_copy_readbacks();
    if (overlay_is_open()) pause();
    widescreen_update(); /* the window may have changed shape */
}

/* GXCopyDisp: images copied to the screen faster than the retraces come (TP loading a stage: six before one) pile up
   in Aurora's frame. Once past half of one of its buffers, the image just copied is shown at once. */
void vi_copied_disp(void) {
    extern bool aurora_frame_nearly_full(void);
    gx_frame_copied = 1;
    /* HAL's library (Melee) goes on to its next image after the copy, or waits for a retrace before it with an image
       already drawn: shown at a retrace, some were incomplete or empty (a flicker). */
    static int hsd = -1;
    if (hsd < 0) hsd = ppc_func_addr("HSD_VICopyXFBAsync") != 0;
    if (hsd) { present(); return; }
    if (!aurora_frame_nearly_full()) return;
    static unsigned said;
    if (said++ < 5) fprintf(stderr, "dolnative: image shown early, Aurora's frame nearly full (retrace %u)\n", retrace_count);
    present();
}

/* GXCopyTex: images drawn and never shown at all (TP after loading a stage's RELs: some 32 000 draws, its copies to
   textures the only pass ends) pile up the same. Past half, Aurora's frame is sent to the GPU with the last image shown
   again and the next drawing on into the EFB as the game left it (patched Aurora). */
void vi_copied_tex(void) {
    extern bool aurora_frame_nearly_full(void);
    extern void aurora_carry_efb(void);
    extern void aurora_keep_frame(bool keep);
    extern void aurora_wait_copy_readbacks(void);
    if (!aurora_frame_nearly_full()) return;
    static unsigned said;
    if (said++ < 5) fprintf(stderr, "dolnative: unshown images sent to the GPU, Aurora's frame nearly full (retrace %u)\n", retrace_count);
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
static int rel_hud_3d; /* its 2D stays with the 3D it frames, at the 4:3 scale, none carried to the edges */
extern void aurora_set_widescreen(float k, int hud);
extern void AuroraGetRenderSize(uint32_t* width, uint32_t* height);
/* the 4:3 picture's share of the widened one's width (1: shown in 4:3) */
float vi_wide_k(void) {
    uint32_t w = 0, h = 0;
    if (aspect_mode && !rel_43) AuroraGetRenderSize(&w, &h);
    return w && h && 3 * w > 4 * h ? 4.f * (float)h / (3.f * (float)w) : 1.f;
}
static void widescreen_update(void) {
    uint32_t w = 0, h = 0;
    if (aspect_mode) AuroraGetRenderSize(&w, &h);
    AuroraSetViewportPolicy(aspect_mode && !rel_43); /* the window filled, its render as wide as it */
    aurora_set_widescreen(aspect_mode && !rel_43 && w && h ? 4.f * (float)h / (3.f * (float)w) : 1.f, !rel_hud_3d);
    extern void aurora_set_widescreen_backdrops(int on);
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
    static const char* const crop[] = {"m503", "m504", "m506", "m510", "m515", "m523", "m534"};
    /* cropping would cut where they play (penguins' ice, m516's floor, m521's clocks, m532's stage, m539's counters,
       m565's star, m573's field) */
    static const char* const bars[] = {"m505", "m516", "m521", "m532", "m539", "m552", "m565", "m573", "m574"};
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
                                     (mp7 && name_in(name, crop7, sizeof crop7 / sizeof *crop7)));
    aurora_set_widescreen_rows(mp5); /* its minigames' four score panels in a row */
    extern void aurora_set_widescreen_backdrops(int on);
    aurora_set_widescreen_backdrops(mp5); /* its round backdrops and skies write depth; MP4's grounds do too */
    rel_43 = (mp5 && name_in(name, bars, sizeof bars / sizeof *bars)) ||
             (mp4 && name_in(name, bars4, sizeof bars4 / sizeof *bars4)) ||
             /* the rules page: its film, drawn in the corner then covered by a 4:3 page, showed beside it */
             ((mp6 || mp7) && !_strnicmp(name, "inst", 4));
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
    const char* scale = getenv("DOLN_SCALE");
    if (!scale || strcmp(scale, "window")) VISetFrameBufferScale((float)env_int("DOLN_SCALE", 1));
    const char* aspect = getenv("DOLN_ASPECT");
    /* "wide" (HUD in the middle) was folded into it; "stretch" and anything else: 4:3 */
    vi_set_aspect(aspect && (!strcmp(aspect, "wide-hud") || !strcmp(aspect, "wide")));
}

/* DOLN_SHADERS=1 (tools/dolnative.py --shaders): compiles the shaders the game is known to use (the list merged
   into Aurora's pipeline cache) without a window, then stops; the menu's event stops it cleanly before the end. */
#include <aurora/gfx.h>
static void compile_shaders(void) {
    HANDLE stop = OpenEventA(SYNCHRONIZE, FALSE, "Local\\dolnative-shaders-stop");
    uint32_t total = 0, left;
    while ((left = *(volatile const uint32_t*)&aurora_get_stats()->queuedPipelines) != 0) {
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
    AuroraInfo info = aurora_initialize(0, NULL, &config);
    if (getenv("DOLN_SHADERS")) compile_shaders();
    apply_enhancements();
    overlay_start(info.window);
    extern const char* host_disc_path;
    ra_start(host_disc_path);
    extern void aurora_set_guest_memory(const void* base, unsigned size); /* patched Aurora */
    aurora_set_guest_memory(ppc_mem, 0x01800000); /* CP array bases in display lists (J3D) */
    extern void static_dl_init(void);
    static_dl_init(); /* the game's own display lists, translated at recompilation */
    while (!aurora_begin_frame()) aurora_update();
}

/* What the retrace interrupt does, once per field whichever thread sees it pass. */
static void retrace(PPCContext* c) {
    retrace_count++;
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
    if (gx_frame_copied) present();
    mp7_board_camera();
    uint32_t r3 = c->r[3];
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
    c->r[3] = r3;
}

/* With every thread waiting: run the retraces that are due, as the interrupt would, and say when the next
   one is (0 before the game started the video). */
LONGLONG vi_idle(PPCContext* c) {
    if (!freq.QuadPart) return 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart - field_time(retrace_count + 1) > freq.QuadPart / 10)
        start.QuadPart = now.QuadPart - (field_time(retrace_count + 1) - start.QuadPart);
    while (now.QuadPart >= field_time(retrace_count + 1)) retrace(c);
    return field_time(retrace_count + 1);
}

/* The caller sleeps until the next field, as a thread does on the console: the game's other threads (THP
   decoding...) run in the meantime, and may wait for the same retrace. */
PPC_NATIVE(VIWaitForRetrace) {
    extern void thread_sleep_until(LONGLONG deadline);
    clock_init();
    uint32_t target = retrace_count + 1;
    thread_sleep_until(field_time(target)); /* lets go of the guest lock while idle */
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
