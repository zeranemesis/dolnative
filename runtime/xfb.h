#pragma once
#include <stdint.h>

#if defined(__AVX2__)
#include <immintrin.h>

static inline __m256 xfb_channel(__m128i pixels, __m128i shuffle, int bias) {
    __m256i channel = _mm256_cvtepu8_epi32(_mm_shuffle_epi8(pixels, shuffle));
    return _mm256_cvtepi32_ps(_mm256_sub_epi32(channel, _mm256_set1_epi32(bias)));
}

static inline __m256i xfb_byte(__m256 channel) {
    return _mm256_min_epi32(_mm256_max_epi32(_mm256_cvttps_epi32(channel), _mm256_setzero_si256()),
                            _mm256_set1_epi32(255));
}

#if defined(__AVX512F__) && defined(__AVX512BW__)
static inline __m512i xfb_byte16(__m512 channel) {
    return _mm512_min_epi32(_mm512_max_epi32(_mm512_cvttps_epi32(channel), _mm512_setzero_si512()),
                            _mm512_set1_epi32(255));
}
#endif
#endif

// YUYV 4:2:2, complete pairs. Keep the original operation order and truncate after mixing.
static inline void xfb_convert(uint8_t* rgba, const uint8_t* p, uint32_t pixels) {
    uint32_t i = 0;
#if defined(__AVX2__)
#if defined(__AVX512F__) && defined(__AVX512BW__)
    // Each 16-bit word has Y in its low byte and alternating U/V in its high byte.
    for (; pixels - i >= 16; i += 16) {
        __m512i words = _mm512_cvtepu16_epi32(_mm256_loadu_si256((const __m256i*)(p + 2 * i)));
        __m512i luma = _mm512_and_si512(words, _mm512_set1_epi32(255));
        __m512 y = _mm512_cvtepi32_ps(_mm512_sub_epi32(luma, _mm512_set1_epi32(16)));
        __m512 uv = _mm512_cvtepi32_ps(_mm512_sub_epi32(_mm512_srli_epi32(words, 8), _mm512_set1_epi32(128)));
        __m512 u = _mm512_moveldup_ps(uv), v = _mm512_movehdup_ps(uv);
        y = _mm512_mul_ps(y, _mm512_set1_ps(1.164f));
        __m512i r = xfb_byte16(_mm512_add_ps(y, _mm512_mul_ps(v, _mm512_set1_ps(1.596f))));
        __m512 g0 = _mm512_sub_ps(y, _mm512_mul_ps(u, _mm512_set1_ps(0.392f)));
        __m512i g = xfb_byte16(_mm512_sub_ps(g0, _mm512_mul_ps(v, _mm512_set1_ps(0.813f))));
        __m512i b = xfb_byte16(_mm512_add_ps(y, _mm512_mul_ps(u, _mm512_set1_ps(2.017f))));
        __m512i rg = _mm512_or_si512(r, _mm512_slli_epi32(g, 8));
        __m512i ba = _mm512_or_si512(_mm512_slli_epi32(b, 16), _mm512_set1_epi32(-16777216));
        _mm512_storeu_si512(rgba + 4 * i, _mm512_or_si512(rg, ba));
    }
#endif
    for (; pixels - i >= 8; i += 8) {
        __m128i src = _mm_loadu_si128((const __m128i*)(p + 2 * i));
        __m256 y = xfb_channel(src, _mm_setr_epi8(0,2,4,6,8,10,12,14, 0,0,0,0,0,0,0,0), 16);
        __m256 u = xfb_channel(src, _mm_setr_epi8(1,1,5,5,9,9,13,13, 0,0,0,0,0,0,0,0), 128);
        __m256 v = xfb_channel(src, _mm_setr_epi8(3,3,7,7,11,11,15,15, 0,0,0,0,0,0,0,0), 128);
        y = _mm256_mul_ps(y, _mm256_set1_ps(1.164f));
        __m256i r = xfb_byte(_mm256_add_ps(y, _mm256_mul_ps(v, _mm256_set1_ps(1.596f))));
        __m256 g0 = _mm256_sub_ps(y, _mm256_mul_ps(u, _mm256_set1_ps(0.392f)));
        __m256i g = xfb_byte(_mm256_sub_ps(g0, _mm256_mul_ps(v, _mm256_set1_ps(0.813f))));
        __m256i b = xfb_byte(_mm256_add_ps(y, _mm256_mul_ps(u, _mm256_set1_ps(2.017f))));
        __m256i rg = _mm256_or_si256(r, _mm256_slli_epi32(g, 8));
        __m256i ba = _mm256_or_si256(_mm256_slli_epi32(b, 16), _mm256_set1_epi32(-16777216));
        _mm256_storeu_si256((__m256i*)(rgba + 4 * i), _mm256_or_si256(rg, ba));
    }
#endif
    for (; i < pixels; i++) {
        const uint8_t* q = p + (i & ~1u) * 2;
        float y = 1.164f * (q[(i & 1) * 2] - 16), u = q[1] - 128.f, v = q[3] - 128.f;
        float out[3] = {y + 1.596f * v, y - 0.392f * u - 0.813f * v, y + 2.017f * u};
        for (int k = 0; k < 3; k++) rgba[i * 4 + k] = (uint8_t)(out[k] < 0 ? 0 : out[k] > 255 ? 255 : out[k]);
        rgba[i * 4 + 3] = 255;
    }
}
