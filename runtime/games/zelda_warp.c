/* Optional stage sweep for testing every stage of Twilight Princess and The Wind Waker in one run.
   Inactive unless DOLN_ZELDA_SWEEP=stage,point,room[,layer];stage,... is set: from retrace DOLN_ZELDA_SWEEP_START
   (3000, the game by then in play from a save) on, one stage of the list every DOLN_ZELDA_SWEEP_SECS seconds (12),
   asked of dComIfGp_setNextStage from the retrace as hudson_warp.c's sweep. Each prints "zelda sweep <i> <stage>". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime.h"

#define MAX_STAGES 256
static struct { char name[8]; int point, room, layer; } stages[MAX_STAGES];
static int count, pos, inited;
static uint32_t start_at, every, next_at;

static void init(void) {
    inited = 1;
    const char* s = getenv("DOLN_ZELDA_SWEEP");
    if (!s || !*s) return;
    while (*s && count < MAX_STAGES) {
        int n = 0, layer = -1;
        char name[8] = {0};
        int point = 0, room = 0;
        if (sscanf(s, "%7[^,;],%d,%d%n", name, &point, &room, &n) < 3) break;
        s += n;
        if (*s == ',') { int m = 0; if (sscanf(s, ",%d%n", &layer, &m) == 1) s += m; }
        memcpy(stages[count].name, name, 8);
        stages[count].point = point; stages[count].room = room; stages[count].layer = layer;
        count++;
        while (*s && *s != ';') s++;
        if (*s == ';') s++;
    }
    const char* a = getenv("DOLN_ZELDA_SWEEP_START");
    const char* b = getenv("DOLN_ZELDA_SWEEP_SECS");
    start_at = a && atoi(a) > 0 ? (uint32_t)atoi(a) : 3000u;
    every = (b && atoi(b) > 0 ? (uint32_t)atoi(b) : 12u) * 60u;
    next_at = start_at;
}

void zelda_warp_tick(PPCContext* c, uint32_t retrace) {
    if (!inited) init();
    if (pos >= count || retrace < next_at) return;
    /* TP: the short form (stage, point, room, layer); TWW: (stage, point, room, layer, speed, mode, setPoint, wipe) */
    uint32_t tp = ppc_func_addr("dComIfGp_setNextStage__FPCcsScSc");
    uint32_t fn = tp ? tp : ppc_func_addr("dComIfGp_setNextStage__FPCcsScScfUliSc");
    if (!fn) { pos = count; return; }
    PPCContext saved = *c;
    uint32_t sp = c->r[1];
    c->r[1] -= 0x40; /* the name on the guest stack, under a frame of its own */
    st32(c->r[1], sp);
    for (int i = 0; i < 8; i++) st8(c->r[1] + 0x20 + (uint32_t)i, (uint8_t)stages[pos].name[i]);
    c->r[3] = c->r[1] + 0x20;
    c->r[4] = (uint32_t)(int16_t)stages[pos].point;
    c->r[5] = (uint32_t)(int8_t)stages[pos].room;
    c->r[6] = (uint32_t)(int8_t)stages[pos].layer;
    c->f[1].d = 0.0;
    c->r[7] = 0;
    c->r[8] = 1;
    c->r[9] = 0;
    fprintf(stderr, "zelda sweep %d %s point %d room %d layer %d\n", pos, stages[pos].name, stages[pos].point,
            stages[pos].room, stages[pos].layer);
    ppc_call_indirect(c, fn);
    *c = saved;
    pos++;
    next_at = retrace + every;
}
