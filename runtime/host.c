/* Entry point: load the game's DOL from the disc image into guest memory, set up what the IPL and
   apploader leave in low memory, then run the translated __start. */
#include <stdlib.h>
#include "runtime.h"

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif

static FILE* disc;

int disc_read(void* dst, uint64_t offset, uint32_t size) {
    if (offset >= MODS_BASE) return mod_read(dst, offset, size);
    if (_fseeki64(disc, (long long)offset, SEEK_SET)) return 0;
    size_t n = fread(dst, 1, size, disc);
    if (n == size) return 1;
    /* a trimmed image: its unused end is not in the file, the disc reads zeros there (Kirby Air Ride) */
    if (!feof(disc) || offset + size > 0x57058000u) return 0;
    memset((char*)dst + n, 0, size - n);
    return 1;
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

BootParams boot_params;
uint32_t boot_tgc;
static uint8_t* boot_saved;

/* DOLN_BOOT: the file boot_next wrote, or only a place on the disc (hexadecimal) to try a program by itself */
static int boot_read(void) {
    const char* v = getenv("DOLN_BOOT");
    if (!v || !*v) return 1;
    char* end;
    boot_params.at = (uint32_t)strtoul(v, &end, 16);
    if (!*end) return 1;
    FILE* f = fopen(v, "rb");
    int ok = f && fread(&boot_params, 1, sizeof boot_params, f) == sizeof boot_params
             && boot_params.save_lo <= boot_params.save_hi && boot_params.save_hi - boot_params.save_lo <= 0x01800000u
             && (boot_params.save_lo == boot_params.save_hi
                 || (boot_params.save_lo >= 0x80000000u && boot_params.save_hi <= 0x81800000u));
    uint32_t n = ok ? boot_params.save_hi - boot_params.save_lo : 0;
    if (n) ok = (boot_saved = malloc(n)) && fread(boot_saved, 1, n, f) == n;
    if (f) fclose(f);
    if (!ok) fprintf(stderr, "dolnative: cannot read %s\n", v);
    return ok;
}

/* argc, argv: guest strings after the first argument, which the SDK makes itself (the program's place on the disc) */
void boot_next(PPCContext* c, uint32_t at, uint32_t reset_code, uint32_t argc, uint32_t argv, uint32_t save_lo, uint32_t save_hi) {
    static BootParams p;
    char path[MAX_PATH], first[16];
    DWORD len = GetModuleFileNameA(NULL, path, sizeof path);
    char* slash = len && len < sizeof path ? strrchr(path, '\\') : NULL;
    if (!slash || slash - path + sizeof "boot.next" >= sizeof path) ppc_fatal(c, at, "no folder for boot.next");
    strcpy(slash + 1, "boot.next");
    p.at = at, p.reset_code = reset_code, p.exec = argc != 0, p.save_lo = save_lo, p.save_hi = save_hi;
    snprintf(first, sizeof first, "%u", at);
    if (argc) { /* strings from the end down, then the table of their places, then their number; that one's place at +8 */
        if (argc > 64) ppc_fatal(c, argc, "too many arguments for the next program");
        uint32_t top = sizeof p.args, table[64];
        for (uint32_t i = argc; i-- > 0;) {
            const char* s = i ? (const char*)ppc_host(ld32(argv + 4 * (i - 1))) : first;
            uint32_t n = (uint32_t)strlen(s) + 1;
            if (n > top - 0x400) ppc_fatal(c, n, "arguments too long for the next program");
            memcpy(p.args + (top -= n), s, n);
            table[i] = top;
        }
        uint32_t at_table = (top & ~3u) - 4 * (argc + 1);
        for (uint32_t i = 0; i < argc; i++)
            for (int b = 0; b < 4; b++) p.args[at_table + 4 * i + b] = (uint8_t)(table[i] >> (24 - 8 * b));
        for (int b = 0; b < 4; b++) p.args[at_table - 4 + b] = (uint8_t)(argc >> (24 - 8 * b)), p.args[8 + b] = (uint8_t)((at_table - 4) >> (24 - 8 * b));
    }
    FILE* f = fopen(path, "wb");
    int ok = f && fwrite(&p, sizeof p, 1, f) == 1
             && (save_hi == save_lo || fwrite(ppc_host(save_lo), save_hi - save_lo, 1, f) == 1);
    if (f && fclose(f)) ok = 0;
    if (!ok) ppc_fatal(c, at, "cannot write boot.next");
    fprintf(stderr, "dolnative: next program at 0x%08X of the disc, reset code 0x%08X\n", at, reset_code);
    fflush(stderr);
    ExitProcess(DOLN_EXIT_NEXT_PROGRAM);
}

uint32_t dol_code[7][2]; /* the program's instructions: first address and end of its text sections (codes.cpp) */
uint32_t dol_end; /* end of the highest DOL section, bss included: where the arena starts */

static uint32_t load_dol(void) {
    uint8_t hdr[0x440], dh[0x100];
    if (!disc_read(hdr, 0, sizeof hdr)) return 0;
    uint32_t dol = be32(hdr + 0x420);
    if (boot_params.at) {
        uint8_t h[0x38];
        dol = boot_params.at;
        if (!disc_read(h, dol, sizeof h)) return 0;
        if (be32(h) == 0xAE0F38A2u) boot_tgc = dol, dol += be32(h + 0x1C);
    }
    if (!disc_read(dh, dol, sizeof dh)) return 0;
    for (int i = 0; i < 18; i++) {
        uint32_t off = be32(dh + 4 * i), addr = be32(dh + 0x48 + 4 * i), size = be32(dh + 0x90 + 4 * i);
        if (!size) continue;
        if (!disc_read(ppc_host(addr), dol + off, size)) return 0;
        if (addr + size > dol_end) dol_end = addr + size;
        if (i < 7) dol_code[i][0] = addr, dol_code[i][1] = addr + size;
    }
    uint32_t bss = be32(dh + 0xD8), bss_size = be32(dh + 0xDC);
    if (bss + bss_size > dol_end) dol_end = bss + bss_size;
    return be32(dh + 0xE0);
}

/* What the IPL and the apploader leave in low memory (the "boot info" block). */
static void setup_low_memory(void) {
    uint8_t head[4] = {0};
    if (boot_tgc) disc_read(head, (uint64_t)boot_tgc + 8, sizeof head); /* its own disc header */
    disc_read(ppc_host(0x80000000), boot_tgc + (uint64_t)be32(head), 0x20);   /* game id, maker, disc number, version */
    uint8_t fst_max[4] = {0};
    disc_read(fst_max, 0x42C, sizeof fst_max);   /* the biggest FST of the game's discs */
    st32(0x80000020, 0x0D15EA5E);                /* booted normally */
    st32(0x80000024, 1);
    st32(0x80000028, 0x01800000);                /* physical memory size */
    st32(0x8000002C, 3);                         /* retail console */
    st32(0x80000034, (0x81800000u - be32(fst_max)) & ~31u); /* arena high: where the apploader puts the FST */
    if (boot_params.exec) {
        uint32_t args = (ld32(0x80000034) - (uint32_t)sizeof boot_params.args) & ~31u;
        memcpy(ppc_host(args), boot_params.args, sizeof boot_params.args);
        st32(0x80000034, args);
        st32(0x800000F4, args); /* where __start looks for argc and argv */
        if (boot_saved) memcpy(ppc_host(boot_params.save_lo), boot_saved, boot_params.save_hi - boot_params.save_lo);
    }
    disc_read(head, 0, sizeof head); /* the disc's region, not that of a program on it (Zelda Collector's Edition, American: "RELS01") */
    st32(0x800000CC, memchr("PDFSIXYU", head[3], 8) ? 1 : 0); /* video mode of a console of that region: PAL or NTSC */
    if (head[3] == 'J') st16(0x8000206E, 2); /* the SDK asks the video register 0xCC00206E whether the console is Japanese (Shift-JIS system font); fast reads of a register land here, in memory no game uses */
    st32(0x800000F0, 0x01800000);                /* simulated memory size */
    st32(0x800000F8, 162000000);                 /* bus clock: OS_BUS_CLOCK, read inline by OSTicksTo* */
    st32(0x800000FC, 486000000);                 /* CPU clock */
}

/* The game's memory (ppc.h): its addresses, with memory in the parts the console has. An address outside them, which the
   console refuses, gets a page of zeros at its first use, named once: a game's stray read never stops it. */
static LONG WINAPI on_stray(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = r->ExceptionInformation[1] - (uintptr_t)ppc_mem;
    MEMORY_BASIC_INFORMATION m;
    if (at + PPC_MEM_EDGE >= PPC_MEM_SIZE + 2 * PPC_MEM_EDGE || !VirtualQuery(ppc_mem + at, &m, sizeof m)) return EXCEPTION_CONTINUE_SEARCH;
    if (m.State == MEM_COMMIT && m.Protect == PAGE_READWRITE) return EXCEPTION_CONTINUE_EXECUTION; /* by another thread, just now */
    if (m.State != MEM_RESERVE ||
        !VirtualAlloc(ppc_mem + at, 1, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_SEARCH;
    static volatile LONG said;
    if (InterlockedIncrement(&said) <= 20)
        fprintf(stderr, "dolnative: %s outside the console's memory, address 0x%08X (or 0x4, 0x8, 0xC), game lr 0x%08X\n",
                r->ExceptionInformation[0] ? "write" : "read", (uint32_t)at, ppc_current ? ppc_current->lr : 0);
    return EXCEPTION_CONTINUE_EXECUTION;
}
static int memory_init(void) {
    static const struct { uint32_t at, size; } parts[] = {
        {0, 0x01810000}, {0x23800000, 0x01000000}, {PPC_LOCKED_OFF, 0x10000}, {PPC_ARAM_OFF, 0x01010000}, {0x3E000000, 0x02010000}};
    /* (a field read past the end of a part reads 0) watched: redraw.c */
    ppc_mem = VirtualAlloc(NULL, PPC_MEM_SIZE + 2 * PPC_MEM_EDGE, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    if (ppc_mem) ppc_mem += PPC_MEM_EDGE;
    for (int i = 0; ppc_mem && i < 5; i++)
        if (!VirtualAlloc(ppc_mem + parts[i].at, parts[i].size, MEM_COMMIT, PAGE_READWRITE)) return 0;
    AddVectoredExceptionHandler(1, on_stray);
    return ppc_mem != NULL;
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
    if (data - (uintptr_t)ppc_mem < PPC_MEM_SIZE + PPC_MEM_EDGE)
        fprintf(stderr, "dolnative: that is the game's address 0x%llX (or 0x4, 0x8, 0xC)\n", (unsigned long long)(data - (uintptr_t)ppc_mem));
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

/* DOLN_BREAK=<guest address>[=<value>] (hex): who writes that word (only when it becomes the value, if given), with the
   processor's own write breakpoint: the game runs at full speed. The first 8 writes. */
static uint32_t break_at, break_value;
static int break_any;
static LONG WINAPI on_write(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !break_at) return EXCEPTION_CONTINUE_SEARCH;
    e->ContextRecord->Dr6 = 0;
    static int n;
    if ((break_any || ld32(break_at) == break_value) && n++ < 8) {
        fprintf(stderr, "dolnative: write to 0x%08X, now 0x%08X (last native %s)\n", break_at, ld32(break_at), ppc_last_native);
        on_crash(e);
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}
static DWORD WINAPI set_break(void* arg) { /* on every thread of the program: sound, disc and GPU threads write too */
    (void)arg;
    static DWORD done[256];
    fprintf(stderr, "dolnative: watching writes to 0x%08X\n", break_at);
    for (int n = 0;; Sleep(5)) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 e = {sizeof e};
        for (BOOL more = Thread32First(snap, &e); more && n < 256; more = Thread32Next(snap, &e)) {
            int known = e.th32OwnerProcessID != GetCurrentProcessId() || e.th32ThreadID == GetCurrentThreadId();
            for (int i = 0; i < n && !known; i++) known = done[i] == e.th32ThreadID;
            HANDLE t = known ? NULL : OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, e.th32ThreadID);
            if (!t) continue;
            CONTEXT ctx = {0};
            ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            SuspendThread(t);
            GetThreadContext(t, &ctx);
            ctx.Dr0 = (DWORD64)ppc_host(break_at);
            ctx.Dr7 = 1u | 1u << 16 | 3u << 18; /* breakpoint 0 on, writes, 4 bytes */
            SetThreadContext(t, &ctx);
            ResumeThread(t);
            CloseHandle(t);
            done[n++] = e.th32ThreadID;
        }
        CloseHandle(snap);
    }
}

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
   offset for llvm-symbolizer.
   DOLN_PROFILE_BUSY=1: samples taken while the thread waits are left out, the percentages are of its work.
   DOLN_PROFILE_THREAD=other: the busiest of the other threads instead (the one that hands the images to Dawn). */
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
/* who calls the function a sample ends in: memcpy says nothing by itself */
typedef struct { uint64_t addr, from; unsigned times; } Caller;
static Caller callers[1 << 15];
static void count_caller(uint64_t a, uint64_t from) {
    unsigned h = (unsigned)((a * 0x9E3779B97F4A7C15ull ^ from * 0xC2B2AE3D27D4EB4Full) >> 49);
    for (unsigned tries = 0; tries < 64; tries++, h = (h + 1) & 0x7FFF) {
        if (callers[h].times && (callers[h].addr != a || callers[h].from != from)) continue;
        callers[h].addr = a, callers[h].from = from, callers[h].times++;
        return;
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

typedef struct { char name[200]; unsigned self, total; } FnSample;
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
    if (SymFromAddr(GetCurrentProcess(), addr, &disp, sym)) {
        DWORD64 base;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(addr, &base, NULL);
        /* a static function is not in the PDB: the name found is that of a public one before it (chained entries of the
           same function: named by that one too, so the offset is shown with it) */
        if (fn && base + fn->BeginAddress > addr - disp) snprintf(out, size, "%s!%s +0x%llx", m, sym->Name, (unsigned long long)(base + fn->BeginAddress - (addr - disp)));
        else snprintf(out, size, "%s!%s", m, sym->Name);
    }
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
        char name[200];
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
    char buf[200];
    static FnSample pairs[4096];
    const int functions = fn_count;
    qsort(fn_samples, fn_count, sizeof(FnSample), by_fn_self);
    for (int i = 0; i < 30 && i < fn_count; i++)
        fprintf(stderr, "  profile self %5.1f%% %s\n", 100.0 * fn_samples[i].self / frames, fn_samples[i].name);
    for (int i = 0; i < 24; i++) { /* the instructions themselves, for llvm-objdump */
        unsigned best = 0;
        for (unsigned k = 1; k < (1u << 16); k++) if (samples[k].self > samples[best].self) best = k;
        if (!samples[best].self) break;
        fn_name(samples[best].addr, buf, sizeof buf);
        HMODULE mod = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)samples[best].addr, &mod);
        fprintf(stderr, "  profile at %5.1f%% %s 0x%llx\n", 100.0 * samples[best].self / frames, buf, (unsigned long long)(samples[best].addr - (uintptr_t)mod));
        samples[best].self = 0;
    }
    fn_count = 0; /* the same table once more, a pair a line */
    for (unsigned i = 0; i < (1u << 15); i++) {
        if (!callers[i].times) continue;
        char name[200], from[96];
        fn_name(callers[i].addr, buf, sizeof buf);
        fn_name(callers[i].from, from, sizeof from);
        snprintf(name, sizeof name, "%.90s <- %s", buf, from);
        int k = 0;
        while (k < fn_count && strcmp(pairs[k].name, name)) k++;
        if (k == fn_count) {
            if (fn_count == 4096) continue;
            strcpy(pairs[fn_count].name, name);
            pairs[fn_count++].self = 0;
        }
        pairs[k].self += callers[i].times;
        callers[i].times = 0;
    }
    qsort(pairs, fn_count, sizeof(FnSample), by_fn_self);
    for (int i = 0; i < 40 && i < fn_count; i++)
        fprintf(stderr, "  profile from %5.1f%% %s\n", 100.0 * pairs[i].self / frames, pairs[i].name);
    fn_count = functions;
    qsort(fn_samples, fn_count, sizeof(FnSample), by_fn_total);
    for (int i = 0; i < 40 && i < fn_count; i++)
        fprintf(stderr, "  profile total %5.1f%% %s\n", 100.0 * fn_samples[i].total / frames, fn_samples[i].name);
    (void)n;
}
/* the thread of this program, other than the game's and the caller's, that worked most so far */
static HANDLE busiest_other(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0), best = NULL;
    THREADENTRY32 e = {sizeof e};
    ULONG64 most = 0;
    for (BOOL more = Thread32First(snap, &e); more; more = Thread32Next(snap, &e)) {
        if (e.th32OwnerProcessID != GetCurrentProcessId() || e.th32ThreadID == GetCurrentThreadId() || e.th32ThreadID == GetThreadId(game_thread)) continue;
        HANDLE t = OpenThread(THREAD_ALL_ACCESS, FALSE, e.th32ThreadID);
        ULONG64 cycles = 0;
        if (t && QueryThreadCycleTime(t, &cycles) && cycles > most) {
            if (best) CloseHandle(best);
            best = t, most = cycles;
        } else if (t) CloseHandle(t);
    }
    CloseHandle(snap);
    return best;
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
    const int busy = getenv("DOLN_PROFILE_BUSY") != NULL;
    HANDLE thread = getenv("DOLN_PROFILE_THREAD") ? busiest_other() : NULL;
    if (!thread) thread = game_thread;
    /* not at each tick: the game's own waits end at the ticks too, and their code was then seen far more than it runs */
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    uint64_t seed = 88172645463325252ull;
    for (unsigned n = 1;; n++) {
        seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)(5000 + seed % 10007); /* 0.5 to 1.5 ms */
        if (timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(timer, INFINITE);
        else Sleep(1);
        SuspendThread(thread);
        CONTEXT ctx = {0};
        ctx.ContextFlags = CONTEXT_FULL;
        GetThreadContext(thread, &ctx);
        if (busy && ctx.Rip) { /* in a system call (syscall; ret): most are waits */
            static HMODULE nt;
            if (!nt) nt = GetModuleHandleA("ntdll.dll");
            static uint64_t waits[8];
            if (!waits[0]) {
                static const char* const names[] = {"NtWaitForSingleObject", "NtWaitForMultipleObjects", "NtDelayExecution", "NtWaitForAlertByThreadId", "NtRemoveIoCompletion", "NtWaitForWorkViaWorkerFactory", "NtWaitForKeyedEvent"};
                for (int i = 0; i < 7; i++) waits[i] = (uint64_t)(uintptr_t)GetProcAddress(nt, names[i]);
            }
            for (int i = 0; i < 7; i++) if (waits[i] && ctx.Rip - waits[i] < 32) ctx.Rip = 0;
        }
        if (threshold > 0) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            LONGLONG last = vi_profile_present;
            if (!last || now.QuadPart - last < threshold) ctx.Rip = 0;
        }
        uint64_t leaf = 0;
        __try { /* stopped anywhere, its stack may not be one */
        for (int i = 0; i < 16 && ctx.Rip; i++) {
            count(ctx.Rip, i == 0);
            if (i == 0) leaf = ctx.Rip;
            else if (i == 1) count_caller(leaf, ctx.Rip);
            DWORD64 base;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, NULL);
            if (!fn) { ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8; continue; }
            void* handler;
            DWORD64 frame;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handler, &frame, NULL);
        }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        ResumeThread(thread);
        if (n % 8000) continue; /* ~10 s with Sleep's granularity */
        profile_report(n);
        memset(samples, 0, sizeof samples);
    }
}

