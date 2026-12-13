/* The Legend of Zelda: The Wind Waker (GZL): what its own code needs. Layouts: the zeldaret/tww decomp. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"

/* JKRThreadSwitch::callback(current, next): each JKRThread (list sThreadList, link at +0x18 { object, list, prev,
   next }) keeps its OSThread at +0x2C and its current heap at +0x60. This JSystem walks the list once, saving the
   current heap into `current`'s JKRThread and making `next`'s current, in list order: when `next` comes first, the
   heap just made current is what gets saved for `current`, and a thread without a heap (NULL) makes the current
   heap NULL. The main thread then ran without one: OSPanic in mDoExt_setCurrentHeap (Link's animations at the
   title, now and then; the boot's restoreCurrentHeap assertion). Later JSystems (TP; the decomp's demo version) save
   first and keep the current heap for a thread without one: the same here. A switch through the idle CPU comes as
   (current, 0) then (0, next), the callback keeping `current` in between. PAL has no data symbols: the addresses
   are read from the code (sCurrentHeap: becomeCurrentHeap's lwz r0,d(r13); sThreadList: the callback's lis/lwz). */
static uint32_t insn(uint32_t a) { return ld32(a); }
extern void g_callback__15JKRThreadSwitchFP8OSThreadP8OSThread_orig(PPCContext* c);
PPC_NATIVE(callback__15JKRThreadSwitchFP8OSThreadP8OSThread) {
    static uint32_t list, current_heap, pending, ok = 2;
    if (ok == 2) {
        ok = 0;
        uint32_t cb = ppc_func_addr("callback__15JKRThreadSwitchFP8OSThreadP8OSThread");
        uint32_t become = ppc_func_addr("becomeCurrentHeap__7JKRHeapFv");
        if (!memcmp(ppc_host(0x80000000), "GZL", 3) && cb && become && (insn(become) >> 16) == 0x800D) {
            current_heap = c->r[13] + (int16_t)insn(become);
            for (uint32_t a = cb; a < cb + 0x90; a += 4) {
                uint32_t i0 = insn(a), i1 = insn(a + 4);
                if ((i0 >> 26) == 15 && (i0 >> 16 & 31) == 0 && (i1 >> 26) == 32 && (i1 >> 16 & 31) == (i0 >> 21 & 31))
                    list = (i0 << 16) + (int16_t)i1; /* lis rA,hi; lwz rD,lo(rA) */
                if ((i0 >> 26) == 36 && (i0 >> 16 & 31) == 13 && !pending) pending = c->r[13] + (int16_t)i0; /* stw r29,d(r13) */
            }
            ok = list && pending;
            if (ok) fprintf(stderr, "tww: thread list %08X, current heap %08X\n", list, current_heap);
        }
        if (!ok && !memcmp(ppc_host(0x80000000), "GZL", 3)) fprintf(stderr, "tww: JKRThreadSwitch layout not found\n");
    }
    if (!ok) {
        g_callback__15JKRThreadSwitchFP8OSThreadP8OSThread_orig(c);
        return;
    }
    uint32_t from = c->r[3], next = c->r[4];
    if (!from && next) from = ld32(pending);
    uint32_t heap = ld32(current_heap), saved_for = 0;
    for (uint32_t link = ld32(list), n = 0; link && n < 256; link = ld32(link + 0xC), n++) {
        uint32_t t = ld32(link);
        if (next && ld32(t + 0x2C) == next && !ld32(t + 0x60)) st32(t + 0x60, heap);
        if (from && next && ld32(t + 0x2C) == from) saved_for = t;
    }
    g_callback__15JKRThreadSwitchFP8OSThreadP8OSThread_orig(c);
    if (saved_for) st32(saved_for + 0x60, heap);
}

/* DOLN_TWW_STAGE=stage,point,room[,layer] (testing): the game started from the file select goes there instead of
   where the save says (stages: the disc's res/Stage folders, "sea" room 44 Outset, "M_NewD2" Dragon Roost
   Cavern...). The name scene opens the prologue for a new file (dScnName_c +0x5F7 in PAL), the play scene instead. */
static const char* warp(void) { const char* s = getenv("DOLN_TWW_STAGE"); return s && *s ? s : NULL; }
extern void g_dComIfGs_gameStart__Fv_orig(PPCContext* c);
PPC_NATIVE(dComIfGs_gameStart__Fv) {
    g_dComIfGs_gameStart__Fv_orig(c);
    const char* s = warp();
    if (!s) return;
    char name[8] = {0};
    int point = 0, room = 0, layer = -1;
    if (sscanf(s, "%7[^,],%d,%d,%d", name, &point, &room, &layer) < 3) return;
    fprintf(stderr, "tww: stage %s point %d room %d layer %d\n", name, point, room, layer);
    uint32_t lr = c->lr, sp = c->r[1];
    c->r[1] -= 0x40; /* the name on the guest stack, under a frame of its own */
    for (int i = 0; i < 8; i++) st8(c->r[1] + 0x20 + i, (uint8_t)name[i]);
    st32(c->r[1], sp);
    c->r[3] = c->r[1] + 0x20;
    c->r[4] = (uint32_t)(int16_t)point;
    c->r[5] = (uint32_t)(int8_t)room;
    c->r[6] = (uint32_t)(int8_t)layer;
    c->f[1].d = 0.0;
    c->r[7] = 0;
    c->r[8] = 1;
    c->r[9] = 0;
    ppc_call_indirect(c, ppc_func_addr("dComIfGp_setNextStage__FPCcsScScfUliSc"));
    c->r[1] = sp;
    c->lr = lr;
}
extern void g_changeGameScene__10dScnName_cFv_orig(PPCContext* c);
PPC_NATIVE(changeGameScene__10dScnName_cFv) {
    if (warp()) st8(c->r[3] + 0x5F7, 0); /* PAL (0x55F in the decomp's USA build) */
    g_changeGameScene__10dScnName_cFv_orig(c);
}

/* 16:9: the file select is one menu around its cloth, in 4:3 in the middle: its buttons sliding in past a side would
   follow that side, then jump back. */
extern void vi_hud_centre(void);
extern void g__draw__14dFile_select_cFv_orig(PPCContext* c);
PPC_NATIVE(_draw__14dFile_select_cFv) {
    vi_hud_centre();
    g__draw__14dFile_select_cFv_orig(c);
}
/* Nor is the title's boat, a 3D model in 2D, a HUD to share out between the sides */
extern void g_d_a_title_daTitle_Draw__FP9daTitle_c_orig(PPCContext* c);
PPC_NATIVE(d_a_title_daTitle_Draw__FP9daTitle_c) {
    vi_hud_centre();
    g_d_a_title_daTitle_Draw__FP9daTitle_c_orig(c);
}
