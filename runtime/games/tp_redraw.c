/* Images added between two steps (redraw.c) for The Legend of Zelda: Twilight Princess (GZ2P01).

   One function draws the whole picture, the Painter, from the lists the turn before left: it waits, copies the last
   picture, draws. The mark is taken as it begins, the images are added as it returns: the same function draws them from
   the same lists, with the camera, the skeletons, the particles and the rest placed in between. Most of what it draws
   joins its place to the camera itself; what the lists already hold as seen from the camera (round shadows, grass,
   flowers) is brought back to the world, placed there, then seen from the camera placed.
   Offsets and addresses were read in the game's code. The functions other games
   share with it have their natives in tww_redraw.c and jsystem_redraw.c, which call those here. */
#include <math.h>
#include <windows.h>
#include "../gx_bridge.h"
#include "../redraw.h"

extern LONGLONG qpc(void);
extern int vi_own_show, vi_shown_ahead;
extern uint32_t vi_last_copy;
/* jsystem_redraw.c: the same library, a little younger */
extern void jsystem_step(int on, uint32_t picture, uint32_t window, uint32_t textbox);
extern void jsystem_model(uint32_t m), jsystem_particles(uint32_t mgr, uint32_t flat);

enum { /* GZ2P01 */
    INFO = 0x80408160, ENV = 0x8042EA14, DISPLAY = 0x80453188, JPA_MGR = 0x80452E60, SHADOWS = 0x8040E320,
    BLUR = 0x80452BA4, FADE = 0x80452BA6, FADE_RATE = 0x80452B9C, FADE_SPEED = 0x80452BA0, WIPE = 0x80452E90, WIPE_RATE = 0x80452E94, WIPE_SPEED = 0x80452E98,
};
#define JUMP 300.0f
#define JUMP_2D 60.0f
#define ANY 1e9f

int tp_game(void) {
    static int s = -1;
    if (s < 0) s = !memcmp(ppc_host(0x80000000), "GZ2P01", 6);
    return s;
}
static int good(uint32_t a) { return a >= 0x80003000u && a < 0x81800000u && !(a & 3); }
static float f_at(uint32_t a) { return u2f(ld32(a)); }
static void call(PPCContext* c, const char* name) {
    uint32_t a = ppc_func_addr(name);
    if (a) ppc_call_indirect(c, a);
}
static int marked, alone; /* alone: this picture takes no other with it (a capture, a film) */
static uint32_t shot, turn, cam;
static float now;
#define AGAIN (ppc_redrawing && tp_game())
#define LIVE (marked || AGAIN)
#define NOTED (tp_game() && !ppc_redrawing && redraw_wanted())

/* ---- What the lists were made of, since the last picture ---- */
typedef struct { uint32_t (*at)[2]; int n, room; } List;
static List models, shadows, ropes;
static uint32_t grass, flowers, in_stack;
static void add(List* l, uint32_t a, uint32_t b) {
    if (l->n == l->room) l->at = realloc(l->at, (l->room = l->room * 2 + 64) * sizeof *l->at);
    l->at[l->n][0] = a, l->at[l->n++][1] = b;
}
void tp_model(uint32_t m) { if (NOTED && good(m)) add(&models, m, 0); } /* J3DModel::viewCalc (sms_redraw.c) */

