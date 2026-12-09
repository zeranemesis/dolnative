// The in-game menu (F1): the game paused, the display settings changed at once, the image rate shown,
// back to the game menu. Drawn with Aurora's ImGui over the game's last image.
// The settings are kept in %LOCALAPPDATA%\dolnative\menu.json, as the game menu (menu/) keeps them.
#define _CRT_SECURE_NO_WARNINGS
#include <imgui.h>
#include <SDL3/SDL.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

extern "C" {
void ra_draw_popups(void); // achievements.cpp
void ra_draw_menu(void (*save_setting)(const char*, const char*));
void VISetFrameBufferScale(float scale);
void vi_set_aspect(int mode); // natives_vi.c: 4:3, or widescreen with the HUD at the edges
void aurora_enable_vsync(bool enabled);
}

static bool g_open, g_was_open, g_fps, g_fullscreen, g_vsync;
static SDL_Window* g_window;
static int g_scale, g_aspect, g_msaa, g_aniso; // indexes into the lists below

static const char* kScaleNames[] = {"1", "2", "3", "4", "window"};
static const char* kScaleShown[] = {"Console 640×480", "2× (1280×960)", "3× (1920×1440)", "4× (2560×1920)", "Taille de la fenêtre"};
static const char* kAspectNames[] = {"fit", "wide-hud"};
static const char* kAspectShown[] = {"4:3 (console)", "16:9 adaptatif"};
static const char* kMsaaNames[] = {"1", "2", "4", "8"};
static const char* kMsaaShown[] = {"Désactivé", "2×", "4×", "8×"};
static const char* kAnisoNames[] = {"1", "2", "4", "8", "16"};
static const char* kAnisoShown[] = {"Désactivé", "2×", "4×", "8×", "16×"};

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

static void apply_scale() { VISetFrameBufferScale(g_scale == 4 ? 0.f : float(g_scale + 1)); } // 0: the window's pixels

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
    // Latin-1, the dashes, quotes and ellipsis (U+2010-2030), the check mark (achievements)
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2010, 0x2030, 0x2713, 0x2713, 0};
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
  ImGui::StyleColorsDark();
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
  g_scale = index_of(kScaleNames, std::getenv("DOLN_SCALE"));
  const char* aspect = std::getenv("DOLN_ASPECT");
  g_aspect = aspect && !std::strcmp(aspect, "wide") ? 1 : index_of(kAspectNames, aspect); // "wide": the old HUD-centred one
  g_msaa = index_of(kMsaaNames, std::getenv("DOLN_MSAA"));
  g_aniso = index_of(kAnisoNames, std::getenv("DOLN_ANISOTROPY"));
  g_fullscreen = std::getenv("DOLN_FULLSCREEN") && std::atoi(std::getenv("DOLN_FULLSCREEN"));
  g_fps = std::getenv("DOLN_FPS") && std::atoi(std::getenv("DOLN_FPS"));
  g_vsync = std::getenv("DOLN_VSYNC") && std::atoi(std::getenv("DOLN_VSYNC"));
}

// a window event: 1 when it opened or closed the menu (F1)
extern "C" int overlay_event(const SDL_Event* e) {
  bool was = g_open;
  if (e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_F1 && !e->key.repeat) g_open = !g_open;
  if (g_open && e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_ESCAPE) g_open = false;
  if (was != g_open) std::fprintf(stderr, "dolnative: in-game menu %s\n", g_open ? "opened" : "closed");
  return was != g_open;
}
extern "C" int overlay_is_open(void) { return g_open; }

// a choice among N: a slider showing the value's name, changed with ←→ (keyboard, gamepad) or the mouse
template <size_t N>
static bool combo(const char* label, int& value, const char* const (&shown)[N]) {
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 13);
  bool changed = ImGui::SliderInt(label, &value, 0, int(N) - 1, shown[value], ImGuiSliderFlags_NoInput);
  if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) { // ImGui wants the slider activated first: not here
    const int step = ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) ? 1
                   : ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) ? -1 : 0;
    if (step) value = (value + step + int(N)) % int(N), changed = true;
  }
  return changed;
}

// between Aurora's begin and end of a frame
extern "C" void overlay_draw(void) {
  ImGuiIO& io = ImGui::GetIO();
  ra_draw_popups();
  if (g_fps && !g_open) {
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 10, 10), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##fps", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                 ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::Text("%.0f i/s", io.Framerate);
    ImGui::End();
  }
  if (!g_open) {
    g_was_open = false;
    return;
  }
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  if (!g_was_open) ImGui::SetNextWindowFocus(); // the keyboard and the gamepad move in it at once
  ImGui::Begin("Pause", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
               ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
  if (!g_was_open) ImGui::SetKeyboardFocusHere(); // the first button chosen, for the keyboard and the gamepad
  if (ImGui::Button("Reprendre la partie (F1)", ImVec2(ImGui::GetContentRegionAvail().x, 0))) g_open = false;
  ImGui::SeparatorText("Affichage");
  if (combo("Résolution du rendu", g_scale, kScaleShown)) apply_scale(), save_setting("scale", kScaleNames[g_scale]);
  if (combo("Format de l'image", g_aspect, kAspectShown))
    vi_set_aspect(g_aspect), save_setting("aspect", kAspectNames[g_aspect]);
  if (ImGui::Checkbox("Plein écran", &g_fullscreen)) {
    if (g_window) SDL_SetWindowFullscreen(g_window, g_fullscreen);
    save_setting("fullscreen", g_fullscreen ? "1" : "0");
  }
  if (ImGui::Checkbox("Synchronisation verticale (VSync)", &g_vsync))
    aurora_enable_vsync(g_vsync), save_setting("vsync", g_vsync ? "1" : "0");
  if (ImGui::Checkbox("Images par seconde", &g_fps)) save_setting("fps", g_fps ? "1" : "0");
  ImGui::SeparatorText("Au prochain lancement");
  if (combo("Anticrénelage (MSAA)", g_msaa, kMsaaShown)) save_setting("msaa", kMsaaNames[g_msaa]);
  if (combo("Filtrage anisotrope", g_aniso, kAnisoShown)) save_setting("anisotropy", kAnisoNames[g_aniso]);
  ra_draw_menu(save_setting);
  ImGui::Separator();
  if (ImGui::Button("Quitter le jeu", ImVec2(ImGui::GetContentRegionAvail().x, 0))) {
    std::fprintf(stderr, "dolnative: quit from the in-game menu\n");
    std::fflush(nullptr);
    std::_Exit(0); // as when the window is closed; the game menu, if it launched the game, comes back
  }
  ImGui::TextDisabled("F1 ou Échap : reprendre");
  ImGui::End();
  g_was_open = g_open;
}
