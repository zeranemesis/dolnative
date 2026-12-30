// Which copies are made again each image (patches/aurora.patch, lib/gfx/copy_history.hpp): only what is drawn for them may
// be left out of an image while a shader compiles.
#include "../extern/aurora/lib/gfx/copy_history.hpp"
#include <cstdio>
using aurora::gfx::CopyHistory;

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    CopyHistory once; // a picture made once, then once more much later
    CHECK(!once.repeats(100));
    CHECK(!once.repeats(1000));

    CopyHistory many; // several copies in one image (a shadow per character) are still one image
    for (int i = 0; i < 10; i++) CHECK(!many.repeats(0));

    CopyHistory each; // each image: a series from the third one
    CHECK(!each.repeats(7) && !each.repeats(8) && each.repeats(9) && each.repeats(9));
    for (uint32_t f = 10; f < 5000; f++) CHECK(each.repeats(f));
    CHECK(!each.repeats(5010)); // a new scene starts again
    CHECK(!each.repeats(5011) && each.repeats(5012));

    CopyHistory slow; // 30 images a second and two buffers in turn: one image in four
    CHECK(!slow.repeats(0) && !slow.repeats(4) && slow.repeats(8) && slow.repeats(12));

    CopyHistory wrap; // the image counter starts again at 0
    CHECK(!wrap.repeats(0xFFFFFFFE) && !wrap.repeats(0xFFFFFFFF) && wrap.repeats(0) && wrap.repeats(1));
    std::puts("Copy history checks passed");
    return 0;
}
