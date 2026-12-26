// The in-game menu (F1): the game paused, the display settings changed at once, the image rate shown,
// back to the game menu. Drawn with Aurora's ImGui over the game's last image.
// The settings are kept in %LOCALAPPDATA%\dolnative\menu.json, as the game menu (menu/) keeps them.
#define _CRT_SECURE_NO_WARNINGS
#include <imgui.h>
#include <SDL3/SDL.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/imgui.h>
#include <aurora/texture.hpp>
#include <dolphin/pad.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>
#include "texts.hpp"
using texts::T;

extern "C" {
void ra_draw_popups(void); // achievements.cpp
void ra_draw_menu(void (*save_setting)(const char*, const char*));
void VISetFrameBufferScale(float scale);
void vi_set_aspect(int mode); // natives_vi.c: 4:3, or widescreen with the HUD at the edges
int redraw_absent(void); // redraw.c: images asked for that this game cannot give
void vi_set_target_fps(double fps); // natives_vi.c: live FPS selector (0=native, 60/120/144/240)
void aurora_enable_vsync(bool enabled);
void aurora_set_side_fill(int on);
extern int console_mode; // host.c: the original console, nothing to choose for its picture
}

static bool g_open, g_was_open, g_fps, g_vsync;
static SDL_Window* g_window;
static std::string g_name = "dolnative"; // the game's, given by the game menu
static ImFont *g_regular, *g_bold, *g_title; // the menu's, larger than the messages'

static const char* kScaleNames[] = {"1", "2", "3", "4", "window"};
static const char* kScaleShown[] = {"Console 640×480", "2× (1280×960)", "3× (1920×1440)", "4× (2560×1920)", "Taille de la fenêtre"};
static const char* kAspectNames[] = {"fit", "wide-hud"};
static const char* kAspectShown[] = {"4:3 (console)", "16:9 adaptatif"};
static const char* kSidesNames[] = {"fill", "black"};
static const char* kSidesShown[] = {"Prolongés depuis l'image", "Bandes noires"};
static const char* kTargetFpsNames[] = {"0", "60", "120", "144", "240"};
static const char* kTargetFpsShown[] = {"Natif (console)", "60 i/s", "120 i/s", "144 i/s", "240 i/s"};
static const char* kMsaaNames[] = {"1", "4"};
static const char* kMsaaShown[] = {"Désactivé", "4×"};
static const char* kAnisoNames[] = {"1", "2", "4", "8", "16"};
static const char* kAnisoShown[] = {"Désactivé", "2×", "4×", "8×", "16×"};
static const char* kPresetShown[] = {"Personnalisée", "Éco (2×)", "Équilibré (3×)", "Ultra (4×)"};
static const char* kBackendNames[] = {"d3d12", "d3d11", "vulkan"};
static const char* kBackendShown[] = {"Automatique", "Direct3D 11", "Vulkan"};
static const char* kSwitchNames[] = {"0", "1"};

template <size_t N> static int index_of(const char* const (&names)[N], const char* value) {
  for (size_t i = 0; value && i < N; ++i)
    if (!std::strcmp(names[i], value)) return int(i);
  return 0;
}

// menu.json: a flat object of "key": "value" entries; a key is replaced in place or added at the end
static void save_setting(const char* key, const char* value) {
  const char* base = std::getenv("LOCALAPPDATA");
  if (!base) return;
  const std::string path = std::string(base) + "\\dolnative\\menu.json";
  std::ifstream in(path, std::ios::binary);
  if (!in) return; // no game menu: the change lasts until the game closes
  std::string text((std::istreambuf_iterator<char>(in)), {});
  in.close();
  const std::string entry = std::string("\"") + key + "\": \"" + value + "\"";
  const size_t at = text.find(std::string("\"") + key + "\"");
  if (at != std::string::npos) {
    const size_t open = text.find('"', text.find(':', at)), end = open == std::string::npos ? open : text.find('"', open + 1);
    if (end == std::string::npos) return;
    text.replace(at, end + 1 - at, entry);
  } else {
    const size_t close = text.rfind('}');
    if (close == std::string::npos || close == 0) return;
    const size_t last = text.find_last_not_of(" \r\n\t", close - 1);
    text.insert(close, "  " + entry + "\n");
    if (last != std::string::npos && text[last] != '{') text.insert(last + 1, ",");
  }
  std::ofstream(path, std::ios::binary) << text;
}

