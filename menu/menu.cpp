// dolnative's menu: the GameCube discs of a few folders (banner, title and maker read from the disc), the
// enhancement settings, and a game prepared then launched through tools/dolnative.py, the menu coming back
// when the game closes.
//   dolnative_menu [--list] [--at X,Y]
// --list prints the games found and stops; --at places the window (a test off the screen).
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
#include <vector>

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
static std::wstring lower(std::wstring s) {
  for (auto& c : s) c = towlower(c);
  return s;
}
static fs::path cache_dir() {
  const wchar_t* base = _wgetenv(L"LOCALAPPDATA");
  return (base ? fs::path(base) : fs::temp_directory_path()) / "dolnative";
}
static uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
static uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
static bool read_at(FILE* f, uint64_t offset, void* out, size_t size) {
  return _fseeki64(f, int64_t(offset), SEEK_SET) == 0 && fread(out, 1, size, f) == size;
}

// ---- the games: what the disc header and opening.bnr say ----
struct Game {
  fs::path file;               // as found in the folders
  std::string id;              // GALP01... (empty: unknown until the disc is converted)
  int disc = 0, version = 0;
  std::wstring title, maker, description;
  std::vector<uint32_t> banner; // 96x32 ARGB, empty when unknown
  bool ready = false;           // translated and compiled already
  SDL_Texture* texture = nullptr;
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
  std::vector<uint8_t> fst(fst_size);
  if (fst_size >= 12 && fst_size < (8u << 20) && read_at(f, fst_at, fst.data(), fst.size())) {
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
      for (int lang : six ? std::vector<int>{2, 0} : std::vector<int>{0}) {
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

// the first disc image named in a .zip's central directory
static std::wstring zip_inner_name(const fs::path& path) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return {};
  std::wstring out;
  _fseeki64(f, 0, SEEK_END);
  const int64_t size = _ftelli64(f), tail = std::min<int64_t>(size, 0x10000 + 22);
  std::vector<uint8_t> end(size_t(tail > 0 ? tail : 0));
  if (end.size() >= 22 && read_at(f, uint64_t(size - tail), end.data(), end.size()))
    for (size_t i = end.size() - 22; i + 1 > 0 && out.empty(); --i) {
      if (le32(&end[i]) != 0x06054B50) continue;
      std::vector<uint8_t> dir(le32(&end[i + 12]));
      if (dir.size() > (16u << 20) || !read_at(f, le32(&end[i + 16]), dir.data(), dir.size())) break;
      for (size_t at = 0; at + 46 <= dir.size() && le32(&dir[at]) == 0x02014B50;) {
        const size_t len = le16(&dir[at + 28]);
        if (at + 46 + len > dir.size()) break;
        const std::wstring name = widen(std::string(reinterpret_cast<const char*>(&dir[at + 46]), len));
        const std::wstring ext = lower(fs::path(name).extension().wstring());
        if (ext == L".iso" || ext == L".gcm" || ext == L".rvz" || ext == L".wia" || ext == L".gcz") { out = fs::path(name).filename().wstring(); break; }
        at += 46 + len + le16(&dir[at + 30]) + le16(&dir[at + 32]);
      }
      break;
    }
  fclose(f);
  return out;
}

// the plain ISO tools/dolnative.py made for a compressed or archived disc, if it did already
static fs::path converted(const fs::path& file) {
  const std::wstring ext = lower(file.extension().wstring());
  fs::path inner = file.filename();
  if (ext == L".zip") inner = zip_inner_name(file);
  if (inner.empty()) return {};
  const fs::path iso = cache_dir() / "discs" / (inner.stem().wstring() + L".iso");
  std::error_code e;
  return fs::is_regular_file(iso, e) ? iso : fs::path();
}

// shortcut: "ready" = a build exists for this disc ID (any dump of it), not dolnative.py's DOL digest
static bool is_ready(const std::string& id) {
  if (id.empty()) return false;
  std::error_code e;
  for (const auto& d : fs::directory_iterator(cache_dir() / "games", e))
    if (d.path().filename().string().starts_with(id + "-") && fs::is_regular_file(d.path() / "dolnative.exe", e)) return true;
  return false;
}

// A local seed belongs to its build. A distributed seed can also prepare an unbuilt game.
static bool wants_shaders(const std::string& id) {
  if (id.empty()) return false;
  std::error_code e;
  const auto known = fs::path(DOLN_ROOT) / "runtime" / "shaders" / (id + ".db.xz");
  const auto bundled_time = fs::last_write_time(known, e);
  const bool bundled = !e;
  bool installed = false;
  for (const auto& d : fs::directory_iterator(cache_dir() / "games", e)) {
    if (!d.path().filename().string().starts_with(id + "-")) continue;
    const auto exe = fs::last_write_time(d.path() / "dolnative.exe", e);
    if (e) continue;
    installed = true;
    const auto seed = fs::last_write_time(d.path() / "initial_pipeline_cache.db", e);
    if (e && !bundled) continue;
    const auto done = fs::last_write_time(d.path() / "shaders.done", e);
    if (e || done < exe || done < seed || (bundled && done < bundled_time)) return true;
  }
  return !installed && bundled;
}

static const wchar_t* kDiscExts[] = {L".iso", L".gcm", L".rvz", L".wia", L".gcz", L".zip", L".7z"};

static std::vector<Game> find_games(const std::vector<std::wstring>& folders) {
  std::vector<Game> games;
  for (const std::wstring& folder : folders) {
    std::error_code e;
    for (const auto& entry : fs::directory_iterator(folder, e)) {
      const std::wstring ext = lower(entry.path().extension().wstring());
      if (std::none_of(std::begin(kDiscExts), std::end(kDiscExts), [&](const wchar_t* x) { return ext == x; })) continue;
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
      // the same disc twice (an .rvz and a .zip of it, two folders): the first one found
      if (!g.id.empty() && std::any_of(games.begin(), games.end(), [&](const Game& o) {
            return o.id == g.id && o.disc == g.disc && o.version == g.version; }))
        continue;
      g.ready = is_ready(g.id);
      games.push_back(std::move(g));
    }
  }
  std::sort(games.begin(), games.end(), [](const Game& a, const Game& b) {
    const int c = _wcsicmp(a.title.c_str(), b.title.c_str());
    return c ? c < 0 : a.disc < b.disc;
  });
  return games;
}

// ---- the settings, kept in menu.json; each one an index into its values, 0 the console's look ----
enum { SCALE, ASPECT, SIDES, MSAA, ANISOTROPY, FULLSCREEN, VSYNC, PAL60, TARGET_FPS, FPS, RA, RA_HARDCORE, kChoices };
struct Choice {
  const char* key;                    // in menu.json
  const wchar_t* label;
  std::vector<const char*> names;     // in menu.json and in the variable passed to the game
  std::vector<const wchar_t*> values; // shown
  const wchar_t* about;
};
static const Choice kChoiceList[kChoices] = {
  {"scale", L"Résolution du rendu", {"1", "2", "3", "4", "window"}, {L"Console 640×480", L"2× (1280×960)", L"3× (1920×1440)", L"4× (2560×1920)", L"Taille de la fenêtre"},
   L"La résolution des images 3D, en multiple de celle de la console. « Console » garde les pixels d'origine ; "
   L"« Taille de la fenêtre » dessine à la résolution de l'écran."},
  {"aspect", L"Format de l'image", {"fit", "wide-hud"}, {L"4:3 (console)", L"16:9 adaptatif"},
   L"4:3 garde l'image d'origine avec des bandes sur les côtés. Le 16:9 adaptatif remplit l'écran large sans jamais "
   L"déformer l'image : plus de décor sur les côtés, le HUD suivant les bords de l'écran (une scène sans décor hors "
   L"cadre est recadrée ou garde ses bandes)."},
  {"sides", L"Côtés des scènes en 4:3", {"black", "fill"}, {L"Bandes noires", L"Prolongés depuis l'image"},
   L"En 16:9, quand une scène ne peut pas être élargie (menus, images plein écran, flipper…) : bandes noires "
   L"sur les côtés, ou côtés remplis en prolongeant les bords de l'image."},
  {"msaa", L"Anticrénelage (MSAA)", {"1", "2", "4", "8"}, {L"Désactivé", L"2×", L"4×", L"8×"},
   L"Adoucit les bords en escalier des objets 3D. Plus la valeur est haute, plus la carte graphique travaille."},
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
   L"Rendu haute fréquence avec interpolation (Super Mario Sunshine : simulation fixe à 30 Hz, rendu jusqu'à 240 i/s). "
   L"Modifiable aussi en jeu via F1."},
  {"fps", L"Images par seconde", {"0", "1"}, {L"Masquées", L"Affichées"},
   L"Un compteur d'images par seconde dans le coin de l'image."},
  {"ra", L"RetroAchievements", {"1", "0"}, {L"Activés", L"Désactivés"},
   L"Les succès de retroachievements.org. La connexion à votre compte se fait en jeu : F1, puis « Se connecter » "
   L"(seul le jeton de session est gardé, jamais le mot de passe). Sans compte, rien n'est envoyé."},
  {"ra_hardcore", L"Mode hardcore", {"0", "1"}, {L"Désactivé", L"Activé"},
   L"Les succès comptent en mode hardcore. dolnative n'étant pas un émulateur reconnu par RetroAchievements, "
   L"le serveur peut refuser les succès hardcore."},
};
struct Settings {
  int choice[kChoices] = {}; // all 0: the game as the console shows it
  std::vector<std::wstring> folders; // none yet: asked at the first launch
  std::wstring dolphintool;  // DolphinTool.exe, to convert .rvz discs (empty: DOLPHINTOOL or Program Files)
};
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

// a folder or a file chosen in the Windows dialog (empty: cancelled)
static std::wstring pick(bool folder, HWND owner) {
  std::wstring out;
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return out;
  FILEOPENDIALOGOPTIONS options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
  if (folder) dialog->SetTitle(L"Choisissez le dossier de vos jeux GameCube");
  else {
    const COMDLG_FILTERSPEC filter{L"DolphinTool", L"DolphinTool.exe"};
    dialog->SetFileTypes(1, &filter);
  }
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
    if (recent.size() > 200) recent.erase(recent.begin(), recent.begin() + 100);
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
    {L"OS names", L"Noms du système"}, {L"function list", L"Liste des fonctions"},
    {L"translation", L"Traduction du code"}, {L"game display lists", L"Listes d'affichage"},
    {L"model meshes", L"Maillages des modèles"}, {L"configuration", L"Préparation de la compilation"},
    {L"compilation", L"Compilation"}, {L"mods", L"Préparation des mods"}};
  for (const auto& [from, to] : names)
    if (s.starts_with(from)) return to;
  return s;
}

