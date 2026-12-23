/* Mario Superstar Baseball's films (HVQM4): the decoder puts each sound record in a ring 0.28 s long, a few milliseconds
   behind what the sound interrupt reads. When there is no room yet it compares two pointers it never reads again: the
   console, always on time, does not get there; here the sound comes in blocks from the PC and the game stopped for good.
   The record's own data is read just before (fn_800AF9B4): wait there for the room, or for the film to be stopped. */
#include <string.h>
#include "../runtime.h"

extern void g_fn_800AF9B4_orig(PPCContext* c);

PPC_NATIVE_LATE(fn_800AF9B4) {
    const uint32_t lr = c->lr, film = c->r[30], bytes = c->r[27] * 4;
    g_fn_800AF9B4_orig(c);
    if (lr != 0x800AF51Cu || !c->r[3] || memcmp(ppc_host(0x80000000), "GYQE", 4)) return;
    const uint32_t ok = c->r[3];
    while (ld8(film + 442) != 4) {
        const uint32_t read = ld32(film + 344), end = ld32(film + 348), write = ld32(film + 352);
        uint32_t next = write + bytes;
        if (next >= end) next -= end - read;
        if (write >= read || next < read) break;
        ppc_spin(c);
    }
    c->r[3] = ok;
}