// ---- the settings: those of the game menu, kept for every game ----
enum { PRESET, SCALE, ASPECT, SIDES, FULLSCREEN, MSAA, ANISOTROPY, CONSOLE, TARGET_FPS, VSYNC, PAL60, FPS, BACKEND, kSettings };
static int g_set[kSettings]; // indexes into their values
struct Setting {
  const char *key, *label;
  const char* const* names;
  const char* const* shown; // null: a switch
  int count;
  bool later; // at the game's next start
  const char* about;
};
template <size_t N> constexpr Setting listed(const char* key, const char* label, const char* const (&names)[N], const char* const (&shown)[N],
                                             bool later, const char* about) {
  return {key, label, names, shown, int(N), later, about};
}
static Setting toggled(const char* key, const char* label, bool later, const char* about) { return {key, label, kSwitchNames, nullptr, 2, later, about}; }
static const Setting kList[kSettings] = {
  {"preset", "Configuration", nullptr, kPresetShown, 4, false,
   "Règle d'un coup la résolution, l'anticrénelage et le filtrage, pour tous les jeux. Éco convient aux petits PC."},
  listed("scale", "Résolution du rendu", kScaleNames, kScaleShown, false, "Plus elle est haute, plus la 3D est nette, et plus la carte graphique travaille."),
  listed("aspect", "Format de l'image", kAspectNames, kAspectShown, false, "Le 16:9 adaptatif montre plus de décor sur les côtés, sans déformer l'image."),
  listed("side_fill", "Côtés des scènes en 4:3", kSidesNames, kSidesShown, false, "En 16:9, ce qui entoure une scène qui ne peut pas être élargie."),
  toggled("fullscreen", "Plein écran", false, "Pour ce jeu et les suivants."),
  listed("msaa", "Anticrénelage (MSAA)", kMsaaNames, kMsaaShown, true, "Adoucit les bords en escalier des objets 3D. La carte graphique travaille nettement plus."),
  listed("anisotropy", "Filtrage anisotrope", kAnisoNames, kAnisoShown, true, "Des textures plus nettes quand on les voit de biais (sols, routes, murs)."),
  toggled("console", "Console d'origine", true, "Console d'origine : image, cadence, chargements et manettes comme sur GameCube."),
  listed("target_fps", "Fréquence d'images", kTargetFpsNames, kTargetFpsShown, false, "Ajoute des images entre celles du jeu, à la même vitesse de jeu."),
  toggled("vsync", "Synchronisation verticale", false, "Attend le balayage de l'écran avant d'afficher une image : plus de déchirure horizontale."),
  toggled("pal60", "Jeux PAL en 60 Hz", true, "Les jeux européens qui ont un mode 60 Hz le prennent. Sans effet sur les autres jeux."),
  toggled("fps", "Images par seconde", false, "Un compteur d'images par seconde dans le coin de l'image."),
  listed("backend", "Interface graphique", kBackendNames, kBackendShown, true, "À changer seulement si un jeu est lent ou s'affiche mal : essayez alors Direct3D 11, puis Vulkan."),
};
static constexpr int kPresets[][3] = {{1, 0, 2}, {2, 1, 3}, {3, 0, 4}}; // as in the game menu: SCALE, MSAA, ANISOTROPY
static int preset_of() {
  for (int p = 0; p < int(std::size(kPresets)); ++p)
    if (g_set[SCALE] == kPresets[p][0] && g_set[MSAA] == kPresets[p][1] && g_set[ANISOTROPY] == kPresets[p][2]) return p + 1;
  return 0;
}
// what the original console decides by itself
static bool ruled(int o) {
  return console_mode && (o == PRESET || o == SCALE || o == ASPECT || o == SIDES || o == MSAA || o == ANISOTROPY || o == TARGET_FPS);
}
static void apply(int o) {
  const int v = g_set[o];
  if (o == SCALE) VISetFrameBufferScale(v == 4 ? 0.f : float(v + 1)); // 0: the window's pixels
  if (o == ASPECT) vi_set_aspect(v);
  if (o == SIDES) aurora_set_side_fill(!v);
  if (o == FULLSCREEN && g_window) SDL_SetWindowFullscreen(g_window, v);
  if (o == TARGET_FPS) vi_set_target_fps(std::atof(kTargetFpsNames[v]));
  if (o == VSYNC) aurora_enable_vsync(v), g_vsync = v;
  if (o == FPS) g_fps = v;
  save_setting(kList[o].key, kList[o].names[v]);
}
static void change(int o, int delta) {
  if (ruled(o)) return;
  const int n = kList[o].count;
  g_set[o] = (g_set[o] + delta + n) % n;
  if (o == PRESET) {
    if (!g_set[o]) g_set[o] = delta < 0 ? n - 1 : 1; // "custom" is seen, not chosen
    const int* p = kPresets[g_set[o] - 1];
    g_set[SCALE] = p[0], g_set[MSAA] = p[1], g_set[ANISOTROPY] = p[2];
    apply(SCALE), apply(MSAA), apply(ANISOTROPY);
  } else {
    apply(o);
  }
  g_set[PRESET] = preset_of();
}

