// The in-game menu (F1, Select + Start on a controller): the game paused, the display settings changed at once, the image rate shown,
// back to the game menu. Drawn with Aurora's ImGui over the game's last image.
// The settings are kept in %LOCALAPPDATA%\dolnative\menu.json, as the game menu (menu/) keeps them.
#define _CRT_SECURE_NO_WARNINGS
#include <imgui.h>
#include <imgui_internal.h> // ShadeVertsLinearColorGradientKeepAlpha
#include <backends/imgui_impl_sdl3.h>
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
#include <utility>
#include <vector>
#include "codes.hpp"
#include "fit.h"
#include "menu_font.inc"
#include "texts.hpp"
using texts::T;

extern "C" {
void ra_draw_popups(void); // achievements.cpp
void ra_draw_menu(void (*save_setting)(const char*, const char*));
int ra_progress(int* won, int* all);
int ra_is_hardcore(void);
extern const char* host_disc_path; // host.c
void VISetFrameBufferScale(float scale);
void vi_set_aspect(int mode); // natives_vi.c: 4:3, or widescreen with the HUD at the edges
int redraw_absent(void); // redraw.c: images asked for that this game cannot give
void vi_set_target_fps(double fps); // natives_vi.c: live FPS selector (0=native, 60/120/144/240)
void aurora_enable_vsync(bool enabled);
void aurora_set_side_fill(int on);
void aurora_set_picture_filter(int mode);
int aurora_gpu_integrated(void);
void host_volume(float gain); // natives_ai_dsp.c: every output
void host_volume_on(SDL_AudioStream* s);
extern int console_mode; // host.c: the original console, nothing to choose for its picture
}

static bool g_open, g_was_open, g_fps, g_vsync;
static bool g_pad;          // the last thing touched was a controller: its buttons are shown, not the keyboard's keys
static SDL_GamepadType g_pad_type;
static unsigned g_selects;  // the controllers whose Select is held, a bit each
static bool g_restart;      // asked in the menu
static int g_turns;         // times the menu was opened or closed
static SDL_Window* g_window;
static std::string g_name = "dolnative"; // the game's, given by the game menu
static bool g_small_pc;     // few cores, little memory or no graphics card (fit.h)
static float g_rate;        // images a second, just before the menu was opened
static Uint64 g_played;     // milliseconds played since the game started, the menu apart
static ImFont *g_regular, *g_bold, *g_title; // the menu's, larger than the messages'
constexpr float kLetters = 1.395f; // their line's height, ImGui's size of a font, for an em of 1; .0925 of it is spare at the top

static const char* kScaleNames[] = {"1", "2", "3", "4", "window"};
static const char* kScaleShown[] = {"Console 640×480", "2× (1280×960)", "3× (1920×1440)", "4× (2560×1920)", "Taille de la fenêtre"};
static const char* kAspectNames[] = {"fit", "wide-hud"};
static const char* kAspectShown[] = {"4:3 (console)", "16:9 adaptatif"};
static const char* kSidesNames[] = {"fill", "black"};
static const char* kSidesShown[] = {"Prolongés depuis l'image", "Bandes noires"};
static const char* kTargetFpsNames[] = {"0", "60", "120", "144", "240"};
static const char* kTargetFpsShown[] = {"Natif (console)", "60 i/s", "120 i/s", "144 i/s", "240 i/s"};
static const char* kFilterNames[] = {"none", "pixels", "smooth", "tv"};
static const char* kFilterShown[] = {"Aucun", "Pixels nets", "Lissé", "Télé"};
static const char* kMsaaNames[] = {"1", "4"};
static const char* kMsaaShown[] = {"Désactivé", "4×"};
static const char* kAnisoNames[] = {"1", "2", "4", "8", "16"};
static const char* kAnisoShown[] = {"Désactivé", "2×", "4×", "8×", "16×"};
static const char* kPresetShown[] = {"Personnalisée", "Éco (2×)", "Équilibré (3×)", "Ultra (4×)"};
static const char* kBackendNames[] = {"d3d12", "d3d11", "vulkan"};
static const char* kBackendShown[] = {"Automatique", "Direct3D 11", "Vulkan"};
static const char* kFitNames[] = {"auto", "1", "0"};
static const char* kFitShown[] = {"Automatique (petits PC)", "Toujours", "Jamais"};
static const char* kVolumeNames[] = {"100", "0", "10", "20", "30", "40", "50", "60", "70", "80", "90"}; // the first one: nothing asked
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
enum { PRESET, SCALE, ASPECT, SIDES, FILTER, FULLSCREEN, MSAA, ANISOTROPY, CONSOLE, TARGET_FPS, VSYNC, PAL60, FPS, BACKEND, VOLUME, QUIET_AWAY, FIT, kSettings };
static int g_set[kSettings]; // indexes into their values
static bool g_changed[kSettings]; // here, since the game started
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
  listed("side_fill", "Côtés des scènes 4:3", kSidesNames, kSidesShown, false, "En 16:9, ce qui entoure une scène qui ne peut pas être élargie."),
  listed("filter", "Filtre d'image", kFilterNames, kFilterShown, false, "Pixels nets : l'image découpée en gros pixels. Lissé : les bords adoucis, à peu de frais. Télé : les lignes d'une télé à tube."),
  toggled("fullscreen", "Plein écran", false, "Pour ce jeu et les suivants."),
  listed("msaa", "Anticrénelage (MSAA)", kMsaaNames, kMsaaShown, true, "Adoucit les bords en escalier des objets 3D. La carte graphique travaille nettement plus."),
  listed("anisotropy", "Filtrage anisotrope", kAnisoNames, kAnisoShown, true, "Des textures plus nettes quand on les voit de biais (sols, routes, murs)."),
  toggled("console", "Console d'origine", true, "Console d'origine : image, cadence, chargements et manettes comme sur GameCube."),
  listed("target_fps", "Fréquence d'images", kTargetFpsNames, kTargetFpsShown, false, "Ajoute des images entre celles du jeu, à la même vitesse de jeu."),
  toggled("vsync", "Synchronisation verticale", false, "Attend le balayage de l'écran avant d'afficher une image : plus de déchirure horizontale."),
  toggled("pal60", "Jeux PAL en 60 Hz", true, "Les jeux européens qui ont un mode 60 Hz le prennent. Sans effet sur les autres jeux."),
  toggled("fps", "Images par seconde", false, "Un compteur d'images par seconde dans le coin de l'image."),
  listed("backend", "Interface graphique", kBackendNames, kBackendShown, true, "À changer seulement si un jeu est lent ou s'affiche mal : essayez alors Direct3D 11, puis Vulkan."),
  listed("volume", "Volume", kVolumeNames, kVolumeNames, false, "Le son de tous les jeux, sans toucher au volume de Windows."),
  toggled("quiet_away", "Muet en arrière-plan", false, "Coupe le son du jeu quand une autre fenêtre est devant."),
  listed("fit", "Résolution adaptée au PC", kFitNames, kFitShown, false, "Quand la carte graphique ne suit pas, l'image est dessinée un peu moins fine, le temps de la partie. Automatique : sur les petits PC seulement."),
};
static constexpr int kPresets[][3] = {{1, 0, 2}, {2, 0, 3}, {3, 0, 4}}; // as in the game menu: SCALE, MSAA, ANISOTROPY
static int preset_of() {
  for (int p = 0; p < int(std::size(kPresets)); ++p)
    if (g_set[SCALE] == kPresets[p][0] && g_set[MSAA] == kPresets[p][1] && g_set[ANISOTROPY] == kPresets[p][2]) return p + 1;
  return 0;
}
// what the original console decides by itself
static bool ruled(int o) {
  return console_mode && (o == PRESET || o == SCALE || o == ASPECT || o == SIDES || o == MSAA || o == ANISOTROPY || o == TARGET_FPS);
}
static Fit g_fit; // the resolution that follows the graphics card (fit.h)
static int g_fit_scale = -1, g_fit_before; // drawn now, a step earlier, as multiples of the console's; -1: as set
static void fit_again() { g_fit = {5}, g_fit_scale = -1; }
static void apply(int o) {
  const int v = g_set[o];
  if (o == SCALE) VISetFrameBufferScale(v == 4 ? 0.f : float(v + 1)), fit_again(), g_fit.over = 1; // 0: the window's pixels; asked for during the game: left alone
  if (o == FIT && g_fit_scale >= 0) VISetFrameBufferScale(g_set[SCALE] == 4 ? 0.f : float(g_set[SCALE] + 1));
  if (o == FIT) fit_again();
  if (o == ASPECT) vi_set_aspect(v);
  if (o == SIDES) aurora_set_side_fill(!v);
  if (o == FILTER) aurora_set_picture_filter(v);
  if (o == FULLSCREEN && g_window) SDL_SetWindowFullscreen(g_window, v);
  if (o == TARGET_FPS) vi_set_target_fps(std::atof(kTargetFpsNames[v]));
  if (o == VSYNC) aurora_enable_vsync(v), g_vsync = v;
  if (o == FPS) g_fps = v; // the sound: overlay_draw
  g_changed[o] = true;
  save_setting(kList[o].key, kList[o].names[v]);
}
static void change(int o, int delta) {
  if (ruled(o)) return;
  const int n = kList[o].count;
  if (o == VOLUME) { // from 0 to 100, stopping at both ends
    const int tens = std::clamp(std::atoi(kVolumeNames[g_set[o]]) / 10 + delta, 0, 10);
    g_set[o] = tens == 10 ? 0 : tens + 1;
    return apply(o);
  }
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
  }
  // the menu's: the rounded letters of the launcher Decompii, then Segoe UI for what they lack (arrows, other alphabets' signs)
  static const ImWchar ours[] = {0x0020, 0x017F, 0x2010, 0x2030, 0};
  static const ImWchar others[] = {0x00D7, 0x00D7, 0x0100, 0x017F, 0x2010, 0x2030, 0x2190, 0x2192, 0x2713, 0x2713, 0};
  const auto rounded = [&](const char* data, float size) {
    ImFont* f = io.Fonts->AddFontFromMemoryCompressedBase85TTF(data, size * kLetters * scale, nullptr, ours);
    if (FILE* there = f ? std::fopen(font.c_str(), "rb") : nullptr) {
      std::fclose(there);
      ImFontConfig merge;
      merge.MergeMode = true;
      io.Fonts->AddFontFromFileTTF(font.c_str(), size * kLetters * scale, &merge, others);
    }
    return f;
  };
  g_regular = rounded(menu_regular_compressed_data_base85, 26);
  g_bold = rounded(menu_bold_compressed_data_base85, 26);
  g_title = rounded(menu_bold_compressed_data_base85, 44);
  ImGui::StyleColorsDark(); // the messages, and the fields of the achievements' page
  ImGuiStyle& st = ImGui::GetStyle();
  st.WindowRounding = 18, st.FrameRounding = 12, st.GrabRounding = 12, st.WindowPadding = ImVec2(18, 16);
  st.ItemSpacing = ImVec2(10, 10), st.FramePadding = ImVec2(10, 6);
  st.ScaleAllSizes(scale);
  ImVec4* c = st.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.12f, 0.09f, 0.17f, 0.94f);
  c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBg] = ImVec4(0.24f, 0.21f, 0.33f, 1);
  c[ImGuiCol_Text] = ImVec4(0.96f, 0.94f, 0.98f, 1), c[ImGuiCol_TextDisabled] = ImVec4(0.72f, 0.68f, 0.78f, 1);
  c[ImGuiCol_Button] = c[ImGuiCol_FrameBg] = ImVec4(0.24f, 0.21f, 0.33f, 1);
  c[ImGuiCol_ButtonHovered] = c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_HeaderHovered] = ImVec4(0.55f, 0.29f, 0.42f, 1);
  c[ImGuiCol_ButtonActive] = c[ImGuiCol_FrameBgActive] = c[ImGuiCol_Header] = ImVec4(0.72f, 0.35f, 0.47f, 1);
  c[ImGuiCol_CheckMark] = ImVec4(0.95f, 0.46f, 0.58f, 1);
  c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = ImVec4(0.95f, 0.46f, 0.58f, 0.6f);
  c[ImGuiCol_NavHighlight] = ImVec4(0.27f, 0.82f, 0.75f, 1);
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
  g_set[FILTER] = index_of(kFilterNames, std::getenv("DOLN_FILTER"));
  aurora_set_picture_filter(g_set[FILTER]);
  g_set[MSAA] = index_of(kMsaaNames, std::getenv("DOLN_MSAA"));
  g_set[ANISOTROPY] = index_of(kAnisoNames, std::getenv("DOLN_ANISOTROPY"));
  const char* tfps = std::getenv("DOLN_TARGET_FPS");
  if (!tfps || !*tfps) tfps = std::getenv("DOLN_SMS_FPS");
  g_set[TARGET_FPS] = index_of(kTargetFpsNames, tfps);
  g_set[BACKEND] = index_of(kBackendNames, std::getenv("DOLN_BACKEND"));
  g_set[VOLUME] = index_of(kVolumeNames, std::getenv("DOLN_VOLUME")), g_set[QUIET_AWAY] = flag("DOLN_QUIET_AWAY");
  g_set[PAL60] = flag("DOLN_PAL60"), g_set[FULLSCREEN] = flag("DOLN_FULLSCREEN");
  g_set[CONSOLE] = console_mode != 0;
  g_set[FPS] = flag("DOLN_FPS"), g_set[VSYNC] = flag("DOLN_VSYNC");
  g_set[FIT] = index_of(kFitNames, std::getenv("DOLN_FIT"));
  g_set[PRESET] = preset_of();
  g_fps = g_set[FPS] != 0;
  const int threads = SDL_GetNumLogicalCPUCores(), memory = SDL_GetSystemRAM(), integrated = aurora_gpu_integrated();
  g_small_pc = fit_small_pc(unsigned(threads), std::uint64_t(memory) << 20, integrated) != 0;
  std::fprintf(stderr, "dolnative: threads=%d memory=%d integrated=%d small_pc=%d\n", threads, memory, integrated, g_small_pc);
  fit_again();
}

