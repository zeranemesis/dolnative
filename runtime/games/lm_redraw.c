/* Images added between two steps (redraw.c) for Luigi's Mansion (GLMP01).

   Its loop draws what the last step computed, computes the next one, then copies the picture. The mark is taken as the
   drawing begins; once it is over the picture is copied and shown by us, the images are added, then the loop goes on and
   its own copy only clears. What a step computes is in the world; the drawing joins it to the camera itself: the camera,
   the skeletons, the instances, the lights and the particles are placed, the rest follows.
   The game has no names: offsets and addresses were read in its code. A native here
   is any nameless game's that has a function at the same address: each asks lm_game first. */
#include <math.h>
#include <windows.h>
#include "../gx_bridge.h"
#include "../redraw.h"

extern LONGLONG qpc(void);
extern int vi_own_show, vi_shown_ahead;
extern uint32_t vi_last_copy;

enum {
    VIEWS = 0x80391FE0, FADER = 0x80390AE0, VIDEO = 0x80390860, SEQUENCE = 0x804BD660, CUTSCENE = 0x804C6400,
    SEQ_ENTER = 0x80222D10, SEQ_MOVIE = 0x803041D0, SEQ_BOOT = 0x80304160,
    ACTORS = 0x803C1E60, ACTOR_N = 0x804C5E38, DOORS = 0x804C58D4, DOOR_N = 0x804C58E0, FURNITURE = 0x804C59A0,
    CLOTHS = 0x804C59A8, CLOTH_N = 0x804C59AC, MIRRORS = 0x804C5988, MIRROR_N = 0x804C5990,
    LIGHTS = 0x803916F8, LIGHT_N = 0x804C5888, TORCH_ON = 0x804C59B9, TORCH_OWN = 0x804C59D4, PLAYER = 0x804C6310,
    DRAW_CAMERA = 0x80390AF0, VACUUM = 0x804C62D8, JPA = 0x803C6ECC, GLOWS = 0x804C6540,
};
#define JUMP 200.0f
#define JUMP_2D 60.0f
#define ANY 1e9f

static int lm_game(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GLMP01", 6);
    return s;
}
static int good(uint32_t a) { return a >= 0x80003000u && a < 0x81800000u && !(a & 3); }
static float f_at(uint32_t a) { return u2f(ld32(a)); }
static void call(PPCContext* c, const char* name) {
    uint32_t a = ppc_func_addr(name);
    if (a) ppc_call_indirect(c, a);
}
static int marked;
static uint32_t shot, turn;
#define AGAIN (ppc_redrawing && lm_game())
#define LIVE (marked || AGAIN)

/* Particles come back at the same address with nothing to tell a new one but its life, which starts again */
static uint32_t born(uint32_t at, float life) {
    static struct { uint32_t at, turn, born; float life, went; } seen[8192];
    uint32_t i = (at * 2654435761u) >> 19;
    for (int n = 0; seen[i].at != at && seen[i].at && seen[i].turn + 2 > turn && n < 64; n++) i = (i + 1) & 8191;
    float went = life - seen[i].life;
    if (seen[i].at != at || seen[i].turn + 1 != turn || went * seen[i].went < 0) seen[i].born = turn, went = 0;
    seen[i].at = at, seen[i].turn = turn, seen[i].life = life, seen[i].went = went;
    return seen[i].born;
}

