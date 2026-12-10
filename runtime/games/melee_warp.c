/* Melee: goes straight to any of its modes, to check them all. Inactive unless DOLN_MELEE_WARP names a file; when that
   file appears, holding "mode state [stage c0 c1 c2 c3]" (GameModeKind, GameModeState id, StKind, CharacterKinds, in
   the decomp's headers; -1 for no fighter, +100 for one that stands still), the game leaves its scene for it. Fights: "6 4 stage ...", the game's own
   debug fight, its fighters played by the computer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime.h"

#define MACHINE 0x80479D30u /* state_machine: pending_mode +1, curr_state_id +3, pending_mode_change +0xC */
#define SCENE_END 0x80479D64u /* gm_80479D58.unk_C */

static int want_mode = -1, want_state;

/* "win" or "lose": the other fighters, or the first player's, are thrown out of the stage */
static uint32_t ko_until, ko_first;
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
    if (on < 0) on = (file = getenv("DOLN_MELEE_WARP")) != NULL && ppc_func_addr("gm_801A4014") == 0x801A4014u;
    if (!on || retrace % 20) return;
    if (retrace < ko_until) knock_out();
    FILE* f = fopen(file, "r");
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
    uint32_t dbg = ppc_var("un_803FA258"); /* the debug menu's choices */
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
    if (mode == 6 || mode != ld8(MACHINE)) { /* else another state of the solo mode being played */
        st8(MACHINE + 1, (uint8_t)mode);
        st8(MACHINE + 0x0C, 1);
    }
    st32(SCENE_END, 1);
    fprintf(stderr, "melee warp: mode %d state %d stage %d\n", mode, state, n == 7 ? stage : -1);
}

extern void g_gm_801A4014_orig(PPCContext* c); /* runs one scene of the current mode */
PPC_NATIVE(gm_801A4014) {
    if (want_mode == ld8(MACHINE)) {
        st8(MACHINE + 3, (uint8_t)want_state);
        want_mode = -1;
    }
    g_gm_801A4014_orig(c);
}
