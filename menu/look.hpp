// What the menu's pages are drawn with: a 960x540 canvas scaled to the window, rounded panels, the pictures of the
// games, the tabs above and the keys below. Included by menu.cpp.
static SDL_Renderer* g_renderer;
static Texts g_texts;
static float g_k = 1, g_ox, g_oy; // pixels per canvas unit; the canvas' corner in pixels
static const float kW = 960, kH = 540;

// silver and azure as the logo; the keys as the GameCube controller's buttons
static const uint32_t kInk = 0x0C0E1A, kPanel = 0x1A1D31, kSunk = 0x111424, kSilver = 0xF1F4FA, kDark = 0x23244A, kAzure = 0x27A9F0,
                      kText = 0xFFFFFF, kSoft = 0xD5D9EA, kMuted = 0x9FA5C2, kReady = 0x4FD1A5, kTodo = 0xF5B041, kError = 0xFF7A7A;

static void color(uint32_t rgb, uint8_t alpha = 255) {
  SDL_SetRenderDrawColor(g_renderer, uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), alpha);
}
static SDL_FRect px(float x, float y, float w, float h) { return {g_ox + x * g_k, g_oy + y * g_k, w * g_k, h * g_k}; }
static SDL_FRect across(float y, float h) { return {0, g_oy + y * g_k, kW * g_k + 2 * g_ox, h * g_k}; } // the whole window's width
// one color, from an opacity to another, downwards or to the right
static void fade(const SDL_FRect& r, uint32_t rgb, float from, float to, bool right = false) {
  const auto c = [&](float a) { return SDL_FColor{(rgb >> 16 & 255) / 255.f, (rgb >> 8 & 255) / 255.f, (rgb & 255) / 255.f, a}; };
  const SDL_Vertex v[4] = {{{r.x, r.y}, c(from), {}}, {{r.x + r.w, r.y}, c(right ? to : from), {}},
                           {{r.x, r.y + r.h}, c(right ? from : to), {}}, {{r.x + r.w, r.y + r.h}, c(to), {}}};
  const int index[6] = {0, 1, 2, 2, 1, 3};
  SDL_RenderGeometry(g_renderer, nullptr, v, 4, index, 6);
}
static void clip(float x, float y, float w, float h) {
  const SDL_FRect r = px(x, y, w, h);
  const SDL_Rect whole{int(r.x), int(r.y), int(r.w), int(r.h)};
  SDL_SetRenderClipRect(g_renderer, &whole);
}
static void no_clip() { SDL_SetRenderClipRect(g_renderer, nullptr); }

// how much of a pixel is inside a rounded rectangle of w x h: its edges are smooth
static float coverage(float x, float y, float w, float h, float radius) {
  const float dx = std::max({radius - x, x - (w - radius), 0.f}), dy = std::max({radius - y, y - (h - radius), 0.f});
  return std::clamp(radius - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.f, 1.f);
}
static void panel(float x, float y, float w, float h, uint32_t rgb, uint8_t alpha = 255, float radius = 8) {
  static SDL_Texture* round = [] {
    std::vector<uint32_t> p(34 * 34);
    for (int i = 0; i < 34 * 34; ++i) p[size_t(i)] = uint32_t(coverage(i % 34 + .5f, i / 34 + .5f, 34, 34, 16) * 255) << 24 | 0xFFFFFF;
    SDL_Texture* t = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 34, 34);
    SDL_UpdateTexture(t, nullptr, p.data(), 34 * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
  }();
  radius = std::min({radius, w / 2, h / 2});
  const SDL_FRect r = px(x, y, w, h);
  SDL_SetTextureColorMod(round, uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb));
  SDL_SetTextureAlphaMod(round, alpha);
  SDL_RenderTexture9Grid(g_renderer, round, nullptr, 16, 16, 16, 16, radius * g_k / 16, &r);
}
static void row(float x, float y, float w, float h, bool on) { panel(x, y, w, h, on ? kSilver : kPanel, on ? 255 : 220, 6); }
static void scrollbar(float x, float y, float h, float at, float seen, float all) { // at, seen and all in the same unit
  if (all > seen) panel(x, y + h * at / all, 3, std::max(12.f, h * seen / all), kMuted, 170, 1.5f);
}

