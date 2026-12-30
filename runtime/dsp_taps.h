/* The voice resampler's 3 filters (8, 12 and 16 kHz) of 128 phases of 4 taps, as in the DSP's coefficient ROM, computed:
   low-pass filters (sinc of 512 points under a Hamming, Kaiser then Hamming window) scaled so that no phase sums above 1.
   They are the filters Dolphin's free replacement ROM is made of; the console's own cannot come with dolnative. */
#ifndef DOLN_DSP_TAPS_H
#define DOLN_DSP_TAPS_H
#include <math.h>
#include <stdint.h>

static double dsp_taps_bessel(double x) { /* I0 */
    double sum = 1, term = 1;
    for (int k = 1; k < 40; k++) {
        term *= x / (2 * k) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

static void dsp_taps_compute(int16_t taps[3][128][4]) {
    static const double cutoff[3] = {0.5, 0.75, 1.0};
    const double pi = 3.14159265358979323846, beta = pi * 9 / 4;
    for (int f = 0; f < 3; f++) {
        double h[512], top = 0;
        for (int i = 0; i < 512; i++) {
            double u = 2.0 * i / 511 - 1, x = 2 * u * cutoff[f] * pi;
            double window = f == 1 ? dsp_taps_bessel(beta * sqrt(1 - u * u)) / dsp_taps_bessel(beta) : 0.54 + 0.46 * cos(pi * u);
            h[i] = sin(x) / x * window; /* (512 points: none at 0) */
        }
        for (int p = 0; p < 128; p++) {
            double sum = h[127 - p] + h[255 - p] + h[383 - p] + h[511 - p];
            if (sum > top) top = sum;
        }
        for (int p = 0; p < 128; p++)
            for (int t = 0; t < 4; t++) taps[f][p][t] = (int16_t)lrint(h[128 * t + 127 - p] / top * 32767);
    }
}
#endif
