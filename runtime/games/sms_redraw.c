/* Images added between two steps (redraw.c) for Super Mario Sunshine (GMSP01).

   A turn of its loop (TApplication::gameLoop): the director draws the state the last turn left, moves the world, then
   makes the next picture ready (its "pre-entry" list: the models' matrices seen from the camera, the draw buffers, the
   shadows asked for); the fader is drawn over the picture, and TDisplay::endRendering waits and copies it. The picture of
   a state is thus whole one turn later than the state: here its pre-entry list waits until endRendering has the picture
   before it, and its added ones, out of the way (with one mark of the memory, redraw.c); then the mark, and the list.

   An image added: what moves is placed in the world, the pre-entry list runs again (it makes everything the camera sees
   from the world), then the lists that draw, and the fader. Offsets and addresses were read in the game's code. */
#include <math.h>
#include <windows.h>
#include "../gx_bridge.h"
#include "../redraw.h"

extern LONGLONG qpc(void);
extern uint32_t vi_retrace_count(void);
extern int vi_own_show, vi_shown_ahead;

enum { /* GMSP01 */
    APP = 0x803E10C0, DIRECTOR = 0x80405840, CAMERA = 0x80404808, MARIO = 0x804057B0, MARIO_POS = 0x804057D4, SILHOUETTE = 0x80405758,
    WATER = 0x80405800, SPLASHES = 0x804057C8, FLAGS = 0x80405608, WIRES = 0x80405580, GRASS = 0x80405644, SUN = 0x80404828,
    MIRRORS = 0x80405570, PARTICLES = 0x80405818, PARTICLES_2D = 0x804058BC, WIPE = 0x803EBB60, WIPE_NOW = 0x804054A0, MAP_CLOSES = 0x80405498,
    MODEL_VT = 0x803D8B14, SDL_MODEL_VT = 0x803D3688, PICTURE_VT = 0x803D7F80, PRE_ENTRY = 0x80291ABC,
};
#define JUMP 300.0f /* how far a thing may go in a step whatever its speed was */
#define JUMP_2D 90.0f

static int steps; /* 0 while the images are only the game's own */
static uint32_t waiting; /* the pre-entry list endRendering is to run */
static int drawn;        /* this turn's director drew the state marked */
static uint32_t shown;
static double rest; /* what the pre-entry list takes, in ticks */

static int game(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GMSP01", 6);
    return s;
}
static int good(uint32_t a) { return a >= 0x80003000u && a < 0x81800000u && !(a & 3); }
static uint32_t at0(uint32_t a) { return good(a) ? ld32(a) : 0; }
static float f_at(uint32_t a) { return u2f(ld32(a)); }

/* ---- What was moved or drawn since the last mark ---- */
typedef struct { uint32_t* at; int n, room; } List;
static List models, frames, actors, sharers, waves;
static uint32_t the_sky;
static void add(List* l, uint32_t a) {
    if (l->n == l->room) l->at = realloc(l->at, (l->room = l->room * 2 + 64) * sizeof *l->at);
    l->at[l->n++] = a;
}
#define NOTES (redraw_wanted() && !ppc_redrawing && game())

extern void g_calc__8J3DModelFv_orig(PPCContext* c), g_viewCalc__8J3DModelFv_orig(PPCContext* c), g_viewCalcSimple__8SDLModelFv_orig(PPCContext* c),
    g_update__12J3DFrameCtrlFv_orig(PPCContext* c), g_requestShadow__10TLiveActorFv_orig(PPCContext* c),
    g_copyFromShared__13TEnemyManagerFv_orig(PPCContext* c), g_draw__11TMapObjWaveFv_orig(PPCContext* c),
    g_perform__4TSkyFUlPQ26JDrama9TGraphics_orig(PPCContext* c);
PPC_NATIVE_LATE(calc__8J3DModelFv) {
    if (NOTES) add(&models, c->r[3]);
    g_calc__8J3DModelFv_orig(c);
}
PPC_NATIVE(viewCalc__8J3DModelFv) { /* those whose joints are not made by calc */
    extern void tww_model(uint32_t m), tp_model(uint32_t m);
    if (NOTES) add(&models, c->r[3]);
    tww_model(c->r[3]), tp_model(c->r[3]);
    g_viewCalc__8J3DModelFv_orig(c);
}
PPC_NATIVE_LATE(viewCalcSimple__8SDLModelFv) {
    if (NOTES) add(&models, c->r[3]);
    g_viewCalcSimple__8SDLModelFv_orig(c);
}
PPC_NATIVE_LATE(requestShadow__10TLiveActorFv) {
    if (NOTES) add(&actors, c->r[3]);
    g_requestShadow__10TLiveActorFv_orig(c);
}
PPC_NATIVE_LATE(copyFromShared__13TEnemyManagerFv) { /* enemies drawn with the skeleton of a few */
    if (NOTES) add(&sharers, c->r[3]);
    g_copyFromShared__13TEnemyManagerFv_orig(c);
}
PPC_NATIVE_LATE(draw__11TMapObjWaveFv) {
    if (NOTES) add(&waves, c->r[3]);
    g_draw__11TMapObjWaveFv_orig(c);
}
PPC_NATIVE_LATE(perform__4TSkyFUlPQ26JDrama9TGraphics) {
    if (NOTES && c->r[4] & 2) the_sky = c->r[3];
    g_perform__4TSkyFUlPQ26JDrama9TGraphics_orig(c);
}
/* jsystem_redraw.c has the native: Mario Kart's is the same class */
void sms_frame(uint32_t f) { if (NOTES) add(&frames, f); }

