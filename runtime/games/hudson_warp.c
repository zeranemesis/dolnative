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
extern void g_HuPrcVSleep_orig(PPCContext* c);

static int sweep_ids[128];

/* the debug menu overlay the warp goes through: selmenuDll is 86 in MP4, selmenuDLL 112 in MP5 */
/* the disc id, read once at the first overlay call: a game may later write over 0x80000000 (MP5 after m528) */
static int is_game(const char* id) {
    static char disc[7];
    if (!disc[0]) memcpy(disc, ppc_host(0x80000000), 6);
    return !strncmp(disc, id, strlen(id));
}
static uint32_t sel_ovl(void) { return is_game("GP5") ? 112u : is_game("GP6") || is_game("GP7") ? 118u : 86u; /* selmenuDLL */ }
static int sweep_count, sweep_pos;
static int warp_stage; /* 0 = idle, 1 = waiting in selmenuDll, 2 = running zone, 3 = done, 4 = returning, 5 = loading menu */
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
    if (is_game("GP7") && c->r[3] != 5) return; /* MP7: boot (2) and title (3) run, their call to fileseldll is taken */
    int target = sweep_ids[0];
    if (sweep_count == 1 && ((uint32_t)target == sel_ovl() || (sel_ovl() == 86 && target >= 70 && target <= 85))) {
        fprintf(stderr, "dolnative: MP4 warp overlay %u -> %d\n", c->r[3], target);
        c->r[3] = (uint32_t)target;
        warp_stage = 3;
        return;
    }
    fprintf(stderr, "dolnative: MP4 warp step 1: %u -> %u (selmenuDll), target %d\n", c->r[3], sel_ovl(), target);
    /* MP5 bootDll reads DATA_filesel before calling fileseldll, which closes it: skipped, its 1.4 MB would stay in
       the DVD heap and the larger minigames (m549) run out of it. PAL numbers the directories differently */
    uint32_t close = ppc_func_addr("HuDataDirClose");
    if (c->r[3] == 6 && close && is_game("GP5")) {
        PPCContext saved = *c;
        c->r[3] = is_game("GP5P") ? 0x330000u : 0x220000u;
        ppc_call_indirect(c, close);
        *c = saved;
    }
    if (c->r[3] == 5 && close && is_game("GP7P")) { /* MP7 PAL: the title reads DATA 0x39 that fileseldll closes */
        PPCContext saved = *c;
        c->r[3] = 0x390000u;
        ppc_call_indirect(c, close);
        *c = saved;
    }
    c->r[3] = sel_ovl();
    warp_stage = 1;
    warp_wait = 30;
}

/* MP5 and MP7, as selmenuDLL leaves a minigame (MP5 selmenu.c SMGroupSet, SMExit): Mario, Luigi, Peach, Yoshi...,
   P1 human, teams from the minigame's type, GwSystem.mgNo, every player's motions. MP7: MgDataTbl entries of 0x7C,
   mgNo at GwSystem+0x40, and its 8-player minigames (type 8) take GwPlayerNum 8, two players to a pad */
/* mgDataTbl: its PAL name is off (the US .data names are moved by one amount there, the table starts where it
   changes), so it is found by what it holds: m501..m504 (overlays 15..18) at the head, one MGDATA (0x50) apart */
static uint32_t mp5_mgdata(void) {
    static uint32_t tbl;
    uint32_t a = ppc_var("mgDataTbl");
    if (!tbl && a && ld16(a) == 15 && ld16(a + 0x50) == 16) tbl = a;
    for (a = 0x80100000u; !tbl && a < 0x80300000u; a += 4)
        if (ld16(a) == 15 && ld16(a + 0x50) == 16 && ld16(a + 0xA0) == 17 && ld16(a + 0xF0) == 18 && ld8(a + 2) < 10)
            tbl = a;
    return tbl;
}

