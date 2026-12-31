/* Runtime pieces the generated code calls. */
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include "runtime.h"

uint8_t* ppc_mem;
PPCContext* ppc_current; /* the guest thread running now (one at a time) */
const char* ppc_last_native = "";
uint32_t ppc_sprs[1024];

/* The game's names, found at once: natives ask for them at each call (Sunshine's J3D for each shape it draws), and a look
   through the whole table each time cost 1.5 % of the game's thread. The tables never change; of two entries of one name
   the first is given, and a name that is not there is as quick to miss. */
typedef struct { INIT_ONCE once; unsigned* slots; unsigned mask; } NameTable;
static unsigned name_hash(const char* name) {
    unsigned hash = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)name; *p; ++p) hash = (hash ^ *p) * 16777619u;
    return hash ^ hash >> 15;
}
static const char* name_of(const void* table, unsigned i) {
    return table == (const void*)ppc_vars ? ppc_vars[i].name : ppc_funcs[i].name;
}
/* its place in the table, count when it is not there */
static unsigned find_name(NameTable* t, const void* table, unsigned count, const char* name) {
    BOOL pending = FALSE;
    if (InitOnceBeginInitialize(&t->once, 0, &pending, NULL) && pending) {
        unsigned size = 16;
        while (size < count * 2) size *= 2;
        unsigned* slots = calloc(size, sizeof *slots); /* place + 1, 0: free */
        for (unsigned i = 0; slots && i < count; i++) {
            const char* n = name_of(table, i);
            if (!n) continue;
            unsigned at = name_hash(n) & (size - 1);
            while (slots[at] && strcmp(name_of(table, slots[at] - 1), n)) at = (at + 1) & (size - 1);
            if (!slots[at]) slots[at] = i + 1;
        }
        t->mask = size - 1;
        t->slots = slots;
        InitOnceComplete(&t->once, 0, NULL);
    }
    if (!t->slots) { /* no memory for it */
        for (unsigned i = 0; i < count; i++) if (!strcmp(name_of(table, i), name)) return i;
        return count;
    }
    for (unsigned at = name_hash(name) & t->mask; t->slots[at]; at = (at + 1) & t->mask)
        if (!strcmp(name_of(table, t->slots[at] - 1), name)) return t->slots[at] - 1;
    return count;
}

uint32_t ppc_var(const char* name) {
    static NameTable names = {INIT_ONCE_STATIC_INIT};
    unsigned i = find_name(&names, ppc_vars, ppc_var_count, name);
    return i < ppc_var_count ? ppc_vars[i].addr : 0;
}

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
    static NameTable names = {INIT_ONCE_STATIC_INIT};
    unsigned i = find_name(&names, ppc_funcs, ppc_func_count, name);
    return i < ppc_func_count ? ppc_funcs[i].addr : 0;
}

void ppc_call_name(PPCContext* ctx, const char* name) {
    uint32_t addr = ppc_func_addr(name);
    if (!addr) ppc_fatal(ctx, 0, name);
    ppc_call_indirect(ctx, addr);
}

/* Direct-mapped cache for indirect calls (vtables, REL callbacks); cleared on OSUnlink. */
#define PPC_ICACHE_MASK 4095u
static struct { uint32_t addr; PPCFunc fn; } ppc_icache[PPC_ICACHE_MASK + 1];
void ppc_icache_invalidate(void) { memset(ppc_icache, 0, sizeof ppc_icache); }

