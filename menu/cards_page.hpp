// The memory card screen, after the console's own: the two slots side by side, the icons of their saves, and for the
// chosen one its banner and its comment; copy, move, erase, format. And what the console could not do: import saves
// from files, folders or Dolphin, and export them. Included by menu.cpp, after its drawing functions.
#pragma once
#include <functional>
#include <shlobj.h>
#include <shellapi.h>
#include "card.hpp"

// where the games keep their cards (runtime/natives_vi.c: the user folder); a game made by a patch has its own
// (tools/mods.py: user_dir)
static fs::path g_patched_cards;
static fs::path cards_dir() {
  if (const wchar_t* d = _wgetenv(L"DOLN_USER_DIR"); d && *d) return d;
  if (!g_patched_cards.empty()) return g_patched_cards;
  const wchar_t* base = _wgetenv(L"APPDATA");
  return (base ? fs::path(base) : cache_dir()) / "dolnative";
}
static const std::pair<const wchar_t*, const wchar_t*> kRegions[] = {{L"EUR", L"Europe"}, {L"USA", L"Amérique"}, {L"JAP", L"Japon"}};
static int region_index(const std::string& game) {
  for (int i = 0; i < 3; ++i)
    if (!std::wcscmp(kRegions[i].first, card::region(game))) return i;
  return 0;
}
static fs::path card_path(int region, int side) {
  return cards_dir() / (std::wstring(L"MemoryCard") + (side ? L"B." : L"A.") + kRegions[region].first + L".raw");
}
static std::wstring comment(const card::Save& s, int line) {
  std::wstring w = widen(s.comment(line), s.game()[3] == 'J' ? 932 : 1252);
  while (!w.empty() && iswspace(w.back())) w.pop_back();
  return w;
}
static std::wstring save_title(const card::Save& s) {
  const std::wstring t = comment(s, 0);
  return t.empty() ? widen(s.name(), 1252) : t;
}
// F-Zero GX and Phantasy Star Online write the serial of the card in their saves
static bool tied_to_card(const card::Save& s) { return s.game().starts_with("GFZ") || s.game().starts_with("GPO") || s.game().starts_with("GPS"); }

// The saves found in files and folders (a folder is searched whole). A save met twice: the newest
struct Gathered {
  std::vector<card::Save> saves;
  std::optional<card::Card> whole; // the only file was a whole card
  size_t files = 0, unread = 0;
};
static Gathered gather(const std::vector<fs::path>& paths) {
  std::vector<fs::path> files;
  for (const fs::path& p : paths) {
    std::error_code e;
    if (!fs::is_directory(p, e)) { files.push_back(p); continue; }
    for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, e); !e && it != fs::recursive_directory_iterator(); it.increment(e)) {
      const std::wstring ext = lower(it->path().extension().wstring());
      if (ext == L".gci" || ext == L".gcs" || ext == L".sav" || ext == L".raw" || ext == L".gcp") files.push_back(it->path());
    }
  }
  Gathered out;
  out.files = files.size();
  for (const fs::path& f : files) {
    const auto found = card::read_saves(f);
    if (files.size() == 1) out.whole = card::Card::load(f);
    if (found.empty() && !card::Card::load(f)) ++out.unread;
    for (const card::Save& s : found) {
      const auto had = std::find_if(out.saves.begin(), out.saves.end(), [&](const card::Save& o) { return o.same_file(s); });
      if (had == out.saves.end()) out.saves.push_back(s);
      else if (had->time() < s.time()) *had = s;
    }
  }
  return out;
}
// Dolphin's cards and save folders, wherever its user folder is
static std::vector<fs::path> dolphin_folders() {
  std::vector<fs::path> roots, out;
  wchar_t path[MAX_PATH];
  DWORD size = sizeof path;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Dolphin Emulator", L"UserConfigPath", RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS) roots.push_back(path);
  if (const wchar_t* d = _wgetenv(L"APPDATA")) roots.push_back(fs::path(d) / "Dolphin Emulator");
  if (PWSTR d = nullptr; SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &d))) roots.push_back(fs::path(d) / "Dolphin Emulator"), CoTaskMemFree(d);
  std::error_code e;
  for (const fs::path& r : roots) {
    const fs::path gc = fs::weakly_canonical(r / "GC", e);
    if (fs::is_directory(gc, e) && std::find(out.begin(), out.end(), gc) == out.end()) out.push_back(gc);
  }
  return out;
}

