// The texts shown by the menu (menu/), the in-game menu and the achievements, in the six languages of the European
// GameCube: texts.inc, a row per text. The French one is its key in the code: T("Cartes mémoire"). A text without a
// row is shown as it is. {0}, {1}... are replaced by the values that follow. tools/texts.py reads the same table.
#pragma once
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned short __stdcall GetUserDefaultUILanguage(void);
#else
extern "C" unsigned short GetUserDefaultUILanguage(void); // linux/windows.c
#endif

namespace texts {
enum { FR, EN, DE, ES, IT, NL, kLanguages };
inline constexpr const char* kCodes[kLanguages] = {"fr", "en", "de", "es", "it", "nl"};
struct Row { const char* in[kLanguages]; };
inline constexpr Row kRows[] = {
#include "texts.inc"
};

// of its code; of anything else (null, "auto"): Windows' language, English when it is not one of the six
inline int find_language(const char* code) {
  for (int i = 0; code && i < kLanguages; ++i)
    if (!std::strcmp(code, kCodes[i])) return i;
  constexpr int windows[kLanguages] = {0x0C, 0x09, 0x07, 0x0A, 0x10, 0x13};
  for (int i = 0; i < kLanguages; ++i)
    if ((GetUserDefaultUILanguage() & 0x3FF) == windows[i]) return i;
  return EN;
}
inline int language = find_language(std::getenv("DOLN_LANG")); // set by the menu for the game and the tools

inline const char* find(const char* fr) {
  static const std::unordered_map<std::string_view, const Row*> rows = [] {
    std::unordered_map<std::string_view, const Row*> m;
    for (const Row& r : kRows) m.emplace(r.in[FR], &r);
    return m;
  }();
  const auto it = rows.find(fr);
  return it == rows.end() ? fr : it->second->in[language];
}
inline std::string value(const std::string& s) { return s; }
template <class N> std::enable_if_t<std::is_integral_v<N>, std::string> value(N n) { return std::to_string(n); }

template <class... A> std::string T(const char* fr, const A&... a) {
  const std::string values[] = {value(a)..., ""};
  std::string out;
  for (const char* p = find(fr); *p; ++p)
    if (*p == '{' && p[1] >= '0' && size_t(p[1] - '0') < sizeof...(a) && p[2] == '}') out += values[p[1] - '0'], p += 2;
    else out += *p;
  return out;
}
} // namespace texts
