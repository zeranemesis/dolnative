/* Images added between two steps (redraw.c) for Nintendo's JSystem, first game: Mario Kart: Double Dash!! (GM4P01).

   Its loop: beginRender (waits, copies the last picture, clears), AppMgr::draw, endRender, AppMgr::calc. The step's picture
   is whole once endRender is done: it is copied there, the added ones are drawn at once from the same memory, and calc goes
   on. The game's own copy, in the next beginRender, finds it already shown.

   What moves is placed where drawing reads it: the cameras' eye and target, the skeletons (world matrices, which the
   drawing joins to the camera itself), the matrix of each simple model, the particles, the 2D as it is drawn. Offsets and
   addresses were read in the game's code. */
#include <math.h>
#include <windows.h>
#include "../gx_bridge.h"
#include "../redraw.h"

extern LONGLONG qpc(void);
extern uint32_t vi_retrace_count(void);
extern int vi_own_show, vi_shown_ahead;
extern uint32_t vi_last_copy;

enum { /* GM4P01 */
    J3DSYS = 0x803B6DB0, MODEL_VT = 0x80349910, APP = 0x803D5BF0, NO_DRAW = 0x803D5BF8, DISPLAY = 0x803D5BB0, SEQUENCE = 0x803D5C60,
    RACE_MGR = 0x803D5628, KART_CTRL = 0x803D63C8, LIGHT_MGR = 0x803D5638, FLARE_MGR = 0x803D6170, STRING_MGR = 0x803D6140,
    SHADOW_MGR = 0x803D5C78, SHIMMER_MGR = 0x803D57F0, MOVIE = 0x803D5AB0, JPA_MGR = 0x803D5D40, ST_MGR = 0x803D5D70, ALPHA_2D = 0x803D3858, SCENE_LIGHT_VT = 0x80355CA0, KART_LIGHT_VT = 0x80355C80,
    PICTURE_EX = 0x800487A8, WINDOW_EX = 0x80037EEC, TEXTBOX_EX = 0x8004AA4C,
};
#define JUMP 300.0f  /* how far a thing may go in a step whatever its speed was: a kart does about 100 */
#define JUMP_2D 40.0f

static int steps, fields = 1; /* steps: 0 while the images are only the game's own */
static uint32_t picture_ex = PICTURE_EX, window_ex = WINDOW_EX, textbox_ex = TEXTBOX_EX, picture_at = 360; /* another game's (jsystem_step) */
static uint32_t turn;
static uint32_t shown;
static double rest; /* what calc takes, in ticks */

static int game(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GM4P01", 6);
    return s;
}
static int good(uint32_t a) { return a >= 0x80003000u && a < 0x81800000u && !(a & 3); }
static uint32_t at0(uint32_t a) { return good(a) ? ld32(a) : 0; }

/* ---- What calc updated since the last picture ---- */
static struct { uint32_t* at; int n, room; } models, frames;
static void add(void* list, uint32_t a) {
    struct { uint32_t* at; int n, room; }* l = list;
    if (l->n == l->room) l->at = realloc(l->at, (l->room = l->room * 2 + 64) * sizeof *l->at);
    l->at[l->n++] = a;
}
static void model_of(uint32_t ex, uint32_t i) {
    uint32_t m = good(ex) ? at0(ld32(ex + 0xC) + 4 * i) : 0;
    if (good(m) && ld32(m) == MODEL_VT) add(&models, m);
}
extern void g_calc__7ExModelFUs_orig(PPCContext* c), g_update__7ExModelFUs_orig(PPCContext* c), g_update__12J3DFrameCtrlFv_orig(PPCContext* c);
PPC_NATIVE_LATE(calc__7ExModelFUs) {
    uint32_t ex = c->r[3], i = c->r[4] & 0xFFFF;
    g_calc__7ExModelFUs_orig(c);
    if (steps && !ppc_redrawing) model_of(ex, i);
}
PPC_NATIVE_LATE(update__7ExModelFUs) {
    uint32_t ex = c->r[3], i = c->r[4] & 0xFFFF;
    g_update__7ExModelFUs_orig(c);
    if (steps && !ppc_redrawing) model_of(ex, i);
}
PPC_NATIVE_LATE(update__12J3DFrameCtrlFv) {
    uint32_t f = c->r[3];
    g_update__12J3DFrameCtrlFv_orig(c);
    if (steps && !ppc_redrawing && good(f) && game()) add(&frames, f);
    extern void sms_frame(uint32_t f), tww_frame(uint32_t f);
    sms_frame(f), tww_frame(f);
}

