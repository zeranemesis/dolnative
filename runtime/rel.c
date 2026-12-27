/* RELs at run time. The game loads a REL where its heap has room and links it with the SDK's OSLink,
   which stays translated (it only patches memory). Once it is linked, this records where each section
   landed, which the translated code reads through RB(module, section), and lets indirect calls into
   the REL find the translated function. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "runtime.h"

uint32_t ppc_rel_bases[PPC_REL_MAX_MODULES * PPC_REL_MAX_SECTIONS];
static uint32_t loaded_header[PPC_REL_MAX_MODULES]; /* guest OSModuleInfo of each linked module, by translation index */

/* Camelot loads a raw section base, not an OSModuleInfo header. */
static unsigned char camelot_base[PPC_REL_MAX_MODULES];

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
static void unknown_module(uint32_t m);

/* OSLink(module, bss) and OSLinkFixed(module, bss) (later SDKs, TP) */
PPC_NATIVE(OSLink) {
    uint32_t m = c->r[3];
    unknown_module(m);
    g_OSLink_orig(c);
    linked(c, m);
}
PPC_NATIVE(OSLinkFixed) {
    uint32_t m = c->r[3];
    unknown_module(m);
    g_OSLinkFixed_orig(c);
    linked(c, m);
}

/* A module the game made itself before linking it, so not on the disc as a REL (F-Zero GX deciphers its main one out
   of enemy_line/line__.bin): saved as it is before OSLink, as rels\<id>-<text size>.rel next to the executable, for
   the launcher to translate it and start the game again (exit code DOLN_EXIT_NEW_MODULE). */
#define DOLN_EXIT_NEW_MODULE 3
static void unknown_module(uint32_t m) {
    uint32_t id = ld32(m), nsec = ld32(m + 0x0C), info = ld32(m + 0x10), text = 0, end = 0;
    /* no REL translated: a game whose modules are all packed (Mario Superstar Baseball), its header tells it from
       a twin of OSLink (Luigi's Mansion's sound): the section table right after a version 1 to 3 header */
    if (!ppc_rel_module_count && (ld32(m + 0x1C) - 1 > 2 || info < 0x40 || info > 0x4C)) return;
    if (info >= 0x80000000u || nsec - 1 >= PPC_REL_MAX_SECTIONS) return; /* linked already, or no REL */
    for (uint32_t s = 0; s < nsec; s++) {
        uint32_t off = ld32(m + info + 8 * s), size = ld32(m + info + 8 * s + 4);
        if ((off & 1) && !text) text = size;
        if (off & ~1u && (off & ~1u) + size > end) end = (off & ~1u) + size;
    }
    for (unsigned i = 0; i < ppc_rel_module_count; i++)
        if (ppc_rel_modules[i].id == id && ppc_rel_modules[i].text_size == text && ppc_rel_modules[i].bss_size == ld32(m + 0x20))
            return;
    /* the file's end: its sections, the import table and each import's relocations, up to R_DOLPHIN_END (203) */
    uint32_t imp = ld32(m + 0x28), imp_size = ld32(m + 0x2C);
    if (imp + imp_size > end) end = imp + imp_size;
    for (uint32_t k = 0; k < imp_size / 8; k++) {
        uint32_t r = ld32(m + imp + 8 * k + 4);
        while (r < 0x01000000u && ld8(m + r + 2) != 203) r += 8;
        if (r + 8 > end) end = r + 8;
    }
    char path[MAX_PATH], name[64];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof path);
    char* slash = n ? strrchr(path, *DIR_SEP) : NULL;
    if (!slash || end > 0x01000000u) return;
    strcpy(slash + 1, "rels");
    CreateDirectoryA(path, NULL);
    snprintf(name, sizeof name, DIR_SEP "%u-%u.rel", id, text);
    strncat(path, name, sizeof path - strlen(path) - 1);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return; /* saved before and still not translated: no loop */
    FILE* f = fopen(path, "wb");
    if (!f) return;
    for (uint32_t i = 0; i < end; i++) fputc(ld8(m + i), f);
    fclose(f);
    fprintf(stderr, "dolnative: the game made module %u itself (%u bytes): saved in %s, to be translated\n", id, end, path);
    fflush(stderr);
    ExitProcess(DOLN_EXIT_NEW_MODULE);
}

