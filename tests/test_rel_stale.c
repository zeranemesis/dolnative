// Code of a module the game calls after unlinking it (runtime/rel.c): found in the last module to leave an address, even
// when an earlier one there started with the same code; not once something else is written over it.
#ifndef REL_C
#define REL_C "../runtime/rel.c"
#endif
#ifndef _WIN32 // the game's own functions, below, are in this file too: no weak names to give way to them
#include "../runtime/ppc.h"
#undef PPC_NATIVE_LATE
#define PPC_NATIVE_LATE PPC_NATIVE
#endif
#include REL_C

static uint8_t memory[PPC_MEM_SIZE];
uint8_t* ppc_mem = memory;
const char* ppc_last_native;
const PPCRelSection ppc_rel_sections[] = {{0, 1, 0x90000000u, 0x100}, {1, 1, 0x90010000u, 0x200}, {2, 1, 0x90020000u, 0x80}};
const unsigned ppc_rel_section_count = 3;
const PPCRelModule ppc_rel_modules[] = {{0, 3, 0x100, 0, "a"}, {1, 18, 0x200, 0, "b"}, {2, 21, 0x80, 0, "c"}};
const unsigned ppc_rel_module_count = 3;
void ppc_icache_invalidate(void) {}
void vi_rel_linked(const char* name) { (void)name; }
void ppc_fatal(PPCContext* c, uint32_t a, const char* why) { (void)c, (void)a; puts(why); exit(1); }
uint8_t* ppc_hardware_host(uint32_t a) { (void)a; abort(); }
void ppc_hardware_access(uint32_t a) { (void)a; abort(); }
void ppc_gx_pipe(uint32_t a, uint64_t v, int n) { (void)a, (void)v, (void)n; abort(); }
void g_OSLink_orig(PPCContext* c) { c->r[3] = 1; }
void g_OSLinkFixed_orig(PPCContext* c) { c->r[3] = 1; }
void g_OSUnlink_orig(PPCContext* c) { c->r[3] = 1; }
void g_CamelotRelocate_orig(PPCContext* c) { (void)c; }
void g_ICInvalidateRange_orig(PPCContext* c) { (void)c; }

enum { AT = 0x81200000, CODE = AT + 0x100, INFO = AT + 0x4C };
static PPCContext c;
static void visit(int k) { // loaded at AT, linked, unlinked
    const PPCRelModule* r = &ppc_rel_modules[k];
    st32(AT, r->id), st32(AT + 0x0C, 2), st32(AT + 0x10, INFO), st32(AT + 0x1C, 1), st32(AT + 0x20, r->bss_size);
    st32(INFO + 8, CODE | 1), st32(INFO + 12, r->text_size);
    for (uint32_t i = 0; i < 0x20; i += 4) st32(CODE + i, 0x7C0802A6);
    c.r[3] = AT, g_OSLink(&c);
    c.r[3] = AT, g_OSUnlink(&c);
}
static int bad;
static void is(uint32_t addr, uint32_t want, unsigned module) {
    unsigned m = 99;
    const uint32_t v = ppc_rel_stale(addr, &m);
    if (v != want || (want && m != module)) printf("stale 0x%08X: 0x%08X in %u, not 0x%08X in %u\n", addr, v, m, want, module), bad = 1;
}

int main(void) {
    visit(0), is(CODE + 0x40, 0x90000040u, 0);
    visit(1), is(CODE + 0x40, 0x90010040u, 1);
    visit(2), is(CODE + 0x40, 0x90020040u, 2);
    is(CODE + 0x180, 0x90010180u, 1); // past the last one's end: the longer one's code is still there
    visit(0), is(CODE + 0x40, 0x90000040u, 0);
    st32(CODE, 0), is(CODE + 0x40, 0, 0);
    if (!bad) puts("unlinked modules: OK");
    return bad;
}
