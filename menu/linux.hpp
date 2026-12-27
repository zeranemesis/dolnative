// What windows.hpp does, on Linux: the texts drawn by FreeType with the system's fonts (fontconfig), SDL's dialogs, a tool
// run in a group of processes. The few calls of Windows' C library are in ../runtime/linux. Included by menu.cpp.
#pragma once
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <clocale>
#include <csignal>
#include <iconv.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 4096
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include "stb_image.h"
#pragma clang diagnostic pop

inline int localtime_s(tm* to, const time_t* t) { return !localtime_r(t, to); }
inline int gmtime_s(tm* to, const time_t* t) { return !gmtime_r(t, to); }
constexpr unsigned CP_UTF8 = 65001;
#include "../runtime/texts.hpp"

namespace sys {
static const wchar_t kGame[] = L"dolnative";
static const wchar_t kDefaultBackend[] = L"vulkan";

static std::wstring widen(const std::string& s, unsigned codepage) {
  std::wstring w;
  if (codepage != CP_UTF8) { // what cannot be read is left out
    iconv_t c = iconv_open("WCHAR_T", codepage == 932 ? "CP932" : "CP1252");
    if (c == iconv_t(-1)) return w;
    w.resize(s.size());
    char *in = const_cast<char*>(s.data()), *out = reinterpret_cast<char*>(w.data());
    size_t left = s.size(), room = w.size() * sizeof(wchar_t);
    while (left && iconv(c, &in, &left, &out, &room) == size_t(-1) && left) ++in, --left;
    iconv_close(c);
    w.resize(w.size() - room / sizeof(wchar_t));
    return w;
  }
  for (size_t i = 0; i < s.size();) {
    const uint8_t c = uint8_t(s[i++]);
    const int more = c < 0x80 ? 0 : c >> 5 == 6 ? 1 : c >> 4 == 14 ? 2 : c >> 3 == 30 ? 3 : -1;
    uint32_t v = more <= 0 ? c : c & (0x3Fu >> more);
    int n = 0;
    while (n < more && i < s.size() && (uint8_t(s[i]) & 0xC0) == 0x80) v = v << 6 | (uint8_t(s[i++]) & 0x3F), ++n;
    w.push_back(n == more ? wchar_t(v) : L'\xFFFD');
  }
  return w;
}
static std::string narrow(const std::wstring& w) {
  std::string s;
  for (const wchar_t c : w) {
    const uint32_t v = uint32_t(c);
    if (v < 0x80) s += char(v);
    else if (v < 0x800) s += {char(0xC0 | v >> 6), char(0x80 | (v & 63))};
    else if (v < 0x10000) s += {char(0xE0 | v >> 12), char(0x80 | (v >> 6 & 63)), char(0x80 | (v & 63))};
    else s += {char(0xF0 | v >> 18), char(0x80 | (v >> 12 & 63)), char(0x80 | (v >> 6 & 63)), char(0x80 | (v & 63))};
  }
  return s;
}
static void set_env(const wchar_t* name, const wchar_t* value) {
  if (value) setenv(narrow(name).c_str(), narrow(value).c_str(), 1);
  else unsetenv(narrow(name).c_str());
}
static fs::path program() {
  std::error_code e;
  return fs::read_symlink("/proc/self/exe", e);
}
static void console() {}
static void start() {}
// before anything else: the letters beyond ASCII have a case, and the player's folders their names (as tools/system.py)
static const bool g_named = [] {
  setlocale(LC_CTYPE, "C.UTF-8");
  const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
  const std::string base = data && *data == '/' ? data : std::string(home ? home : "/tmp") + "/.local/share";
  setenv("LOCALAPPDATA", base.c_str(), 0), setenv("APPDATA", base.c_str(), 0);
  return true;
}();

// ---- dialogs: the desktop's (its portal, or zenity) ----
struct Filter { std::wstring name, patterns; }; // "*.gci;*.gcs"
enum Kind { FOLDER, ONE_FILE, FILES };
static std::vector<fs::path> choose(Kind kind, SDL_Window* window, const std::wstring& title, const std::vector<Filter>& filters) {
  struct Answer { std::mutex lock; bool come = false, failed = false; std::vector<fs::path> files; } answer;
  const auto done = [](void* to, const char* const* files, int) {
    auto& a = *static_cast<Answer*>(to);
    std::lock_guard<std::mutex> hold(a.lock);
    a.failed = !files;
    for (; files && *files; ++files) a.files.push_back(*files);
    a.come = true;
  };
  std::vector<std::string> texts; // two for each filter, kept while the dialog is open
  for (const Filter& f : filters) {
    std::wstring ends = f.patterns; // "gci;gcs"
    for (size_t at; (at = ends.find(L"*.")) != std::wstring::npos;) ends.erase(at, 2);
    texts.push_back(narrow(f.name)), texts.push_back(narrow(ends));
  }
  std::vector<SDL_DialogFileFilter> list;
  for (size_t i = 0; i < texts.size(); i += 2) list.push_back({texts[i].c_str(), texts[i + 1].c_str()});
  const std::string words = narrow(title);
  const SDL_PropertiesID p = SDL_CreateProperties();
  SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, window);
  SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, list.data());
  SDL_SetNumberProperty(p, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, Sint64(list.size()));
  SDL_SetBooleanProperty(p, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, kind == FILES);
  if (!title.empty()) SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_TITLE_STRING, words.c_str());
  SDL_ShowFileDialogWithProperties(kind == FOLDER ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE, done, &answer, p);
  for (;; SDL_Delay(15)) { // as a dialog of Windows: the menu waits for it
    SDL_PumpEvents();
    std::lock_guard<std::mutex> hold(answer.lock);
    if (answer.come) break;
  }
  SDL_DestroyProperties(p);
  if (answer.failed)
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "dolnative", texts::T("Aucun dialogue pour choisir un fichier ou un dossier : installez zenity, puis réessayez.").c_str(), window);
  return answer.files;
}

