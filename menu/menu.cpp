// dolnative's menu: the GameCube discs of a few folders (banner, title and maker read from the disc), the
// enhancement settings, and a game prepared then launched through tools/dolnative.py, the menu coming back
// when the game closes.
//   dolnative_menu [--list] [--saves] [--import-saves FILE...] [--cards] [--install FILE] [--at X,Y]
// --list prints the games found and stops; --saves the saves of the memory cards; --import-saves takes saves (files or
// folders) to the cards of slot A, replacing none; --cards opens on the memory cards; --install takes a
// mod (patch or archive) as if it was dropped on the window; --at places the window (a test
// off the screen).
// Settings: %LOCALAPPDATA%\dolnative\menu.json. The game reads the enhancements from DOLN_* variables
// (runtime/natives_vi.c): none set = the game as the console shows it.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shobjidl.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../runtime/texts.hpp"
namespace fs = std::filesystem;

static std::wstring widen(const std::string& s, UINT codepage = CP_UTF8) {
  std::wstring w(MultiByteToWideChar(codepage, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(codepage, 0, s.data(), int(s.size()), w.data(), int(w.size()));
  return w;
}
static std::string narrow(const std::wstring& w) {
  std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
  return s;
}
// a text of runtime/texts.inc, by its French one
static std::string value(const std::wstring& s) { return narrow(s); }
template <class N> static std::enable_if_t<std::is_integral_v<N>, std::string> value(N n) { return std::to_string(n); }
template <class... A> static std::wstring T(const wchar_t* fr, const A&... a) { return widen(texts::T(narrow(fr).c_str(), value(a)...)); }
// "{0} bloc" or "{0} blocs": none is plural too, but in French
static std::wstring count(size_t n, const wchar_t* one, const wchar_t* many) { return T(n > 1 || (!n && texts::language != texts::FR) ? many : one, n); }
static std::wstring lower(std::wstring s) {
  for (auto& c : s) c = towlower(c);
  return s;
}
static fs::path cache_dir() {
  const wchar_t* base = _wgetenv(L"LOCALAPPDATA");
  return (base ? fs::path(base) : fs::temp_directory_path()) / "dolnative";
}
// tools/, runtime/...: next to the launcher in the package for players, else the sources it was built from
static const fs::path& root_dir() {
  static const fs::path root = [] {
    wchar_t exe[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::error_code e;
    const fs::path here = fs::path(exe).parent_path();
    return fs::exists(here / "tools" / "dolnative.py", e) ? here : fs::path(DOLN_ROOT);
  }();
  return root;
}
static uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static bool read_at(FILE* f, uint64_t offset, void* out, size_t size) {
  return _fseeki64(f, int64_t(offset), SEEK_SET) == 0 && fread(out, 1, size, f) == size;
}

// ---- the games: what the disc header and opening.bnr say ----
struct Game {
  fs::path file;               // as found in the folders
  std::string id;              // GALP01... (empty: unknown until the disc is converted)
  std::string key;             // its folder in games begins so: "GALP01-", "mod-<name>~" for a disc made by a patch
  std::string base;            // the ID of the disc a patch was applied to (empty: not such a disc)
  bool patched = false;
  int disc = 0, version = 0;
  std::wstring title, maker, description;
  std::vector<uint32_t> banner; // 96x32 ARGB, empty when unknown
  bool ready = false;           // translated and compiled already
  SDL_Texture* texture = nullptr;
  SDL_Texture* tile = nullptr; // what the game showed the last time it was played, small
  bool tile_read = false;
};

// a text field of the disc (Shift-JIS on Japanese discs, Windows-1252 on the others), cut at its first 0
static std::wstring field(const uint8_t* p, size_t size, bool japanese) {
  size_t n = 0;
  while (n < size && p[n]) ++n;
  std::wstring s = widen(std::string(reinterpret_cast<const char*>(p), n), japanese ? 932 : 1252);
  while (!s.empty() && iswspace(s.back())) s.pop_back();
  return s;
}

// the banner: 96x32 RGB5A3 in 4x4 tiles
static std::vector<uint32_t> untile_banner(const uint8_t* p) {
  std::vector<uint32_t> out(96 * 32);
  for (int i = 0; i < 96 * 32; ++i) {
    const int tile = i / 16, in = i % 16, x = tile % 24 * 4 + in % 4, y = tile / 24 * 4 + in / 4;
    const uint32_t v = uint32_t(p[2 * i] << 8 | p[2 * i + 1]);
    uint32_t a, r, g, b;
    if (v & 0x8000) a = 255, r = (v >> 10 & 31) * 255 / 31, g = (v >> 5 & 31) * 255 / 31, b = (v & 31) * 255 / 31;
    else a = (v >> 12 & 7) * 255 / 7, r = (v >> 8 & 15) * 17, g = (v >> 4 & 15) * 17, b = (v & 15) * 17;
    out[y * 96 + x] = a << 24 | r << 16 | g << 8 | b;
  }
  return out;
}

// a plain disc image (.iso/.gcm): its header, then opening.bnr from the root of its file table
static bool read_iso(const fs::path& path, Game& g) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return false;
  uint8_t h[0x440];
  if (!read_at(f, 0, h, sizeof h) || be32(h + 0x1C) != 0xC2339F3D) return fclose(f), false;
  const bool japanese = h[3] == 'J';
  g.id.assign(reinterpret_cast<const char*>(h), 6);
  g.disc = h[6], g.version = h[7];
  g.title = field(h + 0x20, 0x3E0, japanese);
  const uint32_t fst_at = be32(h + 0x424), fst_size = be32(h + 0x428);
  std::vector<uint8_t> fst(fst_size < (8u << 20) ? fst_size : 0); // a damaged image says anything
  if (fst.size() >= 12 && read_at(f, fst_at, fst.data(), fst.size())) {
    const uint32_t n = be32(fst.data() + 8);
    const size_t names = size_t(n) * 12;
    for (uint32_t i = 1; i < n && names < fst.size(); ++i) {
      const uint8_t* e = fst.data() + size_t(i) * 12;
      const size_t name = names + (be32(e) & 0xFFFFFF);
      if (e[0] || name >= fst.size() || _stricmp(reinterpret_cast<const char*>(fst.data() + name), "opening.bnr")) continue;
      std::vector<uint8_t> bnr(std::min<uint32_t>(be32(e + 8), 0x2000));
      if (bnr.size() < 0x1960 || !read_at(f, be32(e + 4), bnr.data(), bnr.size())) break;
      g.banner = untile_banner(bnr.data() + 0x20);
      // BNR2 (PAL) has six languages of 0x140 bytes: English, German, French...; BNR1 one
      const bool six = !std::memcmp(bnr.data(), "BNR2", 4) && bnr.size() >= 0x1820 + 6 * 0x140;
      constexpr int place[texts::kLanguages] = {2, 0, 1, 3, 4, 5}; // of the menu's languages in it
      for (int lang : six ? std::vector<int>{place[texts::language], 0} : std::vector<int>{0}) {
        const uint8_t* t = bnr.data() + 0x1820 + lang * 0x140;
        std::wstring title = field(t + 0x40, 0x40, japanese);
        if (title.empty()) title = field(t, 0x20, japanese);
        if (title.empty()) continue;
        g.title = title;
        g.maker = field(t + 0x80, 0x40, japanese);
        if (g.maker.empty()) g.maker = field(t + 0x20, 0x20, japanese);
        g.description = field(t + 0xC0, 0x80, japanese);
        break;
      }
      break;
    }
  }
  fclose(f);
  return true;
}

// a compressed disc (.rvz/.wia): its header keeps a copy of the disc's first 0x80 bytes
static bool read_wia(const fs::path& path, Game& g) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return false;
  uint8_t h[0xD8];
  const bool ok = read_at(f, 0, h, sizeof h) && (!std::memcmp(h, "RVZ\x01", 4) || !std::memcmp(h, "WIA\x01", 4));
  fclose(f);
  if (!ok || be32(h + 0x58 + 0x1C) != 0xC2339F3D) return false;
  g.id.assign(reinterpret_cast<const char*>(h + 0x58), 6);
  g.disc = h[0x58 + 6], g.version = h[0x58 + 7];
  g.title = field(h + 0x58 + 0x20, 0x60, h[0x58 + 3] == 'J');
  return true;
}

// the plain ISO tools/dolnative.py made for a compressed or archived disc, if it did already
static fs::path converted(const fs::path& file) {
  std::wstring name = file.stem().wstring(); // disc_name() in tools/dolnative.py
  if (lower(name) == L"game" || lower(name) == L"disc2") name = file.parent_path().filename().wstring() + L" " + name;
  const fs::path iso = cache_dir() / "discs" / (name + L".iso");
  std::error_code e;
  return fs::is_regular_file(iso, e) ? iso : fs::path();
}

// shortcut: "ready" = a build exists for this disc ID (any dump of it), not dolnative.py's DOL digest
static bool is_ready(const Game& g) {
  if (g.key.empty()) return false;
  std::error_code e;
  for (const auto& d : fs::directory_iterator(cache_dir() / "games", e))
    if (d.path().filename().string().starts_with(g.key) && fs::is_regular_file(d.path() / "dolnative.exe", e)) return true;
  return false;
}

// The games already prepared, whose shaders are not all compiled yet.
static bool wants_shaders(const Game& g) {
  if (g.key.empty()) return false;
  std::error_code e;
  const fs::path seeds = root_dir() / "runtime" / "shaders";
  const fs::path known = seeds / ((g.patched && !fs::exists(seeds / (g.id + ".db.xz"), e) ? g.base : g.id) + ".db.xz");
  const auto bundled_time = fs::last_write_time(known, e);
  const bool bundled = !e;
  for (const auto& d : fs::directory_iterator(cache_dir() / "games", e)) {
    if (!d.path().filename().string().starts_with(g.key)) continue;
    const auto exe = fs::last_write_time(d.path() / "dolnative.exe", e);
    if (e && fs::exists(d.path() / "freed", e)) return false; // its room was wanted: made again when it is launched
    if (e) continue;
    const auto seed = fs::last_write_time(d.path() / "initial_pipeline_cache.db", e);
    if (e && !bundled) continue;
    const wchar_t* backend = _wgetenv(L"DOLN_BACKEND"); // shaders_mark() in tools/dolnative.py
    const auto done = fs::last_write_time(d.path() / (backend ? L"shaders-" + std::wstring(backend) + L".done" : L"shaders.done"), e);
    if (e || done < exe || done < seed || (bundled && done < bundled_time)) return true;
  }
  return false; // never launched: preparing it takes minutes and hundreds of MB, its player asks for it
}

static const wchar_t* kDiscExts[] = {L".iso", L".gcm", L".rvz", L".wia", L".gcz", L".zip", L".7z"};

static std::string json_value(const std::string& text, const std::string& key);

static std::vector<Game> find_games(std::vector<std::wstring> folders) {
  std::vector<Game> games;
  const fs::path made = cache_dir() / "discs" / "mods"; // by the patches (tools/mods.py)
  // a folder for each game, as the console's loaders want them: one level, and only discs there, not every archive
  const size_t chosen = folders.size();
  for (size_t i = 0; i < chosen; ++i) {
    std::error_code e, unread;
    for (fs::directory_iterator it(folders[i], e), end; !e && it != end; it.increment(e))
      if (it->is_directory(unread) && std::find(folders.begin(), folders.end(), it->path().wstring()) == folders.end())
        folders.push_back(it->path().wstring());
  }
  folders.push_back(made.wstring());
  for (size_t at = 0; at < folders.size(); ++at) {
    const std::wstring& folder = folders[at];
    std::error_code e;
    for (fs::directory_iterator it(folder, e), end; !e && it != end; it.increment(e)) { // a disk unplugged meanwhile: what was read
      const auto& entry = *it;
      const std::wstring ext = lower(entry.path().extension().wstring());
      if (std::none_of(std::begin(kDiscExts), std::end(kDiscExts), [&](const wchar_t* x) { return ext == x; })) continue;
      if (at >= chosen && (ext == L".zip" || ext == L".7z")) continue;
      Game g;
      g.file = entry.path();
      const bool plain = ext == L".iso" || ext == L".gcm";
      if (plain && !read_iso(g.file, g)) continue; // not a GameCube disc
      if (!plain) {
        const fs::path iso = converted(g.file);
        if (iso.empty() || !read_iso(iso, g)) {
          g = Game{};
          g.file = entry.path();
          if (ext == L".rvz" || ext == L".wia") read_wia(g.file, g);
        }
      }
      if (g.title.empty()) g.title = g.file.stem().wstring();
      if (g.patched = folder == made.wstring(); g.patched) { // named after its patch: the disc often says the original's title
        std::ifstream f(fs::path(g.file).replace_extension(L".json"), std::ios::binary);
        const std::string about((std::istreambuf_iterator<char>(f)), {});
        if (const std::string name = json_value(about, "name"); !name.empty()) g.title = widen(name);
        g.base = json_value(about, "base");
        g.key = "mod-" + narrow(g.file.stem().wstring()) + "~";
      } else if (!g.id.empty()) {
        g.key = g.id + "-";
      }
      // the same disc twice (an .rvz and a .zip of it, two folders): the first one found
      if (!g.id.empty() && !g.patched && std::any_of(games.begin(), games.end(), [&](const Game& o) {
            return o.id == g.id && o.disc == g.disc && o.version == g.version; }))
        continue;
      g.ready = is_ready(g);
      games.push_back(std::move(g));
    }
  }
  std::sort(games.begin(), games.end(), [](const Game& a, const Game& b) {
    if (a.id.empty() != b.id.empty()) return b.id.empty(); // the archives not read yet: known by their file only
    const int c = _wcsicmp(a.title.c_str(), b.title.c_str());
    return c ? c < 0 : a.disc < b.disc;
  });
  return games;
}

// ---- the settings, kept in menu.json; each one an index into its values, 0 the console's look ----
enum { LANGUAGE, SCALE, ASPECT, SIDES, FILTER, MSAA, ANISOTROPY, FULLSCREEN, VSYNC, PAL60, TARGET_FPS, FPS, BACKEND, RA, RA_HARDCORE, CONSOLE, PRESET, VOLUME, QUIET_AWAY, FIT, kChoices };
struct Choice {
  const char* key;                    // in menu.json
  const wchar_t* label;
  std::vector<const char*> names;     // in menu.json and in the variable passed to the game
  std::vector<const wchar_t*> values; // shown
  const wchar_t* about;
};
static const Choice kChoiceList[kChoices] = {
  {"language", L"Langue", {"auto", "fr", "en", "de", "es", "it", "nl"},
   {L"Automatique (Windows)", L"Français", L"English", L"Deutsch", L"Español", L"Italiano", L"Nederlands"},
   L"La langue des menus de dolnative. Celle des jeux ne change pas : elle se choisit dans chaque jeu."},
  {"scale", L"Résolution du rendu", {"1", "2", "3", "4", "window"}, {L"Console 640×480", L"2× (1280×960)", L"3× (1920×1440)", L"4× (2560×1920)", L"Taille de la fenêtre"},
   L"La résolution des images 3D, en multiple de celle de la console. « Console » garde les pixels d'origine ; "
   L"« Taille de la fenêtre » dessine à la résolution de l'écran."},
  {"aspect", L"Format de l'image", {"fit", "wide-hud"}, {L"4:3 (console)", L"16:9 adaptatif"},
   L"4:3 garde l'image d'origine avec des bandes sur les côtés. Le 16:9 adaptatif remplit l'écran large sans jamais "
   L"déformer l'image : plus de décor sur les côtés, le HUD suivant les bords de l'écran (une scène sans décor hors "
   L"cadre est recadrée, ou ses côtés sont remplis)."},
  {"side_fill", L"Côtés des scènes 4:3", {"fill", "black"}, {L"Prolongés depuis l'image", L"Bandes noires"},
   L"En 16:9, quand une scène ne peut pas être élargie (menus, images plein écran, flipper…) : côtés "
   L"remplis en prolongeant les bords de l'image, ou bandes noires."},
  {"filter", L"Filtre d'image", {"none", "pixels", "smooth", "tv"}, {L"Aucun", L"Pixels nets", L"Lissé", L"Télé"},
   L"Pixels nets : l'image découpée en gros pixels. Lissé : les bords adoucis, à peu de frais. Télé : les lignes d'une télé à tube."},
  {"msaa", L"Anticrénelage (MSAA)", {"1", "4"}, {L"Désactivé", L"4×"},
   L"Adoucit les bords en escalier des objets 3D. La carte graphique travaille nettement plus."},
  {"anisotropy", L"Filtrage anisotrope", {"1", "2", "4", "8", "16"}, {L"Désactivé", L"2×", L"4×", L"8×", L"16×"},
   L"Des textures plus nettes quand on les voit de biais (sols, routes, murs)."},
  {"fullscreen", L"Plein écran", {"0", "1"}, {L"Non", L"Oui"},
   L"Le jeu démarre en plein écran."},
  {"vsync", L"Synchronisation verticale", {"0", "1"}, {L"Désactivée", L"Activée"},
   L"Attend le balayage de l'écran avant d'afficher une image : plus de déchirure horizontale, "
   L"un peu plus de latence. Sur un écran à 60 Hz, un jeu PAL à 50 Hz saccade un peu."},
  {"pal60", L"Jeux PAL en 60 Hz", {"0", "1"}, {L"Non (50 Hz)", L"Oui, si le jeu le propose"},
   L"Comme une console européenne branchée sur une télé 60 Hz : les jeux PAL qui ont un mode 60 Hz le prennent "
   L"(Super Mario Sunshine : 30 images par seconde au lieu de 25, à la même vitesse de jeu). Sans effet sur les autres jeux."},
  {"target_fps", L"Fréquence d'images", {"0", "60", "120", "144", "240"},
   {L"Natif (console)", L"60 i/s", L"120 i/s", L"144 i/s", L"240 i/s"},
   L"Ajoute des images entre celles du jeu, à la même vitesse de jeu : Mario Kart, Mario Party 4 à 7, Super Mario Sunshine, "
   L"Luigi's Mansion, The Wind Waker, Twilight Princess et Metroid Prime. Les autres jeux gardent leur fréquence d'origine. "
   L"Un jeu à 25 i/s passe à 50 : « Jeux PAL en 60 Hz » donne 60 s'il le propose. Modifiable aussi en jeu (F1)."},
  {"fps", L"Images par seconde", {"0", "1"}, {L"Masquées", L"Affichées"},
   L"Un compteur d'images par seconde dans le coin de l'image."},
  {"backend", L"Interface graphique", {"d3d12", "d3d11", "vulkan"}, {L"Automatique", L"Direct3D 11", L"Vulkan"},
   L"À changer seulement si un jeu est lent ou s'affiche mal : essayez alors Direct3D 11, puis Vulkan."},
  {"ra", L"RetroAchievements", {"1", "0"}, {L"Activés", L"Désactivés"},
   L"Les succès de retroachievements.org. La connexion à votre compte se fait en jeu : F1, puis « Se connecter » "
   L"(seul le jeton de session est gardé, jamais le mot de passe). Sans compte, rien n'est envoyé."},
  {"ra_hardcore", L"Mode hardcore", {"0", "1"}, {L"Désactivé", L"Activé"},
   L"Les succès comptent en mode hardcore. dolnative n'étant pas un émulateur reconnu par RetroAchievements, "
   L"le serveur peut refuser les succès hardcore."},
  {"console", L"Console d'origine", {"0", "1"}, {L"Non", L"Oui"},
   L"Le jeu comme sur la GameCube : image 640×480 en 4:3 avec son filtre, cadence d'origine, temps de chargement du lecteur "
   L"de disque et réactivité des manettes. Ce réglage passe avant la résolution, le format, le lissage et la fréquence d'images."},
  {"preset", L"Configuration", {"custom", "eco", "balanced", "ultra"}, {L"Personnalisée", L"Éco (2×)", L"Équilibré (3×)", L"Ultra (4×)"},
   L"Règle d'un coup la résolution, l'anticrénelage et le filtrage, pour tous les jeux. Éco convient aux petits PC. "
   L"Les mêmes choix sont dans le menu en jeu (F1)."},
  {"volume", L"Volume", {"100", "0", "10", "20", "30", "40", "50", "60", "70", "80", "90"},
   {L"100 %", L"0 %", L"10 %", L"20 %", L"30 %", L"40 %", L"50 %", L"60 %", L"70 %", L"80 %", L"90 %"},
   L"Le son de tous les jeux, sans toucher au volume de Windows."},
  {"quiet_away", L"Muet en arrière-plan", {"0", "1"}, {L"Non", L"Oui"},
   L"Coupe le son du jeu quand une autre fenêtre est devant."},
  {"fit", L"Résolution adaptée au PC", {"auto", "1", "0"}, {L"Automatique (petits PC)", L"Toujours", L"Jamais"},
   L"Quand la carte graphique ne suit pas, l'image est dessinée un peu moins fine, le temps de la partie. "
   L"Automatique : sur les petits PC seulement."},
};
// the presets, as the in-game menu sets them (overlay.cpp): SCALE, MSAA and ANISOTROPY; 0: none of them
// (no MSAA in Balanced: 3x with it asked more of the graphics card than Ultra, and games slowed down)
static constexpr int kPresets[][3] = {{1, 0, 2}, {2, 0, 3}, {3, 0, 4}};
static int preset_of(const int* choice) {
  for (int p = 0; p < int(std::size(kPresets)); ++p)
    if (choice[SCALE] == kPresets[p][0] && choice[MSAA] == kPresets[p][1] && choice[ANISOTROPY] == kPresets[p][2]) return p + 1;
  return 0;
}
// what the original console decides by itself
static bool console_rules(const int* choice, int o) {
  return choice[CONSOLE] && (o == PRESET || o == SCALE || o == ASPECT || o == SIDES || o == MSAA || o == ANISOTROPY || o == TARGET_FPS);
}
struct Settings {
  int choice[kChoices] = {}; // all 0: the game as the console shows it
  std::vector<std::wstring> folders; // none yet: asked at the first launch
  std::wstring dolphintool;  // DolphinTool.exe, to convert .rvz discs (empty: DOLPHINTOOL or Program Files)
};
// The Python that runs the tools: the launcher's own (DOLN_PYTHON, or the package's), else the py launcher of python.org's
// installer, else python on PATH (Microsoft Store builds have no py)
static const std::wstring& python() {
  static const std::wstring p = [] {
    if (const wchar_t* e = _wgetenv(L"DOLN_PYTHON"); e && *e) return L"\"" + std::wstring(e) + L"\"";
    std::error_code none;
    if (const fs::path own = root_dir() / "python" / "python.exe"; fs::exists(own, none)) return L"\"" + own.wstring() + L"\"";
    wchar_t found[MAX_PATH];
    return std::wstring(SearchPathW(nullptr, L"py.exe", nullptr, MAX_PATH, found, nullptr) ? L"py -3" : L"python");
  }();
  return p;
}
static fs::path settings_path() { return cache_dir() / "menu.json"; }

// the value of "key" in a flat JSON object: a string's text (\\ and \" undone)
static std::string json_value(const std::string& text, const std::string& key) {
  size_t at = text.find("\"" + key + "\"");
  if (at == std::string::npos || (at = text.find(':', at)) == std::string::npos) return {};
  at = text.find('"', at);
  std::string out;
  for (++at; at && at < text.size() && text[at] != '"'; ++at) out += text[at] == '\\' && at + 1 < text.size() ? text[++at] : text[at];
  return out;
}
static std::string json_string(const std::wstring& s) {
  std::string out = "\"";
  for (char c : narrow(s)) out += c == '\\' || c == '"' ? std::string("\\") + c : std::string(1, c);
  return out + "\"";
}
static Settings load_settings() {
  Settings s;
  std::ifstream f(settings_path(), std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(f)), {});
  for (int c = 0; c < kChoices; ++c) {
    const std::string v = json_value(text, kChoiceList[c].key);
    for (size_t i = 0; i < kChoiceList[c].names.size(); ++i)
      if (v == kChoiceList[c].names[i]) s.choice[c] = int(i);
  }
  s.choice[PRESET] = preset_of(s.choice);
  if (const std::string v = json_value(text, "folders"); !v.empty()) { // ';' between folders
    s.folders.clear();
    std::wstring all = widen(v);
    for (size_t at = 0; at <= all.size();) {
      size_t end = all.find(L';', at);
      if (end == std::wstring::npos) end = all.size();
      if (end > at) s.folders.push_back(all.substr(at, end - at));
      at = end + 1;
    }
  }
  s.dolphintool = widen(json_value(text, "dolphintool"));
  if (s.dolphintool.empty() && _wgetenv(L"DOLPHINTOOL")) s.dolphintool = _wgetenv(L"DOLPHINTOOL");
  return s;
}
static void save_settings(const Settings& s) {
  std::error_code e;
  fs::create_directories(cache_dir(), e);
  std::ofstream f(settings_path(), std::ios::binary);
  f << "{\n";
  for (int c = 0; c < kChoices; ++c) f << "  \"" << kChoiceList[c].key << "\": \"" << kChoiceList[c].names[s.choice[c]] << "\",\n";
  std::wstring folders;
  for (const auto& d : s.folders) folders += (folders.empty() ? L"" : L";") + d;
  f << "  \"folders\": " << json_string(folders) << ",\n  \"dolphintool\": " << json_string(s.dolphintool) << "\n}\n";
}

