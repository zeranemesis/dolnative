// Cheat codes: Gecko and decrypted Action Replay codes that write to memory, applied once per image of the game.
// The game's program is translated beforehand: a code that patches its instructions changes nothing, and is said not to work.
// The file of a game, %APPDATA%\dolnative\codes\<game ID>.txt, is written as Dolphin's: [Gecko] or [ActionReplay], "$name",
// then the lines of the code; [Gecko_Enabled] and [ActionReplay_Enabled] name those that are on. Dolphin's own lists
// (its folder GameSettings, beside the DolphinTool.exe chosen, and the player's) are read as well, never written.
#define _CRT_SECURE_NO_WARNINGS
#include "codes.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace fs = std::filesystem;
extern "C" {
extern uint8_t* ppc_mem;
extern uint32_t dol_code[7][2]; // host.c: where the program's instructions are, first address and end
int ra_is_hardcore(void);       // achievements.cpp: no cheating then
}

static constexpr uint32_t kBase = 0x80000000u, kEnd = 0x81800000u;
static std::vector<Cheat> g_list;

// ---- memory: only the console's, an address elsewhere does nothing ----
static bool in_memory(uint32_t a, uint32_t n) { return a >= kBase && a < kEnd && n <= kEnd - a; }
static uint32_t load(uint32_t a, int size) {
  if (!in_memory(a, size)) return 0;
  uint32_t v = 0;
  for (int i = 0; i < size; ++i) v = v << 8 | ppc_mem[a - kBase + i];
  return v;
}
static void store(uint32_t a, uint32_t v, int size) {
  if (!in_memory(a, size)) return;
  uint8_t to[4]; // only when it changes: the picture of a texture written over is made again
  for (int i = 0; i < size; ++i) to[i] = uint8_t(v >> 8 * (size - 1 - i));
  if (std::memcmp(ppc_mem + (a - kBase), to, size)) std::memcpy(ppc_mem + (a - kBase), to, size);
}
static bool is_code(uint32_t a) {
  for (const auto& r : dol_code)
    if (a >= r[0] && a < r[1]) return true;
  return false;
}

// why a code cannot work, for texts.inc
static const char* const kWhyShown[] = {
  "Ce code modifie le programme du jeu, déjà traduit pour le PC.",
  "Ce code utilise une fonction qui n'est pas prise en charge.",
  "Ce code est chiffré : cherchez sa version déchiffrée."};
static const char *const kPatches = kWhyShown[0], *const kUnknown = kWhyShown[1], *const kLocked = kWhyShown[2];