/* Function pointers and computed branches: only real function entries are accepted, never an interpreter. */
static void call_not_met(PPCContext* ctx, uint32_t addr);
void ppc_call_indirect(PPCContext* ctx, uint32_t addr) {
    const PPCFunc fn = ppc_icache[(addr >> 2) & PPC_ICACHE_MASK].fn;
    if (__builtin_expect(ppc_icache[(addr >> 2) & PPC_ICACHE_MASK].addr == addr && fn != NULL, 1)) fn(ctx);
    else call_not_met(ctx, addr);
}
/* (apart: the call above is then a jump, with nothing to save around it) */
static __attribute__((noinline)) void call_not_met(PPCContext* ctx, uint32_t addr) {
    extern uint32_t ppc_rel_virtual(uint32_t addr);
    if (addr == PPC_NOP_FUNC) return;
    uint32_t slot = (addr >> 2) & PPC_ICACHE_MASK;
    const PPCFuncEntry* f = find_func(addr);
    extern int ppc_made_call(PPCContext* ctx, uint32_t addr); /* a routine the game wrote itself, known by its mark */
    if (!f && addr - 0x80000000u < 0x01800000u && ppc_made_call(ctx, addr)) return;
    extern int ea_sound_call(PPCContext* ctx, uint32_t addr); /* the routine of a sound, in an EA sound bank */
    if (!f && addr - 0x80000000u < 0x01800000u && ea_sound_call(ctx, addr)) return;
    if (!f && addr < 0x90000000u) {
        uint32_t v = ppc_rel_virtual(addr); /* code of a REL, where the game loaded it */
        if (v) f = find_func(v);
        if (v && !f) fprintf(stderr, "dolnative: 0x%08X is 0x%08X in the translated REL\n", addr, v);
    }
    if (!f && addr - 0x80000000u < 0x01800000u) {
        extern uint32_t ppc_rel_stale(uint32_t addr, unsigned* module);
        extern void ppc_rel_stale_call(PPCContext* ctx, void (*fn)(PPCContext*), unsigned module);
        unsigned module;
        const uint32_t v = ppc_rel_stale(addr, &module); /* never cached: the memory may be reused */
        const PPCFuncEntry* g = v ? find_func(v) : NULL;
        if (g) {
            static int said;
            if (said++ < 8) fprintf(stderr, "dolnative: 0x%08X called in module %u after its OSUnlink\n", addr, module);
            ppc_rel_stale_call(ctx, g->fn, module);
            return;
        }
        extern void ppc_rel_dump(uint32_t addr);
        ppc_rel_dump(addr);
    }
    if (!f) ppc_fatal(ctx, addr, "indirect call to an address that is not a function");
    extern int ppc_rel_overlay_hit;
    if (ppc_rel_overlay_hit) { ppc_rel_overlay_hit = 0; f->fn(ctx); return; } /* another overlay may take its place */
    ppc_icache[slot].addr = addr;
    ppc_icache[slot].fn = f->fn;
    f->fn(ctx);
}

uint64_t ppc_timebase(PPCContext* ctx) {
    /* read over and over with no wait anywhere, it times what only an interrupt brings: that one must come well before
       the game gives up (F-Zero GX gives AX's callback 100 ms, then drops its sound pack) */
    static long long seen[2];
    ppc_loop(ctx, seen);
    extern void ppc_clock_read(PPCContext* c, uint64_t now);
    ppc_clock_read(ctx, ppc_clock());
    return ppc_clock();
}

static CRITICAL_SECTION guest_lock;
static DWORD game_thread;

void ppc_guest_lock_init(void) {
    InitializeCriticalSection(&guest_lock);
    EnterCriticalSection(&guest_lock);
    game_thread = GetCurrentThreadId();
}
void ppc_park(void) {
    if (GetCurrentThreadId() != game_thread) return;
    extern int ppc_redrawing;
    static int told;
    if (ppc_redrawing && !told++) fprintf(stderr, "redraw: the game let go in the middle of an added image\n");
    LeaveCriticalSection(&guest_lock);
}
void ppc_unpark(void) { if (GetCurrentThreadId() == game_thread) EnterCriticalSection(&guest_lock); }
static volatile LONG guest_waiters;

int ppc_guest_waiting(void) { return InterlockedCompareExchange(&guest_waiters, 0, 0) != 0; }

void ppc_guest_enter(void) {
    if (TryEnterCriticalSection(&guest_lock)) return;
    InterlockedIncrement(&guest_waiters);
    EnterCriticalSection(&guest_lock);
    InterlockedDecrement(&guest_waiters);
}
void ppc_guest_leave(void) { LeaveCriticalSection(&guest_lock); }

/* Access under guest_lock. Publish the auto-reset event before unlocking:
   a callback can make work runnable before the scheduler starts waiting.
   Audio mixing alone does not require the scheduler to run. */
static HANDLE idle_event;
void ppc_idle_arm(void* event) { idle_event = event; }
void ppc_idle_signal(void) {
    if (idle_event && SetEvent(idle_event)) idle_event = NULL;
}

typedef struct { uint32_t fn, a0, a1, disc; long long due; } Deferred;
static Deferred deferred_first[256], *deferred = deferred_first;
static unsigned deferred_size = 256, deferred_head, deferred_tail;