/* ---- Kept at the mark ---- */
static void keep_camera(void) {
    static uint8_t was[2][24];
    static uint32_t cuts, view;
    uint32_t v = ld32(VIEWS);
    if (!good(v)) { shot = 0; return; }
    uint8_t seen[24];
    float far2 = 0;
    memcpy(seen, ppc_host(v + 0x98), 12), memcpy(seen + 12, ppc_host(v + 0x8C), 12); /* its eye, then what it looks at */
    for (int i = 0; i < 3; i++) far2 += powf(redraw_f(seen + 4 * i) - redraw_f(seen + 12 + 4 * i), 2);
    if (v != view || !redraw_goes(was[0], was[1], seen, 6, 0.3f * sqrtf(far2) + 40, 0)) cuts++;
    memcpy(was[0], was[1], 24), memcpy(was[1], seen, 24), view = v;
    shot = (cuts * 2654435761u) ^ v;
    for (uint32_t i = 0; i < 3; i++) /* the picture's, a second one, the light's */
        if (good(v = ld32(VIEWS + 4 * i))) redraw_keep(v + 0x80, shot, REDRAW_F32, 9, ANY), redraw_keep(v + 0xAC, shot, REDRAW_F32, 1, ANY);
    redraw_keep(0x803BA088, shot, REDRAW_F32, 3, ANY); /* the light's when the torch is off */
    redraw_keep(0x804C59B0, shot, REDRAW_ANGLE, 2, 0x4000);
}
static void keep_nodes(uint32_t at, uint32_t data, uint32_t tag) { /* alone, then mixed from others */
    uint32_t alone = ld16(data + 8), mixed = ld16(data + 12);
    if (!good(at) || alone + mixed > 512) return;
    if (alone) redraw_keep(at, tag, REDRAW_MTX, (int)alone, JUMP);
    if (mixed) redraw_keep(at + 48 * alone, tag, REDRAW_BLEND, (int)mixed, JUMP);
}
static void keep_actors(void) {
    uint32_t n = ld32(ACTOR_N);
    for (uint32_t i = 0; i < n && i < 1024; i++) {
        uint32_t o = ld32(ACTORS + 4 * i), m = good(o) ? ld32(o + 4) : 0, data = good(m) ? ld32(m + 4) : 0;
        if (!good(data) || (ld32(o + 0x40) & 0x6000)) continue;
        uint32_t tag = o ^ data ^ ld32(o + 0x3C);
        redraw_keep(o + 8, tag, REDRAW_MTX, 1, JUMP);
        keep_nodes(ld32(m + 0x14), data, tag);
    }
    for (int i = 0; i < 2; i++) { /* two drawn to a texture, already seen by their camera */
        uint32_t o = ld32(0x804C5DB0 + 4 * i), m = good(o) ? ld32(o + 0x24) : 0, data = good(m) ? ld32(m + 4) : 0;
        if (!good(data)) continue;
        keep_nodes(ld32(m + 0x18), data, o ^ data);
        uint32_t nodes = ld16(data + 8) + ld16(data + 12);
        if (good(ld32(m + 0x1C)) && nodes <= 512) redraw_keep(ld32(m + 0x1C), o ^ data, REDRAW_F32, (int)(12 * nodes), ANY);
    }
}
static void keep_instance(uint32_t inst, uint32_t tag) {
    if (!good(inst)) return;
    uint32_t at = ld32(inst + 0x128), n = ld32(inst + 0x30C);
    if (good(at) && n && n <= 256) redraw_keep(at, tag ^ n, REDRAW_MTX, (int)n, JUMP);
}
static void keep_house(void) {
    uint32_t o = ld32(DOORS);
    for (uint32_t i = 0; good(o) && i < ld16(DOOR_N) && i < 256; i++, o += 104)
        if (ld8(o + 1)) keep_instance(ld32(o + 0x64), o ^ ld8(o + 1));
    o = ld32(FURNITURE);
    for (int i = 0; good(o) && i < 80; i++, o += 284)
        if ((ld32(o + 0x3C) & 3) == 3) keep_instance(ld32(o + 0x70), o ^ ld32(o + 0x34) ^ ((turn - ld32(o + 0x6C)) << 8));
    o = ld32(CLOTHS);
    for (uint32_t i = 0; good(o) && i < ld16(CLOTH_N) && i < 256; i++, o += 904) {
        uint32_t points = ld16(o + 0x11C), at = ld32(o + 0x128);
        if (!(ld32(o + 0x3C) & 1) || !good(at) || points > 4096) continue;
        redraw_keep(o, at, REDRAW_MTX, 1, JUMP);
        redraw_keep(at, points, REDRAW_F32, (int)(3 * points), JUMP * sqrtf((float)points));
    }
    o = ld32(MIRRORS);
    for (uint32_t i = 0; good(o) && i < ld8(MIRROR_N); i++, o += 592) {
        if (!(ld32(o + 0x3C) & 1)) continue;
        redraw_keep(o, o, REDRAW_MTX, 1, JUMP);
        redraw_keep(o + 0x19C, shot, REDRAW_F32, 9, ANY);
        redraw_keep(o + 0x1C8, shot, REDRAW_F32, 1, ANY);
    }
}
static uint32_t player(PPCContext* c) { /* a pointer, or a number to look up */
    uint32_t id = ld32(PLAYER);
    if (id >= 256) return id;
    PPCContext saved = *c;
    c->r[3] = id;
    call(c, "fn_800ECB7C");
    id = c->r[3];
    *c = saved;
    return id;
}
static void keep_lights(PPCContext* c) {
    if (ld32(TORCH_OWN) == 1) redraw_keep(DRAW_CAMERA + 0x24, 1, REDRAW_F32, 6, JUMP * 2);
    else if (ld8(TORCH_ON) == 1) {
        uint32_t p = player(c);
        if (good(p)) redraw_keep(p + 0xFE4, p, REDRAW_F32, 3, JUMP), redraw_keep(p + 0xFF0, p, REDRAW_F32, 3, JUMP);
    }
    for (uint32_t i = 0, l = LIGHTS; i < ld32(LIGHT_N) && i < 6; i++, l += 36) {
        redraw_keep(l, i ^ ld16(l + 0x1C) << 8, REDRAW_F32, 3, JUMP);
        if (ld8(l + 0x1D)) redraw_keep(l + 12, i ^ ld16(l + 0x1C) << 8, REDRAW_F32, 3, 1);
    }
}
static void keep_vacuum(void) {
    uint32_t m = ld32(VACUUM), s = good(m) ? ld32(m + 0x18) : 0;
    if (!good(m)) return;
    for (uint32_t p = good(s) ? ld32(s) : 0, n = 0; good(p) && p <= ld32(s + 4) && n < 2048; p += 28, n++) /* sparks */
        if (f_at(p + 0x18) > 0) redraw_keep(p, born(p, f_at(p + 0x18)), REDRAW_F32, 7, JUMP);
    if (good(s = ld32(m + 0x1C)))
        for (uint32_t p = ld32(s), n = 0; good(p) && n < ld32(s + 4) && n < 1024; p += 128, n++) /* trails */
            if (f_at(p + 0x7C) > 0) {
                uint32_t tag = born(p, f_at(p + 0x7C));
                redraw_keep(p, tag, REDRAW_F32, 3, JUMP), redraw_keep(p + 0x18, tag, REDRAW_F32, 24, JUMP * 3);
            }
    if (good(s = ld32(m + 0x20)))
        for (uint32_t p = ld32(s), n = 0; good(p) && n < ld32(s + 4) && n < 1024; p += 32, n++) /* marks */
            if (f_at(p + 0x18) > 0) redraw_keep(p, born(p, f_at(p + 0x18)), REDRAW_F32, 3, JUMP);
}
static void keep_system(uint32_t sys) { /* two more particle systems, alike */
    uint32_t s = ld32(sys + 0x3D8);
    if (!good(s)) return;
    int n = 0;
    for (uint32_t e = ld32(s + 0x140); good(e) && e != s && n < 4096; e = ld32(e + 0x140), n++) {
        uint32_t h = ld32(e + 0x94);
        if (!ld8(e + 0x3D) || !good(h)) continue;
        for (uint32_t p = ld32(h + 0x4C); good(p) && p != h && n < 4096; p = ld32(p + 0x4C), n++) {
            uint32_t tag = born(p, (float)(int16_t)ld16(p + 0x24));
            redraw_keep(p, tag, REDRAW_F32, 3, JUMP);
            redraw_keep(p + 0x2C, tag, REDRAW_DEG, 1, 90);
            redraw_keep(p + 0x38, tag, REDRAW_F32, 1, JUMP);
        }
    }
}
static void keep_particles(void) {
    uint32_t s = ld32(JPA + 0xAB4);
    int n = 0;
    if (good(s) && good(s = ld32(s + 0x2A0)))
        for (uint32_t e = ld32(s + 0x20C); good(e) && e != s && n < 8192; e = ld32(e + 0x20C), n++) {
            uint32_t h = ld32(e + 0x6C);
            if (!(ld16(e + 0xBE) & 8) || !good(h)) continue;
            for (uint32_t p = ld32(h + 0x5C); good(p) && p != h && n < 8192; p = ld32(p + 0x5C), n++) {
                uint32_t tag = p ^ (turn - ld16(p + 0x32)) << 8;
                redraw_keep(p, tag, REDRAW_F32, 3, JUMP);
                redraw_keep(p + 0x0C, tag, REDRAW_F32, 3, JUMP);
                redraw_keep(p + 0x24, tag, REDRAW_F32, 3, JUMP);
                redraw_keep(p + 0x38, tag, REDRAW_F32, 1, JUMP);
                redraw_keep(p + 0x40, tag, REDRAW_F32, 1, 1);
                redraw_keep(p + 0x44, tag, REDRAW_ANGLE, 1, 0x4000);
            }
        }
    keep_system(0x803C5918), keep_system(0x803C54C0);
    s = ld32(GLOWS);
    uint32_t last = 0;
    for (int i = 0; good(s) && i < 45; i++, s += 24) {
        uint32_t at = ld32(s);
        if (!at || !ld8(s + 0x14)) continue;
        redraw_keep(s + 8, at, REDRAW_F32, 2, JUMP);
        if (good(at) && at != last) redraw_keep(at, s, REDRAW_F32, 3, JUMP);
        last = at;
    }
}

