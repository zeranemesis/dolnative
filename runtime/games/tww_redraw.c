/* Images added between two steps (redraw.c) for The Legend of Zelda: The Wind Waker (GZLP01).

   A turn of its loop (fpcM_Management): the Painter waits, copies the last picture, then draws the lists the turn before
   left; the world moves; then the draw pass makes the next lists (the actors' models, matrices seen from the camera). A
   picture is thus whole one turn later than its lists. The mark is taken in the draw pass, once the scene has moved
   what it still had to (particles, grass...) and before its actors draw; the images are added when the Painter returns: the
   rest of the draw pass and the Painter run again from the mark, with what moves placed.

   What the draw pass computes itself (skeletons, colours, ropes) is noted there and put back in between as it is computed
   again. Offsets and addresses were read in the game's code. */
#include <math.h>
#include <windows.h>
#include "../gx_bridge.h"
#include "../redraw.h"

extern LONGLONG qpc(void);
extern int vi_own_show, vi_shown_ahead;
extern uint32_t vi_last_copy;

enum { /* GZLP01 */
    INFO = 0x803CC530, PLAY = 0x803CD7D0, ENV = 0x803EC3FC, J3DSYS = 0x803F5258, DISPLAY = 0x803FEBB0, DRAW_QUEUE = 0x803FD978,
    ACTOR_TYPE = 0x803FE1D0, JPA_MGR = 0x803FE428, SEA = 0x803EC06C, ATTENTION = 0x803D1D38, CAPTURE_STEP = 0x803FE0BE,
    BLUR = 0x803FE0A9, FADE = 0x803FE0AB, FADE_RATE = 0x803FE0AC, FADE_SPEED = 0x803FE0B0, WIPE = 0x803FE454, WIPE_RATE = 0x803FE458,
    WIPE_SPEED = 0x803FE45C, DRAW = 0x80042024, WINDOW_VT = 0x803A43F8, PICTURE_VT = 0x803A4430, TEXTBOX_VT = 0x803A4470,
};
#define JUMP 300.0f /* how far a thing may go in a step whatever its speed was */
#define JUMP_2D 60.0f
#define ANY 1e9f

static int game(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GZLP01", 6);
    return s;
}
static int good(uint32_t a) { return a >= 0x80003000u && a < 0x81800000u && !(a & 3); }
static float f_at(uint32_t a) { return u2f(ld32(a)); }

/* tp_redraw.c: the next Zelda, whose functions have the same names */
extern int tp_game(void), tp_painter(PPCContext* c), tp_cape(uint32_t packet);
extern void tp_fade(int wipe), tp_capture(void);

static int marked;      /* this turn's draw pass is one images can be added to */
static uint32_t shot;   /* changes when the camera cuts: then nothing is placed */
static uint32_t turn;
static float now;       /* where the image being added is */
static int before, passed, depth; /* the root's processes drawn before the mark, in this pass, inside one */
#define AGAIN (ppc_redrawing && game()) /* other games have functions of the same names */
#define LIVE (marked || AGAIN)

static void call(PPCContext* c, const char* name) {
    uint32_t a = ppc_func_addr(name);
    if (a) ppc_call_indirect(c, a);
}

/* ---- The animations moved since the last mark ---- */
static uint32_t* frames;
static int frame_n, frame_room;
void tww_frame(uint32_t f) { /* J3DFrameCtrl::update (jsystem_redraw.c) */
    if (ppc_redrawing || !game() || !redraw_wanted()) return;
    if (frame_n == frame_room) frames = realloc(frames, (frame_room = frame_room * 2 + 256) * sizeof *frames);
    frames[frame_n++] = f;
}

