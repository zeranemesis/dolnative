/* Melee: goes straight to any of its modes, to check them all. Inactive unless DOLN_MELEE_WARP names a file; when that
   file appears, holding "mode state [stage c0 c1 c2 c3]" (GameModeKind, GameModeState id, StKind, CharacterKinds, in
   the decomp's headers; -1 for no fighter, +100 for one that stands still), the game leaves its scene for it. Fights: "6 4 stage ...", the game's own
   debug fight, its fighters played by the computer.
   From a zones list (runtime/zones.c), without the file: "call gm_801A4014 <mode> <state>", the mode starting afresh (its
   fighters and its stage are the mode's own data, set by the list), "call gm_801A4014 100 0" as "win", "... 101 0" as "lose".
   Classic, Adventure, All-Star clear their data as they start: <mode> <state> <data> <CharacterKind> <function> <arg> <arg>
   fills it then, as the selection screen does, and calls what that screen calls (0: nothing). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime.h"

static uint32_t machine; /* state_machine: pending_mode +1, curr_state_id +3, pending_mode_change +0xC */
#define SCENE_END (machine + 0x34) /* gm_80479D58.unk_C */
static uint32_t dbg; /* un_803FA258: the debug menu's choices */

static int want_mode = -1, want_state, afresh;
static uint32_t solo[5];

static int known(void) { /* the disc's version, by where its scene loop is */
    uint32_t a = ppc_func_addr("gm_801A4014");
    if (a == 0x801A4014u) machine = 0x80479D30u, dbg = ppc_var("un_803FA258"); /* American, 1.02 */
    if (a == 0x801A4B98u) machine = 0x8046AB38u, dbg = 0x803FB000u; /* European */
    return machine != 0;
}

/* "win" or "lose": the other fighters, or the first player's, are thrown out of the stage */
static uint32_t ko_until, ko_first, now;
static void knock_out(void) {
    uint32_t links = ppc_var("HSD_GObjPLinkHead");
    if (!links || !(links = ld32(links))) return;
    uint32_t first = 1; /* alone (a bonus stage): out too */
    for (uint32_t g = ld32(links + 4 * 8), n = 0; g >= 0x80000000u && n < 32; g = ld32(g + 8), n++)
        if (ld32(g + 0x2C) >= 0x80000000u && ld8(ld32(g + 0x2C) + 0x0C)) first = ko_first;
    for (uint32_t g = ld32(links + 4 * 8), n = 0; g >= 0x80000000u && n < 32; g = ld32(g + 8), n++) {
        uint32_t fp = ld32(g + 0x2C);
        if (fp < 0x80000000u || (ld8(fp + 0x0C) == 0) != first) continue;
        st32(fp + 0xB4, 0xC4FA0000u); /* y: -2000 */
        st32(fp + 0x1830, 0x43F90000u); /* 498% */
    }
}

void melee_warp_tick(uint32_t retrace) {
    static const char* file;
    static int on = -1;
    if (on < 0) on = ((file = getenv("DOLN_MELEE_WARP")) != NULL || getenv("DOLN_ZONES") != NULL) && known();
    now = retrace;
    if (!on || retrace % 20) return;
    if (retrace < ko_until) knock_out();
    FILE* f = file ? fopen(file, "r") : NULL;
    if (!f) return;
    int mode, state, stage, ch[4];
    char word[8] = {0};
    if (fscanf(f, "%7[a-z]", word) == 1) {
        fclose(f);
        remove(file);
        ko_first = !strcmp(word, "lose"), ko_until = retrace + 400; /* stocks too */
        return;
    }
    int n = fscanf(f, "%d %d %d %d %d %d %d", &mode, &state, &stage, &ch[0], &ch[1], &ch[2], &ch[3]);
    fclose(f);
    remove(file);
    if (n < 2) return;
    if (n == 7 && dbg) {
        int still = 0;
        st32(dbg + 0x08, (uint32_t)stage);
        for (uint32_t i = 0; i < 4; i++) {
            st32(dbg + 0x10 + 4 * i, ch[i] < 0 ? 0 : (uint32_t)ch[i] % 100);
            st32(dbg + 0x24 + 4 * i, ch[i] < 0 ? 3 : ch[i] < 100); /* none, person (still), computer */
            still |= ch[i] >= 100;
            st32(dbg + 0xB8 + 4 * i, 9); /* level */
        }
        st32(dbg + 0xD8, still ? 0 : 5); /* items: none, many */
    }
    want_mode = state < 0 ? -1 : mode, want_state = state; /* state -1: the mode starts where it does in the game */
    if (mode == 6 || mode != ld8(machine)) { /* else another state of the solo mode being played */
        st8(machine + 1, (uint8_t)mode);
        st8(machine + 0x0C, 1);
    }
    afresh = 0;
    st32(SCENE_END, 1);
    fprintf(stderr, "melee warp: mode %d state %d stage %d\n", mode, state, n == 7 ? stage : -1);
}