void popup(std::string title, std::string text); // achievements.cpp
// once a second (natives_vi.c): the share of it the game waited for the graphics card, the images shown, whether shaders
// were being compiled
extern "C" void overlay_second(double waited, double images, int compiling) {
  // automatic: on small PCs, and never in the tests, which have a folder of their own
  static const bool tested = std::getenv("DOLN_USER_DIR") != nullptr;
  if (g_open || console_mode || g_set[FIT] == 2 || (!g_set[FIT] && (!g_small_pc || tested))) return;
  if (g_vsync && g_set[TARGET_FPS]) return; // it is the screen that is waited for
  int scale = g_fit_scale >= 0 ? g_fit_scale : g_set[SCALE] == 4 ? 0 : g_set[SCALE] + 1;
  int height = 0;
  if (g_window) SDL_GetWindowSizeInPixels(g_window, nullptr, &height);
  const int was = scale;
  if (!fit_step(&g_fit, &scale, &g_fit_before, unsigned(height), waited, images, compiling)) return;
  g_fit_scale = scale;
  VISetFrameBufferScale(float(scale));
  std::fprintf(stderr, "dolnative: resolution x%d instead of x%d (%.0f %% of the time spent waiting for the graphics card, %.0f images/s)\n",
               scale, was, waited * 100, images);
  if (scale && (!was || scale < was)) popup(T("Résolution : {0}×", scale), T("La carte graphique ne suivait plus. Réglage : F1, Fluidité."));
}

static bool gamecube(SDL_GamepadType t) { return t == SDL_GAMEPAD_TYPE_GAMECUBE; }

// what is written on the buttons of that controller
static std::string button(SDL_GamepadButton b) {
  if (gamecube(g_pad_type)) return b == SDL_GAMEPAD_BUTTON_SOUTH ? "A" : "B";
  switch (SDL_GetGamepadButtonLabelForType(g_pad_type, b)) {
  case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
  case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
  case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "×";
  case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "O";
  default: return b == SDL_GAMEPAD_BUTTON_SOUTH ? "A" : "B";
  }
}

// Select and Start held together on one controller; Z and Start on one with no Select (GameCube). The Select of the
// controllers is remembered: the game is not given the Start that follows it (natives_pad.c)
static bool pad_combo(const SDL_GamepadButtonEvent& b) {
  SDL_Gamepad* pad = SDL_GetGamepadFromID(b.which);
  if (!pad) return false;
  g_pad_type = SDL_GetGamepadType(pad);
  const bool select = SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_BACK);
  const SDL_GamepadButton with = select ? SDL_GAMEPAD_BUTTON_BACK : SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
  if (select && b.button == with) {
    const unsigned bit = 1u << (b.which % 32);
    g_selects = b.down ? g_selects | bit : g_selects & ~bit;
  }
  return b.down && ((b.button == SDL_GAMEPAD_BUTTON_START && SDL_GetGamepadButton(pad, with)) ||
                    (b.button == with && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START)));
}

// a window event: 1 when it opened or closed the menu
extern "C" int overlay_event(const SDL_Event* e) {
  bool was = g_open;
  switch (e->type) {
  case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
    g_pad = true;
    if (pad_combo(e->gbutton)) g_open = !g_open;
    break;
  case SDL_EVENT_GAMEPAD_AXIS_MOTION: if (std::abs(e->gaxis.value) > 16000) g_pad = true; break;
  case SDL_EVENT_GAMEPAD_REMOVED: g_selects = 0; break;
  case SDL_EVENT_KEY_DOWN: case SDL_EVENT_MOUSE_BUTTON_DOWN: g_pad = false; break;
  default: break;
  }
  if (e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_F1 && !e->key.repeat) g_open = !g_open; // Esc: draw_menu
  if (was != g_open) std::fprintf(stderr, "dolnative: in-game menu %s\n", g_open ? "opened" : "closed");
  if (was != g_open) ++g_turns;
  return was != g_open;
}
extern "C" int overlay_is_open(void) { return g_open; }
extern "C" int overlay_turns(void) { return g_turns; }
extern "C" int overlay_select_held(void) { return g_selects != 0; }
extern "C" void overlay_close(void) { g_open = false; }
// the player asked for the game to start again: the settings changed here are left for tools/dolnative.py, which passed the first ones
extern "C" int overlay_restarts(void) {
  if (!g_restart) return 0;
  const char* folder = SDL_GetBasePath();
  std::ofstream out(std::string(folder ? folder : "") + "boot.env", std::ios::binary);
  for (int o = SCALE; o < kSettings; ++o) {
    if (!g_changed[o]) continue;
    std::string name = o == SIDES ? "SIDES" : kList[o].key; // the first value: nothing asked
    for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
    out << "DOLN_" << name << "=" << (g_set[o] ? kList[o].names[g_set[o]] : "") << "\n";
  }
  return 1;
}

