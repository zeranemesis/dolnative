#pragma once
#include "ppc.h"

/* A Hudson coroutine can jump into a scheduler saved by another OS
   thread (MP7 m716). The host setjmp frame retains its original context
   pointer. Preserve that thread's registers while the coroutine uses it,
   including when preempted between the two jumps. */
static inline void bind_registers(PPCContext** current, PPCContext* home, PPCContext* target) {
    PPCContext* previous = *current;
    if (previous == target) return;
    if (previous != home) {
        PPCContext active = *previous;
        *previous = *home;
        *home = active;
    }
    if (target != home) {
        PPCContext parked = *target;
        *target = *home;
        *home = parked;
    }
    *current = target;
}
