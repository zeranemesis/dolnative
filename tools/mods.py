"""Mods of a game, from GameBanana or from an archive on this PC.

  python mods.py list <disc> [page]                 the mods installed, then a page of GameBanana's
  python mods.py install <disc> <GameBanana id | archive>
  python mods.py enable | disable | remove <disc> <id>

A mod is kept as its archive gives it in %LOCALAPPDATA%/dolnative/mods/<disc ID>/<mod id>/files, next to its
mod.json. Nothing in it is ever run. What the game is given (prepare(), called before it starts):
- a file with the name (and folders) of a file of the disc replaces it;
- a file in a folder named after an archive of the disc (MRAM.arc/driver/...) replaces that member of it;
- tex1_*.png and .dds, the texture packs' names, replace textures (Aurora does it).
Code (.dol, .rel) and whole-disc patches (.xdelta) are refused: the game's code is translated beforehand.

`list` and `install` write one line per result, tab-separated, for the menu.
"""
import collections
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.parse
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import disc  # noqa: E402
import rarc  # noqa: E402

API = "https://gamebanana.com/apiv11/"
GAMES = {"GAL": 5706, "GM4": 6555, "GMS": 5798, "GZ2": 6167, "GZL": 6173, "GMP": 7096, "GP5": 7095, "GP6": 6291, "GP7": 6084}
PER_PAGE = 20
TEXTURE = re.compile(r"tex1_.*\.(png|dds)$", re.I)
# MKDD's race HUD: race2d.arc on the American disc (or called after the folder in it), one per language in Europe
ALIASES = {"race2d.arc": "mramloc.arc", "mram_race2d.arc": "mramloc.arc"}
ARCHIVES = (".zip", ".7z", ".rar")
CODE = (".dol", ".rel", ".xdelta", ".xdelta3", ".ips", ".bps", ".ppf")
NEVER = CODE + (".exe", ".bat", ".cmd", ".sh", ".ps1", ".txt", ".md", ".url", ".gci", ".gcs")


def cache_dir():
    return os.path.join(os.environ["LOCALAPPDATA"], "dolnative")


def mods_dir(game_id):
    return os.path.join(cache_dir(), "mods", game_id)


# ---- which file of the disc a mod's file replaces ----
class Disc:
    def __init__(self, paths):
        """paths: of the disc's files, "files/..." first."""
        self.by_name = collections.defaultdict(list)
        for p in paths:
            p = p[len("files/"):]
            self.by_name[p.rsplit("/", 1)[-1].lower()].append(p)

    def find(self, parts):
        """The disc files that parts (a path, split) can be: those sharing the most folders with it."""
        low = [p.lower() for p in parts]
        found = []
        for path in self.by_name.get(low[-1], []):
            mine = path.lower().split("/")
            n = 0
            while n < min(len(mine), len(low)) and mine[-1 - n] == low[-1 - n]:
                n += 1
            found.append((n, path))
        best = max((n for n, _ in found), default=0)
        return [p for n, p in found if n == best], best

    def target(self, path):
        """("texture",), ("file", [disc paths]), ("member", [disc archives], path in them), ("code",) or None."""
        parts = path.replace("\\", "/").split("/")
        name = parts[-1].lower()
        if any(p.lower().endswith(ARCHIVES) for p in parts[:-1]):
            return None  # inside an archive of the archive
        if TEXTURE.match(name):
            return ("texture",)
        if name.endswith(NEVER):
            return ("code",) if name.endswith(CODE) else None
        for i in range(len(parts) - 2, -1, -1):
            folder = parts[i].lower()
            if folder.endswith((".arc", ".szs", ".rarc")):
                arcs, _ = self.find(parts[:i + 1])
                if not arcs:  # the archive's name on another release of the game
                    arcs, _ = self.find([ALIASES.get(folder, folder)])
                return ("member", arcs, "/".join(parts[i + 1:])) if arcs else None
        found, shared = self.find(parts)
        for i in range(len(parts) - 2, -1, -1) if not found else ():  # an archive's content, in a folder called like it
            arcs, _ = self.find([parts[i] + ".arc"])
            if arcs:
                return ("member", arcs, "/".join(parts[i + 1:]))
        if not found or len(found) > 1 and shared < 2:  # none, or several of that name and nothing to choose by
            return None
        return ("file", found)


def summary(paths, where):
    """(files, textures, code files) of a mod from its paths."""
    count = collections.Counter(t[0] for t in map(where.target, paths) if t)
    return count["file"] + count["member"], count["texture"], count["code"]


def describe(files, textures, code):
    parts = [f"{n} {what}{'s' if n > 1 else ''}" for n, what in ((files, "fichier"), (textures, "texture")) if n]
    if not parts:
        return ("modifie le code du jeu (patch xdelta, .dol ou .rel) : pas encore possible" if code
                else "rien pour cette version du jeu")
    return ", ".join(parts) + (" (son code modifié n'est pas repris)" if code else "")