// Puts saves on the cards of one slot, each on the card of its game's region (made if there is none). replace: what is
// there already gives way. Nothing is written for a card where nothing changed; the card before stays as .bak
struct Brought { size_t done = 0, full = 0, failed = 0; std::vector<card::Save> kept; int region = -1; };
static Brought bring(const Gathered& g, int side, bool replace) {
  Brought out;
  for (int region = 0; region < 3; ++region) {
    std::vector<const card::Save*> mine;
    for (const card::Save& s : g.saves)
      if (region_index(s.game()) == region) mine.push_back(&s);
    if (mine.empty()) continue;
    const fs::path path = card_path(region, side);
    std::error_code e;
    const bool there = fs::exists(path, e);
    auto now = card::Card::load(path);
    if (there && !now) { out.failed += mine.size(); continue; } // damaged: never written over
    size_t done = 0;
    if ((!now || now->saves().empty()) && g.whole && mine.size() == g.saves.size()) { // the whole card, its serial with it
      now = g.whole;
      done = mine.size();
    } else {
      if (!now) now = card::Card::blank(128, region == 2);
      for (const card::Save* s : mine) {
        card::Card tried = *now;
        const int had = tried.find(*s);
        if (had >= 0 && !replace) { out.kept.push_back(*s); continue; }
        if (had >= 0) tried.erase(had);
        if (tried.add(*s) == card::Card::Done) now = std::move(tried), ++done;
        else ++out.full;
      }
    }
    if (!done) continue;
    if (card::write_file(path, now->image(), true)) out.done += done, out.region = out.region < 0 ? region : out.region;
    else out.failed += done;
  }
  return out;
}

struct CardsPage {
  static constexpr int kColumns = 6, kLines = 4, kCells = kColumns * kLines;
  struct Item {
    int slot;
    card::Save save;
    SDL_Texture* banner = nullptr;
    std::vector<SDL_Texture*> icons;
  };
  struct Slot {
    std::optional<card::Card> card;
    bool there = false; // a file, readable or not
    std::vector<Item> items;
    int first = 0; // the first line shown
  };
  struct Ask {
    std::wstring title;
    std::vector<std::pair<std::wstring, std::function<void()>>> choices;
    int at = 0;
  };
  Slot slots[2];
  int region = 0, side = 0, at = 0;
  std::optional<Ask> ask;
  std::wstring message;
  bool good = true; // the message's colour
  HWND owner = nullptr;
  bool leave = false;

