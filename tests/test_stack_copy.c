/* Runs the program of tests/test_stack_copy.py: many scripts that wait in turn on the same piece of the console's stack. */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include "runtime.h"

/* what longjmp.c and runtime.c want of the rest of the runtime */
uint32_t ppc_rel_bases[256 * PPC_REL_MAX_SECTIONS];
int ppc_rel_overlay_hit;
int ppc_redrawing, console_mode;
volatile long long host_skipped;
int ppc_made_call(PPCContext* c, uint32_t a) { return 0; }
int ea_sound_call(PPCContext* c, uint32_t a) { return 0; }
uint32_t ppc_rel_stale(uint32_t a, unsigned* module) { return 0; }
void ppc_rel_stale_call(PPCContext* ctx, void (*fn)(PPCContext*), unsigned module) { abort(); }
void ppc_rel_dump(uint32_t a) {}
uint32_t ppc_rel_virtual(uint32_t a) { return 0; }
void ppc_gx_pipe(uint32_t a, uint64_t v, int size) { ppc_hardware_access(a); }
void ppc_loop(PPCContext* c, long long seen[2]) {}
void ppc_clock_read(PPCContext* c, uint64_t now) {}
volatile int ppc_late;
void ppc_interrupt(PPCContext* c) {}
void thread_resume_context(PPCContext* target) {}
void thread_set_fiber(void* f) {}

enum { TASKS = 300 };
static uint32_t task(int i) { return 0x80200000u + 0x400u * (uint32_t)i; }
static PPCContext c;
static int failed;

static void run(int i, uint32_t state) {
    st32(task(i), state);
    c.r[1] = 0x80180000u;
    c.r[3] = task(i);
    for (int r = 14; r < 32; r++) c.r[r] = 0x5A5A0000u + (uint32_t)r;
    ppc_call_name(&c, "runner");
    int kept = c.r[1] == 0x80180000u;
    for (int r = 14; r < 32; r++) kept &= c.r[r] == 0x5A5A0000u + (uint32_t)r;
    if (!kept && !failed++) printf("FAIL  script %d: the registers of the function that ran it\n", i);
}
static void start(int i, uint32_t seed) {
    st32(task(i) + 4, seed);
    st32(task(i) + 8, 0);
    run(i, 0);
}

static void guard(uint32_t n, uint32_t stack) {
    c.r[1] = stack, c.r[3] = n;
    for (int r = 14; r < 32; r++) c.r[r] = 0x5A5A0000u + (uint32_t)r;
    ppc_call_name(&c, "guard");
    int kept = c.r[1] == stack && c.r[3] == (n ? n + 7 : 1);
    for (int r = 14; r < 32; r++) kept &= c.r[r] == 0x5A5A0000u + (uint32_t)r;
    if (!kept && !failed++) printf("FAIL  a throw from %08X: %u gives %u, or the registers\n", stack, n, c.r[3]);
}
static void* first;
static void WINAPI elsewhere(void* p) {
    for (;;) {
        guard((uint32_t)(uintptr_t)p, 0x80900000u);
        SwitchToFiber(first);
    }
}

int main(void) {
    first = ConvertThreadToFiber(NULL);
    ppc_mem = calloc(1, 0x01900000);
    ppc_current = &c;
    for (int i = 0; i < TASKS; i++) start(i, i == 9 ? 0xFFFFFFFFu : 100u + (uint32_t)i);
    if (ld32(task(9)) != 1 || ld32(task(9) + 8)) failed++, puts("FAIL  a script stopped by the game");
    start(9, 109);  /* another in its place */
    start(7, 5000); /* and one in the memory of a script that still waits */
    for (int turn = 0; turn < 5; turn++)
        for (int i = 0; i < TASKS; i++) run(turn & 1 ? TASKS - 1 - i : i, 2);
    for (int i = 0; i < TASKS; i++) {
        uint32_t seed = i == 7 ? 5000u : 100u + (uint32_t)i, sum = 0, n = seed;
        for (int k = 0; k < 5; k++) sum += n, n += 2 * seed;
        if (ld32(task(i)) == 9 && ld32(task(i) + 8) == sum) continue;
        if (failed++ < 5) printf("FAIL  script %d: state %u, %u instead of %u\n", i, ld32(task(i)), ld32(task(i) + 8), sum);
    }
    start(3, 1); /* the fibers serve again */
    for (int k = 0; k < 5; k++) run(3, 2);
    if (ld32(task(3) + 8) != 25) failed++, puts("FAIL  a script after the others");
    /* throws, from more stacks than are remembered, and from the same stack on another fiber */
    void* other = CreateFiber(1u << 16, elsewhere, (void*)40);
    for (uint32_t i = 0; i < 80000; i++) {
        guard(i & 3, 0x80900000u - 8 * (i % 70000));
        if (i % 1000 == 0) SwitchToFiber(other), guard(9, 0x80900000u);
    }
    if (!failed) puts("stack copy: 300 scripts wait and go on, throws land OK");
    return failed != 0;
}
