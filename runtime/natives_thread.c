/* Native threads of the Dolphin OS: one host fiber per guest thread, all on one host thread, so exactly
   one guest thread runs at a time and switches happen only where the console's scheduler would switch
   (blocking, waking a higher-priority thread, yielding). Same rules as the SDK: priority 0 is highest,
   created threads start suspended, a woken thread with a higher priority preempts at once.
   Message queues, mutexes and conditions stay translated: they are built on OSSleepThread/OSWakeupThread.
   shortcut: no preemption by interrupts (alarms, retrace) inside a running thread; add it if a game
   spins waiting for a lower-priority thread. */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "runtime.h"
#include "thread_context.h"

enum { READY = 1, RUNNING = 2, WAITING = 4, MORIBUND = 8 };
/* OSThread offsets */
#define T_STATE 0x2C8
#define T_ATTR 0x2CA
#define T_SUSPEND 0x2CC
#define T_PRIO 0x2D0
#define T_BASE 0x2D4
#define T_VAL 0x2D8
#define T_JOIN 0x2E8
#define T_STACK_BASE 0x304
#define T_STACK_END 0x308
#define ATTR_DETACH 1

typedef struct Thread {
    uint32_t guest;
    PPCContext* ctx;
    PPCContext* home;   /* register storage owned by this guest thread */
    PPCContext* resume_ctx; /* context pointer captured by a suspended coroutine */
    void* fiber;
    int state, suspend, prio;
    uint32_t wait_queue; /* guest OSThreadQueue it sleeps on */
    uint32_t func, param;
    LONGLONG wake_at;    /* timed wait (the retrace), in QueryPerformanceCounter ticks; 0 = none */
    int disc;           /* that wait is for the disc: over as soon as no other thread works */
} Thread;

static Thread* threads[256];
static int nthreads, sched_disabled;
static Thread* cur;

static void sync(Thread* t) {
    st16(t->guest + T_STATE, (uint16_t)(t == cur && t->state == READY ? RUNNING : t->state));
    st32(t->guest + T_SUSPEND, (uint32_t)t->suspend);
    st32(t->guest + T_PRIO, (uint32_t)t->prio);
    if (t->state == READY && t->suspend <= 0) ppc_idle_signal();
}

static Thread* find(uint32_t guest) {
    for (int i = 0; i < nthreads; i++) if (threads[i]->guest == guest) return threads[i];
    return NULL;
}

static int runnable(Thread* t) { return t->state == READY && t->suspend <= 0; }

static uint32_t switch_cb;
static int cpu_idle; /* 1 while every guest thread is waiting (Dolphin OS SelectThread: CurrentThread == NULL) */

PPC_NATIVE(OSSetSwitchThreadCallback) {
    uint32_t old = switch_cb;
    switch_cb = c->r[3] == PPC_NOP_FUNC ? 0 : c->r[3];
    c->r[3] = old ? old : PPC_NOP_FUNC; /* the SDK hands back its default (do-nothing) callback */
}

static void call_switch_cb(PPCContext* ctx, uint32_t from_guest, uint32_t to_guest) {
    if (!switch_cb) return;
    /* Early JSystem (Wind Waker JKRThreadSwitch::callback) walks sThreadList in a single loop, overwriting
       sCurrentHeap for `to` before saving sCurrentHeap for `from` whenever `to` precedes `from` in sThreadList.
       Delivering `(from, 0)` then `(0, to)` on GZL saves `from` before restoring `to`, as later JSystem does. */
    if (from_guest && to_guest && memcmp(ppc_host_rd(0x80000000u), "GZL", 3) == 0) {
        PPCContext saved = *ctx;
        ctx->r[3] = from_guest;
        ctx->r[4] = 0;
        ppc_call_indirect(ctx, switch_cb);
        *ctx = saved;
        ctx->r[3] = 0;
        ctx->r[4] = to_guest;
        ppc_call_indirect(ctx, switch_cb);
        *ctx = saved;
        return;
    }
    PPCContext saved = *ctx;
    ctx->r[3] = from_guest;
    ctx->r[4] = to_guest;
    ppc_call_indirect(ctx, switch_cb);
    *ctx = saved;
}

static void bind_context(Thread* t, PPCContext* target) {
    bind_registers(&t->ctx, t->home, target);
}

void thread_resume_context(PPCContext* target) {
    if (!cur || cur->ctx == target || ppc_current != cur->ctx) return;
    bind_context(cur, target);
    ppc_current = target;
}

