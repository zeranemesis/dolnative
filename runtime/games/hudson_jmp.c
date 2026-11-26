/* gcsetjmp/gclongjmp of Hudson's games (Mario Party 4-7): their process scheduler switches stacks with
   them. Buffer layout (game/jmp.h): lr, cr, sp, r2, pad, r13-r31, then f14-f31 and FPSCR as doubles. */
#include "../runtime.h"

#define J_LR 0x00
#define J_CR 0x04
#define J_SP 0x08
#define J_R2 0x0C
#define J_GPR 0x14  /* r13..r31 */
#define J_FPR 0x60  /* f14..f31, then fpscr */

PPC_NATIVE(gcsetjmp) {
    uint32_t j = c->r[3];
    st32(j + J_LR, c->lr);
    st32(j + J_CR, c->cr);
    st32(j + J_SP, c->r[1]);
    st32(j + J_R2, c->r[2]);
    for (int i = 13; i < 32; i++) st32(j + J_GPR + 4 * (i - 13), c->r[i]);
    for (int i = 14; i < 32; i++) st64(j + J_FPR + 8 * (i - 14), c->f[i].u);
    st64(j + J_FPR + 8 * 18, c->fpscr);
    ppc_setjmp_saved(j, c->lr, c->r[1]);
    c->r[3] = 0;
}

static void restore(PPCContext* c, uint32_t j) {
    c->lr = ld32(j + J_LR);
    c->cr = ld32(j + J_CR);
    c->r[1] = ld32(j + J_SP);
    c->r[2] = ld32(j + J_R2);
    for (int i = 13; i < 32; i++) c->r[i] = ld32(j + J_GPR + 4 * (i - 13));
    for (int i = 14; i < 32; i++) c->f[i].u = ld64(j + J_FPR + 8 * (i - 14));
    c->fpscr = (uint32_t)ld64(j + J_FPR + 8 * 18);
}

PPC_NATIVE(gclongjmp) {
    uint32_t j = c->r[3];
    ppc_longjmp(c, j, c->r[4], ld32(j + J_LR), ld32(j + J_SP), restore);
}