# ---- what is installed ----
def mod_files(folder):
    """Paths in the mod's folder, relative to it."""
    for base, _, names in os.walk(folder):
        for n in sorted(names):
            p = os.path.join(base, n)
            if not os.path.islink(p):
                yield os.path.relpath(p, folder)


def installed(game_id):
    """{id: mod.json} in the order of installation."""
    out, root = [], mods_dir(game_id)
    for d in os.listdir(root) if os.path.isdir(root) else []:
        try:
            with open(os.path.join(root, d, "mod.json"), encoding="utf-8") as f:
                out.append((d, json.load(f)))
        except (OSError, ValueError):
            pass  # a download cut short
    return dict(sorted(out, key=lambda m: m[1].get("installed", 0)))


def save(game_id, mod_id, info):
    path = os.path.join(mods_dir(game_id), mod_id, "mod.json")
    with open(path + ".part", "w", encoding="utf-8") as f:
        json.dump(info, f, ensure_ascii=False, indent=1)
    os.replace(path + ".part", path)


# ---- GameBanana ----
def ask(path):
    with urllib.request.urlopen(urllib.request.Request(API + path, headers={"User-Agent": "dolnative"}), timeout=30) as r:
        return json.load(r)


def game_number(game_id, title):
    """GameBanana's number for this game: a known one, else the game of exactly this title."""
    if game_id[:3] in GAMES:
        return GAMES[game_id[:3]]
    plain = lambda s: re.sub(r"[^a-z0-9]", "", s.lower())  # noqa: E731
    found = ask("Util/Game/NameMatch?" + urllib.parse.urlencode({"_sName": title})).get("_aRecords", [])
    return next((g["_idRow"] for g in found if plain(g["_sName"]) == plain(title)), None)


def download(url, dest, size, md5):
    if not url.startswith("https://gamebanana.com/dl/"):
        raise ValueError(f"adresse inattendue : {url}")
    digest, done, shown = hashlib.md5(), 0, -1
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "dolnative"}), timeout=60) as r, \
            open(dest, "wb") as f:
        while block := r.read(1 << 18):
            f.write(block)
            digest.update(block)
            done += len(block)
            if size and done * 20 // size > shown:
                shown = done * 20 // size
                print(f"téléchargement {min(100, shown * 5)} %", flush=True)
    if md5 and digest.hexdigest() != md5:
        raise ValueError("le fichier téléchargé est abîmé")


def extract(archive, dest):
    """Only plain files, and only under dest."""
    if zipfile.is_zipfile(archive):
        with zipfile.ZipFile(archive) as z:
            z.extractall(dest)  # drops drives, "..", and links
        return
    seven = shutil.which("7z") or os.path.join(os.environ.get("ProgramFiles", ""), "7-Zip", "7z.exe")
    if not os.path.exists(seven):
        raise ValueError("il faut 7-Zip pour ouvrir ce mod")
    if subprocess.run([seven, "x", "-y", f"-o{dest}", archive], capture_output=True).returncode:
        raise ValueError("archive illisible")


def install(game_id, iso, what):
    where, info = Disc(disc.list_files(iso)), {"enabled": True, "installed": time.time()}
    temp = os.path.join(mods_dir(game_id), ".download")
    shutil.rmtree(temp, ignore_errors=True)  # of an installation cut short
    os.makedirs(temp)
    try:
        if os.path.isfile(what):
            archive = what
            mod_id = "local-" + re.sub(r"[^a-z0-9]+", "-", os.path.splitext(os.path.basename(what))[0].lower()).strip("-")
            info["name"], info["author"] = os.path.splitext(os.path.basename(what))[0], "sur ce PC"
        elif what.isdigit():
            mod_id, page = what, ask(f"Mod/{what}/ProfilePage")
            info["name"], info["author"] = page["_sName"], page["_aSubmitter"]["_sName"]
            best, notes = None, []
            for f in page.get("_aFiles") or []:  # the file that has the most for this disc
                if f.get("_sAvResult") not in (None, "clean") or f.get("_bIsArchived"):
                    continue
                with urllib.request.urlopen(urllib.request.Request(
                        f"{API}File/{f['_idRow']}/RawFileList", headers={"User-Agent": "dolnative"}), timeout=60) as r:
                    paths = r.read().decode("utf-8", "replace").splitlines()
                n = summary(paths, where)
                notes.append(n)
                if n[0] + n[1] and (best is None or n[0] + n[1] > best[0]):
                    best = (n[0] + n[1], f)
            if not best:
                raise ValueError(describe(0, 0, sum(n[2] for n in notes)))
            f = best[1]
            archive = os.path.join(temp, "archive")
            print(f"téléchargement de {f['_sFile']} ({f['_nFilesize'] / 1e6:.1f} Mo)", flush=True)
            download(f["_sDownloadUrl"], archive, f["_nFilesize"], f.get("_sMd5Checksum"))
            info["file"] = f["_sFile"]
        else:
            raise ValueError(f"{what} : ni un fichier, ni un numéro de mod")
        print("extraction", flush=True)
        extract(archive, os.path.join(temp, "files"))
        n = summary(mod_files(os.path.join(temp, "files")), where)
        if not n[0] + n[1]:
            raise ValueError(describe(*n))
        info["note"] = describe(*n)
        dest = os.path.join(mods_dir(game_id), mod_id)
        shutil.rmtree(dest, ignore_errors=True)
        os.makedirs(dest)
        shutil.move(os.path.join(temp, "files"), dest)
    finally:
        shutil.rmtree(temp, ignore_errors=True)
    save(game_id, mod_id, info)
    print(f"installé\t{info['name']}\t{info['note']}", flush=True)


