/* setjmp/longjmp of the guest, for coroutine schedulers built on them (Hudson's processes, ...).
   The generated code takes a host setjmp at every call to a setjmp-like guest function, so a longjmp
   returns into that C frame, as the guest's returns into its caller. A jump buffer whose saved lr/sp
   were rewritten by the game (a fresh coroutine: new stack, entry function) starts a new host fiber.
   Jumping to a buffer saved on another fiber switches to that fiber, which then does the host longjmp. */
#include <stdlib.h>
#include <windows.h>
#include "runtime.h"

typedef struct {
    uint32_t guest;   /* guest jump buffer */
    void* fiber;      /* fiber that took the setjmp */
    jmp_buf hb;       /* host setjmp in the guest caller's C frame */
    int hb_taken;     /* the generated call site took hb */
    int valid;        /* hb matches the guest buffer's lr/sp below */
    uint32_t lr, sp;
    void* owned;      /* fiber created for a fresh coroutine on this buffer */
    uint64_t used;    /* last use, for recycling */
} JmpRec;

static JmpRec recs[1024];
static int nrecs;
static uint64_t uses;

static JmpRec* rec_for(uint32_t g) {
    for (int i = 0; i < nrecs; i++) if (recs[i].guest == g) { recs[i].used = ++uses; return &recs[i]; }
    JmpRec* r = nrecs < 1024 ? &recs[nrecs++] : NULL;
    if (!r) {
        /* Killed processes never say so: their records pile up (MP5's zone sweep filled the table after ~56
           minigames). A live process jumps to its buffer every frame it runs, so the least recently used record
           belongs to a dead one. shortcut: a coroutine idle for 1023 other buffers' lifetimes would be lost. */
        void* cur = GetCurrentFiber();
        for (int i = 0; i < nrecs; i++)
            if (recs[i].fiber != cur && recs[i].owned != cur && (!r || recs[i].used < r->used)) r = &recs[i];
        if (!r) ppc_fatal(ppc_current, g, "too many jump buffers");
        if (r->owned) DeleteFiber(r->owned);
    }
    memset(r, 0, sizeof *r);
    r->used = ++uses;
    r->guest = g;
    return r;
}

jmp_buf* ppc_setjmp_slot(PPCContext* c, uint32_t g) {
    (void)c;
    JmpRec* r = rec_for(g);
    r->fiber = GetCurrentFiber();
    r->hb_taken = 1;
    r->valid = 0;
    return &r->hb;
}

void ppc_setjmp_saved(uint32_t g, uint32_t lr, uint32_t sp) {
    JmpRec* r = rec_for(g);
    r->valid = r->hb_taken;
    r->hb_taken = 0;
    r->lr = lr;
    r->sp = sp;
}

static JmpRec* resuming;
static uint32_t resume_status;
static PpcRestoreFn resume_restore;

void ppc_setjmp_resumed(PPCContext* c) {
    extern void thread_resume_context(PPCContext* target);
    thread_resume_context(c);
    resume_restore(c, resuming->guest);
    c->r[3] = resume_status ? resume_status : 1;
}

/* A fiber that is switched to with a pending jump does it as soon as it runs. */
static void* pending_fiber;
static jmp_buf* pending_jump;
void ppc_fiber_resumed(void) {
    if (pending_fiber && pending_fiber == GetCurrentFiber()) {
        pending_fiber = NULL;
        longjmp(*pending_jump, 1);
    }
}

extern void thread_set_fiber(void* f);

static void switch_fiber(void* f) {
    thread_set_fiber(f);
    SwitchToFiber(f);
    ppc_fiber_resumed();
}

typedef struct { PPCContext* c; uint32_t buf, status; PpcRestoreFn restore; } Fresh;
static Fresh fresh_args;

static void WINAPI fresh_start(void* p) {
    (void)p;
    Fresh a = fresh_args;
    a.restore(a.c, a.buf);
    a.c->r[3] = a.status ? a.status : 1;
    /* The jump set lr to the entry itself, which its prologue saved: returning branches to it again with the
       stack back where the jump left it (MP7's processes rely on that), as on the console. */
    for (;;) {
        uint32_t entry = a.c->lr, sp = a.c->r[1];
        ppc_call_indirect(a.c, entry);
        if (a.c->r[1] != sp) ppc_fatal(a.c, a.buf, "a coroutine's entry function returned with another stack");
    }
}

