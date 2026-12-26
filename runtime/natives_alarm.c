/* OSAlarm on the host clock. On the console alarms ride the decrementer interrupt; here they are checked
   where interrupts are delivered (retraces and idle waits, see alarm_poll) and their handler runs as an
   interrupt on the current thread: handler(OSAlarm* alarm, OSContext* context).
   OSAlarm: handler 0x00, tag 0x04, fire 0x08 (u64), prev 0x10, next 0x14, period 0x18 (u64), start 0x20 (u64).
   TP: JFWDisplay::threadSleep suspends the main thread and resumes it from an alarm. */
#include <windows.h>
#include "runtime.h"

typedef struct { uint32_t alarm, handler; uint64_t fire, period; } Alarm;
static Alarm alarms[128];
static int nalarms;


static void cancel(uint32_t alarm) {
    for (int i = 0; i < nalarms; i++)
        if (alarms[i].alarm == alarm) alarms[i] = alarms[--nalarms];
    st32(alarm, 0);
}

static int trace_alarm(void) { /* DOLN_TRACE_ALARM: read once */
    static int on = -1;
    if (on < 0) on = getenv("DOLN_TRACE_ALARM") != NULL;
    return on;
}
static void set(uint32_t alarm, uint64_t fire, uint64_t period, uint32_t handler) {
    cancel(alarm);
    if (nalarms == 128) ppc_fatal(ppc_current, alarm, "more than 128 alarms set at once");
    alarms[nalarms++] = (Alarm){alarm, handler, fire, period};
    ppc_idle_signal();
    if (trace_alarm())
        fprintf(stderr, "alarm: set %08X in %lld ticks period %llu handler %08X\n", alarm,
                (long long)(fire - ppc_clock()), (unsigned long long)period, handler);
    st32(alarm, handler);
    st64(alarm + 0x08, fire);
    st64(alarm + 0x18, period);
}

static uint64_t arg64(PPCContext* c, int r) { return (uint64_t)c->r[r] << 32 | c->r[r + 1]; }

PPC_NATIVE(OSInitAlarm) { (void)c; }
PPC_NATIVE(OSCreateAlarm) { st32(c->r[3], 0); st32(c->r[3] + 4, 0); }
PPC_NATIVE(OSCancelAlarm) { cancel(c->r[3]); }
/* OSSetAlarm(alarm, OSTime tick, handler): a 64-bit argument starts on an odd register (r5:r6) */
PPC_NATIVE(OSSetAlarm) { set(c->r[3], ppc_clock() + arg64(c, 5), 0, c->r[7]); }
PPC_NATIVE(OSSetAbsAlarm) { set(c->r[3], arg64(c, 5), 0, c->r[7]); }
/* OSSetPeriodicAlarm(alarm, OSTime start, OSTime period, handler) */
PPC_NATIVE(OSSetPeriodicAlarm) {
    /* Metroid Prime 1 and 2 restart the console after 10 s without a picture ("INFINITE LOOP"): on a slow or busy PC a
       mere loading takes that long, and the player would lose the game */
    if ((c->r[9] == 0x800079B8u && !memcmp(ppc_host(0x80000000), "GM8P01", 6)) ||
        (c->r[9] == 0x80008244u && !memcmp(ppc_host(0x80000000), "G2MP01", 6))) return;
    uint64_t start = arg64(c, 5), period = arg64(c, 7), now = ppc_clock(), fire = start;
    if (period && fire < now) fire += (now - fire + period - 1) / period * period; /* next tick from now */
    set(c->r[3], fire, period, c->r[9]);
    st64(c->r[3] + 0x20, start);
}
PPC_NATIVE(OSSetAlarmTag) { st32(c->r[3] + 4, c->r[4]); }
PPC_NATIVE(OSCancelAlarms) {
    for (int i = nalarms - 1; i >= 0; i--)
        if (ld32(alarms[i].alarm + 4) == c->r[3]) cancel(alarms[i].alarm);
}

/* Runs the handlers that are due; returns the host time (QueryPerformanceCounter) of the next one, 0 if none. */
LONGLONG alarm_poll(PPCContext* c, uint32_t thread_context) {
    uint64_t now = ppc_clock();
    for (int again = 1; again;) {
        again = 0;
        for (int i = 0; i < nalarms; i++) {
            if (alarms[i].fire > now) continue;
            Alarm a = alarms[i];
            if (a.period) {
                alarms[i].fire += a.period;
                /* as the console's InsertAlarm, the ticks a long stall missed (shaders, a sleeping PC) are not played back:
                   Metroid Prime 2 counts them and restarts the console at 10 s without a picture. A quarter of a second
                   is still caught up, the sound's short alarms being checked only once a retrace */
                if (alarms[i].fire + 40500000 / 4 < now) alarms[i].fire += ((now - alarms[i].fire) / a.period + 1) * a.period;
                st64(a.alarm + 0x08, alarms[i].fire);
            } else {
                alarms[i] = alarms[--nalarms];
                st32(a.alarm, 0);
            }
            PPCContext saved = *c;
            c->r[3] = a.alarm;
            c->r[4] = thread_context;
            ppc_call_indirect(c, a.handler);
            *c = saved;
            again = 1; /* the handler may have set or cancelled alarms */
            break;
        }
    }
    uint64_t next = 0;
    for (int i = 0; i < nalarms; i++)
        if (!next || alarms[i].fire < next) next = alarms[i].fire;
    if (!next) return 0;
    LARGE_INTEGER q, f;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&f);
    return q.QuadPart + (LONGLONG)((double)(next - now) * f.QuadPart / 40500000.0);
}