static void keep_model(uint32_t m, uint32_t tag, float lim) {
    if (!good(m) || (ld32(m) != MODEL_VT && ld32(m) != SDL_MODEL_VT)) return;
    uint32_t d = ld32(m + 4);
    if (!good(d)) return;
    tag ^= m ^ d;
    redraw_keep(ld32(m + 0x58), tag, REDRAW_MTX, ld16(d + 0x1C), lim);
    redraw_keep(ld32(m + 0x5C), tag, REDRAW_BLEND, ld16(d + 0x84), lim);
    redraw_keep(m + 0x20, tag, REDRAW_MTX, 1, lim);
    redraw_keep(m + 0x14, tag, REDRAW_F32, 3, 0.5f);
}
static void keep_actor(uint32_t a) {
    if (!good(a)) return;
    uint32_t tag = a ^ ld32(a);
    redraw_keep(a + 0x10, tag, REDRAW_F32, 3, JUMP);
    redraw_keep(a + 0x30, tag, REDRAW_DEG, 3, 60);
    redraw_keep(a + 0xC8, tag, REDRAW_F32, 1, 60); /* the ground under it */
    redraw_keep(a + 0xB8, tag, REDRAW_F32, 1, 50); /* its shadow's size */
}

/* ---- The camera ---- */
static uint32_t cuts, camera_made; /* camera_made: its matrix is made from its eye and target, as here */
#define CUT(name)                                      \
    { if (NOTES) cuts++; }                             \
    g_##name##_orig(c)
extern void g_warpPosAndAt__15CPolarSubCameraFfs_orig(PPCContext* c), g_warpPosAndAt__15CPolarSubCameraFRC3VecRC3Vec_orig(PPCContext* c),
    g_endDemoCamera__15CPolarSubCameraFv_orig(PPCContext* c), g_addMoveCameraAndMario__15CPolarSubCameraFRC3Vec_orig(PPCContext* c);
PPC_NATIVE_LATE(warpPosAndAt__15CPolarSubCameraFfs) { CUT(warpPosAndAt__15CPolarSubCameraFfs); }
PPC_NATIVE_LATE(warpPosAndAt__15CPolarSubCameraFRC3VecRC3Vec) { CUT(warpPosAndAt__15CPolarSubCameraFRC3VecRC3Vec); }
PPC_NATIVE_LATE(endDemoCamera__15CPolarSubCameraFv) { CUT(endDemoCamera__15CPolarSubCameraFv); }
PPC_NATIVE_LATE(addMoveCameraAndMario__15CPolarSubCameraFRC3Vec) { CUT(addMoveCameraAndMario__15CPolarSubCameraFRC3Vec); }