constexpr int kRate = 48000; // of the sounds made here
// between Aurora's begin and end of a frame
// a warning when a pad's battery falls to 20, 10 and 5 %, with two beeps at 5; again only after it has been charged.
// DOLN_BATTERY=n plays a pad 1 that starts at n % and loses 1 % per second (to test)
static void play(const std::vector<int16_t>& pcm) {
  static SDL_AudioStream* out = [] {
    const SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, kRate};
    return SDL_InitSubSystem(SDL_INIT_AUDIO)
               ? SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr) : nullptr;
  }();
  if (!out) return;
  host_volume_on(out);
  SDL_ClearAudioStream(out); // the sound before is cut, not followed
  SDL_PutAudioStreamData(out, pcm.data(), int(pcm.size() * sizeof pcm[0]));
  SDL_FlushAudioStream(out);
  SDL_ResumeAudioStreamDevice(out);
}
static void battery_beep() {
  static std::vector<int16_t> pcm;
  for (int i = pcm.empty() ? 0 : kRate; i < kRate * 6 / 10; ++i)
    pcm.push_back(i / (kRate / 5) == 1 ? 0 : int16_t((i / (kRate / 1760) & 1 ? 1 : -1) * 6000)); // beep, silence, beep
  play(pcm);
}
// the menu opens: two soft notes, D then A. The same sound as in the in-game menus of the other consoles' projects
static void menu_chime() {
  static const std::vector<int16_t> pcm = [] {
    constexpr double kLength = .26, kTurn = 6.283185307179586;
    std::vector<int16_t> v(size_t(kRate * kLength));
    for (size_t i = 0; i < v.size(); ++i) {
      const double t = double(i) / kRate;
      double sum = 0;
      for (const auto& [hz, start] : {std::pair{587.33, 0.}, std::pair{880., .06}})
        if (const double u = t - start; u > 0)
          sum += (std::sin(kTurn * hz * u) + .2 * std::sin(2 * kTurn * hz * u)) * std::min(u / .004, 1.) * std::exp(-u / .05);
      v[i] = int16_t(std::lround(sum * .16 * std::min((kLength - t) / .02, 1.) * 32767));
    }
    return v;
  }();
  play(pcm);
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
static float g_alpha = 1; // of what is being drawn: a page comes in
static ImU32 rgb(uint32_t c, float a = 1) { return IM_COL32(c >> 16 & 255, c >> 8 & 255, c & 255, int(a * g_alpha * 255)); }
static ImU32 mix(uint32_t a, uint32_t b, float t) {
  const auto one = [&](int shift) { return uint32_t((a >> shift & 255) + (float(b >> shift & 255) - float(a >> shift & 255)) * t) << shift; };
  return rgb(one(16) | one(8) | one(0));
}
// those of the launcher Decompii: ground and plates from top to bottom, the button chosen, then the cursor's two
enum : uint32_t { kNight = 0x1E182C, kInk = 0x0D0A16, kPlate = 0x3E3654, kPlateLow = 0x2C263E, kButton = 0xF489A3, kCoral = 0xF27694, kTurquoise = 0x46D0BE,
                  kDark = 0x261A2C, kText = 0xF5F0FA, kSoft = 0xD9D1E4, kMuted = 0xB8AEC8, kAmber = 0xF0B44C };
// the same menu, in the same order, is in the launchers of the other consoles, which have more pages
enum { RESUME, IMAGE, SMOOTH, SOUND, KEYS, CODES, SUCCESS, RESTART, QUIT, kPages };
static const char* kPageShown[] = {"Reprendre", "Affichage", "Fluidité", "Son", "Commandes", "Codes", "Succès", "Redémarrer", "Quitter le jeu"};
static constexpr uint32_t kPageColor[] = {0x54CC88, 0x46D0BE, 0x8A88EE, 0xF27694, 0x54DEDC, 0xD6D65C, 0xF0B44C, 0xFA8E78, 0xF87470};
static constexpr int kImageRows[] = {PRESET, SCALE, ASPECT, SIDES, FILTER, FULLSCREEN, MSAA, ANISOTROPY, CONSOLE};
static constexpr int kSmoothRows[] = {TARGET_FPS, FIT, VSYNC, PAL60, FPS, BACKEND};
static constexpr int kSoundRows[] = {VOLUME, QUIET_AWAY};
struct Rows { const int* at; int count; };
static Rows rows_of(int page) {
  if (page == IMAGE) return {kImageRows, int(std::size(kImageRows))};
  if (page == SMOOTH) return {kSmoothRows, int(std::size(kSmoothRows))};
  if (page == SOUND) return {kSoundRows, int(std::size(kSoundRows))};
  return {nullptr, 0};
}

// ---- the page of the controls: what the keyboard and the controller of the first player do, as they are set ----
static std::string key_name(s32 code) { // as written on the keys: the place of Q holds A on a French keyboard
  if (code == SDL_SCANCODE_RETURN) return T("Entrée");
  if (code <= 0 || code >= SDL_SCANCODE_COUNT) return "–";
  return SDL_GetKeyName(SDL_GetKeyFromScancode(SDL_Scancode(code), SDL_KMOD_NONE, false));
}
static std::string key_of(PADButton b) {
  u32 n = 0;
  const PADKeyButtonBinding* keys = PADGetKeyButtonBindings(0, &n);
  for (u32 i = 0; keys && i < n; ++i)
    if (keys[i].padButton == b) return key_name(keys[i].scancode);
  return "–";
}
static std::string keys_of_stick(int first) { // PAD_AXIS_..._X_POS, then X_NEG, Y_POS, Y_NEG
  u32 n = 0;
  const PADKeyAxisBinding* keys = PADGetKeyAxisBindings(0, &n);
  s32 code[4] = {};
  for (u32 i = 0; keys && i < n; ++i)
    if (keys[i].padAxis >= first && keys[i].padAxis < first + 4) code[keys[i].padAxis - first] = keys[i].scancode;
  if (code[0] == SDL_SCANCODE_RIGHT && code[1] == SDL_SCANCODE_LEFT && code[2] == SDL_SCANCODE_UP && code[3] == SDL_SCANCODE_DOWN) return T("Flèches");
  if (code[0] <= 0 || code[1] <= 0 || code[2] <= 0 || code[3] <= 0) return "–";
  return key_name(code[2]) + " " + key_name(code[1]) + " " + key_name(code[3]) + " " + key_name(code[0]);
}
static std::string native_name(u32 b) {
  const SDL_GamepadType type = g_pad_type;
  const bool sony = type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5;
  const bool nintendo = type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR;
  switch (b) {
  case SDL_GAMEPAD_BUTTON_START: return "Start";
  case SDL_GAMEPAD_BUTTON_BACK: return "Select";
  case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return sony ? "L1" : nintendo ? "L" : "LB";
  case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return gamecube(type) ? "Z" : sony ? "R1" : nintendo ? "R" : "RB";
  case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "L3";
  case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "R3";
  case SDL_GAMEPAD_BUTTON_MISC3: return "L";
  case SDL_GAMEPAD_BUTTON_MISC4: return "R";
  default: break;
  }
  if (b > SDL_GAMEPAD_BUTTON_NORTH) return "–";
  switch (SDL_GetGamepadButtonLabelForType(type, SDL_GamepadButton(b))) {
  case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
  case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
  case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
  case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
  case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "×";
  case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "O";
  case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return T("Carré");
  case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return T("Triangle");
  default: return std::string(1, "ABXY"[b]); // SOUTH, EAST, WEST, NORTH
  }
}
static std::string button_of(PADButton b) {
  static constexpr PADButtonMapping usual[] = { // no controller yet: Aurora's own choice for most of them
    {SDL_GAMEPAD_BUTTON_SOUTH, PAD_BUTTON_A}, {SDL_GAMEPAD_BUTTON_EAST, PAD_BUTTON_B}, {SDL_GAMEPAD_BUTTON_WEST, PAD_BUTTON_X},
    {SDL_GAMEPAD_BUTTON_NORTH, PAD_BUTTON_Y}, {SDL_GAMEPAD_BUTTON_START, PAD_BUTTON_START}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PAD_TRIGGER_Z}};
  u32 n = 0;
  const PADButtonMapping* list = PADGetButtonMappings(0, &n);
  if (!list) list = usual, n = u32(std::size(usual));
  for (u32 i = 0; i < n; ++i)
    if (list[i].padButton == b && list[i].nativeButton != PAD_NATIVE_BUTTON_INVALID) return native_name(list[i].nativeButton);
  if (b != PAD_TRIGGER_L && b != PAD_TRIGGER_R) return "–";
  const std::string left = b == PAD_TRIGGER_L ? "L" : "R"; // the analog triggers
  switch (g_pad_type) {
  case SDL_GAMEPAD_TYPE_GAMECUBE: return left;
  case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return left + "2";
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "Z" + left;
  default: return left + "T";
  }
}

