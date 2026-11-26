/* DOLN_TRACE_SND: what Hudson's msm is asked to play and what it answers (the translated code runs). */
#include <stdlib.h>
#include "../runtime.h"

static int tracing(void) { static int t = -1; if (t < 0) t = getenv("DOLN_TRACE_SND") != NULL; return t; }

extern void g_msmMusPlay_orig(PPCContext* c);
extern void g_msmSePlay_orig(PPCContext* c);
extern void g_msmStreamPlay_orig(PPCContext* c);

#define WRAP(name)                                                                     \
    PPC_NATIVE(name) {                                                                 \
        uint32_t id = c->r[3];                                                         \
        g_##name##_orig(c);                                                            \
        if (tracing()) fprintf(stderr, "msm: " #name " %u -> %d\n", id, (int)c->r[3]); \
    }
/* tools/recomp.py finds natives by their PPC_NATIVE(name) text: */
/* PPC_NATIVE(msmMusPlay) PPC_NATIVE(msmSePlay) PPC_NATIVE(msmStreamPlay) */
WRAP(msmMusPlay)
WRAP(msmSePlay)
WRAP(msmStreamPlay)
