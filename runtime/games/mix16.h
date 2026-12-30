/* The two inner loops of JAudio's mixer (jsystem_dsp.c), eight samples at a time with what every x86-64 has (SSE2); the
   same results as the plain loops to the bit (tests/test_mix16.c). */
#pragma once
#include <emmintrin.h>
#include <stdint.h>
#include <string.h>

static inline int16_t mix_clamp16(int32_t v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

/* d[i] = clamp16(d[i] + (x[i] * gain >> 16)), d already within 16 bits (the buses are saturated) */
static inline void mix_scaled(int32_t* d, const int16_t* x, int n, int32_t gain) {
    int i = 0;
    if (gain == (int16_t)gain) {
        const __m128i g = _mm_set1_epi16((int16_t)gain);
        for (; i + 8 <= n; i += 8) {
            __m128i lo = _mm_loadu_si128((const __m128i*)(d + i)), hi = _mm_loadu_si128((const __m128i*)(d + i + 4));
            __m128i s = _mm_adds_epi16(_mm_packs_epi32(lo, hi), _mm_mulhi_epi16(_mm_loadu_si128((const __m128i*)(x + i)), g));
            _mm_storeu_si128((__m128i*)(d + i), _mm_srai_epi32(_mm_unpacklo_epi16(s, s), 16));
            _mm_storeu_si128((__m128i*)(d + i + 4), _mm_srai_epi32(_mm_unpackhi_epi16(s, s), 16));
        }
    }
    for (; i < n; i++) d[i] = mix_clamp16(d[i] + (int32_t)((int64_t)x[i] * gain >> 16));
}

/* The last four samples, the oldest in the low 16 bits, through four coefficients (Q1.15) */
static inline int16_t mix_fir4(uint64_t last, const int16_t* taps) {
    __m128i p = _mm_madd_epi16(_mm_cvtsi64_si128((long long)last), _mm_loadl_epi64((const __m128i*)taps));
    return mix_clamp16(_mm_cvtsi128_si32(_mm_add_epi32(p, _mm_shuffle_epi32(p, 1))) >> 15);
}
static inline uint64_t mix_push(uint64_t last, int16_t sample) { return last >> 16 | (uint64_t)(uint16_t)sample << 48; }
