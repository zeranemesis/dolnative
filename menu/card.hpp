// GameCube memory cards as the launcher manages them: a card image (.raw, the console's own layout, the one
// runtime/natives_card.c plays on), its saves listed, copied, erased, exported and imported (.gci, .gcs, .sav, .raw).
// The layout: blocks of 8 KB; the header, two copies of the directory, two of the block table, then the saves.
// Everything is big-endian. Tested by tests/test_card.cpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#include "../runtime/linux/crt.h"
#endif

namespace card {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
constexpr size_t kBlock = 0x2000, kEntry = 0x40, kFiles = 127, kFirst = 5; // the first block of the saves

inline uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
inline uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
inline void put16(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 8), p[1] = uint8_t(v); }

// the console's two sums over big-endian halfwords: of the values, of their complements
inline void sums(const uint8_t* p, size_t size, uint8_t* out) {
  uint16_t a = 0, b = 0;
  for (size_t i = 0; i < size; i += 2) a = uint16_t(a + get16(p + i)), b = uint16_t(b + uint16_t(~get16(p + i)));
  put16(out, a == 0xFFFF ? 0 : a), put16(out + 2, b == 0xFFFF ? 0 : b);
}

// One save: its directory entry (64 bytes) and its blocks, as in a .gci file
struct Save {
  Bytes entry, data;
  std::string game() const { return {reinterpret_cast<const char*>(entry.data()), 4}; }
  std::string maker() const { return {reinterpret_cast<const char*>(entry.data()) + 4, 2}; }
  std::string name() const { // the file name, what a game looks for
    const char* p = reinterpret_cast<const char*>(entry.data()) + 8;
    return {p, strnlen(p, 32)};
  }
  size_t blocks() const { return get16(&entry[0x38]); }
  time_t time() const { return time_t(get32(&entry[0x28])) + 946684800; } // seconds since 2000
  bool same_file(const Save& o) const { return game() == o.game() && maker() == o.maker() && name() == o.name(); }
  bool valid() const {
    if (entry.size() != kEntry || !blocks() || data.size() != blocks() * kBlock || name().empty()) return false;
    return std::all_of(entry.begin(), entry.begin() + 6, [](uint8_t c) { return c >= '0' && c <= 'z'; });
  }
  // the two lines of 32 characters the console shows: raw, Shift-JIS or Windows-1252
  std::string comment(int line) const {
    const size_t at = size_t(get32(&entry[0x3C])) + size_t(line) * 32;
    if (at + 32 > data.size()) return {};
    const char* p = reinterpret_cast<const char*>(&data[at]);
    return {p, strnlen(p, 32)};
  }

  using Picture = std::vector<uint32_t>; // ARGB
  // the banner (96x32), then each frame of the icon (32x32), stored one after the other from the entry's offset
  Picture banner() const { return pictures().first; }
  std::vector<Picture> icons() const { return pictures().second; }
  std::pair<Picture, std::vector<Picture>> pictures() const {
    std::pair<Picture, std::vector<Picture>> out;
    size_t at = get32(&entry[0x2C]);
    const int format = entry[7] & 3;
    if (at >= data.size()) return out; // 0xFFFFFFFF: none
    if (format == 1) out.first = indexed(at, at + 96 * 32, 96, 32), at += 96 * 32 + 0x200;
    if (format == 2) out.first = colours(at, 96, 32), at += 96 * 32 * 2;
    const uint16_t formats = get16(&entry[0x30]), speeds = get16(&entry[0x32]);
    const auto kind = [&](int i) { return formats >> 2 * i & 3; };
    size_t shared = at; // the palette of the frames that share one: after them all
    int frames = 0;
    while (frames < 8 && (speeds >> 2 * frames & 3)) ++frames;
    for (int i = 0; i < frames; ++i) shared += kind(i) == 1 ? 0x400 : kind(i) == 2 ? 0x800 : kind(i) == 3 ? 0x600 : 0;
    for (int i = 0; i < frames; ++i) {
      if (kind(i) == 1) out.second.push_back(indexed(at, shared, 32, 32)), at += 0x400;
      if (kind(i) == 2) out.second.push_back(colours(at, 32, 32)), at += 0x800;
      if (kind(i) == 3) out.second.push_back(indexed(at, at + 0x400, 32, 32)), at += 0x600;
      if (kind(i) == 0 && !out.second.empty()) out.second.push_back(out.second.back()); // the frame before, held
    }
    return out;
  }

private:
  static uint32_t rgb5a3(uint16_t v) {
    if (v & 0x8000) return 0xFF000000u | (v >> 10 & 31) * 255 / 31 << 16 | (v >> 5 & 31) * 255 / 31 << 8 | (v & 31) * 255 / 31;
    return uint32_t(v >> 12 & 7) * 255 / 7 << 24 | (v >> 8 & 15) * 17 << 16 | (v >> 4 & 15) * 17 << 8 | (v & 15) * 17;
  }
  Picture colours(size_t at, int w, int h) const { // 4x4 tiles of RGB5A3
    if (at + size_t(w * h) * 2 > data.size()) return {};
    Picture out(size_t(w * h));
    for (int i = 0; i < w * h; ++i) {
      const int tile = i / 16, x = tile % (w / 4) * 4 + i % 4, y = tile / (w / 4) * 4 + i % 16 / 4;
      out[size_t(y * w + x)] = rgb5a3(get16(&data[at + size_t(i) * 2]));
    }
    return out;
  }
  Picture indexed(size_t at, size_t palette, int w, int h) const { // 8x4 tiles of indices into 256 RGB5A3 colours
    if (at + size_t(w * h) > data.size() || palette + 0x200 > data.size()) return {};
    Picture out(size_t(w * h));
    for (int i = 0; i < w * h; ++i) {
      const int tile = i / 32, x = tile % (w / 8) * 8 + i % 8, y = tile / (w / 8) * 4 + i % 32 / 8;
      out[size_t(y * w + x)] = rgb5a3(get16(&data[palette + size_t(data[at + size_t(i)]) * 2]));
    }
    return out;
  }
};