extern void g_set__20dDlst_shadowSimple_cFP4cXyzffP4cXyzsfP9_GXTexObj_orig(PPCContext* c);
PPC_NATIVE_LATE(set__20dDlst_shadowSimple_cFP4cXyzffP4cXyzsfP9_GXTexObj) { /* named by where the shadow's owner keeps its place */
    if (NOTED) add(&shadows, c->r[3], c->r[4] > c->r[1] && c->r[4] < c->r[1] + 0x4000 ? ++in_stack : c->r[4]);
    g_set__20dDlst_shadowSimple_cFP4cXyzffP4cXyzsfP9_GXTexObj_orig(c);
}
extern void g_d_a_grass_update__15dGrass_packet_cFv_orig(PPCContext* c), g_d_a_grass_update__16dFlower_packet_cFv_orig(PPCContext* c);
PPC_NATIVE_LATE(d_a_grass_update__15dGrass_packet_cFv) {
    if (NOTED) grass = c->r[3];
    g_d_a_grass_update__15dGrass_packet_cFv_orig(c);
}
PPC_NATIVE_LATE(d_a_grass_update__16dFlower_packet_cFv) {
    if (NOTED) flowers = c->r[3];
    g_d_a_grass_update__16dFlower_packet_cFv_orig(c);
}
extern void g_update__19mDoExt_3DlineMat0_cFiR8_GXColorP12dKy_tevstr_c_orig(PPCContext* c), g_update__19mDoExt_3DlineMat0_cFifR8_GXColorUsP12dKy_tevstr_c_orig(PPCContext* c), g_update__19mDoExt_3DlineMat1_cFiR8_GXColorP12dKy_tevstr_c_orig(PPCContext* c), g_update__19mDoExt_3DlineMat1_cFifR8_GXColorUsP12dKy_tevstr_c_orig(PPCContext* c);
#define ROPE(name, first)                                \
    {                                                    \
        if (NOTED && good(c->r[3])) add(&ropes, c->r[3], first); \
        g_##name##_orig(c);                              \
    }
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat0_cFiR8_GXColorP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat0_cFiR8_GXColorP12dKy_tevstr_c, 16)
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat0_cFifR8_GXColorUsP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat0_cFifR8_GXColorUsP12dKy_tevstr_c, 16)
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat1_cFiR8_GXColorP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat1_cFiR8_GXColorP12dKy_tevstr_c, 48)
PPC_NATIVE_LATE(update__19mDoExt_3DlineMat1_cFifR8_GXColorUsP12dKy_tevstr_c) ROPE(update__19mDoExt_3DlineMat1_cFifR8_GXColorUsP12dKy_tevstr_c, 48)

/* ---- Under a name of ours: put back at once, some through the camera ---- */
typedef struct { uint64_t key; uint32_t at, bytes; int seen; uint8_t world[48]; } Put;
static Put* puts_at;
static int put_n, put_room;
static Put* later(void) {
    if (put_n == put_room) puts_at = realloc(puts_at, (put_room = put_room * 2 + 256) * sizeof *puts_at);
    return &puts_at[put_n++];
}
static void join(const float a[12], const float b[12], float r[12]) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) r[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + (j == 3 ? a[4 * i + 3] : 0);
}
static void load(const uint8_t* p, float m[12]) { for (int i = 0; i < 12; i++) m[i] = redraw_f(p + 4 * i); }
static void keep_seen(uint64_t key, uint32_t tag, uint32_t at) {
    float back[12], m[12], w[12];
    Put* p = later();
    load(ppc_host(cam + 0x170), back), load(ppc_host(at), m), join(back, m, w);
    for (int i = 0; i < 12; i++) {
        uint32_t v = __builtin_bswap32(f2u(w[i]));
        memcpy(p->world + 4 * i, &v, 4);
    }
    p->key = key, p->at = at, p->seen = 1;
    redraw_note(key, tag, REDRAW_MTX, p->world, 1, JUMP);
}
static void keep_named(uint64_t key, uint32_t tag, uint32_t at, int n, float lim) {
    if (!good(at) || n <= 0 || n > 0x4000) return;
    Put* p = later();
    p->key = key, p->at = at, p->seen = 0;
    redraw_note(key, tag, REDRAW_F32, ppc_host(at), n, lim);
}
static void put_all(void) {
    float view[12], m[12], w[12];
    load(ppc_host(cam + 0x140), view);
    for (int i = 0; i < put_n; i++) {
        const Put* p = &puts_at[i];
        if (!p->seen) { redraw_put(p->key, ppc_host(p->at)); continue; }
        uint8_t world[48];
        memcpy(world, p->world, 48);
        redraw_put(p->key, world);
        load(world, w), join(view, w, m);
        for (int j = 0; j < 12; j++) st32(p->at + 4 * j, f2u(m[j]));
    }
}

