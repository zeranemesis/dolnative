/* What a game.dll hands to the engine compiled apart from it (tools/engine.py writes both ends) */
#pragma once
#include "ppc.h"
#include "ea_sounds.h"
#include "static_dl.h"
typedef struct {
    const char* build; /* the engine this game was compiled for */
    const PPCFuncEntry* funcs; unsigned func_count;
    const PPCVar* vars; unsigned var_count;
    const PPCRelSection* rel_sections; unsigned rel_section_count;
    const PPCRelModule* rel_modules; unsigned rel_module_count;
    const StaticDL* static_dls; unsigned static_dl_count;
    const EASound* ea_sounds; unsigned ea_sound_count;
    const PPCFunc* originals; /* the translations the natives wrap, in the order of the engine's list */
    uint8_t** mem;
} DolnGame;