static void task_left(void);

void ppc_longjmp(PPCContext* c, uint32_t g, uint32_t status, uint32_t lr, uint32_t sp, PpcRestoreFn restore) {
    JmpRec* r = rec_for(g);
    static int trace = -1;
    if (trace < 0) trace = getenv("DOLN_TRACE_JMP") != NULL;
    if (trace)
        fprintf(stderr, "jmp: to %08X lr %08X sp %08X (saved %d lr %08X sp %08X) %s fiber, from lr %08X\n", g, lr, sp,
                r->valid, r->lr, r->sp, r->fiber == GetCurrentFiber() ? "same" : "other", c->lr);
    resume_restore = restore;
    resume_status = status;
    if (r->valid && r->lr == lr && r->sp == sp) {
        resuming = r;
        if (r->fiber == GetCurrentFiber()) longjmp(r->hb, 1);
        task_left();
        pending_fiber = r->fiber;
        pending_jump = &r->hb;
        switch_fiber(r->fiber);
        ppc_fatal(c, g, "returned into a longjmp");
    }
    /* fresh coroutine: entry point and stack written into the buffer by the game */
    if (r->owned && r->owned != GetCurrentFiber()) DeleteFiber(r->owned);
    fresh_args.c = c;
    fresh_args.buf = g;
    fresh_args.status = status;
    fresh_args.restore = restore;
    r->owned = CreateFiber(1u << 20, fresh_start, NULL);
    r->fiber = r->owned;
    r->valid = 0;
    r->lr = lr;
    r->sp = sp;
    switch_fiber(r->owned);
    ppc_fatal(c, g, "returned into a longjmp");
}

/* A game's own coroutines, which swap r1 by hand and branch to the address saved with it (Sonic Adventure's
   njSwitchTask; recomp.py's stack_switch finds these functions). `sp` and `lr` are those the function was
   entered with, where a later switch back (if it saved them) will land: the host's frame that called it. */
typedef struct { void* fiber; uint32_t sp, lr; int owned; } StackTask;
static StackTask stack_tasks[256];
static void* stack_dead;

static void WINAPI stack_start(void* p) {
    PPCContext* c = p;
    uint32_t to = c->ctr;
    if (stack_dead) { DeleteFiber(stack_dead); stack_dead = NULL; }
    for (;;) {
        uint32_t ret = c->lr; /* where the guest's entry function returns to */
        ppc_call_indirect(c, to);
        to = ret;
    }
}

void ppc_stack_jump(PPCContext* c, uint32_t target, int saves, uint32_t sp, uint32_t lr) {
    void* cur = GetCurrentFiber();
    StackTask *self = NULL, *to = NULL, *room = NULL;
    for (int i = 0; i < 256; i++) {
        StackTask* t = &stack_tasks[i];
        if (t->fiber == cur) self = t;
        if (!t->fiber && !room) room = t;
    }
    if (!self) {
        if (!room) ppc_fatal(c, target, "too many stack tasks");
        self = room;
        *self = (StackTask){cur, 0, 0, 0};
    }
    self->sp = saves ? sp : 0;
    self->lr = saves ? lr : 0;
    for (int i = 0; i < 256; i++)
        if (stack_tasks[i].fiber && stack_tasks[i].sp == c->r[1] && stack_tasks[i].lr == target) to = &stack_tasks[i];
    if (to == self) return;
    if (!saves) { /* this task never runs again */
        if (self->owned) stack_dead = cur;
        self->fiber = NULL;
    }
    if (!to) {
        for (int i = 0; i < 256 && !to; i++) if (!stack_tasks[i].fiber) to = &stack_tasks[i];
        if (!to) ppc_fatal(c, target, "too many stack tasks");
        *to = (StackTask){CreateFiber(1u << 20, stack_start, c), 0, 0, 1};
    }
    switch_fiber(to->fiber);
    if (stack_dead) { DeleteFiber(stack_dead); stack_dead = NULL; }
}

