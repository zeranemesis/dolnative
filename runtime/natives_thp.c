/* Native GameCube THP video decoder (THPVideoDecode): baseline JPEG with unescaped 0xFF scan bytes,
   writing directly to GameCube GX_TF_I8 (8x4) tiled Y, U, V buffers. Replaces the translated PowerPC
   software JPEG decoder (~15-20x faster; shared by MP4, MKDD, MP5-7, Pikmin, etc.). */
#include <stdint.h>
#include <string.h>
#include "runtime.h"

static const uint8_t zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

#define FAST_BITS 10
typedef struct {
    uint16_t fast[1 << FAST_BITS]; /* low 8 = symbol, high 8 = code length (0 = slow path) */
    uint32_t maxcode[18];
    int32_t  delta[18];
    uint8_t  values[256];
} Huff;

typedef struct {
    const uint8_t* ptr;
    uint64_t buf;
    int bits;
} Bits;

static inline void bits_refill(Bits* b) {
    while (b->bits <= 56) {
        b->buf = (b->buf << 8) | *b->ptr++;
        b->bits += 8;
    }
}

static inline int32_t bits_receive(Bits* b, int n) {
    if (!n) return 0;
    if (b->bits < n) bits_refill(b);
    b->bits -= n;
    int32_t v = (int32_t)((b->buf >> b->bits) & ((1u << n) - 1u));
    if (v < (1 << (n - 1))) v -= (1 << n) - 1;
    return v;
}

static inline uint8_t huff_decode(Bits* b, const Huff* h) {
    if (b->bits < 16) bits_refill(b);
    uint32_t peek = (uint32_t)((b->buf >> (b->bits - FAST_BITS)) & ((1u << FAST_BITS) - 1u));
    uint16_t e = h->fast[peek];
    if (__builtin_expect(e != 0, 1)) {
        b->bits -= e >> 8;
        return (uint8_t)e;
    }
    uint32_t code = (uint32_t)((b->buf >> (b->bits - 16)) & 0xFFFFu);
    int len = FAST_BITS + 1;
    while (len <= 16 && (code >> (16 - len)) >= h->maxcode[len]) len++;
    if (len > 16) return 0;
    b->bits -= len;
    return h->values[(int32_t)(code >> (16 - len)) + h->delta[len]];
}

static void huff_build(Huff* h, const uint8_t counts[16], const uint8_t* vals) {
    memset(h->fast, 0, sizeof h->fast);
    int k = 0;
    uint32_t code = 0;
    for (int len = 1; len <= 16; len++) {
        h->delta[len] = k - (int32_t)code;
        for (int i = 0; i < counts[len - 1]; i++, k++, code++) {
            h->values[k] = vals[k];
            if (len <= FAST_BITS) {
                uint32_t fill = 1u << (FAST_BITS - len);
                uint32_t base = code << (FAST_BITS - len);
                uint16_t entry = (uint16_t)((len << 8) | vals[k]);
                for (uint32_t j = 0; j < fill; j++) h->fast[base + j] = entry;
            }
        }
        h->maxcode[len] = code;
        code <<= 1;
    }
}