// ---- text ----
struct Picture { int w = 0, h = 0; std::vector<uint32_t> pixels; }; // ARGB; its size alone when nothing is drawn
struct Letters {
  struct Face { std::string file; int index = 0; FT_Face face = nullptr; bool tried = false; };
  struct Font { std::vector<Face> faces; }; // the best one, then those that have the characters it lacks
  FT_Library library = nullptr;
  std::map<std::string, Font> fonts;

  Letters() { FT_Init_FreeType(&library); }

  Font& font(int px, bool bold, bool mono) {
    Font& f = fonts[std::to_string(px) + (bold ? "b" : "") + (mono ? "m" : "")];
    if (!f.faces.empty()) return f;
    FcPattern* p = FcPatternCreate();
    // the widths of the pages are those of Segoe UI: first the families that are close to it
    for (const char* name : mono ? std::vector<const char*>{"Consolas", "DejaVu Sans Mono", "Noto Sans Mono", "monospace"}
                                 : std::vector<const char*>{"Segoe UI", "Selawik", "Open Sans", "Noto Sans", "Ubuntu", "Cantarell", "Liberation Sans", "sans-serif"})
      FcPatternAddString(p, FC_FAMILY, reinterpret_cast<const FcChar8*>(name));
    FcPatternAddInteger(p, FC_WEIGHT, bold ? FC_WEIGHT_DEMIBOLD : FC_WEIGHT_REGULAR);
    FcPatternAddBool(p, FC_SCALABLE, FcTrue);
    FcConfigSubstitute(nullptr, p, FcMatchPattern);
    FcDefaultSubstitute(p);
    FcResult result;
    if (FcFontSet* set = FcFontSort(nullptr, p, FcTrue, nullptr, &result)) {
      for (int i = 0; i < set->nfont; ++i) {
        FcChar8* file = nullptr;
        int index = 0;
        FcBool color = FcFalse;
        FcPatternGetBool(set->fonts[i], FC_COLOR, 0, &color);
        if (color || FcPatternGetString(set->fonts[i], FC_FILE, 0, &file) != FcResultMatch) continue;
        FcPatternGetInteger(set->fonts[i], FC_INDEX, 0, &index);
        f.faces.push_back({reinterpret_cast<const char*>(file), index});
      }
      FcFontSetDestroy(set);
    }
    FcPatternDestroy(p);
    if (f.faces.empty()) f.faces.push_back({}); // no font at all
    return f;
  }
  // the face with this character, the first one when none has it
  FT_Face face(Font& f, int px, wchar_t c) {
    for (Face& x : f.faces) {
      if (!std::exchange(x.tried, true) && !x.file.empty()) {
        if (FT_New_Face(library, x.file.c_str(), x.index, &x.face)) x.face = nullptr;
        else FT_Set_Pixel_Sizes(x.face, 0, FT_UInt(px));
      }
      if (x.face && FT_Get_Char_Index(x.face, FT_ULong(c))) return x.face;
    }
    return f.faces[0].face;
  }

