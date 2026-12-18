#include "xfb.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static void reference(uint8_t* dst, const uint8_t* p, unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        const uint8_t* q = p + (i & ~1u) * 2;
        float y = 1.164f * (q[(i & 1) * 2] - 16), u = q[1] - 128.f, v = q[3] - 128.f;
        float rgb[] = {y + 1.596f*v, y - 0.392f*u - 0.813f*v, y + 2.017f*u};
        for (int j = 0; j < 3; j++) *dst++ = rgb[j] < 0 ? 0 : rgb[j] > 255 ? 255 : (uint8_t)rgb[j];
        *dst++ = 255;
    }
}

enum { N = 640 * 480 };
static uint8_t input[N*2+1], expected[N*4+2], result[N*4+2];

static int check(unsigned n) {
    reference(expected+1, input+1, n);
    xfb_convert(result+1, input+1, n);
    return memcmp(expected, result, n*4+2);
}

int main(int argc, char** argv) {
    // All 256^3 triples, with adjacent pairs using different chroma.
    unsigned n = 0;
    for (unsigned y = 0; y < 256; y += 2)
        for (unsigned uv = 0; uv < 65536; ++uv) {
            uint8_t* q = input+1+2*n;
            q[0] = y; q[1] = uv; q[2] = y+1; q[3] = uv >> 8;
            n += 2;
            if (n == N) {
                if (check(n)) return 1;
                n = 0;
            }
        }
    if (check(n)) return 1;
    for (unsigned i = 0; i < 128; i++) input[i+1] = (uint8_t)(i*97+21);
    for (unsigned i = 0; i <= 64; i += 2) {
        expected[4*i+1] = result[4*i+1] = 123;
        if (check(i)) return 1;
    }
    puts("XFB: all YUV values, unaligned rows and tails match");
    if (argc > 1) {
        void (*volatile convert)(uint8_t*, const uint8_t*, uint32_t);
        for (int i = 0; i < 2; i++) {
            convert = i ? xfb_convert : reference;
            clock_t start = clock();
            for (int j = 0; j < 300; j++) convert(result, input, N);
            printf("%s %.3f ms/frame\n", i ? "selected" : "reference",
                   (clock()-start)*1000.0/CLOCKS_PER_SEC/300);
        }
    }
    return 0;
}
