/* State and helpers used by the C that tools/recomp.py generates. Same header for every game. */
#pragma once
#include <math.h>
#include <float.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* A game is one program with the engine (CMakeLists.txt), or, in the package for players, a game.dll next to an engine
   compiled beforehand (tools/engine.py). DOLN_GAME: this file is part of that game.dll; DOLN_ENGINE: of that engine */
#ifdef DOLN_GAME
#define PPC_ENGINE_DATA extern __declspec(dllimport)
#else
#define PPC_ENGINE_DATA extern
#endif
#ifdef DOLN_ENGINE
#define PPC_GAME_TABLE(type, table, count) extern const type* table; extern unsigned count /* set by engine_game.c */
#else
#define PPC_GAME_TABLE(type, table, count) extern const type table[]; extern const unsigned count
#endif

typedef union { double d; uint64_t u; } PPCFReg;

typedef struct PPCContext {
    uint32_t r[32];
    PPCFReg f[32];   /* ps0 */
    double ps1[32];
    uint32_t cr, lr, ctr, xer_ca, xer_so, fpscr, msr;
    uint32_t gqr[8];
    uint32_t sr[16];
    uint32_t spr[2];    /* XER's low bits (byte count) only */
} PPCContext;

/* SPRs of the CPU itself (HID0/2, WPAR, DMA, L2CR...): shared by every thread, as on the console.
   Stored, never acted on natively. */
PPC_ENGINE_DATA uint32_t ppc_sprs[1024];

typedef void (*PPCFunc)(PPCContext* ctx);
typedef struct { uint32_t addr; PPCFunc fn; const char* name; } PPCFuncEntry;
PPC_GAME_TABLE(PPCFuncEntry, ppc_funcs, ppc_func_count); /* sorted by address, generated table.c */
/* Global variables of the game named by its symbols, for natives (generated table.c; 0 when unnamed) */
typedef struct { const char* name; uint32_t addr; } PPCVar;
PPC_GAME_TABLE(PPCVar, ppc_vars, ppc_var_count);
uint32_t ppc_var(const char* name);

/* RELs: code is translated at a virtual address per module; relocated constants use RB(module, section),
   the address where the game loaded that section (filled when the game links it, runtime/rel.c). */
typedef struct { uint32_t module, section, vbase, size; } PPCRelSection;
typedef struct { uint32_t index, id, text_size, bss_size; const char* name; uint32_t fixed; } PPCRelModule; /* fixed: a Camelot overlay's address */
PPC_GAME_TABLE(PPCRelSection, ppc_rel_sections, ppc_rel_section_count);
PPC_GAME_TABLE(PPCRelModule, ppc_rel_modules, ppc_rel_module_count);
#define PPC_REL_MAX_SECTIONS 32
#define PPC_REL_MAX_MODULES 1024 /* translation indexes: TP has 623 RELs */
PPC_ENGINE_DATA uint32_t ppc_rel_bases[];
#define RB(m, s) ppc_rel_bases[(m) * PPC_REL_MAX_SECTIONS + (s)]

/* Provided by the runtime. */
#ifdef PPC_GENERATED /* a game's code: never moved while it runs, which spares it a load after every store */
extern uint8_t* const ppc_mem;
#else
extern uint8_t* ppc_mem; /* (a game.dll has its own copy) */
#endif
void ppc_call_indirect(PPCContext* ctx, uint32_t addr);
#define PPC_NOP_FUNC 0x00000004u /* a guest function pointer the runtime hands out that does nothing */
void ppc_fatal(PPCContext* ctx, uint32_t addr, const char* what);
void ppc_print_callers(PPCContext* ctx);
void ppc_hardware_access(uint32_t addr);
uint64_t ppc_timebase(PPCContext* ctx);
uint64_t ppc_clock(void);
/* a loop's branch back: the interrupts the game has not let in for a while (natives_thread.c) */
PPC_ENGINE_DATA volatile int ppc_late;
void ppc_interrupt(PPCContext* ctx);
#define PPC_POLL(c) do { if (ppc_late) ppc_interrupt(c); } while (0)
void ppc_stack_jump(PPCContext* ctx, uint32_t target, int saves, uint32_t sp, uint32_t lr); /* longjmp.c */
/* scripts that wait by copying their stack away (longjmp.c) */
void ppc_task_start(PPCContext* ctx, uint32_t task, uint32_t target);
void ppc_task_resume(PPCContext* ctx, uint32_t task);
void ppc_lc_dma(void); /* natives_lc.c */
void ppc_spin(PPCContext* ctx); /* one pass of a loop that waits for an interrupt (natives_thread.c) */
void ppc_idle(PPCContext* ctx, long long seen[2]);
void ppc_saved_register(const char* function, int reg, int context); /* a translation checked (tools/saved_registers.py) */
void ppc_ask(PPCContext* ctx, long long seen[5]); /* the retrace count read, perhaps in a loop (natives_thread.c) */
void ppc_poll_wait(PPCContext* ctx, long long seen[2]); /* an SDK status read that may be polled (natives_thread.c) */
void ppc_loop(PPCContext* ctx, long long seen[2]); /* the back-edge of a loop that never returns (natives_thread.c) */

