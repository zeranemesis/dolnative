/* Display lists of the game's data, translated at recompilation (tools/static_dl.py writes static_dl.c in the
   generated code): each is a function of GX calls, found by the list's address when the game calls it. */
#pragma once
#include "gx_bridge.h"

typedef struct {
    uint32_t module, section, addr; /* module 0: the DOL, addr its address; else a REL section and offset */
    uint32_t size, vsize;           /* vsize: the vertex size its primitives were split with (0: none) */
    const u8* bytes;                /* the list as translated, the bytes read when it runs zeroed */
    const u16* read;                /* (offset, length) pairs of the bytes read when it runs */
    uint32_t nread;
    bool (*fn)(const u8* list); /* false (before any call) when the vertex format gives another vertex size */
} StaticDL;
extern const StaticDL static_dls[];
extern const unsigned static_dl_count;

void dolnative_draw_vertices(GXPrimitive prim, GXVtxFmt fmt, u32 nVerts, const u8* data, u32 size);
u32 dolnative_vertex_size(GXVtxFmt fmt);
/* a texture address of the list: a BP image pointer's 24 bits (physical address / 32) at that offset */
static inline void* image(const u8* l, unsigned off) {
    uint32_t v = (uint32_t)l[off] << 16 | (uint32_t)l[off + 1] << 8 | l[off + 2];
    return ppc_host(0x80000000u | v << 5);
}
