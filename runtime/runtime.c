/* Runtime pieces the generated code calls. */
#include <stdio.h>
#include <stdlib.h>
#include "runtime.h"

#ifdef _WIN32
#include <windows.h>
#endif

uint8_t* ppc_mem;
PPCContext* ppc_current; /* the guest thread running now (one at a time) */
const char* ppc_last_native = "";
uint32_t ppc_sprs[1024];

static const PPCFuncEntry* find_func(uint32_t addr) {
    unsigned lo = 0, hi = ppc_func_count;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (ppc_funcs[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    return lo < ppc_func_count && ppc_funcs[lo].addr == addr ? &ppc_funcs[lo] : NULL;
}

const char* ppc_func_name_at(uint32_t addr) {
    const char* best = "?";
    for (unsigned i = 0; i < ppc_func_count && ppc_funcs[i].addr <= addr; i++) best = ppc_funcs[i].name;
    return best;
}

uint32_t ppc_func_addr(const char* name) {
    for (unsigned i = 0; i < ppc_func_count; i++)
        if (!strcmp(ppc_funcs[i].name, name)) return ppc_funcs[i].addr;
    return 0;
}

void ppc_call_name(PPCContext* ctx, const char* name) {
    uint32_t addr = ppc_func_addr(name);
    if (!addr) ppc_fatal(ctx, 0, name);
    ppc_call_indirect(ctx, addr);
}

/* Function pointers and computed branches: only real function entries are accepted, never an interpreter. */
void ppc_call_indirect(PPCContext* ctx, uint32_t addr) {
    extern uint32_t ppc_rel_virtual(uint32_t addr);
    if (addr == PPC_NOP_FUNC) return;
    const PPCFuncEntry* f = find_func(addr);
    if (!f && addr < 0x90000000u) {
        uint32_t v = ppc_rel_virtual(addr); /* code of a REL, where the game loaded it */
        if (v) f = find_func(v);
    }
    if (!f) ppc_fatal(ctx, addr, "indirect call to an address that is not a function");
    f->fn(ctx);
}

static CRITICAL_SECTION guest_lock;
static DWORD game_thread;

void ppc_guest_lock_init(void) {
    InitializeCriticalSection(&guest_lock);
    EnterCriticalSection(&guest_lock);
    game_thread = GetCurrentThreadId();
}
void ppc_park(void) { if (GetCurrentThreadId() == game_thread) LeaveCriticalSection(&guest_lock); }
void ppc_unpark(void) { if (GetCurrentThreadId() == game_thread) EnterCriticalSection(&guest_lock); }
void ppc_guest_enter(void) { EnterCriticalSection(&guest_lock); }
void ppc_guest_leave(void) { LeaveCriticalSection(&guest_lock); }

static struct { uint32_t fn, a0, a1; } deferred[256];
static unsigned deferred_head, deferred_tail;

void ppc_defer(uint32_t fn, uint32_t a0, uint32_t a1) {
    if (!fn) return;
    if (deferred_tail - deferred_head == 256) ppc_fatal(ppc_current, fn, "too many deferred callbacks");
    deferred[deferred_tail % 256].fn = fn;
    deferred[deferred_tail % 256].a0 = a0;
    deferred[deferred_tail % 256].a1 = a1;
    deferred_tail++;
}

void ppc_run_deferred(PPCContext* c) {
    uint32_t r3 = c->r[3], r4 = c->r[4], lr = c->lr;
    while (deferred_head != deferred_tail) {
        unsigned i = deferred_head++ % 256;
        c->r[3] = deferred[i].a0;
        c->r[4] = deferred[i].a1;
        ppc_call_indirect(c, deferred[i].fn);
    }
    c->r[3] = r3;
    c->r[4] = r4;
    c->lr = lr;
}

void ppc_fatal(PPCContext* ctx, uint32_t addr, const char* what) {
    fprintf(stderr, "dolnative: %s at 0x%08X (lr 0x%08X in %s)\n", what, addr, ctx->lr, ppc_func_name_at(ctx->lr));
    /* DOLN_PEEK=addr[*],...: words to show when stopping; "*" also shows 64 bytes where that word points */
    for (const char* s = getenv("DOLN_PEEK"); s && *s;) {
        char* end;
        uint32_t a = (uint32_t)strtoul(s, &end, 16), v = ld32(a);
        fprintf(stderr, "  [%08X] = %08X\n", a, v);
        if (*end == '*')
            for (uint32_t k = 0; k < 64; k += 16, end += 0)
                fprintf(stderr, "    %08X: %08X %08X %08X %08X\n", v + k, ld32(v + k), ld32(v + k + 4), ld32(v + k + 8), ld32(v + k + 12));
        s = strchr(end, ',');
        if (s) s++;
    }
    fflush(stderr);
    abort();
}

void ppc_hardware_access(uint32_t addr) {
    PPCContext* c = ppc_current;
    fprintf(stderr, "dolnative: hardware register 0x%08X touched, called from %s (lr 0x%08X): "
                    "that SDK function needs a native replacement\n",
            addr, c ? ppc_func_name_at(c->lr) : "?", c ? c->lr : 0);
    /* the guest call chain: each frame's back chain at 0(r1), its caller's lr saved at 4 */
    for (uint32_t sp = c ? c->r[1] : 0, i = 0; sp && i < 12; i++) {
        uint32_t next = ld32(sp);
        if (!next || next <= sp) break;
        uint32_t lr = ld32(next + 4);
        fprintf(stderr, "  called from %s (0x%08X)\n", ppc_func_name_at(lr), lr);
        sp = next;
    }
    fflush(stderr);
    abort();
}

/* Gekko timebase runs at bus clock / 4 = 40.5 MHz. */
uint64_t ppc_timebase(PPCContext* ctx) {
    (void)ctx;
#ifdef _WIN32
    static LARGE_INTEGER freq, start;
    LARGE_INTEGER now;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
    }
    QueryPerformanceCounter(&now);
    return (uint64_t)((double)(now.QuadPart - start.QuadPart) * 40500000.0 / (double)freq.QuadPart);
#else
#error "ppc_timebase: add a clock for this platform"
#endif
}