/* setjmp-like guest functions (runtime/longjmp.c): the generated call site takes a host setjmp. */
jmp_buf* ppc_setjmp_slot(PPCContext* ctx, uint32_t guest_buf);
/* C++ catch blocks: a function that has some takes this host setjmp on entry (keyed by its caller's stack pointer,
   its frame's back chain); the game's ExPPC_LongJump (GCC: __sjthrow), once the registers are back, jumps there with the
   handler in ppc_catch_pc */
jmp_buf* ppc_catch_slot(uint32_t entry_sp);
PPC_ENGINE_DATA uint32_t ppc_catch_pc;
void ppc_catch_jump(PPCContext* ctx);
jmp_buf* ppc_task_slot(PPCContext* ctx); /* on entry of the function that writes a waiting script's registers */
void ppc_setjmp_resumed(PPCContext* ctx);
/* Windows' longjmp unwinds the stack when the buffer names a frame; a coroutine jump only needs the
   registers back (like the guest's), so the frame is cleared once setjmp has filled the buffer. */
#ifdef _WIN64
#define PPC_SETJMP_TAKEN(hb) (((_JUMP_BUFFER*)(hb))->Frame = 0)
#else
#define PPC_SETJMP_TAKEN(hb) ((void)(hb))
#endif

/* A native replacement for the game function of the same name (picked up by tools/recomp.py --natives). */
PPC_ENGINE_DATA const char* ppc_last_native; /* for crash reports: the native that ran last */
#define PPC_NATIVE(name)                                                         \
    static void name##_native(PPCContext* __restrict c);                         \
    void g_##name(PPCContext* __restrict c) { ppc_last_native = #name; name##_native(c); } \
    static void name##_native(PPCContext* __restrict c)

/* A native added after games were translated: an older translation keeps its own g_name (no duplicate symbol),
   a newer one, which leaves g_name out, gets this one through the linker's alternate name. g_name_orig only has to link
   where g_name is not this one: it is never called there */