enum { LEFT = 0, CENTER = 1, RIGHT = 2 };
struct Style { float size = 14; uint32_t rgb = kText; bool bold = false, mono = false, wrap = false; int align = LEFT; };
static float width_of(const std::wstring& s, float size, bool bold = false) { return g_texts.get(s, int(size * g_k + 0.5f), bold, false, 0, false).w / g_k; }
// draws str with its left (or center, or right) edge at x; width: its room (0: unbounded). Its height.
static float text(float x, float y, const std::wstring& str, Style st, float width = 0) {
  if (str.empty()) return 0;
  const Label& l = g_texts.get(str, int(st.size * g_k + 0.5f), st.bold, st.mono, int(width * g_k), st.wrap);
  if (!l.texture) return l.h / g_k;
  const SDL_FRect at = px(x, y, 0, 0);
  const float left = st.align == CENTER ? at.x - l.w / 2.f : st.align == RIGHT ? at.x - l.w : at.x;
  const SDL_FRect r{std::round(left), std::round(at.y), float(l.w), float(l.h)};
  SDL_SetTextureColorMod(l.texture, uint8_t(st.rgb >> 16), uint8_t(st.rgb >> 8), uint8_t(st.rgb));
  SDL_RenderTexture(g_renderer, l.texture, nullptr, &r);
  return l.h / g_k;
}
static bool inside(float x0, float y0, float x, float y, float w, float h) { return x0 >= x && x0 < x + w && y0 >= y && y0 < y + h; }

// ---- the pictures of the games: the disc's banner, and what the game showed the last time it was played ----
static SDL_Texture* texture_of(SDL_Surface* s) { // which it takes
  if (!s) return nullptr;
  SDL_Texture* t = SDL_CreateTextureFromSurface(g_renderer, s);
  SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
  SDL_DestroySurface(s);
  return t;
}
static SDL_Surface* smaller(SDL_Surface* s, int w, int h) { // by halves first: thin lines stay
  while (s && s->w >= 2 * w && s->h >= 2 * h) {
    SDL_Surface* half = SDL_ScaleSurface(s, s->w / 2, s->h / 2, SDL_SCALEMODE_LINEAR);
    SDL_DestroySurface(s), s = half;
  }
  SDL_Surface* out = s ? SDL_ScaleSurface(s, w, h, SDL_SCALEMODE_LINEAR) : nullptr;
  SDL_DestroySurface(s);
  return out;
}
// 96x32 made 384x128 along smooth curves (Catmull-Rom): enlarged by the graphics card alone it was a blur of squares
static SDL_Texture* banner_texture(const std::vector<uint32_t>& p) {
  const int k = 4, W = 96, H = 32;
  float weights[k][4];
  for (int i = 0; i < k; ++i) {
    const float t = (i + .5f) / k + (i < k / 2 ? .5f : -.5f);
    weights[i][0] = ((2 - t) * t - 1) * t / 2, weights[i][1] = ((3 * t - 5) * t * t + 2) / 2;
    weights[i][2] = ((4 - 3 * t) * t + 1) * t / 2, weights[i][3] = (t - 1) * t * t / 2;
  }
  std::vector<uint32_t> out(size_t(W * H * k * k));
  for (int y = 0; y < H * k; ++y)
    for (int x = 0; x < W * k; ++x) {
      const int x0 = x / k - (x % k < k / 2) - 1, y0 = y / k - (y % k < k / 2) - 1;
      float sum[4] = {};
      for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
          const uint32_t c = p[size_t(std::clamp(y0 + j, 0, H - 1) * W + std::clamp(x0 + i, 0, W - 1))];
          for (int n = 0; n < 4; ++n) sum[n] += weights[x % k][i] * weights[y % k][j] * float(c >> 8 * n & 255);
        }
      uint32_t c = 0;
      for (int n = 0; n < 4; ++n) c |= uint32_t(std::clamp(sum[n], 0.f, 255.f)) << 8 * n;
      out[size_t(y * W * k + x)] = c;
    }
  SDL_Texture* t = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, W * k, H * k);
  SDL_UpdateTexture(t, nullptr, out.data(), W * k * 4);
  SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
  return t;
}
static void banner(const Game& g, float x, float y, float w) { // 3:1
  if (!g.texture) {
    panel(x, y, w, w / 3, 0x353A5E, 255, 4);
    return void(text(x + w / 2, y + w / 6 - w * 0.09f, g.id.empty() ? L"?" : widen(g.id), {w * 0.11f, kSoft, true, false, false, CENTER}));
  }
  const SDL_FRect r = px(x, y, w, w / 3);
  SDL_RenderTexture(g_renderer, g.texture, nullptr, &r);
}
static uint32_t tint(const Game& g) { // the banner's color, dark enough for white words
  uint64_t sum[3] = {}, n = 0;
  for (uint32_t c : g.banner) {
    const uint32_t hi = std::max({c >> 16 & 255, c >> 8 & 255, c & 255}), lo = std::min({c >> 16 & 255, c >> 8 & 255, c & 255});
    if (c >> 24 < 128) continue;
    const uint32_t w = 1 + hi - lo; // the vivid ones count, not the black around a logo
    for (int i = 0; i < 3; ++i) sum[i] += uint64_t(w) * (c >> 8 * i & 255);
    n += w;
  }
  if (!n) return 0x353A5E;
  const float k = 105.f * float(n) / float(std::max({sum[0], sum[1], sum[2], uint64_t(1)}));
  uint32_t out = 0;
  for (int i = 0; i < 3; ++i) out |= uint32_t(std::min(255.f, float(sum[i]) / float(n) * k)) << 8 * i;
  return out;
}