/* ---- Kept at the mark ---- */
static uint32_t camera(void) { return ld32(INFO + 0x5B10 + 52 * (int8_t)ld8(INFO + 0x5B0C)); }
static void keep_camera(void) {
    static uint8_t was[2][24];
    static uint32_t cuts;
    uint32_t cam = camera();
    if (!good(cam)) return;
    uint8_t seen[24];
    float far2 = 0;
    memcpy(seen, ppc_host(cam + 0xD8), 24); /* its eye, then what it looks at */
    for (int i = 0; i < 3; i++) far2 += powf(redraw_f(seen + 4 * i) - redraw_f(seen + 12 + 4 * i), 2);
    if (!redraw_goes(was[0], was[1], seen, 6, 0.3f * sqrtf(far2) + 60, 0)) cuts++;
    memcpy(was[0], was[1], 24), memcpy(was[1], seen, 24);
    shot = (cuts * 2654435761u) ^ cam;
    redraw_keep(cam + 0xD8, shot, REDRAW_F32, 3, ANY);
    redraw_keep(cam + 0xE4, shot, REDRAW_F32, 3, ANY);
    redraw_keep(cam + 0xF0, shot, REDRAW_F32, 3, ANY);
    redraw_keep(cam + 0xFC, shot, REDRAW_ANGLE, 1, 0x4000);
    redraw_keep(cam + 0xD0, shot, REDRAW_F32, 1, ANY);
    redraw_keep(cam + 0x83C, shot, REDRAW_F32, 1, ANY); /* the black bars' height */
}
enum { WEATHER = 1, CLOUDS = 2, WAVES = 4 }; /* processes 0x1E4, 0x1E5, 0x28 */
static int keep_actors(void) { /* returns which of these are there to be drawn */
    int there = 0;
    uint32_t lists = ld32(DRAW_QUEUE), n = ld32(DRAW_QUEUE + 4), type = ld32(ACTOR_TYPE);
    for (uint32_t i = 0; good(lists) && i < n && i < 4096; i++) {
        uint32_t link = ld32(lists + 12 * i);
        for (int j = 0; good(link) && j < 2000; j++, link = ld32(link + 8)) {
            uint32_t a = ld32(link + 0xC);
            if (!good(a)) continue;
            uint32_t name = ld16(a + 8);
            there |= name == 0x1E4 ? WEATHER : name == 0x1E5 ? CLOUDS : name == 0x28 ? WAVES : 0;
            if (ld32(a + 0xC0) != type) continue; /* the camera, the screens */
            uint32_t id = ld32(a + 4) ^ shot; /* a number never given twice */
            redraw_keep(a + 0x1F8, id, REDRAW_F32, 3, JUMP);
            redraw_keep(a + 0x204, id, REDRAW_ANGLE, 3, 0x2000);
            redraw_keep(a + 0x20C, id, REDRAW_ANGLE, 3, 0x2000);
            redraw_keep(a + 0x214, id, REDRAW_F32, 3, 0.5f);
            redraw_keep(a + 0x274, id, REDRAW_F32, 3, JUMP); /* where the attention's arrow goes */
        }
    }
    redraw_keep(ATTENTION + 0x2C, ld32(ATTENTION + 0x50) ^ shot, REDRAW_F32, 3, JUMP);
    return there;
}
static void keep_particles(void) {
    uint32_t mgr = ld32(JPA_MGR);
    for (uint32_t g = 0; good(mgr) && g < 11; g++) {
        float lim = g < 7 ? JUMP : JUMP_2D;
        uint32_t cut = g < 7 ? shot : 0, link = ld32(mgr + 0x50 + 12 * g);
        for (int i = 0; good(link) && i < 300; i++, link = ld32(link + 0xC)) {
            uint32_t e = ld32(link);
            if (!good(e) || ld32(e + 0x20C) & 4) continue;
            uint32_t tag = ld32(e + 0x198) ^ cut;
            redraw_keep(e + 0x1A8, tag, REDRAW_MTX, 1, lim);
            redraw_keep(e + 0x1E4, tag, REDRAW_F32, 3, lim);
            redraw_keep(e + 0x1F0, tag, REDRAW_F32, 3, 2);
            redraw_keep(e + 0x1FC, tag, REDRAW_U8, 8, 64);
            for (int k = 0; k < 2; k++) {
                uint32_t node = ld32(e + (k ? 0x188 : 0x17C));
                for (int j = 0; good(node) && j < 4000; j++, node = ld32(node + 0xC)) {
                    uint32_t p = ld32(node);
                    if (!good(p)) break;
                    if (ld32(p + 0xCC) & 0x82) continue; /* gone */
                    uint32_t birth = (uint32_t)lrintf(f_at(e + 0x164) - f_at(p + 0x78)) * 2654435761u ^ ld32(p + 0x7C) ^ tag ^ e;
                    redraw_keep(p + 0x28, birth, REDRAW_F32, 3, lim);
                    redraw_keep(p + 0x34, birth, REDRAW_F32, 3, lim);
                    redraw_keep(p + 0x8C, birth, REDRAW_F32, 3, 1);
                    redraw_keep(p + 0x9C, birth, REDRAW_F32, 2, 4);
                    redraw_keep(p + 0xAC, birth, REDRAW_F32, 1, 1);
                    redraw_keep(p + 0xB8, birth, REDRAW_U8, 8, 64);
                    redraw_keep(p + 0xC0, birth, REDRAW_ANGLE, 1, 0x4000);
                }
            }
        }
    }
}
/* drops, flakes, clouds: each has a state, a place (an offset, and the point around the camera it counts from), others */
static void keep_weather(uint32_t p, uint32_t n, uint32_t stride, uint32_t state, uint32_t place, int floats, uint32_t other, int others) {
    for (uint32_t i = 0; good(p) && i < n && i < 1024; i++) {
        uint32_t o = p + i * stride, tag = ld8(o + state) ^ shot;
        redraw_keep(o + place, tag, REDRAW_F32, floats, 150);
        redraw_keep(o + other, tag, REDRAW_F32, others, 64);
    }
}
/* the game frees these and leaves their address behind: it only looks at it with its switch on, while its owner lives */
static uint32_t packet(int owner, uint32_t on, uint32_t at) { return owner && ld8(ENV + on) ? ld32(ENV + at) : 0; }
static void keep_world(int there) {
    for (int i = 0; i < 210; i++) { /* the point lights, then those of the effects */
        uint32_t l = ld32(i < 200 ? ENV + 0x3F8 + 4 * i : ENV + 0x718 + 4 * (i - 200));
        if (good(l)) redraw_keep(l, l ^ shot, REDRAW_F32, 3, JUMP), redraw_keep(l + 0x14, l ^ shot, REDRAW_F32, 1, 200);
    }
    uint32_t p = packet(there & WEATHER, 0x9B0, 0x9B4);
    if (good(p)) redraw_keep(p + 0x10, shot, REDRAW_F32, 3, ANY), redraw_keep(p + 0x40, shot, REDRAW_F32, 3, 1); /* the sun */
    p = packet(there & WEATHER, 0x9B0, 0x9B8);
    if (good(p)) redraw_keep(p + 0x20, shot, REDRAW_F32, 18, ANY), redraw_keep(p + 0x90, shot, REDRAW_F32, 2, 64);
    if (good(p = packet(there & WEATHER, 0x9BC, 0x9C4))) keep_weather(p, ld16(p + 0x36D0), 0x38, 0x18, 0x1C, 6, 0x40, 1); /* rain */
    if (good(p = packet(there & WEATHER, 0x9C8, 0x9D0))) keep_weather(p, ld16(p + 0x36D8), 0x38, 0x14, 0x18, 6, 0x40, 1); /* snow, ashes */
    if (good(p = packet(there & WEATHER, 0x9F0, 0x9F8))) keep_weather(p, ld16(p + 0x5DE0), 0x50, 0x14, 0x18, 6, 0x54, 1); /* pollen */
    if (good(p = packet(there & WEATHER, 0x9FC, 0xA04))) keep_weather(p, ld32(p + 0x14), 0x4C, 0x18, 0x1C, 6, 0x58, 2);  /* clouds' shadows */
    if (good(p = packet(there & CLOUDS, 0xA08, 0xA14))) keep_weather(p, 100, 0x2C, 0x20, 0x24, 3, 0x3C, 4);             /* clouds */
    if (good(p = packet(there & WEATHER, 0xA18, 0xA20))) keep_weather(p, ld16(ENV + 0x978), 0x38, 0x4C, 0x18, 6, 0x3C, 3); /* foam */
    if (good(p = packet(there & WEATHER, 0x9E4, 0x9EC))) {
        keep_weather(p, ld32(ENV + 0x9E8), 0x30, 0x10, 0x14, 3, 0x34, 2); /* the poison's fog */
        redraw_keep(p + 0xBB90, shot, REDRAW_F32, 3, 150);
    }
    uint32_t sea = ld32(SEA + 0x13C) << 8 ^ ld8(SEA + 0x139);
    if (there & WAVES && good(ld32(SEA + 0x124))) { /* the waves: a grid that slides with Link */
        redraw_keep(SEA + 0x114, sea, REDRAW_F32, 4, ANY);
        redraw_keep(ld32(SEA + 0x124), sea, REDRAW_F32, 65 * 65, ANY);
    }
    if (good(p = ld32(INFO + 0x5AD0))) for (int i = 0; i < 104; i++) redraw_keep(p + 0x18E84 + 0x38 * i + 2, 0, REDRAW_ANGLE, 2, 0x1000); /* grass */
    if (good(p = ld32(INFO + 0x5ADC))) for (int i = 0; i < 72; i++) redraw_keep(p + 0x3534 + 0x38 * i + 2, 0, REDRAW_ANGLE, 2, 0x1000);  /* flowers */
    if (good(p = ld32(INFO + 0x5AD4)))
        for (uint32_t i = 0, a = p + 0x4114; i < 72; i++, a += 0x84) { /* trees */
            uint32_t tag = ld8(a) ^ shot;
            redraw_keep(a + 2, tag, REDRAW_ANGLE, 5, 0x1000);
            redraw_keep(a + 0x18, tag, REDRAW_F32, 3, JUMP);
            redraw_keep(a + 0x24, tag, REDRAW_MTX, 1, JUMP);
        }
    if (good(p = ld32(INFO + 0x5AD8)))
        for (uint32_t i = 0, a = p + 0x13570; i < 72; i++, a += 0x8C) { /* bushes */
            redraw_keep(a, ld32(a + 0x60) ^ shot, REDRAW_MTX, 2, JUMP);
            redraw_keep(a + 0x8A, ld32(a + 0x60), REDRAW_U8, 1, 64);
        }
    if (good(p = ld32(INFO + 0x5ACC))) {
        for (uint32_t i = 0, a = p + 0x10; i < 8; i++, a += 0xB0) { /* lava */
            if (!good(ld32(a))) continue;
            for (uint32_t j = 0; j < ld8(a + 4); j++) {
                uint32_t ball = ld32(ld32(a) + 4 * j);
                if (good(ball)) redraw_keep(ball + 4, ball, REDRAW_F32, 4, 100);
            }
            redraw_keep(a + 0x7C, a, REDRAW_F32, 12, 0.2f);
        }
        redraw_keep(0x803E988Cu, p, REDRAW_F32, 12, 0.2f), redraw_keep(0x803E990Cu, p, REDRAW_F32, 12, 0.2f);
    }
}