inline Bytes read_file(const fs::path& path, size_t limit = 17u << 20) {
  Bytes out;
  std::error_code e;
  const auto size = fs::file_size(path, e);
  if (e || size > limit) return out;
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return out;
  out.resize(size_t(size));
  if (fread(out.data(), 1, out.size(), f) != out.size()) out.clear();
  fclose(f);
  return out;
}
inline bool to_disk(FILE* f) {
#ifdef _WIN32
  return _commit(_fileno(f)) == 0;
#else
  return fsync(fileno(f)) == 0;
#endif
}
// written aside, then put in place: a write cut short never leaves half a file. keep: the old one stays as .bak
inline bool write_file(const fs::path& path, const Bytes& bytes, bool keep = false) {
  std::error_code e;
  fs::create_directories(path.parent_path(), e);
  const fs::path aside = path.wstring() + L".tmp";
  FILE* f = _wfopen(aside.c_str(), L"wb");
  if (!f) return false;
  bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
  ok = ok && fflush(f) == 0 && to_disk(f); // on the disk before it takes the old one's place
  ok = fclose(f) == 0 && ok;
  if (ok && keep && fs::exists(path, e)) {
    fs::copy_file(path, path.wstring() + L".bak", fs::copy_options::overwrite_existing, e);
    ok = !e;
  }
  if (ok) fs::rename(aside, path, e), ok = !e;
  if (!ok) fs::remove(aside, e);
  return ok;
}

// A card image in memory; every change is made there, then written whole
class Card {
public:
  enum Result { Done, Full, TooMany, Exists, Damaged };

  static std::optional<Card> parse(Bytes bytes) {
    // 4 to 128 Mbit (59 to 2043 blocks); some tools write the file without its unused end
    if (bytes.size() < kBlock * kFirst || bytes.size() > (16u << 20)) return {};
    Card c;
    c.m_image = std::move(bytes);
    const size_t megabits = get16(&c.m_image[0x22]);
    uint8_t s[4];
    sums(c.m_image.data(), 0x1FC, s);
    if (std::memcmp(s, &c.m_image[0x1FC], 4) || megabits < 4 || megabits > 128 || (megabits & (megabits - 1))) return {};
    c.m_image.resize(megabits * 16 * kBlock, 0xFF);
    // of the two copies the newest whole one: the console writes them in turn
    c.m_dir = c.newest(1, 0x1FFA, [&](size_t b) { return c.whole(b, 0, 0x1FFC, 0x1FFC); });
    c.m_map = c.newest(3, 4, [&](size_t b) { return c.whole(b, 4, 0x1FFC, 0); });
    if (!c.m_dir || !c.m_map) return {};
    return c;
  }
  static std::optional<Card> load(const fs::path& path) { return parse(read_file(path)); }

