/* Entry point: load the game's DOL from the disc image into guest memory, set up what the IPL and
   apploader leave in low memory, then run the translated __start. */
#include <stdlib.h>
#include "runtime.h"

#ifdef _WIN32
#include <windows.h>
#endif

static FILE* disc;

int disc_read(void* dst, uint64_t offset, uint32_t size) {
    if (offset >= MODS_BASE) return mod_read(dst, offset, size);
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
    uintptr_t data = e->ExceptionRecord->NumberParameters > 1 ? e->ExceptionRecord->ExceptionInformation[1] : 0;
    if (data - (uintptr_t)ppc_mem < 0x10000000u) /* past guest memory: which offset the game reached */
        fprintf(stderr, "dolnative: that is guest memory offset 0x%llX (memory ends at 0x%X)\n",
                (unsigned long long)(data - (uintptr_t)ppc_mem), PPC_MEM_SIZE);
    if (c) fprintf(stderr, "dolnative: r3 0x%08X r4 0x%08X r5 0x%08X r6 0x%08X\n", c->r[3], c->r[4], c->r[5], c->r[6]);
    /* the game's own calls, from its stack; a function calling itself once */
    uint32_t seen_lr = 0;
    for (uint32_t sp = c ? c->r[1] : 0, n = 0; n < 24 && sp >= 0x80000000u && sp < 0x81800000u - 8 && !(sp & 3);) {
        uint32_t next = ld32(sp);
        if (next <= sp) break;
        if (next < 0x81800000u - 8 && ld32(next + 4) != seen_lr) {
            seen_lr = ld32(next + 4), n++;
            fprintf(stderr, "  game 0x%08X in %s\n", seen_lr, ppc_func_name_at(seen_lr));
        }
        sp = next;
    }
    /* the host stack of the fault, unwound from its context (llvm-symbolizer --relative-address names them) */
    CONTEXT ctx = *e->ContextRecord;
    DWORD64 last = 0; /* a function calling itself counts once: the calls that led to it matter more */
    for (int i = 0; i < 40 && ctx.Rip; i += ctx.Rip != last) {
        HMODULE mod = NULL;
        char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)ctx.Rip, &mod);
        if (mod) GetModuleFileNameA(mod, name, sizeof name);
        if (ctx.Rip != last) fprintf(stderr, "  %s 0x%llx\n", strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name,
                (unsigned long long)(ctx.Rip - (uintptr_t)mod));
        last = ctx.Rip;
        DWORD64 base, est;
        PVOID hd;
        PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(ctx.Rip, &base, NULL);
        if (fe) RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fe, &ctx, &hd, &est, NULL);
        else { ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8; }
    }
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
    extern void gx_pipe_writers(void);
    gx_pipe_writers();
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
        static int always = -1; /* DOLN_WATCHDOG=2: every 5 s, even while images come (a blank game that runs) */
        if (always < 0) always = atoi(getenv("DOLN_WATCHDOG")) == 2;
        if (!always && vi_frames_shown != last) { last = vi_frames_shown; still = 0; continue; }
        if (++still % 5) continue;
        /* nothing that takes a lock while the game thread is stopped (it may hold stderr's or the heap's):
           the frames are read then, printed once it runs again */
        SuspendThread(game_thread);
        CONTEXT ctx = {0};
        ctx.ContextFlags = CONTEXT_FULL;
        GetThreadContext(game_thread, &ctx);
        PPCContext* c = ppc_current;
        const char* native = ppc_last_native;
        uint32_t lr = c ? c->lr : 0;
        DWORD64 frames[24];
        int n = 0;
        while (n < 24 && ctx.Rip) {
            frames[n++] = ctx.Rip;
            DWORD64 base;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, NULL);
            if (!fn) { ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8; continue; } /* leaf function */
            void* handler;
            DWORD64 frame;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handler, &frame, NULL);
        }
        ResumeThread(game_thread);
        fprintf(stderr, "watchdog: no image for %d s; last native %s; guest lr 0x%08X in %s\n", still, native, lr,
                c ? ppc_func_name_at(lr) : "?");
        extern void thread_dump(void);
        thread_dump();
        HMODULE exe = GetModuleHandleA(NULL);
        for (int i = 0; i < n; i++)
            fprintf(stderr, "  watchdog frame 0x%llx\n", (unsigned long long)(frames[i] - (DWORD64)(uintptr_t)exe));
        fflush(stderr);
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
/* per function: the symbol (the PDB names the translated g_* functions too; system DLLs by their exports) */
const char* host_disc_path; /* the disc image, as given on the command line (RetroAchievements hashes it) */

