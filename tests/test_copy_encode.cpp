// A copy read back from the GPU, in the console's layout (patches/aurora.patch, lib/gfx/copy_encode.hpp): the fast version
// against the plain one it replaced, byte for byte, for every format, odd sizes and internal resolutions.
#include "../extern/aurora/lib/gfx/copy_encode.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
using namespace aurora::gfx::copy_encode;

static std::vector<uint8_t> plain_encode(GXTexFmt fmt, const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h) {
    const auto px = [&](uint32_t x, uint32_t y) { return &rgba[(std::min(y, h - 1) * w + std::min(x, w - 1)) * 4]; };
    if (fmt == GX_TF_Z24X8) fmt = GX_TF_RGBA8;
    std::vector<uint8_t> out;
    const bool wide = fmt == GX_TF_RGB5A3 || fmt == GX_TF_RGB565 || fmt == GX_TF_IA8 || fmt == GX_TF_RGBA8;
    const uint32_t bw = wide ? 4 : 8, bh = fmt == GX_TF_I4 ? 8 : 4;
    for (uint32_t ty = 0; ty < h; ty += bh)
        for (uint32_t tx = 0; tx < w; tx += bw) {
            if (fmt == GX_TF_RGBA8) {
                for (int half = 0; half < 2; half++)
                    for (uint32_t y = 0; y < 4; y++)
                        for (uint32_t x = 0; x < 4; x++) {
                            const uint8_t* p = px(tx + x, ty + y);
                            out.push_back(half ? p[1] : p[3]);
                            out.push_back(half ? p[2] : p[0]);
                        }
                continue;
            }
            for (uint32_t y = 0; y < bh; y++)
                for (uint32_t x = 0; x < bw; x++) {
                    const uint8_t* p = px(tx + x, ty + y);
                    const uint8_t r = p[0], g = p[1], b = p[2], a = p[3];
                    uint16_t v;
                    switch (fmt) {
                    case GX_TF_RGB5A3:
                        v = a >= 0xE0 ? 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3 : (a >> 5) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4;
                        out.push_back(v >> 8), out.push_back(v & 0xFF);
                        break;
                    case GX_TF_RGB565:
                        v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
                        out.push_back(v >> 8), out.push_back(v & 0xFF);
                        break;
                    case GX_TF_IA8: out.push_back(g), out.push_back(r); break;
                    case GX_TF_IA4: out.push_back((g & 0xF0) | r >> 4); break;
                    case GX_TF_I4:
                        if (x & 1) out.back() |= r >> 4;
                        else out.push_back(r & 0xF0);
                        break;
                    default: out.push_back(r); break;
                    }
                }
        }
    return out;
}
static std::vector<uint8_t> plain(GXTexFmt fmt, const Source& s, uint32_t w, uint32_t h) {
    std::vector<uint8_t> rgba(w * h * 4);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            const uint32_t sx = std::min(s.width - 1, (2 * x + 1) * s.width / (2 * w));
            const uint32_t sy = std::min(s.height - 1, (2 * y + 1) * s.height / (2 * h));
            const uint8_t* t = s.texels + sy * s.bytesPerRow + sx * 4;
            uint8_t* d = &rgba[(y * w + x) * 4];
            d[0] = s.bgra ? t[2] : t[0], d[1] = t[1], d[2] = s.bgra ? t[0] : t[2], d[3] = s.opaque ? 0xFF : t[3];
        }
    return plain_encode(fmt, rgba, w, h);
}

int main() {
    const GXTexFmt formats[] = {GX_TF_RGB5A3, GX_TF_RGB565, GX_TF_RGBA8, GX_TF_I8, GX_TF_I4, GX_TF_IA8, GX_TF_IA4, GX_CTF_A8, GX_CTF_R8, GX_CTF_G8, GX_CTF_B8, GX_TF_Z24X8};
    const uint32_t sizes[][2] = {{1, 1}, {4, 4}, {8, 8}, {7, 5}, {33, 17}, {64, 64}, {320, 240}, {255, 3}};
    const uint32_t scales[][2] = {{1, 1}, {2, 1}, {3, 1}, {5, 2}, {1, 2}};
    unsigned seed = 1, cases = 0;
    for (auto& sz : sizes)
        for (auto& sc : scales) {
            const uint32_t w = sz[0], h = sz[1], sw = std::max(1u, w * sc[0] / sc[1]), sh = std::max(1u, h * sc[0] / sc[1]), pitch = (sw * 4 + 255) & ~255u;
            std::vector<uint8_t> px(pitch * sh);
            for (auto& b : px) seed = seed * 1664525 + 1013904223, b = seed >> 24;
            for (GXTexFmt f : formats)
                for (int o = 0; o < 4; o++, cases++) {
                    const Source s{px.data(), sw, sh, pitch, (o & 1) != 0, (o & 2) != 0};
                    if (encode(f, s, w, h) == plain(f, s, w, h)) continue;
                    std::printf("format %d, %ux%u from %ux%u, options %d: not the same bytes\n", (int)f, w, h, sw, sh, o);
                    return 1;
                }
        }
    std::vector<uint8_t> px(1024 * 1024 * 4, 77);
    for (GXTexFmt f : {GX_TF_I8, GX_TF_RGB5A3, GX_TF_RGBA8}) {
        const Source s{px.data(), 1024, 1024, 4096, true, false};
        double ms[2];
        for (int k = 0; k < 2; k++) {
            const auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 10; i++) if ((k ? encode(f, s, 512, 512) : plain(f, s, 512, 512)).empty()) return 1;
            ms[k] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / 10;
        }
        std::printf("format %d, 512x512: %.2f ms -> %.2f ms\n", (int)f, ms[0], ms[1]);
    }
    std::printf("Copy layout checks passed (%u cases)\n", cases);
    return 0;
}