static void keep_model(uint32_t m) {
    uint32_t d = ld32(m + 4), b = ld32(m + 0x84), packets = ld32(m + 0xC4);
    if (!good(d) || !good(b)) return;
    redraw_keep(ld32(b + 0xC), m ^ d, REDRAW_MTX, ld16(d + 0x2C), JUMP);
    redraw_keep(ld32(b + 0x10), m ^ d, REDRAW_BLEND, ld16(d + 0x2E), JUMP);
    if (!good(packets)) return;
    for (uint32_t i = 0, n = ld16(d + 0x7C); i < n; i++) { /* its textures' matrices */
        uint32_t t = ld32(packets + i * 0x3C + 0x24);
        if (!good(t) || !good(ld32(t))) continue;
        for (uint32_t j = 0, k = ld16(t + 8); j < k && j < 8; j++) redraw_keep(ld32(t) + j * 0x30, m, REDRAW_F32, 12, 0.3f);
    }
}
static void keep_frame(uint32_t f) { /* an animation's time; back at its start, it stays as it is now */
    redraw_keep(f + 0x10, ld16(f + 6) << 16 | ld16(f + 8), REDRAW_F32, 1, 2 * fabsf(u2f(ld32(f + 0xC))) + 0.01f);
}

/* ---- The cameras ---- */
static struct { uint32_t cam, tag; } view[4];
static int views;
static void look(const float e[3], const float t[3], float m[12]) { /* C_MTXLookAt, up (0,1,0) */
    float z[3] = {e[0] - t[0], e[1] - t[1], e[2] - t[2]}, n = 1 / sqrtf(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
    for (int i = 0; i < 3; i++) z[i] *= n;
    float x[3] = {z[2], 0, -z[0]};
    n = 1 / sqrtf(x[0] * x[0] + x[2] * x[2]);
    x[0] *= n, x[2] *= n;
    float y[3] = {z[1] * x[2], z[2] * x[0] - z[0] * x[2], -z[1] * x[0]}, *r[3] = {x, y, z};
    for (int i = 0; i < 3; i++) {
        memcpy(m + 4 * i, r[i], 12);
        m[4 * i + 3] = -(r[i][0] * e[0] + r[i][1] * e[1] + r[i][2] * e[2]);
    }
}
static void view_of(uint32_t cam, float m[12]) {
    float p[6];
    for (int i = 0; i < 6; i++) p[i] = u2f(ld32(cam + 0x1E8 + 4 * i));
    look(p, p + 3, m);
}
static void keep_views(void) {
    uint32_t mgr = ld32(RACE_MGR), info = good(mgr) ? ld32(mgr + 0x38) : 0, karts = ld32(KART_CTRL);
    views = good(info) && good(karts) ? ld16(info + 0x20) : 0;
    if (views > 4) views = 0;
    for (int v = 0; v < views; v++) {
        uint32_t cam = ld32(karts + 0x200 + 4 * v);
        view[v].cam = 0, view[v].tag = 0;
        if (!good(cam)) continue;
        uint32_t demo = ld32(cam + 0x68);
        /* another kart followed, another shot: a cut */
        view[v].tag = cam ^ ld32(cam) ^ ld8(cam + 0xE0) << 24 ^ ld8(cam + 0xE4) << 16 ^ ld32(cam + 0x114) * 257 ^ (good(demo) ? ld32(demo + 0x44) * 65537 : 0);
        float m[12], far2 = 0;
        view_of(cam, m);
        int same = 1;
        for (int i = 0; i < 12; i++) same = same && fabsf(m[i] - u2f(ld32(cam + 0x80 + 4 * i))) <= 1e-2f + 1e-4f * fabsf(m[i]);
        if (!same) continue; /* made another way: as the game has it */
        for (int i = 0; i < 3; i++) far2 += powf(u2f(ld32(cam + 0x1E8 + 4 * i)) - u2f(ld32(cam + 0x1F4 + 4 * i)), 2);
        view[v].cam = cam;
        redraw_keep(cam + 0x1E8, view[v].tag, REDRAW_F32, 6, 0.3f * sqrtf(far2) + 1);
        redraw_keep(cam + 0x148, view[v].tag, REDRAW_F32, 1, 3);
    }
}
static uint32_t course(void) {
    uint32_t mgr = ld32(RACE_MGR);
    return good(mgr) ? ld32(mgr + 0x44) : 0;
}
static int sky(uint32_t ex) { /* which view's, or -1 */
    uint32_t k = course();
    if (!good(k) || !ld8(k + 0x52C) || ex < k + 0x2AC || ex >= k + 0x2AC + 4 * 0x8C || (ex - k - 0x2AC) % 0x8C) return -1;
    return (int)((ex - k - 0x2AC) / 0x8C);
}
static void place_views(void) {
    uint32_t k = course();
    for (int v = 0; v < views; v++) {
        uint32_t cam = view[v].cam;
        if (!cam) continue;
        float m[12];
        view_of(cam, m);
        for (int i = 0; i < 12; i++) st32(cam + 0x80 + 4 * i, f2u(m[i]));
        if (good(k) && ld8(k + 0x52C) && v < (int)ld32(k + 0x2A8) && good(ld32(k + 0x2B4 + v * 0x8C))) /* the sky goes with the eye */
            for (int i = 0; i < 3; i++) st32(k + 0x2D8 + v * 0x8C + 16 * i + 12, ld32(cam + 0x1E8 + 4 * i));
    }
}

/* ---- The course, the lights, the strings ---- */
static void keep_course(void) {
    uint32_t k = course(), cut = 0;
    for (int v = 0; v < views; v++) cut ^= view[v].tag + v;
    if (good(k)) {
        redraw_keep(k + 0x48, k, REDRAW_MTX, 1, JUMP);
        for (int v = 0; v < views; v++) redraw_keep(k + 0x2D8 + v * 0x8C, view[v].tag, REDRAW_MTX, 1, 1e9f); /* the sky */
        uint32_t d = at0(ld32(k + 0x24)); /* its materials hidden from each view, for the camera of a step: only those hidden at both */
        if (good(d) && good(ld32(k + 0x298))) redraw_keep(ld32(k + 0x298), cut, REDRAW_BOTH, ld16(d + 0x5C), 0);
    }
    uint32_t l = ld32(LIGHT_MGR), link = good(l) ? ld32(l + 0x1C) : 0;
    for (int i = 0; good(link) && i < 200; i++, link = ld32(link + 0xC)) {
        uint32_t o = ld32(link), vt = at0(o);
        if (vt == SCENE_LIGHT_VT) redraw_keep(o + 0xC4, cut, REDRAW_BLEND, 1, 1000);
        else if (vt == KART_LIGHT_VT) redraw_keep(o + 0xA4, cut, REDRAW_BLEND, 1, 1000);
    }
    uint32_t s = ld32(FLARE_MGR);
    link = good(s) ? ld32(s + 0x24) : 0;
    for (int i = 0; good(link) && i < 32; i++, link = ld32(link + 0xC)) {
        uint32_t o = ld32(link), line = good(o) ? ld32(o + 0x174) : 0;
        for (int v = 0; good(line) && v < views; v++) {
            uint32_t p = line + 100 * v;
            redraw_keep(p + 0x17, cut, REDRAW_U8, 1, 40);
            if (ld32(p + 0x50) == 0xFFFFFFFFu) continue; /* not in sight */
            redraw_keep(p + 0x48, cut, REDRAW_F32, 2, JUMP_2D);
            redraw_keep(p + 0x40, cut, REDRAW_RAD, 1, 1);
            for (int j = 0; good(ld32(p + 0x60)) && j < 21; j++)
                if (good(ld32(ld32(p + 0x60) + 4 * j))) redraw_keep(ld32(ld32(p + 0x60) + 4 * j) + 8, cut, REDRAW_F32, 1, JUMP_2D);
        }
    }
    s = ld32(SHADOW_MGR);
    for (uint32_t h = s + 0x20; good(s) && h <= s + 0x50; h += 0x10) {
        link = ld32(h);
        for (int i = 0; good(link) && link != h && i < 500; i++, link = ld32(link))
            if (good(ld32(link + 8))) redraw_keep(ld32(link + 8) + 0x94, ld8(ld32(link + 8) + 0x95), REDRAW_U8, 1, 64);
    }
    s = at0(at0(SHIMMER_MGR) + 0x3C); /* the hot air */
    if (good(s) && good(ld32(s + 0x14C))) redraw_keep(ld32(s + 0x14C) + 0x104, 0, REDRAW_F32, 1, 0.02f), redraw_keep(ld32(s + 0x14C) + 0x114, 0, REDRAW_F32, 1, 0.02f);
    s = ld32(STRING_MGR);
    link = good(s) ? ld32(s + 0x24) : 0;
    for (int i = 0; good(link) && i < 200; i++, link = ld32(link + 0xC)) {
        uint32_t o = ld32(link), nodes = good(o) ? ld32(o + 0x174) : 0;
        for (uint32_t j = 0; good(nodes) && good(ld32(nodes + 0x34)) && j < ld32(nodes + 0xC) && j < 256; j++)
            redraw_keep(ld32(nodes + 0x34) + 0x48 * j + 0xC, o, REDRAW_F32, 3, JUMP);
    }
}

/* ---- The particles: JPA's, then the karts' own (stEffectMgr) ---- */
static void keep_jpa(uint32_t mgr, float depth, uint32_t flat) { /* flat: the first group drawn over the picture */
    if (!good(mgr) || !good(ld32(mgr))) return;
    for (uint32_t g = 0; g < ld8(mgr + 44); g++) {
        float lim = g < flat ? depth : JUMP_2D;
        uint32_t link = ld32(ld32(mgr) + 12 * g);
        for (uint32_t i = 0; good(link) && i < ld32(mgr + 36); i++, link = ld32(link + 12)) {
            uint32_t e = ld32(link);
            if (!good(e) || ld32(e + 244) & 4) continue;
            uint32_t tick = ld32(e + 256), tag = ld32(e + 232);
            redraw_keep(e + 104, tag, REDRAW_MTX, 1, lim);
            redraw_keep(e + 176, tag, REDRAW_F32, 2, 1);
            redraw_keep(e + 184, tag, REDRAW_U8, 8, 48);
            redraw_keep(e + 264, tag, REDRAW_U8, 8, 48);
            for (int k = 0; k < 2; k++) {
                uint32_t node = ld32(e + (k ? 212 : 200));
                for (uint32_t j = 0; good(node) && j < ld32(mgr + 40); j++, node = ld32(node + 4)) {
                    uint32_t p = node + 8, born = (tick - ld16(p + 128)) << 16 ^ ld16(p + 130) ^ tag;
                    redraw_keep(p, born, REDRAW_F32, 3, lim);
                    redraw_keep(p + 36, born, REDRAW_F32, 3, lim);
                    redraw_keep(p + 96, born, REDRAW_F32, 2, 4);
                    redraw_keep(p + 136, born, REDRAW_ANGLE, 1, 0x4000);
                    redraw_keep(p + 140, born, REDRAW_U8, 11, 64); /* its two colours; 148, 149: a texture's number, a seed */
                }
            }
        }
    }
}
static void keep_particles(void) {
    uint32_t m = ld32(JPA_MGR);
    if (good(m)) {
        keep_jpa(ld32(m + 12), JUMP, 256), keep_jpa(ld32(m + 16), JUMP, 256);
        for (int v = 0; good(ld32(m + 20)) && v < views; v++) keep_jpa(ld32(ld32(m + 20) + 4 * v), JUMP, 256);
        keep_jpa(ld32(m + 24), JUMP_2D, 0), keep_jpa(ld32(m + 28), JUMP_2D, 0);
        for (int i = 0; good(ld32(m + 32)) && i < ld8(m + 48); i++) keep_jpa(ld32(ld32(m + 32) + 4 * i), JUMP_2D, 0);
    }
    uint32_t s = ld32(ST_MGR), link = good(s) ? ld32(s) : 0;
    for (int i = 0; good(link) && i < 200; i++, link = ld32(link + 12)) {
        uint32_t e = ld32(link), l = good(e) ? ld32(e + 232) : 0;
        for (int j = 0; good(l) && j < 800; j++, l = ld32(l + 12)) {
            uint32_t p = ld32(l);
            if (!good(p)) break;
            uint32_t born = (turn - ld16(p + 48)) << 16 ^ ld16(p + 50) ^ e;
            redraw_keep(p + 24, born, REDRAW_F32, 3, JUMP);
            redraw_keep(p, born, REDRAW_F32, 3, JUMP);
            redraw_keep(p + 72, born, REDRAW_RAD, 1, 1.6f);
        }
    }
}
static void age_particles(float at) { /* their size and colours come from age / life, whole numbers: both made finer */
    uint32_t s = ld32(ST_MGR), link = good(s) ? ld32(s) : 0;
    for (int i = 0; good(link) && i < 200; i++, link = ld32(link + 12)) {
        uint32_t e = ld32(link), l = good(e) ? ld32(e + 232) : 0;
        for (int j = 0; good(l) && j < 800; j++, l = ld32(l + 12)) {
            uint32_t p = ld32(l), age = good(p) ? ld16(p + 48) : 0, life = good(p) ? ld16(p + 50) : 0;
            if (age && life && life < 4096 && age <= life) st16(p + 48, (uint16_t)(age * 16 - lrintf(16 * (1 - at)))), st16(p + 50, (uint16_t)(life * 16));
        }
    }
}

/* ---- What is placed as it is drawn: the same call as at the last step, for the same object ---- */
extern void g_simpleDraw__7ExModelFUlPA4_fUl_orig(PPCContext* c);
PPC_NATIVE_LATE(simpleDraw__7ExModelFUlPA4_fUl) {
    uint32_t ex = c->r[3];
    if (steps && good(ex) && sky(ex) < 0) {
        uint32_t n = redraw_nth(ex, 1);
        uint64_t k = redraw_key(ex, 0, n, 1), l = redraw_key(ex, 0, n, 2);
        if (ppc_redrawing) redraw_put(k, ppc_host(ex + 0x2C)), redraw_put(l, ppc_host(ex + 0x20));
        else redraw_note(k, ld32(ex + 8), REDRAW_MTX, ppc_host(ex + 0x2C), 1, JUMP), redraw_note(l, ld32(ex + 8), REDRAW_F32, ppc_host(ex + 0x20), 3, 1);
    }
    g_simpleDraw__7ExModelFUlPA4_fUl_orig(c);
}

extern void g_drawK2D__10K2DPictureFffffb_orig(PPCContext* c);
PPC_NATIVE_LATE(drawK2D__10K2DPictureFffffb) {
    uint32_t p = c->r[3];
    if (steps && good(p) && ld8(p + 176)) {
        uint32_t n = redraw_nth(p, c->lr), call = (c->lr >> 2 ^ n << 9) & 0xFFF;
        /* the items' alarm: one picture for all, placed by the game itself from the camera */
        if (c->lr != 0x80146FA4u && c->lr != 0x80146FFCu) redraw_arguments(c, redraw_key(p, c->lr, n, 15), 0, 1, 4, 24);
        redraw_field(p, call, 1, 0, REDRAW_DEG, p + 192, 1, 45);
        redraw_field(p, call, 2, 0, REDRAW_U8, p + 178, 1, 64);
        redraw_field(p, call, 3, 0, REDRAW_U8, p + 328, 8, 64);
        redraw_field(p, call, 4, 0, REDRAW_U8, p + 336, 16, 64);
        redraw_field(p, call, 5, 0, REDRAW_F32, p + 196, 2, 24); /* what it turns about: half its size */
    }
    g_drawK2D__10K2DPictureFffffb_orig(c);
}

static void pane(PPCContext* c, uint32_t p, uint32_t call, int deep) {
    if (!good(p) || deep > 24) return;
    uint32_t vt = ld32(p), tag = vt ^ ld8(p + 176) << 24, moved = 0;
    if (!good(vt)) return;
    uint32_t ex = ld32(vt + 88), m = ex == picture_ex ? picture_at : ex == window_ex ? 352 : ex == textbox_ex ? 312 : 0;
    moved |= redraw_field(p, call, 1, tag, REDRAW_F32, p + 204, 4, JUMP_2D); /* its scale and its place */
    moved |= redraw_field(p, call, 2, tag, REDRAW_DEG, p + 184, 3, 45);
    moved |= redraw_field(p, call, 3, tag, REDRAW_F32, p + 32, 4, JUMP_2D);
    if (ex == window_ex) redraw_field(p, call, 6, tag, REDRAW_F32, p + 276, 4, JUMP_2D); /* the box of what is in it */
    redraw_field(p, call, 4, tag, REDRAW_U8, p + 178, 1, 64);
    if (m && good(ld32(p + m))) redraw_field(p, call, 5, tag, REDRAW_U8, ld32(p + m) + 16, 4, 64);
    if (moved && ld32(p + 236)) {
        c->r[3] = p;
        ppc_call_indirect(c, ld32(vt + 44)); /* calcMtx */
    }
    uint32_t link = ld32(p + 220);
    for (int i = 0; good(link) && i < 1000; i++, link = ld32(link + 12)) pane(c, ld32(link), call, deep + 1);
}
void jsystem_screen(PPCContext* c) { /* J2DScreen::draw begins (mkdd_warp.c) */
    uint32_t s = c->r[3];
    if (!steps || !good(s)) return;
    uint32_t n = redraw_nth(s, 2);
    redraw_arguments(c, redraw_key(s, c->lr, n, 15), 0, 1, 2, JUMP_2D);
    PPCContext saved = *c;
    pane(c, s, n, 0);
    *c = saved;
}

extern void g_draw__8JUTFaderFv_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__8JUTFaderFv) {
    uint32_t f = c->r[3];
    if (steps && good(f) && game()) redraw_field(f, 0, 1, 0, REDRAW_U8, f + 19, 1, 64);
    extern void tww_fader(uint32_t f), tp_fader(uint32_t f);
    tww_fader(f), tp_fader(f);
    g_draw__8JUTFaderFv_orig(c);
}
/* the wipes: how far they are is their first number */
static void wipe(PPCContext* c) {
    if (steps && good(c->r[3])) redraw_arguments(c, redraw_key(c->r[3], c->lr, redraw_nth(c->r[3], c->lr), 15), 0, 1, 1, 0.25f);
}
extern void g_draw__4FadeFifQ28JUtility6TColor_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__4FadeFifQ28JUtility6TColor) { wipe(c); g_draw__4FadeFifQ28JUtility6TColor_orig(c); }
extern void g_draw__5MarioFfQ28JUtility6TColor_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__5MarioFfQ28JUtility6TColor) { wipe(c); g_draw__5MarioFfQ28JUtility6TColor_orig(c); }
/* the others keep their shape, which their calc makes from it */
extern void g_draw__9TWipeBaseFifQ28JUtility6TColor_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__9TWipeBaseFifQ28JUtility6TColor) {
    uint32_t w = c->r[3];
    if (steps && good(w)) {
        redraw_arguments(c, redraw_key(w, c->lr, redraw_nth(w, c->lr), 15), c->r[4], 1, 1, 0.25f);
        if (ppc_redrawing) {
            PPCContext saved = *c;
            static uint32_t calc;
            if (!calc) calc = ppc_func_addr("calc__9TWipeBaseFifQ28JUtility6TColor");
            if (calc) ppc_call_indirect(c, calc);
            *c = saved;
        }
    }
    g_draw__9TWipeBaseFifQ28JUtility6TColor_orig(c);
}
/* the blur of the last image goes into the next one: an image added does not count */
extern void g_captureBlur__10BlurScreenFv_orig(PPCContext* c);
PPC_NATIVE_LATE(captureBlur__10BlurScreenFv) {
    if (!(steps && ppc_redrawing)) g_captureBlur__10BlurScreenFv_orig(c);
}