static fs::path cover_path(const Game& g) { // "GMSP01.png"; none for a disc not read yet
  return g.key.empty() ? fs::path() : cache_dir() / "covers" / (g.key.substr(0, g.key.size() - 1) + (g.disc ? "-" + std::to_string(g.disc + 1) : "") + ".png");
}
static SDL_Surface* read_cover(const Game& g) {
  const fs::path file = cover_path(g);
  std::error_code e;
  if (file.empty() || !fs::exists(file, e)) return nullptr;
  SDL_Surface* s = SDL_LoadPNG(narrow(file.wstring()).c_str());
  SDL_Surface* out = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888) : nullptr;
  SDL_DestroySurface(s);
  return out;
}
static const float kTileW = 143, kTileH = 84;
static SDL_Texture* tile_texture(const Game& g) { // the picture's middle, in the tile's shape, with its round corners
  SDL_Surface* s = read_cover(g);
  if (!s) return nullptr;
  const int W = int(kTileW * 2), H = int(kTileH * 2), w = std::min(s->w, s->h * W / H), h = std::min(s->h, s->w * H / W);
  const SDL_Rect part{(s->w - w) / 2, (s->h - h) / 2, w, h};
  SDL_Surface* cut = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ARGB8888);
  SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_NONE);
  if (cut) SDL_BlitSurface(s, &part, cut, nullptr);
  SDL_DestroySurface(s);
  if (!(s = smaller(cut, W, H))) return nullptr;
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      uint32_t& c = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(s->pixels) + y * s->pitch)[x];
      c = (c & 0xFFFFFF) | uint32_t(coverage(x + .5f, y + .5f, float(W), float(H), 12) * 255) << 24;
    }
  return texture_of(s);
}
// a picture the game wrote (binary PPM), kept as the game's when it shows something. True: the file was whole
static bool keep_cover(const fs::path& ppm, const Game& g) {
  std::ifstream f(ppm, std::ios::binary);
  std::string kind;
  int w = 0, h = 0, top = 0;
  if (!(f >> kind >> w >> h >> top) || kind != "P6" || top != 255 || w < 64 || h < 64 || w > 16384 || h > 16384) return false;
  f.get();
  SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGB24);
  if (!s) return true;
  double sum = 0, squares = 0;
  for (int y = 0; y < h; ++y) {
    auto* p = static_cast<uint8_t*>(s->pixels) + y * s->pitch;
    if (!f.read(reinterpret_cast<char*>(p), w * 3)) return SDL_DestroySurface(s), false; // still being written
    for (int x = 0; x < w; ++x) {
      const double l = p[3 * x] * .3 + p[3 * x + 1] * .59 + p[3 * x + 2] * .11;
      sum += l, squares += l * l;
    }
  }
  const double mean = sum / w / h, spread = squares / w / h - mean * mean;
  if (mean < 28 || spread < 200) return SDL_DestroySurface(s), true; // a black or plain screen: the one before stays
  if (h > 480) s = smaller(s, w * 480 / h, 480);
  std::error_code e;
  fs::create_directories(cover_path(g).parent_path(), e);
  if (s) SDL_SavePNG(s, narrow(cover_path(g).wstring()).c_str());
  SDL_DestroySurface(s);
  return true;
}