// Aurora's ImGui setup, before its font atlas is built: a font with the accents, keyboard and gamepad navigation
extern "C" void overlay_imgui_init(const AuroraWindowSize* size) {
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
  io.IniFilename = nullptr; // nothing to remember between sessions
  const float scale = size && size->scale > 0 ? size->scale : 1.f;
  const char* windir = std::getenv("WINDIR");
  const std::string font = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\segoeui.ttf";
  if (FILE* f = std::fopen(font.c_str(), "rb")) {
    std::fclose(f);
    // Latin-1, the dashes, quotes and ellipsis (U+2010-2030), the arrows, the check mark (achievements)
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2010, 0x2030, 0x2190, 0x2192, 0x2713, 0x2713, 0};
    io.Fonts->AddFontFromFileTTF(font.c_str(), 19.f * scale, nullptr, ranges);
    const std::string symbols = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\seguisym.ttf";
    if (FILE* s = std::fopen(symbols.c_str(), "rb")) { // ✓ when Segoe UI lacks it
      std::fclose(s);
      ImFontConfig merge;
      merge.MergeMode = true;
      static const ImWchar check[] = {0x2713, 0x2713, 0};
      io.Fonts->AddFontFromFileTTF(symbols.c_str(), 19.f * scale, &merge, check);
    }
    g_regular = io.Fonts->AddFontFromFileTTF(font.c_str(), 24.f * scale, nullptr, ranges);
    const std::string semibold = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\seguisb.ttf";
    if (FILE* b = std::fopen(semibold.c_str(), "rb")) {
      std::fclose(b);
      g_bold = io.Fonts->AddFontFromFileTTF(semibold.c_str(), 24.f * scale, nullptr, ranges);
      g_title = io.Fonts->AddFontFromFileTTF(semibold.c_str(), 40.f * scale, nullptr, ranges);
    }
  }
  ImGui::StyleColorsDark(); // the messages, and the fields of the achievements' page
  ImGuiStyle& st = ImGui::GetStyle();
  st.WindowRounding = 10, st.FrameRounding = 6, st.GrabRounding = 6, st.WindowPadding = ImVec2(18, 16);
  st.ItemSpacing = ImVec2(10, 10), st.FramePadding = ImVec2(10, 6);
  st.ScaleAllSizes(scale);
  ImVec4* c = st.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.08f, 0.22f, 0.94f);
  c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBg] = ImVec4(0.17f, 0.15f, 0.39f, 1);
  c[ImGuiCol_Button] = c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.15f, 0.39f, 1);
  c[ImGuiCol_ButtonHovered] = c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_HeaderHovered] = ImVec4(0.48f, 0.42f, 0.96f, 1);
  c[ImGuiCol_ButtonActive] = c[ImGuiCol_FrameBgActive] = c[ImGuiCol_Header] = ImVec4(0.38f, 0.33f, 0.85f, 1);
  c[ImGuiCol_CheckMark] = ImVec4(1, 1, 1, 1);
  c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = ImVec4(0.48f, 0.42f, 0.96f, 0.35f);
  c[ImGuiCol_NavHighlight] = ImVec4(1, 1, 1, 0.8f);
}

