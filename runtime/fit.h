/* The resolution follows the graphics card (setting "Résolution adaptée au PC", DOLN_FIT): when the game waits for the
   card second after second, the picture is drawn one step smaller, for this session only. When a step changed nothing (the
   processor was the slow one), it is taken back and nothing more is tried. tests/test_fit.c */
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

/* the processors this program may use: SDL and Windows count those of the PC, also for a game held to two of them */
static inline int fit_processors(void) {
    DWORD_PTR ours = 0, whole = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &ours, &whole) && ours) return __builtin_popcountll(ours);
    return (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS); /* threads in several groups of 64: no mask */
}

/* a PC that may not keep up: its choice is "automatic" */
static inline int fit_small_pc(unsigned threads, unsigned long long memory, int integrated) {
    return integrated || threads <= 4 || memory < 7ull << 30; /* 8 GB show as a little less, 6 as much less */
}

enum { FIT_KEEP, FIT_LOWER, FIT_RESTORE };
typedef struct {
    int rest;             /* seconds left out: the start, a change */
    int seconds;          /* late ones in a row; those measured after a change */
    double waited, images; /* their sums */
    double before, rate;  /* what they were a second before the change, 0: no change to judge */
    int over;             /* it does not depend on the card: nothing more is tried */
} Fit;

/* each second: the share of it the game waited for the card, the images shown, whether shaders were being compiled */
static inline int fit_second(Fit* f, double waited, double images, int compiling) {
    if (f->over) return FIT_KEEP;
    if (f->rest) { f->rest--; f->seconds = 0, f->waited = f->images = 0; return FIT_KEEP; }
    if (compiling || (!f->rate && waited < .06)) { f->seconds = 0, f->waited = f->images = 0; return FIT_KEEP; }
    f->waited += waited, f->images += images;
    if (++f->seconds < 3) return FIT_KEEP;
    const double share = f->waited / 3, rate = f->images / 3, before = f->before, slow = f->rate;
    f->seconds = 0, f->waited = f->images = 0;
    if (slow && share > before * .7 && rate < slow * 1.1) { f->over = 1; return FIT_RESTORE; }
    if (share < .06) { f->rate = 0; return FIT_KEEP; } /* it keeps up now */
    f->before = share, f->rate = rate > .01 ? rate : .01, f->rest = 2;
    return FIT_LOWER;
}

/* the step under a resolution (a multiple of the console's; 0: the window's, whose height it depends on), 0: none */
static inline int fit_lower(int scale, unsigned window_height) {
    if (!scale) scale = window_height <= 480 ? 1 : window_height > 480 * 4 ? 5 : (int)((window_height + 479) / 480);
    return scale - 1;
}

/* the same second, for a picture drawn at *scale: 1 when that changes. *before: the scale it had one step earlier */
static inline int fit_step(Fit* f, int* scale, int* before, unsigned window_height, double waited, double images, int compiling) {
    const int what = fit_second(f, waited, images, compiling), lower = fit_lower(*scale, window_height);
    if (what == FIT_KEEP || (what == FIT_LOWER && !lower)) {
        f->over |= what == FIT_LOWER; /* the console's own already */
        return 0;
    }
    if (what == FIT_LOWER) *before = *scale;
    *scale = what == FIT_LOWER ? lower : *before;
    return 1;
}