// ---- drawing: a 960x540 canvas scaled to the window ----
static SDL_Renderer* g_renderer;
static Texts g_texts;
static float g_k = 1, g_ox, g_oy; // pixels per canvas unit; the canvas' corner in pixels
static const float kW = 960, kH = 540;

static void color(uint32_t rgb, uint8_t alpha = 255) {
  SDL_SetRenderDrawColor(g_renderer, uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), alpha);
}
static SDL_FRect px(float x, float y, float w, float h) { return {g_ox + x * g_k, g_oy + y * g_k, w * g_k, h * g_k}; }
static void fill(float x, float y, float w, float h, uint32_t rgb, uint8_t alpha = 255) {
  color(rgb, alpha);
  const SDL_FRect r = px(x, y, w, h);
  SDL_RenderFillRect(g_renderer, &r);
}
static void gradient(float x, float y, float w, float h, uint32_t top, uint32_t bottom) {
  auto c = [](uint32_t rgb) { return SDL_FColor{(rgb >> 16 & 255) / 255.f, (rgb >> 8 & 255) / 255.f, (rgb & 255) / 255.f, 1}; };
  const SDL_FRect r = px(x, y, w, h);
  const SDL_Vertex v[4] = {{{r.x, r.y}, c(top), {}}, {{r.x + r.w, r.y}, c(top), {}},
                           {{r.x, r.y + r.h}, c(bottom), {}}, {{r.x + r.w, r.y + r.h}, c(bottom), {}}};
  const int index[6] = {0, 1, 2, 2, 1, 3};
  SDL_RenderGeometry(g_renderer, nullptr, v, 4, index, 6);
}
enum { LEFT = 0, CENTER = 1, RIGHT = 2 };
struct Style { float size = 14; uint32_t rgb = 0xFFFFFF; bool bold = false, mono = false, wrap = false; int align = LEFT; };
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
static void banner(const Game& g, float x, float y, float w) { // 96x32, 3:1
  if (!g.texture) {
    fill(x, y, w, w / 3, 0x3A3870);
    text(x + w / 2, y + w / 6 - w * 0.09f, g.id.empty() ? L"?" : widen(g.id), {w * 0.11f, 0xB8B6E8, true, false, false, CENTER});
    return;
  }
  const SDL_FRect r = px(x, y, w, w / 3);
  SDL_RenderTexture(g_renderer, g.texture, nullptr, &r);
}
static bool inside(float x0, float y0, float x, float y, float w, float h) { return x0 >= x && x0 < x + w && y0 >= y && y0 < y + h; }