// the window and the settings the game started with (natives_vi.c, after aurora_initialize)
extern "C" void overlay_start(SDL_Window* window) {
  g_window = window;
  if (const wchar_t* name = _wgetenv(L"DOLN_TITLE"); name && *name)
    if (char* utf8 = SDL_iconv_wchar_utf8(name)) g_name = utf8, SDL_free(utf8);
  if (const wchar_t* list = _wgetenv(L"DOLN_TEXTURES")) { // the mods' textures (tools/mods.py): folders, ';' between them
    std::wstringstream folders(list);
    for (std::wstring folder; std::getline(folders, folder, L';');) aurora::texture::load_replacement_directory(folder);
  }
  const auto flag = [](const char* name) { const char* v = std::getenv(name); return v && std::atoi(v) ? 1 : 0; };
  g_set[SCALE] = index_of(kScaleNames, std::getenv("DOLN_SCALE"));
  const char* aspect = std::getenv("DOLN_ASPECT");
  g_set[ASPECT] = aspect && !std::strcmp(aspect, "wide") ? 1 : index_of(kAspectNames, aspect); // "wide": the old HUD-centred one
  g_set[SIDES] = index_of(kSidesNames, std::getenv("DOLN_SIDES"));
  g_set[MSAA] = index_of(kMsaaNames, std::getenv("DOLN_MSAA"));
  g_set[ANISOTROPY] = index_of(kAnisoNames, std::getenv("DOLN_ANISOTROPY"));
  const char* tfps = std::getenv("DOLN_TARGET_FPS");
  if (!tfps || !*tfps) tfps = std::getenv("DOLN_SMS_FPS");
  g_set[TARGET_FPS] = index_of(kTargetFpsNames, tfps);
  g_set[BACKEND] = index_of(kBackendNames, std::getenv("DOLN_BACKEND"));
  g_set[PAL60] = flag("DOLN_PAL60"), g_set[FULLSCREEN] = flag("DOLN_FULLSCREEN");
  g_set[CONSOLE] = console_mode != 0;
  g_set[FPS] = flag("DOLN_FPS"), g_set[VSYNC] = flag("DOLN_VSYNC");
  g_set[PRESET] = preset_of();
  g_fps = g_set[FPS] != 0;
}

// a window event: 1 when it opened or closed the menu (F1)
extern "C" int overlay_event(const SDL_Event* e) {
  bool was = g_open;
  if (e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_F1 && !e->key.repeat) g_open = !g_open; // Esc: draw_menu
  if (was != g_open) std::fprintf(stderr, "dolnative: in-game menu %s\n", g_open ? "opened" : "closed");
  return was != g_open;
}
extern "C" int overlay_is_open(void) { return g_open; }
extern "C" void overlay_close(void) { g_open = false; }

// between Aurora's begin and end of a frame
// a warning when a pad's battery falls to 20, 10 and 5 %, with two beeps at 5; again only after it has been charged.
// DOLN_BATTERY=n plays a pad 1 that starts at n % and loses 1 % per second (to test)
void popup(std::string title, std::string text); // achievements.cpp
static void battery_beep() {
  constexpr int rate = 48000;
  static std::vector<int16_t> pcm;
  for (int i = pcm.empty() ? 0 : rate; i < rate * 6 / 10; ++i)
    pcm.push_back(i / (rate / 5) == 1 ? 0 : int16_t((i / (rate / 1760) & 1 ? 1 : -1) * 6000)); // beep, silence, beep
  static SDL_AudioStream* out = [] {
    const SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, rate};
    return SDL_InitSubSystem(SDL_INIT_AUDIO)
               ? SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr) : nullptr;
  }();
  if (!out) return;
  SDL_PutAudioStreamData(out, pcm.data(), int(pcm.size() * sizeof pcm[0]));
  SDL_FlushAudioStream(out);
  SDL_ResumeAudioStreamDevice(out);
}
static void check_batteries() {
  static Uint64 next;
  if (SDL_GetTicks() < next) return;
  next = SDL_GetTicks() + 1000;
  static int told[4] = {100, 100, 100, 100}; // the lowest level the player was warned of
  static const char* fake = std::getenv("DOLN_BATTERY");
  static int fake_left = fake ? std::atoi(fake) : 0;
  for (unsigned port = 0; port < 4; ++port) {
    f32 share = -1;
    PADBatteryState state = PADGetBatteryState(port, &share);
    if (fake && port == 0) state = PAD_BATTERYSTATE_ON_BATTERY, share = float(fake_left > 0 ? fake_left-- : 0) / 100.f;
    if (state == PAD_BATTERYSTATE_CHARGING || state == PAD_BATTERYSTATE_CHARGED) told[port] = 100;
    if (state != PAD_BATTERYSTATE_ON_BATTERY || share < 0) continue;
    const int left = int(std::lround(share * 100));
    const int level = left <= 5 ? 5 : left <= 10 ? 10 : left <= 20 ? 20 : 100;
    if (left > 30) told[port] = 100; // fresh batteries
    if (level >= told[port]) continue;
    told[port] = level;
    popup(T("Batterie faible"), T("Manette {0} : {1} % de batterie.", port + 1, left));
    if (level == 5) battery_beep();
  }
}