static void apply_language(const Settings& s) { // here, and in the tools and the games started from here
  texts::language = texts::find_language(kChoiceList[LANGUAGE].names[s.choice[LANGUAGE]]);
  SetEnvironmentVariableW(L"DOLN_LANG", widen(texts::kCodes[texts::language]).c_str());
}

// a folder or a file chosen in the Windows dialog (empty: cancelled)
static std::wstring pick(bool folder, HWND owner, const std::wstring& title = T(L"Choisissez le dossier de vos jeux GameCube"),
                         COMDLG_FILTERSPEC filter = {L"DolphinTool", L"DolphinTool.exe"}) {
  std::wstring out;
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return out;
  FILEOPENDIALOGOPTIONS options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
  if (folder) dialog->SetTitle(title.c_str());
  else dialog->SetFileTypes(1, &filter);
  IShellItem* item = nullptr;
  if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResult(&item))) {
    wchar_t* path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) out = path, CoTaskMemFree(path);
    item->Release();
  }
  dialog->Release();
  return out;
}

// ---- text: drawn by GDI (any character of the titles, smoothed) into textures, kept by content ----
struct Label { SDL_Texture* texture = nullptr; int w = 0, h = 0; };
struct Texts {
  SDL_Renderer* renderer = nullptr;
  HDC dc = CreateCompatibleDC(nullptr);
  std::map<std::wstring, Label> labels;
  std::map<std::wstring, HFONT> fonts;