  // a new card, formatted as the console does: its serial from the time
  static Card blank(uint16_t megabits = 128, bool japanese = false, uint64_t now = uint64_t(::time(nullptr))) {
    Card c;
    c.m_image.assign(size_t(megabits) * 16 * kBlock, 0xFF);
    uint8_t* h = c.m_image.data();
    std::memset(h, 0, 0x26);
    uint64_t ticks = now * 40500000, r = ticks;
    for (int i = 0; i < 12; ++i) r = r * 6364136223846793005ull + 1442695040888963407ull, h[i] = uint8_t(r >> 40);
    for (int i = 0; i < 8; ++i) h[0x0C + i] = uint8_t(ticks >> 8 * (7 - i));
    put16(h + 0x22, megabits);
    put16(h + 0x24, japanese);
    sums(h, 0x1FC, h + 0x1FC);
    for (size_t b = 1; b <= 2; ++b) put16(&c.m_image[b * kBlock + 0x1FFA], uint32_t(b - 1)), c.seal(b);
    for (size_t b = 3; b <= 4; ++b) {
      uint8_t* t = &c.m_image[b * kBlock];
      std::memset(t, 0, kBlock);
      put16(t + 4, uint32_t(b - 3));
      put16(t + 6, uint32_t(megabits * 16 - kFirst));
      put16(t + 8, uint32_t(kFirst - 1));
      c.seal(b);
    }
    c.m_dir = 2, c.m_map = 4;
    return c;
  }

  const Bytes& image() const { return m_image; }
  size_t total() const { return m_image.size() / kBlock - kFirst; }
  size_t free_blocks() const {
    size_t n = 0;
    for (size_t b = kFirst; b < m_image.size() / kBlock; ++b) n += next(b) == 0;
    return n;
  }
  // the saves, by their place in the directory
  std::vector<std::pair<int, Save>> saves() const {
    std::vector<std::pair<int, Save>> out;
    for (int i = 0; i < int(kFiles); ++i) {
      const uint8_t* e = entry(i);
      if (std::all_of(e, e + 4, [](uint8_t c) { return c == 0xFF; })) continue;
      Save s;
      s.entry.assign(e, e + kEntry);
      size_t left = s.blocks();
      for (size_t b = get16(e + 0x36); left && b >= kFirst && b < m_image.size() / kBlock; b = next(b), --left)
        s.data.insert(s.data.end(), &m_image[b * kBlock], &m_image[b * kBlock] + kBlock);
      if (!left && s.valid()) out.emplace_back(i, std::move(s));
    }
    return out;
  }
  int find(const Save& s) const {
    for (const auto& [i, o] : saves())
      if (o.same_file(s)) return i;
    return -1;
  }
  Result add(const Save& s) {
    if (!s.valid()) return Damaged;
    if (find(s) >= 0) return Exists;
    if (free_blocks() < s.blocks()) return Full;
    int slot = 0;
    while (slot < int(kFiles) && entry(slot)[0] != 0xFF) ++slot;
    if (slot == int(kFiles)) return TooMany;
    change([&] {
      size_t before = 0, first = 0, at = kFirst;
      for (size_t n = 0; n < s.blocks(); ++n) {
        while (next(at)) ++at;
        std::memcpy(&m_image[at * kBlock], &s.data[n * kBlock], kBlock);
        set_next(at, 0xFFFF);
        before ? set_next(before, at) : void(first = at);
        before = at;
      }
      std::memcpy(entry(slot), s.entry.data(), kEntry);
      put16(entry(slot) + 0x36, uint32_t(first));
      put16(&m_image[m_map * kBlock + 8], uint32_t(before)); // the last block given
    });
    return Done;
  }
  void erase(int slot) {
    change([&] {
      size_t b = get16(entry(slot) + 0x36), left = get16(entry(slot) + 0x38);
      while (left-- && b >= kFirst && b < m_image.size() / kBlock) {
        const size_t after = next(b);
        set_next(b, 0);
        b = after;
      }
      std::memset(entry(slot), 0xFF, kEntry);
    });
  }

private:
  Bytes m_image;
  size_t m_dir = 0, m_map = 0; // the blocks of the copies in use