/* ---- For Twilight Princess, which has its own loop (tp_redraw.c) ---- */
void jsystem_step(int on, uint32_t picture, uint32_t window, uint32_t textbox) {
    steps = on ? steps + 1 : 0;
    picture_at = 336, picture_ex = picture, window_ex = window, textbox_ex = textbox;
}
void jsystem_model(uint32_t m) { keep_model(m); }
void jsystem_particles(uint32_t mgr, uint32_t flat) { keep_jpa(mgr, JUMP, flat); }

/* ---- The loop ---- */
static void call(PPCContext* c, const char* name) {
    uint32_t a = ppc_func_addr(name);
    if (a) ppc_call_indirect(c, a);
}
static void copy(PPCContext* c) { /* as beginRender does */
    c->r[3] = 1, c->r[4] = 3, c->r[5] = 1;
    call(c, "GXSetZMode");
    c->r[3] = 1;
    call(c, "GXSetColorUpdate");
    if (ld8(ld32(DISPLAY) + 36)) c->r[3] = 1, call(c, "GXSetAlphaUpdate");
    c->r[3] = vi_last_copy, c->r[4] = 1;
    call(c, "GXCopyDisp");
}
extern void g_draw__6AppMgrFv_orig(PPCContext* c), g_calc__6AppMgrFv_orig(PPCContext* c);
static void draw(PPCContext* c, float at) {
    redraw_place_kept(at);
    place_views();
    age_particles(at);
    c->r[3] = J3DSYS;
    call(c, "drawInit__6J3DSysFv");
    g_draw__6AppMgrFv_orig(c);
    c->r[3] = ld32(DISPLAY);
    ppc_call_indirect(c, ld32(ld32(c->r[3]) + 12)); /* endRender */
    copy(c);
}
PPC_NATIVE(draw__6AppMgrFv) {
    uint32_t app = game() ? at0(ld32(APP)) : 0;
    static uint32_t movie;
    if (steps && good(ld32(DISPLAY)) && !ld8(ld32(DISPLAY) + 64)) { steps = 0; g_draw__6AppMgrFv_orig(c); return; } /* it draws nothing this time */
    if (!movie) movie = ppc_func_addr("draw__8MovieAppFv");
    /* not a film: it has its own rate */
    if (good(app) && ld32(app + 12) != movie && !ld32(MOVIE) && !ld8(NO_DRAW) && redraw_wanted() && good(vi_last_copy) && good(ld32(DISPLAY))) {
        static uint32_t scene;
        uint32_t s = ld32(SEQUENCE), here = ld32(APP) ^ (good(s) ? ld32(s + 12) : 0);
        steps++, turn++;
        shown = vi_retrace_count();
        fields = ld16(ld32(DISPLAY) + 28);
        if (fields < 1 || fields > 6) fields = 1;
        redraw_mark();
        if (here != scene) redraw_forget(), scene = here; /* the same addresses hold other things */
        for (int i = 0; i < models.n; i++) keep_model(models.at[i]);
        for (int i = 0; i < frames.n; i++) keep_frame(frames.at[i]);
        keep_views();
        keep_course();
        keep_particles();
        redraw_keep(ALPHA_2D, 0, REDRAW_U8, 1, 64);
    } else {
        steps = 0;
    }
    models.n = frames.n = 0;
    g_draw__6AppMgrFv_orig(c);
}
PPC_NATIVE(calc__6AppMgrFv) {
    if (!steps) { g_calc__6AppMgrFv_orig(c); return; }
    PPCContext saved = *c;
    vi_own_show = 1;
    copy(c);
    redraw_step(c, shown, fields, rest * 1.1, draw);
    vi_own_show = 0;
    vi_shown_ahead = 1; /* beginRender's copy only clears */
    *c = saved;
    LONGLONG t = qpc();
    g_calc__6AppMgrFv_orig(c);
    double took = (double)(qpc() - t);
    rest += ((took < 3 * rest + 1e4 ? took : 3 * rest + 1e4) - rest) * 0.1; /* one that loads something is no measure */
}