/* The same, coming back by blr: DBZ Sagas' two functions (tools/os_names.py), the first running on into the second */
static struct { int on; uint32_t sp, lr; } stack_left;
extern void g_StackTaskSwitch_orig(PPCContext* c);
extern void g_StackTaskLeave_orig(PPCContext* c);
PPC_NATIVE_LATE(StackTaskSwitch) {
    stack_left.on = 1, stack_left.sp = c->r[1], stack_left.lr = c->lr;
    g_StackTaskSwitch_orig(c);
}
PPC_NATIVE_LATE(StackTaskLeave) {
    int saves = stack_left.on;
    stack_left.on = 0;
    g_StackTaskLeave_orig(c);
    c->ctr = c->lr; /* a new task's first address */
    ppc_stack_jump(c, c->lr, saves, stack_left.sp, stack_left.lr);
}

/* Scripts that wait by copying their piece of the stack away (Call of Duty 2: Big Red One; recomp.py's stack_task and
   stack_copy find the functions). The function that runs a script calls it from further down the stack, after a setjmp.
   To wait, the script calls a function that writes all the registers there (ppc_task_slot), copies the stack up to the
   caller's into the script's object and leaves by longjmp. Later the first function puts the copy back, reads the
   registers and returns "from" that function, in the middle of the script. The C frames of the script cannot be copied:
   each script runs on a fiber of its own, that stays as it is meanwhile. `task`: the script's object, the argument of the
   function that runs it. */
enum { TASK_FREE, TASK_RUNS, TASK_WAITS, TASK_LEFT };
typedef struct {
    void *fiber, *back;      /* its own; the one that runs it */
    uint32_t task, target;
    uint32_t sp, lr;         /* where it waits: as the function that wrote the registers was entered */
    int state, slot;
    jmp_buf hb;              /* in that function's C frame */
} Task;
static Task** tasks;
static int ntasks;

static Task* task_here(void) {
    void* f = GetCurrentFiber();
    for (int i = 0; i < ntasks; i++) if (tasks[i]->fiber == f) return tasks[i];
    return NULL;
}

static void WINAPI task_main(void* p) {
    Task* t = p;
    for (;;) {
        ppc_call_indirect(ppc_current, t->target);
        t->state = TASK_FREE; /* over: the fiber serves the next script */
        switch_fiber(t->back);
    }
}

jmp_buf* ppc_task_slot(PPCContext* c) {
    static jmp_buf none;
    Task* t = task_here();
    if (!t) return &none;
    t->slot = 1, t->sp = c->r[1], t->lr = c->lr;
    return &t->hb;
}

/* a longjmp leaves this fiber: the script waits, or was stopped if it did not write its registers first */
static void task_left(void) {
    Task* t = task_here();
    if (t && t->state == TASK_RUNS) t->state = t->slot ? TASK_WAITS : TASK_LEFT;
}

static void task_run(Task* t) {
    t->state = TASK_RUNS, t->slot = 0, t->back = GetCurrentFiber();
    switch_fiber(t->fiber);
}

void ppc_task_start(PPCContext* c, uint32_t task, uint32_t target) {
    Task* t = NULL;
    for (int i = 0; i < ntasks; i++) {
        Task* o = tasks[i];
        /* another script in the memory of one that was stopped while it waited */
        if (o->state == TASK_LEFT || (o->state == TASK_WAITS && o->task == task)) {
            DeleteFiber(o->fiber);
            o->fiber = NULL, o->state = TASK_FREE;
        }
        if (o->state == TASK_FREE && (!t || !t->fiber)) t = o;
    }
    if (!t) {
        if (!(ntasks & 63)) {
            Task** more = realloc(tasks, (ntasks + 64) * sizeof *tasks);
            if (!more) ppc_fatal(c, target, "no memory for a script");
            tasks = more;
        }
        t = calloc(1, sizeof *t);
        if (!t) ppc_fatal(c, target, "no memory for a script");
        tasks[ntasks++] = t;
    }
    if (!t->fiber) t->fiber = CreateFiberEx(1u << 16, 1u << 21, 0, task_main, t); /* hundreds may wait: little memory each */
    if (!t->fiber) ppc_fatal(c, target, "no fiber for a script");
    t->task = task, t->target = target;
    task_run(t);
}

