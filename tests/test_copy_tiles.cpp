// A copy whose rows are further apart than its own width is a part of a larger one (patches/aurora.patch,
// lib/gfx/copy_tiles.hpp): the four copies Call of Duty 2 puts its blurred 256x224 picture together with.
#include "../extern/aurora/lib/gfx/copy_tiles.hpp"
#include <cstdio>
using aurora::gfx::copy_part;

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    const auto rgba8 = [](uint32_t offset, uint32_t stride, uint32_t w, uint32_t h) { return copy_part(offset, stride, 64, 4, 4, w, h, 256, 224); };
    auto p = rgba8(0, 0x1000, 128, 128);
    CHECK(p.found && p.x == 0 && p.y == 0);
    p = rgba8(0x800, 0x1000, 128, 128);
    CHECK(p.found && p.x == 128 && p.y == 0);
    p = rgba8(0x20000, 0x1000, 128, 96);
    CHECK(p.found && p.x == 0 && p.y == 128);
    p = rgba8(0x20800, 0x1000, 128, 96);
    CHECK(p.found && p.x == 128 && p.y == 128);

    CHECK(!rgba8(0, 0x800, 128, 128).found);        // its own rows: a texture of its own
    CHECK(!rgba8(0, 0x1000, 256, 224).found);       // as wide as the larger one: it replaces it
    CHECK(!rgba8(0x20800, 0x1000, 128, 128).found); // past its last row
    CHECK(!rgba8(0xC00, 0x1000, 128, 96).found);    // past its last column
    CHECK(!rgba8(0x810, 0x1000, 128, 96).found);    // in the middle of a tile
    CHECK(!rgba8(0, 0, 128, 96).found);             // no stride known

    p = copy_part(0x20 * 3 + 0x200 * 5, 0x200, 32, 8, 4, 64, 32, 128, 64); // 8-bit, 8x4 tiles
    CHECK(p.found && p.x == 24 && p.y == 20);
    std::puts("copy tiles: parts of a larger copy found, the others left alone");
}