// ---- the menu: the game's picture stays in sight on the right; the pages on the left, their settings beside them ----
static constexpr ImU32 rgb(uint32_t c, float a = 1) {
  return IM_COL32(c >> 16 & 255, c >> 8 & 255, c & 255, int(a * 255));
}
// the game menu's colours (menu/look.hpp)
enum : uint32_t { kInk = 0x0C0E1A, kPanel = 0x1A1D31, kSilver = 0xF1F4FA, kDark = 0x23244A, kAzure = 0x27A9F0, kText = 0xFFFFFF, kSoft = 0xD5D9EA,
                  kMuted = 0x9FA5C2, kReady = 0x4FD1A5, kTodo = 0xF5B041 };
enum { RESUME, IMAGE, SMOOTH, SUCCESS, QUIT, kPages };
static const char* kPageShown[] = {"Reprendre", "Affichage", "Fluidité", "Succès", "Quitter le jeu"};
static constexpr int kImageRows[] = {PRESET, SCALE, ASPECT, SIDES, FULLSCREEN, MSAA, ANISOTROPY, CONSOLE};
static constexpr int kSmoothRows[] = {TARGET_FPS, VSYNC, PAL60, FPS, BACKEND};

static void icon(ImDrawList* d, int page, ImVec2 c, float r, ImU32 color) { // c: its middle, r: half its height
  const auto at = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };
  const float w = r * .24f;
  if (page == RESUME) d->AddTriangleFilled(at(-.7f, -.95f), at(-.7f, .95f), at(.95f, 0), color);
  if (page == IMAGE) d->AddRect(at(-1.1f, -.85f), at(1.1f, .55f), color, r * .2f, 0, w), d->AddLine(at(-.55f, .95f), at(.55f, .95f), color, w);
  if (page == SMOOTH) for (int i = 0; i < 3; ++i) d->AddRectFilled(at(-1 + i * .75f, .3f - i * .6f), at(-.5f + i * .75f, .95f), color, r * .12f);
  if (page == SUCCESS) { // a cup
    d->AddRectFilled(at(-.6f, -.95f), at(.6f, .2f), color, r * .45f, ImDrawFlags_RoundCornersBottom);
    d->AddCircle(at(-.62f, -.5f), r * .34f, color, 0, w * .8f), d->AddCircle(at(.62f, -.5f), r * .34f, color, 0, w * .8f);
    d->AddRectFilled(at(-.12f, .1f), at(.12f, .75f), color), d->AddRectFilled(at(-.55f, .7f), at(.55f, .98f), color, r * .1f);
  }
  if (page == QUIT) d->AddLine(at(-.7f, -.7f), at(.7f, .7f), color, w), d->AddLine(at(-.7f, .7f), at(.7f, -.7f), color, w);
}