void ppc_task_resume(PPCContext* c, uint32_t task) {
    for (int i = 0; i < ntasks; i++) {
        Task* t = tasks[i];
        if (t->state != TASK_WAITS || t->task != task) continue;
        if (t->sp != c->r[1] || t->lr != c->lr) ppc_fatal(c, c->lr, "a script goes on elsewhere than where it waited");
        pending_fiber = t->fiber;
        pending_jump = &t->hb;
        task_run(t);
        return;
    }
    ppc_fatal(c, c->lr, "a script goes on that never waited");
}

/* C++ exceptions: see ppc_catch_slot in ppc.h. A live frame's entry stack pointer is unique on its fiber, and a newer
   record for the same one is from a later call: one record for each pair, found by its place in catch_first. A script that
   waits (above) may keep its first frame for minutes while hundreds of others come and go: the oldest pairs only make room
   once there are CATCHES of them. */
enum { CATCHES = 1 << 16, CATCH_BLOCK = 256, CATCH_CHAINS = 1 << 14 };
typedef struct { uint32_t sp; int next; void* fiber; jmp_buf hb; } CatchRec;
static CatchRec* catch_blocks[CATCHES / CATCH_BLOCK];
static int catch_first[CATCH_CHAINS]; /* the record's number + 1 */
static unsigned ncatch;
uint32_t ppc_catch_pc;

static CatchRec* catch_rec(int number) { return &catch_blocks[(number - 1) / CATCH_BLOCK][(number - 1) % CATCH_BLOCK]; }
static int* catch_chain(uint32_t sp, void* fiber) {
    const uint64_t key = (sp ^ (uint64_t)(uintptr_t)fiber) * 0x9E3779B97F4A7C15ull;
    return &catch_first[key >> 50];
}
static CatchRec* catch_find(uint32_t sp, void* fiber) {
    for (int i = *catch_chain(sp, fiber); i;) {
        CatchRec* r = catch_rec(i);
        if (r->sp == sp && r->fiber == fiber) return r;
        i = r->next;
    }
    return NULL;
}

jmp_buf* ppc_catch_slot(uint32_t entry_sp) {
    void* f = GetCurrentFiber();
    CatchRec* r = catch_find(entry_sp, f);
    if (r) return &r->hb;
    const int at = (int)(ncatch % CATCHES) + 1;
    CatchRec** block = &catch_blocks[(at - 1) / CATCH_BLOCK];
    if (!*block && !(*block = calloc(CATCH_BLOCK, sizeof **block))) ppc_fatal(ppc_current, entry_sp, "no memory for a catch block");
    r = catch_rec(at);
    if (ncatch++ >= CATCHES) {
        int* i = catch_chain(r->sp, r->fiber);
        while (*i != at) i = &catch_rec(*i)->next;
        *i = r->next;
    }
    r->sp = entry_sp, r->fiber = f;
    int* first = catch_chain(entry_sp, f);
    r->next = *first, *first = at;
    return &r->hb;
}

static int trace_jmp(void) { /* DOLN_TRACE_JMP: read once */
    static int on = -1;
    if (on < 0) on = getenv("DOLN_TRACE_JMP") != NULL;
    return on;
}
void ppc_catch_jump(PPCContext* c) {
    ppc_catch_pc = c->lr;
    if (trace_jmp()) fprintf(stderr, "catch: to %08X sp %08X (%u frames known)\n", c->lr, c->r[1], ncatch);
    CatchRec* r = catch_find(ld32(c->r[1]), GetCurrentFiber()); /* the frame's back chain: its caller's stack pointer */
    if (r) longjmp(r->hb, 1);
    ppc_fatal(c, c->lr, "no frame for this catch block");
}