// the chosen game behind the page, down to y, the one before fading out
struct Backdrop {
  std::string key;
  SDL_Texture *now = nullptr, *before = nullptr;
  uint32_t rgb = kPanel, rgb_before = kPanel;
  uint64_t since = 0;
  void clear() { SDL_DestroyTexture(now), SDL_DestroyTexture(before), *this = {}; }
  void show(const Game& g) {
    const std::string wanted = narrow(g.file.wstring());
    if (key == wanted) return;
    SDL_DestroyTexture(before);
    before = now, rgb_before = rgb, since = SDL_GetTicks(), key = wanted;
    now = texture_of(read_cover(g)), rgb = tint(g);
  }
  static void layer(SDL_Texture* t, uint32_t rgb, float height, float alpha) {
    SDL_FRect r = across(0, height);
    r.h += r.y, r.y = 0;
    if (!t) return fade(r, rgb, 0, alpha, true);
    float w = 0, h = 0;
    SDL_GetTextureSize(t, &w, &h);
    const float cut = std::min(h, w * r.h / r.w), across_w = std::min(w, h * r.w / r.h);
    const SDL_FRect part{(w - across_w) / 2, (h - cut) * .4f, across_w, cut};
    SDL_SetTextureAlphaMod(t, uint8_t(alpha * 255));
    SDL_RenderTexture(g_renderer, t, &part, &r);
  }
  void draw(float height, float strength = 1) {
    const float t = std::min(1.f, float(SDL_GetTicks() - since) / 220);
    if (t < 1) layer(before, rgb_before, height, strength);
    layer(now, rgb, height, strength * t);
    SDL_FRect r = across(0, height + 1);
    r.h += r.y, r.y = 0;
    SDL_FRect left = r, low = r;
    left.w *= .72f, low.y += r.h * .45f, low.h *= .55f;
    fade(left, kInk, .95f, 0, true);
    fade(low, kInk, 0, 1);
  }
};

static SDL_Texture* g_logo = nullptr;
static void load_logo(SDL_Window* window) {
  HMODULE app = GetModuleHandleW(nullptr);
  HRSRC res = FindResourceW(app, MAKEINTRESOURCEW(101), RT_RCDATA);
  if (!res) return;
  const void* data = LockResource(LoadResource(app, res));
  if (!data) return;
  SDL_Surface* logo = SDL_LoadPNG_IO(SDL_IOFromConstMem(data, SizeofResource(app, res)), true);
  if (!logo) return;

  // The leftmost square below the top margin contains the standalone cube.
  const SDL_Rect cube{0, 62, 600, 600};
  if (SDL_Surface* icon = SDL_CreateSurface(128, 128, SDL_PIXELFORMAT_RGBA32)) {
    SDL_SetSurfaceBlendMode(logo, SDL_BLENDMODE_NONE);
    if (SDL_BlitSurfaceScaled(logo, &cube, icon, nullptr, SDL_SCALEMODE_LINEAR))
      SDL_SetWindowIcon(window, icon);
    SDL_DestroySurface(icon);
  }
  // Downsample once at startup in steps to preserve thin edges at menu scale.
  while (logo && logo->w > 540) logo = smaller(logo, logo->w / 2, logo->h / 2);
  SDL_Surface* s = logo ? SDL_ConvertSurface(logo, SDL_PIXELFORMAT_ARGB8888) : nullptr;
  SDL_DestroySurface(logo);
  if (!s) return;
  for (int i = 0; i < s->w * s->h; ++i) { // its indigo made silver: it is on a dark page here
    uint32_t& c = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(s->pixels) + i / s->w * s->pitch)[i % s->w];
    const int r = c >> 16 & 255, g = c >> 8 & 255;
    if (g > r + 40) continue; // the azure
    uint32_t out = c & 0xFF000000;
    for (int n = 0; n < 3; ++n) out |= uint32_t(255 - (255 - int(c >> 8 * n & 255)) * 35 / 100) << 8 * n;
    c = out;
  }
  g_logo = texture_of(s);
}

// ---- what is under the mouse: noted while the page is drawn ----
enum Action { NONE, UP, DOWN, LEFT_, RIGHT_, A, B, Y, X, DEL, QUIT, OPEN, SCROLL_UP, SCROLL_DOWN, TAB_BEFORE, TAB_AFTER, REFRESH,
              TAB_HOME, TAB_MODS, TAB_CARDS, TAB_SETTINGS, TAB_SPACE, kActions };
static const Action kTabs[] = {TAB_HOME, TAB_MODS, TAB_CARDS, TAB_SETTINGS, TAB_SPACE};
struct Spot { SDL_FRect at; Action action; };
static std::vector<Spot> g_spots;
static float g_mouse_x = -1, g_mouse_y = -1; // on the canvas
static bool g_pad = false; // the last thing touched was a controller: its buttons are shown, not the keyboard's keys
static bool spot(float x, float y, float w, float h, Action a) { // true: the mouse is on it
  g_spots.push_back({{x, y, w, h}, a});
  return inside(g_mouse_x, g_mouse_y, x, y, w, h);
}