static const uint32_t kBack1 = 0x2A2763, kBack2 = 0x120F33, kPanel = 0x1C1A48, kAccent = 0x7B6CF6, kMuted = 0xA9A6D6,
                      kReady = 0x58D68D, kTodo = 0xF5B041, kError = 0xFF6B6B;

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
  while (logo->w > 540) {
    SDL_Surface* smaller = SDL_ScaleSurface(logo, logo->w / 2, logo->h / 2, SDL_SCALEMODE_LINEAR);
    if (!smaller) break;
    SDL_DestroySurface(logo);
    logo = smaller;
  }
  SDL_SetSurfaceBlendMode(logo, SDL_BLENDMODE_BLEND);
  g_logo = SDL_CreateTextureFromSurface(g_renderer, logo);
  SDL_DestroySurface(logo);
}

static void top_bar(const std::wstring& heading) {
  gradient(0, 0, kW, kH, kBack1, kBack2);
  fill(0, 0, kW, 52, 0xF5F8FC);
  if (g_logo) {
    const SDL_FRect dst = px(24, 4, 132, 44);
    SDL_RenderTexture(g_renderer, g_logo, nullptr, &dst);
  } else {
    text(28, 14, L"dolnative", {22, 0x403C78, true});
  }
  fill(175, 14, 1, 24, 0xCAD3E4);
  text(193, 17, heading, {15, 0x373565}, kW - 300);
  const time_t now = time(nullptr);
  tm t{};
  localtime_s(&t, &now);
  wchar_t clock[16];
  swprintf(clock, 16, L"%02d:%02d", t.tm_hour, t.tm_min);
  text(kW - 28, 16, clock, {18, 0x373565, true, false, false, RIGHT});
  fill(0, 52, kW, 1, 0x1599DF);
}
static void bottom_bar(const std::wstring& hints) {
  fill(0, kH - 38, kW, 38, 0x0D0B26, 200);
  text(kW / 2, kH - 28, hints, {13, kMuted, false, false, false, CENTER}, kW - 40);
}

