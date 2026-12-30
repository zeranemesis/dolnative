// When a mesh met again is the same one (patches/aurora.patch, lib/gx/layout_key.hpp): only what moves the indices in its
// vertices counts, not the formats other draws left in attributes it does not use.
#include "../extern/aurora/lib/gx/layout_key.hpp"
#include <cstdio>
using aurora::gx::fifo::vertex_layout_key;

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

struct Attr { GXCompCnt cnt; GXCompType type; };
struct Layout {
    GXAttrType desc[GX_VA_MAX_ATTR] = {};
    Attr attrs[GX_VA_MAX_ATTR] = {};
    unsigned long long key(int fmt = 0) const { return vertex_layout_key(desc, attrs, fmt); }
};

int main() {
    Layout a;
    a.desc[GX_VA_POS] = a.desc[GX_VA_NRM] = a.desc[GX_VA_TEX0] = GX_INDEX16;
    a.attrs[GX_VA_POS] = {GX_POS_XYZ, GX_S16};
    const auto key = a.key();
    CHECK(key != 0 && key != a.key(1));

    Layout b = a; // another draw's formats, in attributes this vertex has not
    b.attrs[GX_VA_CLR0] = {GX_CLR_RGBA, GX_RGBA8};
    b.attrs[GX_VA_TEX3] = {GX_TEX_ST, GX_F32};
    CHECK(b.key() == key);
    b.attrs[GX_VA_POS] = {GX_POS_XYZ, GX_F32}; // an index is as long whatever it leads to
    CHECK(b.key() == key);

    Layout n = a; // three indices for a normal instead of one
    n.attrs[GX_VA_NRM] = {GX_NRM_NBT3, GX_S16};
    CHECK(n.key() != key);
    Layout i = a;
    i.desc[GX_VA_NRM] = GX_INDEX8;
    CHECK(i.key() != key);
    Layout less = a;
    less.desc[GX_VA_TEX0] = GX_NONE;
    CHECK(less.key() != key);

    Layout d = a; // in the vertex itself: its format is its length
    d.desc[GX_VA_CLR0] = GX_DIRECT;
    d.attrs[GX_VA_CLR0] = {GX_CLR_RGBA, GX_RGBA8};
    Layout e = d;
    e.attrs[GX_VA_CLR0] = {GX_CLR_RGB, GX_RGB565};
    CHECK(d.key() != key && d.key() != e.key());
    std::puts("Vertex layout checks passed");
    return 0;
}
