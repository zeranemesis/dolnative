/* Optional MP4 overlay warp for testing all zones (boards, minigames, rooms) without menu walking.
   Inactive unless DOLN_MP4_OVL=<id> or DOLN_MP4_SWEEP=<id1,id2,...> is set.
   Uses a 2-step warp via selmenuDll (86) with omOvlGotoEx so each previous overlay unloads cleanly
   and the overlay stack stays at depth 1 across an entire sweep. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime.h"

extern void g_omOvlCallEx_orig(PPCContext* c);
extern void g_omOvlGotoEx_orig(PPCContext* c);

static int sweep_ids[128];
static int sweep_count, sweep_pos;
static int warp_stage; /* 0 = idle, 1 = waiting in selmenuDll, 2 = running zone, 3 = done */
static int warp_wait;

static void init_sweep(void) {
    static int inited;
    if (inited) return;
    inited = 1;
    const char* s = getenv("DOLN_MP4_SWEEP");
    if (!s || !*s) s = getenv("DOLN_MP4_OVL");
    if (!s || !*s) return;
    while (*s && sweep_count < 128) {
        char* end;
        long v = strtol(s, &end, 10);
        if (end == s) break;
        sweep_ids[sweep_count++] = (int)v;
        s = *end == ',' ? end + 1 : end;
    }
}

static void maybe_warp(PPCContext* c) {
    init_sweep();
    if (!sweep_count || warp_stage != 0) return;
    if (c->r[3] == 1) return; /* let bootDll finish initializing sound groups and save */
    int target = sweep_ids[0];
    if (sweep_count == 1 && (target == 86 || (target >= 70 && target <= 85))) {
        fprintf(stderr, "dolnative: MP4 warp overlay %u -> %d\n", c->r[3], target);
        c->r[3] = (uint32_t)target;
        warp_stage = 3;
        return;
    }
    fprintf(stderr, "dolnative: MP4 warp step 1: %u -> 86 (selmenuDll), target %d\n", c->r[3], target);
    c->r[3] = 86;
    warp_stage = 1;
    warp_wait = 30;
}

static void launch_target(PPCContext* c, int target) {
    PPCContext saved = *c;
    uint32_t cfg = ppc_var("GWPlayerCfg");
    if (!cfg && !memcmp(ppc_host(0x80000000), "GMPE01", 6)) cfg = 0x8018FC10u;
    int board = target >= 89 && target <= 97;
    if (cfg) {
        for (int i = 0; i < 4; i++) {
            uint32_t p = cfg + (uint32_t)(i * 10);
            st16(p + 0, (uint16_t)i);        /* character: Mario, Luigi, Peach, Yoshi */
            st16(p + 2, (uint16_t)i);        /* pad_idx */
            st16(p + 4, 1);                  /* diff: normal */
            st16(p + 6, (uint16_t)(i / 2));  /* group: 0,0,1,1 */
            st16(p + 8, (uint16_t)(i != 0)); /* iscom: P1 human, P2-P4 CPU */
        }
        /* as the minigame mode does before a minigame (mgmodedll minigame.c): character data closed, then each
           player's motion folder read and its motions set up, and the first two players' model folders read */
        static const uint32_t mot_dir[4] = {0x5F0000, 0x1A0000, 0x6D0000, 0x8A0000}; /* MARIO..YOSHI MOT */
        static const uint32_t mdl_dir[4] = {0x5E0000, 0x190000, 0x6C0000, 0x890000}; /* MARIO..YOSHI MDL1 */
        uint32_t close_mdl = ppc_func_addr("CharModelDataClose"), close_data = ppc_func_addr("CharDataClose");
        uint32_t dir_read = ppc_func_addr("HuDataDirRead"), init_fn = ppc_func_addr("CharMotionInit");
        /* boards load their own: these folders on top run boards 3-5 out of memory (dvd.c:75) */
        if (board) close_mdl = close_data = dir_read = init_fn = 0;
        if (close_mdl) { c->r[3] = (uint32_t)-1; ppc_call_indirect(c, close_mdl); }
        if (close_data) { c->r[3] = (uint32_t)-1; ppc_call_indirect(c, close_data); }
        for (int i = 0; i < 4; i++) {
            if (dir_read) { c->r[3] = mot_dir[i]; ppc_call_indirect(c, dir_read); }
            if (init_fn) { c->r[3] = (uint32_t)i; ppc_call_indirect(c, init_fn); }
        }
        for (int i = 0; dir_read && i < 2; i++) { c->r[3] = mdl_dir[i]; ppc_call_indirect(c, dir_read); }
    }
    uint32_t mg_fn = ppc_func_addr("omMgIndexGet");
    if (mg_fn && !memcmp(ppc_host(0x80000000), "GMPE01", 6)) {
        c->r[3] = (uint32_t)(target == 3 ? 9 : target); /* instDll explains the next minigame: give it m401 */
        ppc_call_indirect(c, mg_fn);
        st16(0x8018FCF8u + 0x34u, (uint16_t)c->r[3]); /* GWSystem.mg_next */
        /* teams as the minigame mode sets them (free_play.c): 1 vs 3, 2 vs 2, else each alone. Two players of the
           same start spot in m416 (1 vs 3) normalize a zero vector: NaN positions, nothing drawn */
        int idx = (int)c->r[3];
        if (cfg && idx >= 0 && idx < 64) {
            uint8_t type = ld8(0x80131350u + (uint32_t)idx * 0x38u + 2u); /* mgInfoTbl[idx].type */
            for (int i = 0; i < 4; i++)
                st16(cfg + (uint32_t)(i * 10) + 6, (uint16_t)(type == 1 ? i != 0 : type == 2 ? i / 2 : i));
        }
    }
    if (board) {
        uint32_t bsi = ppc_func_addr("BoardSaveInit");
        uint32_t bpc = ppc_func_addr("BoardPartyConfigSet");
        if (bsi) { c->r[3] = (uint32_t)(target - 89); ppc_call_indirect(c, bsi); }
        if (bpc) {
            c->r[3] = 0; c->r[4] = 0; c->r[5] = 0; c->r[6] = 20;
            c->r[7] = 0; c->r[8] = 0; c->r[9] = 0; c->r[10] = 0;
            ppc_call_indirect(c, bpc);
        }
    }
    fprintf(stderr, "dolnative: MP4 warp overlay 86 -> %d\n", target);
    c->r[3] = (uint32_t)target;
    const char* evt = getenv("DOLN_MP4_EVT"); /* omovlevtno, e.g. the story scenes of mstory2Dll (77): 0..4 */
    c->r[4] = evt && *evt ? (uint32_t)atoi(evt) : 1;
    c->r[5] = 0;
    c->r[6] = 0;
    g_omOvlGotoEx_orig(c);
    *c = saved;
}

