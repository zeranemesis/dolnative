/* Kirby Air Ride (Europe): the HUD of a race is drawn in 3D, so Aurora leaves it in the 4:3 middle in widescreen. Its
   panels are made by five functions alike, each with a root joint of its own, moved here out to its side.
   shortcut: placed when the race sets its HUD up, so changing the shape during one shows at the next */
#include <string.h>
#include "../runtime.h"
extern float vi_wide_k(void);

static void to_side(PPCContext* c, uint32_t from) {
    if (memcmp(ppc_host(0x80000000), "GKYP", 4)) return;
    uint32_t joint = ld32(c->r[3] + 0x28), u;
    float wider = 1 / vi_wide_k(), x;
    if (joint < 0x80000000u || joint >= 0x81800000u) return;
    u = ld32(joint + 0x38); /* its x */
    memcpy(&x, &u, 4);
    if (x != 0) x *= wider; /* split screen: the root is at its player's place */
    else switch (from) {    /* one player: at 0, the panel in place under it; half the 4:3 picture is 29.5 wide there */
        case 0x8011BC20: case 0x8011D4C0: case 0x8011CEB0: x = -29.5f * (wider - 1); break; /* rank, the left panels */
        case 0x8011C4EC: case 0x8011A1A0: case 0x8011977C: x = 29.5f * (wider - 1); break;  /* laps, speed, its outline */
    }
    memcpy(&u, &x, 4);
    st32(joint + 0x38, u);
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