// ---- Gecko ----
// one pass over a code; dry: nothing is written, the reason it cannot work is returned instead
static const char* gecko(const Cheat& c, bool dry) {
  uint32_t ba = kBase, po = kBase;
  bool ba_known = true;  // dry: else the address comes from memory
  std::vector<bool> run; // the conditions entered, true while they hold
  const auto running = [&] { return dry || std::find(run.begin(), run.end(), false) == run.end(); };
  const auto end_if = [&](uint32_t n) { while (n-- && !run.empty()) run.pop_back(); };
  for (size_t i = 0; i < c.lines.size(); ++i) {
    const auto [a, b] = c.lines[i];
    const uint32_t type = a >> 24 & 0xEE; // without the pointer's bit and the address's 25th
    const bool pointer = a & 0x10000000;
    const uint32_t at = (pointer && type < 0x40 ? po : ba) + (a & 0x01FFFFFF);
    const auto written = [&](uint32_t from) { return dry && !pointer && ba_known && is_code(from); };
    if (type < 0x40 && type >= 0x20) { // conditions
      if (at & 1) end_if(1);
      const uint32_t from = at & ~1u;
      if (dry) continue;
      const int test = type >> 1 & 3;
      const uint32_t v = type < 0x28 ? load(from & ~3u, 4) : load(from, 2) & ~(b >> 16) & 0xFFFF, w = type < 0x28 ? b : b & 0xFFFF;
      // inside a condition that does not hold, it counts but is not read
      run.push_back(running() && (test == 0 ? v == w : test == 1 ? v != w : test == 2 ? v > w : v < w));
    } else if (type == 0x00) {
      if (written(at)) return kPatches;
      if (!dry && running()) for (uint32_t n = 0; n <= b >> 16; ++n) store(at + n, b, 1);
    } else if (type == 0x02) {
      if (written(at)) return kPatches;
      if (!dry && running()) for (uint32_t n = 0; n <= b >> 16; ++n) store(at + 2 * n, b, 2);
    } else if (type == 0x04) {
      if (written(at)) return kPatches;
      if (!dry && running()) store(at, b, 4);
    } else if (type == 0x06) { // a string of b bytes, on the next lines
      const size_t rows = (size_t(b) + 7) / 8;
      if (rows > c.lines.size() - i - 1) return kUnknown;
      if (written(at)) return kPatches;
      if (!dry && running())
        for (uint32_t n = 0; n < b; ++n) {
          const auto& row = c.lines[i + 1 + n / 8];
          store(at + n, (n & 4 ? row.second : row.first) >> 8 * (3 - n % 4), 1);
        }
      i += rows;
    } else if (type == 0x08) { // a series: the address and the value go on by steps
      if (++i >= c.lines.size()) return kUnknown;
      const auto [t, step] = c.lines[i];
      const uint32_t size = t >> 28;
      if (size > 2) return kUnknown;
      if (written(at)) return kPatches;
      if (!dry && running())
        for (uint32_t n = 0; n <= (t >> 16 & 0xFFF); ++n) store(at + n * (t & 0xFFFF), b + n * step, 1 << size);
    } else if ((type & 0xE0) == 0x40) { // ba and po: 0 loaded from memory, 2 set, 4 stored; TYZN: added to, from ba or po, a register
      const uint32_t what = a >> 24 & 0x0E;
      if ((what & 7) > 4 || a & 0x0100F000) return kUnknown; // (Gecko's own registers)
      const bool of_po = what & 8;
      uint32_t& it = of_po ? po : ba;
      const uint32_t from = b + (a & 0x00010000 ? (pointer ? po : ba) : 0);
      if (dry) { if (!of_po) ba_known = false; continue; }
      if (!running()) continue;
      if ((what & 7) == 4) store(from & ~3u, it, 4);
      else {
        const uint32_t v = (what & 7) == 0 ? load(from & ~3u, 4) : from;
        it = a & 0x00100000 ? it + v : v;
      }
    } else if (type == 0xE0 || type == 0xE2) { // the end of every condition, or of some; ba and po set
      if (type == 0xE0) run.clear();
      const bool other = type == 0xE2 && a & 0x00100000; // "else": the last condition left is turned over
      if (type == 0xE2) end_if(a & 0xFF);
      if (other && !run.empty()) run.back() = !run.back();
      if (b >> 16) ba = b & 0xFFFF0000, ba_known = true;
      if (b & 0xFFFF) po = b << 16;
    } else {
      return type >= 0xC0 && type <= 0xC6 ? kPatches : kUnknown; // C0, C2, C6: instructions
    }
  }
  return nullptr;
}