/* the draw pass has moved what it had to: from here it only draws. scene: whose pass it is */
static void mark(uint32_t scene) {
    static uint32_t last[4];
    uint32_t d = ld32(DISPLAY);
    if (marked || ppc_redrawing || !game() || !redraw_wanted()) return;
    /* not a film (paced by retraces), nor a picture blurred with the one before it, nor one being taken */
    if (!good(d) || !ld32(d + 0x24) || ld32(d + 0x24) > 2000000u || ld16(CAPTURE_STEP) || ld8(BLUR) || !good(vi_last_copy)) { frame_n = 0; return; }
    marked = 1, before = passed - 1, turn++;
    redraw_mark();
    uint32_t here[4] = {scene, ld32(INFO + 0x5134), ld32(INFO + 0x5138), ld32(INFO + 0x513C)}; /* the stage's name, its room */
    if (memcmp(here, last, sizeof last)) redraw_forget(), memcpy(last, here, sizeof last);
    keep_camera();
    for (int i = 0; i < frame_n; i++) { /* an animation's time; back at its start, it stays as it is now */
        uint32_t f = frames[i];
        if (good(f)) redraw_keep(f + 0x10, (ld32(f + 4) ^ ld32(f + 8)) + shot, REDRAW_F32, 1, 2 * fabsf(f_at(f + 0xC)) + 0.01f);
    }
    frame_n = 0;
    int there = keep_actors();
    keep_particles();
    keep_world(there);
}

/* ---- Computed in the draw pass: noted, then put in between ---- */
static int in_particles;
extern void g_draw__18dPa_modelControl_cFv_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__18dPa_modelControl_cFv) { /* a few models, lent to particles in the order of a list */
    in_particles = 1;
    g_draw__18dPa_modelControl_cFv_orig(c);
    in_particles = 0;
}
void tww_model(uint32_t m) { /* J3DModel::viewCalc begins (sms_redraw.c): its skeleton is made, not yet seen from the camera */
    if (!LIVE || in_particles || !good(m) || !good(ld32(m + 4))) return;
    uint32_t d = ld32(m + 4), n = redraw_nth(m, 3), tag = m ^ d ^ shot;
    if (good(ld32(m + 0x8C))) redraw_field(m, n, 1, tag, REDRAW_MTX, ld32(m + 0x8C), ld16(d + 0x28), JUMP);
    if (good(ld32(m + 0x90)) && ld16(d + 0x30)) redraw_field(m, n, 2, tag, REDRAW_BLEND, ld32(m + 0x90), ld16(d + 0x30), JUMP);
    redraw_field(m, n, 3, tag, REDRAW_MTX, m + 0x24, 1, JUMP);
}