/* The files of the scene left: a selection screen empties their list as it opens, and frees those already relocated, which
   the heap would otherwise move for the next ones: the fight then reads a broken file, and the game stops ("Cannot find
   symbol"). The list of the scene asked for, written by the zones list, is kept.
   shortcut: a fight right after a selection screen still fails, that screen rewriting the list at each image; pass by another zone. */
static void forget_files(PPCContext* c) {
    uint32_t arg = c->r[3], scene, list[21];
    ppc_call_name(c, "lbDvd_GetPreloadCacheScene");
    scene = c->r[3];
    if (ld32(scene - 4) == 3) { /* fighters and stage in it: PreloadCache.persistent_heaps */
        for (uint32_t i = 0; i < 21; i++) list[i] = ld32(scene + 4 * i);
        ppc_call_name(c, "lbDvd_SetupVsPreloadCache");
        for (uint32_t i = 0; i < 21; i++) st32(scene + 4 * i, list[i]);
    }
    c->r[3] = arg;
}

/* The results are a page as wide as the 4:3 picture: its labels wait just past the left side, and their bands stop there.
   Until the scene ends, in the scenes' loop below (the scene's own end is skipped by a reset). */
extern void vi_page_43(int on);
extern void g_gm_Scene_Results_OnEnter_orig(PPCContext* c);
static int page;
PPC_NATIVE_LATE(gm_Scene_Results_OnEnter) {
    vi_page_43(page = 1);
    g_gm_Scene_Results_OnEnter_orig(c);
}

extern void g_gm_801A4014_orig(PPCContext* c); /* runs one scene of the current mode */
PPC_NATIVE(gm_801A4014) {
    if (c->r[3] < 0x80000000u) { /* a zones list's */
        if (!machine) return;
        if (c->r[3] >= 100) {
            ko_first = c->r[3] == 101, ko_until = now + 400;
            return;
        }
        want_mode = (int)c->r[3], want_state = (int)c->r[4], afresh = 1;
        for (int i = 0; i < 5; i++) solo[i] = c->r[5 + i];
        st8(machine + 1, (uint8_t)want_mode);
        st8(machine + 0x0C, 1);
        st32(SCENE_END, 1);
        return;
    }
    if (machine && want_mode == ld8(c->r[3] + 1)) { /* not the memory card's mode, which may come first */
        st8(machine + 3, (uint8_t)want_state);
        want_mode = -1;
        forget_files(c);
        if (afresh && solo[0] >= 0x80000000u) {
            uint32_t mode = c->r[3];
            st8(solo[0], (uint8_t)solo[1]);
            st8(solo[0] + 2, 2); /* normal */
            st8(solo[0] + 4, 120); /* no name tag */
            st8(solo[0] + 5, 3); /* stocks */
            if (solo[2]) {
                c->r[3] = solo[3], c->r[4] = solo[4];
                ppc_call_indirect(c, solo[2]);
            }
            c->r[3] = mode;
        }
    }
    g_gm_801A4014_orig(c);
    if (page) vi_page_43(page = 0);
    if (want_mode >= 0 && afresh) { /* the scene left may have asked for another mode as it ended */
        st8(machine + 1, (uint8_t)want_mode);
        st8(machine + 0x0C, 1);
    }
}