static void unit(float v[3]) {
    float n = 1 / sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; i++) v[i] *= n;
}
static void look(uint32_t cam, float m[12]) { /* C_MTXLookAt */
    float e[3], u[3], z[3], x[3], y[3], *r[3] = {x, y, z};
    for (int i = 0; i < 3; i++) e[i] = f_at(cam + 0x124 + 4 * i), z[i] = e[i] - f_at(cam + 0x148 + 4 * i), u[i] = f_at(cam + 0x30 + 4 * i);
    unit(z);
    x[0] = u[1] * z[2] - u[2] * z[1], x[1] = u[2] * z[0] - u[0] * z[2], x[2] = u[0] * z[1] - u[1] * z[0];
    unit(x);
    y[0] = z[1] * x[2] - z[2] * x[1], y[1] = z[2] * x[0] - z[0] * x[2], y[2] = z[0] * x[1] - z[1] * x[0];
    for (int i = 0; i < 3; i++) {
        memcpy(m + 4 * i, r[i], 12);
        m[4 * i + 3] = -(r[i][0] * e[0] + r[i][1] * e[1] + r[i][2] * e[2]);
    }
}
static uint32_t keep_camera(void) { /* what tells its shot from another */
    static uint8_t was[2][24];
    uint32_t cam = ld32(CAMERA), mirror = ld32(MIRRORS);
    if (!good(cam)) return cuts;
    uint8_t now[24];
    float far2 = 0, m[12];
    memcpy(now, ppc_host(cam + 0x124), 12), memcpy(now + 12, ppc_host(cam + 0x148), 12);
    for (int i = 0; i < 3; i++) far2 += powf(redraw_f(now + 4 * i) - redraw_f(now + 12 + 4 * i), 2);
    if (!redraw_goes(was[0], was[1], now, 6, 0.3f * sqrtf(far2) + 60, 0)) cuts++;
    memcpy(was[0], was[1], 24), memcpy(was[1], now, 24);
    uint32_t tag = cuts ^ (ld32(cam + 0x50) == 73) << 31;
    look(cam, m);
    camera_made = cam;
    for (int i = 0; i < 12; i++)
        if (!(fabsf(m[i] - f_at(cam + 0x1EC + 4 * i)) <= 2e-2f + 2e-4f * fabsf(m[i]))) camera_made = 0;
    if (!camera_made) redraw_keep(cam + 0x1EC, tag, REDRAW_MTX, 1, 1e9f), redraw_keep(cam + 0x16C, tag, REDRAW_F32, 16, 1);
    redraw_keep(cam + 0x124, tag, REDRAW_F32, 3, 1e9f);
    redraw_keep(cam + 0x148, tag, REDRAW_F32, 3, 1e9f);
    redraw_keep(cam + 0x130, tag, REDRAW_F32, 3, 1e9f); /* its copies */
    redraw_keep(cam + 0x154, tag, REDRAW_F32, 3, 1e9f);
    redraw_keep(cam + 0x25C, tag, REDRAW_F32, 3, 1e9f);
    redraw_keep(cam + 0x30, tag, REDRAW_F32, 3, 1e9f);
    redraw_keep(cam + 0x48, tag, REDRAW_F32, 1, 1e9f);
    if (good(mirror) && ld32(mirror + 0x18) == 0xFFFFFFFFu && good(ld32(mirror + 0x24))) { /* else made again from the camera */
        mirror = ld32(mirror + 0x24);
        redraw_keep(mirror + 0x30, tag, REDRAW_MTX, 1, 1e9f);
        redraw_keep(mirror + 0x84, tag, REDRAW_F32, 4, 1e9f);
        redraw_keep(mirror + 0x98, tag, REDRAW_F32, 3, 1e9f);
    }
    return tag;
}
static void call(PPCContext* c, const char* name) {
    uint32_t a = ppc_func_addr(name);
    if (a) ppc_call_indirect(c, a);
}
static void place_camera(PPCContext* c) {
    uint32_t cam = camera_made;
    float m[12];
    if (!cam) return;
    look(cam, m);
    for (int i = 0; i < 12; i++) st32(cam + 0x1EC + 4 * i, f2u(m[i]));
    c->r[3] = cam + 0x16C;
    c->f[1].d = f_at(cam + 0x48), c->f[2].d = f_at(cam + 0x4C), c->f[3].d = f_at(cam + 0x28), c->f[4].d = f_at(cam + 0x2C);
    call(c, "C_MTXPerspective");
}

/* ---- The water of the pump: its drops are packed again at each step, so each is given a number ---- */
static uint32_t drop[256], drops, born, held[256]; /* held: at the mark */
extern void g_garbageCollect__18TModelWaterManagerFv_orig(PPCContext* c);
PPC_NATIVE_LATE(garbageCollect__18TModelWaterManagerFv) {
    uint32_t m = c->r[3], n = ld16(m + 18), k = 0;
    if (NOTES && n <= 256) {
        for (; drops < n; drops++) drop[drops] = ++born;
        for (uint32_t i = 0; i < n; i++)
            if (!(f_at(m + 0x14 + 4 * i) <= 0)) drop[k++] = drop[i];
        drops = k;
    }
    g_garbageCollect__18TModelWaterManagerFv_orig(c);
}
static uint64_t drop_key(uint32_t i, int what) { return 1ull << 63 | (uint64_t)held[i] << 4 | what; }
static void water(int keep) {
    uint32_t m = ld32(WATER), n = good(m) ? ld16(m + 18) : 0;
    if (n > 256) return;
    if (keep) {
        for (; drops < n; drops++) drop[drops] = ++born;
        drops = n;
        memcpy(held, drop, sizeof held);
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t state = ld16(m + 0x414 + 2 * i) & 15;
        redraw_either(drop_key(i, 1), 0, REDRAW_F32, ppc_host(m + 0x814 + 12 * i), 3, JUMP);
        redraw_either(drop_key(i, 2), state, REDRAW_F32, ppc_host(m + 0x1414 + 12 * i), 3, JUMP);
        redraw_either(drop_key(i, 3), state, REDRAW_F32, ppc_host(m + 0x2014 + 4 * i), 1, 100);
        redraw_either(drop_key(i, 4), state, REDRAW_F32, ppc_host(m + 0x14 + 4 * i), 1, 100);
    }
}