/* an actor's light and colours, chased as it draws */
extern void g_settingTevStruct__18dScnKy_env_light_cFiP4cXyzP12dKy_tevstr_c_orig(PPCContext* c);
static void seen_from(uint32_t p, float v[3]) { /* through j3dSys's view */
    for (int i = 0; i < 3; i++) {
        v[i] = f_at(J3DSYS + 16 * i + 12);
        for (int j = 0; j < 3; j++) v[i] += f_at(J3DSYS + 16 * i + 4 * j) * f_at(p + 4 * j);
    }
}
PPC_NATIVE_LATE(settingTevStruct__18dScnKy_env_light_cFiP4cXyzP12dKy_tevstr_c) {
    uint32_t t = c->r[6];
    g_settingTevStruct__18dScnKy_env_light_cFiP4cXyzP12dKy_tevstr_c_orig(c);
    if (!LIVE || !good(t)) return;
    uint32_t n = redraw_nth(t, 4), tag = t ^ shot;
    float v[3];
    int same = 1;
    if (ppc_redrawing) {
        seen_from(t + 0x74, v);
        for (int i = 0; i < 3; i++) same = same && fabsf(v[i] - f_at(t + 4 * i)) <= 0.05f + 1e-4f * fabsf(v[i]);
    }
    if (redraw_field(t, n, 1, tag, REDRAW_F32, t + 0x74, 3, 1000) && same) {
        seen_from(t + 0x74, v);
        for (int i = 0; i < 3; i++) st32(t + 4 * i, f2u(v[i]));
    }
    redraw_field(t, n, 2, tag, REDRAW_ANGLE, t + 0x80, 4, 256); /* whole numbers of 16 bits */
    redraw_field(t, n, 3, tag, REDRAW_U8, t + 0x88, 3, 64);
    redraw_field(t, n, 4, tag, REDRAW_ANGLE, t + 0x90, 4, 256);
    redraw_field(t, n, 5, tag, REDRAW_F32, t + 0x98, 2, 1);
    redraw_field(t, n, 6, tag, REDRAW_U8, t + 0x18, 4, 64);
}

/* the ropes: their points, before they are made as wide as the camera needs */
static void ropes(PPCContext* c, uint32_t count, uint32_t list) {
    uint32_t o = c->r[3], n = c->r[4] & 0xFFFF;
    if (!LIVE || !good(o) || !good(ld32(o + list))) return;
    if (n > ld16(o + count + 2)) n = ld16(o + count + 2); /* what they were made for */
    if (!n || n > 2000) return;
    for (uint32_t i = 0; i < ld16(o + count); i++) {
        uint32_t line = ld32(o + list) + 0x18 * i;
        if (good(ld32(line))) redraw_field(line, redraw_nth(line, 5), 1, o ^ n << 1 ^ shot, REDRAW_F32, ld32(line), (int)(3 * n), JUMP * sqrtf((float)n));
    }
}
#define ROPE(name, count, list)                 \
    { ropes(c, count, list); g_##name##_orig(c); }
extern void g_update__19mDoExt_3DlineMat0_cFUsfR8_GXColorUsP12dKy_tevstr_c_orig(PPCContext* c), g_update__19mDoExt_3DlineMat0_cFUsR8_GXColorP12dKy_tevstr_c_orig(PPCContext* c),
    g_update__19mDoExt_3DlineMat1_cFUsfR8_GXColorUsP12dKy_tevstr_c_orig(PPCContext* c), g_update__19mDoExt_3DlineMat1_cFUsR8_GXColorP12dKy_tevstr_c_orig(PPCContext* c);
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat0_cFUsfR8_GXColorUsP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat0_cFUsfR8_GXColorUsP12dKy_tevstr_c, 0x10, 0x18)
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat0_cFUsR8_GXColorP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat0_cFUsR8_GXColorP12dKy_tevstr_c, 0x10, 0x18)
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat1_cFUsfR8_GXColorUsP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat1_cFUsfR8_GXColorUsP12dKy_tevstr_c, 0x30, 0x38)
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat1_cFUsR8_GXColorP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat1_cFUsR8_GXColorP12dKy_tevstr_c, 0x30, 0x38)

/* cloth: two sets of points and normals, in turn; whichever is drawn */
static void sheet(uint32_t p, uint32_t set, int points, uint32_t place, uint32_t normal, uint32_t back) {
    if (!LIVE || !good(p) || set > 1) return;
    uint32_t tag = ld32(p) ^ shot, n = redraw_nth(p, 6), at[3] = {place, normal, back};
    for (uint32_t i = 0; i < 3; i++)
        if (at[i]) redraw_field(p, n, 1 + i, tag, REDRAW_F32, at[i], 3 * points, i ? ANY : 100 * sqrtf((float)points));
}
#define CLOTH(name, index, points, stride, a, b, d)                                            \
    {                                                                                          \
        uint32_t p = c->r[3], s = LIVE && good(p) ? (index) : 0;                               \
        sheet(p, s, points, p + (a) + s * (stride), p + (b) + s * (stride), (d) ? p + (d) + s * (stride) : 0); \
        g_##name##_orig(c);                                                                    \
    }
extern void g_d_a_sail_draw__15daSail_packet_cFv_orig(PPCContext* c), g_d_a_mant_draw__15daMant_packet_cFv_orig(PPCContext* c),
    g_d_a_majuu_flag_draw__21daMajuu_Flag_packet_cFv_orig(PPCContext* c), g_d_a_pirate_flag_draw__22daPirate_Flag_packet_cFv_orig(PPCContext* c),
    g_d_a_goal_flag_draw__16daGFlag_packet_cFv_orig(PPCContext* c), g_d_a_bwdg_draw__15daBwdg_packet_cFv_orig(PPCContext* c),
    g_d_a_obj_tapestry_draw__21daObjTapestryPacket_cFv_orig(PPCContext* c), g_draw__13daHo_packet_cFv_orig(PPCContext* c),
    g_draw__15dCloth_packet_cFv_orig(PPCContext* c);
