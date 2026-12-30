/* setjmp/longjmp of the C library: Metrowerks' (Melee's stages leave a search through a model that way) and SN Systems'
   (Call of Duty 2: Quake III's Com_Error and its scripts; translated as plain code, longjmp came back to its caller and
   the game went on into its own abort). Both names, two layouts of the buffer. */
#include "runtime.h"

/* SN's: buffer aligned on 8 bytes, r1, r2, r13 to r31, lr, cr, f14 to f31 one after the other */
static int is_sn(void) {
    static int sn = -1;
    if (sn < 0) sn = ld32(ppc_func_addr("__setjmp")) == 0x38630007u; /* addi r3,r3,7 */
    return sn;
}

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
    uint32_t j = c->r[3], b = (j + 7u) & ~7u;
    if (is_sn()) ppc_longjmp(c, j, c->r[4], ld32(b + 0x54), ld32(b), restore);
    else ppc_longjmp(c, j, c->r[4], ld32(j), ld32(j + 8), restore);
}