  uint8_t* entry(int i) { return &m_image[m_dir * kBlock + size_t(i) * kEntry]; }
  const uint8_t* entry(int i) const { return &m_image[m_dir * kBlock + size_t(i) * kEntry]; }
  size_t next(size_t b) const { return get16(&m_image[m_map * kBlock + 0xA + (b - kFirst) * 2]); } // 0: free, 0xFFFF: last
  void set_next(size_t b, size_t v) { put16(&m_image[m_map * kBlock + 0xA + (b - kFirst) * 2], uint32_t(v)); }
  bool whole(size_t block, size_t from, size_t size, size_t sum) const {
    uint8_t s[4];
    sums(&m_image[block * kBlock + from], size, s);
    return !std::memcmp(s, &m_image[block * kBlock + sum], 4);
  }
  template <class F> size_t newest(size_t first, size_t counter, F ok) const {
    const bool a = ok(first), b = ok(first + 1);
    if (!a || !b) return a ? first : b ? first + 1 : 0;
    return int16_t(get16(&m_image[(first + 1) * kBlock + counter]) - get16(&m_image[first * kBlock + counter])) >= 0 ? first + 1 : first;
  }
  void seal(size_t block) { // its two sums
    uint8_t* p = &m_image[block * kBlock];
    block <= 2 ? sums(p, 0x1FFC, p + 0x1FFC) : sums(p + 4, 0x1FFC, p);
  }
  // a change is made in the older copies, which become the newest: the ones before stay whole
  template <class F> void change(F f) {
    const size_t dir = 3 - m_dir, map = 7 - m_map;
    std::memcpy(&m_image[dir * kBlock], &m_image[m_dir * kBlock], kBlock);
    std::memcpy(&m_image[map * kBlock], &m_image[m_map * kBlock], kBlock);
    m_dir = dir, m_map = map;
    f();
    uint8_t *d = &m_image[dir * kBlock], *t = &m_image[map * kBlock];
    put16(d + 0x1FFA, get16(d + 0x1FFA) + 1u);
    put16(t + 4, get16(t + 4) + 1u);
    put16(t + 6, uint32_t(free_blocks()));
    seal(dir), seal(map);
  }
};

// The saves of a file brought from elsewhere: .gci (Dolphin, GCMM), .gcs (GameShark), .sav (Max Drive), or a whole
// card (.raw, .gcp, .mci with its own header); by what is inside, not by the extension
inline std::vector<Save> read_saves(const fs::path& path) {
  std::vector<Save> out;
  Bytes b = read_file(path);
  if (b.size() < kEntry + kBlock) return out;
  if (auto c = Card::parse(b)) {
    for (auto& [_, s] : c->saves()) out.push_back(std::move(s));
    return out;
  }
  size_t head = 0;
  const bool datel = !std::memcmp(b.data(), "DATELGC_SAVE", 12);
  if (datel) head = 0x80;
  if (!std::memcmp(b.data(), "GCSAVE", 6)) head = 0x110;
  if (b.size() < head + kEntry + kBlock) return out;
  Save s;
  s.entry.assign(b.begin() + ptrdiff_t(head), b.begin() + ptrdiff_t(head + kEntry));
  if (datel) // the numbers of the entry are kept with their bytes swapped by pairs
    for (size_t i : {0x06, 0x2C, 0x2E, 0x30, 0x32, 0x34, 0x36, 0x38, 0x3A, 0x3C, 0x3E}) std::swap(s.entry[i], s.entry[i + 1]);
  s.data.assign(b.begin() + ptrdiff_t(head + kEntry), b.end());
  if (head) put16(&s.entry[0x38], uint32_t(s.data.size() / kBlock)); // theirs may be wrong: the file's size says it
  s.data.resize(std::min(s.data.size(), s.blocks() * kBlock));
  if (s.valid()) out.push_back(std::move(s));
  return out;
}

// a .gci file of a save, named as Dolphin names them: "01-GZLP-gczelda.gci"
inline std::wstring gci_name(const Save& s) {
  std::wstring out;
  for (char c : s.maker() + "-" + s.game() + "-" + s.name())
    out += c < 32 || c == 127 || std::strchr("<>:\"/\\|?*", c) ? L'_' : wchar_t(uint8_t(c));
  return out + L".gci";
}
inline bool export_gci(const Save& s, const fs::path& path) {
  Bytes b = s.entry;
  b.insert(b.end(), s.data.begin(), s.data.end());
  return write_file(path, b);
}

// the card a game of this code plays on (Aurora's GetCardRegion): "USA", "EUR", "JAP"
inline const wchar_t* region(const std::string& game) {
  return game.size() > 3 && game[3] == 'P' ? L"EUR" : game.size() > 3 && game[3] == 'J' ? L"JAP" : L"USA";
}
} // namespace card