/* ---- Placed as it is drawn ---- */
extern void g_fn_801CAFBC_orig(PPCContext* c), g_fn_801B4738_orig(PPCContext* c), g_fn_8003C4C4_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_801CAFBC) { /* J3DModel::viewCalc: every joint and mixed matrix is ready, in the world */
    uint32_t m = c->r[3], data = LIVE && good(m) ? ld32(m + 0xC) : 0;
    if (good(data)) {
        uint32_t n = redraw_nth(m, 32), joints = ld16(data + 0x14), mixed = ld16(data + 0x78);
        if (good(ld32(m + 0x54)) && joints && joints <= 512) redraw_field(m, n, 1, data ^ shot, REDRAW_MTX, ld32(m + 0x54), (int)joints, JUMP);
        if (good(ld32(m + 0x58)) && mixed && mixed <= 1024) redraw_field(m, n, 2, data ^ shot, REDRAW_BLEND, ld32(m + 0x58), (int)mixed, JUMP);
    }
    g_fn_801CAFBC_orig(c);
}
static void be(uint8_t* p, float v) { uint32_t u = __builtin_bswap32(f2u(v)); memcpy(p, &u, 4); }
PPC_NATIVE_LATE(fn_801B4738) { /* J2DPane::makeMatrix(x, y): whole pixels, put back where it is between two */
    uint32_t p = c->r[3];
    if (!LIVE || !good(p)) { g_fn_801B4738_orig(c); return; }
    uint32_t n = redraw_nth(p, 30);
    float x = (float)(int32_t)c->r[4], y = (float)(int32_t)c->r[5];
    uint8_t at[8];
    be(at, x), be(at + 4, y);
    int moved = redraw_either(redraw_key(p, 30, n, 1), 0, REDRAW_F32, at, 2, JUMP_2D);
    redraw_field(p, n, 1, 0, REDRAW_DEG, p + 0xC0, 1, 60);
    redraw_field(p, n, 2, 0, REDRAW_U8, p + 0xCC, 1, 64);
    g_fn_801B4738_orig(c);
    if (AGAIN && moved) {
        st32(p + 0x54 + 12, f2u(f_at(p + 0x54 + 12) + redraw_f(at) - x));
        st32(p + 0x54 + 28, f2u(f_at(p + 0x54 + 28) + redraw_f(at + 4) - y));
    }
}
PPC_NATIVE_LATE(fn_8003C4C4) { /* a picture of the counters: x, y, w, h. shortcut: to the nearest pixel, its corners are whole numbers */
    uint32_t p = c->r[3];
    if (LIVE && good(p)) {
        uint8_t at[16];
        for (int i = 0; i < 4; i++) be(at + 4 * i, (float)(int32_t)c->r[4 + i]);
        if (redraw_either(redraw_key(p, c->lr, redraw_nth(p, c->lr), 1), ld32(p + 0xEC), REDRAW_F32, at, 4, JUMP_2D) && AGAIN)
            for (int i = 0; i < 4; i++) c->r[4 + i] = (uint32_t)(int32_t)lrintf(redraw_f(at + 4 * i));
    }
    g_fn_8003C4C4_orig(c);
}

