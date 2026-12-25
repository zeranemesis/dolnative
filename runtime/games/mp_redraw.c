/* Images added between two steps (redraw.c) for Metroid Prime (GM8P01), whose logic already runs at each retrace.

   A turn of its loop: the ticks, BeginScene, the windows draw, textures are streamed in the time left, EndScene waits and
   copies. The mark is taken as the scene begins; when it is drawn, before anything else is streamed, the picture is copied
   and shown by us and the images are added. The drawing computes what is seen, the lights and the skins by itself from the
   camera, the actors and their poses. Only in the game's own window: the front end's are films.
   The game has no names: offsets and addresses were read in its code. A native here
   is any nameless game's that has a function at the same address: each asks mp_game first. */
#include <math.h>
#include <windows.h>
#include "../gx_bridge.h"
#include "../redraw.h"
#include "../runtime.h"

extern LONGLONG qpc(void);
extern uint32_t vi_retrace_count(void);
extern int vi_own_show, vi_shown_ahead;
extern uint32_t vi_last_copy;

enum { MAIN = 0x8046AD3C, CLOCK = 0x8046B534, WINDOW_GAME = 0x803C4E8C, WINDOW_FILM = 0x803C4EEC };
#define ANY 1e9f

static int mp_game(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GM8P01", 6);
    return s;
}
static int good(uint32_t a) { return a >= 0x80003000u && a < 0x81800000u && !(a & 3); }
static uint32_t to(uint32_t a, uint32_t off) { return good(a) ? ld32(a + off) : 0; }
static float f_at(uint32_t a) { return u2f(ld32(a)); }
static void call(PPCContext* c, const char* name) {
    uint32_t a = ppc_func_addr(name);
    if (a) ppc_call_indirect(c, a);
}
static int marked;
static uint32_t shot; /* another one: another camera, or one that jumped */
static uint32_t state, gui, camera, player;
static float now;
#define AGAIN (ppc_redrawing && mp_game())
#define LIVE (marked || AGAIN)
#define FIELD redraw_field