/* DOLN_CONSOLE=1, the original console: its picture (640x480, 4:3, its own filter, nothing added), no image between two of
   the game's, its drive's speed, its pads read once a field, each image shown at the retrace that showed it there. What
   else was chosen for these gives way */
int console_mode;
static void console_start(void) {
    static const char* const as[] = {"DOLN_SCALE=1", "DOLN_ASPECT=fit", "DOLN_MSAA=1", "DOLN_ANISOTROPY=1", "DOLN_TARGET_FPS=0", "DOLN_SMS_FPS=0"};
    const char* on = getenv("DOLN_CONSOLE");
    console_mode = on && atoi(on);
    for (unsigned i = 0; console_mode && i < sizeof as / sizeof *as; i++) _putenv(as[i]);
}

/* The program read from the disk ahead of its use: Windows reads a page of code the first time it runs, and a scene that
   uses much code for the first time waited for all of it (Twilight Princess links 16 modules at once: up to 1.4 s).
   A hint only: the pages go to the memory Windows takes back when it needs it. DOLN_CODE_AHEAD=0: without it */
static DWORD WINAPI code_ahead(void* arg) {
    const char* v = getenv("DOLN_CODE_AHEAD");
    if (v && *v == '0') return 0;
    typedef BOOL(WINAPI * Prefetch)(HANDLE, ULONG_PTR, void*, ULONG); /* Windows 8 and later */
    union { FARPROC any; Prefetch prefetch; } f = {GetProcAddress(GetModuleHandleA("kernel32.dll"), "PrefetchVirtualMemory")};
    HMODULE parts[2] = {GetModuleHandleA(NULL), GetModuleHandleA("game.dll")};
    for (int i = 0; f.any && i < 2; i++) {
        if (!parts[i]) continue;
        uint8_t* at = (uint8_t*)parts[i];
        size_t size = ((IMAGE_NT_HEADERS*)(at + ((IMAGE_DOS_HEADER*)at)->e_lfanew))->OptionalHeader.SizeOfImage;
        for (size_t done = 0; done < size; done += 4 << 20) { /* 4 MB at a time: the game's own reads pass in between */
            struct { void* at; size_t size; } range = {at + done, size - done < 4 << 20 ? size - done : 4 << 20};
            if (!f.prefetch(GetCurrentProcess(), 1, &range, 0)) return 1;
        }
    }
    return arg != NULL;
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
    console_start();
#ifdef DOLN_ENGINE
    extern int engine_load_game(void); /* engine_game.c */
    if (!engine_load_game()) return 1;
#endif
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
    if (!memory_init()) {
        fprintf(stderr, "no room for the game's memory\n");
        return 1;
    }
#ifdef DOLN_ENGINE
    extern uint8_t** engine_game_mem;
    *engine_game_mem = ppc_mem;
#endif
    if (!boot_read()) return 1;
    uint32_t entry = load_dol();
    if (!entry) {
        fprintf(stderr, "no DOL in %s\n", argv[1]);
        return 1;
    }
    setup_low_memory();
    extern void vi_start(void);
    ppc_guest_lock_init(); /* this thread runs the game */
    if (getenv("DOLN_WATCHDOG") || getenv("DOLN_PROFILE") || getenv("DOLN_BREAK"))
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &game_thread, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
    if (getenv("DOLN_WATCHDOG")) CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    if (getenv("DOLN_BREAK")) {
        char* end;
        break_at = (uint32_t)strtoul(getenv("DOLN_BREAK"), &end, 16) & ~3u;
        break_any = *end != '=';
        if (!break_any) break_value = (uint32_t)strtoul(end + 1, NULL, 16);
        AddVectoredExceptionHandler(1, on_write);
        CreateThread(NULL, 0, set_break, NULL, 0, NULL);
    }
    if (getenv("DOLN_PROFILE")) CreateThread(NULL, 0, profiler, NULL, 0, NULL);
    CloseHandle(CreateThread(NULL, 0, code_ahead, NULL, 0, NULL));
    vi_start();

    static PPCContext main_ctx;
    ppc_current = &main_ctx;
    fprintf(stderr, "dolnative: entry 0x%08X, DOL ends at 0x%08X\n", entry, dol_end);
    ppc_call_indirect(&main_ctx, entry);
    fprintf(stderr, "dolnative: __start returned\n");
    return 0;
}
