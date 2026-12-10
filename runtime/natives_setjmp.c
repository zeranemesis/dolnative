/* setjmp/longjmp of Metrowerks' C library (Melee's stages leave a search through a model that way). */
#include "runtime.h"

extern void g___setjmp_orig(PPCContext* c);
PPC_NATIVE(__setjmp) {
    uint32_t j = c->r[3];
    ppc_setjmp_saved(j, c->lr, c->r[1]);
    g___setjmp_orig(c); /* the game's own saving of the registers */
}

extern void g___longjmp_orig(PPCContext* c);
static void restore(PPCContext* c, uint32_t j) { /* the game's own, whose last branch is then the host's longjmp */
    c->r[3] = j;
    g___longjmp_orig(c);
}

PPC_NATIVE(__longjmp) {
    uint32_t j = c->r[3];
    ppc_longjmp(c, j, c->r[4], ld32(j), ld32(j + 8), restore);
}
