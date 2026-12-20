/* Runs the translated display lists of the game's data (static_dl.h) in place of the lists themselves. */
#include <stdlib.h>
#include "static_dl.h"

static int same(const StaticDL* d, const u8* l) {
    uint32_t from = 0;
    for (uint32_t k = 0; k <= d->nread; k++) { /* the bytes between those read when it runs */
        uint32_t to = k < d->nread ? d->read[2 * k] : d->size;
        if (to > from && memcmp(l + from, d->bytes + from, to - from) != 0) return 0;
        if (k < d->nread) from = d->read[2 * k] + d->read[2 * k + 1];
    }
    return 1;
}

static bool run(const void* list, u32 size) {
    uint32_t guest = 0x80000000u | (uint32_t)((const uint8_t*)list - ppc_mem);
    for (unsigned i = 0; i < static_dl_count; i++) {
        const StaticDL* d = &static_dls[i];
        extern int ppc_rel_linked(unsigned module);
        uint32_t at = d->module ? (ppc_rel_linked(d->module) ? RB(d->module, d->section) + d->addr : 0) : d->addr;
        if (at != guest || size > d->size + 31) continue;
        const u8* l = list;
        if (!same(d, l)) {
            static int n;
            if (n++ < 8) {
                fprintf(stderr, "dl: list 0x%08X changed since the recompilation: read by the command processor; bytes", guest);
                for (uint32_t k = 0; k < d->size; k++)
                    if (l[k] != d->bytes[k]) fprintf(stderr, " %u:%02X>%02X", k, d->bytes[k], l[k]);
                fprintf(stderr, "\n");
            }
            return false;
        }
        if (!d->fn(l)) { /* its primitives were split for another vertex size than the game's format gives */
            static int n;
            if (n++ < 8) fprintf(stderr, "dl: list 0x%08X drawn with another vertex size: read by the command processor\n", guest);
            return false;
        }
        return true;
    }
    return false;
}

void static_dl_init(void) {
    extern void aurora_set_static_dl_hook(bool (*hook)(const void*, u32));
    if (static_dl_count && !getenv("DOLN_NO_STATIC_DL")) aurora_set_static_dl_hook(run);
}
