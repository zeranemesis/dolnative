/* Entry point: load the game's DOL from the disc image into guest memory, set up what the IPL and
   apploader leave in low memory, then run the translated __start. */
#include <stdlib.h>
#include "runtime.h"

#ifdef _WIN32
#include <windows.h>
#endif

static FILE* disc;

int disc_read(void* dst, uint64_t offset, uint32_t size) {
    if (_fseeki64(disc, (long long)offset, SEEK_SET)) return 0;
    return fread(dst, 1, size, disc) == size;
}

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static uint32_t native_top = NATIVE_AREA_LO;
uint32_t native_alloc(uint32_t size) {
    uint32_t a = native_top;
    native_top += (size + 31) & ~31u;
    if (native_top > NATIVE_AREA_HI) ppc_fatal(ppc_current, a, "native area full");
    memset(ppc_host(a), 0, size);
    return a;
}

uint32_t dol_end; /* end of the highest DOL section, bss included: where the arena starts */

static uint32_t load_dol(void) {
    uint8_t hdr[0x440], dh[0x100];
    if (!disc_read(hdr, 0, sizeof hdr)) return 0;
    uint32_t dol = be32(hdr + 0x420);
    if (!disc_read(dh, dol, sizeof dh)) return 0;
    for (int i = 0; i < 18; i++) {
        uint32_t off = be32(dh + 4 * i), addr = be32(dh + 0x48 + 4 * i), size = be32(dh + 0x90 + 4 * i);
        if (!size) continue;
        if (!disc_read(ppc_host(addr), dol + off, size)) return 0;
        if (addr + size > dol_end) dol_end = addr + size;
    }
    uint32_t bss = be32(dh + 0xD8), bss_size = be32(dh + 0xDC);
    if (bss + bss_size > dol_end) dol_end = bss + bss_size;
    return be32(dh + 0xE0);
}

/* What the IPL and the apploader leave in low memory (the "boot info" block). */
static void setup_low_memory(void) {
    disc_read(ppc_host(0x80000000), 0, 0x20);   /* game id, maker, disc number, version */
    st32(0x80000020, 0x0D15EA5E);                /* booted normally */
    st32(0x80000024, 1);
    st32(0x80000028, 0x01800000);                /* physical memory size */
    st32(0x8000002C, 3);                         /* retail console */
    st32(0x80000034, NATIVE_AREA_LO);            /* arena high */
    st32(0x800000CC, memchr("PDFSIXYU", ld8(0x80000003), 8) ? 1 : 0); /* video mode of a console of the disc's region: PAL or NTSC */
    st32(0x800000F0, 0x01800000);                /* simulated memory size */
    st32(0x800000F8, 162000000);                 /* bus clock: OS_BUS_CLOCK, read inline by OSTicksTo* */
    st32(0x800000FC, 486000000);                 /* CPU clock */
}

/* A host crash (bad pointer in a native, guest address out of range...): say where the game was. */
static LONG WINAPI on_crash(EXCEPTION_POINTERS* e) {
    PPCContext* c = ppc_current;
    fprintf(stderr, "dolnative: host exception 0x%08lX at exe+0x%llx (data %p); game lr 0x%08X in %s, r1 0x%08X\n",
            e->ExceptionRecord->ExceptionCode,
            (unsigned long long)((uintptr_t)e->ExceptionRecord->ExceptionAddress - (uintptr_t)GetModuleHandleA(NULL)),
            (void*)(e->ExceptionRecord->NumberParameters > 1 ? e->ExceptionRecord->ExceptionInformation[1] : 0),
            c ? c->lr : 0, c ? ppc_func_name_at(c->lr) : "?", c ? c->r[1] : 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* abort() (ours after a message, or a library's) ends the process without a word: print the host stack. */
#include <dbghelp.h>
#include <signal.h>
static void on_abort(int sig) {
    (void)sig;
    void* frames[48];
    USHORT n = CaptureStackBackTrace(1, 48, frames, NULL);
    PPCContext* c = ppc_current;
    fprintf(stderr, "dolnative: abort in or after native %s; game lr 0x%08X in %s; %u host frames:\n", ppc_last_native,
            c ? c->lr : 0, c ? ppc_func_name_at(c->lr) : "?", n);
    for (USHORT i = 0; i < n; i++) {
        HMODULE mod = NULL;
        char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)frames[i], &mod);
        if (mod) GetModuleFileNameA(mod, name, sizeof name);
        fprintf(stderr, "  %s 0x%llx\n", strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name,
                (unsigned long long)((uintptr_t)frames[i] - (uintptr_t)mod));
    }
}

/* Heap corruption ends the process by fail-fast, which skips the filters: a vectored handler sees it first. */
static LONG WINAPI on_heap_corruption(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == 0xC0000374u) {
        fprintf(stderr, "dolnative: heap corruption detected at %p\n", e->ExceptionRecord->ExceptionAddress);
        extern char g_lastTextureConversion[128]; /* patched Aurora */
        fprintf(stderr, "  last texture conversion: %s\n", g_lastTextureConversion);
        on_abort(0);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

/* The CRT fails fast on a bad argument (a format string, ...): name the game function first. */
static void on_bad_parameter(const wchar_t* expr, const wchar_t* fn, const wchar_t* file, unsigned line, uintptr_t r) {
    (void)expr; (void)fn; (void)file; (void)line; (void)r;
    ppc_fatal(ppc_current, ppc_current ? ppc_current->lr : 0, "invalid argument to a C library call");
}

volatile unsigned vi_frames_shown;
static HANDLE game_thread;

/* DOLN_WATCHDOG: when no image was shown for 5 s, print where the game thread is (host frames, to give to
   llvm-symbolizer, plus the last native and the guest lr), every 5 s while it stays stuck. */
static DWORD WINAPI watchdog(void* arg) {
    (void)arg;
    unsigned last = 0;
    for (int still = 0;; Sleep(1000)) {
        if (vi_frames_shown != last) { last = vi_frames_shown; still = 0; continue; }
        if (++still % 5) continue;
        SuspendThread(game_thread);
        CONTEXT ctx = {0};
        ctx.ContextFlags = CONTEXT_FULL;
        GetThreadContext(game_thread, &ctx);
        PPCContext* c = ppc_current;
        fprintf(stderr, "watchdog: no image for %d s; last native %s; guest lr 0x%08X in %s\n", still,
                ppc_last_native, c ? c->lr : 0, c ? ppc_func_name_at(c->lr) : "?");
        extern void thread_dump(void);
        thread_dump();
        HMODULE exe = GetModuleHandleA(NULL);
        for (int i = 0; i < 24 && ctx.Rip; i++) {
            fprintf(stderr, "  watchdog frame 0x%llx\n",(unsigned long long)(ctx.Rip - (DWORD64)(uintptr_t)exe));
            DWORD64 base;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, NULL);
            if (!fn) { ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8; continue; } /* leaf function */
            void* handler;
            DWORD64 frame;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handler, &frame, NULL);
        }
        fflush(stderr);
        ResumeThread(game_thread);
    }
}