PPC_NATIVE_LATE(d_a_sail_draw__15daSail_packet_cFv) CLOTH(d_a_sail_draw__15daSail_packet_cFv, ld8(p + 0x1C3A), 84, 0x3F0, 0xA4, 0xC74, 0x1454)
PPC_NATIVE_LATE(d_a_mant_draw__15daMant_packet_cFv) {
    if (tp_cape(c->r[3])) { g_d_a_mant_draw__15daMant_packet_cFv_orig(c); return; }
    CLOTH(d_a_mant_draw__15daMant_packet_cFv, ld8(p + 0x74), 81, 0x3CC, 0x78, 0x810, 0)
}
PPC_NATIVE_LATE(d_a_majuu_flag_draw__21daMajuu_Flag_packet_cFv) CLOTH(d_a_majuu_flag_draw__21daMajuu_Flag_packet_cFv, ld8(p + 0x79A), 21, 0xFC, 0xA0, 0x2A0, 0x4A0)
PPC_NATIVE_LATE(d_a_pirate_flag_draw__22daPirate_Flag_packet_cFv) CLOTH(d_a_pirate_flag_draw__22daPirate_Flag_packet_cFv, ld8(p + 0x87E), 25, 0x12C, 0x44, 0x29C, 0x4F4)
PPC_NATIVE_LATE(d_a_goal_flag_draw__16daGFlag_packet_cFv) CLOTH(d_a_goal_flag_draw__16daGFlag_packet_cFv, ld8(p + 0x1384), 45, 0x21C, 0x4C0, 0x8F8, 0xD30)
PPC_NATIVE_LATE(d_a_bwdg_draw__15daBwdg_packet_cFv) CLOTH(d_a_bwdg_draw__15daBwdg_packet_cFv, ld8(p + 0x10), 4225, 0xC60C, 0x48, 0x18C60, 0)
PPC_NATIVE_LATE(d_a_obj_tapestry_draw__21daObjTapestryPacket_cFv) CLOTH(d_a_obj_tapestry_draw__21daObjTapestryPacket_cFv, ld32(p + 0x1060), 48, 0x6C0, 0x10, 0x250, 0x490)
PPC_NATIVE_LATE(draw__13daHo_packet_cFv) CLOTH(draw__13daHo_packet_cFv, ld8(p + 0x18A2), 85, 0x3FC, 0xB4, 0x8AC, 0x10A4)
PPC_NATIVE_LATE(draw__15dCloth_packet_cFv) { /* the flags of the islands */
    uint32_t p = c->r[3];
    if (LIVE && good(p)) {
        uint32_t s = ld8(p + 0xF8) & 1, n = ld32(p + 0x10) * ld32(p + 0x14);
        if (n && n < 2000 && good(ld32(p + 0x28 + 4 * s))) {
            redraw_field(p, 0, 9, shot, REDRAW_MTX, p + 0xA8, 1, JUMP);
            sheet(p, s, (int)n, ld32(p + 0x28 + 4 * s), ld32(p + 0x30 + 4 * s), ld32(p + 0x38 + 4 * s));
        }
    }
    g_draw__15dCloth_packet_cFv_orig(c);
}

/* the trails of the sword and the boomerang: a history of places, the newest first, a few more at each step: those are
   not there yet in an image added */
static struct { uint32_t o, turn; int n; } trail[4];
static void trail_grows(uint32_t o, int n) {
    int k = 0;
    while (k < 3 && trail[k].o && trail[k].o != o) k++;
    trail[k].o = o, trail[k].turn = turn + 1, trail[k].n = n;
}
static void trail_shorter(uint32_t o, int ribbons) {
    if (!AGAIN || !good(o)) return;
    for (int k = 0; k < 4; k++) {
        if (trail[k].o != o || trail[k].turn != turn) continue;
        int skip = (int)lrintf((1 - now) * (float)trail[k].n), last = (int)ld32(o + 0x14);
        if (skip <= 0 || skip > 58) return;
        for (int r = 0; r < ribbons; r++) {
            uint8_t* p = ppc_host(o + (ribbons > 2 ? 0x24 : 0x34) + 0x2D0 * r);
            memmove(p, p + 12 * skip, 12 * (60 - skip));
        }
        st32(o + 0x14, (uint32_t)(last > skip ? last - skip : 0));
        return;
    }
}
extern void g_initSwBlur__13daPy_swBlur_cFPA4_fifi_orig(PPCContext* c), g_copySwBlur__13daPy_swBlur_cFPA4_fi_orig(PPCContext* c), g_draw__13daPy_swBlur_cFv_orig(PPCContext* c),
    g_initBlur__18daBoomerang_blur_cFPA4_fs_orig(PPCContext* c), g_copyBlur__18daBoomerang_blur_cFPA4_fs_orig(PPCContext* c), g_draw__18daBoomerang_blur_cFv_orig(PPCContext* c);