static void linked(PPCContext* c, uint32_t m) {
    if (getenv("DOLN_TRACE_REL")) fprintf(stderr, "dolnative: OSLink 0x%08X id %u -> %u\n", m, ld32(m), c->r[3]);
    if (!c->r[3] || !ppc_rel_module_count) return; /* no REL: not OSLink but a twin (Luigi's Mansion's sound) */
    const PPCRelModule* r = identify(m);
    if (!r) {
        fprintf(stderr, "dolnative: REL id %u, text %u\n", ld32(m), ld32(ld32(m + 0x10) + 12));
        ppc_fatal(c, m, "the game linked a REL that was not translated");
    }
    uint32_t nsec = ld32(m + 0x0C), info = ld32(m + 0x10);
    for (uint32_t s = 0; s < nsec && s < PPC_REL_MAX_SECTIONS; s++)
        RB(r->index, s) = ld32(info + 8 * s) & ~1u;
    camelot_base[r->index] = 0;
    loaded_header[r->index] = m;
    extern void vi_rel_linked(const char* name);
    vi_rel_linked(r->name);
    fprintf(stderr, "dolnative: REL %s linked at 0x%08X\n", r->name, m);
}

/* A module just unlinked: on the console its code stays in memory until something overwrites it, and a kill hook the
   game runs after OSUnlink (MP4-7 leaving a board or minigame: HuPrcEnd, KillMB, mbClose, MBKill) still works there */
static uint32_t stale_base[PPC_REL_MAX_MODULES * PPC_REL_MAX_SECTIONS], stale_hash[PPC_REL_MAX_MODULES * PPC_REL_MAX_SECTIONS];
static uint32_t stale_when[PPC_REL_MAX_MODULES], unlinks; /* the order they left in */
static uint32_t head_hash(uint32_t at) {
    uint32_t h = 0x811C9DC5u;
    for (uint32_t i = 0; i < 32; i++) h = (h ^ ld8(at + i)) * 0x01000193u;
    return h;
}

PPC_NATIVE(OSUnlink) {
    extern void ppc_icache_invalidate(void);
    uint32_t m = c->r[3];
    for (unsigned i = 0; i < PPC_REL_MAX_MODULES; i++)
        if (loaded_header[i] == m) {
            stale_when[i] = ++unlinks;
            for (unsigned s = 0; s < PPC_REL_MAX_SECTIONS; s++) {
                stale_base[i * PPC_REL_MAX_SECTIONS + s] = RB(i, s);
                stale_hash[i * PPC_REL_MAX_SECTIONS + s] = RB(i, s) ? head_hash(RB(i, s)) : 0;
            }
        }
    g_OSUnlink_orig(c);
    for (unsigned i = 0; i < PPC_REL_MAX_MODULES; i++)
        if (loaded_header[i] == m) loaded_header[i] = 0; /* RB kept: code that unlinked its own module goes on
                                                            running there (Super Monkey Ball leaving the menus) */
    ppc_icache_invalidate();
}

int ppc_rel_linked(unsigned module) { return loaded_header[module] != 0; }

/* The translated function of code at addr in an unlinked module whose code is still there, or 0; *module its index. The
   last to leave: 20 of Sonic Adventure 2's stages, all loaded at one address, start with the same code, and the end of
   one looked for its functions in an earlier one */
