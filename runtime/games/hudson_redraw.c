/* Images added in Hudson's Mario Party 4 to 7 (redraw.c), from Mario Party 4's structures: the others kept the same engine,
   some sizes changed. The main loop computes everything first (HuPrcCall), then draws from tables: cameras, lights, models (whose skeletons are posed at their animation's time while
   drawing), sprites and their groups, particles, the wipe. Those are placed between two steps and Hu3DExec draws again,
   without what advances to the next step at its end. */
#include <math.h>
#include <windows.h>
#include "../gx_bridge.h"
#include "../redraw.h"

extern uint32_t vi_retrace_count(void);
extern int vi_own_show;

enum { CAM, PROJ, SHADOW, FOG, GLIGHT, LLIGHT, MODEL, SPR, GRP, WIPE, SCROLL, TABLES };
static uint32_t size[TABLES] = {16 * 0x58, 4 * 0x98, 0x98, 0x10, 8 * 0x44, 32 * 0x44, 512 * 0x124, 384 * 0x64, 256 * 0x54, 0x4C, 16 * 0x6C};
static uint32_t at[TABLES], var_count, var_countf, var_global, var_buffer, fn_particle;
/* one model, sprite, group, particle; the fields of a shadow and of a particle after its size are this much further */
static uint32_t one_model = 0x124, one_spr = 0x64, one_grp = 0x54, one_part = 0x44, sh, pt;
static uint32_t ptr_model, ptr_spr; /* Mario Party 6 and 7: these two tables are allocated */
static uint32_t wipe_time = 0x30, wipe_type = 0x48;

/* The European Mario Party 5, 6 and 7: the tables in the order above, then the four variables, all read in their code */
static const struct { char id[8]; uint32_t at[TABLES + 4]; } later[] = {
    {"GP5P01", {0x80243830, 0x80243E24, 0x80244084, 0x80244A44, 0x80244AB4, 0x80244CD4, 0x8021D030, 0x80200E70, 0x8020AAB0, 0x8024C698, 0x80247B18,
                0x802A7584, 0x802A7580, 0x802A74CC, 0x802A7588}},
    {"GP6P01", {0x8027D530, 0x8027DEE4, 0x8027E144, 0x8027EB04, 0x8027EB74, 0x8027ED94, 0x802DDAA8, 0x802DD960, 0x80273FB0, 0x80286598, 0x80281BD8,
                0x802DD91C, 0x802DD918, 0x802DD85C, 0x802DD920}},
    {"GP7P01", {0x802ADAF0, 0x802AE4A4, 0x802AE704, 0x802AF0C4, 0x802AF474, 0x802AF694, 0x80315C70, 0x80315B00, 0x802A4570, 0x802B7F20, 0x802B24D8,
                0x80315ABC, 0x80315AB8, 0x803159FC, 0x80315AC0}},
};
static uint8_t* snap[3]; /* the tables as this step (0), the last (1) and the one before (2) began to draw them */
static uint32_t off[TABLES], whole;
static int steps; /* snapshots taken without a gap */

/* the particles of a model, as they were drawn: moved while drawing, by the hook of each game */
static struct { uint32_t data; int n, room; uint8_t* was[3]; int seen; } part[512];