static void mg_setup(PPCContext* c, int target) {
    int mp7 = is_game("GP7"), pal7 = is_game("GP7P"), pal6 = is_game("GP6P");
    /* MP6 PAL read from its code (GWPlayerCoinGet, MgNoGet): MgNoGet takes the running overlay, no mgNo to set */
    uint32_t cfg = pal6 ? 0x80282E48u : ppc_var("GwPlayerConf"), sys = pal6 ? 0 : ppc_var("GwSystem");
    /* MP7 PAL addresses read from its code (selmenuDLL, MgNoGet): the names moved from the US decomp miss them */
    uint32_t tbl = pal7 ? 0x8025F28Cu : mp7 ? ppc_var("MgDataTbl") : pal6 ? 0x8022FF44u : mp5_mgdata();
    uint32_t num = pal7 ? 0x80314FECu : mp7 ? ppc_var("GwPlayerNum") : 0;
    uint32_t stride = mp7 || pal6 ? 0x7Cu : 0x50u;
    uint32_t mg_get = ppc_func_addr("MgNoGet"), mot_get = ppc_func_addr("CharMotionAMemPGet");
    uint32_t mot_init = ppc_func_addr("CharMotionInit");
    int type = 0;
    for (uint32_t e = tbl; tbl && ld16(e) != 0xFFFF && e < tbl + stride * 100u; e += stride) /* MGDATA: ovl, type, flag */
        if (ld16(e) == (uint16_t)target) {
            type = ld8(e + 2);
            if (!mp7 && !pal6 && type == 2 && (ld8(e + 3) & 0x20)) type = 0; /* MP5 MG_FLAG_GRPORDER: a group per player */
            break;
        }
    int eight = mp7 && target == 109; /* mgicedll: eight characters, no minigame of its own */
    int n = (mp7 && type == 8) || eight ? 8 : 4;
    if (num) st32(num, (uint32_t)n);
    for (int i = 0; cfg && i < n; i++) {
        uint32_t p = cfg + (uint32_t)(i * 10); /* GWPLAYERCONF: charNo, padNo, dif, grp, type (COM) */
        int pad = n == 8 ? i / 2 : i;
        st16(p + 0, (uint16_t)i);
        st16(p + 2, (uint16_t)pad);
        st16(p + 4, 1);
        st16(p + 6, (uint16_t)(type == 1 ? i != 0 : type == 2 || n == 8 ? i / 2 : i)); /* 1 vs 3, 2 vs 2, alone */
        st16(p + 8, (uint16_t)(pad != 0));
        if (mot_get && mot_init && (i < 4 || eight)) {
            c->r[3] = (uint32_t)i; ppc_call_indirect(c, mot_get);
            if (!c->r[3]) { c->r[3] = (uint32_t)i; ppc_call_indirect(c, mot_init); }
        }
    }
    if (mg_get && sys) {
        c->r[3] = (uint32_t)target; ppc_call_indirect(c, mg_get);
        st16(sys + (mp7 ? 0x40u : 0x34u), (uint16_t)c->r[3]); /* GwSystem.mgNo */
    }
    fprintf(stderr, "dolnative: minigame %d type %d, %d players\n", target, type, n);
}