/* ---- Kept at the mark ---- */
static uint32_t camera(void) { return ld8(INFO + 0x5D44) ? ld32(INFO + 0x5D74 + 56 * (int8_t)ld8(INFO + 0x5D70)) : 0; }
static void keep_camera(void) {
    static uint8_t was[2][24];
    static uint32_t cuts;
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
    redraw_keep(cam + 0xB68, shot, REDRAW_F32, 1, ANY); /* the black bars' height */
}
static void place_camera(PPCContext* c) { /* as camera_draw and view_setup do */
    c->r[3] = cam + 0x100;
    c->f[1].d = f_at(cam + 0xD0), c->f[2].d = f_at(cam + 0xD4), c->f[3].d = f_at(cam + 0xC8), c->f[4].d = f_at(cam + 0xCC);
    call(c, "C_MTXPerspective");
    c->r[3] = cam + 0x140, c->r[4] = cam + 0xD8, c->r[5] = cam + 0xE4, c->r[6] = cam + 0xF0, c->r[7] = (uint32_t)(int16_t)ld16(cam + 0xFC);
    call(c, "mDoMtx_lookAt__FPA4_fPC3VecPC3VecPC3Vecs");
    c->r[3] = cam + 0x140, c->r[4] = cam + 0x170;
    call(c, "PSMTXInverse");
    c->r[3] = cam + 0x100, c->r[4] = cam + 0x140, c->r[5] = cam + 0x1A0;
    call(c, "mDoMtx_concatProjView__FPA4_CfPA4_CfPA4_f");
    memmove(ppc_host(cam + 0x1E0), ppc_host(cam + 0x140), 48);
    for (int i = 0; i < 3; i++) st32(cam + 0x1EC + 16 * i, 0);
    int bars = (int)f_at(cam + 0xB68);
    uint32_t window = INFO + 0x5D48 + 44 * (int8_t)ld8(INFO + 0x5D78 + 56 * (int8_t)ld8(INFO + 0x5D70));
    st32(window + 28, f2u((float)bars)), st32(window + 36, f2u((float)(448 - 2 * bars)));
}
/* drops, flakes, clouds: each has a state, a place (some: an offset, and the point it counts from), others */
static void keep_air(uint32_t p, uint32_t n, uint32_t stride, uint32_t state, uint32_t place, int floats, uint32_t other, int others) {
    for (uint32_t i = 0; good(p) && i < n && i < 2000; i++) {
        uint32_t o = p + i * stride, tag = ld8(o + state) ^ shot;
        redraw_keep(o + place, tag, REDRAW_F32, floats, 150);
        if (others) redraw_keep(o + other, tag, REDRAW_F32, others, 64);
    }
}
static void keep_world(void) {
    uint32_t p = ld32(ENV + 0xE74);
    if (good(p) && ld8(ENV + 0xE70)) redraw_keep(p + 16, shot, REDRAW_F32, 3, ANY), redraw_keep(p + 92, shot, REDRAW_F32, 2, 1), redraw_keep(p + 104, shot, REDRAW_F32, 1, 1);
    redraw_keep(ENV + 0x1094, shot, REDRAW_F32, 3, ANY); /* the moon */
    if (good(p = ld32(ENV + 0xE78))) redraw_keep(p + 36, shot ^ ld8(p + 158), REDRAW_F32, 24, ANY); /* the sun's flare */
    if (good(p = ld32(ENV + 0xED0)) && ld8(ENV + 0xEC4)) keep_air(p, 100, 44, 32, 36, 3, 64, 2);              /* clouds */
    if (good(p = ld32(ENV + 0xE84)) && ld8(ENV + 0xE7C)) keep_air(p, ld16(p + 14032), 56, 24, 28, 6, 64, 1); /* rain */
    if (good(p = ld32(ENV + 0xE94))) keep_air(p, ld16(p + 28040), 56, 20, 24, 6, 64, 2);                      /* snow */
    if (good(p = ld32(ENV + 0xEB0)) && ld8(ENV + 0xEA8)) keep_air(p, ld16(p + 24044), 80, 32, 36, 6, 96, 1); /* pollen */
    if (good(p = ld32(ENV + 0xEC0))) keep_air(p, ld32(p + 20), 56, 24, 28, 6, 72, 2);                         /* clouds' shadows */
    if (good(p = ld32(ENV + 0xF28))) keep_air(p + 20, 2000, 48, 0, 4, 6, 36, 3);                              /* scents */
    if (good(p = ld32(ENV + 0x104C)) && ld8(ENV + 0x1048)) keep_air(p, ld32(p + 16), 72, 24, 28, 6, 84, 1);  /* mud */
    if (good(p = ld32(ENV + 0x1058))) keep_air(p + 28, ld32(ENV + 0x1054), 68, 0, 4, 6, 36, 1);              /* the twilight's */
}
static void keep_lists(void) {
    for (int i = 0; i < models.n; i++) jsystem_model(models.at[i][0]);
    if (cam)
        for (int i = 0; i < shadows.n; i++) {
            uint32_t s = shadows.at[i][0], who = shadows.at[i][1], n = redraw_nth(who, 21);
            keep_seen(redraw_key(who, 21, n, 1), shot, s + 8);
            keep_seen(redraw_key(who, 21, n, 2), shot, s + 56);
            redraw_keep(s, who ^ shot, REDRAW_U8, 1, 64);
        }
    for (int i = 0; i < ropes.n; i++) {
        uint32_t o = ropes.at[i][0], a = o + ropes.at[i][1], n = ld16(a + 4), set = ld8(a + 6) & 1, line = ld32(a + 8);
        for (uint32_t k = 0; good(line) && k < ld16(a) && k < 256; k++, line += 32)
            keep_named(redraw_key(line, 22, 0, 1), o ^ n ^ shot, ld32(line + 8 + 4 * set), (int)(6 * n), JUMP * sqrtf(2.0f * (float)n));
    }
    if (cam && good(grass))
        for (uint32_t i = 0, a = grass + 20; i < 1500; i++, a += 76) /* a blade out of sight kept an old view */
            if (ld8(a) == 2 && !(ld8(a + 1) & 2)) keep_seen(redraw_key(a, 23, 0, 1), shot ^ ld8(a + 2), a + 24);
    if (cam && good(flowers))
        for (uint32_t i = 0, a = flowers + 20; i < 1000; i++, a += 72)
            if ((ld8(a) & 6) == 2) keep_seen(redraw_key(a, 24, 0, 1), shot ^ ld8(a + 1), a + 20);
    models.n = shadows.n = ropes.n = 0, grass = flowers = in_stack = 0;
}