/* ---- Kept at the mark ---- */
typedef struct { uint32_t* at; int n, room; } List;
static List moved; /* actors: what was computed from their place is not to be trusted */
static void add(List* l, uint32_t a) {
    if (l->n == l->room) l->at = realloc(l->at, (l->room = l->room * 2 + 256) * sizeof *l->at);
    l->at[l->n++] = a;
}
/* the game's window is up, and draws; no film */
static uint32_t window(void) {
    uint32_t node = to(to(ld32(MAIN), 0x164), 0x58), game = 0;
    for (int i = 0; good(node) && i < 16; i++, node = ld32(node + 8)) {
        uint32_t w = to(to(node, 0), 0), vt = to(w, 0);
        if (vt == WINDOW_FILM) return 0;
        if (vt == WINDOW_GAME && (ld8(w + 0x2A) & 0x80)) game = w;
    }
    return game;
}
static uint32_t entity(uint32_t uid) {
    uint32_t list = to(state, 0x810), e = good(list) ? ld32(list + (uid & 0x3FF) * 8 + 4) : 0;
    return good(e) && ld16(e + 8) == uid ? e : 0;
}
static void keep_camera(void) {
    static uint8_t was[2][24];
    static uint32_t cuts, last;
    uint32_t m = to(state, 0x870), n = to(m, 8), all = to(m, 0x10);
    camera = 0;
    if (!good(m)) return;
    uint32_t uid = n && n < 64 && good(all & ~3u) ? ld16(all + 2 * (n - 1)) : ld16(m);
    if (!(camera = entity(uid))) return;
    uint32_t who = uid ^ camera ^ n << 16 ^ to(player, 0x308) << 24;
    uint8_t seen[24]; /* its place, then a point ahead */
    for (int i = 0; i < 3; i++) {
        float p = f_at(camera + 0x40 + 16 * i), ahead = 3 * f_at(camera + 0x38 + 16 * i);
        uint32_t v = __builtin_bswap32(f2u(p));
        memcpy(seen + 4 * i, &v, 4);
        v = __builtin_bswap32(f2u(ahead)), memcpy(seen + 12 + 4 * i, &v, 4);
    }
    if (who != last || !redraw_goes(was[0], was[1], seen, 6, 1.5f, 0)) cuts++;
    memcpy(was[0], was[1], 24), memcpy(was[1], seen, 24), last = who;
    shot = (cuts * 2654435761u) ^ who;
    redraw_keep(camera + 0x34, shot, REDRAW_MTX, 1, ANY);
    redraw_keep(camera + 0x16C, shot, REDRAW_F32, 1, ANY);
    redraw_keep(m + 0x30, shot, REDRAW_F32, 3, 1);
}
static int is_actor(uint32_t e) { /* an entity's table ends before the drawing functions */
    uint32_t vt = ld32(e);
    if (!good(vt)) return 0;
    uint32_t a = ld32(vt + 0x20), b = ld32(vt + 0x28);
    return a >= 0x80003000u && a < 0x803A0000u && b >= 0x80003000u && b < 0x803A0000u;
}
static void keep_actors(void) {
    uint32_t list = to(state, 0x810);
    moved.n = 0;
    if (!good(list)) return;
    int id = (int16_t)ld16(list + 0x2008);
    for (int n = 0; id >= 0 && id < 1024 && n < 1024; n++, id = (int16_t)ld16(list + (uint32_t)id * 8 + 8)) {
        uint32_t e = ld32(list + (uint32_t)id * 8 + 4);
        if (!good(e) || (ld8(e + 0x30) & 0x20) || !is_actor(e)) continue;
        uint32_t tag = ld16(e + 8) ^ ld32(e + 0x64) << 1 ^ (ld8(e + 0x30) & 0x80);
        if (e == camera) continue;
        redraw_keep(e + 0x34, tag, REDRAW_MTX, 1, 3);
        if (good(ld32(e + 0x64))) redraw_keep(e + 0xBB, tag, REDRAW_U8, 1, 64);
        add(&moved, e);
        uint32_t vt = ld32(e), at, k; /* swarms: each of them */
        if (vt == 0x803CF2E8 && good(at = ld32(e + 0x124)))
            for (k = 0; k < ld32(e + 0x11C) && k < 512; k++, at += 0x84) if (ld8(at + 0x80) & 0x80) redraw_keep(at, tag, REDRAW_MTX, 1, 2);
        if (vt == 0x803C92D4 && good(at = ld32(e + 0x104)))
            for (k = 0; k < ld32(e + 0xFC) && k < 512; k++, at += 0x24) if (ld8(at + 0x20)) redraw_keep(at, tag, REDRAW_F32, 6, 2);
    }
}
static void keep_player(void) {
    if (!good(player)) return;
    uint32_t gun = ld32(player + 0x4A0), ball = ld32(player + 0x778), grapple = to(gun, 0x740);
    if (good(gun)) {
        uint32_t tag = shot ^ ld32(gun + 0x72C);
        redraw_keep(gun + 0x4A8, tag, REDRAW_MTX, 1, 2), redraw_keep(gun + 0x508, tag, REDRAW_MTX, 1, 2);
        if (good(grapple)) redraw_keep(grapple + 0x220, tag, REDRAW_MTX, 1, 2);
    }
    redraw_keep(player + 0x510, shot, REDRAW_F32, 3, 1);
    redraw_keep(player + 0x584, shot, REDRAW_F32, 1, 0.1f);
    if (good(ball)) {
        static const uint16_t glow[] = {0x1C20, 0x1C30, 0x1C34, 0x1C38, 0x1DF4, 0x1E44};
        for (int i = 0; i < 6; i++) redraw_keep(ball + glow[i], shot, REDRAW_F32, 1, 0.3f);
        uint32_t n = ld32(ball + 0x1C90), q = ld32(ball + 0x1C3C); /* its trail, the newest first */
        if (n && n < 8) redraw_keep(ball + 0x1C94, shot ^ n, REDRAW_F32, (int)(3 * n), 3);
        for (uint32_t i = 0; i < q && q < 8; i++) redraw_keep(ball + 0x1C40 + 16 * i, shot ^ q, REDRAW_F32, 4, 0.7f);
    }
}
static void keep_state(void) { /* clocks, filters, the visor's screen */
    redraw_keep(state + 0xF14, state, REDRAW_F32, 1, 0.1f);
    if (good(ld32(state + 0x87C))) redraw_keep(ld32(state + 0x87C) + 0x11C, state, REDRAW_F32, 1, 0.1f);
    redraw_keep(state + 0xF0C, state, REDRAW_F32, 1, 0.2f);
    redraw_keep(state + 0xF24, state, REDRAW_F32, 4, 0.2f);
    for (uint32_t i = 0, a = state + 0xB88, b = state + 0xD18; i < 9; i++, a += 0x2C, b += 0x34) {
        redraw_keep(a + 0x18, ld32(a), REDRAW_U8, 4, 64);
        redraw_keep(b + 0x1C, ld32(b + 0x10), REDRAW_F32, 1, 10);
    }
    uint32_t hud = to(gui, 0x34), map = to(gui, 0x38), helmet = to(gui, 0x40);
    if (good(helmet)) redraw_keep(helmet + 0x50, shot, REDRAW_F32, 4, 0.7f); /* a turn's other name is a jump */
    if (good(hud)) {
        uint32_t aim = hud + 8;
        redraw_keep(aim + 0x178, shot, REDRAW_F32, 1, 1), redraw_keep(aim + 0x17C, shot, REDRAW_F32, 3, 1);
        redraw_keep(aim + 0x188, shot, REDRAW_F32, 2, 1), redraw_keep(aim + 0x1EC, shot, REDRAW_RAD, 2, 1);
    }
    if (good(map)) {
        uint32_t tag = ld32(map + 0xB4);
        redraw_keep(map + 0xC8, tag, REDRAW_F32, 4, 0.7f), redraw_keep(map + 0xD8, tag, REDRAW_F32, 5, 40), redraw_keep(map + 0xF4, tag, REDRAW_F32, 4, 0.3f);
    }
}