/* ---- The particles (an older JPA than Mario Kart's) ---- */
static struct { uint32_t mgr, turns; } calcs[4];
extern void g_calc__17JPAEmitterManagerFv_orig(PPCContext* c);
PPC_NATIVE_LATE(calc__17JPAEmitterManagerFv) {
    if (NOTES)
        for (int i = 0; i < 4; i++)
            if (calcs[i].mgr == c->r[3] || !calcs[i].mgr) { calcs[i].mgr = c->r[3], calcs[i].turns++; break; }
    g_calc__17JPAEmitterManagerFv_orig(c);
}
static void keep_jpa(uint32_t mgr, float lim) {
    uint32_t turns = 0;
    if (!good(mgr)) return;
    for (int i = 0; i < 4; i++) if (calcs[i].mgr == mgr) turns = calcs[i].turns;
    for (uint32_t g = 0; g < 8; g++) {
        uint32_t link = ld32(mgr + 68 + 12 * g);
        for (int i = 0; good(link) && i < 300; i++, link = ld32(link + 12)) {
            uint32_t e = ld32(link);
            if (!good(e) || ld32(e + 284) & 4) continue;
            uint32_t tag = ld32(e + 280);
            redraw_keep(e + 292, tag, REDRAW_MTX, 1, 2);
            redraw_keep(e + 340, tag, REDRAW_F32, 3, 2);
            redraw_keep(e + 352, tag, REDRAW_F32, 3, lim);
            redraw_keep(e + 372, tag, REDRAW_F32, 2, 2);
            redraw_keep(e + 232, tag, REDRAW_U8, 8, 64);
            for (int k = 0; k < 2; k++) {
                uint32_t node = ld32(e + (k ? 256 : 244));
                for (int j = 0; good(node) && j < 4000; j++, node = ld32(node + 12)) {
                    uint32_t p = ld32(node);
                    if (!good(p)) break;
                    uint32_t birth = (turns - (uint32_t)(int)f_at(p + 68)) * 2654435761u ^ ld32(p + 76) ^ tag;
                    redraw_keep(p + 44, birth, REDRAW_F32, 3, lim);
                    redraw_keep(p + 32, birth, REDRAW_F32, 3, lim);
                    redraw_keep(p + 56, birth, REDRAW_F32, 3, lim);
                    redraw_keep(p + 160, birth, REDRAW_F32, 3, 1);
                    redraw_keep(p + 176, birth, REDRAW_F32, 2, 4);
                    redraw_keep(p + 192, birth, REDRAW_F32, 1, 1);
                    redraw_keep(p + 204, birth, REDRAW_U8, 8, 64);
                    redraw_keep(p + 212, birth, REDRAW_ANGLE, 1, 0x4000);
                }
            }
        }
    }
}