/* ---- Placed as it is drawn ---- */
#define FIELD(p, n, what, tag, kind, at, count, lim) redraw_field(p, n, what, tag, kind, at, count, lim)
extern void g_draw__6dMdl_cFv_orig(PPCContext* c), g_draw__Q29daAlink_c14hsChainShape_cFv_orig(PPCContext* c), g_draw__14daAlink_blur_cFv_orig(PPCContext* c),
    g_copyBlur__14daAlink_blur_cFPC4cXyzPC4cXyzPC4cXyz_orig(PPCContext* c), g_draw__18daPy_sightPacket_cFv_orig(PPCContext* c), g_draw__20daAlink_lockCursor_cFv_orig(PPCContext* c),
    g_draw__16dSelect_cursor_cFv_orig(PPCContext* c), g_draw__18dDlst_effectLine_cFv_orig(PPCContext* c), g_d_a_obj_flag2_draw__11FlagCloth_cFv_orig(PPCContext* c),
    g_d_a_obj_flag3_draw__12FlagCloth2_cFv_orig(PPCContext* c), g_d_a_obj_fchain_draw__19daObjFchain_shape_cFv_orig(PPCContext* c),
    g_d_a_obj_wchain_draw__19daObjWchain_shape_cFv_orig(PPCContext* c), g_d_a_movie_player_draw__16daMP_Dlst_base_cFv_orig(PPCContext* c);