static void switch_to(Thread* t) {
    if (t == cur && t->fiber != GetCurrentFiber()) { /* re-created while it was ending: its old fiber stops here */
        cpu_idle = 0;
        ppc_current = t->ctx;
        SwitchToFiber(t->fiber);
        return;
    }
    if (t == cur) {
        if (cpu_idle) {
            cpu_idle = 0;
            call_switch_cb(t->ctx, 0, t->guest);
        }
        return;
    }
    static int trace = -1;
    if (trace < 0) trace = getenv("DOLN_TRACE_THREAD") != NULL;
    if (trace) fprintf(stderr, "thread: %08X -> %08X\n", cpu_idle ? 0u : cur->guest, t->guest);
    Thread* from = cur;
    uint32_t from_guest = cpu_idle ? 0u : from->guest;
    cpu_idle = 0;
    call_switch_cb(from->ctx, from_guest, t->guest);
    from->resume_ctx = from->ctx;
    if (from->ctx != from->home) bind_context(from, from->home);
    if (t->resume_ctx && t->resume_ctx != t->home) bind_context(t, t->resume_ctx);
    cur = t;
    st32(0x800000E4, t->guest); /* __OSCurrentThread: OSGetThreadSpecific reads it (Tennis's heap per thread) */
    ppc_current = t->ctx;
    sync(from);
    sync(t);
    SwitchToFiber(t->fiber);
    ppc_fiber_resumed(); /* a longjmp may have been waiting for this fiber */
}

/* Coroutines inside a guest thread (longjmp.c) move the thread to another fiber. */
void thread_set_fiber(void* f) { cur->fiber = f; }

/* Highest priority runnable thread; among equals, the first after `after` (round robin for yield). */
static Thread* pick(Thread* after) {
    Thread* best = NULL;
    int start = 0;
    for (int i = 0; i < nthreads; i++) if (threads[i] == after) start = i + 1;
    for (int k = 0; k < nthreads; k++) {
        Thread* t = threads[(start + k) % nthreads];
        if (runnable(t) && (!best || t->prio < best->prio)) best = t;
    }
    return best;
}

/* Timed waits whose time has come become ready; returns the earliest one still pending (0 if none). */
static LONGLONG wake_timers(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    LONGLONG next = 0;
    for (int i = 0; i < nthreads; i++) {
        Thread* t = threads[i];
        if (!t->wake_at || t->state != WAITING) continue;
        if (now.QuadPart >= t->wake_at) {
            t->wake_at = 0;
            t->state = READY;
            sync(t);
        } else if (!next || t->wake_at < next) {
            next = t->wake_at;
        }
    }
    return next;
}

/* The threads waiting for the disc go on: the others all wait */
static int disc_ready(void) {
    int any = 0;
    for (int i = 0; i < nthreads; i++) {
        Thread* t = threads[i];
        if (!t->disc || !t->wake_at || t->state != WAITING) continue;
        t->disc = 0, t->wake_at = 0, t->state = READY;
        sync(t);
        any = 1;
    }
    return any;
}

/* The current thread can no longer run: give the CPU to another one; with none ready, wait for a timer or
   a callback, as the console idles until its next interrupt. */
/* Every thread, where it waits (lr: the caller of the wait; then one frame further up). */
static int inside; /* interrupt handlers run: the next interrupt waits for their end, as on the console */
void thread_dump(void) {
    fprintf(stderr, "  inside interrupts %d, scheduler off %d, deferred callbacks %u\n", inside, sched_disabled, ppc_deferred_pending());
    for (int i = 0; i < nthreads; i++) {
        Thread* w = threads[i];
        uint32_t up = ld32(ld32(w->ctx->r[1]) + 4);
        fprintf(stderr, "  thread %08X prio %d state %d suspend %d queue %08X lr %08X (%s) <- %08X (%s)\n", w->guest,
                w->prio, w->state, w->suspend, w->wait_queue, w->ctx->lr, ppc_func_name_at(w->ctx->lr), up,
                ppc_func_name_at(up));
        for (uint32_t sp = ld32(w->ctx->r[1]), k = 0; k < 8 && sp > 0x80000000u && sp < 0x81800000u && ld32(sp) > sp; k++) {
            sp = ld32(sp); /* further up the guest call chain */
            fprintf(stderr, "      <- %08X (%s)\n", ld32(sp + 4), ppc_func_name_at(ld32(sp + 4)));
        }
    }
}

/* Keep short polling for spin loops and unknown deadlines. In event mode,
   a callback can wake the scheduler before the next timer or retrace. */
static unsigned idle_sleeps, idle_signals, idle_failures;
void thread_idle_report(void) {
    fprintf(stderr, "idle: sleeps=%u signals=%u failures=%u\n", idle_sleeps, idle_signals, idle_failures);
    idle_sleeps = idle_signals = idle_failures = 0;
}

volatile LONGLONG host_skipped;
int host_skips_idle(void) {
    static int on = -1;
    if (on < 0) on = getenv("DOLN_SKIP_IDLE") != NULL;
    return on;
}