/* ---- The rest of the world ---- */
static void keep_world(uint32_t shot) {
    uint32_t mario = ld32(MARIO), s;
    redraw_keep(ld32(MARIO_POS), 0, REDRAW_F32, 3, JUMP); /* the sea is drawn around it */
    if (good(mario)) {
        redraw_keep(mario + 0x10, 0, REDRAW_F32, 3, JUMP);
        s = ld32(mario + 0x3F0); /* Yoshi */
        if (good(s) && ld8(s)) redraw_keep(s + 0x20, 0, REDRAW_F32, 3, JUMP);
    }
    if (good(ld32(SILHOUETTE))) redraw_keep(ld32(SILHOUETTE) + 0x48, 0, REDRAW_F32, 1, 64);
    s = ld32(SPLASHES);
    uint32_t link = good(s) ? ld32(s + 280) : 0;
    static uint32_t turn;
    turn++;
    for (int i = 0; good(link) && i < 64; i++, link = ld32(link + 12)) {
        uint32_t o = ld32(link);
        if (good(o)) redraw_keep(o, turn + ld8(o + 16), REDRAW_F32, 3, JUMP);
    }
    s = ld32(FLAGS);
    for (uint32_t k = 0; good(s) && k < 15; k++) {
        uint32_t g = s + 16 + 88 * k;
        for (uint32_t i = 0; i < ld32(g) && i < 16; i++) {
            uint32_t o = ld32(g + 4 + 4 * i), rows = good(o) ? ld32(o + 120) : 0;
            if (!good(o)) continue;
            redraw_keep(o + 140, o, REDRAW_MTX, 1, JUMP);
            for (uint32_t r = 0; good(rows) && r < ld32(o + 116) && r < 64; r++)
                redraw_keep(ld32(rows + 4 * r), ld32(o + 188), REDRAW_F32, (int)(3 * ld32(o + 112)), 200);
        }
    }
    s = ld32(WIRES);
    for (uint32_t i = 0; good(s) && good(ld32(s + 24)) && i < ld32(s + 16) && i < 128; i++) {
        uint32_t w = ld32(ld32(s + 24) + 4 * i), n = good(w) ? ld16(w + 68) : 0;
        for (uint32_t j = 0; good(w) && good(ld32(w + 72)) && j < n && j < 256; j++)
            redraw_keep(ld32(w + 72) + 36 * j, (uint32_t)ld16(w + 124) << 16 | n, REDRAW_F32, 3, JUMP);
    }
    for (int i = 0; i < waves.n; i++) {
        uint32_t o = waves.at[i];
        redraw_keep(o + 100, o, REDRAW_RAD, 2, 1);
        redraw_keep(o + 60, o, REDRAW_F32, 2, 50);
        redraw_keep(o + 84, o, REDRAW_F32, 1, 64);
        redraw_keep(o + 108, o, REDRAW_F32, 2, 0.1f); /* back at its start: as it is */
    }
    s = ld32(GRASS);
    if (good(s)) redraw_keep(ld32(s + 32), 0, REDRAW_F32, 10, 100), redraw_keep(ld32(s + 36), 0, REDRAW_ANGLE, 10, 1000);
    s = ld32(SUN);
    if (good(s)) redraw_keep(s + 408, shot, REDRAW_F32, 3, 1e9f), redraw_keep(s + 248, shot, REDRAW_F32, 2, 1), redraw_keep(s + 156, shot, REDRAW_F32, 2, 64), redraw_keep(s + 172, shot, REDRAW_F32, 1, 64);
}

