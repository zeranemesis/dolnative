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
static float g_rate;        // images a second, just before the menu was opened
static Uint64 g_played;     // milliseconds played since the game started, the menu apart
static ImFont *g_regular, *g_bold, *g_title; // the menu's, larger than the messages'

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
enum { PRESET, SCALE, ASPECT, SIDES, FILTER, FULLSCREEN, MSAA, ANISOTROPY, CONSOLE, TARGET_FPS, VSYNC, PAL60, FPS, BACKEND, VOLUME, QUIET_AWAY, kSettings };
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
  listed("side_fill", "Côtés des scènes en 4:3", kSidesNames, kSidesShown, false, "En 16:9, ce qui entoure une scène qui ne peut pas être élargie."),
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
static void apply(int o) {
  const int v = g_set[o];
  if (o == SCALE) VISetFrameBufferScale(v == 4 ? 0.f : float(v + 1)); // 0: the window's pixels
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
  g_set[PRESET] = preset_of();
  g_fps = g_set[FPS] != 0;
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
void popup(std::string title, std::string text); // achievements.cpp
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
// the game menu's colours (menu/look.hpp)
enum : uint32_t { kInk = 0x0C0E1A, kPanel = 0x1A1D31, kSilver = 0xF1F4FA, kDark = 0x23244A, kAzure = 0x27A9F0, kText = 0xFFFFFF, kSoft = 0xD5D9EA,
                  kMuted = 0x9FA5C2, kReady = 0x4FD1A5, kTodo = 0xF5B041, kViolet = 0x8B7BFF, kRed = 0xFF7A7A, kPink = 0xFF8AC4, kTeal = 0x5AD7E0,
                  kGold = 0xFFD36B, kOrange = 0xFF9F6B };
// the same menu, in the same order, is in the launchers of the other consoles, which have more pages
enum { RESUME, IMAGE, SMOOTH, SOUND, KEYS, CODES, SUCCESS, RESTART, QUIT, kPages };
static const char* kPageShown[] = {"Reprendre", "Affichage", "Fluidité", "Son", "Commandes", "Codes", "Succès", "Redémarrer", "Quitter le jeu"};
static constexpr uint32_t kPageColor[] = {kReady, kAzure, kViolet, kPink, kTeal, kGold, kTodo, kOrange, kRed};
static constexpr int kImageRows[] = {PRESET, SCALE, ASPECT, SIDES, FILTER, FULLSCREEN, MSAA, ANISOTROPY, CONSOLE};
static constexpr int kSmoothRows[] = {TARGET_FPS, VSYNC, PAL60, FPS, BACKEND};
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
  if (page == CODES) { // < / >
    const ImVec2 l[] = {at(-.55f, -.6f), at(-1.1f, 0), at(-.55f, .6f)}, g[] = {at(.55f, -.6f), at(1.1f, 0), at(.55f, .6f)};
    d->AddPolyline(l, 3, color, 0, w), d->AddPolyline(g, 3, color, 0, w), d->AddLine(at(.22f, -.8f), at(-.22f, .8f), color, w);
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

static void draw_menu() {
  static int page, row;       // the page chosen, the setting chosen in it
  static bool inside, sure;   // in the page's settings; "quit" asked once
  static float shown, bar_y, row_y, dim, turn, knob[kSettings]; // what slides
  static int last;
  ImGuiIO& io = ImGui::GetIO();
  static int codes_top; // the first code in sight
  if (!g_was_open) menu_chime(), codes_load(), g_codes_said.clear();
  if (!g_was_open) page = RESUME, row = 0, inside = sure = false, shown = turn = 0, bar_y = row_y = -1, dim = 0, last = -1;
  const float u = std::clamp(std::min(io.DisplaySize.y / 640.f, io.DisplaySize.x / 900.f), .6f, 4.f), step = std::min(io.DeltaTime, .05f);
  const auto slide = [&](float& at, float to, float speed) { at = at < 0 || std::abs(to - at) < .5f ? to : at + (to - at) * std::min(1.f, step * speed); };
  shown += (1 - shown) * std::min(1.f, step * 16);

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
  const auto over = [&](float x, float y, float w, float h) { return io.MousePos.x >= x && io.MousePos.x < x + w && io.MousePos.y >= y && io.MousePos.y < y + h; };

  const auto [rows, count] = rows_of(page);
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
    if (dy) page = (page + dy + kPages) % kPages, row = 0, row_y = -1, sure = false;
    if (ok || (dx > 0 && page != RESUME && page != RESTART && page != QUIT)) pressed = page;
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
  const float left = 278 * u, wide = 500 * u;
  const bool paged = page != RESUME && page != RESTART && page != QUIT;
  d->AddRectFilled(ImVec2(0, 0), ImVec2(left + away, H), rgb(kInk, .95f));
  if (paged) d->AddRectFilled(ImVec2(left + away, 0), ImVec2(left + wide + away, H), rgb(kPanel, .95f));
  const float edge = (paged ? left + wide : left) + away;
  d->AddRectFilledMultiColor(ImVec2(edge, 0), ImVec2(edge + 26 * u, H), rgb(0, .45f), rgb(0, 0), rgb(0, 0), rgb(0, .45f));
  d->AddRectFilledMultiColor(ImVec2(away, 0), ImVec2(left + away, 150 * u), rgb(0x4B3FC4, .85f), rgb(0x27A9F0, .45f), rgb(kInk, 0), rgb(kInk, 0));
  if (last != page) last = page, turn = 0;
  turn += (1 - turn) * std::min(1.f, step * 14);

  // left: the game, then the pages
  const float x = 24 * u + away;
  text(bold, 14, x, 16 * u, rgb(0xBFE6FF), T("Pause"));
  const float inner = left - 48 * u, picture = inner / 3; // the banner is three times as wide as it is high
  const ImTextureID cover = banner();
  if (cover) {
    d->AddRectFilled(ImVec2(x - 3 * u, 39 * u), ImVec2(x + inner + 3 * u, 45 * u + picture), rgb(kText, .16f), 9 * u);
    d->AddImageRounded(cover, ImVec2(x, 42 * u), ImVec2(x + inner, 42 * u + picture), ImVec2(0, 0), ImVec2(1, 1), rgb(kText), 7 * u);
  }
  const float named = cover ? 52 * u + picture : 46 * u;
  const float large = cover || width(title, 24, g_name) > inner ? 17.f : 24.f; // two lines then
  const float top = 172 * u, tall = std::clamp((H - foot - top - 130 * u) / kPages, 37 * u, 48 * u); // the pages, then the game so far
  d->PushClipRect(ImVec2(away, 0), ImVec2(left + away - 12 * u, top - 4 * u), true);
  text(title, large, x, named, rgb(kText), g_name, inner);
  d->PopClipRect();
  slide(bar_y, top + page * tall, 22);
  d->AddRectFilled(ImVec2(12 * u + away, bar_y), ImVec2(left - 12 * u + away, bar_y + tall - 6 * u), inside ? rgb(0x34395F) : rgb(kSilver), 9 * u);
  if (inside) d->AddRectFilled(ImVec2(12 * u + away, bar_y + 9 * u), ImVec2(16 * u + away, bar_y + tall - 15 * u), rgb(kAzure), 2 * u);
  for (int p = 0; p < kPages; ++p) {
    const float y = top + p * tall;
    if (over(0, y, left, tall)) {
      if (moved && !inside && page != p) page = p, row = 0, row_y = -1, sure = false;
      if (click) pressed = -1, inside = false, sure = sure && page == p, page = p, pressed = p == KEYS ? -1 : p, row = 0, row_y = -1;
    }
    const bool on = p == page && !inside;
    const float mid = y + (tall - 6 * u) / 2;
    d->AddRectFilled(ImVec2(22 * u + away, mid - 14 * u), ImVec2(50 * u + away, mid + 14 * u), rgb(kPageColor[p], on || p == page ? 1.f : .22f), 8 * u);
    icon(d, p, ImVec2(36 * u + away, mid), 7.5f * u, on || p == page ? rgb(kInk) : rgb(kPageColor[p]));
    text(bold, 18, 62 * u + away, mid - 12 * u, rgb(on ? kDark : p == page ? kText : kSoft), T(!sure || p != page ? kPageShown[p] : p == QUIT ? "Vraiment quitter ?" : "Vraiment redémarrer ?"));
    if (p == RESUME && !g_pad) text(bold, 14, left - 24 * u + away - width(bold, 14, "F1"), mid - 10 * u, rgb(on ? kDark : kMuted), "F1");
  }
  if (sure) text(regular, 15, x, top + kPages * tall + 10 * u, rgb(kTodo), T("Ce qui n'est pas sauvegardé dans le jeu sera perdu."), left - 48 * u);
  else if (float y = top + kPages * tall + 4 * u; y + 82 * u <= H - foot) { // the game so far
    int won = 0, all = 0;
    const bool goals = ra_progress(&won, &all) != 0 && y + 122 * u <= H - foot;
    d->AddRectFilled(ImVec2(12 * u + away, y), ImVec2(left - 12 * u + away, y + (goals ? 122 : 82) * u), rgb(0x1A1D31, .9f), 10 * u);
    const auto line = [&](const std::string& what, const std::string& value) {
      y += 14 * u;
      text(regular, 15, x, y, rgb(kMuted), what);
      text(bold, 16, x + inner - width(bold, 16, value), y - u, rgb(kText), value);
      y += 18 * u;
    };
    const unsigned minutes = unsigned(g_played / 60000);
    line(T("Cette partie"), minutes < 60 ? T("{0} min", minutes) : T("{0} h {1} min", minutes / 60, minutes % 60));
    line(T("Vitesse"), T("{0} i/s", std::lround(g_rate)));
    if (goals) {
      line(T("Succès"), std::to_string(won) + " / " + std::to_string(all));
      d->AddRectFilled(ImVec2(x, y + 5 * u), ImVec2(x + inner, y + 11 * u), rgb(0x34395F), 3 * u);
      if (won) d->AddRectFilled(ImVec2(x, y + 5 * u), ImVec2(x + std::max(6 * u, inner * won / all), y + 11 * u), rgb(kTodo), 3 * u);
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
  const float px = left + 28 * u + away + (1 - turn) * 22 * u, pw = wide - 56 * u;
  g_alpha = turn;
  if (paged) {
    const uint32_t tint = kPageColor[page];
    d->AddRectFilledMultiColor(ImVec2(left + away, 0), ImVec2(left + wide + away, 78 * u), rgb(tint, .32f), rgb(tint, .06f), rgb(tint, 0), rgb(tint, 0));
    text(title, 28, px, 18 * u, rgb(kText), T(kPageShown[page]));
    d->AddRectFilled(ImVec2(px, 59 * u), ImVec2(px + 48 * u, 63 * u), rgb(tint), 2 * u);
  }
  // the rows of the page as it was at the beginning of this image: a page just changed waits for the next one
  if (rows && paged && rows == rows_of(page).at) {
    // the presets are three cards; the other settings one line each
    const bool cards = rows[0] == PRESET;
    const float line = (cards ? 39 : 44) * u, deck = cards ? 96 * u : line, first = 76 * u + deck - line;
    if (inside && !(cards && !row)) slide(row_y, first + row * line, 24);
    else row_y = -1;
    if (cards) {
      static const char* kSizes[] = {"1280×960", "1920×1440", "2560×1920"};
      static const char* kForShown[] = {"Petits PC", "PC récents", "Cartes puissantes"};
      const float gap = 10 * u, cw = (pw + 20 * u - 2 * gap) / 3, cy = 76 * u, ch = 86 * u;
      for (int i = 0; i < 3; ++i) {
        const float cx = px - 10 * u + i * (cw + gap);
        const bool used = !ruled(PRESET) && g_set[PRESET] == i + 1, lit = inside && !row;
        if (over(cx, cy, cw, ch)) {
          if (moved && inside) row = 0;
          if (click && !ruled(PRESET)) inside = true, row = 0, change(PRESET, (i + 1 - g_set[PRESET] + 4) % 4);
        }
        const int from = d->VtxBuffer.Size;
        d->AddRectFilled(ImVec2(cx, cy), ImVec2(cx + cw, cy + ch), rgb(used ? kText : 0x272B47), 10 * u);
        if (used) ImGui::ShadeVertsLinearColorGradientKeepAlpha(d, from, d->VtxBuffer.Size, ImVec2(cx, cy), ImVec2(cx + cw * .6f, cy + ch), rgb(0x2FB4F8), rgb(0x6A55E8));
        if (lit) d->AddRect(ImVec2(cx - u, cy - u), ImVec2(cx + cw + u, cy + ch + u), rgb(kSilver, used ? 1 : .25f), 11 * u, 0, (used ? 3 : 1.5f) * u);
        for (int b = 0; b < 3; ++b) // one, two or three bars: what it asks of the graphics card
          d->AddRectFilled(ImVec2(cx + cw - (34 - b * 8) * u, cy + (24 - b * 5) * u), ImVec2(cx + cw - (29 - b * 8) * u, cy + 30 * u),
                           rgb(kText, b <= i ? (used ? 1 : .75f) : .2f), 1.5f * u);
        std::string label = T(kPresetShown[i + 1]);
        label = label.substr(0, label.find(" ("));
        text(bold, 17, cx + 12 * u, cy + 12 * u, rgb(kText, ruled(PRESET) ? .5f : 1), label);
        text(regular, 14, cx + 12 * u, cy + 38 * u, rgb(used ? kText : kSoft, ruled(PRESET) ? .5f : 1), kSizes[i]);
        text(regular, 13, cx + 12 * u, cy + 58 * u, rgb(used ? 0xE3E8FF : kMuted), T(kForShown[i]));
      }
    }
    bool later = false;
    if (row_y >= 0) {
      d->AddRectFilled(ImVec2(px - 14 * u, row_y), ImVec2(px + pw + 14 * u, row_y + line - 4 * u), rgb(kSilver), 8 * u);
    }
    for (int i = cards; i < count; ++i) {
      const int o = rows[i];
      const Setting& s = kList[o];
      const float y = first + i * line, right = px + pw;
      if (over(px - 14 * u, y, pw + 28 * u, line)) {
        if (moved && inside) row = i;
        if (click && o == VOLUME) inside = true, row = i; // its bar: below
        else if (click) inside = true, row = i, change(o, s.shown && io.MousePos.x < right - 150 * u && io.MousePos.x > right - 230 * u ? -1 : 1);
      }
      const bool on = inside && i == row, off = ruled(o);
      const ImU32 color = rgb(off ? kMuted : on ? kDark : kText, off ? .55f : 1);
      text(on ? bold : regular, 17, px, y + 8 * u, color, T(s.label));
      if (s.later) d->AddCircleFilled(ImVec2(px + width(on ? bold : regular, 17, T(s.label)) + 11 * u, y + 13 * u), 3 * u, rgb(kTodo)), later = true;
      if (off) {
        const std::string v = T("Console d'origine");
        text(regular, 15, right - width(regular, 15, v), y + 9 * u, color, v);
      } else if (!s.shown) { // a switch
        float& a = knob[o];
        a += ((g_set[o] ? 1.f : 0.f) - a) * (g_was_open ? std::min(1.f, step * 18) : 1.f);
        const float h = 22 * u, w = 42 * u, sy = y + 9 * u;
        d->AddRectFilled(ImVec2(right - w, sy), ImVec2(right, sy + h), mix(on ? 0xA9AEC8 : 0x454A70, kReady, a), h / 2);
        d->AddCircleFilled(ImVec2(right - w + h / 2 + a * (w - h), sy + h / 2), h / 2 - 3 * u, rgb(kText));
      } else if (o == VOLUME) {
        const int percent = std::atoi(kVolumeNames[g_set[o]]);
        const std::string v = std::to_string(percent) + " %";
        const float w = 170 * u, l = right - w - 62 * u, m = y + line / 2 - 2 * u;
        text(bold, 16, right - width(bold, 16, v), y + 9 * u, rgb(on ? kDark : percent ? kPink : kSoft), v);
        d->AddRectFilled(ImVec2(l, m - 4 * u), ImVec2(l + w, m + 4 * u), rgb(on ? 0xC3C8DE : 0x34395F), 4 * u);
        if (percent) d->AddRectFilled(ImVec2(l, m - 4 * u), ImVec2(l + w * percent / 100, m + 4 * u), rgb(kPink), 4 * u);
        d->AddCircleFilled(ImVec2(l + w * percent / 100, m), 8 * u, rgb(on ? kDark : kText));
        if (ImGui::IsMouseDown(0) && over(l - 10 * u, y, w + 20 * u, line)) { // the bar taken with the mouse
          const int wanted = std::clamp(int(std::lround((io.MousePos.x - l) / w * 10)), 0, 10);
          if (wanted * 10 != percent) change(o, wanted - percent / 10);
        }
      } else {
        const std::string v = T(s.shown[g_set[o]]);
        const float pad = on ? 18 * u : 0, vw = width(bold, 16, v);
        text(bold, 16, right - pad - vw, y + 9 * u, rgb(on ? kDark : g_set[o] ? kAzure : kSoft), v);
        if (on) {
          const float m = y + line / 2 - 2 * u, l = right - pad - vw - 10 * u, r = right - 8 * u;
          d->AddTriangleFilled(ImVec2(l, m - 5 * u), ImVec2(l, m + 5 * u), ImVec2(l - 7 * u, m), rgb(kAzure));
          d->AddTriangleFilled(ImVec2(r, m - 5 * u), ImVec2(r, m + 5 * u), ImVec2(r + 7 * u, m), rgb(kAzure));
        }
      }
    }
    // what the chosen setting does
    const float box = std::max(first + count * line + 6 * u, H - foot - 104 * u);
    float y = box + 11 * u;
    d->AddRectFilled(ImVec2(px - 14 * u, box), ImVec2(px + pw + 14 * u, H - foot - 12 * u), rgb(kInk, .55f), 10 * u);
    d->AddRectFilled(ImVec2(px - 14 * u, box + 10 * u), ImVec2(px - 11 * u, H - foot - 22 * u), rgb(kPageColor[page]), 2 * u);
    const int o = rows[inside ? row : 0];
    const std::string about = o == TARGET_FPS && g_set[o] && !console_mode && redraw_absent() ? T("Ce jeu garde ici sa fréquence d'origine.") : T(kList[o].about);
    text(regular, 15, px, y, rgb(kSoft), about, pw);
    y += regular->CalcTextSizeA(15 * u, FLT_MAX, pw, about.c_str()).y + 10 * u;
    if (later) {
      d->AddCircleFilled(ImVec2(px + 4 * u, y + 9 * u), 3 * u, rgb(kTodo));
      text(regular, 14, px + 15 * u, y, rgb(kMuted), T("Au prochain lancement"));
    }
    if (page == SMOOTH) { // what the rate chosen becomes
      const float top_y = first + count * line + 14 * u, base = top_y + 74 * u;
      const std::string rate = std::to_string(std::lround(g_rate));
      text(title, 46, px, top_y, rgb(kText), rate);
      text(regular, 15, px + width(title, 46, rate) + 10 * u, top_y + 26 * u, rgb(kMuted), T("images par seconde avant la pause"));
      const float most = std::max(60.f, float(std::atof(kTargetFpsNames[g_set[TARGET_FPS]])));
      d->AddRectFilled(ImVec2(px, base - 8 * u), ImVec2(px + pw, base), rgb(0x34395F), 4 * u);
      d->AddRectFilled(ImVec2(px, base - 8 * u), ImVec2(px + pw * std::clamp(g_rate / most, .02f, 1.f), base), rgb(kViolet), 4 * u);
    }
  } else if (page == CODES) {
    const std::vector<Cheat>& list = codes_list();
    const float line = 40 * u, first = 78 * u, box = H - foot - 104 * u;
    const int fit = std::max(1, int((box - first - 6 * u) / line));
    row = std::clamp(row, 0, codes - 1);
    codes_top = std::clamp(codes_top, std::max(0, inside ? row - fit + 1 : 0), std::max(0, inside ? std::min(row, codes - fit) : 0));
    const int most = std::min(codes, codes_top + fit);
    for (int i = codes_top; i < most; ++i) {
      const float y = first + (i - codes_top) * line, right = px + pw;
      if (over(px - 14 * u, y, pw + 28 * u, line)) {
        if (moved && inside) row = i;
        if (click) inside = true, row = i, code_pressed(i);
      }
      const bool on = inside && i == row;
      if (on) d->AddRectFilled(ImVec2(px - 14 * u, y), ImVec2(px + pw + 14 * u, y + line - 4 * u), rgb(kSilver), 8 * u);
      if (i >= int(list.size())) {
        text(on ? bold : regular, 17, px, y + 6 * u, rgb(on ? kDark : kGold), T(i == codes - 2 ? "Coller un code copié" : "Ouvrir le fichier des codes"));
        continue;
      }
      const Cheat& c = list[size_t(i)];
      const bool off = c.why || ra_is_hardcore();
      d->PushClipRect(ImVec2(px, y), ImVec2(right - 54 * u, y + line), true);
      text(on ? bold : regular, 17, px, y + 6 * u, rgb(off ? kMuted : on ? kDark : kText, off ? .7f : 1), c.name.empty() ? T("Sans nom") : c.name);
      d->PopClipRect();
      if (c.why) { text(regular, 15, right - width(regular, 15, "–"), y + 7 * u, rgb(kMuted), "–"); continue; }
      const float h = 22 * u, w = 42 * u, sy = y + 7 * u, a = c.on ? 1.f : 0.f;
      d->AddRectFilled(ImVec2(right - w, sy), ImVec2(right, sy + h), rgb(c.on ? kGold : on ? 0xA9AEC8 : 0x454A70, off ? .5f : 1), h / 2);
      d->AddCircleFilled(ImVec2(right - w + h / 2 + a * (w - h), sy + h / 2), h / 2 - 3 * u, rgb(kText));
    }
    if (codes > fit) { // where the list is
      const float all = fit * line, bar = all * fit / codes;
      d->AddRectFilled(ImVec2(px + pw + 18 * u, first), ImVec2(px + pw + 21 * u, first + all), rgb(0x34395F), 2 * u);
      d->AddRectFilled(ImVec2(px + pw + 18 * u, first + all * codes_top / codes), ImVec2(px + pw + 21 * u, first + all * codes_top / codes + bar), rgb(kGold), 2 * u);
    }
    d->AddRectFilled(ImVec2(px - 14 * u, box), ImVec2(px + pw + 14 * u, H - foot - 12 * u), rgb(kInk, .55f), 10 * u);
    d->AddRectFilled(ImVec2(px - 14 * u, box + 10 * u), ImVec2(px - 11 * u, H - foot - 22 * u), rgb(kGold), 2 * u);
    const std::string about = ra_is_hardcore() ? T("Le mode hardcore est activé : les codes sont coupés.")
                              : !g_codes_said.empty() ? g_codes_said
                              : inside && row < int(list.size()) && list[size_t(row)].why ? T(list[size_t(row)].why)
                              : T("Codes Gecko ou Action Replay déchiffrés. Ceux qui modifient le programme du jeu ne marchent pas ici.");
    text(regular, 15, px, box + 11 * u, rgb(kSoft), about, pw);
  } else if (page == KEYS) {
    struct Line { std::string label, key, button; };
    const std::string cross = key_of(PAD_BUTTON_UP) + " " + key_of(PAD_BUTTON_LEFT) + " " + key_of(PAD_BUTTON_DOWN) + " " + key_of(PAD_BUTTON_RIGHT);
    const auto both = [](const char* label, PADButton b) { return Line{label, key_of(b), button_of(b)}; };
    const Line lines[] = {
      both("A", PAD_BUTTON_A), both("B", PAD_BUTTON_B), both("X", PAD_BUTTON_X), both("Y", PAD_BUTTON_Y), both("L", PAD_TRIGGER_L),
      both("R", PAD_TRIGGER_R), both("Z", PAD_TRIGGER_Z), both("Start", PAD_BUTTON_START),
      {"Stick", keys_of_stick(PAD_AXIS_LEFT_X_POS), T("Stick gauche")}, {"Stick C", keys_of_stick(PAD_AXIS_RIGHT_X_POS), T("Stick droit")},
      {T("Croix"), cross, T("Croix")}, {"Menu", "F1", cube ? "Z + Start" : "Select + Start"}};
    const float keys_x = px + 170 * u, pad_x = px + 310 * u, line = 34 * u;
    float y = 78 * u;
    text(bold, 14, px, y, rgb(kMuted), "GameCube");
    text(bold, 14, keys_x, y, rgb(g_pad ? kMuted : kTeal), T("Clavier"));
    text(bold, 14, pad_x, y, rgb(g_pad ? kTeal : kMuted), T("Manette"));
    y += 26 * u;
    for (const Line& l : lines) { // one line in two on a lighter band
      if ((&l - lines) % 2 == 0) d->AddRectFilled(ImVec2(px - 14 * u, y), ImVec2(px + pw + 14 * u, y + line), rgb(kText, .04f), 6 * u);
      text(bold, 16, px, y + 6 * u, rgb(kText), l.label);
      text(g_pad ? regular : bold, 16, keys_x, y + 6 * u, rgb(g_pad ? kMuted : kText), l.key);
      text(g_pad ? bold : regular, 16, pad_x, y + 6 * u, rgb(g_pad ? kText : kMuted), l.button);
      y += line;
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

  g_alpha = 1;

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
  key(!g_pad ? "F1" : cube ? "Z + Start" : "Select + Start", T("Reprendre"));
  if (inside && rows) key("← →", T("Changer"));
  else if (inside ? page == CODES : page != KEYS) key(g_pad ? button(SDL_GAMEPAD_BUTTON_SOUTH) : T("Entrée"), T("Choisir"));
  key(g_pad ? button(SDL_GAMEPAD_BUTTON_EAST) : T("Échap"), T(inside || sure ? "Retour" : "Reprendre"));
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
    float width = f->CalcTextSizeA(size, FLT_MAX, 0, t.c_str()).x;
    if (width > w * .9f) size *= w * .9f / width, width = w * .9f;
    d->AddText(f, size, ImVec2((w - width) / 2, y), color, t.c_str());
  };
  const float y = h * .5f - 90 * u, bw = std::min(520 * u, w * .8f), bh = 10 * u, x = (w - bw) / 2;
  text(g_title, 34 * u, y, rgb(kText), g_name.empty() ? "dolnative" : g_name);
  text(g_regular, 19 * u, y + 52 * u, rgb(kSoft), T("Préparation des images du jeu, pour jouer sans à-coups"));
  const float to = total ? float(done) / float(total) : 0;
  bar = std::max(bar, bar + (to - bar) * std::min(1.f, io.DeltaTime * 8));
  const float by = y + 96 * u;
  d->AddRectFilled(ImVec2(x, by), ImVec2(x + bw, by + bh), rgb(kPanel), bh / 2);
  if (bar * bw > bh) d->AddRectFilled(ImVec2(x, by), ImVec2(x + bar * bw, by + bh), rgb(kAzure), bh / 2);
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