static void defer(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t disc, long long due) {
    /* a full queue grows: a guest thread ran far ahead of the next wait point (Sunshine's audio thread during some
       level loads), and a dropped callback (its syncDSP) left the game waiting for good */
    if (deferred_tail - deferred_head == deferred_size) {
        Deferred* d = malloc(2 * deferred_size * sizeof *d);
        if (!d) { fprintf(stderr, "dolnative: deferred callbacks full, 0x%08X dropped\n", fn); return; }
        for (unsigned k = 0; k < deferred_size; k++) d[k] = deferred[(deferred_head + k) % deferred_size];
        if (deferred != deferred_first) free(deferred);
        deferred = d;
        deferred_head = 0;
        deferred_tail = deferred_size;
        deferred_size *= 2;
        fprintf(stderr, "dolnative: deferred callbacks grown to %u (0x%08X, 0x%08X queued first)\n", deferred_size, d[0].fn, d[deferred_tail - 1].fn);
    }
    deferred[deferred_tail++ % deferred_size] = (Deferred){fn, a0, a1, disc, due};
    ppc_idle_signal();
}
void ppc_defer(uint32_t fn, uint32_t a0, uint32_t a1) {
    if (fn) defer(fn, a0, a1, 0, 0);
}

/* The end of a disc read, milliseconds later on the console: an ARAM transfer's interrupt, let in at once, must not bring
   it too. Mario Baseball reads, then suspends its thread for the callback to resume: run in between, it slept for good. */
int ppc_hold_disc;
long long ppc_disc_asked; /* the last read */
void ppc_defer_disc(uint32_t fn, uint32_t a0, uint32_t a1, long long due) {
    if (!fn && !due) return;
    defer(fn, a0, a1, 1, due);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    ppc_disc_asked = now.QuadPart;
}
void ppc_disc_now(uint32_t block) {
    for (unsigned k = deferred_head; k != deferred_tail; k++) {
        Deferred* d = &deferred[k % deferred_size];
        if (d->due && (!block || d->a1 == block)) st32(d->a1 + 0x0C, 0), d->due = 0;
    }
}
int ppc_disc_busy(void) {
    for (unsigned k = deferred_head; k != deferred_tail; k++)
        if (deferred[k % deferred_size].due) return 1;
    return 0;
}

/* a callback queued and not run yet that will not come any more (a FIFO breakpoint disabled before the GPU met it) */
void ppc_defer_cancel(uint32_t fn) {
    for (unsigned k = deferred_head; k != deferred_tail; k++)
        if (deferred[k % deferred_size].fn == fn) deferred[k % deferred_size].fn = 0;
}

unsigned ppc_deferred_pending(void) { return deferred_tail - deferred_head; } /* watchdog */

unsigned ppc_deferred_run; /* callbacks run so far */
void ppc_run_deferred(PPCContext* c) {
    extern int ppc_redrawing;
    if (ppc_redrawing) return; /* an image being added: they wait for the game's own time */
    uint32_t r3 = c->r[3], r4 = c->r[4], lr = c->lr;
    int hold = ppc_hold_disc;
    LARGE_INTEGER now = {0};
    if (console_mode) QueryPerformanceCounter(&now);
    for (unsigned n = hold || console_mode ? deferred_tail - deferred_head : 0; n && deferred_head != deferred_tail; n--) { /* the disc's to the back, in their order */
        Deferred d = deferred[deferred_head++ % deferred_size];
        if (!d.fn && !d.due) continue;
        if (d.disc && (hold || d.due > now.QuadPart)) { deferred[deferred_tail++ % deferred_size] = d; continue; }
        if (d.due) st32(d.a1 + 0x0C, 0); /* DVD_STATE_END */
        if (!d.fn) continue;
        c->r[3] = d.a0;
        c->r[4] = d.a1;
        ppc_deferred_run++;
        ppc_call_indirect(c, d.fn);
    }
    while (!hold && !console_mode && deferred_head != deferred_tail) {
        Deferred d = deferred[deferred_head++ % deferred_size];
        if (!d.fn) continue;
        c->r[3] = d.a0;
        c->r[4] = d.a1;
        ppc_deferred_run++;
        ppc_call_indirect(c, d.fn);
    }
    c->r[3] = r3;
    c->r[4] = r4;
    c->lr = lr;
}

/* the guest call chain: each frame's back chain at 0(r1), its caller's lr saved at 4 */
void ppc_print_callers(PPCContext* ctx) {
    for (uint32_t sp = ctx->r[1], i = 0; sp && i < 12; i++) {
        uint32_t next = ld32(sp);
        if (!next || next <= sp || next >= 0x81800000u) break;
        fprintf(stderr, "  called from %s (0x%08X)\n", ppc_func_name_at(ld32(next + 4)), ld32(next + 4));
        sp = next;
    }
}

