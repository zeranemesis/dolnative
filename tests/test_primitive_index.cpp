// The triangles of GX primitives (patches/aurora.patch, lib/gx/primitive_index.hpp), against a plain reading of what each
// one draws, for every vertex count up to 70 and at the end of the 16-bit range.
#include "../extern/aurora/lib/gx/primitive_index.hpp"
#include <cstdio>
#include <vector>
using namespace aurora::gx::fifo;

static std::vector<uint16_t> plain(GXPrimitive prim, uint32_t start, uint32_t n) {
    std::vector<uint16_t> out;
    auto add = [&](uint32_t v) { out.push_back((uint16_t)(start + v)); };
    for (uint32_t v = 0; v < n; v++) {
        if (prim == GX_QUADS) {
            if (v % 4 == 2) add(v - 2), add(v - 1), add(v);
            if (v % 4 == 3) add(v - 1), add(v), add(v - 3);
        } else if (prim == GX_TRIANGLES || v < 3) add(v);
        else if (prim == GX_TRIANGLEFAN) add(0), add(v - 1), add(v);
        else if (v % 2) add(v - 1), add(v - 2), add(v);
        else add(v - 2), add(v - 1), add(v);
    }
    return out;
}

int main() {
    unsigned cases = 0;
    for (GXPrimitive prim : {GX_QUADS, GX_TRIANGLES, GX_TRIANGLESTRIP, GX_TRIANGLEFAN})
        for (uint32_t start : {0u, 1u, 4096u, 65500u})
            for (uint32_t n = 0; n <= 70; n++, cases++) {
                const auto want = plain(prim, start, n);
                std::vector<uint16_t> got(want.size() + 8, 0xABCD);
                if (triangle_index_count(prim, n) == want.size()) write_triangle_indices(got.data(), prim, (uint16_t)start, n);
                bool same = triangle_index_count(prim, n) == want.size();
                for (size_t i = 0; i < got.size(); i++) same = same && got[i] == (i < want.size() ? want[i] : 0xABCD);
                if (same) continue;
                std::printf("primitive %02X, %u vertices from %u: wrong indices\n", (unsigned)prim, n, start);
                return 1;
            }
    std::vector<uint16_t> from(37), to(38, 7);
    for (size_t i = 0; i < from.size(); i++) from[i] = (uint16_t)(65000 + 31 * i);
    move_indices(to.data(), from.data(), from.size(), 900);
    for (size_t i = 0; i < from.size(); i++) if (to[i] != (uint16_t)(from[i] + 900)) return std::puts("moved indices wrong"), 1;
    if (to[37] != 7) return std::puts("one index too many"), 1;
    std::printf("Primitive index checks passed (%u cases)\n", cases);
    return 0;
}
