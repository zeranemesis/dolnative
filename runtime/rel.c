/* RELs at run time. The game loads a REL where its heap has room and links it with the SDK's OSLink,
   which stays translated (it only patches memory). Once it is linked, this records where each section
   landed, which the translated code reads through RB(module, section), and lets indirect calls into
   the REL find the translated function. */
#include "runtime.h"

uint32_t ppc_rel_bases[PPC_REL_MAX_MODULES * PPC_REL_MAX_SECTIONS];
static uint32_t loaded_header[PPC_REL_MAX_MODULES]; /* guest OSModuleInfo of each linked module, by translation index */

/* OSModuleInfo: id 0x00, numSections 0x0C, sectionInfoOffset 0x10 (an address once linked); OSModuleHeader
   adds bssSize 0x20. Section entries: offset (address once linked, bit 0 = code), size. */
static const PPCRelModule* identify(uint32_t m) {
    uint32_t id = ld32(m), nsec = ld32(m + 0x0C), info = ld32(m + 0x10), bss = ld32(m + 0x20), text = 0;
    for (uint32_t s = 0; s < nsec && !text; s++)
        if (ld32(info + 8 * s) & 1) text = ld32(info + 8 * s + 4);
    for (unsigned i = 0; i < ppc_rel_module_count; i++) {
        const PPCRelModule* r = &ppc_rel_modules[i];
        if (r->id == id && r->text_size == text && r->bss_size == bss) return r;
    }
    return NULL;
}

extern void g_OSLink_orig(PPCContext* c);
extern void g_OSLinkFixed_orig(PPCContext* c);
extern void g_OSUnlink_orig(PPCContext* c);

static void linked(PPCContext* c, uint32_t m);

/* OSLink(module, bss) and OSLinkFixed(module, bss) (later SDKs, TP) */
PPC_NATIVE(OSLink) {
    uint32_t m = c->r[3];
    g_OSLink_orig(c);
    linked(c, m);
}
PPC_NATIVE(OSLinkFixed) {
    uint32_t m = c->r[3];
    g_OSLinkFixed_orig(c);
    linked(c, m);
}

static void linked(PPCContext* c, uint32_t m) {
    if (!c->r[3]) return;
    const PPCRelModule* r = identify(m);
    if (!r) ppc_fatal(c, m, "the game linked a REL that was not translated");
    uint32_t nsec = ld32(m + 0x0C), info = ld32(m + 0x10);
    for (uint32_t s = 0; s < nsec && s < PPC_REL_MAX_SECTIONS; s++)
        RB(r->index, s) = ld32(info + 8 * s) & ~1u;
    loaded_header[r->index] = m;
    extern void vi_rel_linked(const char* name);
    vi_rel_linked(r->name);
    fprintf(stderr, "dolnative: REL %s linked at 0x%08X\n", r->name, RB(r->index, 1));
}

PPC_NATIVE(OSUnlink) {
    extern void ppc_icache_invalidate(void);
    uint32_t m = c->r[3];
    g_OSUnlink_orig(c);
    for (unsigned i = 0; i < PPC_REL_MAX_MODULES; i++)
        if (loaded_header[i] == m) {
            loaded_header[i] = 0;
            memset(&RB(i, 0), 0, PPC_REL_MAX_SECTIONS * sizeof(uint32_t));
        }
    ppc_icache_invalidate();
}

/* Where the code at a guest address was translated, or 0 if it is in no linked REL. */
uint32_t ppc_rel_virtual(uint32_t addr) {
    for (unsigned i = 0; i < ppc_rel_section_count; i++) {
        const PPCRelSection* s = &ppc_rel_sections[i];
        uint32_t base = RB(s->module, s->section);
        if (base && loaded_header[s->module] && addr - base < s->size) return s->vbase + (addr - base);
    }
    return 0;
}