PPC_NATIVE_LATE(initSwBlur__13daPy_swBlur_cFPA4_fifi) {
    if (!ppc_redrawing && game()) trail_grows(c->r[3], 0);
    g_initSwBlur__13daPy_swBlur_cFPA4_fifi_orig(c);
}
PPC_NATIVE_LATE(copySwBlur__13daPy_swBlur_cFPA4_fi) {
    int n = game() ? abs((int)(c->r[5] - ld32(c->r[3] + 0x18))) : 0;
    if (!ppc_redrawing && game()) trail_grows(c->r[3], n > 60 ? 60 : n ? n : 10);
    g_copySwBlur__13daPy_swBlur_cFPA4_fi_orig(c);
}
PPC_NATIVE_LATE(draw__13daPy_swBlur_cFv) {
    trail_shorter(c->r[3], 2);
    g_draw__13daPy_swBlur_cFv_orig(c);
}
PPC_NATIVE_LATE(initBlur__18daBoomerang_blur_cFPA4_fs) {
    if (!ppc_redrawing && game()) trail_grows(c->r[3], 0);
    g_initBlur__18daBoomerang_blur_cFPA4_fs_orig(c);
}
PPC_NATIVE_LATE(copyBlur__18daBoomerang_blur_cFPA4_fs) {
    if (!ppc_redrawing && game()) trail_grows(c->r[3], 5);
    g_copyBlur__18daBoomerang_blur_cFPA4_fs_orig(c);
}
PPC_NATIVE_LATE(draw__18daBoomerang_blur_cFv) {
    trail_shorter(c->r[3], 4);
    g_draw__18daBoomerang_blur_cFv_orig(c);
}

/* the pools of light: their place is given in the call */
extern void g_set__18dDlst_alphaModel_cFUcPA4_fUc_orig(PPCContext* c);
PPC_NATIVE_LATE(set__18dDlst_alphaModel_cFUcPA4_fUc) {
    if (LIVE && good(c->r[5]))
        redraw_either(redraw_key(c->r[3], c->lr, redraw_nth(c->r[3], c->lr), 1), (c->r[4] & 0xFF) ^ shot, REDRAW_MTX, ppc_host(c->r[5]), 1, JUMP);
    g_set__18dDlst_alphaModel_cFUcPA4_fUc_orig(c);
}

/* what the camera of the step had in sight, an image added has too, and nothing else */
static struct { uint32_t actor, turn, seen; } sight[4096];
extern void g_fopAcM_cullingCheck__FP10fopAc_ac_c_orig(PPCContext* c);
PPC_NATIVE_LATE(fopAcM_cullingCheck__FP10fopAc_ac_c) {
    uint32_t a = c->r[3], i = a * 2654435761u >> 20;
    if (!LIVE) { g_fopAcM_cullingCheck__FP10fopAc_ac_c_orig(c); return; }
    for (int k = 0; k < 8; k++, i = (i + 1) & 4095) {
        if (sight[i].turn != turn) {
            if (ppc_redrawing) break;
            sight[i].actor = a, sight[i].turn = turn;
            g_fopAcM_cullingCheck__FP10fopAc_ac_c_orig(c);
            sight[i].seen = c->r[3];
            return;
        }
        if (sight[i].actor != a) continue;
        if (ppc_redrawing) { c->r[3] = sight[i].seen; return; }
        break;
    }
    g_fopAcM_cullingCheck__FP10fopAc_ac_c_orig(c);
}

/* ---- The 2D ---- */
extern void g_draw__7J2DPaneFffPC14J2DGrafContextb_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__7J2DPaneFffPC14J2DGrafContextb) {
    uint32_t p = c->r[3];
    if (LIVE && good(p) && ld8(p + 0xAA)) {
        uint32_t vt = ld32(p), n = redraw_nth(p, 7);
        int moved = redraw_field(p, n, 1, vt, REDRAW_F32, p + 0xC, 4, JUMP_2D);
        moved |= redraw_field(p, n, 2, vt ^ ld8(p + 0xA8), REDRAW_DEG, p + 0xA4, 1, 45);
        moved |= redraw_field(p, n, 3, vt, REDRAW_F32, p + 0x9C, 2, JUMP_2D);
        redraw_field(p, n, 4, vt, REDRAW_U8, p + 0xAC, 1, 64);
        if (vt == PICTURE_VT) redraw_field(p, n, 5, vt, REDRAW_U8, p + 0x104, 24, 64);
        else if (vt == TEXTBOX_VT) redraw_field(p, n, 5, vt, REDRAW_U8, p + 0xD0, 8, 64), redraw_field(p, n, 6, vt, REDRAW_F32, p + 0xD8, 6, 24);
        else if (vt == WINDOW_VT) redraw_field(p, n, 5, vt, REDRAW_F32, p + 0xE0, 4, JUMP_2D), redraw_field(p, n, 6, vt, REDRAW_U8, p + 0xF4, 24, 64);
        if (moved) { /* its matrix, made when the game moved it */
            PPCContext saved = *c;
            c->f[1].d = f_at(p + 0xC), c->f[2].d = f_at(p + 0x10);
            ppc_call_indirect(c, ld32(vt + 0x34));
            *c = saved;
        }
    }
    g_draw__7J2DPaneFffPC14J2DGrafContextb_orig(c);
}
/* a picture or a text drawn at a place given in the call */
static void placed(PPCContext* c, int n) {
    uint32_t p = c->r[3];
    if ((LIVE || (tp_game() && redraw_wanted())) && good(p)) redraw_arguments(c, redraw_key(p, c->lr, redraw_nth(p, c->lr), 14), ld32(p), 1, n, 24);
}
extern void g_draw__10J2DPictureFffffbbb_orig(PPCContext* c), g_draw__10J2DTextBoxFfff18J2DTextBoxHBinding_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__10J2DPictureFffffbbb) { placed(c, 4); g_draw__10J2DPictureFffffbbb_orig(c); }
PPC_NATIVE_LATE(draw__10J2DTextBoxFfff18J2DTextBoxHBinding) { placed(c, 2); g_draw__10J2DTextBoxFfff18J2DTextBoxHBinding_orig(c); }