  // white, the coverage as alpha. width > 0: the text's room in pixels (cut with "…" on one line, wrapped when wrap)
  Picture draw(const std::wstring& s, int px, bool bold, bool mono, int width, bool wrap) {
    Font& f = font(px, bold, mono);
    const auto step = [&](wchar_t c) -> int {
      if (c == L'\n' || c == L'\r') return 0;
      const FT_Face x = face(f, px, c);
      return x && !FT_Load_Char(x, FT_ULong(c), FT_LOAD_TARGET_LIGHT) ? int(x->glyph->advance.x + 32) >> 6 : 0;
    };
    const auto length = [&](const std::wstring& t) {
      int n = 0;
      for (const wchar_t c : t) n += step(c);
      return n;
    };
    std::vector<std::wstring> lines(1);
    if (wrap) {
      int at = 0;      // the width of the line
      size_t cut = 0;  // where it can be cut: after its last space, or between two ideograms
      for (const wchar_t c : s) {
        if (c == L'\r') continue;
        if (c == L'\n') { lines.emplace_back(), at = 0, cut = 0; continue; }
        const int n = step(c);
        if (c >= 0x2E80) cut = lines.back().size();
        if (width > 0 && at + n > width && c != L' ' && cut) {
          std::wstring rest = lines.back().substr(cut);
          lines.back().resize(cut);
          lines.push_back(std::move(rest)), at = length(lines.back()), cut = 0;
        }
        lines.back() += c, at += n;
        if (c == L' ') cut = lines.back().size();
      }
      for (std::wstring& l : lines)
        while (!l.empty() && l.back() == L' ') l.pop_back();
    } else {
      for (const wchar_t c : s) lines[0] += c == L'\n' || c == L'\r' ? L' ' : c;
      if (width > 0 && length(lines[0]) > width) {
        const int room = width - step(L'…');
        int at = 0;
        size_t n = 0;
        while (n < lines[0].size() && (at += step(lines[0][n])) <= room) ++n;
        lines[0] = lines[0].substr(0, n) + L"…";
      }
    }
    Picture out;
    const int high = (px * 4 + 1) / 3, base = px * 108 / 100; // as Segoe UI, whatever the font
    for (const std::wstring& l : lines) out.w = std::max(out.w, length(l));
    if (width > 0) out.w = std::min(out.w, width);
    out.h = high * int(lines.size());
    if (out.w <= 0) return out;
    out.pixels.assign(size_t(out.w) * size_t(out.h), 0x00FFFFFF);
    for (size_t i = 0; i < lines.size(); ++i) {
      int x = 0;
      for (const wchar_t c : lines[i]) {
        const FT_Face from = face(f, px, c);
        if (!from || FT_Load_Char(from, FT_ULong(c), FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT)) continue;
        const FT_GlyphSlot g = from->glyph;
        for (int v = 0; g->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && v < int(g->bitmap.rows); ++v)
          for (int u = 0; u < int(g->bitmap.width); ++u) {
            const int to_x = x + g->bitmap_left + u, to_y = int(i) * high + base - g->bitmap_top + v;
            if (to_x < 0 || to_y < 0 || to_x >= out.w || to_y >= out.h) continue;
            uint32_t& p = out.pixels[size_t(to_y) * size_t(out.w) + size_t(to_x)];
            p = std::max(p >> 24, uint32_t(g->bitmap.buffer[v * g->bitmap.pitch + u])) << 24 | 0xFFFFFF;
          }
        x += int(g->advance.x + 32) >> 6;
      }
    }
    return out;
  }
};

// ---- a tool of dolnative run by Python, in a group of processes: its compilers and the game die with it ----
struct Process {
  pid_t leader = 0; // a copy of the menu that only waits for the tool, and stops the group if the menu is gone
  int out = -1;
  int status = 0;