static void icon(ImDrawList* d, int page, ImVec2 c, float r, ImU32 color) { // c: its middle, r: half its height
  const auto at = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };
  const float w = r * .24f;
  if (page == RESUME) d->AddTriangleFilled(at(-.7f, -.95f), at(-.7f, .95f), at(.95f, 0), color);
  if (page == IMAGE) d->AddRect(at(-1.1f, -.85f), at(1.1f, .55f), color, r * .2f, 0, w), d->AddLine(at(-.55f, .95f), at(.55f, .95f), color, w);
  if (page == SMOOTH) for (int i = 0; i < 3; ++i) d->AddRectFilled(at(-1 + i * .75f, .3f - i * .6f), at(-.5f + i * .75f, .95f), color, r * .12f);
  if (page == SOUND) { // a loudspeaker
    d->AddRectFilled(at(-1, -.35f), at(-.5f, .35f), color, r * .1f);
    const ImVec2 cone[] = {at(-.55f, -.35f), at(0, -.9f), at(0, .9f), at(-.55f, .35f)};
    d->AddConvexPolyFilled(cone, 4, color);
    for (int i = 0; i < 2; ++i) d->PathArcTo(at(.1f, 0), r * (.45f + i * .45f), -.8f, .8f), d->PathStroke(color, 0, w * .8f);
  }
  if (page == KEYS) { // a controller
    d->AddRect(at(-1.15f, -.6f), at(1.15f, .65f), color, r * .55f, 0, w * .8f);
    d->AddLine(at(-.75f, 0), at(-.2f, 0), color, w * .8f), d->AddLine(at(-.47f, -.28f), at(-.47f, .28f), color, w * .8f);
    d->AddCircleFilled(at(.3f, .18f), r * .15f, color), d->AddCircleFilled(at(.7f, -.15f), r * .15f, color);
  }
  if (page == SUCCESS) { // a cup
    d->AddRectFilled(at(-.6f, -.95f), at(.6f, .2f), color, r * .45f, ImDrawFlags_RoundCornersBottom);
    d->AddCircle(at(-.62f, -.5f), r * .34f, color, 0, w * .8f), d->AddCircle(at(.62f, -.5f), r * .34f, color, 0, w * .8f);
    d->AddRectFilled(at(-.12f, .1f), at(.12f, .75f), color), d->AddRectFilled(at(-.55f, .7f), at(.55f, .98f), color, r * .1f);
  }
  if (page == CODES) { // a star: a pentagon and its points
    ImVec2 out[5], in[5];
    for (int i = 0; i < 5; ++i) {
      const float a = float(i) * 1.256637f - 1.570796f, b = a + .628319f;
      out[i] = at(std::cos(a) * 1.1f, std::sin(a) * 1.1f + .08f), in[i] = at(std::cos(b) * .48f, std::sin(b) * .48f + .08f);
    }
    d->AddConvexPolyFilled(in, 5, color);
    for (int i = 0; i < 5; ++i) d->AddTriangleFilled(in[(i + 4) % 5], out[i], in[i], color);
  }
  if (page == RESTART) { // an arrow going round
    d->PathArcTo(c, r * .8f, -.9f, 4.1f), d->PathStroke(color, 0, w);
    d->AddTriangleFilled(at(.05f, -.85f), at(.95f, -.95f), at(.8f, -.05f), color);
  }
  if (page == QUIT) d->AddLine(at(-.7f, -.7f), at(.7f, .7f), color, w), d->AddLine(at(-.7f, .7f), at(.7f, -.7f), color, w);
}

// the disc's own picture (opening.bnr, 96x32 RGB5A3 in 4x4 tiles), four times larger so that it stays sharp
static ImTextureID banner() {
  static ImTextureID made = 0;
  static bool tried;
  if (tried) return made;
  tried = true;
  FILE* f = host_disc_path ? std::fopen(host_disc_path, "rb") : nullptr;
  if (!f) return made;
  const auto read = [&](uint32_t at, void* to, size_t n) { return !std::fseek(f, long(at), SEEK_SET) && std::fread(to, 1, n, f) == n; };
  const auto be = [](const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; };
  uint8_t h[8], b[96 * 32 * 2];
  std::vector<uint8_t> fst;
  if (read(0x424, h, 8) && be(h) < 0x7FFFFFFF && be(h + 4) >= 12 && be(h + 4) < (8u << 20)) fst.resize(be(h + 4));
  if (!fst.empty() && read(be(h), fst.data(), fst.size())) {
    const size_t n = be(&fst[8]), names = n * 12;
    fst.push_back(0);
    for (size_t i = 1; i < n && names < fst.size() - 1 && !made; ++i) {
      const uint8_t* e = &fst[i * 12];
      const size_t name = names + (be(e) & 0xFFFFFF);
      if (e[0] || name >= fst.size() || std::strcmp(reinterpret_cast<const char*>(&fst[name]), "opening.bnr")) continue;
      if (be(e + 4) > 0x7FFFFFFF - 0x20 || !read(be(e + 4) + 0x20, b, sizeof b)) break;
      std::vector<uint8_t> out(384 * 128 * 4);
      for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 384; ++x) {
          const int sx = x / 4, sy = y / 4, at = ((sy / 4 * 24 + sx / 4) * 16 + sy % 4 * 4 + sx % 4) * 2;
          const int v = b[at] << 8 | b[at + 1];
          uint8_t* o = &out[size_t(y * 384 + x) * 4];
          if (v & 0x8000) o[0] = uint8_t((v >> 10 & 31) * 255 / 31), o[1] = uint8_t((v >> 5 & 31) * 255 / 31), o[2] = uint8_t((v & 31) * 255 / 31), o[3] = 255;
          else o[0] = uint8_t((v >> 8 & 15) * 17), o[1] = uint8_t((v >> 4 & 15) * 17), o[2] = uint8_t((v & 15) * 17), o[3] = uint8_t((v >> 12 & 7) * 255 / 7);
        }
      made = aurora_imgui_add_texture(384, 128, out.data());
    }
  }
  std::fclose(f);
  return made;
}

// ---- the page of the cheat codes: those of the game, then what adds some ----
static std::string g_codes_said; // what the last action gave
static void code_pressed(int row) {
  const int codes = int(codes_list().size());
  g_codes_said.clear();
  if (row < codes) codes_toggle(size_t(row));
  else if (row == codes) { // several lines each: copied from a page, not typed
    char* text = SDL_GetClipboardText();
    const int n = text ? codes_add(text) : 0;
    SDL_free(text);
    g_codes_said = n ? T("Codes ajoutés : {0}. Activez-les dans la liste.", n) : T("Aucun code à coller : copiez d'abord un code Gecko ou Action Replay.");
  } else if (std::string path = codes_path(); !path.empty()) {
    std::string url = "file:///";
    for (char c : path) c == ' ' ? url += "%20" : url += c == '\\' ? '/' : c;
    SDL_OpenURL(url.c_str());
  }
}

