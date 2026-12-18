#include "texture_flush.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static Flush ring[FLUSHES];
static uint8_t ram[65536];

static int original(uint32_t current, uint32_t seen, const uint8_t* d, uint32_t size) {
    uint32_t hit = 0;
    for (uint32_t g = current - seen > FLUSHES ? current - FLUSHES : seen; g < current; g++) {
        const Flush* f = &ring[g % FLUSHES];
        if (f->gen > seen && f->gen > hit && f->p < d + size && d < f->p + f->n) hit = f->gen;
    }
    return hit && seen;
}

int main(int argc, char** argv) {
    for (uint32_t i = 0; i < 100000; ++i) {
        uint32_t current = i + 1;
        ring[i % FLUSHES] = (Flush){ram + rand() % 32000, 1 + rand() % 1024, current};
        uint32_t seen = i % 3 == 0 ? 0 : current - rand() % (current < 2048 ? current : 2048);
        const uint8_t* data = ram + rand() % 32000;
        uint32_t size = 1 + rand() % 2048;
        if (original(current, seen, data, size) != texture_flushed(ring, current, seen, data, size)) return 1;
    }
    puts("Texture flush checks: 100000 matches");
    if (argc > 1) {
        for (int mode = 0; mode < 2; ++mode) {
            unsigned hits = 0;
            clock_t start = clock();
            for (unsigned i = 0; i < 200000; ++i) {
                unsigned seen = i % 3 ? 100000 - (i % 1024) : 0;
                const uint8_t* p = ram + i % 32000;
                hits += mode ? texture_flushed(ring, 100000, seen, p, 256) : original(100000, seen, p, 256);
            }
            printf("%s %u hits %.3f s\n", mode ? "new" : "old", hits, (double)(clock()-start)/CLOCKS_PER_SEC);
        }
    }
    return 0;
}