PPC_NATIVE_LATE(draw__6dMdl_cFv) { /* the same model at many places */
    uint32_t o = LIVE && good(c->r[3]) ? ld32(c->r[3] + 28) : 0;
    for (int i = 0; good(o) && i < 1000; i++, o = ld32(o + 48)) FIELD(o, 0, 1, shot, REDRAW_MTX, o, 1, JUMP);
    g_draw__6dMdl_cFv_orig(c);
}
PPC_NATIVE_LATE(draw__Q29daAlink_c14hsChainShape_cFv) {
    uint32_t a = LIVE && good(c->r[3]) ? ld32(c->r[3] + 12) : 0;
    if (good(a)) {
        uint32_t ball = ld16(a + 12252) == 0x42, tag = shot ^ ball, n = redraw_nth(a, 25);
        if (ball && good(ld32(a + 14400)) && good(ld32(a + 14404))) {
            FIELD(a, n, 1, tag, REDRAW_F32, ld32(a + 14400), 306, JUMP * 10);
            FIELD(a, n, 2, tag, REDRAW_ANGLE, ld32(a + 14404), 306, 0x4000);
        }
        for (uint32_t i = 0; i < 4; i++) {
            static const uint16_t end[] = {14304, 14316, 14340, 14352};
            FIELD(a, n, 3 + i, tag, REDRAW_F32, a + end[i], 3, JUMP);
        }
    }
    g_draw__Q29daAlink_c14hsChainShape_cFv_orig(c);
}
PPC_NATIVE_LATE(d_a_obj_fchain_draw__19daObjFchain_shape_cFv) {
    uint32_t a = LIVE && good(c->r[3]) ? ld32(c->r[3] + 12) : 0;
    if (good(a)) FIELD(a, 0, 1, shot, REDRAW_F32, a + 1684, 66, JUMP * 4), FIELD(a, 0, 2, shot, REDRAW_ANGLE, a + 2212, 66, 0x4000);
    g_d_a_obj_fchain_draw__19daObjFchain_shape_cFv_orig(c);
}
PPC_NATIVE_LATE(d_a_obj_wchain_draw__19daObjWchain_shape_cFv) {
    uint32_t a = LIVE && good(c->r[3]) ? c->r[3] - 1400 : 0;
    if (good(a)) FIELD(a, 0, 1, shot, REDRAW_F32, a + 1428, 48, JUMP * 4), FIELD(a, 0, 2, shot, REDRAW_ANGLE, a + 1812, 48, 0x4000), FIELD(a, 0, 3, shot, REDRAW_F32, a + 1964, 4, JUMP);
    g_d_a_obj_wchain_draw__19daObjWchain_shape_cFv_orig(c);
}
PPC_NATIVE_LATE(d_a_obj_flag2_draw__11FlagCloth_cFv) {
    if (LIVE && good(c->r[3])) FIELD(c->r[3], redraw_nth(c->r[3], 26), 1, shot, REDRAW_F32, c->r[3] + 1344, 63, 460);
    g_d_a_obj_flag2_draw__11FlagCloth_cFv_orig(c);
}
PPC_NATIVE_LATE(d_a_obj_flag3_draw__12FlagCloth2_cFv) {
    if (LIVE && good(c->r[3])) FIELD(c->r[3], redraw_nth(c->r[3], 26), 1, shot, REDRAW_F32, c->r[3] + 1344, 108, 600);
    g_d_a_obj_flag3_draw__12FlagCloth2_cFv_orig(c);
}
int tp_cape(uint32_t p) { /* daMant_packet_c::draw begins (tww_redraw.c) */
    if (!tp_game()) return 0;
    if (!LIVE || !good(p)) return 1;
    if (AGAIN && cam) memmove(ppc_host(p + 16), ppc_host(cam + 0x140), 48), memmove(ppc_host(p + 64), ppc_host(cam + 0x140), 48);
    FIELD(p, redraw_nth(p, 27), 1, shot, REDRAW_F32, p + 120 + (ld8(p + 116) & 1) * 2028, 507, 1300);
    return 1;
}
static uint32_t blur, grown; /* the sword's trail, the turn it got its last ten points */
PPC_NATIVE_LATE(copyBlur__14daAlink_blur_cFPC4cXyzPC4cXyzPC4cXyz) {
    if (NOTED) blur = c->r[3], grown = turn + 1;
    g_copyBlur__14daAlink_blur_cFPC4cXyzPC4cXyzPC4cXyz_orig(c);
}
PPC_NATIVE_LATE(draw__14daAlink_blur_cFv) { /* the newest first: those that are not there yet are left out */
    uint32_t b = c->r[3];
    int skip = (int)lrintf((1 - now) * 10), n = AGAIN && good(b) ? (int)ld32(b + 20) : 0;
    if (b == blur && grown == turn && n > skip && n < 60 && skip > 0) {
        for (uint32_t at = b + 56; at <= b + 776; at += 720) memmove(ppc_host(at), ppc_host(at + 12 * (uint32_t)skip), 12 * (size_t)(60 - skip));
        st32(b + 20, (uint32_t)(n - skip));
    }
    g_draw__14daAlink_blur_cFv_orig(c);
}
#define SCREEN(name, at, count)                                                                                       \
    {                                                                                                                 \
        uint32_t p = c->r[3];                                                                                         \
        if (LIVE && good(p)) FIELD(p, redraw_nth(p, 28), 1, 0, REDRAW_F32, p + (at), count, JUMP_2D);                 \
        g_##name##_orig(c);                                                                                           \
    }