/* ---- The 2D. Its boxes are whole numbers: the rest of each is added to the matrix made from it ---- */
static struct { uint32_t pane; float x, y; } part[1024];
static int parts;
static void part_of(uint32_t p, float x, float y) {
    for (int i = 0; i < parts; i++) if (part[i].pane == p) { part[i].x = x, part[i].y = y; return; }
    if (parts < 1024 && (x || y)) part[parts].pane = p, part[parts].x = x, part[parts++].y = y;
}
extern void g_makeMatrix__7J2DPaneFii_orig(PPCContext* c);
PPC_NATIVE_LATE(makeMatrix__7J2DPaneFii) {
    uint32_t p = c->r[3];
    g_makeMatrix__7J2DPaneFii_orig(c);
    if (!ppc_redrawing) return;
    for (int i = 0; i < parts; i++)
        if (part[i].pane == p) st32(p + 96, f2u(f_at(p + 96) + part[i].x)), st32(p + 112, f2u(f_at(p + 112) + part[i].y));
}
static int whole(uint64_t key, uint32_t tag, float v[4], int n) { /* v: whole numbers of the game, placed in between */
    uint8_t b[16];
    for (int i = 0; i < n; i++) { uint32_t u = __builtin_bswap32(f2u(v[i])); memcpy(b + 4 * i, &u, 4); }
    if (!redraw_either(key, tag, REDRAW_F32, b, n, JUMP_2D)) return 0;
    for (int i = 0; i < n; i++) v[i] = redraw_f(b + 4 * i);
    return 1;
}
static void box(uint32_t p, uint32_t call, uint32_t what, uint32_t tag, uint32_t at) {
    float v[4];
    for (int i = 0; i < 4; i++) v[i] = (float)(int32_t)ld32(at + 4 * i);
    v[2] -= v[0], v[3] -= v[1];
    if (!whole(redraw_key(p, 0, call, what), tag, v, 4)) return;
    int x = (int)lrintf(v[0]), y = (int)lrintf(v[1]);
    st32(at, (uint32_t)x), st32(at + 4, (uint32_t)y);
    st32(at + 8, (uint32_t)(x + (int)lrintf(v[2]))), st32(at + 12, (uint32_t)(y + (int)lrintf(v[3])));
    if (what == 1) part_of(p, v[0] - x, v[1] - y);
}
static void pane(uint32_t p, uint32_t call, int deep) {
    if (!good(p) || deep > 24 || !ld8(p + 12)) return;
    uint32_t vt = ld32(p), type = ld16(p + 4), tag = vt ^ ld32(p + 8);
    box(p, call, 1, tag, p + 20);
    redraw_field(p, call, 2, tag, REDRAW_DEG, p + 192, 1, 45);
    redraw_field(p, call, 3, tag, REDRAW_U8, p + 204, 1, 128);
    if (vt == PICTURE_VT) redraw_field(p, call, 4, tag, REDRAW_U8, p + 316, 32, 128);
    if (type == 0x11) box(p, call, 5, tag, p + 236), redraw_field(p, call, 6, tag, REDRAW_U8, p + 280, 16, 128);
    uint32_t link = ld32(p + 208);
    for (int i = 0; good(link) && i < 1000; i++, link = ld32(link + 12)) pane(ld32(link), call, deep + 1);
}
static uint32_t hud; /* the console's screen, placed before the console draws */
extern void g_perform__11TGCConsole2FUlPQ26JDrama9TGraphics_orig(PPCContext* c);
PPC_NATIVE_LATE(perform__11TGCConsole2FUlPQ26JDrama9TGraphics) {
    uint32_t o = c->r[3];
    if (steps && c->r[4] & 8 && good(o)) {
        hud = ld32(o + 176);
        pane(hud, 0, 0);
        redraw_field(o, 0, 1, 0, REDRAW_F32, o + 696, 1, 0.2f); /* the water left */
    }
    g_perform__11TGCConsole2FUlPQ26JDrama9TGraphics_orig(c);
    hud = 0;
}
extern void g_draw__9J2DScreenFiiPC14J2DGrafContext_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__9J2DScreenFiiPC14J2DGrafContext) {
    uint32_t s = c->r[3];
    if (steps && good(s) && s != hud) pane(s, (c->lr >> 2 ^ redraw_nth(s, c->lr) << 9) & 0xFFF, 0);
    g_draw__9J2DScreenFiiPC14J2DGrafContext_orig(c);
}
/* a picture or a text drawn at a place given in the call */
static void placed(PPCContext* c, void (*orig)(PPCContext*)) {
    uint32_t p = c->r[3];
    if (!steps || !good(p)) { orig(c); return; }
    float v[4] = {(float)(int32_t)c->r[4], (float)(int32_t)c->r[5]};
    int i = 0, moved = whole(redraw_key(p, c->lr, redraw_nth(p, c->lr), 15), ld32(p), v, 2);
    if (!moved) { orig(c); return; }
    while (i < parts && part[i].pane != p) i++;
    float x = i < parts ? part[i].x : 0, y = i < parts ? part[i].y : 0;
    c->r[4] = (uint32_t)(int)lrintf(v[0]), c->r[5] = (uint32_t)(int)lrintf(v[1]);
    part_of(p, v[0] - lrintf(v[0]), v[1] - lrintf(v[1]));
    orig(c);
    part_of(p, x, y);
}
extern void g_draw__10J2DPictureFiiiibbb_orig(PPCContext* c), g_draw__10J2DTextBoxFii_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__10J2DPictureFiiiibbb) { placed(c, g_draw__10J2DPictureFiiiibbb_orig); }
PPC_NATIVE_LATE(draw__10J2DTextBoxFii) { placed(c, g_draw__10J2DTextBoxFii_orig); }
extern void g_openWindow__8TTalk2D2FScf_orig(PPCContext* c); /* a line of a talk appears */
PPC_NATIVE_LATE(openWindow__8TTalk2D2FScf) {
    if (steps) redraw_arguments(c, redraw_key(c->r[3], c->r[4] << 2, 0, 15), 0, 1, 1, 0.5f);
    g_openWindow__8TTalk2D2FScf_orig(c);
}

/* ---- The fades and wipes. Drawing one moves it on: as it was before the game drew it, then ---- */
static uint8_t fader_was[0x40], wipe_was[0x80], wipe_now_was[0x40];
extern void g_draw__9TSMSFaderFRCQ26JDrama5TRect_orig(PPCContext* c), g_Hxs1_Circle_orig(PPCContext* c), g_Hxs2_Circle_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__9TSMSFaderFRCQ26JDrama5TRect) {
    uint32_t f = c->r[3];
    if (steps && good(f)) {
        int whole_screen = f == ld32(APP + 0x34);
        if (whole_screen && !ppc_redrawing)
            memcpy(fader_was, ppc_host(f), 0x40), memcpy(wipe_was, ppc_host(WIPE), 0x80), memcpy(wipe_now_was, ppc_host(WIPE_NOW), 0x40);
        else if (whole_screen)
            memcpy(ppc_host(f), fader_was, 0x40), memcpy(ppc_host(WIPE), wipe_was, 0x80), memcpy(ppc_host(WIPE_NOW), wipe_now_was, 0x40);
        redraw_field(f, 0, 1, ld32(f + 0x30), REDRAW_U8, f + 0x1B, 1, 255);
    }
    g_draw__9TSMSFaderFRCQ26JDrama5TRect_orig(c);
}
PPC_NATIVE_LATE(Hxs1_Circle) {
    if (steps) redraw_arguments(c, redraw_key(WIPE, 4, redraw_nth(WIPE, 1), 15), 0, 1, 1, 60);
    g_Hxs1_Circle_orig(c);
}
PPC_NATIVE_LATE(Hxs2_Circle) {
    if (steps) redraw_arguments(c, redraw_key(WIPE, 8, redraw_nth(WIPE, 2), 15), 0, 1, 2, 60);
    g_Hxs2_Circle_orig(c);
}

