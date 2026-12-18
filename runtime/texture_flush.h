#pragma once
#include <stdint.h>

typedef struct { const uint8_t* p; uint32_t n, gen; } Flush;
#define FLUSHES 1024 /* Resident Evil flushes its palettes before almost every draw */

/* First use already sees the new bytes. For a cached texture, any newer
   overlap invalidates it. Search recent writes first and stop on a hit. */
static inline int texture_flushed(const Flush* ring, uint32_t current, uint32_t seen,
                                  const uint8_t* data, uint32_t size) {
    if (!seen || current == seen) return 0;
    uint32_t start = current - seen > FLUSHES ? current - FLUSHES : seen;
    uintptr_t begin = (uintptr_t)data, end = begin + size;
    for (uint32_t g = current; g > start;) {
        const Flush* f = &ring[--g % FLUSHES];
        if (f->gen > seen && (uintptr_t)f->p < end && begin < (uintptr_t)f->p + f->n) return 1;
    }
    return 0;
}
