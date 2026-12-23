/* The code of EA's sound banks (tools/ea_sounds.py) */
#pragma once
#include "ppc.h"
typedef struct {
    uint64_t key;   /* of its words, the targets of its calls left out */
    uint32_t words; /* up to and with its blr */
    void (*fn)(PPCContext* c, uint32_t at);
} EASound;
PPC_GAME_TABLE(EASound, ea_sounds, ea_sound_count);
