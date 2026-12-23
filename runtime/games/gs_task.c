/* Genius Sonority's tasks (Pokémon XD; tools/os_names.py names the two functions): GSTaskResume runs the current
   task until it calls GSTaskYield, which comes back to GSTaskResume's caller. The game swaps r1 and the registers
   by hand through a task structure (r0..r31 at 4 * n with r1 at +4, its entry or resume address at +128, where its
   entry function returns to at +132, f0..f31 at +136 when the FP flag is set). Translated, a swapped r1 cannot
   return through the host's stack: here each task structure is a fiber, and the structure is kept as the game
   keeps it (a task the game re-creates, its +4 or +128 changed since it yielded, starts afresh).
   The small-data offsets (main structure, task structure, current structure, FP flag) are read from
   GSTaskResume's own code. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime.h"

void thread_set_fiber(void* f);

typedef struct { uint32_t t, sp, pc; void *fiber, *back; } Task;
static Task* tasks;
static int task_n;
static int32_t off_main, off_task, off_cur, off_fp;
static PPCContext* task_c;
static void* dead_fiber;

static void find_offsets(void) {
    if (off_main) return;
    uint32_t a = ppc_func_addr("GSTaskResume");
    int lwz3 = 0;
    for (uint32_t k = 0; k < 64 && a; k++) {
        uint32_t w = ld32(a + 4 * k);
        int16_t d = (int16_t)(w & 0xFFFF);
        if ((w & 0xFFFF0000u) == 0x806D0000u) { if (lwz3++ == 0) off_main = d; else if (!off_task) off_task = d; }
        else if ((w & 0xFFFF0000u) == 0x906D0000u && !off_cur) off_cur = d;
        else if ((w & 0xFFFF0000u) == 0x80AD0000u && !off_fp) off_fp = d;
    }
}

/* the registers as the game's own restore leaves them: r1 from +4, the rest from 4 * n, f0..f31 when saved */
static void load_task_regs(PPCContext* c, uint32_t t) {
    for (int i = 0; i < 32; i++) if (i != 1) c->r[i] = ld32(t + 4 * i);
    c->r[1] = ld32(t + 4);
    if (ld32(c->r[13] + off_fp)) for (int i = 0; i < 32; i++) c->f[i].u = ld64(t + 136 + 8 * i);
}

static void switch_fiber(void* f) {
    thread_set_fiber(f);
    SwitchToFiber(f);
    ppc_fiber_resumed();
    if (dead_fiber && dead_fiber != GetCurrentFiber()) { DeleteFiber(dead_fiber); dead_fiber = NULL; }
}

static void WINAPI task_start(void* p) {
    Task* k = p;
    PPCContext* c = task_c;
    if (dead_fiber) { DeleteFiber(dead_fiber); dead_fiber = NULL; }
    load_task_regs(c, k->t);
    c->lr = ld32(k->t + 132);
    st32(c->r[1], 0xFFFFFFFFu); /* the end of the task's stack chain, as the game writes it */
    for (uint32_t to = ld32(k->t + 128);;) {
        uint32_t ret = c->lr;
        ppc_call_indirect(c, to);
        to = ret;
    }
}

static void keep(PPCContext* to, const PPCContext* from) { uint32_t msr = to->msr; *to = *from; to->msr = msr; }

static int remade(const Task* k) { return k->sp != ld32(k->t + 4) || k->pc != ld32(k->t + 128); }

static void drop(Task* k) {
    if (k->fiber && k->fiber == GetCurrentFiber()) dead_fiber = k->fiber; else if (k->fiber) DeleteFiber(k->fiber);
    k->fiber = NULL;
}

/* The game never says that a task is over, it only frees its structure: the places of those written over since are
   given back, else the table grows (Pokémon XD: 64 filled after some 40 rooms). */
static Task* make_room(PPCContext* c, uint32_t t) {
    Task* room = NULL;
    for (int i = 0; i < task_n; i++)
        if (tasks[i].fiber != GetCurrentFiber() && remade(&tasks[i])) drop(&tasks[i]), tasks[i].t = 0, room = &tasks[i];
    if (room) return room;
    Task* more = realloc(tasks, (task_n + 64) * sizeof *tasks);
    if (!more) ppc_fatal(c, t, "no memory for another Genius Sonority task");
    tasks = more;
    memset(tasks + task_n, 0, 64 * sizeof *tasks);
    room = tasks + task_n;
    task_n += 64;
    return room;
}

PPC_NATIVE(GSTaskResume) {
    find_offsets();
    uint32_t t = ld32(c->r[13] + off_task);
    Task *k = NULL, *room = NULL;
    for (int i = 0; i < task_n; i++) {
        if (tasks[i].t == t) k = &tasks[i];
        if (!tasks[i].t && !room) room = &tasks[i];
    }
    if (k && remade(k)) drop(k); /* re-created by the game */
    if (!k) {
        k = room ? room : make_room(c, t);
        k->t = t, k->fiber = NULL;
    }
    PPCContext mine = *c;
    st32(c->r[13] + off_cur, t);
    k->back = GetCurrentFiber();
    if (!k->fiber) {
        task_c = c;
        k->fiber = CreateFiber(1u << 20, task_start, k);
        k->sp = ld32(t + 4), k->pc = ld32(t + 128);
    }
    switch_fiber(k->fiber);
    keep(c, &mine); /* back from the task's yield: GSTaskResume returns as a call does */
    st32(c->r[13] + off_cur, ld32(c->r[13] + off_main));
}

PPC_NATIVE(GSTaskYield) {
    find_offsets();
    uint32_t t = ld32(c->r[13] + off_task);
    Task* k = NULL;
    for (int i = 0; i < task_n && !k; i++) if (tasks[i].t == t && tasks[i].fiber == GetCurrentFiber()) k = &tasks[i];
    if (!k) ppc_fatal(c, t, "GSTaskYield outside a task");
    /* the structure as the game's own save leaves it */
    for (int i = 0; i < 32; i++) if (i != 1) st32(t + 4 * i, c->r[i]);
    st32(t + 4, c->r[1]);
    st32(t + 128, c->lr);
    if (ld32(c->r[13] + off_fp)) for (int i = 0; i < 32; i++) st64(t + 136 + 8 * i, c->f[i].u);
    k->sp = c->r[1], k->pc = c->lr;
    PPCContext mine = *c;
    switch_fiber(k->back);
    keep(c, &mine);
    load_task_regs(c, t); /* what the game may have changed in the structure meanwhile */
    c->lr = mine.lr;
}