static void draw_menu() {
  static int page, row;       // the page chosen, the setting chosen in it
  static bool inside, sure;   // in the page's settings; "quit" asked once
  static float shown, bar_y, row_y, dim; // what slides
  ImGuiIO& io = ImGui::GetIO();
  if (!g_was_open) page = RESUME, row = 0, inside = sure = false, shown = 0, bar_y = row_y = -1, dim = 0;
  const float u = std::clamp(io.DisplaySize.y / 760.f, .7f, 4.f), step = std::min(io.DeltaTime, .05f);
  const auto slide = [&](float& at, float to, float speed) { at = at < 0 || std::abs(to - at) < .5f ? to : at + (to - at) * std::min(1.f, step * speed); };
  shown += (1 - shown) * std::min(1.f, step * 16);

  const auto down = [](ImGuiKey a, ImGuiKey b, ImGuiKey c = ImGuiKey_None) {
    return ImGui::IsKeyPressed(a) || ImGui::IsKeyPressed(b) || (c != ImGuiKey_None && ImGui::IsKeyPressed(c));
  };
  const bool typing = page == SUCCESS && inside; // the fields of that page are ImGui's, moved in by itself
  io.ConfigFlags &= ~(ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad);
  if (typing) io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
  const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
  const bool ok = !typing && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false));
  const int dy = typing ? 0 : down(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown) - down(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp);
  const int dx = typing ? 0 : down(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight) - down(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft);
  const bool click = ImGui::IsMouseClicked(0), moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
  const auto over = [&](float x, float y, float w, float h) { return io.MousePos.x >= x && io.MousePos.x < x + w && io.MousePos.y >= y && io.MousePos.y < y + h; };

  const int* rows = page == IMAGE ? kImageRows : page == SMOOTH ? kSmoothRows : nullptr;
  const int count = page == IMAGE ? int(std::size(kImageRows)) : page == SMOOTH ? int(std::size(kSmoothRows)) : 0;
  int pressed = -1; // a page entered, by the keyboard, the gamepad or the mouse
  if (back) {
    if (inside) inside = false;
    else if (sure) sure = false;
    else g_open = false;
  } else if (inside && rows) {
    row = (row + dy + count) % count;
    if (dx || ok) change(rows[row], dx ? dx : 1);
  } else if (!inside) {
    if (dy) page = (page + dy + kPages) % kPages, row = 0, row_y = -1, sure = false;
    if (ok || (dx > 0 && page != RESUME && page != QUIT)) pressed = page;
  }

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  if (!g_was_open) ImGui::SetNextWindowFocus();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
  ImGui::Begin("##menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
               ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);
  ImGui::PopStyleVar(3);
  ImDrawList* d = ImGui::GetWindowDrawList();
  ImFont* regular = g_regular ? g_regular : ImGui::GetFont();
  ImFont* bold = g_bold ? g_bold : regular;
  ImFont* title = g_title ? g_title : bold;
  const auto width = [&](ImFont* f, float size, const std::string& t) { return f->CalcTextSizeA(size * u, FLT_MAX, 0, t.c_str()).x; };
  const auto text = [&](ImFont* f, float size, float x, float y, ImU32 c, const std::string& t, float wrap = 0) {
    d->AddText(f, size * u, ImVec2(std::floor(x), std::floor(y)), c, t.c_str(), nullptr, wrap);
  };

  // the game, darker around the pages, as it is while its picture is being set
  const float W = io.DisplaySize.x, H = io.DisplaySize.y, foot = 44 * u, away = (1 - shown) * -60 * u;
  slide(dim, inside && page == IMAGE ? 1.f : 60.f, 12);
  d->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), rgb(kInk, dim / 100 * shown));
  const float left = 300 * u, wide = 500 * u;
  const bool paged = page != RESUME && page != QUIT;
  d->AddRectFilled(ImVec2(0, 0), ImVec2(left + away, H), rgb(kInk, .95f));
  if (paged) d->AddRectFilled(ImVec2(left + away, 0), ImVec2(left + wide + away, H), rgb(kPanel, .95f));
  const float edge = (paged ? left + wide : left) + away;
  d->AddRectFilledMultiColor(ImVec2(edge, 0), ImVec2(edge + 26 * u, H), rgb(0, .45f), rgb(0, 0), rgb(0, 0), rgb(0, .45f));
  d->AddRectFilledMultiColor(ImVec2(away, 0), ImVec2(left + away, 150 * u), rgb(0x3A3F9E, .75f), rgb(0x27A9F0, .30f), rgb(kInk, 0), rgb(kInk, 0));

  // left: the game, then the pages
  const float x = 24 * u + away;
  text(bold, 14, x, 26 * u, rgb(kAzure), T("Pause"));
  const float large = width(title, 26, g_name) > left - 48 * u ? 20.f : 26.f; // two lines then
  d->PushClipRect(ImVec2(away, 0), ImVec2(left + away - 12 * u, 116 * u), true);
  text(title, large, x, 46 * u, rgb(kText), g_name, left - 48 * u);
  d->PopClipRect();
  const float top = 138 * u, tall = 46 * u;
  slide(bar_y, top + page * tall, 22);
  d->AddRectFilled(ImVec2(12 * u + away, bar_y), ImVec2(left - 12 * u + away, bar_y + tall - 6 * u), inside ? rgb(0x34395F) : rgb(kSilver), 9 * u);
  if (inside) d->AddRectFilled(ImVec2(12 * u + away, bar_y + 9 * u), ImVec2(16 * u + away, bar_y + tall - 15 * u), rgb(kAzure), 2 * u);
  for (int p = 0; p < kPages; ++p) {
    const float y = top + p * tall;
    if (over(0, y, left, tall)) {
      if (moved && !inside && page != p) page = p, row = 0, row_y = -1, sure = false;
      if (click) inside = false, sure = sure && page == p, page = pressed = p, row = 0, row_y = -1;
    }
    const bool on = p == page && !inside;
    icon(d, p, ImVec2(36 * u + away, y + 20 * u), 8 * u, rgb(on ? kDark : p == page ? kAzure : kMuted));
    text(bold, 17, 60 * u + away, y + 9 * u, rgb(on ? kDark : p == page ? kText : kSoft), T(p == QUIT && sure ? "Vraiment quitter ?" : kPageShown[p]));
    if (p == RESUME) text(bold, 14, left - 24 * u + away - width(bold, 14, "F1"), y + 11 * u, rgb(on ? kDark : kMuted), "F1");
  }
  if (sure) text(regular, 14, x, top + kPages * tall + 8 * u, rgb(kTodo), T("Ce qui n'est pas sauvegardé dans le jeu sera perdu."), left - 48 * u);
  if (pressed == RESUME) g_open = false;
  else if (pressed == QUIT && !sure) sure = true;
  else if (pressed == QUIT) {
    std::fprintf(stderr, "dolnative: quit from the in-game menu\n");
    SDL_Event quit{}; // as when the window is closed; the game menu, if it launched the game, comes back
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
  } else if (pressed >= 0) inside = true;

  // right: the page
  const float px = left + 28 * u + away, pw = wide - 56 * u;
  if (paged) {
    text(title, 26, px, 26 * u, rgb(kText), T(kPageShown[page]));
    d->AddRectFilled(ImVec2(px, 66 * u), ImVec2(px + 44 * u, 69 * u), rgb(kAzure), 2 * u);
  }
  // the rows of the page as it was at the beginning of this image: a page just changed waits for the next one
  if (rows && paged && (page == IMAGE ? rows == kImageRows : rows == kSmoothRows)) {
    const float first = 88 * u, line = 42 * u;
    bool later = false;
    if (inside) {
      slide(row_y, first + row * line, 24);
      d->AddRectFilled(ImVec2(px - 14 * u, row_y), ImVec2(px + pw + 14 * u, row_y + line - 4 * u), rgb(kSilver), 8 * u);
    }
    for (int i = 0; i < count; ++i) {
      const int o = rows[i];
      const Setting& s = kList[o];
      const float y = first + i * line, right = px + pw;
      if (over(px - 14 * u, y, pw + 28 * u, line)) {
        if (moved && inside) row = i;
        if (click) inside = true, row = i, change(o, s.shown && io.MousePos.x < right - 150 * u && io.MousePos.x > right - 230 * u ? -1 : 1);
      }
      const bool on = inside && i == row, off = ruled(o);
      const ImU32 color = rgb(off ? kMuted : on ? kDark : kText, off ? .55f : 1);
      text(on ? bold : regular, 16, px, y + 8 * u, color, T(s.label));
      if (s.later) d->AddCircleFilled(ImVec2(px + width(on ? bold : regular, 16, T(s.label)) + 11 * u, y + 13 * u), 3 * u, rgb(kTodo)), later = true;
      if (off) {
        const std::string v = T("Console d'origine");
        text(regular, 15, right - width(regular, 15, v), y + 9 * u, color, v);
      } else if (!s.shown) { // a switch
        const float a = g_set[o] ? 1.f : 0.f, h = 20 * u, w = 38 * u, sy = y + 9 * u;
        d->AddRectFilled(ImVec2(right - w, sy), ImVec2(right, sy + h), a ? rgb(kReady) : rgb(on ? 0xA9AEC8 : 0x454A70), h / 2);
        d->AddCircleFilled(ImVec2(right - w + h / 2 + a * (w - h), sy + h / 2), h / 2 - 3 * u, rgb(kText));
      } else {
        const std::string v = T(s.shown[g_set[o]]);
        const float pad = on ? 18 * u : 0, vw = width(bold, 15, v);
        text(bold, 15, right - pad - vw, y + 9 * u, rgb(on ? kDark : g_set[o] ? kAzure : kSoft), v);
        if (on) {
          const float m = y + line / 2 - 2 * u, l = right - pad - vw - 10 * u, r = right - 8 * u;
          d->AddTriangleFilled(ImVec2(l, m - 5 * u), ImVec2(l, m + 5 * u), ImVec2(l - 7 * u, m), rgb(kAzure));
          d->AddTriangleFilled(ImVec2(r, m - 5 * u), ImVec2(r, m + 5 * u), ImVec2(r + 7 * u, m), rgb(kAzure));
        }
      }
    }
    // what the chosen setting does
    float y = first + count * line + 14 * u;
    d->AddRectFilled(ImVec2(px, y), ImVec2(px + pw, y + u), rgb(0x3A4064));
    y += 14 * u;
    const int o = rows[inside ? row : 0];
    const std::string about = o == TARGET_FPS && g_set[o] && !console_mode && redraw_absent() ? T("Ce jeu garde ici sa fréquence d'origine.") : T(kList[o].about);
    text(regular, 15, px, y, rgb(kSoft), about, pw);
    y += regular->CalcTextSizeA(15 * u, FLT_MAX, pw, about.c_str()).y + 10 * u;
    if (later) {
      d->AddCircleFilled(ImVec2(px + 4 * u, y + 9 * u), 3 * u, rgb(kTodo));
      text(regular, 14, px + 15 * u, y, rgb(kMuted), T("Au prochain lancement"));
    }
  } else if (page == SUCCESS) {
    ImGui::SetCursorPos(ImVec2(px, 88 * u));
    ImGui::PushFont(regular);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    ImGui::BeginChild("##success", ImVec2(pw, H - foot - 100 * u));
    ImGui::SetWindowFontScale(16 * u / regular->FontSize);
    if (click && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) inside = true;
    if (typing && !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) ImGui::SetWindowFocus();
    ra_draw_menu(save_setting);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }

  // below: the keys
  d->AddRectFilled(ImVec2(0, H - foot), ImVec2(W, H), rgb(kInk, .9f * shown));
  float kx = 24 * u;
  const auto key = [&](const std::string& cap, const std::string& says) {
    const float w = width(bold, 13, cap) + 16 * u, y = H - foot + 11 * u;
    d->AddRectFilled(ImVec2(kx, y), ImVec2(kx + w, y + 22 * u), rgb(0x34395F), 5 * u);
    text(bold, 13, kx + 8 * u, y + 2.5f * u, rgb(kText), cap);
    text(regular, 14, kx + w + 8 * u, y + 1.5f * u, rgb(kSoft), says);
    kx += w + 8 * u + width(regular, 14, says) + 24 * u;
  };
  key("F1", T("Reprendre"));
  if (inside && rows) key("← →", T("Changer"));
  else if (!inside) key(T("Entrée"), T("Choisir"));
  key(T("Échap"), T(inside || sure ? "Retour" : "Reprendre"));
  ImGui::End();
}

extern "C" void overlay_draw(void) {
  check_batteries();
  ImGuiIO& io = ImGui::GetIO();
  ra_draw_popups();
  if (g_fps && !g_open) {
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 10, 10), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##fps", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                 ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::TextUnformatted(T("{0} i/s", std::lround(io.Framerate)).c_str());
    ImGui::End();
  }
  if (!g_open) {
    g_was_open = false;
    return;
  }
  draw_menu();
  g_was_open = g_open;
}