static inline uint8_t clamp8(int32_t v) {
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* Separable 8x8 integer IDCT (Loeffler/stb_image fixed-point 12-bit), writing directly into two
   8x4 GameCube GX_TF_I8 tiles (rows 0..3 at dst0, rows 4..7 at dst1). */
#define F2F(x) ((int32_t)((x) * 4096.0 + 0.5))
static void idct_8x8_to_i8_tiles(const int16_t coef[64], uint8_t* dst0, uint8_t* dst1) {
    int32_t tmp[64];
    for (int i = 0; i < 8; i++) {
        int32_t s0 = coef[i + 0], s1 = coef[i + 8], s2 = coef[i + 16], s3 = coef[i + 24];
        int32_t s4 = coef[i + 32], s5 = coef[i + 40], s6 = coef[i + 48], s7 = coef[i + 56];
        if ((s1 | s2 | s3 | s4 | s5 | s6 | s7) == 0) {
            int32_t dc = s0 << 2;
            tmp[i + 0] = tmp[i + 8] = tmp[i + 16] = tmp[i + 24] = dc;
            tmp[i + 32] = tmp[i + 40] = tmp[i + 48] = tmp[i + 56] = dc;
            continue;
        }
        int32_t p1 = (s2 + s6) * F2F(0.5411961);
        int32_t t2 = p1 + s6 * F2F(-1.847759065);
        int32_t t3 = p1 + s2 * F2F(0.765366865);
        int32_t t0 = (s0 + s4) << 12;
        int32_t t1 = (s0 - s4) << 12;
        int32_t x0 = t0 + t3 + 512, x3 = t0 - t3 + 512;
        int32_t x1 = t1 + t2 + 512, x2 = t1 - t2 + 512;
        int32_t p3 = s7 + s3, p4 = s5 + s1, p5 = (p3 + p4) * F2F(1.175875602);
        int32_t u0 = s7 * F2F(0.298631336), u1 = s5 * F2F(2.053119869);
        int32_t u2 = s3 * F2F(3.072711026), u3 = s1 * F2F(1.501321110);
        int32_t q1 = (s7 + s1) * F2F(-0.899976223), q2 = (s5 + s3) * F2F(-2.562915447);
        p3 = p3 * F2F(-1.961570560) + p5;
        p4 = p4 * F2F(-0.390180644) + p5;
        u0 += q1 + p3; u1 += q2 + p4; u2 += q2 + p3; u3 += q1 + p4;
        tmp[i + 0] = (x0 + u3) >> 10; tmp[i + 56] = (x0 - u3) >> 10;
        tmp[i + 8] = (x1 + u2) >> 10; tmp[i + 48] = (x1 - u2) >> 10;
        tmp[i + 16] = (x2 + u1) >> 10; tmp[i + 40] = (x2 - u1) >> 10;
        tmp[i + 24] = (x3 + u0) >> 10; tmp[i + 32] = (x3 - u0) >> 10;
    }
    for (int r = 0; r < 8; r++) {
        uint8_t* out = r < 4 ? dst0 + r * 8 : dst1 + (r - 4) * 8;
        const int32_t* v = tmp + r * 8;
        int32_t x0 = (v[0] + v[4]) << 12;
        int32_t x1 = (v[0] - v[4]) << 12;
        int32_t p1 = (v[2] + v[6]) * F2F(0.5411961);
        int32_t t2 = p1 + v[6] * F2F(-1.847759065);
        int32_t t3 = p1 + v[2] * F2F(0.765366865);
        int32_t y0 = x0 + t3 + 65536 + (128 << 17), y3 = x0 - t3 + 65536 + (128 << 17);
        int32_t y1 = x1 + t2 + 65536 + (128 << 17), y2 = x1 - t2 + 65536 + (128 << 17);
        int32_t p3 = v[7] + v[3], p4 = v[5] + v[1], p5 = (p3 + p4) * F2F(1.175875602);
        int32_t u0 = v[7] * F2F(0.298631336), u1 = v[5] * F2F(2.053119869);
        int32_t u2 = v[3] * F2F(3.072711026), u3 = v[1] * F2F(1.501321110);
        int32_t q1 = (v[7] + v[1]) * F2F(-0.899976223), q2 = (v[5] + v[3]) * F2F(-2.562915447);
        p3 = p3 * F2F(-1.961570560) + p5;
        p4 = p4 * F2F(-0.390180644) + p5;
        u0 += q1 + p3; u1 += q2 + p4; u2 += q2 + p3; u3 += q1 + p4;
        out[0] = clamp8((y0 + u3) >> 17); out[7] = clamp8((y0 - u3) >> 17);
        out[1] = clamp8((y1 + u2) >> 17); out[6] = clamp8((y1 - u2) >> 17);
        out[2] = clamp8((y2 + u1) >> 17); out[5] = clamp8((y2 - u1) >> 17);
        out[3] = clamp8((y3 + u0) >> 17); out[4] = clamp8((y3 - u0) >> 17);
    }
}

static void decode_block(Bits* b, const Huff* dc_h, const Huff* ac_h, const uint16_t qt[64],
                         int32_t* dc_pred, int16_t out[64]) {
    memset(out, 0, 64 * sizeof(int16_t));
    uint8_t s = huff_decode(b, dc_h);
    *dc_pred += bits_receive(b, s & 15);
    out[0] = (int16_t)(*dc_pred * qt[0]);
    for (int k = 1; k < 64; ) {
        uint8_t sym = huff_decode(b, ac_h);
        if (sym == 0) break; /* EOB */
        k += sym >> 4;
        int sz = sym & 15;
        if (k >= 64) break;
        if (sz) out[zigzag[k]] = (int16_t)(bits_receive(b, sz) * qt[k]);
        k++;
    }
}

/* 0 on success */
static uint32_t decode(const uint8_t* src, uint8_t* tileY, uint8_t* tileU, uint8_t* tileV) {
    if (src[0] != 0xFF || src[1] != 0xD8) return 1;

    static Huff dc_h[4], ac_h[4];
    static uint16_t qtab[4][64];
    int width = 0, height = 0;
    struct { uint8_t h, v, q, dc, ac; } comp[3] = {{2, 2, 0, 0, 0}, {1, 1, 1, 1, 1}, {1, 1, 1, 1, 1}};
    const uint8_t* p = src + 2;
    const uint8_t* scan = NULL;

    for (int guard = 0; guard < 128; guard++) {
        while (*p == 0xFF) p++;
        uint8_t m = *p++;
        if (m == 0xD9) break;
        uint16_t len = (uint16_t)((p[0] << 8) | p[1]);
        const uint8_t* body = p + 2;
        const uint8_t* next = p + len;
        if (m == 0xDB) { /* DQT */
            const uint8_t* q = body;
            while (q < next) {
                uint8_t pq = *q >> 4, tq = *q++ & 3;
                for (int i = 0; i < 64; i++) {
                    qtab[tq][i] = pq ? (uint16_t)((q[0] << 8) | q[1]) : q[0];
                    q += pq ? 2 : 1;
                }
            }
        } else if (m == 0xC0) { /* SOF0 */
            height = (body[1] << 8) | body[2];
            width  = (body[3] << 8) | body[4];
            int nc = body[5];
            for (int i = 0; i < nc && i < 3; i++) {
                comp[i].h = body[6 + 3 * i + 1] >> 4;
                comp[i].v = body[6 + 3 * i + 1] & 15;
                comp[i].q = body[6 + 3 * i + 2] & 3;
            }
        } else if (m == 0xC4) { /* DHT */
            const uint8_t* d = body;
            while (d < next) {
                uint8_t tc = *d >> 4, th = *d++ & 3;
                int total = 0;
                for (int i = 0; i < 16; i++) total += d[i];
                huff_build(tc ? &ac_h[th] : &dc_h[th], d, d + 16);
                d += 16 + total;
            }
        } else if (m == 0xDA) { /* SOS */
            int ns = body[0];
            for (int i = 0; i < ns && i < 3; i++) {
                comp[i].dc = body[1 + 2 * i + 1] >> 4;
                comp[i].ac = body[1 + 2 * i + 1] & 15;
            }
            scan = next;
            break;
        }
        p = next;
    }
    if (!scan || !width || !height) return 1;

    Bits b = {scan, 0, 0};
    int32_t dc_pred[3] = {0, 0, 0};
    int16_t coef[64];
    int mcu_w = comp[0].h * 8, mcu_h = comp[0].v * 8;
    int mcus_x = (width + mcu_w - 1) / mcu_w, mcus_y = (height + mcu_h - 1) / mcu_h;
    int y_tiles_x = width >> 3;
    int uv_tiles_x = (width / comp[0].h) >> 3;
    uint8_t* planes[3] = {tileY, tileU, tileV};
    int plane_tx[3] = {y_tiles_x, uv_tiles_x, uv_tiles_x};

    for (int my = 0; my < mcus_y; my++) {
        for (int mx = 0; mx < mcus_x; mx++) {
            for (int ci = 0; ci < 3; ci++) {
                int tx_stride = plane_tx[ci];
                uint8_t* plane = planes[ci];
                for (int by = 0; by < comp[ci].v; by++) {
                    int ty0 = (my * comp[ci].v + by) * 2; /* each 8x8 block spans 2 rows of 8x4 I8 tiles */
                    for (int bx = 0; bx < comp[ci].h; bx++) {
                        int tx = mx * comp[ci].h + bx;
                        decode_block(&b, &dc_h[comp[ci].dc], &ac_h[comp[ci].ac], qtab[comp[ci].q], &dc_pred[ci], coef);
                        uint8_t* dst0 = plane + ((size_t)(ty0 * tx_stride + tx) << 5);
                        uint8_t* dst1 = plane + ((size_t)((ty0 + 1) * tx_stride + tx) << 5);
                        idct_8x8_to_i8_tiles(coef, dst0, dst1);
                    }
                }
            }
        }
    }
    return 0;
}

/* s32 THPVideoDecode(void* file, void* tileY, void* tileU, void* tileV, void* work) -> 0 on success.
   Melee has an older library, in two calls: THPVideoDecode(size, u32* status, work, file, desc) -> work reads the
   headers, THPDec_80331340 (640 wide) or THPDec_803313D0(work, tileY, tileU, tileV) the picture; work keeps the file
   at +0x0C. */
PPC_NATIVE(THPVideoDecode) {
    if (ppc_func_addr("THPDec_80331340")) {
        st8(c->r[4], 0);
        st32(c->r[5] + 0x0C, c->r[6]);
        c->r[3] = c->r[5];
        return;
    }
    c->r[3] = decode(ppc_host(c->r[3]), ppc_host(c->r[4]), ppc_host(c->r[5]), ppc_host(c->r[6]));
}
PPC_NATIVE(THPDec_80331340) {
    decode(ppc_host(ld32(c->r[3] + 0x0C)), ppc_host(c->r[4]), ppc_host(c->r[5]), ppc_host(c->r[6]));
}
PPC_NATIVE(THPDec_803313D0) {
    decode(ppc_host(ld32(c->r[3] + 0x0C)), ppc_host(c->r[4]), ppc_host(c->r[5]), ppc_host(c->r[6]));
}