/* what asks the GPU for a depth: an image added has no answer (perform__11TAlphaCatch: sms_native.c) */
extern void g_perform__13TZBufferCatchFUlPQ26JDrama9TGraphics_orig(PPCContext* c);
PPC_NATIVE_LATE(perform__13TZBufferCatchFUlPQ26JDrama9TGraphics) {
    if (!ppc_redrawing) g_perform__13TZBufferCatchFUlPQ26JDrama9TGraphics_orig(c);
}

/* ---- The loop ---- */
static uint32_t graphics(uint32_t at) { /* a TGraphics as TMarDirector::direct makes it */
    memset(ppc_host(at), 0, 260);
    for (int i = 0; i < 4; i++) st32(at + 116 + 20 * i, f2u(1));
    for (int i = 0; i < 3; i++) st32(at + 180 + 20 * i, f2u(1));
    st32(at + 244, 0xFFFFFFFFu);
    return at;
}
static void perform(PPCContext* c, uint32_t list, uint32_t gfx) {
    if (!good(list)) return;
    c->r[3] = list, c->r[4] = 0xFFFFFFFFu, c->r[5] = gfx;
    ppc_call_indirect(c, ld32(ld32(list) + 0x20));
}
static uint32_t frame(PPCContext* c, uint32_t bytes) { /* room on the stack */
    uint32_t back = c->r[1], sp = (back - bytes) & ~15u;
    st32(sp, back);
    c->r[1] = sp;
    return sp;
}
static void copy(PPCContext* c) { /* as endRendering does */
    uint32_t d = ld32(APP + 0x1C), sp = frame(c, 64), back = ld32(sp);
    st32(sp + 16, 0), st32(sp + 20, 0), st32(sp + 24, ld16(d + 0x14)), st32(sp + 28, ld16(d + 0x16));
    st32(sp + 12, ld32(d + 0x58));
    c->r[3] = ld32(d + 4 + 4 * ld16(d + 0xC)), c->r[4] = sp + 16, c->r[5] = d + 16, c->r[6] = sp + 12, c->r[7] = ld32(d + 0x5C);
    c->r[8] = ld32(d + 0x54), c->r[9] = ld16(d + 0x64);
    call(c, "IssueGXCopyDisp__6JDramaFPvRCQ26JDrama5TRectRC16_GXRenderModeObjQ28JUtility6TColorUl10_GXFBClampUs");
    c->r[1] = back;
}
static void draw(PPCContext* c, float at) {
    uint32_t dir = ld32(DIRECTOR), d = ld32(APP + 0x1C), fader = ld32(APP + 0x34), sp = frame(c, 400), gfx = graphics(sp + 88);
    parts = 0;
    redraw_place_kept(at);
    place_camera(c);
    water(0);
    perform(c, ld32(dir + 0x34), gfx);
    graphics(gfx);
    perform(c, ld32(dir + 0x40), gfx); /* not 0x38 and 0x3C: the goop goes on in its maps, the bath in its own */
    perform(c, ld32(dir + 0x1C), gfx);
    if (f_at(ld32(SILHOUETTE) + 0x48) > 0 || (int16_t)ld16(ld32(CAMERA) + 0x2C8) != -1) perform(c, ld32(dir + 0x20), gfx);
    perform(c, ld32(dir + 0x24), gfx);
    call(c, "GXInvalidateTexAll");
    if (good(fader)) { /* gameLoop's own */
        uint32_t v = ld32(d + 0x60) + 60, w = ld16(v + 4), h = ld16(v + 6);
        c->f[1].d = c->f[2].d = c->f[5].d = 0, c->f[3].d = w, c->f[4].d = h, c->f[6].d = 1;
        call(c, "GXSetViewport");
        c->r[3] = c->r[4] = 0, c->r[5] = w, c->r[6] = h;
        call(c, "GXSetScissor");
        c->r[3] = sp + 16;
        c->f[1].d = c->f[3].d = 0, c->f[2].d = h, c->f[4].d = w, c->f[5].d = -1, c->f[6].d = 1;
        call(c, "C_MTXOrtho");
        c->r[3] = sp + 16, c->r[4] = 1;
        call(c, "GXSetProjection");
        st32(sp + 16, 0), st32(sp + 20, 0), st32(sp + 24, w), st32(sp + 28, h);
        c->r[3] = fader, c->r[4] = sp + 16;
        ppc_call_indirect(c, ld32(ld32(fader) + 0x28));
    }
    c->r[1] = ld32(sp);
    copy(c);
}
static void mark(void) {
    static uint32_t scene;
    uint32_t dir = ld32(DIRECTOR);
    redraw_mark();
    if (dir != scene) redraw_forget(), scene = dir, the_sky = 0, drops = 0, models.n = frames.n = actors.n = sharers.n = waves.n = 0;
    uint32_t shot = keep_camera(), s = good(the_sky) ? at0(ld32(the_sky + 0x44) + 4) : 0;
    keep_model(s, shot, 1e9f); /* the sky goes with the eye */
    for (int i = 0; i < models.n; i++) keep_model(models.at[i], 0, JUMP);
    for (int i = 0; i < actors.n; i++) keep_actor(actors.at[i]);
    for (int i = 0; i < sharers.n; i++) {
        uint32_t m = sharers.at[i], list = good(m) ? ld32(m + 0x18) : 0;
        for (uint32_t j = 0; good(list) && j < ld32(m + 0x14) && j < 256; j++) {
            uint32_t a = ld32(list + 4 * j), model = good(a) && ld32(a + 0xF0) & 0x8000 ? at0(ld32(a + 0x74) + 4) : 0;
            if (good(model)) keep_actor(a), redraw_keep(model + 0x20, a ^ ld16(a + 0x7C), REDRAW_MTX, 1, JUMP);
        }
    }
    for (int i = 0; i < frames.n; i++) { /* an animation's time; back at its start, it stays as it is now */
        uint32_t f = frames.at[i];
        if (good(f)) redraw_keep(f + 0x10, ld32(f + 4) ^ ld32(f + 8), REDRAW_F32, 1, 4 * fabsf(f_at(f + 0xC)) + 0.01f);
    }
    keep_world(shot);
    water(1);
    keep_jpa(good(ld32(PARTICLES)) ? ld32(ld32(PARTICLES) + 952) : 0, JUMP);
    keep_jpa(ld32(PARTICLES_2D), JUMP_2D);
    models.n = frames.n = actors.n = sharers.n = waves.n = 0;
}