PPC_NATIVE_LATE(draw__18daPy_sightPacket_cFv) SCREEN(draw__18daPy_sightPacket_cFv, 20, 12)
PPC_NATIVE_LATE(draw__20daAlink_lockCursor_cFv) SCREEN(draw__20daAlink_lockCursor_cFv, 52, 2)
PPC_NATIVE_LATE(draw__16dSelect_cursor_cFv) SCREEN(draw__16dSelect_cursor_cFv, 88, 2)
PPC_NATIVE_LATE(draw__18dDlst_effectLine_cFv) { /* drawn at random around a point */
    if (LIVE && good(c->r[3])) FIELD(c->r[3], 0, 1, shot, REDRAW_F32, c->r[3] + 16, 3, JUMP);
    g_draw__18dDlst_effectLine_cFv_orig(c);
}
PPC_NATIVE_LATE(d_a_movie_player_draw__16daMP_Dlst_base_cFv) { /* a film has its own rate, and another thread */
    if (tp_game()) alone = 1;
    if (!AGAIN) g_d_a_movie_player_draw__16daMP_Dlst_base_cFv_orig(c);
}
void tp_capture(void) { if (tp_game()) alone = 1; } /* the picture is being taken for later (tww_redraw.c) */

/* the sounds a draw starts */
extern void g_seStart__7Z2SeMgrF10JAISoundIDPC3VecUlScffffUc_orig(PPCContext* c), g_seStartLevel__7Z2SeMgrF10JAISoundIDPC3VecUlScffffUc_orig(PPCContext* c);
PPC_NATIVE_LATE(seStart__7Z2SeMgrF10JAISoundIDPC3VecUlScffffUc) { if (AGAIN) c->r[3] = 0; else g_seStart__7Z2SeMgrF10JAISoundIDPC3VecUlScffffUc_orig(c); }
PPC_NATIVE_LATE(seStartLevel__7Z2SeMgrF10JAISoundIDPC3VecUlScffffUc) { if (AGAIN) c->r[3] = 0; else g_seStartLevel__7Z2SeMgrF10JAISoundIDPC3VecUlScffffUc_orig(c); }