// ---- Action Replay ----
static bool holds(int test, uint32_t v, uint32_t w, int size) {
  const int s = 32 - 8 * size;
  const int32_t sv = int32_t(v << s) >> s, sw = int32_t(w << s) >> s;
  switch (test) {
  case 1: return v == w;
  case 2: return v != w;
  case 3: return sv < sw;
  case 4: return sv > sw;
  case 5: return v < w;
  case 6: return v > w;
  default: return (v & w) != 0;
  }
}
static const char* replay(const Cheat& c, bool dry) {
  int skip = 0;        // lines left out by a condition
  bool block = false;  // or all until its end
  for (size_t i = 0; i < c.lines.size(); ++i) {
    const auto [a, b] = c.lines[i];
    if (block) { block = a || b != 0x40000000; continue; }
    if (skip) { --skip; continue; }
    if (!a) { // the orders without an address
      const uint32_t order = b >> 29;
      if (!b) break;         // the end
      if (order == 2) continue; // of a condition's block
      if (order == 4) {      // fill: the next line holds the value, its step, the number and the step of the address
        if (++i >= c.lines.size()) return kUnknown;
        const auto [value, how] = c.lines[i];
        const uint32_t to = kBase | (b & 0x01FFFFFF);
        const int size = std::min(1 << (b >> 25 & 3), 4);
        if (dry) { if (is_code(to)) return kPatches; continue; }
        for (uint32_t n = 0; n < (how >> 16 & 0xFF); ++n)
          store(to + n * uint32_t(int32_t(int16_t(how & 0xFFFF))) * size, value + n * uint32_t(int32_t(int8_t(how >> 24))), size);
        continue;
      }
      return kUnknown;
    }
    const uint32_t kind = a >> 30, test = a >> 27 & 7, to = kBase | (a & 0x01FFFFFF), form = a >> 25 & 3;
    const int size = std::min(1 << form, 4);
    if (test) {
      if (dry) continue;
      const uint32_t w = size == 4 ? b : b & ((1u << 8 * size) - 1);
      if (holds(int(test), load(to, size), w, size)) continue;
      if (kind == 0) skip = 1;
      else if (kind == 1) skip = 2;
      else if (kind == 2) block = true;
      else break;
    } else if (kind == 0) { // written, 8 and 16 bits several times
      if (dry) { if (is_code(to)) return kPatches; continue; }
      const uint32_t times = size == 1 ? b >> 8 : size == 2 ? b >> 16 : 0;
      for (uint32_t n = 0; n <= times && in_memory(to + n * size, size); ++n) store(to + n * size, b, size);
    } else if (kind == 1) { // through a pointer
      if (dry) continue;
      const uint32_t p = load(to, 4);
      store(size == 1 ? p + (b >> 8) : size == 2 ? p + (b >> 16) * 2 : p, b, size);
    } else if (kind == 2) { // added
      if (dry) { if (is_code(to)) return kPatches; continue; }
      if (form == 3) {
        const uint32_t v = load(to, 4);
        float f;
        std::memcpy(&f, &v, 4), f += float(b);
        uint32_t r;
        std::memcpy(&r, &f, 4), store(to, r, 4);
      } else store(to, load(to, size) + b, size);
    } else if (dry && form == 0) continue; // the master code of the cartridge: nothing to do here
    else if (dry) return kUnknown;
  }
  return nullptr;
}

// once per image, on the game's thread (natives_vi.c)
extern "C" void codes_frame(void) {
  static bool loaded;
  if (!loaded) loaded = true, codes_load();
  if (g_list.empty() || ra_is_hardcore()) return;
  for (const Cheat& c : g_list)
    if (c.on && !c.why) c.replay ? replay(c, false) : gecko(c, false);
}

