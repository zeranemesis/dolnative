/* Kirby Air Ride (Europe): the HUD of a race is drawn in 3D, so Aurora leaves it in the 4:3 middle in widescreen. Its
   panels are made by five functions alike, each with a root joint of its own, moved here out to its side. */
#include <math.h>
#include <string.h>
#include "../runtime.h"
extern float vi_wide_k(void);
extern int vi_kirby;

enum { SPREAD, LEFT, RIGHT };
static struct { uint32_t joint; int how; float game, now; } panel[48]; /* its x as the game set it, and as moved */
static int panels;
static float shape = 1;     /* the picture's width over the 4:3 one's */

static int valid(uint32_t p) { return p >= 0x80000000u && p < 0x817FFF00u; }
static float get(uint32_t a) { uint32_t u = ld32(a); float x; memcpy(&x, &u, 4); return x; }
static void put(uint32_t a, float x) { uint32_t u; memcpy(&u, &x, 4); st32(a, u); }
static void dirty(uint32_t joint, int depth) { /* its matrix and its children's are to be made again */
    for (; valid(joint); joint = depth ? ld32(joint + 8) : 0) {
        st32(joint + 0x14, ld32(joint + 0x14) | 0x40);
        if (depth < 8) dirty(ld32(joint + 0x10), depth + 1);
    }
}
static void place(int i) {
    const uint32_t a = panel[i].joint + 0x38;
    const float x = panel[i].game, side = 29.5f * (shape - 1); /* half the 4:3 picture is 29.5 wide there */
    panel[i].now = panel[i].how == LEFT ? x - side : panel[i].how == RIGHT ? x + side : x * shape;
    put(a, panel[i].now);
}
static void add(uint32_t joint, int how) {
    int i;
    for (i = 0; i < panels && panel[i].joint != joint; i++) {}
    if (i == 48) { /* those freed since, or moved by the game, leave their places */
        for (i = 0; i < panels; i++)
            if (get(panel[i].joint + 0x38) != panel[i].now) panel[i--] = panel[--panels];
        if (i == 48) i = 47;
    }
    if (i == panels) panels++;
    panel[i].joint = joint, panel[i].how = how, panel[i].game = get(joint + 0x38);
    place(i);
}
/* at every image: the shape may change during a race */
void kirby_ride_shape(int racing) {
    const float wider = 1 / vi_wide_k();
    if (!racing) panels = 0;
    if (wider == shape) return;
    shape = wider;
    for (int i = 0; i < panels; i++) {
        if (get(panel[i].joint + 0x38) != panel[i].now) { panel[i--] = panel[--panels]; continue; } /* freed since, or moved by the game */
        place(i), dirty(panel[i].joint, 0);
    }
}
static uint32_t row[6]; /* the others' scores, on the left: the function that makes them places them after */
static int rows;
static void to_side(PPCContext* c, uint32_t from) {
    if (vi_kirby != 1) return;
    const uint32_t joint = ld32(c->r[3] + 0x28);
    if (!valid(joint)) return;
    shape = 1 / vi_wide_k();
    if (fabsf(get(joint + 0x38)) > 2) add(joint, SPREAD); /* split screen: the root is at its player's place */
    else switch (from) {                                  /* one player: near 0, the panel in place under it */
        case 0x8011BC20: case 0x8011D4C0: case 0x8011CEB0: case 0x80127840: /* rank, the left panels, P1 */
        case 0x80131768: case 0x801322C4: case 0x8012CD60: add(joint, LEFT); break; /* a stadium's, the city's */
        case 0x8011C4EC: case 0x8011A1A0: case 0x8011977C: case 0x801209D4: /* laps, speed, its outline, health */
        case 0x8012D300: case 0x8012E2B4: case 0x8012FAE8: add(joint, RIGHT); break; /* a stadium's score */
        case 0x8012D31C: case 0x8012D3A0: case 0x8012E2D0: case 0x8012E354: case 0x8012FB04: case 0x8012FB88:
            if (rows < 6) row[rows++] = joint;
            break;
    }
}
static void place_rows(void) {
    while (rows) add(row[--rows], LEFT);
}
/* (written out: the recompiler looks for these names) */
extern void g_fn_80115F38_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_80115F38) { uint32_t from = c->lr; g_fn_80115F38_orig(c); to_side(c, from); }
extern void g_fn_80115FD8_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_80115FD8) { uint32_t from = c->lr; g_fn_80115FD8_orig(c); to_side(c, from); }
extern void g_fn_80116060_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_80116060) { uint32_t from = c->lr; g_fn_80116060_orig(c); to_side(c, from); }
extern void g_fn_80116190_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_80116190) { uint32_t from = c->lr; g_fn_80116190_orig(c); to_side(c, from); }
extern void g_fn_80116300_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_80116300) { uint32_t from = c->lr; g_fn_80116300_orig(c); to_side(c, from); }
extern void g_fn_8012D268_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8012D268) { g_fn_8012D268_orig(c); place_rows(); }
extern void g_fn_8012E21C_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8012E21C) { g_fn_8012E21C_orig(c); place_rows(); }
extern void g_fn_8012FA34_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8012FA34) { g_fn_8012FA34_orig(c); place_rows(); }
/* the copied ability, by the speed: made apart, again at each new one */
static uint32_t ability;
extern void g_fn_80116580_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_80116580) {
    if (vi_kirby == 1 && c->lr == 0x8011B250) ability = ld32(c->r[3] + 0x28);
    g_fn_80116580_orig(c);
}
extern void g_fn_8011AFDC_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8011AFDC) {
    ability = 0;
    g_fn_8011AFDC_orig(c);
    if (!valid(ability)) return;
    shape = 1 / vi_wide_k();
    add(ability, fabsf(get(ability + 0x38)) > 2 ? SPREAD : RIGHT), dirty(ability, 0);
}
