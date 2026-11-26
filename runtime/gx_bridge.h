/* GX bridges: the game's GX calls go to Aurora's GX (native WebGPU renderer). */
#pragma once
#include <dolphin/gx.h>
#include <dolphin/vi.h>
#include "runtime.h"

extern int gx_frame_copied; /* GXCopyDisp seen since the last presented frame */