/* DOLN_PROFILE: samples the game thread every millisecond; every 10 s prints the most frequent host
   addresses, where the time is spent ("self") and the frames it is spent under ("total"), as module +
   offset for llvm-symbolizer. */
typedef struct { uint64_t addr; unsigned self, total; } Sample;
static Sample samples[1 << 16];
static void count(uint64_t a, int self) {
    for (unsigned h = (unsigned)(a * 0x9E3779B97F4A7C15ull >> 48);; h = (h + 1) & 0xFFFF) {
        if (samples[h].addr == a || !samples[h].addr) {
            samples[h].addr = a;
            samples[h].self += self;
            samples[h].total++;
            return;
        }
    }
}
static int by_self(const void* a, const void* b) { return (int)((const Sample*)b)->self - (int)((const Sample*)a)->self; }
static int by_total(const void* a, const void* b) { return (int)((const Sample*)b)->total - (int)((const Sample*)a)->total; }
static void print_addr(const char* kind, const Sample* s) {
    HMODULE mod = NULL;
    char name[MAX_PATH] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)s->addr, &mod);
    if (mod) GetModuleFileNameA(mod, name, sizeof name);
    fprintf(stderr, "  profile %s %u %u %s 0x%llx\n", kind, s->self, s->total, strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name,
            (unsigned long long)(s->addr - (uintptr_t)mod));
}
static DWORD WINAPI profiler(void* arg) {
    (void)arg;
    timeBeginPeriod(1);
    Sleep(10000); /* not while the graphics device starts: suspending a thread in its loader locks hangs */
    for (unsigned n = 1;; n++) {
        Sleep(1);
        SuspendThread(game_thread);
        CONTEXT ctx = {0};
        ctx.ContextFlags = CONTEXT_FULL;
        GetThreadContext(game_thread, &ctx);
        for (int i = 0; i < 16 && ctx.Rip; i++) {
            count(ctx.Rip, i == 0);
            DWORD64 base;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, NULL);
            if (!fn) { ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8; continue; }
            void* handler;
            DWORD64 frame;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handler, &frame, NULL);
        }
        ResumeThread(game_thread);
        if (n % 8000) continue; /* ~10 s with Sleep's granularity */
        static Sample sorted[1 << 16];
        memcpy(sorted, samples, sizeof samples);
        fprintf(stderr, "profile: %u samples\n", n);
        qsort(sorted, 1 << 16, sizeof(Sample), by_self);
        for (int i = 0; i < 25 && sorted[i].self; i++) print_addr("self", &sorted[i]);
        qsort(sorted, 1 << 16, sizeof(Sample), by_total);
        for (int i = 0; i < 40 && sorted[i].total; i++) print_addr("total", &sorted[i]);
        memset(samples, 0, sizeof samples);
    }
}

int main(int argc, char** argv) {
    SetUnhandledExceptionFilter(on_crash);
    AddVectoredExceptionHandler(1, on_heap_corruption);
    _set_invalid_parameter_handler(on_bad_parameter);
    signal(SIGABRT, on_abort);
    setvbuf(stdout, NULL, _IONBF, 0); /* nothing lost when the process is stopped */
    setvbuf(stderr, NULL, _IONBF, 0);
    if (argc < 2) {
        fprintf(stderr, "usage: %s game.iso\n", argv[0]);
        return 2;
    }
    disc = fopen(argv[1], "rb");
    if (!disc) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }
    ppc_mem = VirtualAlloc(NULL, 0x01804000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint32_t entry = load_dol();
    if (!entry) {
        fprintf(stderr, "no DOL in %s\n", argv[1]);
        return 1;
    }
    setup_low_memory();
    extern void vi_start(void);
    ppc_guest_lock_init(); /* this thread runs the game */
    if (getenv("DOLN_WATCHDOG") || getenv("DOLN_PROFILE"))
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &game_thread, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
    if (getenv("DOLN_WATCHDOG")) CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    if (getenv("DOLN_PROFILE")) CreateThread(NULL, 0, profiler, NULL, 0, NULL);
    vi_start();

    static PPCContext main_ctx;
    ppc_current = &main_ctx;
    fprintf(stderr, "dolnative: entry 0x%08X, DOL ends at 0x%08X\n", entry, dol_end);
    ppc_call_indirect(&main_ctx, entry);
    fprintf(stderr, "dolnative: __start returned\n");
    return 0;
}