  void say(const std::wstring& s, bool ok = true) { message = s, good = ok; }
  static SDL_Texture* texture(const card::Save::Picture& p, int w, int h) {
    if (p.empty()) return nullptr;
    SDL_Texture* t = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
    SDL_UpdateTexture(t, nullptr, p.data(), w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
  }
  void clear() {
    for (Slot& s : slots) {
      for (Item& i : s.items) {
        SDL_DestroyTexture(i.banner);
        for (SDL_Texture* t : i.icons) SDL_DestroyTexture(t);
      }
      s = Slot{};
    }
  }
  void read() { // both cards again, from the files
    const int lines[2] = {slots[0].first, slots[1].first};
    clear();
    for (int i = 0; i < 2; ++i) {
      std::error_code e;
      Slot& s = slots[i];
      s.there = fs::exists(card_path(region, i), e);
      s.card = card::Card::load(card_path(region, i));
      s.first = lines[i];
      if (!s.card) continue;
      for (auto& [slot, save] : s.card->saves()) {
        Item item{slot, save, nullptr, {}};
        const auto [banner, icons] = save.pictures();
        item.banner = texture(banner, 96, 32);
        for (const auto& p : icons)
          if (SDL_Texture* t = texture(p, 32, 32)) item.icons.push_back(t);
        s.items.push_back(std::move(item));
      }
    }
    settle();
  }
  void settle() { // the cursor within the card, its line within the panel
    Slot& s = slots[side];
    at = std::clamp(at, 0, std::max(kCells, (int(s.items.size()) + kColumns) / kColumns * kColumns) - 1);
    s.first = std::clamp(s.first, std::max(0, at / kColumns - kLines + 1), at / kColumns);
  }
  std::wstring owner_game; // whose cards: empty for those the games share
  void open(int first_region) {
    region = first_region, side = at = 0, ask.reset(), message.clear(), leave = false;
    slots[0].first = slots[1].first = 0;
    read();
  }
  Item* chosen() {
    Slot& s = slots[side];
    return at < int(s.items.size()) ? &s.items[size_t(at)] : nullptr;
  }

  // a change to one card: read again just before, written whole at once
  bool change(int which, const std::function<bool(card::Card&)>& f) {
    auto c = card::Card::load(card_path(region, which));
    if (!c || !f(*c)) return false;
    if (card::write_file(card_path(region, which), c->image(), true)) return true;
    say(T(L"La carte n'a pas pu être écrite : un jeu l'utilise peut-être encore."), false);
    return false;
  }
  void format(int which) {
    const bool ok = card::write_file(card_path(region, which), card::Card::blank(128, region == 2).image(), true);
    ok ? say(T(L"Carte vierge prête dans la fente {0}.", which ? L"B" : L"A"))
       : say(T(L"La carte n'a pas pu être écrite."), false);
    read();
  }
  bool erase(int which, const card::Save& s) {
    return change(which, [&](card::Card& c) {
      const int i = c.find(s);
      if (i >= 0) c.erase(i);
      return i >= 0;
    });
  }
  void copy(card::Save save, bool move, bool replace) {
    const int from = side, to = 1 - side;
    const std::wstring name = to ? L"B" : L"A";
    // as it is now: a game started from another menu may have saved since the page was read
    const auto source = card::Card::load(card_path(region, from));
    const int slot = source ? source->find(save) : -1;
    if (slot < 0) return say(T(L"La sauvegarde n'a pas pu être copiée."), false), read();
    for (auto& [i, s] : source->saves())
      if (i == slot) save = s;
    if (!slots[to].there) {
      confirm(T(L"Il n'y a pas de carte dans la fente {0}. En mettre une vierge\u00A0?", name), [=, this] { format(to), copy(save, move, replace); });
      return;
    }
    if (!slots[to].card) return say(T(L"La carte de la fente {0} est illisible.", name), false);
    if (!replace && slots[to].card->find(save) >= 0) {
      confirm(T(L"La carte {0} contient déjà cette sauvegarde. La remplacer\u00A0?", name), [=, this] { copy(save, move, true); });
      return;
    }
    card::Card::Result r = card::Card::Damaged;
    const bool ok = change(to, [&](card::Card& c) {
      if (const int i = c.find(save); i >= 0) c.erase(i);
      return (r = c.add(save)) == card::Card::Done;
    });
    if (!ok) {
      if (r == card::Card::Full) say(T(L"Pas assez de blocs libres sur la carte {0}.", name), false);
      else if (r == card::Card::TooMany) say(T(L"La carte {0} contient déjà 127 sauvegardes.", name), false);
      else if (r == card::Card::Damaged) say(T(L"La sauvegarde n'a pas pu être copiée."), false);
    } else if (move && !erase(from, save)) { // the copy is safe: said as it is
      say(T(L"Copiée sur la carte {0}, mais pas effacée de l'autre.", name), false);
    } else {
      say(T(move ? L"{0}\u00A0: déplacée sur la carte {1}." : L"{0}\u00A0: copiée sur la carte {1}.", save_title(save), name));
    }
    read();
  }
  void bring_in(const Gathered& g, bool replace) {
    if (g.saves.empty()) {
      return say(g.files ? count(g.files, L"Aucune sauvegarde GameCube dans {0} fichier lu.", L"Aucune sauvegarde GameCube dans {0} fichiers lus.") : T(L"Aucun fichier de sauvegarde trouvé."), false);
    }
    const Brought b = bring(g, side, replace);
    if (b.region >= 0) region = b.region;
    std::wstring s = T(L"{0} dans la fente {1}", count(b.done, L"{0} sauvegarde importée", L"{0} sauvegardes importées"), side ? L"B" : L"A");
    if (b.full) s += L", " + T(L"{0} sans place", b.full);
    if (b.failed) s += L", " + T(L"{0} non écrites (carte illisible ou utilisée)", b.failed);
    if (g.unread) s += L", " + count(g.unread, L"{0} fichier illisible", L"{0} fichiers illisibles");
    if (!g.whole && std::any_of(g.saves.begin(), g.saves.end(), tied_to_card))
      s += L". " + T(L"F-Zero GX et Phantasy Star Online peuvent refuser une sauvegarde venue d'une autre carte");
    say(s + L".", !b.full && !b.failed);
    read();
    if (!b.kept.empty()) {
      Gathered again;
      again.saves = b.kept, again.files = g.files;
      confirm(count(b.kept.size(), L"{0} sauvegarde existe déjà sur la carte. La remplacer\u00A0?", L"{0} sauvegardes existent déjà sur la carte. Les remplacer\u00A0?"),
              [=, this] { bring_in(again, true); });
    }
  }
  void confirm(const std::wstring& question, std::function<void()> yes) { // on "no" first, as the console asks
    ask = Ask{question, {{T(L"Non"), [] {}}, {T(L"Oui"), std::move(yes)}}};
  }

  std::vector<fs::path> pick_files() {
    std::vector<fs::path> out;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return out;
    const std::wstring saves = T(L"Sauvegardes GameCube"), all = T(L"Tous les fichiers");
    const COMDLG_FILTERSPEC filters[] = {{saves.c_str(), L"*.gci;*.gcs;*.sav;*.raw;*.gcp"}, {all.c_str(), L"*.*"}};
    dialog->SetFileTypes(2, filters);
    dialog->SetTitle(T(L"Choisissez les sauvegardes à importer").c_str());
    dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST);
    IShellItemArray* items = nullptr;
    DWORD n = 0;
    if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResults(&items))) {
      items->GetCount(&n);
      for (DWORD i = 0; i < n; ++i) {
        IShellItem* item = nullptr;
        wchar_t* path = nullptr;
        if (FAILED(items->GetItemAt(i, &item))) continue;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) out.push_back(path), CoTaskMemFree(path);
        item->Release();
      }
      items->Release();
    }
    dialog->Release();
    return out;
  }
  void export_to_folder(const std::vector<card::Save>& saves) {
    const std::wstring folder = pick(true, owner, T(L"Choisissez où enregistrer les sauvegardes"));
    if (folder.empty()) return;
    size_t done = 0, there = 0;
    for (const card::Save& s : saves) {
      const fs::path file = fs::path(folder) / card::gci_name(s);
      std::error_code e;
      if (fs::exists(file, e)) ++there; // never over a file already there
      else done += card::export_gci(s, file);
    }
    say(T(L"{0} dans {1}", count(done, L"{0} sauvegarde enregistrée", L"{0} sauvegardes enregistrées"), folder) +
            (there ? L" ; " + count(there, L"{0} existait déjà, laissée telle quelle", L"{0} existaient déjà, laissées telles quelles") : L"") + L".",
        done + there == saves.size());
  }

  void menu_of_save(const card::Save& s) {
    const wchar_t* to = side ? L"A" : L"B";
    const uint8_t rights = s.entry[0x34]; // 0x08: the game forbids copies, 0x10: moves
    const auto allowed = [=, this](bool forbidden, bool move) {
      if (!forbidden) return copy(s, move, false);
      confirm(T(move ? L"Sur GameCube, ce jeu interdit de déplacer sa sauvegarde. Continuer quand même\u00A0?"
                     : L"Sur GameCube, ce jeu interdit de copier sa sauvegarde. Continuer quand même\u00A0?"),
              [=, this] { copy(s, move, false); });
    };
    ask = Ask{save_title(s), {
      {T(L"Copier vers la fente {0}", to), [=] { allowed(rights & 0x08, false); }},
      {T(L"Déplacer vers la fente {0}", to), [=] { allowed(rights & 0x10, true); }},
      {T(L"Effacer"), [=, this] {
        confirm(T(L"Effacer «\u00A0{0}\u00A0»\u00A0?", save_title(s)), [=, this] {
          if (erase(side, s)) say(T(L"{0}\u00A0: effacée.", save_title(s)));
          read();
        });
      }},
      {T(L"Exporter en fichier .gci"), [=, this] { export_to_folder({s}); }},
      {T(L"Annuler"), [] {}}}};
  }
  void menu_of_card() {
    const int which = side;
    const std::wstring name = side ? L"B" : L"A";
    Ask a{T(L"Carte de la fente {0}", name), {}};
    a.choices.push_back({T(L"Importer des fichiers…"), [this] {
      const auto files = pick_files();
      if (!files.empty()) bring_in(gather(files), false);
    }});
    a.choices.push_back({T(L"Importer les sauvegardes de Dolphin"), [this] {
      const auto folders = dolphin_folders();
      folders.empty() ? say(T(L"Aucun dossier de sauvegardes de Dolphin sur ce PC."), false) : bring_in(gather(folders), false);
    }});
    if (slots[side].card && !slots[side].items.empty())
      a.choices.push_back({T(L"Tout exporter en fichiers .gci"), [=, this] {
        std::vector<card::Save> all;
        for (const Item& i : slots[which].items) all.push_back(i.save);
        export_to_folder(all);
      }});
    if (!slots[side].there) a.choices.push_back({T(L"Insérer une carte vierge"), [=, this] { format(which); }});
    else a.choices.push_back({T(L"Formater la carte"), [=, this] {
      confirm(T(L"Formater la carte {0}\u00A0? Toutes ses sauvegardes seront effacées.", name), [=, this] { format(which); });
    }});
    a.choices.push_back({T(L"Annuler"), [] {}});
    ask = std::move(a);
  }

  void act(Action a) {
    if (ask) {
      const int n = int(ask->choices.size());
      if (a == UP || a == LEFT_) ask->at = (ask->at + n - 1) % n;
      if (a == DOWN || a == RIGHT_) ask->at = (ask->at + 1) % n;
      if (a == B || a == QUIT) ask.reset();
      if (a == A) {
        const auto chosen_action = ask->choices[size_t(ask->at)].second;
        ask.reset(); // before: it may ask something else
        chosen_action();
      }
      return;
    }
    if (a == B || a == QUIT) return clear(), void(leave = true);
    if (a != NONE) message.clear();
    if (a == UP) at -= at >= kColumns ? kColumns : 0;
    if (a == DOWN) at += kColumns;
    if (a == LEFT_) {
      if (at % kColumns) --at;
      else if (side) cross(at + kColumns - 1);
    }
    if (a == RIGHT_) {
      if (at % kColumns < kColumns - 1) ++at;
      else if (!side) cross(at - kColumns + 1);
    }
    settle();
    if (a == A) {
      if (const Item* i = chosen()) menu_of_save(card::Save(i->save));
      else menu_of_card();
    }
    if (a == Y) menu_of_card();
    if (a == X) region = (region + 1) % 3, at = 0, slots[0].first = slots[1].first = 0, read();
  }
  void cross(int cell) { // to the other slot, on the same line of the screen
    const int line = cell / kColumns - slots[side].first;
    side = 1 - side;
    at = (slots[side].first + line) * kColumns + cell % kColumns;
  }
  static float left(int i) { return i ? 490.f : 20.f; }
  void click(float x, float y, bool twice) {
    if (ask) {
      for (size_t i = 0; i < ask->choices.size(); ++i)
        if (inside(x, y, 280, choice_y(i), 400, 30)) return ask->at = int(i), act(A);
      return;
    }
    for (int s = 0; s < 2; ++s)
      for (int c = 0; c < kCells; ++c)
        if (inside(x, y, left(s) + 9 + c % kColumns * 72.f, 100 + c / kColumns * 66.f, 70, 64)) {
          const int cell = slots[s].first * kColumns + c;
          const bool again = side == s && at == cell;
          side = s, at = cell, message.clear(), settle();
          if (again && twice) act(A);
          return;
        }
  }
  float choice_y(size_t i) const { return 270 - 17.f * float(ask->choices.size()) + 34 + float(i) * 34; }

  // the frame shown now: each lasts 4, 8 or 12 sixtieths, forwards or there and back
  static SDL_Texture* icon(const Item& i) {
    if (i.icons.empty()) return nullptr;
    const int n = int(i.icons.size()), cycle = i.save.entry[7] & 4 && n > 2 ? 2 * n - 2 : n;
    const uint16_t speeds = card::get16(&i.save.entry[0x32]);
    const auto frame = [&](int k) { return k < n ? k : 2 * n - 2 - k; };
    int all = 0;
    for (int k = 0; k < cycle; ++k) all += std::max(1, speeds >> 2 * frame(k) & 3) * 4;
    int t = int(SDL_GetTicks() * 60 / 1000 % uint64_t(all));
    for (int k = 0; k < cycle; ++k)
      if ((t -= std::max(1, speeds >> 2 * frame(k) & 3) * 4) < 0) return i.icons[size_t(frame(k))];
    return i.icons[0];
  }
  static std::wstring two(int n) { return (n < 10 ? L"0" : L"") + std::to_wstring(n); }
  void draw() {
    top_bar(TAB_CARDS, T(kRegions[region].second) + (owner_game.empty() ? L"" : L" · " + owner_game));
    for (int s = 0; s < 2; ++s) {
      const Slot& slot = slots[s];
      const float x = left(s);
      panel(x, 60, 450, 310, kPanel, 220);
      text(x + 14, 72, T(L"Fente {0}", s ? L"B" : L"A"), {16, 0xFFFFFF, true});
      const std::wstring room = slot.card ? T(L"{0} sur {1}", count(slot.card->free_blocks(), L"{0} bloc libre", L"{0} blocs libres"), slot.card->total())
                                : T(slot.there ? L"Carte illisible" : L"Aucune carte");
      text(x + 436, 75, room, {13, slot.there && !slot.card ? kError : kMuted, false, false, false, RIGHT});
      for (int c = 0; c < kCells; ++c) {
        const int cell = slot.first * kColumns + c;
        const float cx = x + 9 + c % kColumns * 72.f, cy = 100 + c / kColumns * 66.f;
        const bool on = s == side && cell == at;
        panel(cx + 1, cy + 1, 68, 62, on ? kSilver : kSunk, on ? 255 : 200, 6);
        if (cell >= int(slot.items.size())) continue;
        const Item& i = slot.items[size_t(cell)];
        const SDL_FRect r = px(cx + 11, cy + 8, 48, 48);
        if (SDL_Texture* t = icon(i)) SDL_RenderTexture(g_renderer, t, nullptr, &r);
        else text(cx + 35, cy + 24, widen(i.save.game(), 1252), {13, on ? kDark : kSoft, true, false, false, CENTER});
      }
      const int lines = (int(slot.items.size()) + kColumns - 1) / kColumns;
      scrollbar(x + 444, 100, 262, float(slot.first), float(kLines), float(lines));
    }
    panel(20, 380, kW - 40, 116, kPanel, 220);
    if (const Item* i = chosen()) {
      if (i->banner) {
        const SDL_FRect r = px(36, 396, 240, 80);
        SDL_RenderTexture(g_renderer, i->banner, nullptr, &r);
      } else {
        panel(36, 396, 240, 80, 0x353A5E, 255, 4);
      }
      text(296, 392, save_title(i->save), {18, 0xFFFFFF, true}, 620);
      text(296, 418, comment(i->save, 1), {14, kSoft}, 620);
      std::wstring when;
      const time_t t = i->save.time();
      tm d{};
      if (!gmtime_s(&d, &t)) when = L" · " + T(L"{0}/{1}/{2}", two(d.tm_mday), two(d.tm_mon + 1), d.tm_year + 1900) + L" " + two(d.tm_hour) + L":" + two(d.tm_min);
      text(296, 442, count(i->save.blocks(), L"{0} bloc", L"{0} blocs") + when + L" · " + widen(i->save.game() + i->save.maker(), 1252), {13, kMuted}, 620);
    } else {
      text(36, 398, T(slots[side].card ? L"Emplacement libre" : slots[side].there ? L"Cette carte est illisible" : L"Aucune carte dans cette fente"), {18, 0xFFFFFF, true}, 880);
      text(36, 424, T(L"Entrée : importer des sauvegardes (.gci, .gcs, .sav, .raw ou celles de Dolphin). Vous pouvez aussi déposer des fichiers "
                      L"ou un dossier sur cette fenêtre."), {14, kMuted, false, false, true}, 880);
    }
    if (!message.empty()) text(chosen() ? 296.f : 36.f, 462, message, {13, good ? kReady : kError, false, false, true}, chosen() ? 628.f : 880.f);
    bottom_bar({{A, T(L"Actions")}, {Y, T(L"Carte et importation")}, {X, T(L"Autre région")}, {B, T(L"Retour")}});
    if (!ask) return;
    SDL_FRect all = across(0, kH + 2 * g_oy / g_k);
    all.y = 0;
    color(kInk, 190);
    SDL_RenderFillRect(g_renderer, &all);
    const float top = choice_y(0) - 62, height = 62 + 34.f * float(ask->choices.size()) + 12;
    panel(262, top, 436, height, 0x262B47, 255, 12);
    text(480, top + 12, ask->title, {15, 0xFFFFFF, true, false, true, CENTER}, 410);
    for (size_t i = 0; i < ask->choices.size(); ++i) {
      const bool on = int(i) == ask->at;
      panel(280, choice_y(i), 400, 30, on ? kSilver : 0x343A5C, 255, 6);
      text(480, choice_y(i) + 6, ask->choices[i].first, {14, on ? kDark : kText, on, false, false, CENTER}, 380);
    }
  }
};