extern void g_direct__12TMarDirectorFv_orig(PPCContext* c), g_perform__12TPerformListFUlPQ26JDrama9TGraphics_orig(PPCContext* c),
    g_endRendering__Q26JDrama8TDisplayFv_orig(PPCContext* c);
PPC_NATIVE(direct__12TMarDirectorFv) {
    drawn = ld8(c->r[3] + 0x260) && ld16(c->r[3] + 0x4C) & 0x4000;
    g_direct__12TMarDirectorFv_orig(c);
}
PPC_NATIVE_LATE(perform__12TPerformListFUlPQ26JDrama9TGraphics) {
    if (c->lr == PRE_ENTRY && !ppc_redrawing && game() && redraw_wanted()) { waiting = c->r[3]; return; }
    g_perform__12TPerformListFUlPQ26JDrama9TGraphics_orig(c);
}
PPC_NATIVE_LATE(endRendering__Q26JDrama8TDisplayFv) {
    if (!game() || (!waiting && !steps)) { drawn = 0; g_endRendering__Q26JDrama8TDisplayFv_orig(c); return; }
    PPCContext saved = *c;
    uint32_t d = c->r[3], fields = ld16(d + 0x4C);
    if (steps && drawn && fields >= 1 && fields <= 6 && ld16(d + 0x64) & 0x40 && !ld8(MAP_CLOSES)) {
        vi_own_show = 1;
        copy(c);
        *c = saved;
        redraw_step(c, shown, (int)fields, rest * 1.1, draw);
        vi_own_show = 0;
        vi_shown_ahead = 1; /* its copy only clears */
        *c = saved;
    }
    steps = drawn = 0;
    if (waiting) {
        LONGLONG t = qpc();
        mark();
        uint32_t sp = frame(c, 400);
        perform(c, waiting, graphics(sp + 88));
        *c = saved;
        double took = (double)(qpc() - t);
        rest += ((took < 3 * rest + 1e4 ? took : 3 * rest + 1e4) - rest) * 0.1;
        waiting = 0, steps = 1;
    }
    g_endRendering__Q26JDrama8TDisplayFv_orig(c);
    shown = vi_retrace_count();
}
