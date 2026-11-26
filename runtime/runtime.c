/* Runtime pieces the generated code calls. */
#include <stdio.h>
#include <stdlib.h>
#include "ppc.h"

#ifdef _WIN32
#include <windows.h>
#endif

uint8_t* ppc_mem;

static const PPCFuncEntry* find_func(uint32_t addr) {
    unsigned lo = 0, hi = ppc_func_count;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (ppc_funcs[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    return lo < ppc_func_count && ppc_funcs[lo].addr == addr ? &ppc_funcs[lo] : NULL;
}

/* Function pointers and computed branches: only real function entries are accepted, never an interpreter. */
void ppc_call_indirect(PPCContext* ctx, uint32_t addr) {
    const PPCFuncEntry* f = find_func(addr);
    if (!f) ppc_fatal(ctx, addr, "indirect call to an address that is not a function");
    f->fn(ctx);
}

void ppc_fatal(PPCContext* ctx, uint32_t addr, const char* what) {
    fprintf(stderr, "dolnative: %s at 0x%08X (lr 0x%08X)\n", what, addr, ctx->lr);
    abort();
}

/* Gekko timebase runs at bus clock / 4 = 40.5 MHz. */
uint64_t ppc_timebase(PPCContext* ctx) {
    (void)ctx;
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)((double)now.QuadPart * 40500000.0 / (double)freq.QuadPart);
#else
#error "ppc_timebase: add a clock for this platform"
#endif
}