// ---- what the menu is made of, in the look of Decompii. Sizes are in 640ths of the picture's height ----
struct Box { float x, y, w, h; };
struct Pen {
  ImDrawList* d;
  float u;
  ImVec2 at(float x, float y) const { return ImVec2(x * u, y * u); }
  void rect(Box b, float r, uint32_t c, float a = 1) const { d->AddRectFilled(at(b.x, b.y), at(b.x + b.w, b.y + b.h), rgb(c, a), std::min({r, b.w / 2, b.h / 2}) * u); }
  void plate(Box b, float r, ImU32 top, ImU32 bottom) const {
    const int from = d->VtxBuffer.Size;
    d->AddRectFilled(at(b.x, b.y), at(b.x + b.w, b.y + b.h), top | IM_COL32_BLACK, std::min({r, b.w / 2, b.h / 2}) * u);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(d, from, d->VtxBuffer.Size, at(b.x, b.y), at(b.x, b.y + b.h), top, bottom);
    const uint32_t alpha = top >> IM_COL32_A_SHIFT; // (the shading keeps that of each corner: whole, or 0 at its soft edge)
    for (int i = from; alpha < 255 && i < d->VtxBuffer.Size; ++i) {
      ImU32& c = d->VtxBuffer[i].col;
      c = (c & ~IM_COL32_A_MASK) | ((c >> IM_COL32_A_SHIFT) * alpha / 255) << IM_COL32_A_SHIFT;
    }
  }
  void frame(Box b, float r, float w, uint32_t c, float a) const { d->AddRect(at(b.x, b.y), at(b.x + b.w, b.y + b.h), rgb(c, a), std::min({r, b.w / 2, b.h / 2}) * u, 0, w * u); }
  void tile(Box b, float r, ImU32 top, ImU32 bottom) const { plate(b, r, top, bottom), frame(b, r, 1, kText, .13f); }
  void tile(Box b, float r) const { tile(b, r, rgb(kPlate), rgb(kPlateLow)); }
  void shadow(Box b, float r, float blur) const { // what a panel leaves in the dark around it
    for (float i = -blur / 5; i < blur; i += 1.5f) { // (from under the panel: it is a little lower)
      const float k = std::min(1 - i / blur, 1.f);
      d->AddRect(at(b.x - i, b.y + blur / 5 - i), at(b.x + b.w + i, b.y + blur / 5 + b.h + i), rgb(0, .5f * k * k), std::max(r + i, 0.f) * u, 0, 1.6f * u);
    }
  }
  void part(Box b, float done, uint32_t c, uint32_t under) const {
    rect(b, b.h / 2, under);
    if (done > 0) rect({b.x, b.y, std::max(b.h, b.w * std::min(done, 1.f)), b.h}, b.h / 2, c);
  }
  void point(float x, float y, float length, uint32_t c) const { d->AddTriangleFilled(at(x, y - 5), at(x, y + 5), at(x + length, y), rgb(c)); }
  // the cursor: a ring of two colours that turn, and its glow, a little off what it surrounds
  void ring(Box b, float r, float time) const {
    static constexpr float kOut[] = {-.6f, .4f, 2.6f, 3.6f, 5, 7, 9}; // from its edge
    constexpr int kBands = int(std::size(kOut));
    const float g = 2.5f, x0 = b.x - g, y0 = b.y - g, w = b.w + 2 * g, h = b.h + 2 * g;
    r = std::min({r, b.w / 2, b.h / 2}) + g;
    struct Point { float x, y, nx, ny; };
    static std::vector<Point> way;
    way.clear();
    const float cx[] = {x0 + w - r, x0 + w - r, x0 + r, x0 + r}, cy[] = {y0 + r, y0 + h - r, y0 + h - r, y0 + r};
    for (int q = 0; q < 4; ++q) { // a corner, then the side after it
      for (int i = 0; i <= 10; ++i) {
        const float a = (float(q - 1) + float(i) / 10) * 1.570796f, c = std::cos(a), s = std::sin(a);
        way.push_back({cx[q] + c * r, cy[q] + s * r, c, s});
      }
      const Point from = way.back(), to = {cx[(q + 1) % 4] + from.nx * r, cy[(q + 1) % 4] + from.ny * r, 0, 0};
      const int steps = int(std::hypot(to.x - from.x, to.y - from.y) / 14);
      for (int i = 1; i <= steps; ++i) {
        const float t = float(i) / float(steps + 1);
        way.push_back({from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.nx, from.ny});
      }
    }
    const int n = int(way.size());
    d->PrimReserve(n * (kBands - 1) * 6, n * kBands);
    const auto first = d->_VtxCurrentIdx;
    const ImVec2 white = d->_Data->TexUvWhitePixel;
    for (const Point& p : way) {
      const float two = .5f + .5f * std::sin(std::atan2(p.y - y0 - h / 2, p.x - x0 - w / 2) + time * 1.4f);
      for (int k = 0; k < kBands; ++k) {
        const float glow = 1 - std::max(kOut[k], 0.f) / 9;
        const ImU32 c = k == 1 || k == 2 ? mix(kCoral, kTurquoise, two) : rgb(kCoral, k ? .42f * glow * glow : 0);
        d->PrimWriteVtx(at(p.x + p.nx * kOut[k], p.y + p.ny * kOut[k]), white, c);
      }
    }
    for (int i = 0; i < n; ++i)
      for (int k = 0; k + 1 < kBands; ++k) {
        const auto a = first + i * kBands + k, e = first + (i + 1) % n * kBands + k;
        for (const auto v : {a, a + 1, e + 1, a, e + 1, e}) d->PrimWriteIdx(ImDrawIdx(v));
      }
  }
  // the ribbons that sway at the bottom of a panel
  void waves(Box b, float r, float time, uint32_t tint) const {
    constexpr float kTurn = 6.283185f;
    static constexpr float kRibbons[][4] = {{.30f, .16f, .8f, .05f}, {.20f, -.22f, 1.1f, .065f}, {.11f, .30f, 1.4f, .08f}}; // height, speed, turns, opacity
    const int columns = int(b.w / 5);
    const ImVec2 white = d->_Data->TexUvWhitePixel;
    for (const auto& [high, speed, turns, much] : kRibbons) {
      d->PrimReserve(columns * 6, (columns + 1) * 2);
      const auto first = d->_VtxCurrentIdx;
      for (int i = 0; i <= columns; ++i) {
        const float x = float(i) / float(columns), away = x * b.w, c = std::max(r - std::min(away, b.w - away), 0.f);
        const float end = b.y + b.h - r + std::sqrt(r * r - c * c);
        const float top = b.y + b.h * (1 - high - (std::sin(x * kTurn * turns + time * speed * kTurn) * .035f + std::cos(x * 9 - time * speed) * .012f));
        d->PrimWriteVtx(at(b.x + away, std::min(top, end)), white, rgb(tint, much));
        d->PrimWriteVtx(at(b.x + away, end), white, rgb(tint, much));
      }
      for (int i = 0; i < columns; ++i) {
        const auto a = first + i * 2;
        for (const auto v : {a, a + 2, a + 3, a, a + 3, a + 1}) d->PrimWriteIdx(ImDrawIdx(v));
      }
    }
  }
  float width(ImFont* f, float size, const std::string& t) const { return f->CalcTextSizeA(size * kLetters * u, FLT_MAX, 0, t.c_str()).x / u; }
  void text(ImFont* f, float size, float x, float y, ImU32 c, const std::string& t, float wrap = 0) const {
    d->AddText(f, size * kLetters * u, ImVec2(std::floor(x * u), std::floor((y - .0925f * size) * u)), c, t.c_str(), nullptr, wrap * u);
  }
  float high(ImFont* f, float size, const std::string& t, float wrap) const { return f->CalcTextSizeA(size * kLetters * u, FLT_MAX, wrap * u, t.c_str()).y / u; }
  void ends(ImFont* f, float size, float x, float y, ImU32 c, const std::string& t) const { text(f, size, x - width(f, size, t), y, c, t); }
  float fitted(ImFont* f, float size, float x, float y, ImU32 c, std::string t, float room) const { // smaller, then cut
    float w = width(f, size, t);
    if (w > room) {
      const float small = std::max(size * room / w, size * .8f);
      y += (size - small) / 2, size = small, w = width(f, size, t);
      if (w > room) {
        while (!t.empty() && width(f, size, t + "…") > room) {
          while (!t.empty() && (t.back() & 0xC0) == 0x80) t.pop_back();
          if (!t.empty()) t.pop_back();
        }
        t += "…", w = width(f, size, t);
      }
    }
    text(f, size, x, y, c, t);
    return w;
  }
};