def listing(game_id, title, page):
    line = lambda *fields: print("\t".join(re.sub(r"\s+", " ", str(f)) for f in fields), flush=True)  # noqa: E731
    mine = installed(game_id)
    for mod_id, m in mine.items():
        line("mod", mod_id, "on" if m["enabled"] else "off", m["name"], m["author"], "", m.get("note", ""))
    number = game_number(game_id, title)
    if not number:
        return line("pages", 1, 0)
    r = ask(f"Mod/Index?_nPerpage={PER_PAGE}&_nPage={page}&_sSort=Generic_MostDownloaded&_aFilters%5BGeneric_Game%5D={number}")
    for m in r["_aRecords"]:
        if str(m["_idRow"]) in mine or m.get("_sInitialVisibility") != "show" or not m.get("_bHasFiles"):
            continue
        date = time.strftime("%d/%m/%Y", time.localtime(m.get("_tsDateModified") or m["_tsDateAdded"]))
        line("mod", m["_idRow"], "-", m["_sName"], m["_aSubmitter"]["_sName"], (m.get("_aRootCategory") or {}).get("_sName", ""),
             f"{m.get('_nLikeCount') or 0} j'aime · {date}")
    line("pages", page, -(-r["_aMetadata"]["_nRecordCount"] // PER_PAGE))


# ---- what the game is given ----
HUDSON = re.compile("GMP|GP[567]")  # Mario Party: the data archives start with their number of entries


def entries(data):
    return int.from_bytes(data[:4], "big")


def lightest_first(folder):
    """mod_files(), the folder with the least in it first: a heavier version may not fit the console's memory."""
    rels, size = list(mod_files(folder)), collections.Counter()
    for r in rels:
        size[os.path.dirname(r)] += os.path.getsize(os.path.join(folder, r))
    return sorted(rels, key=lambda r: size[os.path.dirname(r)])


def prepare(game_id, iso, game):
    """The variables that give the enabled mods to the game. Everything made for it goes to <game>/mods, made again
    only when the mods change."""
    root, mods = mods_dir(game_id), [m for m, i in installed(game_id).items() if i["enabled"]]
    if not mods:
        return {}
    out = os.path.join(game, "mods")
    key = json.dumps([os.path.getmtime(__file__), iso, [(m, os.path.getmtime(os.path.join(root, m, "files"))) for m in mods]])
    state = os.path.join(out, "state.json")
    try:
        with open(state, encoding="utf-8") as f:
            saved = json.load(f)
        if saved["key"] == key:
            return saved["env"]
    except (OSError, ValueError, KeyError):
        pass
    print("mods...", flush=True)
    start = time.time()
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    files = disc.list_files(iso)
    where = Disc(files)
    replaced, members, textures = {}, collections.defaultdict(dict), []
    for m in mods:  # a later mod wins; in one mod that has several versions of a file, the lightest folder's
        folder, seen = os.path.join(root, m, "files"), set()
        for rel in lightest_first(folder):
            target, path = where.target(rel), os.path.join(folder, rel)
            if not target:
                continue
            if target[0] == "file":
                for t in target[1]:
                    if HUDSON.match(game_id) and t.lower().startswith("data/") and t.lower().endswith(".bin") \
                            and entries(open(path, "rb").read(4)) < entries(disc.read_file(iso, "files/" + t, files)):
                        print(f"{rel} laissé : fait pour une autre version du jeu", flush=True)
                        continue
                    if t not in seen:
                        seen.add(t)
                        replaced[t] = path
                        members.pop(t, None)  # a whole archive replaces what earlier mods changed in it
            elif target[0] == "member":
                for t in target[1]:
                    if (t, target[2]) not in seen:
                        seen.add((t, target[2]))
                        members[t][target[2]] = path
            elif target[0] == "texture" and folder not in textures:
                textures.append(folder)
    for i, (arc, changed) in enumerate(members.items()):
        if arc in replaced:
            with open(replaced[arc], "rb") as f:
                data = f.read()
        else:
            data = disc.read_file(iso, "files/" + arc, files)
        contents = {}
        for name, path in changed.items():
            with open(path, "rb") as f:
                contents[name] = f.read()
        made, unknown = rarc.replace(data, contents)
        for name in unknown:
            print(f"{arc} n'a pas de {name}", flush=True)
        if len(unknown) < len(contents):
            replaced[arc] = os.path.join(out, f"{i}.arc")
            with open(replaced[arc], "wb") as f:
                f.write(made)
    env = {}
    if replaced:
        env["DOLN_MODS"] = os.path.join(out, "files.txt")
        with open(env["DOLN_MODS"], "w", encoding="utf-8", newline="\n") as f:
            f.writelines(f"{t}\t{p}\n" for t, p in replaced.items())
        env["DOLN_RA_HARDCORE"] = "0"  # not the game RetroAchievements knows
        meshes(replaced, os.path.join(game, "meshes.bin"), os.path.join(out, "meshes.bin"), env)
    if textures:
        env["DOLN_TEXTURES"] = ";".join(textures)  # the last one registered wins
    with open(state, "w", encoding="utf-8") as f:
        json.dump({"key": key, "env": env}, f)
    print(f"mods: {time.time() - start:.0f} s", flush=True)
    return env


def meshes(replaced, original, out, env):
    """The mods' models, converted like the disc's (j3d_meshes.py), after them."""
    import j3d_meshes
    found, stats = {}, {"models": 0, "unconverted": 0}
    for target, path in replaced.items():
        with open(path, "rb") as f:
            data = f.read()
        try:
            j3d_meshes.walk(target.lower(), data, found, stats)
        except Exception:  # a file made by other tools, not read as expected: drawn as it is
            pass
    if not found or not os.path.exists(original):
        return
    j3d_meshes.write(found, out)
    with open(original, "rb") as f:
        head, rest = f.read(8), f.read()
    with open(out, "r+b") as f:
        f.seek(4)
        f.write((len(found) + int.from_bytes(head[4:], "little")).to_bytes(4, "little"))
        f.seek(0, 2)
        f.write(rest)
    env["DOLN_MESHES"] = out


def _selftest():
    d = Disc(["files/MRAM.arc", "files/SceneData/English/menu.arc", "files/SceneData/French/menu.arc", "files/a/x.bin",
              "files/b/x.bin", "files/PlMrBu.dat", "files/dll/m.rel"])
    assert d.target("SMG4/PlMrBu.dat") == ("file", ["PlMrBu.dat"])
    assert d.target("mod\\files\\MRAM.arc\\mram\\driver.bmd") == ("member", ["MRAM.arc"], "mram/driver.bmd")
    assert d.target("menu.arc/timg/a.bti")[1] == ["SceneData/English/menu.arc", "SceneData/French/menu.arc"]
    assert d.target("French/menu.arc") == ("file", ["SceneData/French/menu.arc"])
    assert d.target("b/x.bin") == ("file", ["b/x.bin"]) and d.target("x.bin") is None and d.target("c/x.bin") is None
    assert d.target("mod/MRAM/driver/a.bmd") == ("member", ["MRAM.arc"], "driver/a.bmd")
    assert d.target("G/tex1_8x8_0011223344556677_14.png") == ("texture",)
    assert d.target("dll/m.rel") == ("code",) and d.target("in.zip/PlMrBu.dat") is None and d.target("README.txt") is None


_selftest()


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    import dolnative
    command, args = sys.argv[1], sys.argv[3:]
    os.makedirs(cache_dir(), exist_ok=True)
    iso = dolnative.plain_iso(os.path.abspath(sys.argv[2]), cache_dir())
    with open(iso, "rb") as f:
        header = f.read(0x60)
    game_id, title = header[:6].decode("ascii", "replace"), header[0x20:].split(b"\0")[0].decode("latin-1")
    try:
        if command == "list":
            listing(game_id, title, int(args[0]) if args else 1)
        elif command == "install":
            install(game_id, iso, args[0])
        elif command in ("enable", "disable", "remove"):
            mod = installed(game_id).get(args[0])  # only an id that is there: never a path
            if not mod:
                raise ValueError("ce mod n'est pas installé")
            if command == "remove":
                shutil.rmtree(os.path.join(mods_dir(game_id), args[0]))
            else:
                mod["enabled"] = command == "enable"
                save(game_id, args[0], mod)
        else:
            sys.exit(__doc__)
    except (ValueError, OSError, KeyError) as e:  # the network (OSError), an answer of GameBanana without what is expected
        print(f"erreur\t{e}", flush=True)
        sys.exit(1)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main()