/* ---- Placed as it is drawn ---- */
extern void g_fn_8002E1D4_orig(PPCContext* c), g_fn_8002E2BC_orig(PPCContext* c), g_fn_8030541C_orig(PPCContext* c), g_fn_803167E4_orig(PPCContext* c),
    g_fn_8034A75C_orig(PPCContext* c), g_fn_802AE880_orig(PPCContext* c);
/* A skeleton's pose, made as it is first drawn: noted once it is, put before and not made again */
static void posed(PPCContext* c, void (*orig)(PPCContext*)) {
    uint32_t a = c->r[3];
    if (!LIVE || !good(a)) { orig(c); return; }
    uint64_t key = redraw_key(a, 0, 0, 1);
    uint32_t bones = ld8(a + 0x224), at = ld32(a + 0x2F4);
    if (AGAIN && good(at) && bones && redraw_put(key, ppc_host(at))) st8(a + 0x220, ld8(a + 0x220) | 3);
    orig(c);
    if (AGAIN || !(ld8(a + 0x220) & 2)) return;
    bones = ld8(a + 0x224), at = ld32(a + 0x2F4);
    if (!good(at) || !bones) return;
    uint32_t order = 2166136261u; /* which bone each one is */
    for (uint32_t i = 0; i < 200; i++) order = (order ^ ld8(a + 0x224 + 8 + i)) * 16777619u;
    redraw_note(key, order ^ ld32(a + 0xD4) ^ bones, REDRAW_F32, ppc_host(at), (int)(12 * bones), 0.7f * sqrtf((float)bones));
}
PPC_NATIVE_LATE(fn_8002E1D4) { posed(c, g_fn_8002E1D4_orig); }
PPC_NATIVE_LATE(fn_8002E2BC) { posed(c, g_fn_8002E2BC_orig); }

