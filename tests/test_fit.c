/* The resolution that follows the graphics card (runtime/fit.h), second by second on PCs made up here. */
#include "fit.h"
#include <stdio.h>

static int failed;
static void check(int ok, const char* what) { if (!ok) failed = 1, printf("wrong: %s\n", what); }

/* a game of `rate` images a second whose card needs `ms` per image at scale 1, by the pixels; `cpu`: ms the processor needs */
static int play(Fit* f, int scale, double rate, double ms, double cpu, int seconds, int compiling, int* restored) {
    int before = 0;
    for (int s = 0; s < seconds; s++) {
        const double card = ms * scale * scale, slowest = card > cpu ? card : cpu;
        const double images = slowest * rate > 1000 ? 1000 / slowest : rate;
        const double waited = slowest * rate > 1000 ? 1 - images / rate * .5 : 0;
        const int was = scale;
        if (fit_step(f, &scale, &before, 960, waited, images, compiling) && scale > was) *restored = 1;
    }
    return scale;
}

int main(void) {
    int restored = 0;
    Fit f = {5};
    check(play(&f, 4, 60, .5, 5, 120, 0, &restored) == 4 && !restored, "a card that keeps up is left alone");
    f = (Fit){5};
    check(play(&f, 4, 60, 2.5, 5, 120, 0, &restored) == 2 && !restored, "a slow card: down to the step it holds, and no further");
    f = (Fit){5};
    check(play(&f, 3, 60, 40, 5, 120, 0, &restored) == 1 && !restored, "a very slow card: down to the console's");
    f = (Fit){5};
    check(play(&f, 3, 60, .5, 30, 120, 0, &restored) == 3 && restored, "a slow processor: the player's resolution comes back");
    check(play(&f, 3, 60, 40, 5, 120, 0, &restored) == 3, "and stays");
    f = (Fit){5}, restored = 0;
    check(play(&f, 4, 60, 2.2, 21, 120, 0, &restored) == 3 && restored, "the card, then the processor: the step that helped is kept");
    f = (Fit){5}, restored = 0;
    check(play(&f, 3, 60, 40, 5, 120, 1, &restored) == 3 && !restored, "shaders being compiled: not judged");
    f = (Fit){5};
    check(fit_second(&f, .9, 20, 0) == FIT_KEEP, "the first seconds: not judged");
    f = (Fit){0};
    for (int s = 0; s < 60; s++) check(fit_second(&f, s % 3 ? .3 : 0, 55, 0) == FIT_KEEP, "two late seconds in a row are not three");
    check(fit_lower(1, 0) == 0 && fit_lower(4, 0) == 3 && fit_lower(0, 2160) == 4 && fit_lower(0, 1080) == 2 && fit_lower(0, 480) == 0,
          "the step under each resolution");
    check(fit_small_pc(4, 16ull << 30, 0) && fit_small_pc(16, 16ull << 30, 1) && fit_small_pc(8, 4ull << 30, 0), "small PCs");
    check(!fit_small_pc(8, 0x1F0000000ull, 0) && !fit_small_pc(24, 64ull << 30, 0), "the others");
    DWORD_PTR ours, whole;
    GetProcessAffinityMask(GetCurrentProcess(), &ours, &whole);
    const DWORD_PTR one = ours & (0 - ours), two = one | ((ours ^ one) & (0 - (ours ^ one)));
    check(fit_processors() == __builtin_popcountll(ours), "every processor of this PC");
    if (two != one && SetProcessAffinityMask(GetCurrentProcess(), two)) check(fit_processors() == 2, "a program held to two processors");
    if (!failed) puts("Fitted resolution checks passed");
    return failed;
}