/* replaced once by the first high frame rate, in games translated since */
extern void g_waitForTick__FUlUs_orig(PPCContext* c);
PPC_NATIVE(waitForTick__FUlUs) { g_waitForTick__FUlUs_orig(c); }
extern void g_waitRetraceIfNeed__8JUTVideoFv_orig(PPCContext* c);
PPC_NATIVE(waitRetraceIfNeed__8JUTVideoFv) { g_waitRetraceIfNeed__8JUTVideoFv_orig(c); }
extern void g_beginRender__10JFWDisplayFv_orig(PPCContext* c);
PPC_NATIVE(beginRender__10JFWDisplayFv) {
    extern int tww_begin(PPCContext* c), tp_begin(PPCContext* c);
    if (!tww_begin(c) && !tp_begin(c)) g_beginRender__10JFWDisplayFv_orig(c);
}
extern void g_fpcM_Management__FPFv_vPFv_v_orig(PPCContext* c);
PPC_NATIVE(fpcM_Management__FPFv_vPFv_v) { g_fpcM_Management__FPFv_vPFv_v_orig(c); }
extern void g_mDoAud_Execute__Fv_orig(PPCContext* c);
PPC_NATIVE(mDoAud_Execute__Fv) { g_mDoAud_Execute__Fv_orig(c); }
extern void g_frameWork__Q29GameAudio4MainFv_orig(PPCContext* c);
PPC_NATIVE(frameWork__Q29GameAudio4MainFv) { g_frameWork__Q29GameAudio4MainFv_orig(c); }
extern void g_framework__6PadMgrFv_orig(PPCContext* c);
PPC_NATIVE(framework__6PadMgrFv) { g_framework__6PadMgrFv_orig(c); }
extern void g_move__5ClockFv_orig(PPCContext* c);
PPC_NATIVE(move__5ClockFv) { g_move__5ClockFv_orig(c); }
