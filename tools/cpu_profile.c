// Preprocess with Clang -march=native. No instructions from the game run during detection.
#if defined(__AVX2__) && defined(__FMA__)
#if defined(__AVX512F__) && defined(__AVX512BW__) && defined(__AVX512DQ__) && defined(__AVX512VL__) && defined(__AVX512CD__)
avx512
#else
avx2
#endif
#else
sse2
#endif