static void draw_menu() {
  constexpr float kEdge = 12, kRound = 26, kLeft = 278, kWide = 500, kTop = 176, kFirst = 82, kAcross = kWide - 56;
  static int page, row;       // the page chosen, the setting chosen in it
  static bool inside, sure;   // in the page's settings; "quit" or "restart" asked once
  static float shown, bar_y, dim, turn, scroll, seconds, knob[kSettings]; // what slides
  static Box ring;
  static float ring_round;
  static int last;
  ImGuiIO& io = ImGui::GetIO();
  if (!g_was_open) menu_chime(), codes_load(), g_codes_said.clear();
  if (!g_was_open) page = RESUME, row = 0, inside = sure = false, shown = turn = scroll = 0, bar_y = -1, dim = 0, last = -1, ring = {};
  const float u = std::clamp(std::min(io.DisplaySize.y / 640.f, io.DisplaySize.x / 900.f), .6f, 4.f), step = std::min(io.DeltaTime, .05f);
  const float W = io.DisplaySize.x / u, H = io.DisplaySize.y / u, end = H - 52, box = end - 104; // the panels' end; the words about a setting
  const auto slide = [&](float& at, float to, float speed) { at = at < 0 || std::abs(to - at) < .4f ? to : at + (to - at) * std::min(1.f, step * speed); };
  shown += (1 - shown) * std::min(1.f, step * 16);
  seconds += step;

  const auto down = [](ImGuiKey a, ImGuiKey b, ImGuiKey c = ImGuiKey_None) {
    return ImGui::IsKeyPressed(a) || ImGui::IsKeyPressed(b) || (c != ImGuiKey_None && ImGui::IsKeyPressed(c));
  };
  const bool typing = page == SUCCESS && inside; // the fields of that page are ImGui's, moved in by itself
  if (!g_was_open) ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll); // any controller, not the first alone
  // a GameCube controller's B is on the left of its A
  const bool cube = gamecube(g_pad_type);
  const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(cube ? ImGuiKey_GamepadFaceLeft : ImGuiKey_GamepadFaceRight, false);
  const bool ok = !typing && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false));
  const int dy = typing ? 0 : down(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown) - down(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp);
  const int dx = typing ? 0 : down(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight) - down(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft);
  const bool click = ImGui::IsMouseClicked(0), moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
  const float mx = io.MousePos.x / u, my = io.MousePos.y / u;
  const auto over = [&](float x, float y, float w, float h) { return mx >= x && mx < x + w && my >= y && my < y + h; };

  const auto [rows, count] = rows_of(page);
  const auto acts = [](int p) { return p == RESUME || p == RESTART || p == QUIT; }; // at once, instead of opening beside the list
  const int codes = int(codes_list().size()) + 2;
  int pressed = -1; // a page entered, by the keyboard, the gamepad or the mouse
  if (back) {
    if (inside) inside = false;
    else if (sure) sure = false;
    else g_open = false;
  } else if (inside && rows) {
    row = (row + dy + count) % count;
    if (dx || ok) change(rows[row], dx ? dx : 1);
  } else if (inside && page == CODES) {
    row = (row + dy + codes) % codes;
    if (ok || (dx && row < codes - 2)) code_pressed(row);
  } else if (!inside) {
    if (dy) page = (page + dy + kPages) % kPages, row = 0, sure = false;
    if (ok || (dx > 0 && !acts(page))) pressed = page;
  }
  if (pressed == KEYS) pressed = -1; // to be read: nothing to choose there

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  if (!g_was_open) ImGui::SetNextWindowFocus();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
  ImGui::Begin("##menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
               ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus | // moved in by this code, not by ImGui.
               (typing ? 0 : ImGuiWindowFlags_NoNav)); // Not by its flags in io: without them it reads no controller
  ImGui::PopStyleVar(3);
  const Pen c{ImGui::GetWindowDrawList(), u};
  ImFont* regular = g_regular ? g_regular : ImGui::GetFont();
  ImFont* bold = g_bold ? g_bold : regular;
  ImFont* title = g_title ? g_title : bold;
  Box aim{};           // what the cursor surrounds
  float aim_round = 0;

  // the game, darker, as it is while its picture is being set; the panels float over it
  const float away = (1 - shown) * -60;
  slide(dim, inside && page == IMAGE ? 1.f : 60.f, 12);
  c.rect({0, 0, W, H}, 0, 0, dim / 100 * shown);
  const bool paged = !acts(page);
  const uint32_t tint = kPageColor[page];
  const auto panel = [&](Box b, ImU32 top, uint32_t bottom) {
    c.shadow(b, kRound, 18);
    c.plate(b, kRound, (top & ~IM_COL32_A_MASK) | ImU32(247 * g_alpha) << IM_COL32_A_SHIFT, rgb(bottom, .97f));
    c.waves(b, kRound, seconds, tint);
    c.frame(b, kRound, 1, kText, .15f);
  };
  if (paged) panel({kLeft + away, kEdge, kWide, end - kEdge}, mix(kPlateLow, tint, .13f), kNight);
  panel({kEdge + away, kEdge, kLeft - 2 * kEdge, end - kEdge}, rgb(kPlateLow), kInk);
  if (last != page) last = page, turn = scroll = 0;
  turn += (1 - turn) * std::min(1.f, step * 14);

  // left: the game, then the pages
  const float x = 30 + away, inner = kLeft - 60;
  std::string pause = T("Pause");
  for (char& ch : pause) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  c.text(bold, 13, x, 25, rgb(kCoral), pause);
  const float picture = inner / 3; // the banner is three times as wide as it is high
  const ImTextureID cover = banner();
  if (cover) {
    const Box b{x, 47, inner, picture};
    c.shadow(b, 12, 10);
    c.d->AddImageRounded(cover, c.at(b.x, b.y), c.at(b.x + b.w, b.y + b.h), ImVec2(0, 0), ImVec2(1, 1), rgb(kText), 12 * u);
    c.frame(b, 12, 1, kText, .2f);
    c.d->PushClipRect(c.at(kEdge + away, 0), c.at(kLeft - kEdge + away, kTop - 4), true);
    if (c.width(bold, 17, g_name) <= inner) c.text(bold, 17, x, 54 + picture + 9, rgb(kText), g_name);
    else c.text(bold, 15, x, 54 + picture + 1, rgb(kText), g_name, inner); // two lines then
    c.d->PopClipRect();
  } else {
    c.d->PushClipRect(c.at(kEdge + away, 0), c.at(kLeft - kEdge + away, kTop - 4), true);
    c.text(title, c.width(title, 24, g_name) > 2 * inner ? 17.f : 24.f, x, 50, rgb(kText), g_name, inner);
    c.d->PopClipRect();
  }
  const float tall = std::clamp((end - kTop - 138) / kPages, 40.f, 48.f), under = kTop + kPages * tall;
  const auto pill = [&](float y) { return Box{kEdge + 10 + away, y, kLeft - 2 * kEdge - 20, tall - 6}; };
  slide(bar_y, kTop + float(page) * tall, 22);
  if (inside) c.tile(pill(bar_y), 40, mix(kPlate, tint, .2f), mix(kPlateLow, tint, .2f));
  else c.tile(pill(bar_y), 40, rgb(kButton), rgb(kCoral));
  for (int p = 0; p < kPages; ++p) {
    const float y = kTop + float(p) * tall;
    if (over(0, y, kLeft, tall)) {
      if (moved && !inside && page != p) page = p, row = 0, sure = false;
      if (click) inside = false, sure = sure && page == p, page = p, pressed = p == KEYS ? -1 : p, row = 0;
    }
    const bool on = p == page && !inside;
    const float mid = y + (tall - 6) / 2;
    if (on) aim = pill(y), aim_round = (tall - 6) / 2;
    c.rect({28 + away, mid - 13, 26, 26}, 13, on ? kDark : kPageColor[p], on ? .14f : .22f);
    icon(c.d, p, c.at(41 + away, mid), 6.8f * u, rgb(on ? kDark : kPageColor[p]));
    c.fitted(bold, 17, 64 + away, mid - 9.8f, rgb(on ? kDark : p == page ? kText : kSoft),
             T(!sure || p != page ? kPageShown[p] : p == QUIT ? "Vraiment quitter ?" : "Vraiment redémarrer ?"), kLeft - 96 - (p == RESUME ? 24.f : 0.f));
    if (p == RESUME && !g_pad) c.ends(bold, 13, kLeft - 36 + away, mid - 8, rgb(on ? kDark : kMuted), "F1");
  }
  if (sure) c.text(regular, 14, x, under + 4, rgb(kAmber), T("Ce qui n'est pas sauvegardé dans le jeu sera perdu."), inner);
  else { // the game so far, where there is room
    int won = 0, all = 0;
    const bool goals = ra_progress(&won, &all) != 0;
    const float high = goals ? 116.f : 78.f;
    float y = under + 6;
    if (y + high <= end - 8) {
      c.tile({kEdge + 10 + away, y, kLeft - 2 * kEdge - 20, high}, 18);
      const auto line = [&](const std::string& what, const std::string& value) {
        c.text(regular, 15, x + 6, y + 13, rgb(kMuted), what);
        c.ends(bold, 16, x + inner - 6, y + 12, rgb(kText), value);
        y += 29;
      };
      const unsigned minutes = unsigned(g_played / 60000);
      line(T("Cette partie"), minutes < 60 ? T("{0} min", minutes) : T("{0} h {1} min", minutes / 60, minutes % 60));
      line(T("Vitesse"), T("{0} i/s", std::lround(g_rate)));
      if (goals) {
        line(T("Succès"), std::to_string(won) + " / " + std::to_string(all));
        c.part({x + 6, y + 11, inner - 12, 7}, float(won) / float(std::max(all, 1)), kAmber, kNight);
      }
    }
  }
  if (pressed == RESUME) g_open = false;
  else if ((pressed == QUIT || pressed == RESTART) && !sure) sure = true;
  else if (pressed == QUIT || pressed == RESTART) {
    g_restart = pressed == RESTART;
    std::fprintf(stderr, "dolnative: %s from the in-game menu\n", g_restart ? "restart" : "quit");
    SDL_Event quit{}; // as when the window is closed; the game menu, if it launched the game, comes back
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
  } else if (pressed >= 0) inside = true;

  // right: the page
  const float px = kLeft + 28 + away + (1 - turn) * 22, right = px + kAcross;
  g_alpha = turn;
  if (paged) {
    c.rect({px - 12, 28, 38, 38}, 19, tint, .22f);
    icon(c.d, page, c.at(px + 7, 47), 10 * u, rgb(tint));
    c.text(title, 28, px + 38, 31, rgb(kText), T(kPageShown[page]));
  }
  // the lines of the page as it was at the beginning of this image: a page just changed waits for the next one
  const bool coded = page == CODES;
  if (paged && ((rows && rows == rows_of(page).at) || coded)) {
    const bool cards = rows && rows[0] == PRESET; // the presets are three cards; the other settings one line each
    const int n = coded ? codes : count;
    const auto place = [&](int i) { return cards ? i ? 96.f + 44.f * float(i - 1) : 0.f : 44.f * float(i); };
    const float room = box - kFirst - 8, whole = place(n), most = std::max(whole - room, 0.f);
    row = std::clamp(row, 0, n - 1);
    // the chosen line stays in sight, with a part of its neighbours
    const float low = std::max(place(row + 1) + 30 - room, 0.f), top = std::max(place(row) - 30, low);
    if (float to = !row || !inside ? 0.f : std::min(std::clamp(scroll, low, top), most); std::abs(to - scroll) > .1f) slide(scroll, to, 20);
    const auto here = [&](float y) { return kFirst + y - scroll; };
    const auto over_line = [&](float x, float y, float w, float h) { return my >= kFirst && my < box - 8 && over(x, y, w, h); };
    const auto aimed = [&](Box b, float r) { // the ring stays in the list
      const float from = std::max(b.y, kFirst), to = std::min(b.y + b.h, box - 8);
      if (to > from) aim = {b.x, from, b.w, to - from}, aim_round = r;
    };
    c.d->PushClipRect(c.at(kLeft + away, kFirst - 6), c.at(kLeft + kWide + away, box - 7), true);
    if (cards) {
      static const char* kSizes[] = {"1280×960", "1920×1440", "2560×1920"};
      static const char* kForShown[] = {"Petits PC", "PC récents", "Cartes puissantes"};
      const float gap = 10, cw = (kAcross + 28 - 2 * gap) / 3, ch = 84, y = here(0);
      for (int i = 0; i < 3; ++i) {
        const Box b{px - 14 + float(i) * (cw + gap), y, cw, ch};
        const bool off = ruled(PRESET), used = !off && g_set[PRESET] == i + 1;
        if (over_line(b.x, b.y, b.w, b.h)) {
          if (moved && inside) row = 0;
          if (click && !off) inside = true, row = 0, change(PRESET, (i + 1 - g_set[PRESET] + 4) % 4);
        }
        if (used) c.tile(b, 18, rgb(kButton), rgb(kCoral));
        else c.tile(b, 18);
        if (inside && !row && std::max(g_set[PRESET] - 1, 0) == i) aimed(b, 18);
        for (int k = 0; k < 3; ++k) // one, two or three bars: what it asks of the graphics card
          c.rect({b.x + cw - 34 + float(k) * 8, b.y + 24 - float(k) * 5, 5, 6 + float(k) * 5}, 1.5f, used ? kDark : tint, k <= i ? 1 : .25f);
        std::string label = T(kPresetShown[i + 1]);
        label = label.substr(0, label.find(" ("));
        const float dull = off ? .5f : 1;
        c.fitted(bold, 17, b.x + 14, b.y + 13, rgb(used ? kDark : kText, dull), label, cw - 54);
        c.fitted(regular, 14, b.x + 14, b.y + 38, rgb(used ? kDark : kSoft, dull), kSizes[i], cw - 26);
        c.fitted(regular, 13, b.x + 14, b.y + 57, rgb(used ? kDark : kMuted, dull), T(kForShown[i]), cw - 26);
      }
    }
    for (int i = cards; i < n; ++i) {
      const float y = here(place(i)), mid = y + 19;
      if (y + 44 < kFirst - 6 || y > box) continue;
      const Box b{px - 14, y, kAcross + 28, 38};
      const bool hit = over_line(b.x, y, b.w, 44);
      if (hit && moved && inside) row = i;
      const bool on = inside && i == row;
      if (on) c.tile(b, 14, mix(kPlate, kText, .07f), mix(kPlateLow, kText, .07f)), aimed(b, 14);
      else c.tile(b, 14);
      const auto name = [&](const std::string& t, float space, uint32_t color, float a = 1) { return c.fitted(on ? bold : regular, 17, px, mid - 9, rgb(color, a), t, space); };
      const auto knobbed = [&](float a, float dull) { // a switch
        const ImU32 up = mix(kNight, kButton, a), low_ = mix(kNight, kCoral, a);
        const Box s{right - 44, mid - 12, 44, 24};
        c.plate(s, 12, (up & ~IM_COL32_A_MASK) | ImU32(255 * g_alpha * dull) << IM_COL32_A_SHIFT, low_);
        c.d->AddCircleFilled(c.at(right - 32 + a * 20, mid), 9 * u, mix(kMuted, 0xFFFFFF, a * dull));
      };
      if (coded) {
        const std::vector<Cheat>& list = codes_list();
        if (hit && click) inside = true, row = i, code_pressed(i);
        if (i >= int(list.size())) {
          name(T(i == n - 2 ? "Coller un code copié" : "Ouvrir le fichier des codes"), kAcross - 40, kText);
          c.point(right - 8, mid, 7, on ? kCoral : kMuted);
          continue;
        }
        const Cheat& code = list[size_t(i)];
        const bool off = code.why || ra_is_hardcore();
        name(code.name.empty() ? T("Sans nom") : code.name, kAcross - 70, off ? kMuted : kText, off ? .7f : 1);
        if (code.why) c.ends(regular, 15, right, mid - 8, rgb(kMuted), "–");
        else knobbed(code.on ? 1.f : 0.f, off ? .5f : 1);
        continue;
      }
      const int o = rows[i];
      const Setting& s = kList[o];
      if (hit && click) {
        inside = true, row = i;
        if (o != VOLUME) change(o, s.shown && mx < right - 150 && mx > right - 230 ? -1 : 1); // the volume's bar: below
      }
      const bool off = ruled(o);
      float used = 60; // by its value
      if (off) {
        const std::string v = T("Console d'origine");
        used = c.width(regular, 15, v);
        c.ends(regular, 15, right, mid - 8, rgb(kMuted, .7f), v);
      } else if (!s.shown) {
        float& a = knob[o];
        a += ((g_set[o] ? 1.f : 0.f) - a) * (g_was_open ? std::min(1.f, step * 18) : 1.f);
        knobbed(a, 1);
      } else if (o == VOLUME) {
        const int percent = std::atoi(kVolumeNames[g_set[o]]);
        const float w = 160, l = right - 236;
        used = 244;
        c.ends(bold, 16, right, mid - 8.5f, rgb(percent ? tint : kSoft), std::to_string(percent) + " %");
        c.part({l, mid - 4, w, 8}, float(percent) / 100, tint, kNight);
        c.d->AddCircleFilled(c.at(l + w * float(percent) / 100, mid), 8 * u, rgb(0xFFFFFF));
        if (ImGui::IsMouseDown(0) && over_line(l - 10, y, w + 20, 44)) { // the bar taken with the mouse
          const int wanted = std::clamp(int(std::lround((mx - l) / w * 10)), 0, 10);
          if (wanted * 10 != percent) change(o, wanted - percent / 10);
        }
      } else {
        const std::string v = T(s.shown[g_set[o]]);
        const float pad = on ? 18.f : 0.f;
        used = std::min(c.width(bold, 16, v), 270.f);
        c.fitted(bold, 16, right - pad - used, mid - 8.5f, rgb(g_set[o] ? tint : kSoft), v, 270);
        if (on) c.point(right - pad - used - 10, mid, -7, kCoral), c.point(right - 8, mid, 7, kCoral);
        used += 40;
      }
      const float w = name(T(s.label), kAcross - used - 16, off ? kMuted : kText, off ? .7f : 1);
      if (s.later) c.d->AddCircleFilled(c.at(px + w + 11, mid - 4), 3 * u, rgb(kAmber));
    }
    c.d->PopClipRect();
    if (most > 0) { // how far down the list is
      const float h = room - 8, bx = right + 18.5f;
      c.rect({bx, kFirst + 4, 4, h}, 2, kInk, .6f);
      c.rect({bx, kFirst + 4 + h * scroll / whole, 4, h * room / whole}, 2, tint);
    }
    if (page == SMOOTH && whole + 96 < room) { // what the rate chosen becomes
      const float y = kFirst + whole + 12;
      const std::string rate = std::to_string(std::lround(g_rate));
      c.text(title, 46, px, y, rgb(kText), rate);
      c.text(regular, 15, px + c.width(title, 46, rate) + 10, y + 25, rgb(kMuted), T("images par seconde avant la pause"));
      c.part({px, y + 66, kAcross, 8}, g_rate / std::max(60.f, float(std::atof(kTargetFpsNames[g_set[TARGET_FPS]]))), tint, kInk);
    }
    // what the chosen line does
    c.rect({px - 14, box, kAcross + 28, 90}, 18, kInk, .5f);
    c.frame({px - 14, box, kAcross + 28, 90}, 18, 1, kText, .1f);
    std::string about;
    bool later = false;
    if (coded) {
      const char* why = inside && row < int(codes_list().size()) ? codes_list()[size_t(row)].why : nullptr;
      about = ra_is_hardcore() ? T("Le mode hardcore est activé : les codes sont coupés.")
              : !g_codes_said.empty() ? g_codes_said
              : why ? T(why)
              : T("Codes Gecko ou Action Replay déchiffrés. Ceux qui modifient le programme du jeu ne marchent pas ici.");
    } else {
      const int o = rows[inside ? row : 0];
      about = o == TARGET_FPS && g_set[o] && !console_mode && redraw_absent() ? T("Ce jeu garde ici sa fréquence d'origine.") : T(kList[o].about);
      later = kList[o].later;
    }
    const float size = later && c.high(regular, 15, about, kAcross) > 50 ? 13.5f : 15.f;
    c.text(regular, size, px, box + 9, rgb(kSoft), about, kAcross);
    if (later) {
      c.d->AddCircleFilled(c.at(px + 4, box + 74), 3 * u, rgb(kAmber));
      c.text(regular, 14, px + 15, box + 65, rgb(kMuted), T("Au prochain lancement"));
    }
  } else if (page == KEYS) {
    struct Line { std::string label, key, button; };
    const std::string cross = key_of(PAD_BUTTON_UP) + " " + key_of(PAD_BUTTON_LEFT) + " " + key_of(PAD_BUTTON_DOWN) + " " + key_of(PAD_BUTTON_RIGHT);
    const auto both = [](const char* label, PADButton b) { return Line{label, key_of(b), button_of(b)}; };
    const Line lines[] = {
      both("A", PAD_BUTTON_A), both("B", PAD_BUTTON_B), both("X", PAD_BUTTON_X), both("Y", PAD_BUTTON_Y), both("L", PAD_TRIGGER_L),
      both("R", PAD_TRIGGER_R), both("Z", PAD_TRIGGER_Z), both("Start", PAD_BUTTON_START),
      {"Stick", keys_of_stick(PAD_AXIS_LEFT_X_POS), T("Stick gauche")}, {"Stick C", keys_of_stick(PAD_AXIS_RIGHT_X_POS), T("Stick droit")},
      {T("Croix"), cross, T("Croix")}, {"Menu", "F1", cube ? "Z + Start" : "Select + Start"}};
    const float keys_x = px + 170, pad_x = px + 310, line = 34;
    float y = 84;
    c.text(bold, 14, px, y, rgb(kMuted), "GameCube");
    c.text(bold, 14, keys_x, y, rgb(g_pad ? kMuted : tint), T("Clavier"));
    c.text(bold, 14, pad_x, y, rgb(g_pad ? tint : kMuted), T("Manette"));
    y += 28;
    for (const Line& l : lines) { // one line in two on a lighter band
      if ((&l - lines) % 2 == 0) c.rect({px - 14, y, kAcross + 28, line}, 12, kText, .05f);
      c.text(bold, 16, px, y + 7.5f, rgb(kText), l.label);
      c.fitted(g_pad ? regular : bold, 16, keys_x, y + 7.5f, rgb(g_pad ? kMuted : kText), l.key, 130);
      c.fitted(g_pad ? bold : regular, 16, pad_x, y + 7.5f, rgb(g_pad ? kText : kMuted), l.button, 134);
      y += line;
    }
  } else if (page == SUCCESS) {
    ImGui::SetCursorPos(c.at(px, kFirst + 6));
    ImGui::PushFont(regular);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    ImGui::BeginChild("##success", c.at(kAcross, end - kFirst - 22));
    ImGui::SetWindowFontScale(15 * kLetters * u / regular->FontSize);
    if (click && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) inside = true;
    if (typing && !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) ImGui::SetWindowFocus();
    ra_draw_menu(save_setting);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }

  // the cursor slides to its new place
  g_alpha = shown;
  if (aim.w > 0) {
    const float k = ring.w > 0 ? 1 - std::pow(.67f, step * 60) : 1;
    const auto go = [&](float& at, float to) { at += (to - at) * k; };
    go(ring.x, aim.x), go(ring.y, aim.y), go(ring.w, aim.w), go(ring.h, aim.h), go(ring_round, aim_round);
    c.ring(ring, ring_round, seconds);
  } else ring = {};

  // below: the keys
  std::vector<std::pair<std::string, std::string>> keys;
  keys.emplace_back(!g_pad ? "F1" : cube ? "Z + Start" : "Select + Start", T("Reprendre"));
  if (inside && rows) keys.emplace_back("← →", T("Changer"));
  else if (inside ? coded : page != KEYS) keys.emplace_back(g_pad ? button(SDL_GAMEPAD_BUTTON_SOUTH) : T("Entrée"), T("Choisir"));
  keys.emplace_back(g_pad ? button(SDL_GAMEPAD_BUTTON_EAST) : T("Échap"), T(inside || sure ? "Retour" : "Reprendre"));
  float all = 2, kx = kEdge + 5;
  for (const auto& [cap, says] : keys) all += c.width(bold, 13, cap) + 18 + c.width(regular, 14, says) + 26;
  const Box bar{kEdge, H - 40, all, 32};
  c.plate(bar, 16, rgb(kNight, .88f), rgb(kInk));
  c.frame(bar, 16, 1, kText, .15f);
  for (const auto& [cap, says] : keys) {
    const float w = c.width(bold, 13, cap) + 18;
    c.tile({kx, bar.y + 5, w, 22}, 11);
    c.text(bold, 13, kx + 9, bar.y + 8.5f, rgb(kText), cap);
    c.text(regular, 14, kx + w + 7, bar.y + 8, rgb(kSoft), says);
    kx += w + c.width(regular, 14, says) + 26;
  }
  g_alpha = 1;
  ImGui::End();
}

