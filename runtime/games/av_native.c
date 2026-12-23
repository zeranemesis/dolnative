/* Amusement Vision's engine (Super Monkey Ball 2, F-Zero GX) */
#include <string.h>
#include <dolphin/gx.h>
#include "../runtime.h"

/* Writes the cull mode, as the hardware numbers it, over genMode from the SDK's copy at __GXData + 0x204: the natives do not
   keep that copy, so the drawing lost its texture coordinates, colours and TEV stages (named by tools/os_names.py) */
PPC_NATIVE_LATE(AvSetHwCullMode) {
    static uint32_t last; /* the game's variable: the same mode twice is not sent again */
    if (c->r[3] == last) return;
    last = c->r[3];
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