int main(int argc, char** argv) {
  Settings settings = load_settings();
  bool ask_folder = settings.folders.empty(); // the first launch
  std::vector<Game> games = find_games(settings.folders);
  bool list_only = false, list_shaders = false;
  int at_x = SDL_WINDOWPOS_CENTERED, at_y = SDL_WINDOWPOS_CENTERED;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--list")) list_only = true;
    if (!std::strcmp(argv[i], "--list-shaders")) list_only = list_shaders = true;
    if (!std::strcmp(argv[i], "--at") && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &at_x, &at_y);
  }
  if (list_only) {
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE); // a pipe or a file: the CRT already writes there
    if ((!out || out == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) freopen("CONOUT$", "w", stdout);
    if (list_shaders) {
      for (const Game& g : games)
        if (!g.disc && wants_shaders(g.id)) std::printf("%s\n", g.id.c_str());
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
      if (!g.banner.empty() && !g.texture) {
        g.texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 96, 32);
        SDL_UpdateTexture(g.texture, nullptr, g.banner.data(), 96 * 4);
        SDL_SetTextureScaleMode(g.texture, SDL_SCALEMODE_LINEAR);
      }
  };
  make_textures();

  const fs::path root = DOLN_ROOT;
  enum class Page { Home, Settings, Launch, Mods } page = Page::Home;
  int selected = 0, top = 0, option = 0;
  const int kRows = 8, kOptions = kChoices + 2; // the choices, the folders, DolphinTool
  std::unique_ptr<Run> run;
  int running = -1;
  std::wstring error;
  bool quit = false, hidden = false;
  uint64_t deaf_until = 0, last_window_check = 0;

  // in the background, one game after the other: prepared if it was not, its known shaders compiled. Stopped
  // while a game is launched and played (cleanly: the shader cache is shared), taken up again after it.
  std::unique_ptr<Run> background;
  size_t background_game = 0;
  std::vector<std::string> background_tried; // once per opening of the menu: a failure is not repeated
  const HANDLE stop_shaders = CreateEventW(nullptr, TRUE, FALSE, L"Local\\dolnative-shaders-stop");
  size_t next_background = 0; // scan once per library refresh, never once per rendered frame
  auto start_background = [&] {
    while (next_background < games.size() && !background) {
      const size_t i = next_background++;
      const std::string& id = games[i].id;
      if (games[i].disc || std::find(background_tried.begin(), background_tried.end(), id) != background_tried.end() || !wants_shaders(id)) continue;
      background_tried.push_back(id);
      ResetEvent(stop_shaders);
      if (!settings.dolphintool.empty()) SetEnvironmentVariableW(L"DOLPHINTOOL", settings.dolphintool.c_str());
      SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
      for (const wchar_t* name : {L"DOLN_SCALE", L"DOLN_MSAA", L"DOLN_FULLSCREEN"}) SetEnvironmentVariableW(name, nullptr);
      background = std::make_unique<Run>();
      background_game = i;
      if (!background->begin(L"python -u \"" + (root / "tools" / "dolnative.py").wstring() + L"\" --shaders \"" + games[i].file.wstring() + L"\"",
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
  struct Mod { std::string id; std::wstring state, name, author, category, note; }; // state: on, off, - (not installed)
  const int kModRows = 10;
  std::vector<Mod> mods;
  int mod = 0, mod_top = 0, mod_page = 1, mod_pages = 1;
  std::unique_ptr<Run> mods_run;
  std::string mods_command;
  std::wstring mods_message;
  auto run_mods = [&](const std::string& command, const std::string& argument) {
    if (mods_run) return; // one thing at a time
    if (!settings.dolphintool.empty()) SetEnvironmentVariableW(L"DOLPHINTOOL", settings.dolphintool.c_str());
    SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
    mods_command = command;
    mods_run = std::make_unique<Run>();
    if (!mods_run->begin(L"python -u \"" + (root / "tools" / "mods.py").wstring() + L"\" " + widen(command) + L" \"" +
                             games[size_t(selected)].file.wstring() + L"\" " + widen(argument), root))
      mods_run.reset(), mods_message = L"Python introuvable : installez Python 3 et ajoutez-le au PATH.";
  };
  auto list_mods = [&] { run_mods("list", std::to_string(mod_page)); };
  auto mods_done = [&] { // what mods.py wrote
    const std::string command = mods_command;
    std::vector<std::wstring> lines = std::move(mods_run->recent);
    const bool failed = mods_run->code != 0;
    mods_run.reset();
    std::vector<Mod> found;
    for (const std::wstring& line : lines) {
      std::vector<std::wstring> f(1);
      for (wchar_t c : line)
        if (c == L'\t') f.emplace_back();
        else f.back().push_back(c);
      f.resize(7);
      if (f[0] == L"mod") found.push_back({narrow(f[1]), f[2], f[3], f[4], f[5], f[6]});
      if (f[0] == L"pages") mod_pages = std::max(1, _wtoi(f[2].c_str()));
      if (f[0] == L"installé") mods_message = f[1] + L" est installé : " + f[2];
      if (f[0] == L"erreur") mods_message = (command == "list" ? L"GameBanana ne répond pas : " : L"Mod non installé : ") + f[1];
    }
    if (failed && mods_message.empty()) mods_message = lines.empty() ? L"mods.py s'est arrêté" : lines.back();
    if (command != "list") return list_mods();
    mods = std::move(found);
    mod = std::clamp(mod, 0, std::max(0, int(mods.size()) - 1));
    mod_top = std::clamp(mod_top, std::max(0, mod - kModRows + 1), mod);
  };
  auto rescan = [&] {
    stop_background(); // its game's place in the list changes
    std::string keep = games.empty() ? "" : games[size_t(selected)].id;
    for (Game& g : games) SDL_DestroyTexture(g.texture);
    games = find_games(settings.folders);
    next_background = 0;
    make_textures();
    selected = 0;
    for (size_t i = 0; i < games.size(); ++i)
      if (!keep.empty() && games[i].id == keep) selected = int(i);
    top = std::max(0, selected - kRows + 1);
  };
  auto launch = [&](int i) {
    stop_background();
    const Game& g = games[size_t(i)];
    std::wstring command = L"python -u \"" + (root / "tools" / "dolnative.py").wstring() + L"\" \"" + g.file.wstring() + L"\"";
    const int* c = settings.choice;
    auto pass = [](const wchar_t* name, const char* value) {
      SetEnvironmentVariableW(name, value && *value ? widen(value).c_str() : nullptr);
    };
    // a setting at its first value passes nothing: the game as it is
    pass(L"DOLN_SCALE", c[SCALE] ? kChoiceList[SCALE].names[c[SCALE]] : nullptr);
    pass(L"DOLN_ASPECT", c[ASPECT] ? kChoiceList[ASPECT].names[c[ASPECT]] : nullptr);
    pass(L"DOLN_SIDES", c[SIDES] ? "fill" : nullptr);
    pass(L"DOLN_MSAA", c[MSAA] ? kChoiceList[MSAA].names[c[MSAA]] : nullptr);
    pass(L"DOLN_ANISOTROPY", c[ANISOTROPY] ? kChoiceList[ANISOTROPY].names[c[ANISOTROPY]] : nullptr);
    pass(L"DOLN_FULLSCREEN", c[FULLSCREEN] ? "1" : nullptr);
    pass(L"DOLN_VSYNC", c[VSYNC] ? "1" : nullptr);
    pass(L"DOLN_PAL60", c[PAL60] ? "1" : nullptr);
    pass(L"DOLN_TARGET_FPS", c[TARGET_FPS] ? kChoiceList[TARGET_FPS].names[c[TARGET_FPS]] : nullptr);
    pass(L"DOLN_SMS_FPS", c[TARGET_FPS] ? kChoiceList[TARGET_FPS].names[c[TARGET_FPS]] : nullptr);
    pass(L"DOLN_FPS", c[FPS] ? "1" : nullptr);
    pass(L"DOLN_RA", c[RA] ? "0" : nullptr);
    pass(L"DOLN_RA_HARDCORE", c[RA_HARDCORE] ? "1" : nullptr);
    if (!settings.dolphintool.empty()) SetEnvironmentVariableW(L"DOLPHINTOOL", settings.dolphintool.c_str());
    SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
    run = std::make_unique<Run>();
    running = i;
    page = Page::Launch;
    error.clear();
    if (!run->begin(command, root)) error = L"Python introuvable : installez Python 3 et ajoutez-le au PATH.", run->finished = true;
  };
  auto back_home = [&] {
    if (running >= 0) games[size_t(running)].ready = is_ready(games[size_t(running)].id);
    run.reset();
    running = -1;
    page = Page::Home;
    settings = load_settings(); // the in-game menu (F1) may have changed them
    rescan(); // a first launch converted the disc: its banner can be read now
  };
  auto change = [&](int delta) { // the chosen setting's value
    if (option < kChoices) {
      const int n = int(kChoiceList[option].values.size());
      settings.choice[option] = (settings.choice[option] + delta + n) % n;
      save_settings(settings);
    }
  };

  enum Action { NONE, UP, DOWN, LEFT_, RIGHT_, A, B, Y, X, DEL, QUIT };
  auto act = [&](Action a) {
    if (a == NONE || SDL_GetTicks() < deaf_until) return;
    const int count = int(games.size());
    if (page == Page::Home) {
      if (a == QUIT) quit = true;
      if (a == Y) page = Page::Settings, option = 0;
      if (!count) return;
      if (a == UP) selected = (selected + count - 1) % count;
      if (a == DOWN) selected = (selected + 1) % count;
      if (a == LEFT_) selected = std::max(0, selected - kRows);
      if (a == RIGHT_) selected = std::min(count - 1, selected + kRows);
      if (a == A) launch(selected);
      if (a == X) page = Page::Mods, mods.clear(), mod = mod_top = 0, mod_page = mod_pages = 1, mods_message.clear(), list_mods();
      top = std::clamp(top, std::max(0, selected - kRows + 1), selected);
    } else if (page == Page::Settings) {
      if (a == B || a == Y || a == QUIT) page = Page::Home;
      if (a == UP) option = (option + kOptions - 1) % kOptions;
      if (a == DOWN) option = (option + 1) % kOptions;
      if (a == LEFT_) change(-1);
      if (a == RIGHT_) change(1);
      if (a == A && option < kChoices) change(1);
      if (a == A && option == kChoices) { // add a folder of games
        const std::wstring d = pick(true, hwnd);
        if (!d.empty() && std::find(settings.folders.begin(), settings.folders.end(), d) == settings.folders.end())
          settings.folders.push_back(d), save_settings(settings), rescan();
        deaf_until = SDL_GetTicks() + 300;
      }
      if (a == DEL && option == kChoices && !settings.folders.empty())
        settings.folders.pop_back(), save_settings(settings), rescan();
      if (a == A && option == kChoices + 1) {
        const std::wstring f = pick(false, hwnd);
        if (!f.empty()) settings.dolphintool = f, save_settings(settings);
        deaf_until = SDL_GetTicks() + 300;
      }
      if (a == DEL && option == kChoices + 1) settings.dolphintool.clear(), save_settings(settings);
    } else if (page == Page::Mods) {
      if (a == B || a == X || a == QUIT) {
        if (mods_run) mods_run->cancel(), mods_run.reset();
        page = Page::Home;
      }
      const int n = int(mods.size());
      if (a == UP && n) mod = (mod + n - 1) % n;
      if (a == DOWN && n) mod = (mod + 1) % n;
      mod_top = std::clamp(mod_top, std::max(0, mod - kModRows + 1), mod);
      if (mods_run) return;
      if ((a == LEFT_ && mod_page > 1) || (a == RIGHT_ && mod_page < mod_pages))
        mod_page += a == RIGHT_ ? 1 : -1, mod = mod_top = 0, mods_message.clear(), list_mods();
      if (!n) return;
      const Mod& m = mods[size_t(mod)];
      if (a == A || a == DEL || a == Y) mods_message.clear();
      if (a == A) run_mods(m.state == L"-" ? "install" : m.state == L"on" ? "disable" : "enable", m.id);
      if ((a == DEL || a == Y) && m.state != L"-") run_mods("remove", m.id);
    } else if (page == Page::Launch && run) {
      if (run->finished && (a == A || a == B || a == QUIT)) back_home();
      else if (!run->finished && (a == B || a == QUIT)) run->cancel();
    }
  };

  while (!quit) {
    SDL_Event e;
    const bool busy = page == Page::Launch && run && !run->finished;
    while (busy && hidden ? SDL_WaitEventTimeout(&e, 250) : SDL_PollEvent(&e)) {
      Action a = NONE;
      if (e.type == SDL_EVENT_QUIT) a = QUIT;
      if (e.type == SDL_EVENT_KEY_DOWN) {
        switch (e.key.key) {
        case SDLK_UP: a = UP; break;
        case SDLK_DOWN: a = DOWN; break;
        case SDLK_LEFT: a = LEFT_; break;
        case SDLK_RIGHT: a = RIGHT_; break;
        case SDLK_PAGEUP: a = LEFT_; break;
        case SDLK_PAGEDOWN: a = RIGHT_; break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: a = A; break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: a = page == Page::Home ? QUIT : B; break;
        case SDLK_R: case SDLK_TAB: a = Y; break;
        case SDLK_DELETE: a = DEL; break;
        case SDLK_M: a = X; break;
        case SDLK_F5: if (page == Page::Home) rescan(); break;
        default: break;
        }
      }
      if (e.type == SDL_EVENT_GAMEPAD_ADDED) SDL_OpenGamepad(e.gdevice.which);
      if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && !hidden) {
        switch (e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: a = UP; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: a = DOWN; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: a = LEFT_; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: a = RIGHT_; break;
        case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: a = A; break;
        case SDL_GAMEPAD_BUTTON_EAST: a = B; break;
        case SDL_GAMEPAD_BUTTON_WEST: a = X; break;
        case SDL_GAMEPAD_BUTTON_NORTH: case SDL_GAMEPAD_BUTTON_BACK: a = Y; break;
        default: break;
        }
      }
      // the mouse: a row chosen with a click, a game launched with a double click, the wheel to move
      if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
        const float x = (e.button.x * SDL_GetWindowPixelDensity(window) - g_ox) / g_k;
        const float y = (e.button.y * SDL_GetWindowPixelDensity(window) - g_oy) / g_k;
        if (page == Page::Home)
          for (int r = 0; r < kRows && top + r < int(games.size()); ++r)
            if (inside(x, y, 20, 64 + r * 54.f, 420, 50)) {
              if (selected == top + r && e.button.clicks >= 2) a = A;
              selected = top + r;
            }
        if (page == Page::Mods)
          for (int r = 0; r < kModRows && mod_top + r < int(mods.size()); ++r)
            if (inside(x, y, 20, 64 + r * 40.f, kW - 40, 37)) {
              if (mod == mod_top + r && e.button.clicks >= 2) a = A;
              mod = mod_top + r;
            }
        if (page == Page::Settings)
          for (int r = 0; r < kOptions; ++r)
            if (inside(x, y, 20, 64 + r * 33.f, kW - 40, 30)) {
              if (option == r) a = r < kChoices ? (x > kW / 2 ? RIGHT_ : LEFT_) : A;
              option = r;
            }
      }
      if (e.type == SDL_EVENT_MOUSE_WHEEL) a = e.wheel.y > 0 ? UP : e.wheel.y < 0 ? DOWN : NONE;
      act(a);
    }

    // the game's window up: the menu hides; dolnative.py gone: it comes back
    if (background && background->poll()) {
      games[background_game].ready = is_ready(games[background_game].id);
      background.reset();
    }
    if (mods_run && mods_run->poll()) mods_done();
    if (!background && !run && !ask_folder) start_background();
    if (page == Page::Launch && run) {
      const bool done = run->poll();
      if (!done && !hidden && SDL_GetTicks() - last_window_check > 500) {
        last_window_check = SDL_GetTicks();
        if (run->game_window()) SDL_HideWindow(window), hidden = true;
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
    color(0x0D0B26);
    SDL_RenderClear(g_renderer);

    if (page == Page::Home) {
      top_bar(L"Jeux");
      if (games.empty()) {
        text(kW / 2, 220, L"Aucun jeu trouvé", {22, 0xFFFFFF, true, false, false, CENTER});
        std::wstring where;
        for (const auto& d : settings.folders) where += (where.empty() ? L"" : L", ") + d;
        text(kW / 2, 256, L"Dossiers lus : " + (where.empty() ? L"aucun" : where) + L". Ajoutez-en dans les réglages.",
             {14, kMuted, false, false, true, CENTER}, 700);
      }
      for (int r = 0; r < kRows && top + r < int(games.size()); ++r) {
        const Game& g = games[size_t(top + r)];
        const float y = 64 + r * 54.f;
        const bool on = top + r == selected;
        fill(20, y, 420, 50, on ? kAccent : kPanel, on ? 255 : 200);
        banner(g, 28, y + 9, 96);
        text(136, y + 6, g.title, {15, 0xFFFFFF, true}, 296);
        text(136, y + 27, g.ready ? L"Prêt" : L"Première fois : préparation", {12, on ? 0xFFFFFF : g.ready ? kReady : kTodo}, 296);
      }
      if (int(games.size()) > kRows) { // where the list is
        const float span = kRows * 54.f - 4, at = span * top / games.size(), len = span * kRows / games.size();
        fill(444, 64 + at, 3, std::max(12.f, len), kMuted, 160);
      }
      if (!games.empty()) {
        const Game& g = games[size_t(selected)];
        fill(468, 64, 472, 428, kPanel, 200);
        banner(g, 512, 84, 384);
        float y = 228;
        y += text(492, y, g.title, {22, 0xFFFFFF, true, false, true}, 430) + 4;
        if (!g.maker.empty()) y += text(492, y, g.maker, {14, kMuted}, 430) + 8;
        if (!g.description.empty()) y += text(492, y, g.description, {13.5f, 0xDDDBF5, false, false, true}, 430) + 8;
        std::wstring about = g.id.empty() ? L"Disque non lu (archive)" : L"Code " + widen(g.id);
        if (g.disc) about += L" · disque " + std::to_wstring(g.disc + 1);
        if (g.version) about += L" · révision " + std::to_wstring(g.version);
        text(492, 410, about, {12.5f, kMuted}, 430);
        text(492, 430, g.file.filename().wstring(), {12.5f, kMuted}, 430);
        text(492, 456, g.ready ? L"● Prêt à jouer" : L"● Première fois : quelques minutes de préparation",
             {14, g.ready ? kReady : kTodo, true}, 430);
      }
      if (background) {
        std::lock_guard<std::mutex> hold(background->lock);
        const std::wstring what = !background->shaders.empty() ? L"compilation des shaders " + background->shaders
                                  : background->steps.empty() ? L"lecture du disque" : step_name(background->steps.back().name);
        text(kW - 110, 22, games[background_game].title + L" : " + what + L"…", {12.5f, 0x27628D, false, false, false, RIGHT}, 560);
      }
      bottom_bar(L"↑↓ Choisir    Entrée / A  Jouer    M / X  Mods    R / Y  Réglages    F5  Relire les dossiers    Échap  Quitter");
    } else if (page == Page::Settings) {
      top_bar(L"Réglages d'amélioration");
      for (int r = 0; r < kOptions; ++r) {
        const float y = 64 + r * 33.f;
        const bool on = r == option;
        fill(20, y, kW - 40, 30, on ? kAccent : kPanel, on ? 255 : 200);
        std::wstring label, value;
        bool changed = false;
        if (r < kChoices) {
          label = kChoiceList[r].label, value = kChoiceList[r].values[size_t(settings.choice[r])];
          changed = settings.choice[r] != 0;
          value = L"‹  " + value + L"  ›";
        } else if (r == kChoices) {
          label = L"Dossiers des jeux";
          for (const auto& d : settings.folders) value += (value.empty() ? L"" : L" ; ") + d;
          if (value.empty()) value = L"aucun";
        } else {
          label = L"DolphinTool (disques .rvz)";
          value = settings.dolphintool.empty() ? L"cherché dans Program Files" : settings.dolphintool;
        }
        text(36, y + 6, label, {14, 0xFFFFFF, true}, 360);
        text(kW - 36, y + 6, value, {14, changed && !on ? kTodo : 0xFFFFFF, false, false, false, RIGHT}, 500);
      }
      const float y = 64 + kOptions * 33.f + 6;
      std::wstring about = option < kChoices ? kChoiceList[option].about
                         : option == kChoices ? L"Les dossiers où chercher les disques (.iso, .gcm, .rvz, .wia, .gcz, .zip, .7z). "
                                                L"Entrée : ajouter un dossier ; Suppr : retirer le dernier."
                                              : L"L'outil de Dolphin qui convertit une fois les disques compressés (.rvz) en ISO. "
                                                L"Entrée : le choisir ; Suppr : revenir à la recherche automatique.";
      text(36, y, about, {14, 0xDDDBF5, false, false, true}, kW - 72);
      text(36, kH - 58, L"Tout est désactivé par défaut : le jeu tel que la console l'affiche. Les réglages valent pour tous les jeux ; "
                        L"en jeu, F1 ouvre un menu qui change l'affichage tout de suite.", {12.5f, kMuted, false, false, true}, kW - 72);
      bottom_bar(L"↑↓ Choisir    ←→ Changer    Entrée  Valider    Échap / B  Retour");
    } else if (page == Page::Mods) {
      top_bar(L"Mods : " + games[size_t(selected)].title);
      if (mods.empty())
        text(kW / 2, 220, mods_run ? L"Lecture de GameBanana…" : L"Aucun mod trouvé pour ce jeu", {20, 0xFFFFFF, true, false, false, CENTER});
      for (int r = 0; r < kModRows && mod_top + r < int(mods.size()); ++r) {
        const Mod& m = mods[size_t(mod_top + r)];
        const float y = 64 + r * 40.f;
        const bool on = mod_top + r == mod;
        fill(20, y, kW - 40, 37, on ? kAccent : kPanel, on ? 255 : 200);
        text(34, y + 3, m.name, {14, 0xFFFFFF, true}, 600);
        text(34, y + 21, m.author + (m.category.empty() ? L"" : L" · " + m.category) + L" · " + m.note, {11.5f, on ? 0xFFFFFF : kMuted}, 640);
        const bool installed = m.state != L"-";
        text(kW - 36, y + 10, m.state == L"on" ? L"✓ Actif" : installed ? L"Désactivé" : L"Installer",
             {13, on ? 0xFFFFFF : m.state == L"on" ? kReady : installed ? kTodo : kMuted, true, false, false, RIGHT});
      }
      std::wstring say = mods_message;
      if (mods_run && mods_command == "install") {
        std::lock_guard<std::mutex> hold(mods_run->lock);
        say = L"Installation : " + (mods_run->recent.empty() ? L"lecture du mod…" : mods_run->recent.back());
      } else if (mods_run && !mods.empty()) {
        say = L"Lecture de GameBanana…";
      }
      text(30, 474, say, {13, kTodo}, kW - 160);
      text(kW - 30, 474, L"Page " + std::to_wstring(mod_page) + L" / " + std::to_wstring(mod_pages), {13, kMuted, false, false, false, RIGHT});
      bottom_bar(L"↑↓ Choisir    Entrée / A  Installer, activer ou désactiver    Suppr / Y  Retirer    ←→ Page    Échap / B  Retour");
    } else if (page == Page::Launch && run) {
      const Game& g = games[size_t(running)];
      top_bar(L"Lancement");
      banner(g, 40, 74, 288);
      text(348, 80, g.title, {22, 0xFFFFFF, true, false, true}, 570);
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
      uint32_t state_rgb = 0xFFFFFF;
      if (run->finished && run->code && !run->cancelled) state = L"La préparation ou le jeu s'est arrêté (code " + std::to_wstring(int32_t(run->code)) + L")", state_rgb = kError;
      else if (run->finished) state = L"Terminé";
      else if (playing) state = L"Le jeu démarre…";
      else if (steps.empty()) state = L"Lecture du disque…";
      else state = step_name(steps.back().name) + L"…";
      if (!error.empty()) state = error, state_rgb = kError;
      text(348, 120, state, {17, state_rgb, true}, 570);
      if (!run->finished && !steps.empty() && steps.back().seconds < 0 && !playing)
        text(348, 146, std::to_wstring((now - step_start) / 1000) + L" s", {14, kMuted});
      float y = 190;
      for (const Step& s : steps) { // the steps done and their time
        if (y > 380) break;
        const bool done = s.seconds >= 0;
        text(48, y, (done ? L"✓  " : L"…  ") + step_name(s.name), {14, done ? kReady : 0xFFFFFF}, 600);
        if (done) text(kW - 48, y, std::to_wstring(s.seconds) + L" s", {14, kMuted, false, false, false, RIGHT});
        y += 22;
      }
      fill(20, 394, kW - 40, 100, 0x0D0B26, 220);
      for (size_t i = 0; i < recent.size(); ++i) text(30, 400 + i * 11.5f, recent[i], {10.5f, kMuted, false, true}, kW - 60);
      bottom_bar(run->finished ? L"Entrée / A  Retour aux jeux" : L"Échap / B  Arrêter");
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
  SDL_DestroyTexture(g_logo);
  SDL_Quit();
  return 0;
}