/* the sounds a draw starts or stops */
#define QUIET(name) { if (AGAIN) c->r[3] = 0; else g_##name##_orig(c); }
extern void g_fn_8018D6CC_orig(PPCContext* c), g_fn_8018D464_orig(PPCContext* c), g_fn_8018DB3C_orig(PPCContext* c), g_fn_8018D624_orig(PPCContext* c),
    g_fn_8018C954_orig(PPCContext* c), g_fn_8018E2EC_orig(PPCContext* c), g_fn_8018ED44_orig(PPCContext* c), g_fn_801903C8_orig(PPCContext* c),
    g_fn_80190848_orig(PPCContext* c), g_fn_80190A10_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8018D6CC) QUIET(fn_8018D6CC)
PPC_NATIVE_LATE(fn_8018D464) QUIET(fn_8018D464)
PPC_NATIVE_LATE(fn_8018DB3C) QUIET(fn_8018DB3C)
PPC_NATIVE_LATE(fn_8018D624) QUIET(fn_8018D624)
PPC_NATIVE_LATE(fn_8018C954) QUIET(fn_8018C954)
PPC_NATIVE_LATE(fn_8018E2EC) QUIET(fn_8018E2EC)
PPC_NATIVE_LATE(fn_8018ED44) QUIET(fn_8018ED44)
PPC_NATIVE_LATE(fn_801903C8) QUIET(fn_801903C8)
PPC_NATIVE_LATE(fn_80190848) QUIET(fn_80190848)
PPC_NATIVE_LATE(fn_80190A10) QUIET(fn_80190A10)

