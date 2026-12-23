/* EA's sound banks (SSX On Tour) carry the PowerPC routine of each of their sounds; tools/ea_sounds.py translated them all
   ahead of time. A call into a bank finds its translation by what the routine is, wherever the game loaded it. */
#include "../ea_sounds.h"

/* a game translated before this existed has no table */
const EASound ea_sounds_none[1] = {{0, 0, 0}};
const unsigned ea_sound_count_none = 0;
#ifndef DOLN_ENGINE
#pragma comment(linker, "/alternatename:ea_sounds=ea_sounds_none")
#pragma comment(linker, "/alternatename:ea_sound_count=ea_sound_count_none")
#endif

/* An indirect call that found no function: 1 if it was one of them. Never cached: the next bank takes the same memory */
int ea_sound_call(PPCContext* c, uint32_t at) {
    if (!ea_sound_count || ld32(at) != 0x9421FFD0u) return 0;
    uint64_t h = 0xCBF29CE484222325ull;
    uint32_t n = 0, w;
    do {
        w = ld32(at + 4 * n);
        const uint32_t top = w >> 16;
        h = (h ^ (top == 0x3D80 || top == 0x618C ? w & 0xFFFF0000u : w)) * 0x100000001B3ull;
    } while (++n < 4096 && w != 0x4E800020u);
    unsigned lo = 0, hi = ea_sound_count; /* sorted by key */
    while (lo < hi) {
        const unsigned mid = (lo + hi) / 2;
        if (ea_sounds[mid].key < h) lo = mid + 1;
        else hi = mid;
    }
    if (lo == ea_sound_count || ea_sounds[lo].key != h || ea_sounds[lo].words != n) return 0;
    ea_sounds[lo].fn(c, at);
    return 1;
}