/* the fades: each goes on as it is drawn */
void tww_fader(uint32_t f) { /* JUTFader::draw begins (jsystem_redraw.c) */
    if (LIVE && good(f)) redraw_field(f, 0, 1, 0, REDRAW_U8, f + 0xF, 1, 128);
}
static void less(uint32_t on, uint32_t rate, uint32_t speed) {
    if (AGAIN && ld8(on)) st32(rate, f2u(f_at(rate) - f_at(speed) * (1 - now)));
}
extern void g_calcFade__13mDoGph_gInf_cFv_orig(PPCContext* c), g_calcWipe__12dDlst_list_cFv_orig(PPCContext* c);
PPC_NATIVE_LATE(calcFade__13mDoGph_gInf_cFv) { less(FADE, FADE_RATE, FADE_SPEED); tp_fade(0); g_calcFade__13mDoGph_gInf_cFv_orig(c); }
PPC_NATIVE_LATE(calcWipe__12dDlst_list_cFv) { less(WIPE, WIPE_RATE, WIPE_SPEED); tp_fade(1); g_calcWipe__12dDlst_list_cFv_orig(c); }

/* ---- What an image added does not do again: sounds, pictures taken for later, what asks the GPU or the video ---- */
#define ONCE(name) { if (AGAIN) c->r[3] = 0; else g_##name##_orig(c); }
extern void g_seStart__11JAIZelBasicFUlP3VecUlScffffUc_orig(PPCContext* c), g_setAnimSound__11JAIZelAnimeFP3VecffUlSc_orig(PPCContext* c),
    g_getCameraInfo__11JAIZelBasicFP3VecPA4_fUl_orig(PPCContext* c), g_getCameraMapInfo__11JAIZelBasicFUl_orig(PPCContext* c),
    g_setCameraGroupInfo__11JAIZelBasicFUc_orig(PPCContext* c), g_setCameraPolygonPos__11JAIZelBasicFP3Vec_orig(PPCContext* c),
    g_peekData__13dDlst_peekZ_cFv_orig(PPCContext* c), g_setRenderMode__8JUTVideoFPC16_GXRenderModeObj_orig(PPCContext* c),
    g_endFrame__10JFWDisplayFv_orig(PPCContext* c), g_draw__16dDlst_snapShot_cFv_orig(PPCContext* c), g_draw__17dDlst_snapShot2_cFv_orig(PPCContext* c),
    g_Judge__12dSnap_packetFv_orig(PPCContext* c), g_draw__20dDlst_MENU_CAPTURE_cFv_orig(PPCContext* c);
PPC_NATIVE_LATE(seStart__11JAIZelBasicFUlP3VecUlScffffUc) ONCE(seStart__11JAIZelBasicFUlP3VecUlScffffUc)
PPC_NATIVE_LATE(setAnimSound__11JAIZelAnimeFP3VecffUlSc) ONCE(setAnimSound__11JAIZelAnimeFP3VecffUlSc)
PPC_NATIVE_LATE(getCameraInfo__11JAIZelBasicFP3VecPA4_fUl) ONCE(getCameraInfo__11JAIZelBasicFP3VecPA4_fUl)
PPC_NATIVE_LATE(getCameraMapInfo__11JAIZelBasicFUl) ONCE(getCameraMapInfo__11JAIZelBasicFUl)
PPC_NATIVE_LATE(setCameraGroupInfo__11JAIZelBasicFUc) ONCE(setCameraGroupInfo__11JAIZelBasicFUc)
PPC_NATIVE_LATE(setCameraPolygonPos__11JAIZelBasicFP3Vec) ONCE(setCameraPolygonPos__11JAIZelBasicFP3Vec)
PPC_NATIVE_LATE(peekData__13dDlst_peekZ_cFv) ONCE(peekData__13dDlst_peekZ_cFv)
PPC_NATIVE_LATE(setRenderMode__8JUTVideoFPC16_GXRenderModeObj) ONCE(setRenderMode__8JUTVideoFPC16_GXRenderModeObj)
PPC_NATIVE_LATE(endFrame__10JFWDisplayFv) ONCE(endFrame__10JFWDisplayFv)
PPC_NATIVE_LATE(draw__16dDlst_snapShot_cFv) { tp_capture(); ONCE(draw__16dDlst_snapShot_cFv) }
PPC_NATIVE_LATE(draw__17dDlst_snapShot2_cFv) ONCE(draw__17dDlst_snapShot2_cFv)
PPC_NATIVE_LATE(Judge__12dSnap_packetFv) ONCE(Judge__12dSnap_packetFv)
PPC_NATIVE_LATE(draw__20dDlst_MENU_CAPTURE_cFv) { /* 1: the picture behind the menu is being taken */
    if (ld8(c->r[3] + 4) == 1) tp_capture();
    if (!AGAIN || ld8(c->r[3] + 4) != 1) g_draw__20dDlst_MENU_CAPTURE_cFv_orig(c);
}

/* ---- The draw pass ---- */
extern void g_fpcDw_Handler__FPFPFPvPv_i_iPFPvPv_i_orig(PPCContext* c), g_fpcM_Draw__FPv_orig(PPCContext* c),
    g_checkDrawArea__20dStage_roomControl_cCFv_orig(PPCContext* c), g_dScnPly_Draw__FP13dScnPly_ply_c_orig(PPCContext* c),
    g_dScnName_Draw__FP10dScnName_c_orig(PPCContext* c), g_dScnOpen_Draw__FP10dScnOpen_c_orig(PPCContext* c), g_dScnTitle_Draw__FP11dScnTitle_c_orig(PPCContext* c);
