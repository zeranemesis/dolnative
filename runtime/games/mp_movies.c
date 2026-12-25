/* Metroid Prime 1 and 2 (PAL): the films of their endings are interlaced. Their player draws the lines of one field only, the
   other half stays black: a television showed that field alone, here the whole picture is on screen. The player's setup
   takes "every line" as its second argument (r4), what it passes for the other films. */
#include <string.h>
#include "../runtime.h"

static void every_line(PPCContext* c, const char* id) {
    if (!memcmp(ppc_host(0x80000000), id, 6)) c->r[4] = 1;
}
extern void g_fn_803472E4_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_803472E4) { every_line(c, "GM8P01"); g_fn_803472E4_orig(c); }
extern void g_fn_8031A698_orig(PPCContext* c);
PPC_NATIVE_LATE(fn_8031A698) { every_line(c, "G2MP01"); g_fn_8031A698_orig(c); }