uint32_t ppc_rel_stale(uint32_t addr, unsigned* module) {
    uint32_t found = 0, when = 0;
    for (unsigned i = 0; i < ppc_rel_section_count; i++) {
        const PPCRelSection* s = &ppc_rel_sections[i];
        const unsigned k = s->module * PPC_REL_MAX_SECTIONS + s->section;
        const uint32_t base = stale_base[k];
        if (!base || loaded_header[s->module] || addr - base >= s->size) continue;
        if (head_hash(base) != stale_hash[k]) { stale_base[k] = 0; continue; } /* overwritten since */
        if (stale_when[s->module] <= when) continue;
        when = stale_when[s->module];
        *module = s->module;
        found = s->vbase + (addr - base);
    }
    return found;
}

/* Runs fn with the unlinked module's section bases back for the time of the call (its data is still there too) */
void ppc_rel_stale_call(PPCContext* ctx, void (*fn)(PPCContext*), unsigned module) {
    uint32_t saved[PPC_REL_MAX_SECTIONS];
    memcpy(saved, &RB(module, 0), sizeof saved);
    memcpy(&RB(module, 0), &stale_base[module * PPC_REL_MAX_SECTIONS], sizeof saved);
    fn(ctx);
    if (!loaded_header[module]) memcpy(&RB(module, 0), saved, sizeof saved); /* unless linked again meanwhile */
}

/* An ELF program at a fixed address (tools/cvm.py: each of Sonic CD's levels), `fixed` with its low bit set: the one
   whose code is in memory, looked up again once the game has invalidated the instruction cache after loading one */
static const PPCRelModule* program;
static int program_known, programs;
static const PPCRelModule* program_loaded(void) {
    if (program_known) return program;
    program_known = 1;
    program = NULL;
    for (unsigned k = 0; k < ppc_rel_module_count && !program; k++) {
        const PPCRelModule* r = &ppc_rel_modules[k];
        if (!(r->fixed & 1)) continue;
        programs = 1;
        uint32_t h = 0x811C9DC5u;
        for (uint32_t i = r->text_size / 4 / 8; i < r->text_size / 4; i++) h = (h ^ ld32((r->fixed & ~1u) + 4 * i)) * 0x01000193u;
        if (h == r->id) program = r;
    }
    if (program) fprintf(stderr, "dolnative: program %s\n", program->name);
    return program;
}

PPC_NATIVE_LATE(ICInvalidateRange) {
    extern void ppc_icache_invalidate(void);
    (void)c;
    program_known = 0;
    if (programs) ppc_icache_invalidate();
}

/* Where the code at a guest address was translated, or 0 if it is in no linked REL. */
int ppc_rel_overlay_hit; /* the last ppc_rel_virtual found an overlay: not to be cached */
uint32_t ppc_rel_virtual(uint32_t addr) {
    const PPCRelModule* p = program_loaded();
    if (p && addr - (p->fixed & ~1u) < p->text_size) return p->bss_size + (addr - (p->fixed & ~1u));
    /* Camelot's overlays share one address (Tennis: four at 0x80400000): the one whose first 32 bytes are there now */
    for (unsigned k = 0; k < ppc_rel_module_count; k++) {
        const PPCRelModule* r = &ppc_rel_modules[k];
        if (!r->fixed || r->fixed & 1 || addr - r->fixed >= r->text_size) continue;
        uint32_t h = 0x811C9DC5u;
        for (uint32_t i = 0; i < 32; i++) h = (h ^ ld8(r->fixed + i)) * 0x01000193u;
        if (h == r->id) { ppc_rel_overlay_hit = 1; return r->bss_size + (addr - r->fixed); }
    }
    for (unsigned i = 0; i < ppc_rel_section_count; i++) {
        const PPCRelSection* s = &ppc_rel_sections[i];
        uint32_t base = RB(s->module, s->section);
        if (base && loaded_header[s->module] && addr - base < s->size) return s->vbase + (addr - base);
    }
    return 0;
}