  // arguments: the tool, then its own. low: gives way to everything else
  bool start(const fs::path& root, const std::vector<std::wstring>& arguments, bool low) {
    const char* own = getenv("DOLN_PYTHON");
    std::vector<std::string> words{own && *own ? own : "python3", "-u"};
    for (const std::wstring& a : arguments) words.push_back(narrow(a));
    std::vector<char*> list; // all made before the fork: other threads may hold the allocator then
    for (std::string& w : words) list.push_back(w.data());
    list.push_back(nullptr);
    const std::string folder = root.string();
    int pipes[2];
    if (pipe2(pipes, O_CLOEXEC)) return false;
    leader = fork();
    if (!leader) {
      setpgid(0, 0);
      signal(SIGTERM, [](int) { ::kill(0, SIGKILL); });
      prctl(PR_SET_PDEATHSIG, SIGTERM);
      prctl(PR_SET_CHILD_SUBREAPER, 1); // what its children leave behind comes to it: kill() finds it
      if (low) [[maybe_unused]] const int now = nice(10);
      const pid_t tool = fork();
      if (!tool) {
        signal(SIGTERM, SIG_DFL);
        const int nul = open("/dev/null", O_RDONLY);
        dup2(nul, 0), dup2(pipes[1], 1), dup2(pipes[1], 2);
        if (!chdir(folder.c_str())) execvp(list[0], list.data());
        _exit(127);
      }
      close(pipes[0]), close(pipes[1]);
      int s = 0;
      for (pid_t p; (p = waitpid(-1, &s, 0)) != tool && (p > 0 || errno == EINTR);) {}
      _exit(WIFEXITED(s) ? WEXITSTATUS(s) : 128 + WTERMSIG(s));
    }
    close(pipes[1]);
    if (leader < 0) return close(pipes[0]), leader = 0, false;
    setpgid(leader, leader); // here too: whichever comes first
    out = pipes[0];
    return true;
  }
  size_t read(char* buffer, size_t size) { // what it wrote; 0: it will write nothing more
    ssize_t n;
    while ((n = ::read(out, buffer, size)) < 0 && errno == EINTR) {}
    return n > 0 ? size_t(n) : 0;
  }
  bool ended(unsigned ms) {
    for (;; usleep(10000), ms -= std::min(ms, 10u)) {
      siginfo_t about{}; // looked at, not taken: its number stays that of the group
      if (!waitid(P_PID, id_t(leader), &about, WEXITED | WNOHANG | WNOWAIT) && about.si_pid)
        return status = about.si_code == CLD_EXITED ? about.si_status : 128 + about.si_status, true;
      if (!ms) return false;
    }
  }
  uint32_t code() const { return uint32_t(status); } // once it has ended
  void kill() { // with all it started: ninja gives each compiler a group of its own
    if (!leader) return;
    for (int tries = 0; tries < 50; ++tries, usleep(2000)) {
      std::map<pid_t, pid_t> parent; // of the processes alive
      std::error_code e;
      for (fs::directory_iterator it("/proc", e), end; !e && it != end; it.increment(e)) {
        std::ifstream f(it->path() / "stat");
        std::string line;
        if (!isdigit(uint8_t(it->path().filename().c_str()[0])) || !std::getline(f, line)) continue;
        char state = 0;
        int of = 0; // after the name, which may hold anything
        if (std::sscanf(line.c_str() + line.rfind(')') + 1, " %c %d", &state, &of) == 2 && state != 'Z') parent[pid_t(std::atoi(line.c_str()))] = of;
      }
      bool any = false;
      for (const auto& [id, _] : parent) {
        pid_t up = id;
        for (auto p = parent.find(id); p != parent.end() && up != leader; p = parent.find(up)) up = p->second;
        if (up == leader && id != leader) any = true, ::kill(id, SIGKILL);
      }
      if (!any) break;
    }
    ::kill(-leader, SIGKILL);
  }
  // the game's window: no desktop tells it of all, but the game says when it shows its first image
  bool window(bool shown) { return shown && !ended(0); }
  ~Process() {
    if (leader) kill(), waitpid(leader, nullptr, 0);
    if (out >= 0) close(out);
  }
};

// Asks a game whose shaders are being compiled to stop cleanly (runtime/natives_vi.c): this file is there
struct StopShaders {
  fs::path file;
  explicit StopShaders(const fs::path& folder) : file(folder / "shaders.stop") { set_env(L"DOLN_SHADERS_STOP", file.wstring().c_str()), clear(); }
  void ask() { std::ofstream{file}; }
  void clear() {
    std::error_code e;
    fs::remove(file, e);
  }
  ~StopShaders() { clear(); }
};

// ---- pictures ----
static Picture read_picture(const fs::path& file) {
  Picture out;
  std::ifstream f(file, std::ios::binary);
  const std::string data((std::istreambuf_iterator<char>(f)), {});
  int w = 0, h = 0, n = 0;
  const auto* bytes = reinterpret_cast<const stbi_uc*>(data.data());
  stbi_uc* p = stbi_load_from_memory(bytes, int(data.size()), &w, &h, &n, 4);
  if (!p) return out;
  out.w = w, out.h = h;
  for (const stbi_uc* c = p; c != p + size_t(w) * size_t(h) * 4; c += 4) out.pixels.push_back(uint32_t(c[3]) << 24 | uint32_t(c[0]) << 16 | uint32_t(c[1]) << 8 | c[2]);
  stbi_image_free(p);
  return out;
}
static SDL_Surface* logo(const fs::path& root) { return SDL_LoadPNG((root / "menu" / "dolnative.png").c_str()); }

// the user folders Dolphin may have: its own, and that of its Flatpak
static std::vector<fs::path> dolphin_roots() {
  std::vector<fs::path> roots;
  if (const char* d = getenv("APPDATA")) roots.push_back(fs::path(d) / "dolphin-emu");
  if (const char* h = getenv("HOME")) roots.push_back(fs::path(h) / ".dolphin-emu"), roots.push_back(fs::path(h) / ".var/app/org.DolphinEmu.dolphin-emu/data/dolphin-emu");
  return roots;
}
} // namespace sys
