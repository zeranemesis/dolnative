// The card of a mod, as tools/mods.py card wrote it: "label<TAB>value" lines, an empty one, the description
// (plain text already), and beside it its picture, decoded by Windows. Included by menu.cpp.
#include <wincodec.h>

struct ModCard {
  std::string id;
  std::vector<std::pair<std::wstring, std::wstring>> rows;
  std::wstring words;
  SDL_Texture* image = nullptr;
  float scroll = 0, room = 0; // room: how far it can scroll, known once drawn
  bool asked = false;
  uint64_t due = 0; // when to ask mods.py: not for each row gone over

  void clear() {
    SDL_DestroyTexture(image);
    *this = {};
  }

  void load(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return;
    rows.clear(), words.clear();
    for (std::string line; std::getline(f, line) && !line.empty();)
      if (const size_t tab = line.find('\t'); tab != std::string::npos) rows.push_back({widen(line.substr(0, tab)), widen(line.substr(tab + 1))});
    words = widen(std::string((std::istreambuf_iterator<char>(f)), {}));
    SDL_DestroyTexture(image);
    image = picture(fs::path(file).replace_extension().replace_extension(L".img")); // id.fr.txt: id.img
  }

  static SDL_Texture* picture(const fs::path& file) {
    SDL_Texture* made = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* pixels = nullptr;
    UINT w = 0, h = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h && w <= 4096 && h <= 4096 &&
        SUCCEEDED(factory->CreateFormatConverter(&pixels)) &&
        SUCCEEDED(pixels->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
      std::vector<uint8_t> data(size_t(w) * h * 4);
      if (SUCCEEDED(pixels->CopyPixels(nullptr, w * 4, UINT(data.size()), data.data())) &&
          (made = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, int(w), int(h)))) {
        SDL_UpdateTexture(made, nullptr, data.data(), int(w) * 4);
        SDL_SetTextureScaleMode(made, SDL_SCALEMODE_LINEAR);
      }
    }
    for (IUnknown* u : {static_cast<IUnknown*>(pixels), static_cast<IUnknown*>(frame), static_cast<IUnknown*>(decoder), static_cast<IUnknown*>(factory)})
      if (u) u->Release();
    return made;
  }

  // game: whose banner stands for a missing picture
  void draw(const std::wstring& name, const std::wstring& state, uint32_t state_rgb, const Game& game) {
    const float x = 456, y = 64, w = 478, h = 397, top = y + 150; // the picture and the name above, the rest scrolls below
    panel(x, y, w, h, kPanel, 220);
    if (image) {
      float iw = 0, ih = 0;
      SDL_GetTextureSize(image, &iw, &ih);
      const float k = std::min(232 / iw, 130 / ih);
      const SDL_FRect r = px(x + 12 + (232 - iw * k) / 2, y + 12 + (130 - ih * k) / 2, iw * k, ih * k);
      SDL_RenderTexture(g_renderer, image, nullptr, &r);
    } else {
      banner(game, x + 12, y + 38, 232);
    }
    clip(x, y + 8, w - 8, 134);
    const float under = y + 12 + text(x + 256, y + 12, name, {17, 0xFFFFFF, true, false, true}, 216) + 6;
    text(x + 256, under, state, {13, state_rgb, true, false, true}, 216);
    clip(x, top, w, y + h - 8 - top);
    float at = top - scroll;
    for (const auto& [label, value] : rows) {
      text(x + 14, at, label, {12.5f, kMuted}, 116);
      at += std::max(17.f, text(x + 134, at, value, {12.5f, 0xFFFFFF, false, false, true}, w - 152)) + 1;
    }
    if (!rows.empty()) at += 8;
    at += text(x + 14, at, !words.empty() ? words : T(L"Lecture de la description…"), {13, kSoft, false, false, true}, w - 32);
    no_clip();
    const float seen = y + h - 8 - top, all = at + scroll - top;
    room = std::max(0.f, all - seen);
    scrollbar(x + w - 6, top, seen, scroll, seen, all);
  }
};