// ---- the files ----
static std::string trimmed(std::string s) {
  const size_t a = s.find_first_not_of(" \t\r\n\xEF\xBB\xBF"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
static bool hex(const std::string& s, uint32_t& v) {
  if (s.size() != 8 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
  v = uint32_t(std::strtoul(s.c_str(), nullptr, 16));
  return true;
}
// a line of a code: 1; an encrypted one (XXXX-XXXX-XXXXX): 2; something else: 0
static int code_line(const std::string& s, std::pair<uint32_t, uint32_t>& to) {
  std::istringstream words(s);
  std::string a, b, more;
  words >> a >> b >> more;
  if (more.empty() && hex(a, to.first) && hex(b, to.second)) return 1;
  return b.empty() && a.size() == 15 && a[4] == '-' && a[9] == '-' && a.find_first_not_of("0123456789ABCDEFGHJKMNPQRTUVWXYZ-") == std::string::npos ? 2 : 0;
}
// loose: a text copied from a page, where a name may have no $
static std::vector<Cheat> read_codes(std::istream& in, std::vector<std::pair<bool, std::string>>* enabled, bool loose) {
  enum { NONE, CODES, ENABLED } part = loose ? CODES : NONE;
  bool ar = false, named = false;
  std::vector<Cheat> list;
  std::string title;
  for (std::string line; std::getline(in, line);) {
    line = trimmed(line);
    if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '*') continue;
    if (line[0] == '[' && line.back() == ']') {
      const std::string s = line.substr(1, line.size() - 2);
      const bool known = s == "Gecko" || s == "ActionReplay" || s == "AR" || s.ends_with("_Enabled");
      if (s == "Gecko" || s == "ActionReplay" || s == "AR") part = CODES, ar = s != "Gecko", named = false;
      else if (s == "Gecko_Enabled" || s == "ActionReplay_Enabled") part = ENABLED, ar = s[0] == 'A';
      else if (!loose) part = NONE;
      if (known || !loose) continue; // (loose: a name between brackets)
    }
    if (part == ENABLED && line[0] == '$') {
      if (enabled) enabled->emplace_back(ar, trimmed(line.substr(1)));
      continue;
    }
    if (part != CODES) continue;
    std::pair<uint32_t, uint32_t> words;
    const int is = code_line(line, words);
    if (!is) {
      if (line[0] == '$' || loose) title = trimmed(line[0] == '$' ? line.substr(1) : line), named = false;
      continue;
    }
    if (!named) named = true, list.emplace_back(), list.back().name = title, list.back().replay = ar || is == 2;
    if (is == 2) list.back().why = kLocked;
    else list.back().lines.push_back(words);
  }
  for (Cheat& c : list)
    if (!c.why) c.why = c.replay ? replay(c, true) : gecko(c, true);
  return list;
}

static std::string game_id() {
  std::string id;
  for (int i = 0; i < 6; ++i) {
    const char ch = ppc_mem ? char(ppc_mem[i]) : 0;
    if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z'))) return "";
    id += ch;
  }
  return id;
}
static fs::path own_file() {
#ifdef _WIN32
  if (const wchar_t* file = _wgetenv(L"DOLN_CODES")) return file; // tests
  const wchar_t* base = _wgetenv(L"APPDATA");
#else
  if (const char* file = std::getenv("DOLN_CODES")) return file;
  const char* base = std::getenv("APPDATA");
#endif
  const std::string id = game_id();
  if (!base || id.empty()) return {};
  return fs::path(base) / "dolnative" / "codes" / (id + ".txt");
}
std::string codes_path() {
  const fs::path file = own_file();
  if (file.empty()) return "";
  std::error_code none;
  if (!fs::exists(file, none)) {
    fs::create_directories(file.parent_path(), none);
    std::ofstream(file, std::ios::binary) <<
      "# Codes Gecko et Action Replay (déchiffrés) de ce jeu / Gecko and (decrypted) Action Replay codes of this game\n"
      "#\n# [Gecko]\n# $Nom du code / Name of the code\n# 04123456 00000063\n\n[Gecko]\n\n[ActionReplay]\n";
  }
  const auto name = file.u8string();
  return std::string(name.begin(), name.end());
}
std::vector<Cheat>& codes_list() { return g_list; }

void codes_load() {
  const std::vector<Cheat> before = std::move(g_list);
  g_list.clear();
  std::vector<std::pair<bool, std::string>> enabled;
  if (std::ifstream in{own_file(), std::ios::binary}; in) {
    g_list = read_codes(in, &enabled, false);
    for (Cheat& c : g_list) c.ours = true;
  }
  const std::string id = game_id();
#ifdef _WIN32
  if (!id.empty() && !_wgetenv(L"DOLN_CODES")) { // Dolphin's: the player's, then those it comes with
    std::vector<fs::path> folders;
    if (const wchar_t* base = _wgetenv(L"APPDATA")) folders.push_back(fs::path(base) / "Dolphin Emulator" / "GameSettings");
    if (const wchar_t* tool = _wgetenv(L"DOLPHINTOOL"))
      folders.push_back(fs::path(tool).parent_path() / "User" / "GameSettings"), folders.push_back(fs::path(tool).parent_path() / "Sys" / "GameSettings");
    for (const fs::path& folder : folders)
      for (const std::string& name : {id, id.substr(0, 3)})
        if (std::ifstream in{folder / (name + ".ini"), std::ios::binary}; in)
          for (Cheat& c : read_codes(in, nullptr, false)) // those that can work, once
            if (!c.why && !c.name.empty() && std::none_of(g_list.begin(), g_list.end(), [&](const Cheat& o) { return o.name == c.name && o.replay == c.replay; }))
              g_list.push_back(std::move(c));
  }
#endif
  for (Cheat& c : g_list)
    c.on = !c.why && std::find(enabled.begin(), enabled.end(), std::pair{c.replay, c.name}) != enabled.end();
  for (const Cheat& c : g_list)
    if (c.on && std::none_of(before.begin(), before.end(), [&](const Cheat& o) { return o.on && o.name == c.name; }))
      std::fprintf(stderr, "dolnative: cheat code on: %s\n", c.name.c_str());
}

// the file as it is, its lists of what is on written again
static bool write_enabled(const std::string& more = "") {
  const std::string path = codes_path();
  if (path.empty()) return false;
  std::string kept;
  {
    std::ifstream in(own_file(), std::ios::binary);
    bool listing = false;
    for (std::string line; std::getline(in, line);) {
      const std::string s = trimmed(line);
      if (!s.empty() && s[0] == '[') listing = s.ends_with("_Enabled]");
      if (!listing) kept += line + "\n";
    }
  }
  while (kept.ends_with("\n\n")) kept.pop_back();
  kept += more;
  for (const bool ar : {false, true}) {
    std::string names;
    for (const Cheat& c : g_list)
      if (c.on && c.replay == ar) names += "$" + c.name + "\n";
    if (!names.empty()) kept += (ar ? "\n[ActionReplay_Enabled]\n" : "\n[Gecko_Enabled]\n") + names;
  }
  std::ofstream out(own_file(), std::ios::binary);
  return bool(out << kept);
}
bool codes_toggle(size_t i) {
  if (i >= g_list.size() || g_list[i].why) return false;
  g_list[i].on = !g_list[i].on;
  write_enabled();
  return true;
}
int codes_add(const std::string& text) {
  std::istringstream in(text);
  std::vector<Cheat> found = read_codes(in, nullptr, true);
  std::string more;
  int n = 0;
  for (Cheat& c : found) {
    if (c.lines.empty() && !c.why) continue;
    const std::string wanted = c.name.empty() ? "Code" : c.name;
    c.name = wanted; // a name of its own: it is what tells which one is on
    for (int k = 2; std::any_of(g_list.begin(), g_list.end(), [&](const Cheat& o) { return o.name == c.name; }); ++k) c.name = wanted + " " + std::to_string(k);
    ++n;
    if (c.lines.empty()) continue; // encrypted: said, not kept
    more += (c.replay ? "\n[ActionReplay]\n$" : "\n[Gecko]\n$") + c.name + "\n";
    for (const auto& [a, b] : c.lines) {
      char line[32];
      std::snprintf(line, sizeof line, "%08X %08X\n", a, b);
      more += line;
    }
    g_list.push_back(c), g_list.back().ours = true;
  }
  if (!more.empty()) {
    write_enabled(more);
    codes_load();
  }
  return more.empty() ? 0 : n;
}
