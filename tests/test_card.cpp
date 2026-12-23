// menu/card.hpp: a card made, filled, emptied, read again, damaged; a save through each file format.
// With arguments, card images to read (their saves are printed, taken to a new card and compared).
#include "../menu/card.hpp"
#define CHECK(x) do { if (!(x)) { std::printf("test_card.cpp:%d: %s\n", __LINE__, #x); return 1; } } while (0)

static card::Save make(const char* game, const char* name, int blocks, uint8_t seed) {
  card::Save s;
  s.entry.assign(card::kEntry, 0xFF);
  std::memcpy(s.entry.data(), game, 6);
  s.entry[7] = 0;
  std::memset(&s.entry[8], 0, 32);
  std::memcpy(&s.entry[8], name, std::strlen(name));
  std::memset(&s.entry[0x28], 0, 0x18);
  card::put16(&s.entry[0x38], uint32_t(blocks));
  s.data.resize(size_t(blocks) * card::kBlock);
  for (size_t i = 0; i < s.data.size(); ++i) s.data[i] = uint8_t(seed + i * 7 + i / 8192);
  std::memcpy(s.data.data(), "Title", 6);
  return s;
}
static bool put(const std::filesystem::path& p, const card::Bytes& b) { return card::write_file(p, b); }

int main(int argc, char** argv) {
  using namespace card;
  const auto dir = std::filesystem::temp_directory_path() / "dolnative-test-card";
  std::filesystem::remove_all(dir);
  Card c = Card::blank(4);
  CHECK(c.total() == 59 && c.free_blocks() == 59 && c.saves().empty());
  const Save a = make("GZLP01", "gczelda", 12, 1), b = make("GMSP01", "super_mario_sunshine", 7, 9), d = make("GALP01", "x", 30, 3);
  CHECK(c.add(a) == Card::Done && c.add(b) == Card::Done && c.add(a) == Card::Exists);
  CHECK(c.free_blocks() == 40 && c.add(make("GAAP01", "big", 41, 0)) == Card::Full && c.free_blocks() == 40);
  c.erase(c.find(a)); // a hole at the start: the next save lies on both sides of the one left
  CHECK(c.add(d) == Card::Done && c.free_blocks() == 22 && c.find(a) < 0);
  CHECK(write_file(dir / "MemoryCardA.EUR.raw", c.image(), true));
  auto r = Card::load(dir / "MemoryCardA.EUR.raw");
  CHECK(r && r->saves().size() == 2 && r->free_blocks() == 22);
  CHECK(r->saves()[size_t(0)].second.data == d.data || r->saves()[size_t(1)].second.data == d.data);
  CHECK(r->saves()[0].second.comment(0) == "Title");
  // written again: the one before is kept; one damaged copy of the directory: the other one answers
  r->erase(r->find(b));
  CHECK(write_file(dir / "MemoryCardA.EUR.raw", r->image(), true) && Card::load(dir / "MemoryCardA.EUR.raw.bak")->saves().size() == 2);
  for (size_t copy : {1, 2, 3, 4}) {
    Bytes hurt = c.image();
    hurt[copy * kBlock + 100] ^= 1;
    CHECK(Card::parse(hurt));
  }
  Bytes hurt = c.image();
  hurt[kBlock + 100] ^= 1, hurt[2 * kBlock + 100] ^= 1;
  CHECK(!Card::parse(hurt) && !Card::parse(Bytes(100)) && !Card::parse(Bytes(kBlock * 64)));
  // too many saves
  Card full = Card::blank(128);
  for (int i = 0; i < 127; ++i) CHECK(full.add(make("GZLP01", std::to_string(i).c_str(), 1, uint8_t(i))) == Card::Done);
  CHECK(full.add(a) == Card::TooMany && full.saves().size() == 127);
  // .gci, .gcs, .sav, .raw
  CHECK(export_gci(a, dir / gci_name(a)) && gci_name(a) == L"01-GZLP-gczelda.gci");
  auto one = read_saves(dir / gci_name(a));
  CHECK(one.size() == 1 && one[0].entry == a.entry && one[0].data == a.data);
  Bytes gcs(0x110), sav(0x80), swapped = a.entry;
  std::memcpy(gcs.data(), "GCSAVE", 6), std::memcpy(sav.data(), "DATELGC_SAVE", 12);
  gcs.insert(gcs.end(), a.entry.begin(), a.entry.end()), gcs[0x110 + 0x39] = 1; // a wrong size in it
  gcs.insert(gcs.end(), a.data.begin(), a.data.end());
  std::swap(swapped[6], swapped[7]);
  for (size_t i = 0x2C; i < 0x40; i += 2) std::swap(swapped[i], swapped[i + 1]);
  sav.insert(sav.end(), swapped.begin(), swapped.end()), sav.insert(sav.end(), a.data.begin(), a.data.end());
  CHECK(put(dir / "a.gcs", gcs) && put(dir / "a.sav", sav));
  for (const char* n : {"a.gcs", "a.sav"}) {
    one = read_saves(dir / n);
    CHECK(one.size() == 1 && one[0].same_file(a) && one[0].blocks() == 12 && one[0].data == a.data);
  }
  CHECK(read_saves(dir / "MemoryCardA.EUR.raw.bak").size() == 2 && read_saves(dir / "none").empty());
  sav.resize(sav.size() - 5000); // cut short
  CHECK(put(dir / "a.gci", Bytes(a.entry)) && read_saves(dir / "a.gci").empty());
  std::filesystem::remove_all(dir);

  for (int i = 1; i < argc; ++i) {
    auto k = Card::load(argv[i]);
    std::printf("%s: %s\n", argv[i], k ? "card" : "not a card");
    if (!k) return 1;
    Card n = Card::blank(128);
    for (auto& [slot, s] : k->saves()) {
      std::printf("  %2d %s%s %-32s %3zu blocks, banner %zu, icon frames %zu | %s | %s\n", slot, s.game().c_str(), s.maker().c_str(),
                  s.name().c_str(), s.blocks(), s.banner().size(), s.icons().size(), s.comment(0).c_str(), s.comment(1).c_str());
      CHECK(n.add(s) == Card::Done && n.saves()[size_t(n.find(s))].second.data == s.data);
    }
    std::printf("  %zu free of %zu\n", k->free_blocks(), k->total());
  }
  std::puts("cards: ok");
  return 0;
}