#define PPC_NATIVE_LATE(name)                                                    \
    static void name##_native(PPCContext* __restrict c);                         \
    void dn_##name(PPCContext* __restrict c) { ppc_last_native = #name; name##_native(c); } \
    __pragma(comment(linker, "/alternatename:g_" #name "=dn_" #name))            \
    __pragma(comment(linker, "/alternatename:g_" #name "_orig=dn_" #name))       \
    static void name##_native(PPCContext* __restrict c)

#if defined(_MSC_VER) && !defined(__clang__)
#error "use clang-cl: the generated code relies on __builtin_bswap and __builtin_clz"
#endif

/* The game's memory lies where its addresses say, but for their two top bits: MEM1 (24 MiB) is the same at 0x0, 0x8 and
   0xC. 1 GiB of addresses is reserved for it (host.c), and only these parts of it hold memory: MEM1, the page F-Zero GX
   maps at 0x23800000 (games/av_native.c), the locked cache (16 KiB at 0xE0000000), ARAM, which Spider-Man 2 maps at
   0xF0000000 (its page faults bring in the ARAM page of the same offset), and the VM library's virtual range (0x7E000000-
   0x7FFFFFFF, paged from ARAM on the console).
   Hardware registers (0xCC00xxxx) are never emulated: touching them names the guilty function. */
#define PPC_AT(a) (ppc_mem + ((a) & 0x3FFFFFFFu))
#define PPC_MEM_SIZE 0x40000000u
#define PPC_MEM_EDGE 0x10000u /* reserved before and after: what an instruction's distance reaches from a register at either end */
#define PPC_LOCKED_OFF 0x20000000u
#define PPC_ARAM_OFF 0x30000000u
uint8_t* ppc_hardware_host(uint32_t addr); /* a scratch page while ppc_hw_ignore, else ppc_hardware_access */
PPC_ENGINE_DATA uint8_t ppc_efb[0x400000];          /* the EFB as the CPU sees it at 0xC8000000 (GXPokeARGB): x << 2 | y << 12 */
PPC_ENGINE_DATA int ppc_efb_poked;
PPC_ENGINE_DATA int ppc_hw_ignore;
static inline uint8_t* ppc_host(uint32_t a) {
    if (__builtin_expect(((a >> 24) | 4) == 0xCC, 0)) return ppc_hardware_host(a); /* registers, and the EFB (0xC8) */
    return PPC_AT(a);
}
#ifdef DOLN_FAST_MEM
static inline uint8_t* ppc_host_rd(uint32_t a) {
    return PPC_AT(a);
}
#else
#define ppc_host_rd ppc_host
#endif
static inline uint8_t  ld8(uint32_t a)  { return *ppc_host_rd(a); }
static inline uint16_t ld16(uint32_t a) { uint16_t v; memcpy(&v, ppc_host_rd(a), 2); return __builtin_bswap16(v); }
static inline uint32_t ld32(uint32_t a) { uint32_t v; memcpy(&v, ppc_host_rd(a), 4); return __builtin_bswap32(v); }
static inline uint64_t ld64(uint32_t a) { uint64_t v; memcpy(&v, ppc_host_rd(a), 8); return __builtin_bswap64(v); }
/* Stores to 0xCC008000 are the game's own GX calls inlined by the SDK headers (GXPosition3f32...):
   they go to the renderer's command buffer, like the SDK functions do. */
void ppc_gx_pipe(uint32_t a, uint64_t v, int size);
/* Whole CP / XF register writes the recompiler found among those stores (tools/recomp.py pipe_commands) */
void gx_pipe_cp(uint32_t reg, uint32_t v);
void gx_pipe_xf(uint32_t addr, uint32_t v);
PPC_ENGINE_DATA uint32_t gx_pipe_dl_addr; /* CALL_DL: its address, kept until its size is written */
void gx_pipe_call_dl(uint32_t addr, uint32_t size);
/* one test for both: 0xCC, and 0xC8 (the EFB), which ppc_host sends to ppc_hardware_host */
#define PPC_PIPE(a, v, n) if (__builtin_expect(((a >> 24) | 4) == 0xCC, 0)) { \
        if (__builtin_constant_p(a) && (a >> 24) == 0xCC) ppc_gx_pipe(a, v, n); else ppc_store_away(a, v, n); return; }
/* An address only known while playing, and it is one of those: rare. A call that keeps the registers of the function around it
   (preserve_most), which would otherwise save some on the stack for every store it holds */
static __attribute__((noinline, cold, preserve_most, unused)) void ppc_store_away(uint32_t a, uint64_t v, int n) {
    if ((a >> 24) == 0xCC) { ppc_gx_pipe(a, v, n); return; }
    v = __builtin_bswap64(v << (64 - 8 * n));
    memcpy(ppc_hardware_host(a), &v, n);
}
static inline void st8(uint32_t a, uint8_t v)   { PPC_PIPE(a, v, 1) *PPC_AT(a) = v; }
static inline void st16(uint32_t a, uint16_t v) { PPC_PIPE(a, v, 2) v = __builtin_bswap16(v); memcpy(PPC_AT(a), &v, 2); }
static inline void st32(uint32_t a, uint32_t v) { PPC_PIPE(a, v, 4) v = __builtin_bswap32(v); memcpy(PPC_AT(a), &v, 4); }
static inline void st64(uint32_t a, uint64_t v) { PPC_PIPE(a, v, 8) v = __builtin_bswap64(v); memcpy(PPC_AT(a), &v, 8); }

/* The same for an address from the stack or small data pointers (tools/recomp.py), never the registers nor the pipe: no test */
static inline void st8_sp(uint32_t a, uint8_t v)   { *PPC_AT(a) = v; }
static inline void st16_sp(uint32_t a, uint16_t v) { v = __builtin_bswap16(v); memcpy(PPC_AT(a), &v, 2); }
static inline void st32_sp(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(PPC_AT(a), &v, 4); }
static inline void st64_sp(uint32_t a, uint64_t v) { v = __builtin_bswap64(v); memcpy(PPC_AT(a), &v, 8); }

/* The same for a register and the distance that the instruction holds (tools/recomp.py), as nearly all the accesses of a game:
   only the register goes through the mask, once for all the fields read or written through it, and the distance is part of
   the processor's instruction. What a register next to an end of the addresses reaches past it is kept too (host.c) */
#ifdef DOLN_FAST_MEM
static inline uint8_t* ppc_near(uint32_t b, int32_t o) { return ppc_mem + (b & 0x3FFFFFFFu) + (ptrdiff_t)o; }
static inline uint8_t  ld8o(uint32_t b, int32_t o)  { return *ppc_near(b, o); }
static inline uint16_t ld16o(uint32_t b, int32_t o) { uint16_t v; memcpy(&v, ppc_near(b, o), 2); return __builtin_bswap16(v); }
static inline uint32_t ld32o(uint32_t b, int32_t o) { uint32_t v; memcpy(&v, ppc_near(b, o), 4); return __builtin_bswap32(v); }
static inline uint64_t ld64o(uint32_t b, int32_t o) { uint64_t v; memcpy(&v, ppc_near(b, o), 8); return __builtin_bswap64(v); }
static inline void st8o_sp(uint32_t b, int32_t o, uint8_t v)   { *ppc_near(b, o) = v; }
static inline void st16o_sp(uint32_t b, int32_t o, uint16_t v) { v = __builtin_bswap16(v); memcpy(ppc_near(b, o), &v, 2); }
static inline void st32o_sp(uint32_t b, int32_t o, uint32_t v) { v = __builtin_bswap32(v); memcpy(ppc_near(b, o), &v, 4); }
static inline void st64o_sp(uint32_t b, int32_t o, uint64_t v) { v = __builtin_bswap64(v); memcpy(ppc_near(b, o), &v, 8); }
/* (an address known when compiling is tested whole; else its register: a distance never leaves the registers' 16 MB) */
#define PPC_PIPE_NEAR(b, o, v, n) if (__builtin_expect((((__builtin_constant_p(b) ? b + (uint32_t)o : b) >> 24) | 4) == 0xCC, 0)) { \
        const uint32_t a = b + (uint32_t)o; \
        if (__builtin_constant_p(b) && (a >> 24) == 0xCC) ppc_gx_pipe(a, v, n); else ppc_store_away(a, v, n); return; }
static inline void st8o(uint32_t b, int32_t o, uint8_t v)   { PPC_PIPE_NEAR(b, o, v, 1) st8o_sp(b, o, v); }
static inline void st16o(uint32_t b, int32_t o, uint16_t v) { PPC_PIPE_NEAR(b, o, v, 2) st16o_sp(b, o, v); }
static inline void st32o(uint32_t b, int32_t o, uint32_t v) { PPC_PIPE_NEAR(b, o, v, 4) st32o_sp(b, o, v); }
static inline void st64o(uint32_t b, int32_t o, uint64_t v) { PPC_PIPE_NEAR(b, o, v, 8) st64o_sp(b, o, v); }
#else
#define PPC_NEAR(n) \
    static inline uint##n##_t ld##n##o(uint32_t b, int32_t o) { return ld##n(b + (uint32_t)o); } \
    static inline void st##n##o(uint32_t b, int32_t o, uint##n##_t v) { st##n(b + (uint32_t)o, v); } \
    static inline void st##n##o_sp(uint32_t b, int32_t o, uint##n##_t v) { st##n##_sp(b + (uint32_t)o, v); }
PPC_NEAR(8)
PPC_NEAR(16)
PPC_NEAR(32)
PPC_NEAR(64)
#undef PPC_NEAR
#endif

static inline float    u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t f2u(float f)    { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline double   u2d(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }

/* Condition register: field n holds LT GT EQ SO in bits 31-4n .. 28-4n. The ..v functions give a field's value: in most
   functions a field is a C variable (tools/saved_registers.py). */
static inline void cr_set(PPCContext* c, int n, uint32_t bits) {
    int sh = 28 - 4 * n;
    c->cr = (c->cr & ~(0xFu << sh)) | (bits << sh);
}
static inline uint32_t cr_setv(PPCContext* c, uint32_t bits) { (void)c; return bits; }
/* (& 1: xer_so is never anything else, and the compiler, once told, reads it no more where only LT, GT or EQ is tested) */
static inline uint32_t cmp_sv(PPCContext* c, int32_t a, int32_t b) { return (a < b ? 8u : a > b ? 4u : 2u) | (c->xer_so & 1); }
static inline uint32_t cmp_uv(PPCContext* c, uint32_t a, uint32_t b) { return (a < b ? 8u : a > b ? 4u : 2u) | (c->xer_so & 1); }
static inline uint32_t cmp_fv(PPCContext* c, double a, double b) {
    uint32_t bits = a < b ? 8u : a > b ? 4u : a == b ? 2u : 1u;
#ifndef PPC_NO_FPCC /* nothing in this game reads the comparison there (recomp.py's self.fprf) */
    c->fpscr = (c->fpscr & ~0xF000u) | (bits << 12);
#endif
    (void)c;
    return bits;
}
static inline void cmp_s(PPCContext* c, int n, int32_t a, int32_t b) { cr_set(c, n, cmp_sv(c, a, b)); }
static inline void cmp_u(PPCContext* c, int n, uint32_t a, uint32_t b) { cr_set(c, n, cmp_uv(c, a, b)); }
static inline void cmp_f(PPCContext* c, int n, double a, double b) { cr_set(c, n, cmp_fv(c, a, b)); }
static inline uint32_t cr_bit(PPCContext* c, int bi) { return (c->cr >> (31 - bi)) & 1u; }
static inline void cr_put(PPCContext* c, int bi, uint32_t v) {
    c->cr = (c->cr & ~(1u << (31 - bi))) | ((v & 1u) << (31 - bi));
}

static inline uint32_t rotl32(uint32_t v, uint32_t n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }

/* Floating point. Gekko computes single ops in double and rounds once to single. */
static inline double rs(double x) { return (double)(float)x; }
#if !defined(__FMA__) && !defined(__cplusplus)
/* sse2 profile: fma() is a call into the C library, 100 times the cost of the instruction. The product of two singles
   fits a double whole, so a * c + b is rounded once too: the same bits */
static inline double ppc_fma(double a, double c, double b) {
    return (double)(float)a == a && (double)(float)c == c ? a * c + b : fma(a, c, b);
}
#define fma ppc_fma
#endif
static inline uint64_t fctiw(double x, int trunc) {
    int32_t v;
    if (x != x) v = INT32_MIN;
    else if (x >= 2147483647.0) v = INT32_MAX;
    else if (x <= -2147483648.0) v = INT32_MIN;
    else v = (int32_t)(trunc ? x : nearbyint(x));
    return 0xFFF8000000000000ull | (uint32_t)v;
}
/* Gekko's estimate, bit for bit (32 segments: start, slope). The games' own Newton step then rounds as on the console:
   from an exact root the product of a normalised vector with itself could come out just over 1, and its acos was not a
   number (Mario Party 7, m724: camera and characters gone, a black picture) */
static inline double frsqrte(double x) {
    static const struct { uint32_t base, slope; } seg[32] = {
        {0x3FFA000, 0x7A4}, {0x3C29000, 0x700}, {0x38AA000, 0x670}, {0x3572000, 0x5F2}, {0x3279000, 0x584}, {0x2FB7000, 0x524},
        {0x2D26000, 0x4CC}, {0x2AC0000, 0x47E}, {0x2881000, 0x43A}, {0x2665000, 0x3FA}, {0x2468000, 0x3C2}, {0x2287000, 0x38E},
        {0x20C1000, 0x35E}, {0x1F12000, 0x332}, {0x1D79000, 0x30A}, {0x1BF4000, 0x2E6}, {0x1A7E800, 0x568}, {0x17CB800, 0x4F3},
        {0x1552800, 0x48D}, {0x130C000, 0x435}, {0x10F2000, 0x3E7}, {0x0EFF000, 0x3A2}, {0x0D2E000, 0x365}, {0x0B7C000, 0x32E},
        {0x09E5000, 0x2FC}, {0x0867000, 0x2D0}, {0x06FF000, 0x2A8}, {0x05AB800, 0x283}, {0x046A000, 0x261}, {0x0339800, 0x243},
        {0x0218800, 0x226}, {0x0105800, 0x20B}};
    if (!(x >= DBL_MIN && x <= DBL_MAX)) return 1.0 / sqrt(x); /* 0, infinite, negative, not a number, denormal */
    uint64_t u;
    memcpy(&u, &x, 8);
    uint32_t e = (uint32_t)(u >> 52), i = (uint32_t)(u >> 37) & 0x7FFF, k = i >> 11 | (e & 1 ? 0 : 16);
    u = (uint64_t)((3068 - e) >> 1) << 52 | (uint64_t)(seg[k].base - seg[k].slope * (i & 2047)) << 26;
    memcpy(&x, &u, 8);
    return x;
}
/* Its estimate of 1 / x, the same way (each segment within 1/4096 of the exact value, as the manual says) */
static inline double fres(double x) {
    static const struct { uint32_t base, slope; } seg[32] = {
        {0x7FF800, 0x3E1}, {0x783800, 0x3A7}, {0x70EA00, 0x371}, {0x6A0800, 0x340}, {0x638800, 0x313}, {0x5D6200, 0x2EA},
        {0x579000, 0x2C4}, {0x520800, 0x2A0}, {0x4CC800, 0x27F}, {0x47CA00, 0x261}, {0x430800, 0x245}, {0x3E8000, 0x22A},
        {0x3A2C00, 0x212}, {0x360800, 0x1FB}, {0x321400, 0x1E5}, {0x2E4A00, 0x1D1}, {0x2AA800, 0x1BE}, {0x272C00, 0x1AC},
        {0x23D600, 0x19B}, {0x209E00, 0x18B}, {0x1D8800, 0x17C}, {0x1A9000, 0x16E}, {0x17AE00, 0x15B}, {0x14F800, 0x15B},
        {0x124400, 0x143}, {0x0FBE00, 0x143}, {0x0D3800, 0x12D}, {0x0ADE00, 0x12D}, {0x088400, 0x11A}, {0x065000, 0x11A},
        {0x041C00, 0x108}, {0x020C00, 0x106}};
    uint64_t u;
    memcpy(&u, &x, 8);
    uint32_t e = (uint32_t)(u >> 52) & 0x7FF, i = (uint32_t)(u >> 37) & 0x7FFF;
    if (e - 898 > 250) return 1.0 / x; /* 0, infinite, not a number, or a result a normal single does not hold */
    u = (u & 1ull << 63) | (uint64_t)(2045 - e) << 52 | (uint64_t)(seg[i >> 10].base - (seg[i >> 10].slope * (i & 1023) + 1) / 2) << 29;
    memcpy(&x, &u, 8);
    return x;
}
static inline double fsel(double a, double b, double c) { return a >= 0.0 ? b : c; }
/* FPSCR[FPRF] (bits 15-19) from a result: C FL FG FE FU, read back by mcrfs (recomp.py's self.fprf) */
static inline uint32_t fprf(uint32_t fpscr, double x, int single) {
    uint32_t k, neg = signbit(x) != 0;
    if (x != x) k = 0x11;
    else if (isinf(x)) k = neg ? 0x09 : 0x05;
    else if (x == 0.0) k = neg ? 0x12 : 0x02;
    else if (fabs(x) < (single ? (double)FLT_MIN : DBL_MIN)) k = neg ? 0x18 : 0x14;
    else k = neg ? 0x08 : 0x04;
    return (fpscr & ~(0x1Fu << 12)) | (k << 12);
}

/* Paired-single quantized load/store, GQR layout: ld scale 29-24, ld type 18-16, st scale 13-8, st type 2-0. */
/* 2^scale (6-bit signed): built from its exponent bits, exact as ldexp but without the call */
static inline double psq_scale(uint32_t s) {
    uint64_t b = (uint64_t)(1023 + ((int32_t)(s << 26) >> 26)) << 52;
    return u2d(b);
}
static inline int psq_size(uint32_t type) { return type == 4 || type == 6 ? 1 : type == 5 || type == 7 ? 2 : 4; }
static inline double psq_ld1(uint32_t a, uint32_t type, uint32_t scale) {
    switch (type) {
    case 4: return ld8(a) / psq_scale(scale);
    case 5: return ld16(a) / psq_scale(scale);
    case 6: return (int8_t)ld8(a) / psq_scale(scale);
    case 7: return (int16_t)ld16(a) / psq_scale(scale);
    default: return u2f(ld32(a));
    }
}
static inline double psq_clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline void psq_st1(uint32_t a, double v, uint32_t type, uint32_t scale) {
    double q = v * psq_scale(scale);
    switch (type) {
    case 4: st8(a, (uint8_t)psq_clamp(q, 0, 255)); break;
    case 5: st16(a, (uint16_t)psq_clamp(q, 0, 65535)); break;
    case 6: st8(a, (uint8_t)(int8_t)psq_clamp(q, -128, 127)); break;
    case 7: st16(a, (uint16_t)(int16_t)psq_clamp(q, -32768, 32767)); break;
    default: st32(a, f2u((float)v)); break;
    }
}
/* integers, that only code for models and sounds uses: out of the way, their values given and not their registers' places */
static __attribute__((noinline, unused)) double psq_ldq(uint32_t g, uint32_t a, int w, double* d1) {
    uint32_t type = (g >> 16) & 7, scale = (g >> 24) & 0x3F;
    *d1 = w ? 1.0 : psq_ld1(a + psq_size(type), type, scale);
    return psq_ld1(a, type, scale);
}
static __attribute__((noinline, unused)) void psq_stq(uint32_t g, double d, double d1, uint32_t a, int w) {
    uint32_t type = g & 7, scale = (g >> 8) & 0x3F;
    psq_st1(a, d, type, scale);
    if (!w) psq_st1(a + psq_size(type), d1, type, scale);
}
/* (their registers given: a register its function saves and gives back is a C variable there, recomp.py) */
#define PSQ static inline __attribute__((always_inline)) void
PSQ psq_lvo(PPCContext* c, double* d, double* d1, uint32_t b, int32_t o, int w, int i) {
    double p0, p1 = 1.0;
    if (__builtin_expect(c->gqr[i] & 4 << 16, 0)) p0 = psq_ldq(c->gqr[i], b + (uint32_t)o, w, &p1);
    else { /* floats, nearly always: every function that saves registers */
        p0 = u2f(ld32o(b, o));
        if (!w) p1 = u2f(ld32o(b, o + 4));
    }
    *d = p0;
    *d1 = p1;
}
PSQ psq_stvo_sp(PPCContext* c, const double* d, const double* d1, uint32_t b, int32_t o, int w, int i) {
    if (__builtin_expect(c->gqr[i] & 4, 0)) { psq_stq(c->gqr[i], *d, *d1, b + (uint32_t)o, w); return; }
    st32o_sp(b, o, f2u((float)*d));
    if (!w) st32o_sp(b, o + 4, f2u((float)*d1));
}
PSQ psq_stvo(PPCContext* c, const double* d, const double* d1, uint32_t b, int32_t o, int w, int i) {
    if (__builtin_expect((((b + (uint32_t)o) >> 24) | 4) != 0xCC, 1)) { psq_stvo_sp(c, d, d1, b, o, w, i); return; }
    psq_stq(c->gqr[i], *d, *d1, b + (uint32_t)o, w); /* the registers, the GX pipe */
}
PSQ psq_lv(PPCContext* c, double* d, double* d1, uint32_t a, int w, int i) { psq_lvo(c, d, d1, a, 0, w, i); }
PSQ psq_stv(PPCContext* c, const double* d, const double* d1, uint32_t a, int w, int i) { psq_stvo(c, d, d1, a, 0, w, i); }
PSQ psq_stv_sp(PPCContext* c, const double* d, const double* d1, uint32_t a, int w, int i) { psq_stvo_sp(c, d, d1, a, 0, w, i); }
static inline void psq_l(PPCContext* c, int fd, uint32_t a, int w, int i) { psq_lv(c, &c->f[fd].d, &c->ps1[fd], a, w, i); }
static inline void psq_st(PPCContext* c, int fs, uint32_t a, int w, int i) { psq_stv(c, &c->f[fs].d, &c->ps1[fs], a, w, i); }
static inline void psq_st_sp(PPCContext* c, int fs, uint32_t a, int w, int i) { psq_stv_sp(c, &c->f[fs].d, &c->ps1[fs], a, w, i); }