// before the game starts, while the shaders it is known to use are compiled (natives_vi.c wait_for_pipelines): left, the
// seconds it should still take (< 0: not known yet). 1: the player starts the game without waiting
extern "C" int overlay_prepare(unsigned done, unsigned total, double left) {
  ImGuiIO& io = ImGui::GetIO();
  static Uint64 since;
  static float bar;
  static bool first = true;
  if (first) first = false, since = SDL_GetTicks(), ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
  const float w = io.DisplaySize.x, h = io.DisplaySize.y;
  ImDrawList* d = ImGui::GetForegroundDrawList();
  g_alpha = 1;
  d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, rgb(kInk));
  const Uint64 shown = SDL_GetTicks() - since;
  if (shown < 400) return 0; // compiled already: over before anything is read
  const float u = std::clamp(std::min(h / 640.f, w / 900.f), .6f, 4.f);
  g_alpha = std::min(1.f, float(shown - 400) / 250.f);
  const auto text = [&](ImFont* f, float size, float y, ImU32 color, const std::string& t) {
    if (!f) f = ImGui::GetFont();
    if (f == g_regular || f == g_bold || f == g_title) size *= kLetters;
    float width = f->CalcTextSizeA(size, FLT_MAX, 0, t.c_str()).x;
    if (width > w * .9f) size *= w * .9f / width, width = w * .9f;
    d->AddText(f, size, ImVec2((w - width) / 2, y), color, t.c_str());
  };
  const float y = h * .5f - 90 * u, bw = std::min(520 * u, w * .8f), bh = 10 * u, x = (w - bw) / 2;
  text(g_title, 34 * u, y - 10 * u, rgb(kText), g_name.empty() ? "dolnative" : g_name);
  text(g_regular, 19 * u, y + 52 * u, rgb(kSoft), T("Préparation des images du jeu, pour jouer sans à-coups"));
  const float to = total ? float(done) / float(total) : 0;
  bar = std::max(bar, bar + (to - bar) * std::min(1.f, io.DeltaTime * 8));
  const float by = y + 96 * u;
  d->AddRectFilled(ImVec2(x, by), ImVec2(x + bw, by + bh), rgb(kPlateLow), bh / 2);
  if (bar * bw > bh) d->AddRectFilled(ImVec2(x, by), ImVec2(x + bar * bw, by + bh), rgb(kCoral), bh / 2);
  const int percent = int(to * 100);
  text(g_bold, 18 * u, by + 24 * u, rgb(kText),
       left < 0 ? T("{0} %", percent)
       : left < 60 ? T("{0} % · environ {1} s", percent, std::max(5, int(std::ceil(left / 5)) * 5))
                   : T("{0} % · environ {1} min", percent, int(std::ceil(left / 60))));
  text(g_regular, 16 * u, by + 58 * u, rgb(kMuted), T("Au premier lancement seulement : les suivants seront bien plus rapides."));
  text(g_regular, 16 * u, h - 44 * u, rgb(kSoft),
       T("{0} : jouer tout de suite, avec des à-coups au début", g_pad ? button(SDL_GAMEPAD_BUTTON_SOUTH) : T("Entrée")));
  g_alpha = 1;
  if (shown < 1200) return 0; // the press that chose the game in the menu
  return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false);
}

extern "C" void overlay_draw(void) {
  check_batteries();
  const bool away = g_set[QUIET_AWAY] && g_window && !(SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
  host_volume(away ? 0.f : float(std::atoi(kVolumeNames[g_set[VOLUME]])) / 100);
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
  static Uint64 then;
  const Uint64 now = SDL_GetTicks();
  if (!g_open && !g_was_open) g_played += std::min<Uint64>(now - then, 1000), g_rate = io.Framerate;
  then = now;
  if (!g_open) {
    g_was_open = false;
    return;
  }
  draw_menu();
  if (!g_open) ++g_turns;
  g_was_open = g_open;
}
