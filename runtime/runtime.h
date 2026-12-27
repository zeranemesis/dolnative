/* Shared by the runtime and its natives (not by generated code). */
#pragma once
#include <stdio.h>
#include "ppc.h"

extern PPCContext* ppc_current;

/* Tests: with DOLN_SKIP_IDLE=1 the time the game would sleep is added to its clock instead (natives_thread.c, idle_wait).
   Every clock of the runtime reads it here, so the game's logic, its timers and its retraces stay in step. */
#ifdef _WINDOWS_
extern volatile LONGLONG host_skipped;
static inline BOOL host_counter(LARGE_INTEGER* t) {
    BOOL ok = QueryPerformanceCounter(t);
    t->QuadPart += host_skipped;
    return ok;
}
#define QueryPerformanceCounter host_counter
#endif
#ifdef _WIN32
#define DIR_SEP "\\"
#define host_about_to_write(at, size) ((void)0) /* (runtime/linux/crt.h) */
#else
#define DIR_SEP "/"
#endif
int host_skips_idle(void);
#define aram (ppc_mem + PPC_ARAM_OFF) /* the 16 MiB of ARAM (natives_ar.c), in guest memory for the games that map it */

const char* ppc_func_name_at(uint32_t addr);
uint32_t ppc_func_addr(const char* name);
void ppc_call_name(PPCContext* ctx, const char* name);
static inline uint32_t ppc_call1(PPCContext* c, const char* name, uint32_t a0) {
    c->r[3] = a0;
    ppc_call_name(c, name);
    return c->r[3];
}

/* Callbacks the console would run from an interrupt (DVD done, DMA done...): queued, then run at the
   next point where the game waits (vertical blank, status polling), on the running guest thread. */
void ppc_defer(uint32_t fn, uint32_t a0, uint32_t a1);
void ppc_defer_cancel(uint32_t fn);
void ppc_defer_disc(uint32_t fn, uint32_t a0, uint32_t a1, long long due); /* due: host time the drive is done, 0 at once */
void ppc_disc_now(uint32_t block); /* the reads under way for this command block (0: all) end now */
int ppc_disc_busy(void);
extern int console_mode; /* host.c */
void ppc_run_deferred(PPCContext* c);
void ppc_soon(PPCContext* c);
unsigned ppc_deferred_pending(void);
extern unsigned ppc_deferred_run; /* callbacks run so far */

/* Guest setjmp/longjmp (longjmp.c). The game-specific native saves the registers in its own buffer
   layout, then calls ppc_setjmp_saved; its longjmp calls ppc_longjmp with a function that restores them. */
typedef void (*PpcRestoreFn)(PPCContext* c, uint32_t guest_buf);
void ppc_setjmp_saved(uint32_t guest_buf, uint32_t lr, uint32_t sp);
void ppc_longjmp(PPCContext* c, uint32_t guest_buf, uint32_t status, uint32_t lr, uint32_t sp, PpcRestoreFn restore);
void ppc_fiber_resumed(void);

/* Guest code runs under one lock. The game thread holds it, and lets go only where the console could
   take an interrupt: while it waits (retrace, idle) and while it is inside a sound-engine call. Another
   host thread that must run guest code (MusyX's audio thread calling a stream callback) takes it.
   ppc_park/ppc_unpark do nothing outside the game thread. */
void ppc_guest_lock_init(void);
void ppc_park(void);
void ppc_unpark(void);
void ppc_guest_enter(void); /* another thread: wait for the guest */
void ppc_guest_leave(void);
void ppc_idle_arm(void* event); /* both idle operations require the guest lock */
void ppc_idle_signal(void);
int ppc_guest_waiting(void);

/* Guest memory helpers for natives. */
static inline char* guest_str(uint32_t a) { return (char*)ppc_host(a); }

/* Disc image (host.c). */
int disc_read(void* dst, uint64_t offset, uint32_t size);

/* Several programs on one disc (Sonic Gems' menu and its three games, Zelda Collector's Edition): each is translated
   into its own executable. The one that ends writes what the next must find in memory, tools/dolnative.py starts it. */
#define DOLN_EXIT_NEXT_PROGRAM 4
typedef struct {
    uint32_t at;         /* where on the disc: a DOL or a TGC (a disc inside the disc); 0: the disc's own program */
    uint32_t reset_code; /* OSGetResetCode's answer */
    uint32_t exec;       /* started by another program: the parameters below are valid */
    uint32_t save_lo, save_hi; /* memory kept from one to the next (OSSetSaveRegion) */
    uint8_t args[0x2000]; /* as the SDK's PackArgs leaves them */
} BootParams;
extern BootParams boot_params;
extern uint32_t boot_tgc; /* where the running program's TGC starts on the disc, 0 without one */
void boot_next(PPCContext* c, uint32_t at, uint32_t reset_code, uint32_t argc, uint32_t argv, uint32_t save_lo, uint32_t save_hi);
#define MODS_BASE 0x70000000u /* past the end of any disc image, the oversized ones too (Budokai 1/2: 0x61258000): the files of the mods (natives_dvd.c) */
int mod_read(uint8_t* dst, uint64_t offset, uint32_t size);

/* Guest memory the runtime keeps for the few objects it creates itself: below the FST in the VM range (natives_dvd.c), so
   that the arena ends where the disc's apploader ends it (host.c). At the top of MEM1 it took 64 KB of the games with a
   small FST: Spyro A Hero's Tail, which leaves 6 KB free on the console, lacked 59 KB for its big heap and stopped. */
#define NATIVE_AREA_LO 0x7FEF0000u
#define NATIVE_AREA_HI 0x7FF00000u
uint32_t native_alloc(uint32_t size);