/* particles: the game itself draws them between two of their sixtieths, at their clock: put back a little */
PPC_NATIVE_LATE(fn_8030541C) {
    uint32_t g = c->r[3];
    if (LIVE && good(g)) {
        uint32_t tag = ld32(g + 0x28);
        double d;
        uint64_t u = (uint64_t)ld32(g + 0x78) << 32 | ld32(g + 0x7C);
        memcpy(&d, &u, 8);
        uint32_t t = __builtin_bswap32(f2u((float)d));
        if (redraw_either(redraw_key(g, 40, 0, 1), tag, REDRAW_F32, &t, 1, 0.1f) && AGAIN) {
            float part = 1 - ((float)(int32_t)ld32(g + 0x74) / 60 - redraw_f((uint8_t*)&t)) * 60;
            st32(g + 0x80, f2u(part < -1.2f ? -1.2f : part > 1 ? 1 : part));
        }
        FIELD(g, 0, 2, tag, REDRAW_F32, g + 0xE8, 3, 3);
        FIELD(g, 0, 3, tag, REDRAW_MTX, g + 0x22C, 1, 3);
        FIELD(g, 0, 4, tag, REDRAW_MTX, g + 0x10C, 1, 3);
        FIELD(g, 0, 5, tag, REDRAW_MTX, g + 0x178, 1, 3);
    }
    g_fn_8030541C_orig(c);
}
PPC_NATIVE_LATE(fn_803167E4) { /* a trail: its points stay where they were born, or drift */
    uint32_t s = c->r[3];
    if (LIVE && good(s)) {
        uint32_t tag = ld32(s + 0x168), n = ld32(s + 0x160), at = ld32(s + 0x168), head = ld32(s + 0x158);
        FIELD(s, 0, 1, tag, REDRAW_F32, s + 0xA4, 3, 3);
        FIELD(s, 0, 2, tag, REDRAW_MTX, s + 0xB0, 1, 3);
        for (uint32_t i = 0; good(at) && i < n && n <= 512; i++) {
            uint32_t p = at + i * 0x80, born = ld32(p + 0x70);
            if (!ld8(p)) continue;
            int old = FIELD(p, 0, 1, born, REDRAW_F32, p + 0x0C, 3, 3);
            FIELD(p, 0, 2, born, REDRAW_F32, p + 4, 2, 3);
            FIELD(p, 0, 3, born, REDRAW_F32, p + 0x24, 3, 3);
            if (AGAIN && !old && i == head) { /* the newest: on its way from the one before */
                uint32_t q = at + (i ? i - 1 : n - 1) * 0x80;
                float gap = 0;
                for (int k = 0; k < 3; k++) gap += fabsf(f_at(p + 12 + 4 * k) - f_at(q + 12 + 4 * k));
                if (ld8(q) && gap < 3)
                    for (int k = 0; k < 3; k++) st32(p + 12 + 4 * k, f2u(f_at(q + 12 + 4 * k) + (f_at(p + 12 + 4 * k) - f_at(q + 12 + 4 * k)) * now));
            }
        }
    }
    g_fn_803167E4_orig(c);
}
PPC_NATIVE_LATE(fn_8034A75C) { /* an arc: another shape each time, only its place */
    uint32_t e = c->r[3];
    if (LIVE && good(e)) FIELD(e, 0, 1, 0, REDRAW_F32, e + 0xA4, 3, 3), FIELD(e, 0, 2, 0, REDRAW_MTX, e + 0xB0, 1, 3);
    g_fn_8034A75C_orig(c);
}
static void widget(uint32_t w) {
    if (!good(w)) return;
    uint32_t tag = ld32(w + 0x64) ^ ld8(w + 0xB6);
    FIELD(w, 0, 1, tag, REDRAW_MTX, w + 0x34, 1, 2);
    FIELD(w, 0, 2, tag, REDRAW_U8, w + 0xA8, 4, 96);
}
PPC_NATIVE_LATE(fn_802AE880) { /* a frame: the counters, the visor, the screens */
    uint32_t f = c->r[3];
    if (LIVE && good(f)) {
        uint32_t n = ld32(f + 0x30), at = ld32(f + 0x38);
        for (uint32_t i = 0; good(at) && i < n && n < 2048; i++) widget(ld32(at + 4 * i));
        widget(ld32(f + 0x14));
    }
    g_fn_802AE880_orig(c);
}