  void clear() {
    for (auto& [_, l] : labels) SDL_DestroyTexture(l.texture);
    labels.clear();
  }
  // width > 0: the text's room in pixels (cut with "…" on one line, wrapped when wrap)
  const Label& get(const std::wstring& s, int px, bool bold, bool mono, int width, bool wrap) {
    const std::wstring face = mono ? L"Consolas" : L"Segoe UI";
    const std::wstring font_key = face + L"|" + std::to_wstring(px) + (bold ? L"b" : L"");
    const std::wstring key = font_key + L"|" + std::to_wstring(width) + (wrap ? L"w|" : L"|") + s;
    if (auto it = labels.find(key); it != labels.end()) return it->second;
    if (labels.size() > 4000) clear(); // the log lines of a long preparation
    HFONT& font = fonts[font_key];
    if (!font)
      font = CreateFontW(-px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face.c_str());
    SelectObject(dc, font);
    const UINT flags = DT_NOPREFIX | (wrap ? DT_WORDBREAK : DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT r{0, 0, width > 0 ? width : 1 << 20, 0};
    DrawTextW(dc, s.c_str(), -1, &r, flags | DT_CALCRECT);
    Label& l = labels[key];
    l.w = width > 0 ? std::min<int>(r.right, width) : r.right, l.h = r.bottom;
    if (l.w <= 0 || l.h <= 0) return l;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = l.w, info.bmiHeader.biHeight = -l.h;
    info.bmiHeader.biPlanes = 1, info.bmiHeader.biBitCount = 32, info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) return l;
    HGDIOBJ old = SelectObject(dc, bitmap);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT area{0, 0, l.w, l.h};
    DrawTextW(dc, s.c_str(), -1, &area, flags);
    GdiFlush();
    auto* p = static_cast<uint32_t*>(bits);
    for (int i = 0; i < l.w * l.h; ++i) { // white on black: the coverage becomes the alpha
      const uint32_t c = p[i], a = std::max({c & 0xFF, c >> 8 & 0xFF, c >> 16 & 0xFF});
      p[i] = a << 24 | 0xFFFFFF;
    }
    l.texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, l.w, l.h);
    SDL_UpdateTexture(l.texture, nullptr, bits, l.w * 4);
    SDL_SetTextureBlendMode(l.texture, SDL_BLENDMODE_BLEND);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    return l;
  }
};

// ---- a game being prepared or played: tools/dolnative.py in a job (its compilers and the game die with
// it), its output kept. dolnative.py prints "<step>..." when a step starts and "<step>: N s" when it ends.
struct Step { std::wstring name; int seconds = -1; }; // -1: running
struct Run {
  HANDLE process = nullptr, job = nullptr;
  std::thread reader;
  std::mutex lock;
  std::vector<std::wstring> recent; // the output's last lines
  std::vector<Step> steps;
  std::string partial;              // a line not ended yet
  bool finished = false, playing = false, cancelled = false;
  std::wstring shaders;             // "done/all", while a game's shaders are compiled
  DWORD code = 0;
  uint64_t start = 0, step_start = 0;

  void line(std::string text) { // under the lock
    // dolnative.py translates a module or the program of the next mission, then plays again
    if (text.starts_with("the game made a module") || text.starts_with("the game goes on with")) playing = false, steps.clear();
    if (!text.empty() && text.back() == '\r') text.pop_back();
    const std::wstring w = widen(text);
    if (text.size() > 3 && text.ends_with("...") && text.find(' ') != 0 && !playing) {
      steps.push_back({w.substr(0, w.size() - 3)});
      step_start = SDL_GetTicks();
    } else if (!steps.empty() && steps.back().seconds < 0 && w.starts_with(steps.back().name + L": ")) {
      steps.back().seconds = _wtoi(w.c_str() + steps.back().name.size() + 2);
    } else if (text.starts_with("shaders: ")) {
      shaders = w.substr(9);
      return;
    } else if (text.starts_with("dolnative: entry ")) {
      playing = true; // the game's own first line
    }
    recent.push_back(w);
    if (recent.size() > 4000) recent.erase(recent.begin(), recent.begin() + 2000);
  }

  bool begin(std::wstring command, const fs::path& folder, DWORD priority = NORMAL_PRIORITY_CLASS) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0)) return false;
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul, si.hStdOutput = si.hStdError = write;
    PROCESS_INFORMATION pi{};
    // a console without a window: python's children (cmake, clang, the game) share it instead of opening theirs
    const bool started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | priority,
                                        nullptr, folder.c_str(), &si, &pi);
    CloseHandle(write);
    CloseHandle(nul);
    if (!started) return CloseHandle(read), false;
    job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    start = step_start = SDL_GetTicks();
    reader = std::thread([this, read] {
      char buffer[4096];
      DWORD n = 0;
      while (ReadFile(read, buffer, sizeof buffer, &n, nullptr) && n) {
        std::lock_guard<std::mutex> hold(lock);
        partial.append(buffer, n);
        for (size_t end; (end = partial.find('\n')) != std::string::npos; partial.erase(0, end + 1)) line(partial.substr(0, end));
      }
      CloseHandle(read);
    });
    return true;
  }
  // true once dolnative.py has stopped
  bool poll() {
    if (finished || !process || WaitForSingleObject(process, 0) != WAIT_OBJECT_0) return finished;
    GetExitCodeProcess(process, &code);
    TerminateJobObject(job, 1); // anything left (the pipe's other writers)
    if (reader.joinable()) reader.join();
    return finished = true;
  }
  void cancel() {
    cancelled = true;
    if (job) TerminateJobObject(job, 1);
  }
  // a visible window of a process of the job: the game's
  bool game_window() const {
    struct Search { HANDLE job; bool found; } search{job, false};
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
      auto* s = reinterpret_cast<Search*>(p);
      DWORD pid = 0;
      if (!IsWindowVisible(w) || !GetWindowThreadProcessId(w, &pid)) return TRUE;
      if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        BOOL in = FALSE;
        s->found = IsProcessInJob(h, s->job, &in) && in;
        CloseHandle(h);
      }
      return !s->found;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
  }
  ~Run() {
    if (job) TerminateJobObject(job, 1);
    if (reader.joinable()) reader.join();
    if (process) CloseHandle(process);
    if (job) CloseHandle(job);
  }
};

// dolnative.py's step names, as the menu shows them
static std::wstring step_name(const std::wstring& s) {
  static const std::pair<const wchar_t*, const wchar_t*> names[] = {
    {L"disc conversion", L"Conversion du disque"}, {L"extracting", L"Extraction de l'archive"},
    {L"function discovery", L"Recherche des fonctions"}, {L"names from Dolphin's signatures", L"Noms des fonctions (signatures)"},
    {L"names from calls", L"Noms des fonctions (appels)"}, {L"names from", L"Noms des fonctions (jeux connus)"},
    {L"names", L"Noms des fonctions"}, {L"known names", L"Noms des fonctions"},
    {L"OS names", L"Noms du système"}, {L"sound routines", L"Routines sonores"}, {L"program", L"Programme secondaire"}, {L"function list", L"Liste des fonctions"},
    {L"translation", L"Traduction du code"}, {L"game display lists", L"Listes d'affichage"},
    {L"model meshes", L"Maillages des modèles"}, {L"configuration", L"Préparation de la compilation"},
    {L"compilation", L"Compilation"}, {L"mods", L"Préparation des mods"}};
  for (const auto& [from, to] : names)
    if (s.starts_with(from)) return T(to);
  return s;
}

#include "look.hpp"

static std::wstring size_text(double n) { // as mods.py says it
  wchar_t out[32];
  swprintf(out, 32, n >= 999.5e6 && n < 99.95e9 ? L"%.1f" : L"%.0f", n / (n >= 999.5e6 ? 1e9 : n >= 999.5e3 ? 1e6 : 1e3));
  for (wchar_t& c : out) c = c == L'.' && texts::language != texts::EN ? L',' : c;
  return T(n >= 999.5e6 ? L"{0} Go" : n >= 999.5e3 ? L"{0} Mo" : L"{0} Ko", out);
}

// what the mods page takes: a patch of the whole disc, or an archive of files
static const wchar_t* kModExts[] = {L".xdelta", L".xdelta3", L".vcdiff", L".zip", L".7z", L".rar"};
static bool is_mod(const fs::path& p) {
  const std::wstring ext = lower(p.extension().wstring());
  return std::any_of(std::begin(kModExts), std::end(kModExts), [&](const wchar_t* x) { return ext == x; });
}

