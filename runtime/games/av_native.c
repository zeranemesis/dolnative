/* Amusement Vision's engine (Super Monkey Ball 2, F-Zero GX) */
#include <string.h>
#include <dolphin/gx.h>
#include "../runtime.h"

/* Writes the cull mode, as the hardware numbers it, over genMode from the SDK's copy at __GXData + 0x204: the natives do not
   keep that copy, so the drawing lost its texture coordinates, colours and TEV stages (named by tools/os_names.py) */
PPC_NATIVE_LATE(AvSetHwCullMode) {
    const uint32_t last = c->r[3]; /* always sent: the game forgets its own copy elsewhere (F-Zero GX's menu scenery was culled) */
    /* that copy, read back once a model is drawn (stale, the clear before F-Zero GX's vehicles was culled), is at the
       r13 offset of the function's fourth instruction, lwz r0, d(r13); the function is where the call goes */
    const uint32_t bl = ld32(c->lr - 4), own = c->lr - 4 + (uint32_t)((int32_t)(bl << 6) >> 6 & ~3) + 12;
    if (bl >> 26 == 18 && ld16(own) == 0x800D) st32(c->r[13] + (uint32_t)(int16_t)ld16(own + 2), last);
    GXSetCullMode(last == 1 ? GX_CULL_BACK : last == 2 ? GX_CULL_FRONT : (GXCullMode)last);
}

/* F-Zero GX reads its vehicles (cardata.lz) through a page it maps: fn_80007924(virtual, real, size, ...), filled at its
   real address, then made read-only by fn_80007A0C(real, size, ...): copied then to where the virtual one is */
static uint32_t page_virtual, page_real;
extern void g_fn_80007924_orig(PPCContext* c), g_fn_80007A0C_orig(PPCContext* c);
static int fzero(void) { return !memcmp(ppc_host(0x80000000), "GFZ", 3); }
PPC_NATIVE_LATE(fn_80007924) {
    if (fzero() && c->r[3] >> 28 == 2) page_virtual = c->r[3], page_real = c->r[4];
    g_fn_80007924_orig(c);
}
PPC_NATIVE_LATE(fn_80007A0C) {
    if (fzero() && page_real && c->r[3] == page_real && c->r[4] <= 0x10000)
        memcpy(ppc_host(page_virtual), ppc_host(page_real), c->r[4]);
    g_fn_80007A0C_orig(c);
}