void hudson_warp_tick(PPCContext* c) {
    if (warp_stage == 1) {
        if (--warp_wait > 0) return;
        /* the zone's own fade-in is refused while selmenuDll's still runs (m406 then starts its avalanche early) */
        uint32_t wipe = ppc_var("wipeData");
        if (!wipe && !memcmp(ppc_host(0x80000000), "GMPE01", 6)) wipe = 0x80192360u;
        if (wipe && ld8(wipe + 0x4A)) return; /* WipeState.stat */
        int target = sweep_ids[sweep_pos];
        launch_target(c, target);
        if (sweep_pos + 1 < sweep_count) {
            warp_stage = 2;
            /* DOLN_MP4_SWEEP_SECS: seconds per zone (5) */
            const char* secs = getenv("DOLN_MP4_SWEEP_SECS");
            warp_wait = (secs && atoi(secs) > 0 ? atoi(secs) : 5) * 60;
        } else {
            warp_stage = 3;
        }
        return;
    }
    if (warp_stage == 2) {
        if (--warp_wait > 0) return;
        sweep_pos++;
        PPCContext saved = *c;
        fprintf(stderr, "dolnative: MP4 sweep return -> 86 (next %d)\n", sweep_ids[sweep_pos]);
        c->r[3] = 86;
        c->r[4] = 1;
        c->r[5] = 0;
        c->r[6] = 0;
        g_omOvlGotoEx_orig(c);
        *c = saved;
        warp_stage = 1;
        warp_wait = 30;
    }
}

PPC_NATIVE(omOvlCallEx) { maybe_warp(c); g_omOvlCallEx_orig(c); }
PPC_NATIVE(omOvlGotoEx) {
    init_sweep();
    if (sweep_count && c->r[3] == 77 && !memcmp(ppc_host(0x80000000), "GMPE01", 6)) {
        /* the story debug menu (79) skips the character select: its scenes then create character 0xFFFF.
           Mario..Yoshi, story character Mario, as the story mode leaves them */
        uint32_t cfg = ppc_var("GWPlayerCfg");
        if (!cfg) cfg = 0x8018FC10u;
        for (int i = 0; i < 4; i++)
            if (ld16(cfg + (uint32_t)(i * 10)) == 0xFFFF) st16(cfg + (uint32_t)(i * 10), (uint16_t)i);
        if ((int8_t)ld8(0x8018FCF8u + 0x0C) < 0) st8(0x8018FCF8u + 0x0C, 0); /* GWSystem.storyChar */
    }
    maybe_warp(c); g_omOvlGotoEx_orig(c); }