static void launch_target(PPCContext* c, int target) {
    PPCContext saved = *c;
    int mp5 = is_game("GP5") || is_game("GP6P") || is_game("GP7"); /* the selmenuDLL games */
    if (mp5) mg_setup(c, target);
    /* MP7: m722 mirrors its second camera and undoes it at its own end only: left before, the second view of every
       later split screen was seen from under the floor */
    uint32_t mirror = is_game("GP7") ? ppc_func_addr("Hu3DCameraReflectKill") : 0;
    if (mirror) { c->r[3] = 0xFFFFFFFFu; ppc_call_indirect(c, mirror); }
    uint32_t cfg = mp5 ? 0 : ppc_var("GWPlayerCfg");
    if (!cfg && is_game("GMPE01")) cfg = 0x8018FC10u;
    int board = sel_ovl() == 86 && target >= 89 && target <= 97;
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
    uint32_t sys = ppc_var("GWSystem"), info = ppc_var("mgInfoTbl");
    if (is_game("GMPE01")) sys = 0x8018FCF8u, info = 0x80131350u;
    if (mg_fn && sys && info) {
        c->r[3] = (uint32_t)(target == 3 ? 9 : target); /* instDll explains the next minigame: give it m401 */
        ppc_call_indirect(c, mg_fn);
        st16(sys + 0x34u, (uint16_t)c->r[3]); /* GWSystem.mg_next */
        /* teams as the minigame mode sets them (free_play.c): 1 vs 3, 2 vs 2, else each alone. Two players of the
           same start spot in m416 (1 vs 3) normalize a zero vector: NaN positions, nothing drawn */
        int idx = (int)c->r[3];
        if (cfg && idx >= 0 && idx < 64) {
            uint8_t type = ld8(info + (uint32_t)idx * 0x38u + 2u); /* mgInfoTbl[idx].type */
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
    fprintf(stderr, "dolnative: MP4 warp overlay %u -> %d\n", sel_ovl(), target);
    c->r[3] = (uint32_t)target;
    const char* evt = getenv("DOLN_MP4_EVT"); /* omovlevtno, e.g. the story scenes of mstory2Dll (77): 0..4 */
    c->r[4] = evt && *evt ? (uint32_t)atoi(evt) : 1;
    c->r[5] = 0;
    c->r[6] = 0;
    g_omOvlGotoEx_orig(c);
    *c = saved;
}

/* A large outgoing overlay can take longer than the old 30-field delay
   to unload. Entering the next game during that interval bypasses the
   menu's audio group selection (e.g. m401 -> m402 loses group 19). */
static int return_pending, launch_pending = -1;
void hudson_warp_linked(const char* name) {
    if (warp_stage == 5 && !_stricmp(name, "selmenuDll")) {
        warp_stage = 1;
        warp_wait = 30;
    }
    /* a minigame that ended is back at the title: the next zone goes in by the title's own exit, as the first did. Taken
       away from the title at once, its processes and hooks lived on and ran in the later modules (MP7 m724, MP6 m655) */
    if (warp_stage == 3 && launch_pending < 0 && !_strnicmp(name, "boot", 4)) warp_stage = 0;
}
void hudson_warp_tick(PPCContext* c) {
    if (warp_stage == 1) {
        if (--warp_wait > 0) return;
        /* the zone's own fade-in is refused while selmenuDll's still runs (m406 then starts its avalanche early) */
        uint32_t wipe = ppc_var("wipeData");
        if (!wipe && is_game("GMPE01")) wipe = 0x80192360u;
        uint32_t wstat = sel_ovl() == 118 ? 0x39u : sel_ovl() == 112 ? 0x3Au : 0x4Au; /* WipeState.stat (MP5, MP7: WIPEWORK) */
        if (wipe && ld8(wipe + wstat) && !(sel_ovl() == 118 && ld8(wipe + wstat) == 3)) return; /* MP7: 3 = done too */
        /* made by the game's next HuPrcVSleep, as the return below: the character folders it reads wait for ARAM
           callbacks that never come inside the retrace */
        launch_pending = sweep_ids[sweep_pos];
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
        /* made by the game's next HuPrcVSleep: from the retrace, the zone's processes it kills leave by longjmp and
           the retrace never ends, so the ARAM callbacks the menu's loading waits for never come */
        return_pending = 1;
        warp_stage = 4;
    }
}

/* zones.c, "party <overlay>", asked again at every retrace: 1 once that overlay is launched, 0 on the way, -1 as long as
   the game has not left its title (its own next overlay call is the one taken) */
int hudson_warp_to(int id) {
    static int asked = -1;
    init_sweep();
    if (asked != id) {
        if (warp_stage == 3 && launch_pending < 0) return_pending = 1, warp_stage = 4; /* back to selmenuDll, then there */
        else if (warp_stage) return 0;
        asked = sweep_ids[0] = id;
        sweep_count = 1;
        sweep_pos = 0;
    }
    return !warp_stage ? -1 : warp_stage == 3 && launch_pending < 0;
}

#ifndef DOLN_LEGACY_SLEEP
PPC_NATIVE(HuPrcVSleep) {
    if (launch_pending >= 0) {
        int target = launch_pending;
        launch_pending = -1;
        launch_target(c, target);
    } else if (return_pending) {
        return_pending = 0;
        fprintf(stderr, "dolnative: MP4 sweep return -> %u (next %d)\n", sel_ovl(), sweep_ids[sweep_pos]);
        warp_stage = 5; /* wait for this return to actually link selmenuDll */
        PPCContext saved = *c;
        c->r[3] = sel_ovl();
        c->r[4] = 1;
        c->r[5] = 0;
        c->r[6] = 0;
        g_omOvlGotoEx_orig(c);
        *c = saved;
    }
    g_HuPrcVSleep_orig(c);
}
#endif

/* MP6, MP7: a board killed by the return above asks for its results screen (mbOMDestroy), over the menu asked
   for: the menu then never came and every board after the first was given up on */
static void keep_return(PPCContext* c) {
    if (warp_stage == 5 && sel_ovl() == 118) c->r[3] = 118, c->r[4] = 1, c->r[5] = 0, c->r[6] = 0;
}
PPC_NATIVE(omOvlCallEx) { keep_return(c); maybe_warp(c); g_omOvlCallEx_orig(c); }
PPC_NATIVE(omOvlGotoEx) {
    init_sweep();
    if (sweep_count && c->r[3] == 77 && is_game("GMPE01")) {
        /* the story debug menu (79) skips the character select: its scenes then create character 0xFFFF.
           Mario..Yoshi, story character Mario, as the story mode leaves them */
        uint32_t cfg = ppc_var("GWPlayerCfg");
        if (!cfg) cfg = 0x8018FC10u;
        for (int i = 0; i < 4; i++)
            if (ld16(cfg + (uint32_t)(i * 10)) == 0xFFFF) st16(cfg + (uint32_t)(i * 10), (uint16_t)i);
        if ((int8_t)ld8(0x8018FCF8u + 0x0C) < 0) st8(0x8018FCF8u + 0x0C, 0); /* GWSystem.storyChar */
    }
    keep_return(c); maybe_warp(c); g_omOvlGotoEx_orig(c); }
