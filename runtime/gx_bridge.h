/* GX bridges: the game's GX calls go to Aurora's GX (native WebGPU renderer). */
#pragma once
#include <dolphin/gx.h>
#include <dolphin/vi.h>
#include "runtime.h"

/* Texture objects made from guest images take the id of the first one with the same bytes, so that
   Aurora's GPU texture cache finds them (guest addresses) */
void gx_canon_tex(GXTexObj* obj, uint32_t image, uint32_t w, uint32_t h, uint32_t fmt, uint32_t mip);
GXTlutObj* gx_palette(uint32_t lut, uint32_t fmt, uint32_t n, uint32_t name); /* the copy to load under this name; NULL: none */
extern int gx_frame_copied; /* GXCopyDisp seen since the last presented frame */