static int ready(void) { /* 0: not a game whose tables are known */
    static int s = -1;
    if (s >= 0) return s;
    at[CAM] = ppc_var("Hu3DCamera"), at[PROJ] = ppc_var("Hu3DProjection"), at[SHADOW] = ppc_var("Hu3DShadowData");
    at[FOG] = ppc_var("FogData"), at[GLIGHT] = ppc_var("Hu3DGlobalLight"), at[LLIGHT] = ppc_var("Hu3DLocalLight");
    at[MODEL] = ppc_var("Hu3DData"), at[SPR] = ppc_var("HuSprData"), at[GRP] = ppc_var("HuSprGrpData");
    at[WIPE] = ppc_var("wipeData"), at[SCROLL] = ppc_var("Hu3DTexScrData");
    var_count = ppc_var("minimumVcount"), var_countf = ppc_var("minimumVcountf"), var_global = ppc_var("GlobalCounter");
    var_buffer = ppc_var("DemoCurrentBuffer"), fn_particle = ppc_func_addr("particleFunc");
    s = !memcmp(ppc_host(0x80000000), "GMP", 3);
    for (unsigned g = 0; g < sizeof later / sizeof *later; g++) {
        const uint32_t* a = later[g].at;
        if (memcmp(ppc_host(0x80000000), later[g].id, 6)) continue;
        memcpy(at, a, sizeof at);
        var_count = a[TABLES], var_countf = a[TABLES + 1], var_global = a[TABLES + 2], var_buffer = a[TABLES + 3];
        one_model = 0x134, one_grp = 0x5C, sh = 4, wipe_time = 0x28, wipe_type = 0x38;
        size[SHADOW] = 16 * 0x9C, size[WIPE] = 0x3C;
        if (g) ptr_model = at[MODEL], ptr_spr = at[SPR], one_spr = 0x7C, one_part = 0x48, pt = 4;
        size[MODEL] = 512 * one_model, size[SPR] = 400 * one_spr, size[GRP] = 256 * one_grp;
        s = 1;
    }
    s = s && var_count && var_countf && var_global && var_buffer && fn_particle;
    for (int i = 0; i < TABLES; i++) s = s && at[i], off[i] = whole, whole += size[i];
    for (int i = 0; i < 3 && s; i++) s = (snap[i] = calloc(1, whole)) != NULL;
    return s;
}

static int tables(void) { /* where they are: 0 before the game has allocated them */
    if (!ready()) return 0;
    if (ptr_model) at[MODEL] = ld32(ptr_model), at[SPR] = ld32(ptr_spr);
    return at[MODEL] >> 24 == 0x80 && at[SPR] >> 24 == 0x80;
}

static void call(PPCContext* c, const char* name) {
    uint32_t a = ppc_func_addr(name);
    if (a) ppc_call_indirect(c, a);
}

