// The cards as the games write them (Aurora's CardRawFile, patched), read again by the launcher's own code
// (menu/card.hpp): blocks given back, two saves never on the same blocks, dates, a counter that wraps around.
#include "../menu/card.hpp"
#include "../extern/aurora/lib/card/CardRawFile.hpp"
using namespace aurora::card;
#define CHECK(x) do { if (!(x)) { std::printf("test_card_engine.cpp:%d: %s\n", __LINE__, #x); return 1; } } while (0)
constexpr size_t kB = 0x2000;

int main() {
  const auto path = std::filesystem::temp_directory_path() / "dolnative-test-card-engine.raw";
  std::filesystem::remove(path);
  const auto start = [&](CardRawFile& c) { c.InitCard("GMSP", "01"); return c.open(path) && c.getError() == ECardResult::READY; };
  {
    CardRawFile c;
    c.InitCard("GMSJ", "01");
    c.open(path);
    c.format(ECardSlot::SlotA, ECardSize::Card59Mb, EEncoding::SJIS);
  }
  CHECK(card::Card::load(path) && card::Card::load(path)->image()[0x25] == 1);
  std::vector<uint8_t> data(8 * kB);
  for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 31 + i / 251);
  const auto save = [&](CardRawFile& c, const char* name, size_t blocks) {
    FileHandle f;
    if (c.createFile(name, blocks * kB, f) != ECardResult::READY) return false;
    c.commit();
    if (c.fileWrite(f, data.data(), blocks * kB) != ECardResult::READY) return false;
    c.commit();
    return true;
  };
  CardRawFile c;
  CHECK(start(c));
  // the launcher's reading, the card closed meanwhile: a game holds it alone
  const auto reread = [&] { c.close(); auto l = card::Card::load(path); return start(c) ? l : std::nullopt; };
  CHECK(save(c, "kept", 5));
  for (int i = 0; i < 23000; ++i) { // thousands of saves replaced: no block lost, and the 16-bit counters wrap around
    CHECK(save(c, "again", 1 + i % 8));
    CHECK(c.deleteFile("again") == ECardResult::READY);
    c.commit();
    if (i % 5000 == 0) {
      const auto l = reread();
      CHECK(l && l->free_blocks() == 54 && l->saves().size() == 1 && l->saves()[0].second.data == card::Bytes(data.begin(), data.begin() + 5 * kB));
    }
  }
  c.close();
  CHECK(start(c)); // read again after the wrap: the newest copies
  int32_t bytes = 0, files = 0;
  c.getFreeBlocks(bytes, files);
  CHECK(bytes == 54 * int(kB) && files == 126);
  for (int i = 0; i < 54; ++i) CHECK(save(c, ("full" + std::to_string(i)).c_str(), 1)); // every block announced can be used
  c.getFreeBlocks(bytes, files);
  CHECK(bytes == 0);
  FileHandle f;
  CHECK(c.createFile("more", kB, f) == ECardResult::INSSPACE);
  const auto l = reread();
  CHECK(l && l->saves().size() == 55 && l->free_blocks() == 0);
  for (const auto& [i, s] : l->saves()) CHECK(std::equal(s.data.begin(), s.data.end(), data.begin()));
  // the date follows the last write
  CHECK(c.openFile("kept", f) == ECardResult::READY);
  const auto date = [&] { for (const auto& [i, s] : reread()->saves()) if (s.blocks() == 5) return s.time(); return time_t(0); };
  const time_t before = date();
  const time_t t = time(nullptr);
  while (time(nullptr) < t + 2) {}
  CHECK(c.fileWrite(f, data.data(), kB) == ECardResult::READY);
  c.commit();
  CHECK(date() > before);
  // cut between the table and the directory of a new save: its blocks are lost, not given twice
  CHECK(c.deleteFile("full3") == ECardResult::READY && c.deleteFile("full4") == ECardResult::READY);
  c.close();
  const auto old = card::read_file(path);
  CHECK(start(c));
  CHECK(save(c, "cut", 2));
  c.close();
  auto now = card::read_file(path);
  std::copy(old.begin() + kB, old.begin() + 3 * kB, now.begin() + kB); // the directories as before
  CHECK(card::write_file(path, now));
  CHECK(start(c));
  c.getFreeBlocks(bytes, files);
  CHECK(bytes == 0 && c.openFile("cut", f) == ECardResult::NOFILE);
  c.close();
  std::filesystem::remove(path);
  std::puts("test_card_engine: ok");
}