#include "cards_page.hpp"
#include "mod_card.hpp"

int main(int argc, char** argv) {
  Settings settings = load_settings();
  apply_language(settings);
  bool ask_folder = settings.folders.empty(); // the first launch
  std::vector<Game> games = find_games(settings.folders);
  bool list_only = false, list_shaders = false, list_saves = false, show_cards = false;
  std::vector<fs::path> bring_files;
  fs::path mod_file;
  int at_x = SDL_WINDOWPOS_CENTERED, at_y = SDL_WINDOWPOS_CENTERED;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--list")) list_only = true;
    if (!std::strcmp(argv[i], "--list-shaders")) list_only = list_shaders = true;
    if (!std::strcmp(argv[i], "--saves")) list_saves = true;
    if (!std::strcmp(argv[i], "--cards")) show_cards = true;
    if (!std::strcmp(argv[i], "--import-saves"))
      for (list_saves = true; i + 1 < argc;) bring_files.push_back(widen(argv[++i])); // SDL_main: UTF-8
    if (!std::strcmp(argv[i], "--install") && i + 1 < argc) mod_file = widen(argv[++i]);
    if (!std::strcmp(argv[i], "--at") && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &at_x, &at_y);
  }
  if (list_only || list_saves) {
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE); // a pipe or a file: the CRT already writes there
    if ((!out || out == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) freopen("CONOUT$", "w", stdout);
    if (list_saves) {
      if (!bring_files.empty()) {
        const Gathered g = gather(bring_files);
        const Brought done = bring(g, 0, false);
        std::printf("%zu imported, %zu already there, %zu without room, %zu not written, %zu files unread\n", done.done, done.kept.size(), done.full, done.failed, g.unread);
      }
      for (int region = 0; region < 3; ++region)
        for (int side = 0; side < 2; ++side)
          if (const auto c = card::Card::load(card_path(region, side))) {
            std::printf("%s: %zu blocks free of %zu\n", narrow(card_path(region, side).wstring()).c_str(), c->free_blocks(), c->total());
            for (const auto& [_, save] : c->saves())
              std::printf("  %s%s %-32s %3zu | %s | %s\n", save.game().c_str(), save.maker().c_str(), save.name().c_str(), save.blocks(),
                          narrow(save_title(save)).c_str(), narrow(comment(save, 1)).c_str());
          }
      return 0;
    }
    if (list_shaders) {
      for (const Game& g : games)
        if (!g.disc && wants_shaders(g)) std::printf("%s\n", g.id.c_str());
      return 0;
    }
    for (const Game& g : games)
      std::printf("%-6s d%d v%d %-9s %-7s %s | %s | %s\n", g.id.empty() ? "?" : g.id.c_str(), g.disc, g.version,
                  g.ready ? "pret" : "a-faire", g.banner.empty() ? "-" : "banniere", narrow(g.title).c_str(),
                  narrow(g.maker).c_str(), narrow(g.file.filename().wstring()).c_str());
    return 0;
  }

  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return 1;
  SDL_Window* window = SDL_CreateWindow("dolnative", 1280, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!window || !(g_renderer = SDL_CreateRenderer(window, nullptr))) return 1;
  SDL_SetWindowPosition(window, at_x, at_y);
  SDL_SetRenderVSync(g_renderer, 1);
  SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_BLEND);
  g_texts.renderer = g_renderer;
  load_logo(window);
  HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  auto make_textures = [&] {
    for (Game& g : games)
      if (!g.banner.empty() && !g.texture) g.texture = banner_texture(g.banner);
  };
  make_textures();

  const fs::path root = root_dir();
  enum class Page { Home, Settings, Launch, Mods, Cards, Space } page = Page::Home;
  int selected = 0, option = CONSOLE;
  const int kColumns = 6, kOptions = kChoices + 2; // the choices, the folders, DolphinTool
  // the settings as they are shown: a title (null: under the one before), then the setting
  static const struct { const wchar_t* title; int option; } kSettingsShown[] = {
    {L"Mode de jeu", CONSOLE},
    {L"Affichage", PRESET}, {nullptr, ASPECT}, {nullptr, SIDES}, {nullptr, FILTER}, {nullptr, SCALE}, {nullptr, MSAA}, {nullptr, ANISOTROPY}, {nullptr, FULLSCREEN},
    {L"Fluidité", TARGET_FPS}, {nullptr, FIT}, {nullptr, VSYNC}, {nullptr, PAL60}, {nullptr, FPS}, {nullptr, BACKEND},
    {L"Son", VOLUME}, {nullptr, QUIET_AWAY},
    {L"Succès", RA}, {nullptr, RA_HARDCORE},
    {L"Général", LANGUAGE}, {nullptr, kChoices}, {nullptr, kChoices + 1}};
  static_assert(std::size(kSettingsShown) == kChoices + 2);
  float grid_at = 0, settings_at = 0; // where the lists are scrolled to, following the selection smoothly
  const auto follow = [](float& at, float to) { at = std::abs(to - at) < .3f ? to : at + (to - at) * .28f; return at; };
  Backdrop backdrop;
  static const float kGridY = 308;
  const auto setting_y = [](int shown) { // on the page before it is scrolled
    float y = 64;
    for (int i = 0; i <= shown; ++i) y += (kSettingsShown[i].title ? i ? 38.f : 26.f : 0) + (i ? 35.f : 0);
    return y;
  };
  CardsPage cards;
  cards.owner = hwnd;
  auto open_cards = [&] { // on the card of the chosen game's region
    page = Page::Cards;
    const Game* g = games.empty() ? nullptr : &games[size_t(selected)];
    const wchar_t* appdata = _wgetenv(L"APPDATA");
    const bool own = g && g->patched && appdata;
    g_patched_cards = own ? fs::path(appdata) / "dolnative" / "mods" / g->key.substr(0, g->key.size() - 1) : fs::path();
    cards.owner_game = own ? g->title : L"";
    cards.open(g ? region_index(g->id) : 0);
  };
  if (show_cards) open_cards();
  std::unique_ptr<Run> run;
  int running = -1;
  std::wstring error;
  bool quit = false, hidden = false;
  bool stop_asked = false; // the preparation stops at the second press
  uint64_t deaf_until = 0, last_window_check = 0, next_picture = 0;
  const fs::path picture_wanted = cache_dir() / "covers" / "wanted", picture_made = cache_dir() / "covers" / "made.ppm";
  std::vector<fs::path> dropped;

  // in the background, one game after the other: prepared if it was not, its known shaders compiled. Stopped
  // while a game is launched and played (cleanly: the shader cache is shared), taken up again after it.
  std::unique_ptr<Run> background;
  size_t background_game = 0;
  std::vector<std::string> background_tried; // once per opening of the menu: a failure is not repeated
  const HANDLE stop_shaders = CreateEventW(nullptr, TRUE, FALSE, L"Local\\dolnative-shaders-stop");
  size_t next_background = 0; // scan once per library refresh, never once per rendered frame
  auto start_background = [&] {
    _wputenv_s(L"DOLN_BACKEND", settings.choice[BACKEND] ? widen(kChoiceList[BACKEND].names[size_t(settings.choice[BACKEND])]).c_str() : L"");
    while (next_background < games.size() && !background) {
      const size_t i = next_background++;
      const std::string& key = games[i].key;
      if (games[i].disc || std::find(background_tried.begin(), background_tried.end(), key) != background_tried.end() || !wants_shaders(games[i])) continue;
      background_tried.push_back(key);
      ResetEvent(stop_shaders);
      if (!settings.dolphintool.empty()) SetEnvironmentVariableW(L"DOLPHINTOOL", settings.dolphintool.c_str());
      SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
      for (const wchar_t* name : {L"DOLN_SCALE", L"DOLN_MSAA", L"DOLN_FULLSCREEN"}) SetEnvironmentVariableW(name, nullptr);
      background = std::make_unique<Run>();
      background_game = i;
      if (!background->begin(python() + L" -u \"" + (root / "tools" / "dolnative.py").wstring() + L"\" --shaders \"" + games[i].file.wstring() + L"\"",
                             root, BELOW_NORMAL_PRIORITY_CLASS))
        background.reset();
    }
  };
  auto stop_background = [&] {
    if (!background) return;
    SetEvent(stop_shaders);
    bool compiling;
    {
      std::lock_guard<std::mutex> hold(background->lock);
      compiling = !background->shaders.empty();
    }
    if (compiling) WaitForSingleObject(background->process, 5000);
    if (background->process && !background->poll()) background->cancel();
    background.reset();
    next_background = background_game;
    background_tried.pop_back();
  };
  // the mods of the selected game: tools/mods.py lists, installs... and writes a line per result
  struct Mod { std::string id; std::wstring state, name, author, category, note; }; // state: on, off, - (not installed), jeu (a patch: a game apart)
  const int kModRows = 10;
  std::vector<Mod> mods;
  int mod = 0, mod_top = 0, mod_page = 1, mod_pages = 1;
  std::unique_ptr<Run> mods_run;
  std::string mods_command;
  std::wstring mods_message;
  std::string to_remove; // a patched game takes minutes to make again: asked twice
  bool games_changed = false;
  auto begin_mods = [&](std::unique_ptr<Run>& r, const std::string& command, std::initializer_list<std::wstring> arguments) {
    if (!settings.dolphintool.empty()) SetEnvironmentVariableW(L"DOLPHINTOOL", settings.dolphintool.c_str());
    SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
    std::wstring line = python() + L" -u \"" + (root / "tools" / "mods.py").wstring() + L"\" " + widen(command);
    for (const std::wstring& a : arguments) line += L" \"" + a + L"\"";
    r = std::make_unique<Run>();
    if (!r->begin(line, root)) r.reset(), mods_message = T(L"Python introuvable : installez Python 3 et ajoutez-le au PATH.");
  };
  auto run_mods = [&](const std::string& command, const std::string& argument) { // for the chosen game
    if (mods_run) return; // one thing at a time
    mods_command = command;
    begin_mods(mods_run, command, {games[size_t(selected)].file.wstring(), widen(argument)});
  };
  // the chosen mod's card: what is kept is shown at once, mods.py reads the rest beside the list
  ModCard mod_card;
  std::unique_ptr<Run> card_run;
  auto follow_card = [&] {
    if (page != Page::Mods || mods.empty()) return card_run.reset();
    const Mod& m = mods[size_t(mod)];
    const std::string& key = games[size_t(selected)].key;
    if (mod_card.id != m.id) {
      card_run.reset();
      mod_card.clear();
      mod_card.id = m.id, mod_card.due = SDL_GetTicks() + 250;
      if (!key.empty()) mod_card.load(cache_dir() / "cards" / key.substr(0, key.size() - 1) / (m.id + "." + texts::kCodes[texts::language] + ".txt"));
    }
    if (!mod_card.asked && SDL_GetTicks() >= mod_card.due)
      mod_card.asked = true, begin_mods(card_run, "card", {games[size_t(selected)].file.wstring(), widen(m.id)});
    if (card_run && card_run->poll()) {
      for (const std::wstring& line : card_run->recent) {
        if (line.starts_with(L"fiche\t")) mod_card.load(line.substr(6));
        if (line.starts_with(L"erreur\t") && mod_card.words.empty()) mod_card.words = T(L"Description indisponible : {0}", line.substr(7));
      }
      card_run.reset();
      if (mod_card.words.empty()) mod_card.words = T(L"Description indisponible.");
    }
  };
  // what dolnative keeps on the disk, and what of it can be made again
  struct Item { std::string id; std::wstring name, about; double size; bool can; };
  const int kSpaceRows = 9;
  std::vector<Item> items;
  int item = 0, item_top = 0;
  std::wstring drive;
  double room_left = 0, room_all = 0;
  auto list_space = [&] {
    mods_command = "space";
    begin_mods(mods_run, "space", {});
  };
  auto open_space = [&] {
    if (mods_run && mods_command != "list") return void(mods_message = T(L"Une installation est en cours : attendez sa fin ou arrêtez-la."));
    mods_run.reset();
    page = Page::Space, items.clear(), item = item_top = 0, mods_message.clear(), to_remove.clear(), drive.clear();
    list_space();
  };
  auto list_mods = [&] { run_mods("list", std::to_string(mod_page)); };
  auto open_mods = [&] {
    page = Page::Mods, mods.clear(), mod = mod_top = 0, mod_page = mod_pages = 1, mods_message.clear(), to_remove.clear();
  };
  auto install_file = [&](const fs::path& file) { // for the chosen game (a patch: its original is searched for)
    if (games.empty()) return;
    if (mods_run && mods_command != "list") return void(mods_message = T(L"Une installation est déjà en cours."));
    if (page != Page::Mods) open_mods();
    if (mods_run) mods_run->cancel(), mods_run.reset(); // the list: read again after
    mods_message.clear();
    run_mods("install", narrow(file.wstring()));
  };
  auto mods_done = [&] { // what mods.py wrote
    const std::string command = mods_command;
    std::vector<std::wstring> lines = std::move(mods_run->recent);
    const bool failed = mods_run->code != 0;
    mods_run.reset();
    std::vector<Mod> found;
    std::vector<Item> kept;
    for (const std::wstring& line : lines) {
      std::vector<std::wstring> f(1);
      for (wchar_t c : line)
        if (c == L'\t') f.emplace_back();
        else f.back().push_back(c);
      f.resize(7);
      if (f[0] == L"nettoyé" && mods_message.empty()) mods_message = T(L"Restes d'une opération interrompue effacés : {0} de libérés.", f[1]);
      if (f[0] == L"libéré") mods_message = T(L"{0} : {1} de libérés.", f[1], f[2]), games_changed = true;
      if (f[0] == L"place") drive = f[3], room_left = _wtof(f[1].c_str()), room_all = _wtof(f[2].c_str());
      if (f[0] == L"objet") {
        const std::string key = narrow(f[2]) + "-";
        for (const Game& g : games)
          if (g.key == key) f[3] = f[3].starts_with(f[2]) ? g.title : f[3] + L" (" + g.title + L")";
        kept.push_back({narrow(f[1]), f[3], f[5], _wtof(f[4].c_str()), f[6] == L"oui"});
      }
      if (f[0] == L"mod") found.push_back({narrow(f[1]), f[2], f[3], f[4], f[5], f[6]});
      if (f[0] == L"pages") mod_pages = std::max(1, _wtoi(f[2].c_str()));
      if (f[0] == L"installé") mods_message = T(L"{0} est installé : {1}", f[1], f[2]), games_changed = true;
      if (f[0] == L"retiré") mods_message = T(L"{0} est retiré, {1}", f[1], f[2]), games_changed = true;
      if (f[0] == L"erreur" && (command != "list" || mods_message.empty())) // offline, what was just installed is said all the same
        mods_message = T(command == "list" ? L"GameBanana ne répond pas : {0}" : command == "install" ? L"Mod non installé : {0}" : L"{0}", f[1]);
    }
    if (failed && mods_message.empty()) mods_message = lines.empty() ? T(L"mods.py s'est arrêté") : lines.back();
    if (command == "free") return list_space();
    if (command == "space") {
      items = std::move(kept);
      item = std::clamp(item, 0, std::max(0, int(items.size()) - 1));
      item_top = std::clamp(item_top, std::max(0, item - kSpaceRows + 1), item);
      return;
    }
    std::error_code e;
    if (command != "list" && !fs::exists(games[size_t(selected)].file, e)) return void(page = Page::Home); // the game removed was this one
    if (command != "list") return list_mods();
    mods = std::move(found);
    mod_card.id.clear(); // read again
    mod = std::clamp(mod, 0, std::max(0, int(mods.size()) - 1));
    mod_top = std::clamp(mod_top, std::max(0, mod - kModRows + 1), mod);
  };
  if (!mod_file.empty()) install_file(mod_file);
  int games_language = texts::language; // their titles and descriptions were read in
  auto rescan = [&] {
    games_language = texts::language;
    stop_background(); // its game's place in the list changes
    const fs::path keep = games.empty() ? fs::path() : games[size_t(selected)].file;
    for (Game& g : games) SDL_DestroyTexture(g.texture), SDL_DestroyTexture(g.tile);
    backdrop.clear();
    games = find_games(settings.folders);
    next_background = 0;
    make_textures();
    selected = 0;
    for (size_t i = 0; i < games.size(); ++i)
      if (games[i].file == keep) selected = int(i);
  };
  auto launch = [&](int i) {
    stop_background();
    const Game& g = games[size_t(i)];
    std::wstring command = python() + L" -u \"" + (root / "tools" / "dolnative.py").wstring() + L"\" \"" + g.file.wstring() + L"\"";
    const int* c = settings.choice;
    auto pass = [](const wchar_t* name, const char* value) {
      SetEnvironmentVariableW(name, value && *value ? widen(value).c_str() : nullptr);
    };
    // a setting at its first value passes nothing: the game as it is
    pass(L"DOLN_SCALE", c[SCALE] ? kChoiceList[SCALE].names[c[SCALE]] : nullptr);
    pass(L"DOLN_ASPECT", c[ASPECT] ? kChoiceList[ASPECT].names[c[ASPECT]] : nullptr);
    pass(L"DOLN_SIDES", c[SIDES] ? "black" : nullptr);
    pass(L"DOLN_FILTER", c[FILTER] ? kChoiceList[FILTER].names[c[FILTER]] : nullptr);
    pass(L"DOLN_MSAA", c[MSAA] ? kChoiceList[MSAA].names[c[MSAA]] : nullptr);
    pass(L"DOLN_ANISOTROPY", c[ANISOTROPY] ? kChoiceList[ANISOTROPY].names[c[ANISOTROPY]] : nullptr);
    pass(L"DOLN_FULLSCREEN", c[FULLSCREEN] ? "1" : nullptr);
    pass(L"DOLN_VSYNC", c[VSYNC] ? "1" : nullptr);
    pass(L"DOLN_VOLUME", c[VOLUME] ? kChoiceList[VOLUME].names[c[VOLUME]] : nullptr);
    pass(L"DOLN_QUIET_AWAY", c[QUIET_AWAY] ? "1" : nullptr);
    pass(L"DOLN_FIT", c[FIT] ? kChoiceList[FIT].names[c[FIT]] : nullptr);
    pass(L"DOLN_PAL60", c[PAL60] ? "1" : nullptr);
    pass(L"DOLN_TARGET_FPS", c[TARGET_FPS] ? kChoiceList[TARGET_FPS].names[c[TARGET_FPS]] : nullptr);
    pass(L"DOLN_SMS_FPS", c[TARGET_FPS] ? kChoiceList[TARGET_FPS].names[c[TARGET_FPS]] : nullptr);
    pass(L"DOLN_FPS", c[FPS] ? "1" : nullptr);
    pass(L"DOLN_BACKEND", c[BACKEND] ? kChoiceList[BACKEND].names[c[BACKEND]] : nullptr);
    pass(L"DOLN_CONSOLE", c[CONSOLE] ? "1" : nullptr);
    SetEnvironmentVariableW(L"DOLN_TITLE", g.title.empty() ? nullptr : g.title.c_str()); // shown by the in-game menu
    pass(L"DOLN_RA", c[RA] ? "0" : nullptr);
    pass(L"DOLN_RA_HARDCORE", c[RA_HARDCORE] ? "1" : nullptr);
    std::error_code none;
    fs::create_directories(picture_wanted.parent_path(), none);
    fs::remove(picture_made, none), fs::remove(picture_wanted, none); // of a game closed before it answered
    SetEnvironmentVariableW(L"AURORA_SHOT_REQ", picture_wanted.c_str());
    next_picture = 0;
    if (!settings.dolphintool.empty()) SetEnvironmentVariableW(L"DOLPHINTOOL", settings.dolphintool.c_str());
    SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
    run = std::make_unique<Run>();
    running = i;
    page = Page::Launch;
    error.clear(), stop_asked = false;
    if (!run->begin(command, root)) error = T(L"Python introuvable : installez Python 3 et ajoutez-le au PATH."), run->finished = true;
  };
  auto back_home = [&] {
    if (running >= 0) games[size_t(running)].ready = is_ready(games[size_t(running)]);
    run.reset();
    running = -1;
    page = Page::Home;
    settings = load_settings(); // the in-game menu (F1) may have changed them
    rescan(); // a first launch converted the disc: its banner can be read now
  };
  auto change = [&](int delta) { // the chosen setting's value
    if (option < kChoices) {
      const int n = int(kChoiceList[option].values.size());
      int& value = settings.choice[option];
      value = (value + delta + n) % n;
      if (option == PRESET && !value) value = delta < 0 ? n - 1 : 1; // "custom" is seen, not chosen
      if (option == PRESET) {
        const int* p = kPresets[value - 1];
        settings.choice[SCALE] = p[0], settings.choice[MSAA] = p[1], settings.choice[ANISOTROPY] = p[2];
      }
      settings.choice[PRESET] = preset_of(settings.choice);
      save_settings(settings);
      if (option == BACKEND) stop_background(), background_tried.clear(), next_background = 0; // its own shaders
      apply_language(settings);
    }
  };

  auto add_folder = [&] {
    const std::wstring d = pick(true, hwnd);
    if (!d.empty() && std::find(settings.folders.begin(), settings.folders.end(), d) == settings.folders.end())
      settings.folders.push_back(d), save_settings(settings), rescan();
    deaf_until = SDL_GetTicks() + 300;
  };
  auto tab_of = [&] {
    return page == Page::Home ? TAB_HOME : page == Page::Mods ? TAB_MODS : page == Page::Cards ? TAB_CARDS : page == Page::Settings ? TAB_SETTINGS : TAB_SPACE;
  };
  auto go = [&](Action tab) { // to another page, whatever this one was doing
    if (tab == tab_of() || (tab == TAB_MODS && games.empty())) return;
    if (mods_run && mods_command != "list" && mods_command != "space") {
      if (page == Page::Mods) mods_message = T(L"Une installation est en cours : attendez sa fin ou arrêtez-la.");
      return;
    }
    if (page == Page::Mods || page == Page::Space) {
      if (mods_run) mods_run->cancel(), mods_run.reset();
      mods_message.clear(), to_remove.clear();
    }
    if (page == Page::Cards) cards.ask.reset(), cards.clear();
    const bool language_changed = page == Page::Settings && games_language != texts::language;
    page = Page::Home;
    if (language_changed) rescan();
    if (tab == TAB_MODS) open_mods(), list_mods();
    if (tab == TAB_CARDS) open_cards();
    if (tab == TAB_SETTINGS) page = Page::Settings;
    if (tab == TAB_SPACE) open_space();
  };

  auto act = [&](Action a) {
    if (a == NONE || SDL_GetTicks() < deaf_until) return;
    if (page != Page::Launch && !(page == Page::Cards && cards.ask)) {
      if (a == TAB_BEFORE || a == TAB_AFTER) {
        const int n = int(std::size(kTabs)), at = int(std::find(kTabs, kTabs + n, tab_of()) - kTabs);
        a = kTabs[(at + (a == TAB_AFTER ? 1 : n - 1)) % n];
        if (a == TAB_MODS && games.empty()) a = tab_of() == TAB_HOME ? TAB_CARDS : TAB_HOME;
      }
      if (std::find(std::begin(kTabs), std::end(kTabs), a) != std::end(kTabs)) return go(a);
    }
    const int count = int(games.size());
    if (page == Page::Home) {
      if (a == QUIT) quit = true;
      if (a == Y) return go(TAB_SETTINGS);
      if (a == REFRESH) return rescan();
      if (!count) {
        if (a == A) add_folder();
        return;
      }
      const int line = selected / kColumns, lines = (count + kColumns - 1) / kColumns;
      if (a == UP && line) selected -= kColumns;
      if (a == DOWN && line < lines - 1) selected = std::min(count - 1, selected + kColumns);
      if (a == LEFT_) selected = (selected + count - 1) % count;
      if (a == RIGHT_) selected = (selected + 1) % count;
      if (a == SCROLL_UP) selected = std::max(selected % kColumns, selected - 2 * kColumns);
      if (a == SCROLL_DOWN) selected = std::min(count - 1, selected + 2 * kColumns);
      if (a == A) launch(selected);
      if (a == X) go(TAB_MODS);
    } else if (page == Page::Settings) {
      if (a == Y && option >= kChoices) a = DEL; // the controller's button for it, as shown below
      if (a == B || a == Y || a == QUIT) return go(TAB_HOME);
      int at = int(std::find_if(std::begin(kSettingsShown), std::end(kSettingsShown), [&](const auto& x) { return x.option == option; }) - kSettingsShown);
      if (a == UP) at = (at + kOptions - 1) % kOptions;
      if (a == DOWN) at = (at + 1) % kOptions;
      if (a == SCROLL_UP) at = std::max(0, at - 6);
      if (a == SCROLL_DOWN) at = std::min(kOptions - 1, at + 6);
      option = kSettingsShown[at].option;
      if (a == LEFT_) change(-1);
      if (a == RIGHT_) change(1);
      if (a == A && option < kChoices) change(1);
      if (a == A && option == kChoices) add_folder();
      if (a == DEL && option == kChoices && !settings.folders.empty())
        settings.folders.pop_back(), save_settings(settings), rescan();
      if (a == A && option == kChoices + 1) {
        const std::wstring f = pick(false, hwnd);
        if (!f.empty()) settings.dolphintool = f, save_settings(settings);
        deaf_until = SDL_GetTicks() + 300;
      }
      if (a == DEL && option == kChoices + 1) settings.dolphintool.clear(), save_settings(settings);
    } else if (page == Page::Space) {
      if (mods_run && mods_command == "free") return; // whole or not at all
      if (a == B || a == QUIT) {
        mods_run.reset(), mods_message.clear(), to_remove.clear();
        page = Page::Home;
      }
      const int n = int(items.size());
      if (!n || mods_run) return;
      const std::string asked = std::exchange(to_remove, "");
      mods_message.clear();
      if (a == UP) item = (item + n - 1) % n;
      if (a == DOWN) item = (item + 1) % n;
      if (a == LEFT_ || a == SCROLL_UP) item = std::max(0, item - kSpaceRows);
      if (a == RIGHT_ || a == SCROLL_DOWN) item = std::min(n - 1, item + kSpaceRows);
      item_top = std::clamp(item_top, std::max(0, item - kSpaceRows + 1), item);
      const Item& i = items[size_t(item)];
      if (a != A && a != DEL && a != Y) return;
      if (!i.can) return void(mods_message = T(L"Gardé : dolnative ne saurait pas le refaire."));
      if (asked != i.id)
        return void((to_remove = i.id, mods_message = T(L"Entrée / A encore une fois pour effacer « {0} » et libérer {1}.", i.name, size_text(i.size))));
      stop_background(); // it may be what is prepared now
      mods_command = "free";
      begin_mods(mods_run, "free", {widen(i.id)});
    } else if (page == Page::Mods) {
      if (a == SCROLL_UP || a == SCROLL_DOWN) return void(mod_card.scroll = std::clamp(mod_card.scroll + (a == SCROLL_UP ? -60 : 60), 0.f, mod_card.room));
      if (a == B || a == X || a == QUIT) {
        if (mods_run) mods_run->cancel(), mods_run.reset();
        page = Page::Home;
      }
      const int n = int(mods.size());
      if (a == UP && n) mod = (mod + n - 1) % n;
      if (a == DOWN && n) mod = (mod + 1) % n;
      mod_top = std::clamp(mod_top, std::max(0, mod - kModRows + 1), mod);
      if (mods_run) return;
      if (a == OPEN) {
        std::wstring all;
        const std::wstring kind = T(L"Patchs et archives de mods");
        for (const wchar_t* x : kModExts) all += (all.empty() ? L"*" : L";*") + std::wstring(x);
        const std::wstring f = pick(false, hwnd, {}, {kind.c_str(), all.c_str()});
        deaf_until = SDL_GetTicks() + 300;
        if (!f.empty()) install_file(f);
        return;
      }
      if ((a == LEFT_ && mod_page > 1) || (a == RIGHT_ && mod_page < mod_pages))
        mod_page += a == RIGHT_ ? 1 : -1, mod = mod_top = 0, mods_message.clear(), list_mods();
      if (!n) return;
      const Mod& m = mods[size_t(mod)];
      const std::string asked = std::exchange(to_remove, "");
      if (a == A || a == DEL || a == Y) mods_message.clear();
      if (m.state == L"jeu") {
        if (a == A) mods_message = T(L"Ce mod est un jeu à part : il se lance depuis la liste des jeux.");
        if ((a == DEL || a == Y) && asked != m.id)
          to_remove = m.id, mods_message = T(L"Suppr / Y encore une fois pour retirer « {0} » de la liste (ses sauvegardes sont gardées).", m.name);
        else if (a == DEL || a == Y) run_mods("remove", m.id);
        return;
      }
      if (a == A) run_mods(m.state == L"-" ? "install" : m.state == L"on" ? "disable" : "enable", m.id);
      if ((a == DEL || a == Y) && m.state != L"-") run_mods("remove", m.id);
    } else if (page == Page::Cards) {
      cards.act(a);
      if (cards.leave) page = Page::Home;
      deaf_until = SDL_GetTicks() + 20; // after a dialog, what was typed in it
    } else if (page == Page::Launch && run) {
      if (run->finished && (a == A || a == B || a == QUIT)) back_home();
      else if (!run->finished && (a == B || a == QUIT) && stop_asked) run->cancel();
      else stop_asked = !run->finished && (a == B || a == QUIT);
    }
  };

  // a direction held on the controller: again and again after a moment, as a key of the keyboard
  Action held = NONE;
  uint64_t held_again = 0;
  const auto hold = [&](Action a) {
    if (a == held) return NONE;
    held = a, held_again = SDL_GetTicks() + 400;
    return a;
  };
  while (!quit) {
    SDL_Event e;
    const bool busy = page == Page::Launch && run && !run->finished;
    while (busy && hidden ? SDL_WaitEventTimeout(&e, 250) : SDL_PollEvent(&e)) {
      Action a = NONE;
      if (e.type == SDL_EVENT_QUIT) { // the window's cross closes, on every page
        if (mods_run && mods_command == "free") continue; // whole or not at all
        if (busy && !hidden && !stop_asked) stop_asked = true;
        else quit = true;
        continue;
      }
      if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED && page == Page::Cards) cards.read(); // written meanwhile by a game or another menu
      if (e.type == SDL_EVENT_KEY_DOWN) {
        switch (e.key.key) {
        case SDLK_UP: a = UP; break;
        case SDLK_DOWN: a = DOWN; break;
        case SDLK_LEFT: a = LEFT_; break;
        case SDLK_RIGHT: a = RIGHT_; break;
        case SDLK_PAGEUP: a = SCROLL_UP; break;
        case SDLK_PAGEDOWN: a = SCROLL_DOWN; break;
        case SDLK_TAB: a = e.key.mod & SDL_KMOD_SHIFT ? TAB_BEFORE : TAB_AFTER; break;
        case SDLK_E: a = TAB_SPACE; break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: a = A; break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: a = page == Page::Home ? QUIT : B; break;
        case SDLK_R: a = Y; break;
        case SDLK_DELETE: a = DEL; break;
        case SDLK_M: a = X; break;
        case SDLK_C: a = TAB_CARDS; break;
        case SDLK_O: a = OPEN; break;
        case SDLK_F5: a = REFRESH; break;
        default: break;
        }
        g_pad = false;
      }
      if (e.type == SDL_EVENT_GAMEPAD_ADDED) SDL_OpenGamepad(e.gdevice.which);
      if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && !hidden) {
        const bool cube = SDL_GetGamepadTypeForID(e.gbutton.which) == SDL_GAMEPAD_TYPE_GAMECUBE; // its B is on the left of its A
        switch (e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: a = hold(UP); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: a = hold(DOWN); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: a = hold(LEFT_); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: a = hold(RIGHT_); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: a = A; break;
        case SDL_GAMEPAD_BUTTON_EAST: a = cube ? X : B; break;
        case SDL_GAMEPAD_BUTTON_WEST: a = cube ? B : X; break;
        case SDL_GAMEPAD_BUTTON_NORTH: a = Y; break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: a = TAB_BEFORE; break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: a = TAB_AFTER; break;
        case SDL_GAMEPAD_BUTTON_BACK: a = page == Page::Mods ? OPEN : REFRESH; break;
        default: break;
        }
      }
      if (e.type == SDL_EVENT_GAMEPAD_BUTTON_UP && e.gbutton.button >= SDL_GAMEPAD_BUTTON_DPAD_UP && e.gbutton.button <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT) held = NONE;
      if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && !hidden) {
        static int stick[2] = {}, trigger[2] = {};
        const int v = e.gaxis.value, axis = e.gaxis.axis;
        if (axis == SDL_GAMEPAD_AXIS_LEFTX || axis == SDL_GAMEPAD_AXIS_LEFTY) {
          const int way = v > 18000 ? 1 : v < -18000 ? -1 : 0, i = axis == SDL_GAMEPAD_AXIS_LEFTY;
          if (way != stick[i] && std::abs(v) > 9000 == (way != 0)) {
            stick[i] = way;
            if (way) a = hold(i ? way > 0 ? DOWN : UP : way > 0 ? RIGHT_ : LEFT_);
            else held = NONE;
          }
        }
        if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
          const int i = axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, down = v > 16000;
          if (down && !trigger[i]) a = i ? SCROLL_DOWN : SCROLL_UP;
          trigger[i] = down;
        }
        if (a != NONE) g_pad = true;
      }
      if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && !hidden) g_pad = true;
      if (e.type == SDL_EVENT_MOUSE_MOTION) {
        g_mouse_x = (e.motion.x * SDL_GetWindowPixelDensity(window) - g_ox) / g_k;
        g_mouse_y = (e.motion.y * SDL_GetWindowPixelDensity(window) - g_oy) / g_k;
      }
      // the mouse: a tab, a button or a key's name pressed, a row chosen with a click and entered with a double click
      if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
        const float x = (e.button.x * SDL_GetWindowPixelDensity(window) - g_ox) / g_k;
        const float y = (e.button.y * SDL_GetWindowPixelDensity(window) - g_oy) / g_k;
        g_pad = false;
        if (!(page == Page::Cards && cards.ask))
          for (const Spot& at : g_spots)
            if (inside(x, y, at.at.x, at.at.y, at.at.w, at.at.h)) a = at.action;
        if (a != NONE) {
          act(a);
          continue;
        }
        if (page == Page::Home && y >= kGridY - 4 && y < kH - 38)
          for (size_t i = 0; i < games.size(); ++i)
            if (inside(x, y, 26 + float(i % kColumns) * (kTileW + 10), kGridY + float(i / kColumns) * (kTileH + 10) - grid_at, kTileW, kTileH)) {
              if (selected == int(i) && e.button.clicks >= 2) a = A;
              selected = int(i);
            }
        if (page == Page::Cards) cards.click(x, y, e.button.clicks >= 2);
        if (page == Page::Mods)
          for (int r = 0; r < kModRows && mod_top + r < int(mods.size()); ++r)
            if (inside(x, y, 26, 64 + r * 40.f, 420, 37)) {
              if (mod == mod_top + r && e.button.clicks >= 2) a = A;
              mod = mod_top + r;
            }
        if (page == Page::Space && !mods_run)
          for (int r = 0; r < kSpaceRows && item_top + r < int(items.size()); ++r)
            if (inside(x, y, 26, 92 + r * 40.f, kW - 52, 37)) {
              if (item == item_top + r && e.button.clicks >= 2) a = A;
              else to_remove.clear(), mods_message.clear();
              item = item_top + r;
            }
        if (page == Page::Settings && y >= 60 && y < kH - 38)
          for (int r = 0; r < kOptions; ++r)
            if (const int o = kSettingsShown[r].option; inside(x, y, 26, setting_y(r) - settings_at, 560, 32)) {
              if (option == o) a = o < kChoices ? (x > 330 && x < 450 ? LEFT_ : RIGHT_) : A;
              option = o;
            }
      }
      if (e.type == SDL_EVENT_DROP_FILE && !hidden && !run) dropped.push_back(widen(e.drop.data)); // saves or a mod dropped on the window, all at once
      if (e.type == SDL_EVENT_DROP_COMPLETE && !dropped.empty() && is_mod(dropped[0])) {
        // shortcut: one mod at a time, the first; a queue if several are ever dropped together
        install_file(dropped[0]);
        dropped.clear();
      }
      if (e.type == SDL_EVENT_DROP_COMPLETE && !dropped.empty()) {
        if (page != Page::Cards) open_cards();
        cards.ask.reset();
        cards.bring_in(gather(dropped), false);
        dropped.clear();
      }
      if (e.type == SDL_EVENT_MOUSE_WHEEL) {
        const bool on_card = page == Page::Mods && g_mouse_x > 450;
        a = e.wheel.y > 0 ? (on_card ? SCROLL_UP : UP) : e.wheel.y < 0 ? (on_card ? SCROLL_DOWN : DOWN) : NONE;
      }
      act(a);
    }
    if (held != NONE && !hidden && SDL_GetTicks() >= held_again) held_again = SDL_GetTicks() + 90, act(held);

    // the game's window up: the menu hides; dolnative.py gone: it comes back
    if (background && background->poll()) {
      games[background_game].ready = is_ready(games[background_game]);
      background.reset();
    }
    if (mods_run && mods_run->poll()) mods_done();
    follow_card();
    if (games_changed && !run) games_changed = false, rescan();
    if (!background && !run && !ask_folder && !(mods_run && mods_command == "free")) start_background();
    if (page == Page::Launch && run) {
      const bool done = run->poll();
      if (!done && !hidden && SDL_GetTicks() - last_window_check > 500) {
        last_window_check = SDL_GetTicks();
        if (run->game_window()) SDL_HideWindow(window), hidden = true;
      }
      bool preparing = false;
      { std::lock_guard<std::mutex> hold(run->lock); preparing = !run->playing; }
      if (hidden && !done && preparing && !run->game_window()) // a module it made is being translated: its steps are shown
        SDL_ShowWindow(window), SDL_RaiseWindow(window), hidden = false, deaf_until = SDL_GetTicks() + 400;
      if (hidden && !done) { // what it shows, asked now and then: the last one is its picture in the list
        const Game& g = games[size_t(running)];
        std::error_code none;
        if (fs::exists(picture_made, none) && keep_cover(picture_made, g)) fs::remove(picture_made, none);
        if (!next_picture) next_picture = SDL_GetTicks() + 60000;
        if (SDL_GetTicks() >= next_picture && !cover_path(g).empty()) {
          next_picture = SDL_GetTicks() + 120000;
          std::ofstream(picture_wanted, std::ios::binary) << narrow(picture_made.wstring());
        }
      }
      if (done && hidden) {
        SDL_ShowWindow(window), SDL_RaiseWindow(window), hidden = false;
        deaf_until = SDL_GetTicks() + 400; // the game's last key presses are not for the menu
        if (run->code == 0 || run->cancelled) back_home();
      }
      if (done && !hidden && run && (run->cancelled || (run->code == 0 && run->playing))) back_home();
    }
    if (hidden) continue;

    int w = 0, h = 0;
    SDL_GetRenderOutputSize(g_renderer, &w, &h);
    g_k = std::min(w / kW, h / kH), g_ox = (w - kW * g_k) / 2, g_oy = (h - kH * g_k) / 2;
    color(kInk);
    SDL_RenderClear(g_renderer);
    g_spots.clear();

    if (page == Page::Home) {
      if (games.empty()) {
        top_bar(TAB_HOME);
        text(kW / 2, 176, T(L"Aucun jeu trouvé"), {28, kText, true, false, false, CENTER});
        std::wstring where;
        for (const auto& d : settings.folders) where += (where.empty() ? L"" : L", ") + d;
        text(kW / 2, 222, T(L"Dossiers lus : {0}. Ajoutez-en dans les réglages.", where.empty() ? T(L"aucun") : where),
             {14, kMuted, false, false, true, CENTER}, 700);
        button(kW / 2 - 100, 280, A, T(L"Ajouter un dossier"), true);
        bottom_bar({{Y, T(L"Réglages")}, {REFRESH, T(L"Relire les dossiers")}, {QUIT, T(L"Quitter")}});
      } else {
        const Game& g = games[size_t(selected)];
        backdrop.show(g);
        backdrop.draw(330);
        // the list, on whole lines
        const int lines = (int(games.size()) + kColumns - 1) / kColumns, line = selected / kColumns;
        const float step = kTileH + 10, wanted = std::clamp(float(line) - 1, 0.f, std::max(0.f, lines - 2.f)) * step;
        follow(grid_at, std::clamp(wanted, std::max(0.f, (line - 1) * step), line * step));
        clip(0, kGridY - 6, kW, kH - 36 - kGridY + 6);
        bool read = false; // one picture a frame
        for (int pass = 0; pass < 2; ++pass) // the chosen one over its neighbours
          for (size_t i = 0; i < games.size(); ++i) {
            const bool on = int(i) == selected;
            const float y = kGridY + float(i / kColumns) * step - grid_at, x = 26 + float(i % kColumns) * (kTileW + 10);
            if (on != (pass == 1) || y > kH || y + kTileH < kGridY - 10) continue;
            Game& t = games[i];
            if (!t.tile_read && !read) read = t.tile_read = true, t.tile = tile_texture(t);
            const float grow = on ? 3.f : 0.f;
            if (on) panel(x - grow - 2, y - grow - 2, kTileW + 2 * grow + 4, kTileH + 2 * grow + 4, kSilver, 255, 9);
            if (t.tile) {
              const SDL_FRect r = px(x - grow, y - grow, kTileW + 2 * grow, kTileH + 2 * grow);
              SDL_RenderTexture(g_renderer, t.tile, nullptr, &r);
              fade(px(x - grow, y + kTileH - 40, kTileW + 2 * grow, 34 + grow), kInk, 0, .88f);
              panel(x - grow, y + kTileH - 14, kTileW + 2 * grow, 14 + grow, kInk, 224, 6);
            } else {
              panel(x - grow, y - grow, kTileW + 2 * grow, kTileH + 2 * grow, tint(t), 255, 7);
              banner(t, x + 11, y + 12, kTileW - 22);
            }
            text(x + kTileW / 2, y + kTileH - 19, t.title, {11.5f, kText, true, false, false, CENTER}, kTileW - 14);
            if (!t.ready) panel(x + kTileW - 13, y + 6, 7, 7, kTodo, 255, 3.5f);
          }
        no_clip();
        scrollbar(kW - 16, kGridY, 2 * step - 10, grid_at, 2 * step, lines * step);
        // the chosen one
        clip(0, 60, kW, 186);
        float y = 68;
        y += text(26, y, g.title, {30, kText, true, false, true}, 560) + 2;
        std::wstring about = g.maker;
        const auto add = [&](const std::wstring& s) { about += (about.empty() ? L"" : L"  ·  ") + s; };
        if (g.patched) add(T(L"Mod de {0} · cartes mémoire à part", widen(g.base)));
        else add(g.id.empty() ? T(L"Disque non lu (archive)") : widen(g.id));
        if (g.disc) add(T(L"disque {0}", g.disc + 1));
        if (g.version) add(T(L"révision {0}", g.version));
        y += text(26, y, about, {13, kMuted}, 560) + 8;
        // shortcut: the disc cannot be changed while playing; gone once the engine opens the other image
        const bool two = !g.id.empty() && std::any_of(games.begin(), games.end(), [&](const Game& o) { return o.id == g.id && o.disc != g.disc; });
        text(26, y, two ? T(L"Ce jeu est sur deux disques : dolnative ne sait pas encore changer de disque pendant la partie.") : g.description,
             {14.5f, kSoft, false, false, true}, 470);
        no_clip();
        const float w = button(26, 254, A, T(L"Jouer"), true);
        const float after = 26 + w + 10 + button(26 + w + 10, 254, X, T(L"Mods"), false) + 18;
        panel(after, 268, 8, 8, g.ready ? kReady : kTodo, 255, 4);
        text(after + 15, 262, T(g.ready ? L"Prêt à jouer" : L"Première fois : quelques minutes de préparation"), {13.5f, kSoft}, 420);
        if (!g.tile && g.tile_read && g.texture) banner(g, 616, 108, 300);
        top_bar(TAB_HOME, count(games.size(), L"{0} jeu", L"{0} jeux"));
        std::wstring doing;
        if (background) {
          std::lock_guard<std::mutex> lock(background->lock);
          const std::wstring what = !background->shaders.empty() ? T(L"compilation des shaders {0}", background->shaders)
                                    : background->steps.empty() ? T(L"lecture du disque") : step_name(background->steps.back().name);
          doing = T(L"{0} : {1}…", games[background_game].title, what);
        }
        bottom_bar({{A, T(L"Jouer")}, {X, T(L"Mods")}, {Y, T(L"Réglages")}, {REFRESH, T(L"Relire les dossiers")}, {QUIT, T(L"Quitter")}}, doing);
      }
    } else if (page == Page::Settings) {
      const int at = int(std::find_if(std::begin(kSettingsShown), std::end(kSettingsShown), [&](const auto& x) { return x.option == option; }) - kSettingsShown);
      const float all = setting_y(kOptions - 1) + 42 - 60, seen = kH - 36 - 60, here = setting_y(at) - 60;
      follow(settings_at, std::clamp(here - seen / 2 + 16, 0.f, all - seen));
      clip(0, 60, kW, seen);
      for (int r = 0; r < kOptions; ++r) {
        const int o = kSettingsShown[r].option;
        const float y = setting_y(r) - settings_at;
        if (kSettingsShown[r].title) text(30, y - 24, T(kSettingsShown[r].title), {13.5f, kAzure, true});
        const bool on = o == option;
        row(26, y, 560, 32, on);
        std::wstring label, value;
        bool changed = false;
        if (o < kChoices) {
          const bool ruled = console_rules(settings.choice, o);
          label = T(kChoiceList[o].label), value = ruled ? T(L"Console d'origine") : T(kChoiceList[o].values[size_t(settings.choice[o])]);
          changed = settings.choice[o] != 0 && !ruled;
          if (on) value = L"‹   " + value + L"   ›";
        } else if (o == kChoices) {
          label = T(L"Dossiers des jeux");
          for (const auto& d : settings.folders) value += (value.empty() ? L"" : L" ; ") + d;
          if (value.empty()) value = T(L"aucun");
        } else {
          label = T(L"DolphinTool (disques .rvz)");
          value = settings.dolphintool.empty() ? T(L"cherché dans Program Files") : settings.dolphintool;
        }
        text(40, y + 6, label, {14, on ? kDark : kText, true}, 262);
        text(574, y + 6, value, {14, on ? kDark : changed ? kAzure : kSoft, on || changed, false, false, RIGHT}, 262);
      }
      no_clip();
      scrollbar(592, 64, seen - 10, settings_at, seen, all);
      const std::wstring about = option < kChoices ? T(kChoiceList[option].about)
                         : option == kChoices ? T(L"Les dossiers où chercher les disques (.iso, .gcm, .rvz, .wia, .gcz, .zip, .7z). "
                                                  L"Entrée : ajouter un dossier ; Suppr : retirer le dernier.")
                                              : T(L"L'outil de Dolphin qui convertit une fois les disques compressés (.rvz) en ISO. "
                                                  L"Entrée : le choisir ; Suppr : revenir à la recherche automatique.");
      float y = 90;
      y += text(628, y, option < kChoices ? T(kChoiceList[option].label) : T(option == kChoices ? L"Dossiers des jeux" : L"DolphinTool (disques .rvz)"),
                {21, kText, true, false, true}, 300) + 10;
      y += text(628, y, about, {14.5f, kSoft, false, false, true}, 300) + 18;
      if (option < kChoices) // all its values, the one in use lit
        for (size_t v = 0; v < kChoiceList[option].values.size(); ++v, y += 24) {
          const bool used = int(v) == settings.choice[option];
          panel(628, y + 6, 8, 8, used ? kAzure : 0x3A4064, 255, 4);
          text(646, y, T(kChoiceList[option].values[v]), {13.5f, used ? kText : kMuted, used}, 280);
        }
      text(628, 410, T(L"Tout est désactivé par défaut : le jeu tel que la console l'affiche. Les réglages valent pour tous les jeux ; "
                       L"en jeu, F1 (Select + Start à la manette) ouvre un menu qui change l'affichage tout de suite."), {12, kMuted, false, false, true}, 300);
      top_bar(TAB_SETTINGS);
      if (option < kChoices) bottom_bar({{RIGHT_, T(L"Changer")}, {B, T(L"Retour")}});
      else bottom_bar({{A, T(L"Choisir")}, {DEL, T(L"Retirer")}, {B, T(L"Retour")}});
    } else if (page == Page::Mods) {
      backdrop.show(games[size_t(selected)]);
      backdrop.draw(330, .35f);
      top_bar(TAB_MODS, games[size_t(selected)].title);
      if (mods.empty())
        text(kW / 2, 220, T(mods_run && mods_command == "install" ? L"Installation en cours…" : mods_run ? L"Lecture de GameBanana…" : L"Aucun mod trouvé pour ce jeu"), {20, 0xFFFFFF, true, false, false, CENTER});
      for (int r = 0; r < kModRows && mod_top + r < int(mods.size()); ++r) {
        const Mod& m = mods[size_t(mod_top + r)];
        const float y = 64 + r * 40.f;
        const bool on = mod_top + r == mod;
        row(26, y, 420, 37, on);
        text(38, y + 3, m.name, {14, on ? kDark : kText, true}, 306);
        text(38, y + 21, m.author + (m.category.empty() ? L"" : L" · " + m.category) + (m.note.empty() ? L"" : L" · " + m.note), {11.5f, on ? 0x55587F : kMuted}, 396);
        const bool installed = m.state != L"-";
        text(436, y + 4, T(m.state == L"on" ? L"✓ Actif" : m.state == L"jeu" ? L"Jeu à part" : installed ? L"Désactivé" : L"Installer"),
             {12.5f, on ? kDark : m.state == L"on" || m.state == L"jeu" ? kReady : installed ? kTodo : kMuted, true, false, false, RIGHT});
      }
      if (!mods.empty()) {
        const Mod& m = mods[size_t(mod)];
        const Game* shown = &games[size_t(selected)];
        for (const Game& g : games)
          if (g.patched && g.key == m.id + "~") shown = &g;
        mod_card.draw(m.name, T(m.state == L"on" ? L"✓ Installé et actif" : m.state == L"off" ? L"Installé, désactivé"
                                : m.state == L"jeu" ? L"✓ Installé : un jeu à part, dans la liste des jeux" : L"Pas installé"),
                      m.state == L"-" ? kMuted : m.state == L"off" ? kTodo : kReady, *shown);
      }
      std::wstring say = mods_message;
      if (mods_run && mods_command == "install") {
        std::lock_guard<std::mutex> hold(mods_run->lock);
        say = T(L"Installation : {0}", mods_run->recent.empty() ? T(L"lecture du mod…") : mods_run->recent.back());
      } else if (mods_run && !mods.empty()) {
        say = T(L"Lecture de GameBanana…");
      }
      float size = 13; // smaller when it would take more than two lines
      while (size > 10 && g_texts.get(say, int(size * g_k + 0.5f), false, false, int((kW - 300) * g_k), true).h > 37 * g_k) size -= 0.5f;
      text(30, 466, say, {size, kTodo, false, false, true}, kW - 300);
      std::error_code e;
      if (const auto s = fs::space(cache_dir(), e); !e)
        text(kW - 120, 474, T(L"{0} libres", size_text(double(s.available))), {13, kMuted, false, false, false, RIGHT});
      text(kW - 30, 474, T(L"Page {0} / {1}", mod_page, mod_pages), {13, kMuted, false, false, false, RIGHT});
      if (mods_run && mods_command == "install") bottom_bar({{B, T(L"Arrêter l'installation")}});
      else bottom_bar({{A, T(L"Installer, activer")}, {DEL, T(L"Retirer")}, {OPEN, T(L"Fichier…")}, {RIGHT_, T(L"Page")}, {SCROLL_DOWN, T(L"Lire la suite")}, {B, T(L"Retour")}});
    } else if (page == Page::Space) {
      top_bar(TAB_SPACE);
      double all = 0, can = 0;
      for (const Item& i : items) all += i.size, can += i.can ? i.size : 0;
      if (items.empty()) text(kW / 2, 220, T(mods_run ? L"Calcul de la place prise…" : L"dolnative n'a rien gardé sur le disque"), {20, 0xFFFFFF, true, false, false, CENTER});
      else text(30, 66, T(L"Disque {0} {1} libres sur {2} · dolnative y prend {3}, dont {4} à libérer", drive, size_text(room_left), size_text(room_all), size_text(all), size_text(can)), {14, 0xFFFFFF, true}, kW - 60);
      for (int r = 0; r < kSpaceRows && item_top + r < int(items.size()); ++r) {
        const Item& i = items[size_t(item_top + r)];
        const float y = 92 + r * 40.f;
        const bool on = item_top + r == item;
        row(26, y, kW - 52, 37, on);
        text(40, y + 3, i.name, {14, on ? kDark : kText, true}, 640);
        text(40, y + 21, i.about, {11.5f, on ? 0x55587F : kMuted}, 780);
        text(kW - 40, y + 3, size_text(i.size), {14, on ? kDark : kText, true, false, false, RIGHT});
        text(kW - 40, y + 21, T(i.can ? L"Libérer" : L"Gardé"), {11.5f, on ? kDark : i.can ? kTodo : kMuted, true, false, false, RIGHT});
      }
      text(30, 458, mods_run && mods_command == "free" ? T(L"Effacement en cours…") : mods_run && !items.empty() ? T(L"Calcul de la place prise…") : mods_message,
           {13, kTodo, true}, kW - 60);
      text(30, 479, T(L"Jamais proposés ici : vos disques d'origine, vos sauvegardes et vos cartes mémoire."), {12.5f, kMuted}, kW - 60);
      bottom_bar({{A, T(L"Libérer")}, {B, T(L"Retour")}});
    } else if (page == Page::Cards) {
      cards.draw();
    } else if (page == Page::Launch && run) {
      const Game& g = games[size_t(running)];
      backdrop.show(g);
      backdrop.draw(kH, .8f);
      top_bar(NONE);
      text(40, 74, g.title, {30, kText, true, false, true}, 720);
      std::vector<Step> steps;
      std::vector<std::wstring> recent;
      bool playing = false;
      uint64_t step_start = 0;
      {
        std::lock_guard<std::mutex> hold(run->lock);
        steps = run->steps, playing = run->playing, step_start = run->step_start;
        recent.assign(run->recent.end() - std::min<ptrdiff_t>(8, ptrdiff_t(run->recent.size())), run->recent.end());
      }
      const uint64_t now = SDL_GetTicks();
      std::wstring state;
      uint32_t state_rgb = kSoft;
      if (run->finished && run->code && !run->cancelled) state = T(L"La préparation ou le jeu s'est arrêté (code {0})", int32_t(run->code)), state_rgb = kError;
      else if (run->finished) state = T(L"Terminé");
      else if (playing) state = T(L"Le jeu démarre…");
      else if (steps.empty()) state = T(L"Lecture du disque…");
      else state = step_name(steps.back().name) + L"…";
      if (!error.empty()) state = error, state_rgb = kError;
      float y = 154;
      y += text(40, y, state, {17, state_rgb, true, false, true}, 720) + 2;
      if (run->finished && run->code && !run->cancelled) { // what to do about it
        const auto reason = std::find_if(recent.rbegin(), recent.rend(), [](const std::wstring& s) { return s.starts_with(L"erreur\t"); });
        std::error_code e;
        text(40, y, reason != recent.rend() ? reason->substr(7)
               : !fs::exists(g.file, e) ? T(L"Le disque de ce jeu est introuvable : rebranchez le support où il est rangé, puis réessayez.")
               : T(L"Ce jeu, ou cette édition, ne marche peut-être pas encore. Relancez-le une fois ; si cela recommence, signalez-le sur github.com/zeranemesis/dolnative"),
             {14, kText, false, false, true}, kW - 80);
      }
      if (stop_asked && !run->finished) text(40, y, T(L"Arrêter la préparation ? Encore une fois pour l'arrêter, une autre touche pour continuer."), {14, kText}, kW - 80);
      else if (!run->finished && !steps.empty() && steps.back().seconds < 0 && !playing)
        text(40, y, std::to_wstring((now - step_start) / 1000) + L" s", {14, kMuted});
      y = 216;
      for (const Step& s : steps) { // the steps done and their time
        if (y > 366) break;
        const bool done = s.seconds >= 0 || &s != &steps.back(); // (the extraction does not say when it ends)
        text(40, y, (done ? L"✓  " : L"…  ") + step_name(s.name), {14, done ? kReady : kText}, 600);
        if (s.seconds >= 0) text(560, y, std::to_wstring(s.seconds) + L" s", {14, kMuted, false, false, false, RIGHT});
        y += 22;
      }
      panel(26, 392, kW - 52, 104, kSunk, 220);
      for (size_t i = 0; i < recent.size(); ++i) text(38, 398 + i * 11.5f, recent[i], {10.5f, kMuted, false, true}, kW - 76);
      if (run->finished) bottom_bar({{A, T(L"Retour aux jeux")}});
      else bottom_bar({{B, T(L"Arrêter")}});
    }
    SDL_RenderPresent(g_renderer);
    if (ask_folder) { // over the menu, drawn once
      ask_folder = false;
      const std::wstring d = pick(true, hwnd);
      if (!d.empty()) settings.folders.push_back(d), save_settings(settings), rescan();
      deaf_until = SDL_GetTicks() + 300;
    }
  }
  stop_background();
  run.reset();
  card_run.reset();
  mod_card.clear();
  cards.clear();
  backdrop.clear();
  SDL_DestroyTexture(g_logo);
  SDL_Quit();
  return 0;
}