#define Z(t) (snap[2] + off[t] + k)
#define A(t) (snap[1] + off[t] + k)
#define B(t) (snap[0] + off[t] + k)
#define MOVE(t, o, n, lim, turn) redraw_move(at[t] + k + (o), Z(t) + (o), A(t) + (o), B(t) + (o), n, lim, turn, x)
#define SAME(t, o, n) (!memcmp(A(t) + (o), B(t) + (o), n))
static uint32_t be(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static double apart(const uint8_t* p, const uint8_t* q) {
    double s = 0;
    for (int i = 0; i < 3; i++) { double d = redraw_f(p + 4 * i) - redraw_f(q + 4 * i); s += d * d; }
    return sqrt(s);
}

/* An animation's time (HU3DMOTWORK: time, speed, start, end), carried on from the last step by its speed: over the loop's
   end too; as it is now when the game set it */
static void motion(uint32_t to, const uint8_t* a, const uint8_t* b, int paused, int back, int loop, float step, float x) {
    float ta = redraw_f(a), tb = redraw_f(b), go = paused ? 0 : redraw_f(a + 4) * step * (back ? -1 : 1);
    float from = redraw_f(b + 8), end = redraw_f(b + 12), eps = 0.01f + 0.01f * fabsf(go);
    if (fabsf(tb - (ta + go)) <= eps || (!loop && (tb == end || tb == from || tb == 0) && fabsf(tb - ta) <= fabsf(go))) {
        redraw_place(to, a, b, 1, 0, x);
    } else if (loop && ta + go >= end && fabsf(tb - (from + ta + go - end)) <= eps) {
        float t = ta + go * x;
        st32(to, f2u(t >= end ? from + t - end : t));
    }
}

static void models(float step, float x) {
    for (uint32_t k = 0; k < size[MODEL]; k += one_model) {
        const uint8_t *a = A(MODEL), *b = B(MODEL);
        uint32_t to = at[MODEL] + k;
        if (!be(b + 0xC4) || be(a + 0xC4) != be(b + 0xC4) || !SAME(MODEL, 0x48, 4)) continue; /* another model */
        if ((be(a + 0x50) | be(b + 0x50)) & 1) continue; /* hidden */
        MOVE(MODEL, 0xCC, 3, 60, 0);
        MOVE(MODEL, 0xD8, 3, 45, 360);
        MOVE(MODEL, 0xE4, 3, 0.5f, 0);
        if (redraw_goes(Z(MODEL) + 0xFC, a + 0xFC, b + 0xFC, 1, 60, 0) && redraw_goes(Z(MODEL) + 0x10C, a + 0x10C, b + 0x10C, 1, 60, 0) &&
            redraw_goes(Z(MODEL) + 0x11C, a + 0x11C, b + 0x11C, 1, 60, 0))
            redraw_mtx(to + 0xF0, a + 0xF0, b + 0xF0, x);
        uint32_t f = be(a + 0x54);
        if (be(b + 0x50) & 0x10) continue; /* a hook draws it: no skeleton */
        if (SAME(MODEL, 0x08, 2)) motion(to + 0x64, a + 0x64, b + 0x64, f & 2, f & 4, f & 1, step, x);
        if (SAME(MODEL, 0x0A, 2)) motion(to + 0x74, a + 0x74, b + 0x74, f & 0x400, f & 0x800, 0, step, x);
        if (SAME(MODEL, 0x0C, 2) && memcmp(b + 0x0C, "\xFF\xFF", 2)) {
            motion(to + 0x84, a + 0x84, b + 0x84, f & 0x10, f & 0x20, f & 8, step, x);
            if (redraw_f(b + 0x7C) > redraw_f(a + 0x7C)) redraw_place(to + 0x7C, a + 0x7C, b + 0x7C, 1, 0, x); /* from one animation to the other */
        }
        if (SAME(MODEL, 0x0E, 2)) motion(to + 0x94, a + 0x94, b + 0x94, f & 0x80, f & 0x100, f & 0x40, step, x);
        for (int i = 0; i < 4; i++)
            if (SAME(MODEL, 0x10 + 2 * i, 2) && fabsf(redraw_f(b + 0xA4 + 4 * i) - redraw_f(a + 0xA4 + 4 * i)) <=
                                                   fabsf(redraw_f(a + 0xB4 + 4 * i)) * step * 1.01f)
                redraw_place(to + 0xA4 + 4 * i, a + 0xA4 + 4 * i, b + 0xA4 + 4 * i, 1, 0, x);
    }
}

static void view(int t, uint32_t k, int fov, int planes, int pos, int target, int up, float x) {
    const uint8_t *z = Z(t), *a = A(t), *b = B(t);
    /* a cut: the place or the point looked at jumps, in proportion to the distance between them */
    float lim = (float)(0.15 * apart(b + pos, b + target)) + 1;
    if (!redraw_goes(z + pos, a + pos, b + pos, 3, lim, 0) || !redraw_goes(z + target, a + target, b + target, 3, lim, 0)) return;
    MOVE(t, pos, 3, lim, 0);
    MOVE(t, target, 3, lim, 0);
    MOVE(t, up, 3, 0.5f, 0);
    MOVE(t, fov, 1, 5, 0);
    MOVE(t, planes, 2, 1e9f, 0);
}

static void place(float x) {
    float step = u2f(ld32(var_countf));
    for (uint32_t k = 0; k < size[CAM]; k += 0x58)
        if (redraw_f(A(CAM)) != -1 && redraw_f(B(CAM)) != -1) {
            view(CAM, k, 0, 4, 0x14, 0x2C, 0x20, x);
            if (SAME(CAM, 0x38, 8)) MOVE(CAM, 0x40, 4, 40, 0);
        }
    for (uint32_t k = 0; k < size[PROJ]; k += 0x98)
        if (be(B(PROJ) + 4) && SAME(PROJ, 4, 4)) view(PROJ, k, 8, 0xC, 0x14, 0x20, 0x2C, x);
    for (uint32_t k = 0; k < size[SHADOW]; k += 0x9C) view(SHADOW, k, 8 + sh, 0xC + sh, 0x14 + sh, 0x20 + sh, 0x2C + sh, x);
    uint32_t k = 0;
    if (SAME(FOG, 0, 4)) redraw_place(at[FOG] + 4, A(FOG) + 4, B(FOG) + 4, 2, 0, x), redraw_color(at[FOG] + 12, A(FOG) + 12, B(FOG) + 12, 4, x);
    for (int t = GLIGHT; t <= LLIGHT; t++)
        for (k = 0; k < size[t]; k += 0x44)
            if (SAME(t, 0, 2) && memcmp(B(t), "\xFF\xFF", 2)) {
                MOVE(t, 0x1C, 3, 500, 0);
                MOVE(t, 0x28, 3, 0.5f, 0);
                redraw_color(at[t] + k + 0x40, A(t) + 0x40, B(t) + 0x40, 4, x);
            }
    models(step, x);
    for (k = 0; k < size[SPR]; k += one_spr) {
        if (!be(B(SPR) + 0x40) || !SAME(SPR, 0x40, 4) || ((A(SPR)[9] | B(SPR)[9]) & 4)) continue; /* another one, or hidden */
        MOVE(SPR, 0x14, 2, 24, 0);
        MOVE(SPR, 0x1C, 1, 45, 360);
        MOVE(SPR, 0x20, 2, 0.5f, 0);
        MOVE(SPR, 0x2C, 1, 0.3f, 0);
        redraw_color(at[SPR] + k, A(SPR), B(SPR), 3, x);
    }
    for (k = 0; k < size[GRP]; k += one_grp) {
        if (!SAME(GRP, 0, 2) || !SAME(GRP, 0x20, 4) || !(B(GRP)[0] | B(GRP)[1])) continue;
        MOVE(GRP, 4, 2, 24, 0);
        MOVE(GRP, 0xC, 1, 45, 360);
        MOVE(GRP, 0x10, 2, 0.5f, 0);
        MOVE(GRP, 0x18, 2, 24, 0);
    }
    k = 0;
    if (SAME(WIPE, wipe_type, 2) && redraw_f(B(WIPE) + wipe_time) > redraw_f(A(WIPE) + wipe_time))
        redraw_place(at[WIPE] + wipe_time, A(WIPE) + wipe_time, B(WIPE) + wipe_time, 1, 0, x);
    for (k = 0; k < size[SCROLL]; k += 0x6C)
        if (SAME(SCROLL, 2, 2) && memcmp(B(SCROLL) + 2, "\xFF\xFF", 2))
            for (int i = 0; i < 12; i++) /* a place in the texture turns round at 1 */
                redraw_place(at[SCROLL] + k + 0x3C + 4 * i, A(SCROLL) + 0x3C + 4 * i, B(SCROLL) + 0x3C + 4 * i, 1, i % 4 == 3 ? 1 : 0, x);
}

static uint32_t particles_of(uint32_t m) { /* the particle block of model m, 0 if it has none */
    uint32_t to = at[MODEL] + m * one_model, p = ld32(to + 0x120);
    return ld32(to + 0xC4) == fn_particle && (ld32(to + 0x50) & 0x10) && p >> 24 == 0x80 ? p : 0;
}

static void particles_drawn(void) {
    for (uint32_t m = 0; m < 512; m++) {
        uint32_t p = particles_of(m), data = p ? ld32(p + 0x48) : 0;
        int n = p ? (int16_t)ld16(p + 0x30) : 0;
        if (!data || n <= 0) { part[m].seen = 0; continue; }
        if (data != part[m].data || n != part[m].n) part[m].seen = 0;
        if (n > part[m].room) {
            for (int i = 0; i < 3; i++) part[m].was[i] = realloc(part[m].was[i], n * one_part);
            part[m].room = n;
        }
        part[m].data = data, part[m].n = n;
        uint8_t* oldest = part[m].was[2];
        part[m].was[2] = part[m].was[1], part[m].was[1] = part[m].was[0], part[m].was[0] = oldest;
        memcpy(oldest, ppc_host(data), n * one_part);
        part[m].seen++;
    }
}

static void particles(float x) {
    for (uint32_t m = 0; m < 512; m++) {
        if (!part[m].seen || !particles_of(m)) continue;
        uint32_t p = particles_of(m), data = part[m].data;
        memcpy(ppc_host(data), part[m].was[0], part[m].n * one_part);
        st32(p + 0x38, ld32(var_global)); /* its hook has already moved them */
        if (part[m].seen < 2) continue;
        for (int i = 0; i < part[m].n; i++) {
            const uint8_t *b = part[m].was[0] + i * one_part, *a = part[m].was[1] + i * one_part, *z = part[m].seen > 2 ? part[m].was[2] + i * one_part : a;
            uint32_t to = data + i * one_part;
            float sa = redraw_f(a + 0x2C), sb = redraw_f(b + 0x2C);
            if (!sa) { if (sb) st32(to + 0x2C, 0); continue; } /* born at this step */
            if (!sb) { memcpy(ppc_host(to), a, one_part); continue; } /* dead at this step: still there */
            if (!redraw_f(z + 0x2C)) z = a;
            if (!redraw_goes(z + 0x34 + pt, a + 0x34 + pt, b + 0x34 + pt, 3, 20 + 0.5f * sb, 0)) continue; /* its slot used again */
            redraw_place(to + 0x34 + pt, a + 0x34 + pt, b + 0x34 + pt, 3, 0, x);
            redraw_place(to + 0x2C, a + 0x2C, b + 0x2C, 1 + pt / 4, 0, x); /* its size: width and height from the sixth on */
            redraw_place(to + 0x30 + pt, a + 0x30 + pt, b + 0x30 + pt, 1, 6.2831853f, x);
            redraw_color(to + 0x40 + pt, a + 0x40 + pt, b + 0x40 + pt, 4, x);
        }
    }
}

extern void g_Hu3DExec_orig(PPCContext* c);
PPC_NATIVE_LATE(Hu3DExec) {
    if (!ppc_redrawing && redraw_wanted() && tables()) {
        uint8_t* oldest = snap[2];
        snap[2] = snap[1], snap[1] = snap[0], snap[0] = oldest;
        for (int i = 0; i < TABLES; i++) memcpy(oldest + off[i], ppc_host(at[i]), size[i]);
        steps++;
        redraw_mark();
    } else if (!ppc_redrawing) {
        steps = 0;
    }
    g_Hu3DExec_orig(c);
}

/* what goes on to the next step at the end of the drawing, and the sounds: once a step */
extern void g_Hu3DMotionNext_orig(PPCContext* c);
PPC_NATIVE_LATE(Hu3DMotionNext) { if (!ppc_redrawing) g_Hu3DMotionNext_orig(c); }
extern void g_HuSprFinish_orig(PPCContext* c);
PPC_NATIVE_LATE(HuSprFinish) { if (!ppc_redrawing) g_HuSprFinish_orig(c); }
extern void g_Hu3DAnimExec_orig(PPCContext* c);
PPC_NATIVE_LATE(Hu3DAnimExec) { if (!ppc_redrawing) g_Hu3DAnimExec_orig(c); }
extern void g_msmSePlay_orig(PPCContext* c);
PPC_NATIVE_LATE(msmSePlay) {
    if (ppc_redrawing) c->r[3] = (uint32_t)-1;
    else g_msmSePlay_orig(c);
}

static uint32_t buffer;
static void finish(PPCContext* c) { /* HuSysDoneRender's own, up to the copy */
    c->r[3] = 1, c->r[4] = 3, c->r[5] = 1;
    call(c, "GXSetZMode");
    c->r[3] = 1;
    call(c, "GXSetColorUpdate");
    call(c, "GXDrawDone");
    c->r[3] = buffer, c->r[4] = 1;
    call(c, "GXCopyDisp");
}
static void draw(PPCContext* c, float x) {
    place(x);
    particles(x);
    call(c, "HuSysBeforeRender");
    call(c, "Hu3DExec");
    call(c, "WipeExecAlways");
    call(c, "pfDrawFonts");
    finish(c);
}

extern void g_HuSysDoneRender_orig(PPCContext* c);
PPC_NATIVE_LATE(HuSysDoneRender) {
    if (!steps) { g_HuSysDoneRender_orig(c); return; }
    uint32_t shown = c->r[3];
    int fields = (int)ld32(var_count) > 1 ? (int)ld32(var_count) : 1;
    const uint8_t* wipe = snap[0] + off[WIPE];
    particles_drawn();
    buffer = ld32(var_buffer);
    vi_own_show = 1;
    finish(c);
    /* not while a fade from one picture to the other takes its picture: it would keep an added one */
    int takes = sh ? wipe[0x39] == 2 && (wipe[0x38] & 0x7F) && !redraw_f(wipe + 0x28) : wipe[0x48] == 1 && wipe[0x49] && !be(wipe + 8);
    if (steps >= 3 && !takes) redraw_step(c, shown, fields, 0, draw);
    vi_own_show = 0;
    while (vi_retrace_count() - shown < (uint32_t)(fields - 1)) call(c, "VIWaitForRetrace");
    call(c, "SwapBuffers");
}