// a button of the controller in its color, or the name of a key. Its width
static float key(float x, float y, Action a, bool draw = true) {
  if (g_pad) {
    const wchar_t* name = a == A ? L"A" : a == B || a == QUIT ? L"B" : a == X ? L"X" : a == Y || a == DEL ? L"Y" : a == OPEN || a == REFRESH ? L"Select" : a == SCROLL_DOWN ? L"RT" : L"←→";
    const bool wide = name[1];
    const float w = wide ? width_of(name, 11, true) + 14 : 20;
    if (draw) {
      panel(x, y, w, 20, a == A ? 0x1FA88A : a == B || a == QUIT ? 0xD23B4B : 0x5B6186, 255, 10);
      text(x + w / 2, y + 2.5f, name, {11, kText, true, false, false, CENTER});
    }
    return w;
  }
  const std::wstring name = a == A ? T(L"Entrée") : a == B || a == QUIT ? T(L"Échap") : a == DEL ? T(L"Suppr") : a == X ? L"M" : a == Y ? L"R" : a == OPEN ? L"O"
                            : a == REFRESH ? L"F5" : a == SCROLL_DOWN ? T(L"PgSuiv") : L"←→";
  const float w = std::max(20.f, width_of(name, 11, true) + 12);
  if (draw) {
    panel(x, y, w, 20, 0x3A4064, 255, 4);
    text(x + w / 2, y + 2.5f, name, {11, kText, true, false, false, CENTER});
  }
  return w;
}
struct Hint { Action action; std::wstring label; };
// the page's keys at the right, each one a button for the mouse; what goes on at the left
static void bottom_bar(const std::vector<Hint>& hints, const std::wstring& left = {}) {
  const SDL_FRect r = across(kH - 36, 36 + g_oy / g_k + 1);
  color(kSunk, 235);
  SDL_RenderFillRect(g_renderer, &r);
  float x = kW - 26;
  for (size_t i = hints.size(); i-- > 0;) {
    const float label = width_of(hints[i].label, 12.5f), k = key(0, 0, hints[i].action, false), w = k + 6 + label;
    x -= w;
    const bool on = spot(x - 5, kH - 33, w + 10, 30, hints[i].action);
    key(x, kH - 28, hints[i].action);
    text(x + k + 6, kH - 27, hints[i].label, {12.5f, on ? kText : kSoft});
    x -= 20;
  }
  text(26, kH - 27, left, {12.5f, kMuted}, std::max(60.f, x - 30));
}
// a button of the page: label after the key that does the same
static float button(float x, float y, Action a, const std::wstring& label, bool main) {
  const float k = key(0, 0, a, false), w = k + width_of(label, 15, true) + 32;
  const bool on = spot(x, y, w, 36, a);
  panel(x, y, w, 36, main ? on ? 0xFFFFFF : kSilver : on ? 0x4A5180 : 0x343A5C, main ? 255 : 230, 18);
  key(x + 10, y + 8, a);
  text(x + k + 18, y + 7, label, {15, main ? kDark : kText, true});
  return w;
}

// the logo, the tabs (chosen: the page's; NONE: none can be left), what the page is about, the hour
static void top_bar(Action chosen, const std::wstring& about = {}) {
  static const wchar_t* const kTabsShown[] = {L"Jeux", L"Mods", L"Cartes mémoire", L"Réglages", L"Espace disque"};
  SDL_FRect r = across(0, 64);
  r.h += r.y, r.y = 0;
  fade(r, kInk, .85f, 0);
  if (g_logo) {
    const SDL_FRect dst = px(26, 9, 102, 34);
    SDL_RenderTexture(g_renderer, g_logo, nullptr, &dst);
  } else {
    text(26, 12, L"dolnative", {20, kSilver, true});
  }
  float x = 156;
  if (chosen != NONE)
    for (size_t i = 0; i < std::size(kTabsShown); ++i) {
      const std::wstring name = T(kTabsShown[i]);
      const float w = width_of(name, 14, true);
      const bool on = kTabs[i] == chosen, under = spot(x - 10, 6, w + 20, 40, kTabs[i]);
      text(x, 15, name, {14, on ? kText : under ? kSoft : kMuted, true});
      if (on) panel(x, 40, w, 3, kAzure, 255, 1.5f);
      x += w + 26;
    }
  const time_t now = time(nullptr);
  tm t{};
  localtime_s(&t, &now);
  wchar_t clock[16];
  swprintf(clock, 16, L"%02d:%02d", t.tm_hour, t.tm_min);
  text(kW - 26, 13, clock, {16, kSoft, true, false, false, RIGHT});
  if (!about.empty()) text(kW - 84, 16, about, {13, kMuted, false, false, false, RIGHT}, kW - 84 - x);
}
