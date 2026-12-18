/* Shared by the runtime and its natives (not by generated code). */
#pragma once
#include <stdio.h>
#include "ppc.h"

extern PPCContext* ppc_current;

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
void ppc_run_deferred(PPCContext* c);
unsigned ppc_deferred_pending(void);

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
#define MODS_BASE 0x60000000u /* past the end of any disc: the files of the mods (natives_dvd.c) */
int mod_read(uint8_t* dst, uint64_t offset, uint32_t size);

/* Guest memory the runtime keeps for the few objects it creates itself, above the arena: about what the
   FST and the apploader leave at the top on a console, so games get the arena size they were built for. */
#define NATIVE_AREA_LO 0x817F0000u
#define NATIVE_AREA_HI 0x81800000u
uint32_t native_alloc(uint32_t size);