/* the fades go on as they are drawn */
void tp_fade(int wipe) { /* calcFade, calcWipe begin (tww_redraw.c) */
    uint32_t on = wipe ? WIPE : FADE, rate = wipe ? WIPE_RATE : FADE_RATE, speed = wipe ? WIPE_SPEED : FADE_SPEED;
    if (AGAIN && ld8(on)) st32(rate, f2u(f_at(rate) - f_at(speed) * (1 - now)));
}
void tp_fader(uint32_t f) { if (LIVE && good(f)) FIELD(f, 0, 1, 0, REDRAW_U8, f + 0xF, 1, 128); } /* JUTFader::draw begins (jsystem_redraw.c) */

/* ---- The Painter ---- */
static LONGLONG began, done;
static double rest;
extern void g_beginRender__10JFWDisplayFv_orig(PPCContext* c), g_mDoGph_Painter__Fv_orig(PPCContext* c);
int tp_begin(PPCContext* c) { /* JFWDisplay::beginRender (jsystem_redraw.c) */
    if (!tp_game()) return 0;
    if (ppc_redrawing) { /* no wait, no copy */
        uint32_t d = c->r[3];
        st8(d + 0x40, 1);
        call(c, "clearEfb__10JFWDisplayFv");
        c->r[3] = d;
        call(c, "preGX__10JFWDisplayFv");
        return 1;
    }
    if (done) {
        double took = (double)(qpc() - done), most = 3 * rest + 1e4; /* one that loads something is no measure */
        rest += ((took < most ? took : most) - rest) * 0.1;
        done = 0;
    }
    g_beginRender__10JFWDisplayFv_orig(c);
    vi_shown_ahead = 0;
    began = qpc();
    return 1;
}
static void copy(PPCContext* c) { /* as prepareCopyDisp does */
    uint32_t d = ld32(DISPLAY);
    c->r[3] = d + 8, c->r[4] = ld32(d + 12);
    call(c, "GXSetCopyClear");
    c->r[3] = 1, c->r[4] = 3, c->r[5] = 1;
    call(c, "GXSetZMode");
    if (ld8(d + 0x24)) c->r[3] = 1, call(c, "GXSetAlphaUpdate");
    c->r[3] = vi_last_copy, c->r[4] = 1;
    call(c, "GXCopyDisp");
}
static void draw(PPCContext* c, float at) {
    now = at;
    redraw_place_kept(at);
    if (cam) place_camera(c);
    put_all();
    g_mDoGph_Painter__Fv_orig(c);
    copy(c);
}
static void mark(void) {
    static uint32_t last;
    uint32_t d = ld32(DISPLAY);
    marked = alone = put_n = 0;
    /* paced by the clock (a film is not); not a picture blurred with the one before it */
    if (redraw_wanted() && good(d) && ld32(d + 0x20) && ld32(d + 0x20) <= 2000000u && !ld8(BLUR) && !ld8(ENV + 0x12FA) && good(vi_last_copy)) {
        marked = 1, turn++;
        redraw_mark();
        cam = camera();
        if (!good(cam)) cam = 0, shot = 0;
        if (cam != last) redraw_forget(), last = cam; /* another scene */
        jsystem_step(1, 0x8030780Cu, 0x80303BF4u, 0x80309610u);
        if (cam) keep_camera();
        jsystem_particles(ld32(JPA_MGR), 14);
        keep_world();
        keep_lists();
    } else {
        jsystem_step(0, 0, 0, 0);
        models.n = shadows.n = ropes.n = 0, grass = flowers = in_stack = 0;
    }
}
int tp_painter(PPCContext* c) { /* mDoGph_Painter (tww_redraw.c) */
    if (!tp_game()) return 0;
    if (ppc_redrawing) { g_mDoGph_Painter__Fv_orig(c); return 1; }
    mark();
    g_mDoGph_Painter__Fv_orig(c);
    uint32_t d = ld32(DISPLAY), step = marked && !alone && good(d) && ld8(d + 0x40) ? ld32(d + 0x20) : 0; /* in the console's clock */
    if (step && step <= 2000000u) {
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
    return 1;
}