/* A file shipped next to the executable (the replacement IPL fonts...). */
FILE* host_open_data(const char* name) {
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof path);
    char* slash = n ? strrchr(path, '\\') : NULL;
    if (!slash || (size_t)(slash + 1 - path) + strlen(name) >= sizeof path) return NULL;
    strcpy(slash + 1, name);
    return fopen(path, "rb");
}

typedef struct { char name[160]; unsigned self, total; } FnSample;
static FnSample fn_samples[4096];
static int fn_count;
static int by_fn_self(const void* a, const void* b) { return (int)((const FnSample*)b)->self - (int)((const FnSample*)a)->self; }
static int by_fn_total(const void* a, const void* b) { return (int)((const FnSample*)b)->total - (int)((const FnSample*)a)->total; }
static void fn_name(uint64_t addr, char* out, size_t size) {
    HMODULE mod = NULL;
    char path[MAX_PATH] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &mod);
    if (mod) GetModuleFileNameA(mod, path, sizeof path);
    const char* m = strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path;
    char buf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO* sym = (SYMBOL_INFO*)buf;
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    DWORD64 disp = 0;
    if (SymFromAddr(GetCurrentProcess(), addr, &disp, sym)) snprintf(out, size, "%s!%s", m, sym->Name);
    else snprintf(out, size, "%s!0x%llx", m, (unsigned long long)(addr - (uintptr_t)mod));
}
static void profile_report(unsigned n) {
    static int sym_ready;
    if (!sym_ready) {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        sym_ready = SymInitialize(GetCurrentProcess(), NULL, TRUE) ? 1 : -1;
    }
    fn_count = 0;
    unsigned frames = 0;
    for (unsigned i = 0; i < (1u << 16); i++) {
        if (!samples[i].addr) continue;
        char name[160];
        fn_name(samples[i].addr, name, sizeof name);
        int k = 0;
        while (k < fn_count && strcmp(fn_samples[k].name, name)) k++;
        if (k == fn_count) {
            if (fn_count == 4096) continue;
            strcpy(fn_samples[fn_count].name, name);
            fn_samples[fn_count].self = fn_samples[fn_count].total = 0;
            fn_count++;
        }
        fn_samples[k].self += samples[i].self;
        fn_samples[k].total += samples[i].total; /* a function twice in one stack counts twice: recursion only */
        frames += samples[i].self;
    }
    fprintf(stderr, "profile: %u samples\n", frames);
    if (!frames) return;
    qsort(fn_samples, fn_count, sizeof(FnSample), by_fn_self);
    for (int i = 0; i < 30 && i < fn_count; i++)
        fprintf(stderr, "  profile self %5.1f%% %s\n", 100.0 * fn_samples[i].self / frames, fn_samples[i].name);
    qsort(fn_samples, fn_count, sizeof(FnSample), by_fn_total);
    for (int i = 0; i < 40 && i < fn_count; i++)
        fprintf(stderr, "  profile total %5.1f%% %s\n", 100.0 * fn_samples[i].total / frames, fn_samples[i].name);
    (void)n;
}
static DWORD WINAPI profiler(void* arg) {
    (void)arg;
    timeBeginPeriod(1);
    /* DOLN_PROFILE=<seconds>: when sampling starts (10 at least: not while the graphics device starts, suspending a
       thread in its loader locks hangs) */
    int start = atoi(getenv("DOLN_PROFILE"));
    Sleep((start < 10 ? 10 : start) * 1000);
    /* DOLN_PROFILE_AFTER_MS filters out the ordinary start of each frame.
       Sample while suspended, so the timestamp and stack describe the same frame. */
    const char* after = getenv("DOLN_PROFILE_AFTER_MS");
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    LONGLONG threshold = after ? (LONGLONG)(atof(after) * hz.QuadPart / 1000.) : 0;
    extern volatile LONGLONG vi_profile_present;
    for (unsigned n = 1;; n++) {
        Sleep(1);
        SuspendThread(game_thread);
        CONTEXT ctx = {0};
        ctx.ContextFlags = CONTEXT_FULL;
        GetThreadContext(game_thread, &ctx);
        if (threshold > 0) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            LONGLONG last = vi_profile_present;
            if (!last || now.QuadPart - last < threshold) ctx.Rip = 0;
        }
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
        profile_report(n);
        memset(samples, 0, sizeof samples);
    }
}

int main(int argc, char** argv) {
    ULONG kept = 256 * 1024; /* so that on_crash can still run after a stack overflow */
    SetThreadStackGuarantee(&kept);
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
    host_disc_path = argv[1];
    disc = fopen(argv[1], "rb");
    if (!disc) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }
    ppc_mem = VirtualAlloc(NULL, PPC_MEM_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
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