/* For a call that found no function: where each linked module's sections are (dolnative debugging) */
void ppc_rel_dump(uint32_t addr) {
    for (unsigned i = 0; i < PPC_REL_MAX_MODULES; i++) {
        if (!loaded_header[i] || camelot_base[i]) continue;
        uint32_t m = loaded_header[i], nsec = ld32(m + 0x0C), info = ld32(m + 0x10);
        for (uint32_t s = 0; s < nsec && s < PPC_REL_MAX_SECTIONS; s++)
            if (ld32(info + 8 * s + 4))
                fprintf(stderr, "dolnative: module %u (header 0x%08X) section %u at 0x%08X size 0x%X%s\n", i, m, s,
                        ld32(info + 8 * s) & ~1u, ld32(info + 8 * s + 4), ld32(info + 8 * s) & 1 ? " code" : "");
    }
    for (unsigned i = 0; i < ppc_rel_section_count; i++)
        if (loaded_header[ppc_rel_sections[i].module])
            fprintf(stderr, "dolnative: translated section %u of module %u, size 0x%X, base 0x%08X\n", ppc_rel_sections[i].section,
                    ppc_rel_sections[i].module, ppc_rel_sections[i].size, RB(ppc_rel_sections[i].module, ppc_rel_sections[i].section));
    fprintf(stderr, "dolnative: (looking for 0x%08X)\n", addr);
}

/* Camelot's modules (Mario Power Tennis, tools/camelot.py): the game relocates them itself, with a table
   {type << 24 | offset, value} ended by type 0xFF. CamelotRelocate(state): state+0 the table, +8 the module's
   address. The module is known by the table's FNV-1a hash; its size and the virtual address of its data section 1
   came in text_size and bss_size, so each code section sits at the same distance from the load address. */
extern void g_CamelotRelocate_orig(PPCContext* c);
PPC_NATIVE(CamelotRelocate) {
    /* the table may come in pieces (a module streamed from the disc, Tennis's A/P/A): [table, end) each time, the
       game's function returning -1 until the piece holding the 0xFF that ends it */
    static uint32_t run_base, run_h;
    static int running, run_code;
    uint32_t st = c->r[3], table = ld32(st), end = ld32(st + 4), base = ld32(st + 8);
    uint32_t h = running && run_base == base ? run_h : 0x811C9DC5u;
    int code = running && run_base == base ? run_code : 0;
    for (uint32_t p = table; p < end && ld8(p) != 0xFF; p += 8) {
        code |= (ld8(p) & ~4) == 1; /* a REL24: code */
        for (int k = 0; k < 8; k++) h = (h ^ ld8(p + k)) * 0x01000193u;
    }
    g_CamelotRelocate_orig(c);
    running = c->r[3] == 0xFFFFFFFFu;
    if (running) {
        run_base = base, run_h = h, run_code = code;
        return;
    }
    const PPCRelModule* r = NULL;
    for (unsigned i = 0; i < ppc_rel_module_count && !r; i++)
        if (ppc_rel_modules[i].id == h && ppc_rel_modules[i].bss_size) r = &ppc_rel_modules[i];
    if (!r) { /* data the game relocates (models): nothing translated */
        if (code) fprintf(stderr, "dolnative: Camelot code at 0x%08X not translated (relocations %08X)\n", base, h);
        return;
    }
    for (unsigned k = 0; k < ppc_rel_module_count; k++) { /* a module this one now overwrites is gone */
        const PPCRelModule* o = &ppc_rel_modules[k];
        uint32_t at = loaded_header[o->index];
        if (at && o->bss_size && at < base + r->text_size && base < at + o->text_size) {
            loaded_header[o->index] = 0;
            memset(&RB(o->index, 0), 0, PPC_REL_MAX_SECTIONS * sizeof(uint32_t));
        }
    }
    RB(r->index, 1) = base;
    for (unsigned i = 0; i < ppc_rel_section_count; i++)
        if (ppc_rel_sections[i].module == r->index)
            RB(r->index, ppc_rel_sections[i].section) = base + (ppc_rel_sections[i].vbase - r->bss_size);
    camelot_base[r->index] = 1;
    loaded_header[r->index] = base;
    extern void ppc_icache_invalidate(void);
    ppc_icache_invalidate();
    fprintf(stderr, "dolnative: module %s at 0x%08X\n", r->name, base);
}