static void idle_wait(LONGLONG ticks, LONGLONG freq, HANDLE event) {
    if (host_skips_idle()) { /* 4 ms at most, as below: a file or a sound the host works on may be ready */
        LONGLONG most = freq / 250;
        if (ticks > 0) host_skipped += ticks < most ? ticks : most;
        if (ppc_guest_waiting()) SwitchToThread(); /* else never: on a busy PC the turn comes back 30 ms later */
        return;
    }
    static HANDLE timer;
    static int tried;
    if (!tried) {
        tried = 1;
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    LONGLONG hns = ticks * 10000000 / freq; /* 100 ns units */
    LONGLONG limit = event ? 200000 : 40000; /* 20 or 4 ms */
    if (hns > limit) hns = limit;
    if (hns < 200) return;        /* < 20 us: avoid arming a kernel timer for an imminent deadline */
    if (!timer) { Sleep(1); return; } /* before Windows 10 1803 */
    LARGE_INTEGER due;
    due.QuadPart = -hns;
    if (!SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) {
        ++idle_failures;
        Sleep(1);
        return;
    }
    ++idle_sleeps;
    HANDLE handles[] = {timer, event};
    DWORD result = event ? WaitForMultipleObjects(2, handles, FALSE, INFINITE)
                         : WaitForSingleObject(timer, INFINITE);
    if (result == WAIT_OBJECT_0 + 1) ++idle_signals;
    if (result == WAIT_FAILED) { ++idle_failures; Sleep(1); }
}

static void waited(void);
/* c is the sleeping thread's own context, as its natives got it: read through cur->ctx, clang took it for another object
   than their restrict c and dropped the store of r1 before the call, so an interrupt ran over the frame of the sleeping
   function (Sonic Gems gave its programs a garbage language) */
static void block(PPCContext* c) {
    waited();
    static LARGE_INTEGER freq;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    for (int spins = 0;; spins++) {
        LONGLONG next = wake_timers();
        Thread* t = pick(cur);
        if (t) {
            switch_to(t);
            return;
        }
        if (disc_ready()) continue;
        if (!cpu_idle) {
            cpu_idle = 1;
            call_switch_cb(c, cur->guest, 0);
        }
        inside++, sched_disabled++; /* a sound block due while the sound's own handler ran came in the middle of it (Kirby Air Ride stopped for good) */
        ppc_run_deferred(c); /* a DVD or GX callback may wake someone, as an interrupt would */
        /* the retrace interrupt also comes while every thread waits (TP: the main loop waits for a message
           its retrace callback sends) */
        extern LONGLONG vi_idle(PPCContext* c);
        LONGLONG field = vi_idle(c);
        if (field && (!next || field < next)) next = field;
        extern LONGLONG ai_poll(PPCContext* c);
        LONGLONG block_at = ai_poll(c); /* the AI interrupt (sound without MusyX) */
        if (block_at && (!next || block_at < next)) next = block_at;
        extern LONGLONG alarm_poll(PPCContext* c, uint32_t thread_context);
        LONGLONG alarm_at = alarm_poll(c, cur->guest); /* OSAlarm (decrementer) */
        if (alarm_at && (!next || alarm_at < next)) next = alarm_at;
        inside--, sched_disabled--;
        if (runnable(cur)) {
            switch_to(cur);
            return;
        }
        if (pick(cur)) continue;
        if (!next && spins > 1000) {
            thread_dump();
            ppc_fatal(c, cur->guest, "every thread is waiting: deadlock");
        }
        static int initialized;
        static HANDLE wake;
        if (!initialized) {
            initialized = 1;
            const char* mode = getenv("DOLN_IDLE_EVENT");
            if (mode && !strcmp(mode, "1")) {
                wake = CreateEventW(NULL, FALSE, FALSE, NULL);
                if (!wake) fprintf(stderr, "idle: event unavailable, using polling\n");
            }
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        /* A retrace or an alarm above may itself have queued a callback
           before the event was armed. Preserve short polling in that case. */
        HANDLE event = wake && next && !ppc_deferred_pending() ? wake : NULL;
        if (event) ppc_idle_arm(event);
        ppc_park();
        idle_wait(next ? next - now.QuadPart : freq.QuadPart, freq.QuadPart, event);
        ppc_unpark();
        if (event) ppc_idle_arm(NULL);
    }
}

/* The current thread sleeps until a host time (VIWaitForRetrace): the other threads run meanwhile. */
void thread_sleep_until(PPCContext* c, LONGLONG deadline) {
    cur->state = WAITING;
    cur->wait_queue = 0;
    cur->wake_at = deadline;
    sync(cur);
    block(c);
    waited();
}

/* an interrupt woke a thread that the console would run before the next interrupt: any one when all were waiting,
   else one above the interrupted thread */
int thread_due(void) {
    Thread* t = cur ? pick(NULL) : NULL;
    return t && (cpu_idle || (t->prio < cur->prio && sched_disabled <= inside)); /* inside: interrupts() holds the scheduler once itself */
}

/* The game spins on memory that only an interrupt changes (recomp.py, is_spin): the interrupts that are due run, then
   any thread they woke; with none, a short sleep. The registers are the game's again after, as after an interrupt. */
/* runs the interrupts that are due; the host time of the next one, 0 when none is known */
static LONGLONG interrupts(PPCContext* c, Thread* me) {
    inside = 1;
    sched_disabled++; /* a thread woken by a handler runs after it */
    PPCContext saved = *c;
    ppc_run_deferred(c);
    extern LONGLONG vi_idle(PPCContext* c), ai_poll(PPCContext* c), alarm_poll(PPCContext* c, uint32_t thread_context);
    LONGLONG next = vi_idle(c), at = ai_poll(c);
    if (at && (!next || at < next)) next = at;
    at = alarm_poll(c, me->guest);
    if (at && (!next || at < next)) next = at;
    at = wake_timers();
    if (at && (!next || at < next)) next = at;
    *c = saved;
    sched_disabled--;
    inside = 0;
    return next;
}

/* a read from the disc takes time: the threads below run meanwhile (Luigi's Mansion fills in, after it asked its loading
   thread for a file, the callback that this thread calls once the file is there; it crashed when Windows held it up for
   more than the 1 ms given then). The console takes tens of milliseconds: here until they all wait, 20 ms at most. */
void thread_disc_wait(PPCContext* c, LONGLONG due) {
    if (inside || !cur || c != cur->ctx || sched_disabled || !(c->msr & 0x8000)) return;
    if (due) { thread_sleep_until(c, due); return; } /* the original console's drive */
    LARGE_INTEGER now, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    cur->disc = 1;
    thread_sleep_until(c, now.QuadPart + freq.QuadPart / 50);
    cur->disc = 0;
}

/* Interrupts normally come at the game's own wait points (block, ppc_spin). A game that stays away from them for
   100 ms is loading, or polling in a loop something that only an interrupt will change: they then come at its loops. */
volatile int ppc_late;
enum { SOON = 1, AUDIO_POLL = 2, DUE = 4, SPUN = 8 }; /* SOON: also written 1 by the other files */
static volatile LONGLONG last_wait;
static Thread* volatile drawer; /* the thread that copied the last picture */
void thread_draws(void) { drawer = cur; }
/* The retrace a higher thread sleeps for has come: the console switches to it at once, whatever the thread below does
   (Pac-Man World 2's and Puzzle Collection's idle threads loop for ever: 10 images/s, one per 100 ms). Not while the
   thread that draws is the one running: a retrace shows the last copy, and would cut the picture begun after it. */
static int overtaken(LONGLONG now) {
    Thread* me = cur;
    if (!me || cpu_idle || me == drawer) return 0;
    for (int i = 0; i < nthreads; i++) {
        Thread* t = threads[i];
        LONGLONG at = t->wake_at;
        if (at && now >= at && t->state == WAITING && t->prio < me->prio) return 1;
    }
    return 0;
}
/* No native called and no wait since this was last asked, 1 ms ago or more: the game reads memory in a loop until an
   interrupt writes it (Soul Calibur 2 waits so for its draw done, then for the retrace, shuffling random numbers). */
static int polling(void) {
    static char mark[64];
    static LONGLONG wait;
    if (ppc_last_native == mark && wait == last_wait) return 1;
    if (ppc_last_native != mark) snprintf(mark, sizeof mark, "%s", ppc_last_native), ppc_last_native = mark;
    wait = last_wait;
    return 0;
}
static DWORD WINAPI late_watch(void* arg) {
    LARGE_INTEGER now, freq;
    QueryPerformanceFrequency(&freq);
    for (;;) {
        Sleep(1);
        QueryPerformanceCounter(&now);
        /* or a sound block is 40 ms late: a loading loop that waits for the sound (Luigi's Mansion prepares a stream) */
        extern volatile LONGLONG ai_due;
        LONGLONG due = ai_due;
        extern LONGLONG vi_next_field(void);
        LONGLONG field = vi_next_field();
        if (now.QuadPart - last_wait > freq.QuadPart / 10 || (due && now.QuadPart - due > freq.QuadPart / 25)
            || overtaken(now.QuadPart)) ppc_late = SPUN;
        else if (ppc_guest_waiting())
            InterlockedCompareExchange((volatile LONG*)&ppc_late, AUDIO_POLL, 0);
        else if (ppc_deferred_pending() || (field && now.QuadPart >= field))
            InterlockedCompareExchange((volatile LONG*)&ppc_late, DUE, 0);
    }
    return arg != NULL;
}
static void waited(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!last_wait) CloseHandle(CreateThread(NULL, 0, late_watch, NULL, 0, NULL));
    last_wait = now.QuadPart;
    ppc_late = 0;
}

/* The interrupt of an ARAM transfer just asked: soon, a loop may be polling for it, but not at once, 32 KB take hundreds of
   microseconds on the console. Mario Baseball asks, loops back and suspends its thread for the callback to resume: come
   before that, the callback was lost and the thread slept for good. Counted in passes, not only in time: Windows may
   stop the thread in between. */
static int soon_passes;
static LONGLONG soon_asked;
void ppc_soon(PPCContext* c) {
    if (!(c->msr & 0x8000)) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    soon_asked = now.QuadPart, soon_passes = 64;
    ppc_late = SOON;
}

void ppc_interrupt(PPCContext* c) {
    extern int vi_in_retrace(void);
    if (ppc_late == SOON && soon_passes > 0) {
        if (--soon_passes) return;
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        if (now.QuadPart - soon_asked < freq.QuadPart / 50000) { soon_passes = 16; return; }
    }
    LONG reason = InterlockedExchange((volatile LONG*)&ppc_late, 0);
    extern _Bool aurora_gx_in_primitive(void);
    if (inside || vi_in_retrace() || !cur || c != cur->ctx || !(c->msr & 0x8000)) return;
    if (reason == DUE && !polling()) return; /* it works: the interrupts wait for its next wait point */
    /* not between a GXBegin and its last vertex: a callback's GX call would cut the draw (Wind Waker's particles) */
    if (aurora_gx_in_primitive()) { ppc_late = reason; return; }
    // During a long load the mixer may need a guest callback well before
    // the 100 ms watchdog. Yield only at an interruptible loop boundary.
    if (ppc_guest_waiting()) {
        ppc_park();
        Sleep(0);
        ppc_unpark();
    }
    if (reason == AUDIO_POLL) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    extern int ppc_hold_disc;
    extern long long ppc_disc_asked;
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    /* no drive answers within a millisecond: the thread that asked is still on its way to wait for it */
    int hold = reason == SOON || now.QuadPart - ppc_disc_asked < freq.QuadPart / 1000;
    for (;;) {
        ppc_hold_disc = hold; /* through all of it: the retrace runs the queue again */
        LONGLONG next = interrupts(c, cur);
        ppc_hold_disc = 0;
        Thread* t = sched_disabled ? NULL : pick(cur);
        if (!t || t == cur || t->prio >= cur->prio) return;
        switch_to(t);
        if (!next || next > now.QuadPart) return; /* else a retrace was held back for that thread: it is still due */
    }
}

/* A loop that stores and calls nothing (Baten Kaitos's idle thread on its empty job queue) ends when an interrupt or
   another thread writes what it reads: after 4096 passes with no wait anywhere, every 64th lets the due interrupts
   in, and a higher thread run, without sleeping. Not more often than every 50 us: a long search loop (Pikmin's paths,
   seconds when a map opens) spent a quarter of its time here. seen: the last wait, passes since. */
void ppc_loop(PPCContext* c, long long* seen) {
    if (seen[0] != last_wait) seen[0] = last_wait, seen[1] = 0;
    else if (++seen[1] > 4096 && !(seen[1] & 63)) {
        static LONGLONG let_in, gap;
        LARGE_INTEGER now;
        if (!gap) QueryPerformanceFrequency(&now), gap = now.QuadPart / 20000;
        QueryPerformanceCounter(&now);
        if (now.QuadPart - let_in < gap) return;
        let_in = now.QuadPart;
        ppc_late = SPUN;
        ppc_interrupt(c);
    }
}

/* A thread's endless loop: a short pass (Sonic Mega Collection's task loop) without a wait in it polls for what only
   an interrupt changes, so it waits for one; a pass that waited (VIWaitForRetrace) or worked long goes on as it is.
   So does one that took a message: more may be queued, and the interrupts let in here would pile up behind it (Twilight
   Princess's audio thread: its queue of 16 overflowed, a DSP message was lost and the sound never came back).
   Nor do the many tasks a game runs in turn on stacks of their own through the same loop (Mario Party 4's particles:
   each put to sleep, its swimming pool ran at 25 images a second): only a pass on the same stack counts.
   seen[0]: the last wait, the messages taken and the stack at the previous pass, seen[1]: when that pass ended. */
static LONGLONG messages_taken; /* by OSReceiveMessage, any thread */
void ppc_idle(PPCContext* c, long long* seen) {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    LONGLONG stack = (LONGLONG)c->r[1] << 32;
    if (seen[0] == ((last_wait + messages_taken) ^ stack) && now.QuadPart - seen[1] < freq.QuadPart / 5000) ppc_spin(c);
    else PPC_POLL(c);
    QueryPerformanceCounter(&now);
    seen[0] = (last_wait + messages_taken) ^ stack, seen[1] = now.QuadPart;
}

/* A read of the retrace count waits only when the game comes back to it exactly as it was: same place, same stack, same
   r14-r31. Otherwise it works between two reads (Spider-Man reads it for each letter it draws: taken for a wait, its
   loading screens ran at 5 images a second). seen[2]: the state at the last read; seen[3], [4]: ppc_loop's. */
void ppc_ask(PPCContext* c, long long* seen) {
    unsigned long long state = (unsigned long long)c->r[1] << 32 | c->lr;
    for (int i = 14; i < 32; i++) state = (state ^ c->r[i]) * 1099511628211ull;
    if ((long long)state == seen[2]) ppc_idle(c, seen);
    else seen[2] = (long long)state, ppc_loop(c, seen + 3);
}

/* Asked 64 times without a wait anywhere, it is a loop waiting for an interrupt; fewer is ordinary work (JAudio's stream
   callback asks for the drive's status three times a DSP subframe, 21 in a frame, from its audio thread). */
void ppc_poll_wait(PPCContext* c, long long* seen) {
    if (seen[0] != last_wait) seen[0] = last_wait, seen[1] = 0;
    if (++seen[1] < 64) return;
    ppc_spin(c);
    seen[0] = last_wait, seen[1] = 0;
}

static void spin(PPCContext* c, int hz); /* sleeps a hz-th of a second at most */
void ppc_spin(PPCContext* c) { spin(c, 1000); }

/* The time read again and again, less than 3 us apart, for 0.2 ms: a loop that only waits for an hour (Sonic R holds its
   30 images a second so, 70 % of a processor for nothing). It sleeps until 1 ms before the hour the last two such loops
   lead to expect, and reads on from there: its end comes no later than on the console */
void ppc_clock_read(PPCContext* c, uint64_t now) {
    static uint64_t from, last, in, end, every; /* 40.5 MHz; in: last seen in a loop; end, every: the last one's, and how
                                                   long after the one before */
    if (now - last > 120) from = now;
    last = now;
    if (now - from < 8100) return;
    if (now - in > 81000) every = in - end, end = in; /* 2 ms away: another loop, not an interrupt in the same one */
    in = now;
    if (now - end + 40500 >= every || inside || !(c->msr & 0x8000)) return;
    spin(c, 4000);
    in = last = ppc_clock();
}

static void spin(PPCContext* c, int hz) {
    if (inside) { ppc_park(); Sleep(0); ppc_unpark(); return; } /* an interrupt handler that spins itself */
    Thread* me = cur;
    if (!me) return;
    unsigned run = ppc_deferred_run;
    /* threads of one priority that hand each other the processor for nothing (Paper Mario's two for the disc: a whole
       core): after 64 turns in a row of less than 50 us, each sleeps before it passes it on */
    static LONGLONG given;
    static unsigned turns;
    LARGE_INTEGER now, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (now.QuadPart - given > freq.QuadPart / 20000) turns = 0;
    LONGLONG next = interrupts(c, me);
    waited();
    disc_ready();
    Thread* t = sched_disabled ? NULL : pick(me);
    if (t && t != me && t->prio <= me->prio) {
        if (t->prio < me->prio || run != ppc_deferred_run) turns = 0;
        if (++turns < 64) {
            QueryPerformanceCounter(&now), given = now.QuadPart;
            switch_to(t);
            return;
        }
    } else t = NULL;
    if (run != ppc_deferred_run) return; /* a callback came: the game looks again before it sleeps (Mario Party slept 1 ms for each copy from audio memory, already over) */
    QueryPerformanceCounter(&now);
    LONGLONG wait = next ? next - now.QuadPart : freq.QuadPart / hz;
    if (wait > freq.QuadPart / hz) wait = freq.QuadPart / hz; /* a file read or the sound may end sooner */
    ppc_park();
    idle_wait(wait, freq.QuadPart, NULL);
    ppc_unpark();
    waited();
    if (t && (t = pick(me)) && t != me && t->prio <= me->prio) {
        QueryPerformanceCounter(&now), given = now.QuadPart;
        switch_to(t);
    }
}

/* After a thread became runnable or changed priority: preempt if it now outranks the current one. */
static void reschedule(void) {
    if (sched_disabled || !runnable(cur) || !IsThreadAFiber()) return; /* a host thread running guest interrupt code (musyx.c's audio callback): no fiber to switch from, the thread it woke runs later */
    Thread* t = pick(cur);
    if (t && t->prio < cur->prio) switch_to(t);
}

static void WINAPI thread_start(void* arg) {
    Thread* t = arg;
    PPCContext* c = t->ctx;
    c->r[3] = t->param;
    c->lr = 0;
    ppc_call_indirect(c, t->func);
    /* returning from the thread function exits the thread with its result */
    uint32_t val = c->r[3];
    c->r[3] = val;
    ppc_call_name(c, "OSExitThread");
    ppc_fatal(c, t->func, "thread came back from OSExitThread");
}

void threads_init(PPCContext* main_ctx) {
    static Thread main_thread;
    main_thread.guest = ld32(0x800000E4); /* OSGetCurrentThread() after __OSThreadInit: DefaultThread */
    main_thread.home = main_thread.ctx = main_ctx;
    main_thread.fiber = ConvertThreadToFiber(NULL);
    main_thread.state = READY;
    main_thread.prio = (int)ld32(main_thread.guest + T_PRIO);
    threads[nthreads++] = &main_thread;
    cur = &main_thread;
}

PPC_NATIVE(OSGetCurrentThread) { c->r[3] = cur->guest; }

static int trace_thread(void) { /* DOLN_TRACE_THREAD: read once */
    static int on = -1;
    if (on < 0) on = getenv("DOLN_TRACE_THREAD") != NULL;
    return on;
}
/* OSCreateThread(thread, func, param, stack_top, stack_size, priority, attr) */
PPC_NATIVE(OSCreateThread) {
    uint32_t g = c->r[3], prio = c->r[8];
    if (prio > 31 || nthreads == 256) { c->r[3] = 0; return; }
    Thread* t = find(g);
    if (!t) {
        t = calloc(1, sizeof *t);
        t->home = t->ctx = calloc(1, sizeof *t->ctx);
        threads[nthreads++] = t;
    } else if (t->fiber) { /* the old thread on this struct is over */
        /* but its fiber may be the one running: an alarm in its exit (Sonic Gems' reset watch) re-creates it; deleting
           the running fiber ends the whole host thread, so that one waits for the next creation */
        static void* dead;
        if (dead && dead != GetCurrentFiber()) DeleteFiber(dead), dead = NULL;
        if (t->fiber == GetCurrentFiber()) /* its context too is still in use: the new thread gets its own */
            dead = t->fiber, t->home = t->ctx = calloc(1, sizeof *t->ctx);
        else DeleteFiber(t->fiber);
    }
    /* OSThread: 0x310 bytes in Sunshine's SDK (0x318 erased its heap's next block), 0x318 in the later ones */
    memset(ppc_host(g), 0, memcmp(ppc_host(0x80000000), "GMS", 3) ? 0x318 : 0x310);
    t->resume_ctx = NULL;
    t->guest = g;
    t->func = c->r[4];
    t->param = c->r[5];
    t->prio = (int)prio;
    t->state = READY;
    t->suspend = 1;
    t->wait_queue = 0;
    memset(t->ctx, 0, sizeof *t->ctx);
    t->ctx->r[1] = (c->r[6] - 8) & ~7u; /* stack grows down from the top the game gives */
    t->ctx->r[2] = c->r[2];             /* small-data bases are global */
    t->ctx->r[13] = c->r[13];
    memcpy(t->ctx->gqr, c->gqr, sizeof c->gqr);
    t->ctx->msr = c->msr | 0x8000; /* interrupts on, whatever the creator's */
    st32(t->ctx->r[1], 0);              /* end of the back chain */
    t->fiber = CreateFiber(1u << 20, thread_start, t);
    st16(g + T_ATTR, (uint16_t)c->r[9]);
    st32(g + T_BASE, prio);
    st32(g + T_STACK_BASE, c->r[6]);
    st32(g + T_STACK_END, c->r[6] - c->r[7]);
    st32(c->r[6] - c->r[7], 0xDEADBABE); /* OS_THREAD_STACK_MAGIC */
    if (trace_thread())
        fprintf(stderr, "thread: create %08X func %s prio %u\n", g, ppc_func_name_at(t->func), prio);
    sync(t);
    c->r[3] = 1;
}

PPC_NATIVE(OSResumeThread) {
    Thread* t = find(c->r[3]);
    if (!t) ppc_fatal(c, c->r[3], "OSResumeThread on an unknown thread");
    int old = t->suspend;
    if (t->suspend > 0) t->suspend--;
    sync(t);
    reschedule();
    c->r[3] = (uint32_t)old;
}

PPC_NATIVE(OSSuspendThread) {
    Thread* t = find(c->r[3]);
    if (!t) ppc_fatal(c, c->r[3], "OSSuspendThread on an unknown thread");
    int old = t->suspend++;
    sync(t);
    if (t == cur) block(c);
    c->r[3] = (uint32_t)old;
}

PPC_NATIVE(OSSleepThread) {
    cur->state = WAITING;
    cur->wait_queue = c->r[3];
    sync(cur);
    block(c);
}

PPC_NATIVE(OSWakeupThread) {
    static uint32_t receive = 1; /* OSReceiveMessage (translated, 0xDC bytes) wakes the senders once it took a message */
    if (receive == 1) receive = ppc_func_addr("OSReceiveMessage");
    if (receive && c->lr - receive < 0xDC) messages_taken++;
    for (int i = 0; i < nthreads; i++) {
        Thread* t = threads[i];
        if (t->state == WAITING && t->wait_queue == c->r[3]) {
            t->state = READY;
            t->wait_queue = 0;
            sync(t);
        }
    }
    reschedule();
}

PPC_NATIVE(OSYieldThread) { ppc_spin(c); }

/* OSCheckActiveThreads: the SDK walks __OSActiveThreadQueue and panics on a broken link; our threads are not on it
   (Pikmin calls it each frame). The count of threads not over. */
PPC_NATIVE(OSCheckActiveThreads) {
    int n = 0;
    for (int i = 0; i < nthreads; i++) n += threads[i]->state != 0 && threads[i]->state != MORIBUND;
    c->r[3] = (uint32_t)n;
}

/* A thread that is over: a detached one goes back to state 0, as the SDK does (OSSetIdleFunction makes its
   thread again only then: MP4's second movie was never decoded), a joinable one waits as MORIBUND */
static int ended_state(Thread* t) { return ld16(t->guest + T_ATTR) & ATTR_DETACH ? 0 : MORIBUND; }

PPC_NATIVE(OSExitThread) {
    cur->state = ended_state(cur);
    st32(cur->guest + T_VAL, c->r[3]);
    sync(cur);
    c->r[3] = cur->guest + T_JOIN;
    g_OSWakeupThread(c);
    block(c);
    ppc_fatal(c, cur->guest, "a finished thread was scheduled again");
}

PPC_NATIVE(OSCancelThread) {
    Thread* t = find(c->r[3]);
    if (!t) return;
    if (t == cur) { c->r[3] = 0; g_OSExitThread(c); return; }
    t->state = ended_state(t);
    sync(t);
    c->r[3] = t->guest + T_JOIN;
    g_OSWakeupThread(c);
}

/* OSJoinThread(thread, &val) */
PPC_NATIVE(OSJoinThread) {
    Thread* t = find(c->r[3]);
    uint32_t out = c->r[4];
    if (!t || ld16(t->guest + T_ATTR) & ATTR_DETACH) { c->r[3] = 0; return; } /* detached: not joinable (SDK) */
    while (t->state != MORIBUND) {
        c->r[3] = t->guest + T_JOIN;
        g_OSSleepThread(c);
    }
    if (out) st32(out, ld32(t->guest + T_VAL));
    c->r[3] = 1;
}

PPC_NATIVE(OSSetThreadPriority) {
    Thread* t = find(c->r[3]);
    if (!t || c->r[4] > 31) { c->r[3] = 0; return; }
    t->prio = (int)c->r[4];
    sync(t);
    if (t == cur) {
        Thread* o = pick(cur);
        if (o && o->prio < cur->prio && !sched_disabled) switch_to(o);
    } else {
        reschedule();
    }
    c->r[3] = 1;
}

PPC_NATIVE(OSGetThreadPriority) {
    Thread* t = find(c->r[3]);
    c->r[3] = t ? (uint32_t)t->prio : 31;
}

PPC_NATIVE(OSDisableScheduler) { c->r[3] = (uint32_t)sched_disabled++; }
PPC_NATIVE(OSEnableScheduler) { c->r[3] = (uint32_t)sched_disabled; if (sched_disabled > 0) sched_disabled--; }
PPC_NATIVE(__OSReschedule) { (void)c; reschedule(); }
PPC_NATIVE(OSIsThreadTerminated) { Thread* t = find(c->r[3]); c->r[3] = !t || t->state == MORIBUND || t->state == 0; }
PPC_NATIVE(OSIsThreadSuspended) { Thread* t = find(c->r[3]); c->r[3] = t && t->suspend > 0; }
PPC_NATIVE(OSDetachThread) {
    Thread* t = find(c->r[3]);
    if (!t) return;
    st16(t->guest + T_ATTR, ld16(t->guest + T_ATTR) | ATTR_DETACH);
    if (t->state == MORIBUND) { t->state = 0; sync(t); }
}
