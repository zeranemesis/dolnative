/* JAudio's mixer (runtime/games/mix16.h): the SSE2 loops against the plain ones they replaced, extreme values included. */
#include "games/mix16.h"
#include <stdio.h>
#include <stdlib.h>

static uint32_t seed = 1;
static int16_t noise(void) {
    seed = seed * 1664525u + 1013904223u;
    uint32_t v = seed >> 8;
    return (v & 0xF0000) == 0 ? (int16_t)-32768 : (v & 0xF0000) == 0x10000 ? 32767 : (int16_t)v;
}

int main(void) {
    for (int turn = 0; turn < 200000; turn++) {
        int32_t a[80], b[80];
        int16_t x[80];
        int n = turn % 5 == 0 ? turn % 81 : turn & 1 ? 64 : 16;
        int32_t gain = turn % 7 == 0 ? noise() * 3 : noise();
        for (int i = 0; i < 80; i++) a[i] = b[i] = noise(), x[i] = noise();
        for (int i = 0; i < n; i++) a[i] = mix_clamp16(a[i] + (int32_t)((int64_t)x[i] * gain >> 16));
        mix_scaled(b, x, n, gain);
        if (memcmp(a, b, sizeof a)) { printf("mix_scaled: gain %d, %d samples: not the same\n", gain, n); return 1; }
    }
    uint64_t last = 0;
    int16_t h[4] = {0};
    for (int turn = 0; turn < 1000000; turn++) {
        int16_t c[4] = {noise(), noise(), noise(), noise()}, s = noise();
        memmove(h, h + 1, 3 * sizeof *h);
        h[3] = s;
        last = mix_push(last, s);
        uint32_t acc = 0; /* 32 bits, as the DSP's: it wraps */
        for (int k = 0; k < 4; k++) acc += (uint32_t)(h[k] * c[k]);
        if (mix_clamp16((int32_t)acc >> 15) != mix_fir4(last, c)) { puts("mix_fir4: not the same"); return 1; }
    }
    puts("Mixer checks passed");
    return 0;
}