/* ---- The loop ---- */
static LONGLONG done;
static double rest;
static uint32_t shown;
extern void g_fn_802A9E00_orig(PPCContext* c), g_fn_800051A8_orig(PPCContext* c), g_fn_802A9D94_orig(PPCContext* c);
static void copy(PPCContext* c) { /* as SwapBuffers does; the filter carries the brightness option */
    c->r[3] = 1, c->r[4] = 3, c->r[5] = 1;
    call(c, "GXSetZMode");
    c->r[3] = 1;
    call(c, "GXSetColorUpdate");
    float k = f_at(0x8046A924), lo = f_at(0x8046A928), hi = f_at(0x8046A92C);
    uint32_t taps = ld8(0x8046A922) ? 0x804685D2 : 0x80470710, own = c->r[1] - 64;
    k = k < lo ? lo : k > hi ? hi : k;
    for (uint32_t i = 0; i < 7; i++) st8(own + i, (uint8_t)(k * ld8(taps + i)));
    c->r[3] = ld8(0x804685A0 + 0x19), c->r[4] = 0x804685A0 + 0x1A, c->r[5] = 1, c->r[6] = own;
    call(c, "GXSetCopyFilter");
    c->r[3] = vi_last_copy, c->r[4] = 1;
    call(c, "GXCopyDisp");
}
static void draw(PPCContext* c, float at) {
    now = at;
    redraw_place_kept(at);
    if (camera) st8(camera + 0x180, ld8(camera + 0x180) | 0x80);
    for (int i = 0; i < moved.n; i++) st8(moved.at[i] + 0xF0, ld8(moved.at[i] + 0xF0) | 0x1C);
    c->r[3] = ld32(0x8046AD2C);
    g_fn_802A9E00_orig(c);
    float t = f_at(CLOCK);
    if (t > 0.02f) st32(CLOCK, f2u(t - (1 - at) / 60));
    c->r[3] = to(ld32(MAIN), 0x164) + 0x58;
    call(c, "fn_800530F4");
    copy(c);
}
PPC_NATIVE_LATE(fn_802A9E00) { /* BeginScene */
    if (!mp_game() || ppc_redrawing) { g_fn_802A9E00_orig(c); return; }
    marked = 0;
    if (done) {
        double took = (double)(qpc() - done), most = 3 * rest + 1e4; /* one that loads something is no measure */
        rest += ((took < most ? took : most) - rest) * 0.1;
        done = 0;
    }
    uint32_t w = redraw_wanted() && good(vi_last_copy) ? window() : 0;
    if (w) {
        static uint32_t scene;
        ppc_run_deferred(c); /* a texture's transfer that is over is over now: its end would not come while drawing again */
        state = to(to(w, 0x14), 0), gui = to(to(w, 0x18), 0);
        if (good(state)) {
            marked = 1, shown = vi_retrace_count();
            redraw_mark();
            uint32_t here = w ^ state ^ ld32(state + 0x850) << 1;
            if (here != scene) redraw_forget(), scene = here;
            player = ld32(state + 0x84C);
            keep_camera();
            keep_actors();
            keep_player();
            keep_state();
        }
    }
    g_fn_802A9E00_orig(c);
}
static void step(PPCContext* c) { /* the picture is drawn, nothing streamed since */
    if (!mp_game() || ppc_redrawing || !marked) return;
    marked = 0;
    PPCContext saved = *c;
    vi_own_show = 1;
    copy(c);
    redraw_step(c, shown, 1, rest * 1.1, draw);
    vi_own_show = 0;
    vi_shown_ahead = 1; /* SwapBuffers' copy only clears */
    *c = saved;
    done = qpc();
}
PPC_NATIVE_LATE(fn_800051A8) { step(c); g_fn_800051A8_orig(c); } /* streams with the time left */
PPC_NATIVE_LATE(fn_802A9D94) { step(c); g_fn_802A9D94_orig(c); if (mp_game()) vi_shown_ahead = 0; } /* EndScene */