/* A translation made with DOLN_SAVED_REGISTERS=check (tools/saved_registers.py): reg 32 and up are f0-f31 */
void ppc_saved_register(const char* function, int reg, int context) {
    static volatile long told;
    if (_InterlockedIncrement(&told) > 200) return;
    fprintf(stderr, "saved registers: %s, %c%d: %s changed under it\n", function, reg < 32 ? 'r' : 'f', reg & 31, context ? "the context" : "the stack");
}

void ppc_fatal(PPCContext* ctx, uint32_t addr, const char* what) {
    fprintf(stderr, "dolnative: %s at 0x%08X (lr 0x%08X in %s)\n", what, addr, ctx->lr, ppc_func_name_at(ctx->lr));
    fprintf(stderr, "dolnative: r3 0x%08X r4 0x%08X r5 0x%08X r6 0x%08X r1 0x%08X\n", ctx->r[3], ctx->r[4], ctx->r[5], ctx->r[6], ctx->r[1]);
    fprintf(stderr, "dolnative: r24-r31");
    for (int i = 24; i < 32; i++) fprintf(stderr, " %08X", ctx->r[i]);
    fprintf(stderr, "\n");
    ppc_print_callers(ctx);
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

/* DOLN_WATCH="r13-5790*+44,803D5AA8*+14": words shown every 50 retraces. Each item starts at a hex address or a
   register (r2, r13), adds hex offsets, and "*" reads the word there to go on from it (a pointer). */
uint32_t ppc_watch_eval(PPCContext* c, const char** s) {
    const char* p = *s;
    uint32_t a = 0;
    if (*p == 'r') { a = c->r[strtoul(p + 1, (char**)&p, 10) & 31]; }
    else a = (uint32_t)strtoul(p, (char**)&p, 16);
    for (;;) {
        if (*p == '*') { a = ld32(a); p++; }
        else if (*p == '+' || *p == '-') { int neg = *p == '-'; uint32_t o = (uint32_t)strtoul(p + 1, (char**)&p, 16); a += neg ? 0u - o : o; }
        else break;
    }
    *s = p;
    return a;
}
void ppc_watch(PPCContext* c) {
    static const char* spec;
    static int checked;
    if (!checked) { spec = getenv("DOLN_WATCH"); checked = 1; }
    if (!spec) return;
    fprintf(stderr, "watch:");
    for (const char* s = spec; *s;) {
        uint32_t a = ppc_watch_eval(c, &s);
        fprintf(stderr, " [%08X]=%08X", a, (a >= 0x80000000u && a < 0x81800000u) || a >> 14 == 0xE0000000u >> 14 ? ld32(a) : 0);
        if (*s == ',') s++;
        else break;
    }
    fprintf(stderr, "\n");
}

/* set around a game's own hardware set-up run for its side effects in memory (Mario Power Tennis' GXInit): its
   register accesses go to a scratch page */
int ppc_hw_ignore;
uint8_t ppc_efb[0x400000];
int ppc_efb_poked;
uint8_t* ppc_hardware_host(uint32_t addr) {
    static uint8_t scratch[0x10008];
    if ((addr >> 24) == 0xC8) { /* RE:CV draws its language menu pixel by pixel there */
        ppc_efb_poked = 1;
        return ppc_efb + (addr & 0x3FFFFC);
    }
    if (!ppc_hw_ignore) ppc_hardware_access(addr);
    return scratch + (addr & 0xFFFF);
}

void ppc_hardware_access(uint32_t addr) {
    PPCContext* c = ppc_current;
    fprintf(stderr, "dolnative: hardware register 0x%08X touched, called from %s (lr 0x%08X): "
                    "that SDK function needs a native replacement\n",
            addr, c ? ppc_func_name_at(c->lr) : "?", c ? c->lr : 0);
    if (c) fprintf(stderr, "dolnative: r3 0x%08X r4 0x%08X r5 0x%08X r6 0x%08X\n", c->r[3], c->r[4], c->r[5], c->r[6]);
    if (c) ppc_print_callers(c);
    fflush(stderr);
    abort();
}

/* Gekko timebase runs at bus clock / 4 = 40.5 MHz. */
uint64_t ppc_clock(void) { /* the time base, for the runtime itself */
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