PPC_NATIVE_LATE(fpcDw_Handler__FPFPFPvPv_i_iPFPvPv_i) {
    passed = depth = 0, marked = 0;
    g_fpcDw_Handler__FPFPFPvPv_i_iPFPvPv_i_orig(c);
}
PPC_NATIVE_LATE(fpcM_Draw__FPv) {
    if (!depth && passed++ < before && AGAIN) { c->r[3] = 1; return; } /* its lists are in the memory marked */
    depth++;
    g_fpcM_Draw__FPv_orig(c);
    depth--;
}
static uint32_t play; /* the scene marked in the middle of its pass */
PPC_NATIVE_LATE(checkDrawArea__20dStage_roomControl_cCFv) {
    if (depth == 1) mark(play);
    g_checkDrawArea__20dStage_roomControl_cCFv_orig(c);
}
PPC_NATIVE_LATE(dScnPly_Draw__FP13dScnPly_ply_c) {
    if (!AGAIN) { play = c->r[3]; g_dScnPly_Draw__FP13dScnPly_ply_c_orig(c); return; }
    /* what follows the mark */
    c->r[3] = PLAY + 0x3F34;
    call(c, "checkDrawArea__20dStage_roomControl_cCFv");
    call(c, "fopDwIt_Begin__Fv");
    for (uint32_t link = c->r[3]; good(link); link = c->r[3]) {
        c->r[3] = ld32(link + 0xC);
        ppc_call_indirect(c, DRAW);
        c->r[3] = link;
        call(c, "fopDwIt_Next__FP16create_tag_class");
    }
    call(c, "dMenu_flag__Fv");
    if (!(c->r[3] & 0xFF)) {
        static const char* const then[] = {"drawMagma__14dComIfG_play_cFv", "drawGrass__14dComIfG_play_cFv", "drawTree__14dComIfG_play_cFv",
                                           "drawWood__14dComIfG_play_cFv", "drawFlower__14dComIfG_play_cFv"};
        c->r[3] = ld32(ld32(INFO + 0x5AC4) + 8);
        call(c, "draw__18dPa_modelControl_cFv");
        for (int i = 0; i < 5; i++) c->r[3] = PLAY, call(c, then[i]);
        c->r[3] = INFO + 0x26A4;
        call(c, "Draw__4dCcSFv");
        c->r[3] = ATTENTION;
        call(c, "Draw__12dAttention_cFv");
        c->r[3] = 3;
        call(c, "mapBufferSendAGB__6dMap_cFi"); /* the small map's arrow, doors and chests */
    }
    c->r[3] = 1;
}
/* the other scenes move nothing as they draw */
PPC_NATIVE_LATE(dScnName_Draw__FP10dScnName_c) { mark(c->r[3]); g_dScnName_Draw__FP10dScnName_c_orig(c); }
PPC_NATIVE_LATE(dScnOpen_Draw__FP10dScnOpen_c) { mark(c->r[3]); g_dScnOpen_Draw__FP10dScnOpen_c_orig(c); }
PPC_NATIVE_LATE(dScnTitle_Draw__FP11dScnTitle_c) { mark(c->r[3]); g_dScnTitle_Draw__FP11dScnTitle_c_orig(c); }

/* ---- The Painter ---- */
static LONGLONG began, done; /* the picture before was copied; the last images were added */
static double rest;          /* from there to the next copy, in ticks */
extern void g_beginRender__10JFWDisplayFv_orig(PPCContext* c), g_mDoGph_Painter__Fv_orig(PPCContext* c);
int tww_begin(PPCContext* c) { /* JFWDisplay::beginRender (jsystem_redraw.c) */
    if (!game()) return 0;
    if (ppc_redrawing) { call(c, "preGX__10JFWDisplayFv"); return 1; } /* no wait, no copy */
    if (done) {
        double took = (double)(qpc() - done), most = 3 * rest + 1e4; /* one that loads something is no measure */
        rest += ((took < most ? took : most) - rest) * 0.1;
        done = 0;
    }
    g_beginRender__10JFWDisplayFv_orig(c);
    vi_shown_ahead = 0; /* when it had nothing to copy */
    began = qpc();
    return 1;
}
static void copy(PPCContext* c) { /* as prepareCopyDisp does */
    uint32_t d = ld32(DISPLAY);
    c->r[3] = d + 0xC, c->r[4] = ld32(d + 0x10);
    call(c, "GXSetCopyClear");
    c->r[3] = 1, c->r[4] = 3, c->r[5] = 1;
    call(c, "GXSetZMode");
    if (ld8(d + 0x28)) c->r[3] = 1, call(c, "GXSetAlphaUpdate");
    c->r[3] = vi_last_copy, c->r[4] = 1;
    call(c, "GXCopyDisp");
}
static void draw(PPCContext* c, float at) {
    now = at, passed = depth = 0;
    redraw_place_kept(at);
    uint32_t cam = camera();
    if (good(cam)) { /* the view, made again when the camera draws: what draws before it needs it too */
        c->r[3] = cam + 0x140, c->r[4] = cam + 0xD8, c->r[5] = cam + 0xE4, c->r[6] = cam + 0xF0, c->r[7] = (uint32_t)(int16_t)ld16(cam + 0xFC);
        call(c, "mDoMtx_lookAt__FPA4_fPC3VecPC3VecPC3Vecs");
        memmove(ppc_host(J3DSYS), ppc_host(cam + 0x140), 48);
    }
    c->r[3] = DRAW;
    call(c, "fpcM_DrawIterater__FPFPvPv_i");
    call(c, "mDoGph_AfterOfDraw__Fv");
    g_mDoGph_Painter__Fv_orig(c);
    copy(c);
}
PPC_NATIVE_LATE(mDoGph_Painter__Fv) {
    if (tp_painter(c)) return;
    g_mDoGph_Painter__Fv_orig(c);
    if (ppc_redrawing) return;
    uint32_t d = ld32(DISPLAY), step = marked && good(d) ? ld32(d + 0x24) : 0; /* in the console's clock */
    if (step && step <= 2000000u && !ld16(CAPTURE_STEP) && !ld8(BLUR)) {
        LARGE_INTEGER hz;
        QueryPerformanceFrequency(&hz);
        PPCContext saved = *c;
        vi_own_show = 1;
        copy(c);
        redraw_step_at(c, began, began + (LONGLONG)((double)step * (double)hz.QuadPart / 40500000.0), rest * 1.1, draw);
        vi_own_show = 0;
        vi_shown_ahead = 1; /* beginRender's copy only clears */
        *c = saved;
        done = qpc();
    }
    marked = 0;
}