/* ---- The loop ---- */
static LONGLONG began, done; /* when the last picture was copied; when ours were over */
static double rest;
extern void g_fn_8000BA48_orig(PPCContext* c), g_fn_80006D34_orig(PPCContext* c), g_fn_80007940_orig(PPCContext* c);
static void copy(PPCContext* c) { /* as the end of its loop does */
    call(c, "fn_80007634");
    c->r[3] = vi_last_copy, c->r[4] = 1;
    call(c, "GXCopyDisp");
}
static void draw(PPCContext* c, float at) {
    redraw_place_kept(at);
    call(c, "fn_80007808"); /* the caches */
    g_fn_8000BA48_orig(c);
    c->r[3] = FADER;
    call(c, "fn_80008768");
    copy(c);
}
/* its films have their own rate; its cutscenes go on, and read the disc, as they are drawn; a fade's first picture is captured */
static int alone(void) {
    uint32_t s = ld32(SEQUENCE), scene = ld32(CUTSCENE);
    return s == SEQ_ENTER || s == SEQ_MOVIE || s == SEQ_BOOT || (scene >= 2 && scene <= 4) || ld32(FADER) == 4;
}
PPC_NATIVE_LATE(fn_8000BA48) { /* draws the last step */
    if (!lm_game() || ppc_redrawing) { g_fn_8000BA48_orig(c); return; }
    marked = 0;
    if (redraw_wanted() && began && !alone() && good(vi_last_copy)) {
        static uint32_t scene;
        uint32_t here = ld32(SEQUENCE) ^ ld32(0x804C5788);
        marked = 1, turn++;
        redraw_mark();
        if (here != scene) redraw_forget(), scene = here;
        keep_camera();
        if (ld32(SEQUENCE) == 0x80222CA0) keep_actors(), keep_house(), keep_lights(c), keep_vacuum(), keep_particles();
    }
    g_fn_8000BA48_orig(c);
}
PPC_NATIVE_LATE(fn_80006D34) { /* the picture is drawn, the next step not computed yet */
    g_fn_80006D34_orig(c);
    if (!lm_game() || ppc_redrawing || !marked) return;
    uint32_t fields = ld32(VIDEO + 4);
    if (!alone() && fields >= 1 && fields <= 6) {
        LARGE_INTEGER hz;
        QueryPerformanceFrequency(&hz);
        PPCContext saved = *c;
        vi_own_show = 1;
        copy(c);
        redraw_step_at(c, began, began + hz.QuadPart * fields / 60, rest * 1.1, draw);
        vi_own_show = 0;
        vi_shown_ahead = 1; /* the loop's copy only clears */
        *c = saved;
        done = qpc();
    }
    marked = 0;
}
PPC_NATIVE_LATE(fn_80007940) { /* waits for the step's end, copies */
    if (!lm_game()) { g_fn_80007940_orig(c); return; }
    if (done) {
        double took = (double)(qpc() - done), most = 3 * rest + 1e4; /* one that loads something is no measure */
        rest += ((took < most ? took : most) - rest) * 0.1;
        done = 0;
    }
    g_fn_80007940_orig(c);
    vi_shown_ahead = 0;
    began = qpc();
}
