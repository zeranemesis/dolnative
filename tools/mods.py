"""Mods of a game, from GameBanana or from an archive on this PC.

  python mods.py list <disc> [page]                 the mods installed, then a page of GameBanana's
  python mods.py install <disc> <GameBanana id | archive | patch.xdelta>
  python mods.py enable | disable | remove <disc> <id>
  python mods.py card <disc> <id>                   what is known of a mod, into cards/<game>/<id>.txt and .img
  python mods.py space                              what takes room on the disk
  python mods.py free <id>                          one of these, that can be made again

A mod is kept as its archive gives it in %LOCALAPPDATA%/dolnative/mods/<disc ID>/<mod id>/files, next to its
mod.json. Nothing in it is ever run. What the game is given (prepare(), called before it starts):
- a file with the name (and folders) of a file of the disc replaces it;
- a file in a folder named after an archive of the disc (MRAM.arc/driver/...) replaces that member of it;
- tex1_*.png and .dds, the texture packs' names, replace textures (Aurora does it).
A later mod wins over an earlier one; enabling a mod again puts it last. Code (.dol, .rel) is refused: the game's code
is translated beforehand.

A whole-disc patch (.xdelta) makes another game: its disc is written to %LOCALAPPDATA%/dolnative/discs/mods/<name>.iso,
from the original one (found by the checksums of the patch, never changed), and is then translated, compiled and played as
any other. What is kept by game ID for the others goes by mod-<name> for it (key()): two games of the same ID never
share their build, their mods or their memory cards.

An installation that is stopped leaves nothing but .part files and .download folders, removed by the next command.
Room on the disk: never listed for removal, the discs of the user and what is under %APPDATA% (saves, memory cards).

`list`, `install` and `space` write one line per result, tab-separated, for the menu.
"""
import collections
import contextlib
import ctypes
import hashlib
import html.parser
import json
import os
import re
import shutil
import subprocess
import sys
import time
import unicodedata
import urllib.parse
import urllib.request
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import disc  # noqa: E402
import nkit  # noqa: E402
import rarc  # noqa: E402
from texts import T, language  # noqa: E402
import xdelta  # noqa: E402

API = "https://gamebanana.com/apiv11/"
GAMES = {"GAL": 5706, "GM4": 6555, "GMS": 5798, "GZ2": 6167, "GZL": 6173, "GMP": 7096, "GP5": 7095, "GP6": 6291, "GP7": 6084}
PER_PAGE = 20
TEXTURE = re.compile(r"tex1_.*\.(png|dds)$", re.I)
# MKDD's race HUD: race2d.arc on the American disc (or called after the folder in it), one per language in Europe
ALIASES = {"race2d.arc": "mramloc.arc", "mram_race2d.arc": "mramloc.arc"}
ARCHIVES = (".zip", ".7z", ".rar")
CODE = (".dol", ".rel", ".ips", ".bps", ".ppf") + xdelta.EXTS
NEVER = CODE + (".exe", ".bat", ".cmd", ".sh", ".ps1", ".txt", ".md", ".url", ".gci", ".gcs")


def cache_dir():
    return os.path.join(os.environ["LOCALAPPDATA"], "dolnative")


def size_text(n):
    for unit, name in ((1e9, "{0} Go"), (1e6, "{0} Mo")):
        if n >= unit * 0.9995:
            number = f"{n / unit:.{1 if n < 100 * unit and unit > 1e6 else 0}f}"
            return T(name, number if language() == "en" else number.replace(".", ","))
    return T("{0} Ko", f"{-(-n // 1000):.0f}")


def many(n, one, several):
    """"{0} fichier" or "{0} fichiers": none is plural too, but in French."""
    return T(several if n > 1 or not n and language() != "fr" else one, n)


def room(n, what="place nécessaire : {0} ({1} libres sur {2})", *values):
    """Says what is about to be written, or refuses it. 256 MB are left to Windows."""
    free = shutil.disk_usage(cache_dir()).free
    drive = os.path.splitdrive(os.path.abspath(cache_dir()))[0]
    if free < n + (1 << 28):
        raise ValueError(T("pas assez de place sur {0} : il faut {1}, il reste {2}. La page Espace disque du menu montre ce qui peut être libéré",
                           drive, size_text(n + (1 << 28)), size_text(free)))
    print(T(what, size_text(n), size_text(free), drive, *values), flush=True)


def on_disk(path):
    """What a file takes: less than its size when it has holes."""
    high = ctypes.c_ulong()
    call = ctypes.windll.kernel32.GetCompressedFileSizeW
    call.restype = ctypes.c_ulong
    low = call(ctypes.c_wchar_p(os.path.abspath(path)), ctypes.byref(high))
    return os.path.getsize(path) if low == 0xFFFFFFFF and not high.value else high.value << 32 | low


def tree(folder):
    """What a folder takes. Links are not followed."""
    n, left = 0, [folder] if os.path.isdir(folder) else []
    while left:
        with os.scandir(left.pop()) as entries:
            for e in entries:
                if e.is_symlink() or e.is_junction():
                    continue
                if e.is_dir():
                    left.append(e.path)
                else:
                    n += e.stat().st_size
    return n


@contextlib.contextmanager
def alone(tries):
    """One command that writes at a time: yields whether it is this one. Ends with the process, even killed."""
    import msvcrt
    os.makedirs(cache_dir(), exist_ok=True)
    with open(os.path.join(cache_dir(), "mods.lock"), "a+b") as f:
        while tries:
            try:
                f.seek(0)
                msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
                break
            except OSError:
                tries -= 1
                time.sleep(0.1)
        else:
            yield False
            return
        try:
            yield True
        finally:
            f.seek(0)
            msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)


def clean():
    """Removes what commands cut short left (alone() held). The bytes given back."""
    left, mods, games = [], os.path.join(cache_dir(), "mods"), os.path.join(cache_dir(), "games")
    names = lambda d: [os.path.join(d, n) for n in os.listdir(d)] if os.path.isdir(d) else []  # noqa: E731
    isos = {p[:-4] for p in names(patched_dir()) if p.endswith(".iso")}
    left += [p for p in names(patched_dir()) if p.endswith(".part") or p.endswith(".json") and p[:-5] not in isos]
    left += [m for g in names(mods) for m in names(g) if os.path.basename(m) == ".download"]
    left += [g for g in names(games) if (m := re.fullmatch(r"mod-(.+)~\w+", os.path.basename(g)))
             and os.path.join(patched_dir(), m[1]) not in isos]
    # not made here (dolnative.py): one being written now is left alone
    left += [p for p in names(os.path.join(cache_dir(), "discs")) if p.endswith(".part") and os.path.getmtime(p) < time.time() - 3600]
    given = 0
    for p in left:
        n = tree(p) if os.path.isdir(p) else on_disk(p)
        try:
            shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
            given += n
        except OSError:
            pass  # in use
    return given


def mods_dir(key):
    return os.path.join(cache_dir(), "mods", key)


# ---- discs made by a patch ----
def patched_dir():
    return os.path.join(cache_dir(), "discs", "mods")


def patched(iso):
    """What is known of a disc made by a patch ("key", "name", "base": the original's ID...); None for any other disc."""
    folder, name = os.path.split(os.path.abspath(iso))
    if os.path.normcase(folder) != os.path.normcase(os.path.abspath(patched_dir())):
        return None
    slug = os.path.splitext(name)[0]
    try:
        with open(os.path.join(folder, slug + ".json"), encoding="utf-8") as f:
            info = json.load(f)
    except (OSError, ValueError):
        info = {}
    return {"name": slug, "base": "", "patch": "", **info, "key": "mod-" + slug, "iso": os.path.join(folder, name)}


def patched_discs():
    names = sorted(os.listdir(patched_dir())) if os.path.isdir(patched_dir()) else []
    return [patched(os.path.join(patched_dir(), n)) for n in names if n.endswith(".iso")]


def key(iso, game_id):
    made = patched(iso)
    return made["key"] if made else game_id


def user_dir(made):
    """The memory cards of a patched game: kept when the game is removed."""
    return os.path.join(os.environ["APPDATA"], "dolnative", "mods", made["key"])


def disc_head(path):
    """The first 0x20 bytes of a GameCube disc image, compressed or not; None for anything else."""
    ext = os.path.splitext(path)[1].lower()
    try:
        with open(path, "rb") as f:
            if ext == ".gcz":
                f.seek(28)
                count = int.from_bytes(f.read(4), "little")
                first, second = int.from_bytes(f.read(8), "little"), int.from_bytes(f.read(8), "little")
                f.seek(32 + 12 * count + (first & (1 << 63) - 1))
                data = f.read(min(1 << 20, (second & (1 << 63) - 1) - (first & (1 << 63) - 1)))
                head = data if first >> 63 else zlib.decompress(data)
            else:
                f.seek(0x58 if ext in (".rvz", ".wia") else 0)
                head = f.read(0x20)
    except (OSError, ValueError, zlib.error):
        return None
    return head[:0x20] if head[0x1C:0x20] == b"\xc2\x33\x9f\x3d" else None


def discs_around(iso, patch):
    """The disc images next to the patch, next to the game chosen, in the menu's folders and in the cache."""
    found = {os.path.normcase(iso): iso}
    for folder in [os.path.dirname(os.path.abspath(patch)), os.path.dirname(iso), *menu_folders(), os.path.join(cache_dir(), "discs")]:
        for base in [folder, *(e.path for e in os.scandir(folder) if e.is_dir())] if os.path.isdir(folder) else ():
            try:
                names = sorted(os.listdir(base))
            except OSError:
                continue
            for n in names:
                p = os.path.abspath(os.path.join(base, n))
                if n.lower().endswith((".iso", ".gcm", ".rvz", ".wia", ".gcz")) and not patched(p):
                    found.setdefault(os.path.normcase(p), p)
    return list(found.values())


def find_original(patch, path, iso, game_id, temp):
    """The disc this patch was made for: (its plain image, the file it comes from). Compressed discs and NKit images are converted (into the cache; to temp) only when
    they are of the game chosen, or of the one the patch names."""
    import dolnative
    _, made, least, _ = patch.summary()
    wanted = {game_id[:3], *(i[:3] for i in re.findall(r"\b[GDP][A-Z0-9]{2}[A-Z][A-Z0-9]{2}\b", patch.header))}
    seen, later, notes = 0, [], []
    heads = [(p, h) for p in discs_around(iso, path) if (h := disc_head(p))]
    for p, head in sorted(heads, key=lambda d: d[1][:3].decode("latin-1") not in wanted):
        seen += 1
        if p.lower().endswith((".rvz", ".wia", ".gcz")) or nkit.is_nkit(p):
            if head[:3].decode("latin-1") in wanted:
                later.append(p)
        elif os.path.getsize(p) >= least:
            fits = xdelta.fits(patch, p)
            if fits or fits is None and p == iso:  # nothing to tell by: the game chosen is taken at its word
                return p, p
    for p in later:
        room(made + 1459978240, "conversion de {3}, place nécessaire : {0} ({1} libres sur {2})", os.path.basename(p))  # a whole disc more, for a while
        try:
            plain = dolnative.plain_iso(p, cache_dir())
            if nkit.is_nkit(plain):
                nkit.restore(plain, temp)
                plain = temp
        except (ValueError, SystemExit) as e:  # a disc that cannot be read back is not this patch's: the others remain
            notes.append(str(e))
            continue
        if os.path.getsize(plain) >= least and xdelta.fits(patch, plain):
            return plain, p
    source = re.split(r"[\\/]", patch.header.rstrip("/").split("//")[-1])[-1] if "//" in patch.header else ""
    raise ValueError(
        (T("le jeu d'origine de ce patch n'a pas été trouvé : il a été fait pour « {0} »", source) if source
         else T("le jeu d'origine de ce patch n'a pas été trouvé"))
        + many(seen, " (image complète et non modifiée, au moins {1} ; {0} disque essayé)",
               " (image complète et non modifiée, au moins {1} ; {0} disques essayés)").replace("{1}", size_text(least))
        + T(". Mettez-le à côté du patch, puis recommencez") + "".join(f" ; {n}" for n in notes))


def install_patch(path, iso, game_id, name=None, more={}):
    """more: kept with it (the mod's number on GameBanana, its author)."""
    out = patched_dir()
    os.makedirs(out, exist_ok=True)
    patch, temp = xdelta.Patch(path), os.path.join(out, f"original-{os.getpid()}.part")
    try:
        stem = os.path.splitext(os.path.basename(path))[0]
        if stem.lower() in ("patch", "xdelta") and "//" in patch.header:  # says nothing: the name of the disc it makes
            stem = os.path.splitext(re.split(r"[\\/]", patch.header.split("//")[0])[-1])[0] or stem
        name = re.sub(r"[\s_]+", " ", name or stem).strip()[:80] or "patch"
        number, mark = 1, zlib.crc32(repr([w[3:] for w in patch.windows()]).encode())  # what it makes: sizes and checksums
        while True:  # another patch of the same name: another game
            slug = (re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-") or "patch") + (f"-{number}" if number > 1 else "")
            dest = os.path.join(out, slug + ".iso")
            if not os.path.exists(dest) or patched(dest).get("mark") == mark:
                break
            number += 1
        room(patch.summary()[1])
        print(T("recherche du jeu d'origine"), flush=True)
        base, source = find_original(patch, path, iso, game_id, temp)
        with open(base, "rb") as f:
            base_id = f.read(6).decode("latin-1")
        info = {"name": name + (f" ({number})" if number > 1 else ""), "patch": os.path.basename(path), "mark": mark,
                "base": base_id, "from": source, "file": os.path.abspath(path), **more, "installed": time.time()}
        made = dest + ".made.part"
        try:
            xdelta.apply(patch, base, made, lambda percent: print(T("application du patch {0} %", percent), flush=True))
            if not disc_head(made):
                raise ValueError(T("ce patch ne donne pas un disque GameCube"))
            if any(p.lower().endswith(".kxe") for p in disc.list_files(made)):  # Kuribo's modules
                info["own_code"] = True
            with open(dest[:-4] + ".json", "w", encoding="utf-8") as f:
                json.dump(info, f, ensure_ascii=False, indent=1)
            os.replace(made, dest)
        finally:
            if os.path.exists(made):
                os.remove(made)
    finally:
        patch.close()
        if os.path.exists(temp):
            os.remove(temp)
    print(f"installé\t{info['name']}\t{patched_note(info)}", flush=True)


def patched_note(info):
    return T("un jeu à part, dans la liste des jeux ; il charge son propre code pendant la partie, que dolnative ne traduit pas : "
             "il peut ne pas démarrer" if info.get("own_code") else "un jeu à part, dans la liste des jeux")


def remove_patched(made):
    os.remove(made["iso"])  # first: it fails, and nothing else is touched, while the game runs
    if os.path.exists(made["iso"][:-4] + ".json"):
        os.remove(made["iso"][:-4] + ".json")
    games = os.path.join(cache_dir(), "games")
    for d in os.listdir(games) if os.path.isdir(games) else []:
        if d.startswith(made["key"] + "~"):
            shutil.rmtree(os.path.join(games, d), ignore_errors=True)
    shutil.rmtree(mods_dir(made["key"]), ignore_errors=True)
    print(f"retiré\t{made['name']}\t{T('ses sauvegardes sont gardées')}", flush=True)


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
    parts = ", ".join(many(n, *names) for n, *names in ((files, "{0} fichier", "{0} fichiers"), (textures, "{0} texture", "{0} textures")) if n)
    if not parts:
        return T("modifie le code du jeu (.dol, .rel, .ips...) : pas encore possible" if code else "rien pour cette version du jeu")
    return T("{0} (son code modifié n'est pas repris)", parts) if code else parts


# ---- what is installed ----
def mod_files(folder):
    """Paths in the mod's folder, relative to it."""
    for base, _, names in os.walk(folder):
        for n in sorted(names):
            p = os.path.join(base, n)
            if not os.path.islink(p):
                yield os.path.relpath(p, folder)


def lost(folders, where):
    """[{later folder: files of this one it replaces}] of mods in their order."""
    all_files = []
    for folder in folders:
        mine = set()
        for rel in mod_files(folder):
            t = where.target(rel)
            if t and t[0] == "texture":
                mine.add((None, os.path.splitext(os.path.basename(rel))[0].lower()))
            elif t and t[0] != "code":
                mine.update((p.lower(), t[2].lower() if t[0] == "member" else None) for p in t[1])
        all_files.append(mine)
    return [{b: n for b, theirs in zip(folders[i + 1:], all_files[i + 1:])
             if (n := sum(f in theirs or (f[0], None) in theirs for f in mine))} for i, mine in enumerate(all_files)]


def installed(key):
    """{id: mod.json} in their order: of installation, or of the last time each was enabled again."""
    out, root = [], mods_dir(key)
    for d in os.listdir(root) if os.path.isdir(root) else []:
        try:
            with open(os.path.join(root, d, "mod.json"), encoding="utf-8") as f:
                out.append((d, json.load(f)))
        except (OSError, ValueError):
            pass  # a download cut short
    return dict(sorted(out, key=lambda m: m[1].get("installed", 0)))


def save(key, mod_id, info):
    path = os.path.join(mods_dir(key), mod_id, "mod.json")
    with open(path + ".part", "w", encoding="utf-8") as f:
        json.dump(info, f, ensure_ascii=False, indent=1)
    os.replace(path + ".part", path)


# ---- GameBanana ----
def fetch(url, most, timeout=30):
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "dolnative"}), timeout=timeout) as r:
        data = r.read(most + 1)
    if len(data) > most:
        raise ValueError(T("réponse trop grande"))
    return data


def ask(path):
    return json.loads(fetch(API + path, 1 << 24))


def game_number(game_id, title):
    """GameBanana's number for this game: a known one, else the game of exactly this title."""
    if game_id[:3] in GAMES:
        return GAMES[game_id[:3]]
    plain = lambda s: re.sub(r"[^a-z0-9]", "", s.lower())  # noqa: E731
    found = ask("Util/Game/NameMatch?" + urllib.parse.urlencode({"_sName": title})).get("_aRecords", [])
    return next((g["_idRow"] for g in found if plain(g["_sName"]) == plain(title)), None)


def download(url, dest, size, md5):
    if not url.startswith("https://gamebanana.com/dl/"):
        raise ValueError(T("adresse inattendue : {0}", url))
    digest, done, shown = hashlib.md5(), 0, -1
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "dolnative"}), timeout=60) as r, \
            open(dest, "wb") as f:
        while block := r.read(1 << 18):
            f.write(block)
            digest.update(block)
            done += len(block)
            if size and done * 20 // size > shown:
                shown = done * 20 // size
                print(T("téléchargement {0} %", min(100, shown * 5)), flush=True)
    if md5 and digest.hexdigest() != md5:
        raise ValueError(T("le fichier téléchargé est abîmé"))


def extract(archive, dest):
    """Only plain files, and only under dest."""
    if zipfile.is_zipfile(archive):
        with zipfile.ZipFile(archive) as z:
            room(sum(i.file_size for i in z.infolist()), "extraction, place nécessaire : {0} ({1} libres sur {2})")
            z.extractall(dest)  # drops drives, "..", and links
        return
    seven = shutil.which("7z") or os.path.join(os.environ.get("ProgramFiles", ""), "7-Zip", "7z.exe")
    if not os.path.exists(seven):
        raise ValueError(T("il faut 7-Zip pour ouvrir ce mod"))
    listed = subprocess.run([seven, "l", "-slt", archive], capture_output=True, text=True, errors="replace").stdout
    room(sum(map(int, re.findall(r"^Size = (\d+)", listed, re.M))), "extraction, place nécessaire : {0} ({1} libres sur {2})")
    if subprocess.run([seven, "x", "-y", f"-o{dest}", archive], capture_output=True).returncode:
        raise ValueError(T("archive illisible"))


def choose(page, where):
    """(the file of this mod with the most for this disc, if any; what it holds: summary(); whether it is a whole-disc patch)"""
    best, notes, patch = None, [], None
    for f in page.get("_aFiles") or []:
        if f.get("_sAvResult") not in (None, "clean") or f.get("_bIsArchived"):
            continue
        paths = fetch(f"{API}File/{f['_idRow']}/RawFileList", 1 << 24, 60).decode("utf-8", "replace").splitlines()
        n = summary(paths, where)
        notes.append(n)
        if n[0] + n[1] and (best is None or n[0] + n[1] > sum(best[1][:2])):
            best = (f, n, False)
        if any(p.lower().endswith(xdelta.EXTS) for p in paths):
            patch = patch or (f, n, True)
    if not best and not patch:
        return None, (0, 0, sum(n[2] for n in notes)), False
    return best or patch


def install(key, game_id, iso, what):
    if os.path.isfile(what) and what.lower().endswith(xdelta.EXTS):
        return install_patch(what, iso, game_id)
    where, info = Disc(disc.list_files(iso)), {"enabled": True, "installed": time.time()}
    temp = os.path.join(mods_dir(key), ".download")
    shutil.rmtree(temp, ignore_errors=True)  # of an installation cut short
    os.makedirs(temp)
    try:
        if os.path.isfile(what):
            archive = what
            mod_id = "local-" + re.sub(r"[^a-z0-9]+", "-", os.path.splitext(os.path.basename(what))[0].lower()).strip("-")
            info["name"], info["author"] = os.path.splitext(os.path.basename(what))[0], ""
        elif what.isdigit():
            mod_id, page = what, ask(f"Mod/{what}/ProfilePage")
            info["name"], info["author"] = page["_sName"], page["_aSubmitter"]["_sName"]
            f, n, _ = choose(page, where)
            if not f:
                raise ValueError(describe(*n))
            room(2 * f["_nFilesize"])  # the archive, then at least as much out of it
            archive = os.path.join(temp, "archive")
            print(T("téléchargement de {0} ({1})", f["_sFile"], size_text(f["_nFilesize"])), flush=True)
            download(f["_sDownloadUrl"], archive, f["_nFilesize"], f.get("_sMd5Checksum"))
            info["file"] = f["_sFile"]
        else:
            raise ValueError(T("{0} : ni un fichier, ni un numéro de mod", what))
        print(T("extraction"), flush=True)
        extract(archive, os.path.join(temp, "files"))
        n = summary(mod_files(os.path.join(temp, "files")), where)
        if not n[0] + n[1]:
            patch = next((p for p in mod_files(os.path.join(temp, "files")) if p.lower().endswith(xdelta.EXTS)), None)
            if patch:
                return install_patch(os.path.join(temp, "files", patch), iso, game_id,
                                     *((None, {"file": os.path.abspath(what)}) if what == archive else (info["name"], {"mod": what, "author": info["author"]})))
            raise ValueError(describe(*n))
        info["holds"] = n
        if what != archive:
            os.remove(archive)
        dest = os.path.join(mods_dir(key), mod_id)
        with open(os.path.join(temp, "mod.json"), "w", encoding="utf-8") as f:
            json.dump(info, f, ensure_ascii=False, indent=1)
        shutil.rmtree(dest, ignore_errors=True)
        os.rename(temp, dest)  # whole or not at all
    finally:
        shutil.rmtree(temp, ignore_errors=True)
    print(f"installé\t{info['name']}\t{describe(*n)}", flush=True)


def note(m):
    """What an installed mod holds. Installed before it was kept: a sentence, as it was written then."""
    return describe(*m["holds"]) if "holds" in m else m.get("note", "")


def listing(key, game_id, iso, title, page):
    line = lambda *fields: print("\t".join(re.sub(r"\s+", " ", str(f)) for f in fields), flush=True)  # noqa: E731
    for p in patched_discs():
        if p["key"] == key or p["base"] == key:
            line("mod", p["key"], "jeu", p["name"], p["patch"], T("patch"), T("ce jeu") if p["key"] == key else patched_note(p))
    mine = installed(key)
    on = {os.path.join(mods_dir(key), i, "files"): m["name"] for i, m in mine.items() if m["enabled"]}
    under = dict(zip(on, lost(list(on), Disc(disc.list_files(iso))) if len(on) > 1 else ()))
    for mod_id, m in mine.items():
        hidden = under.get(os.path.join(mods_dir(key), mod_id, "files"), {})
        line("mod", mod_id, "on" if m["enabled"] else "off", m["name"], m["author"] or T("sur ce PC"), "",
             " · ".join([note(m), *(many(n, "{0} remplacé par « {1} »", "{0} remplacés par « {1} »").replace("{1}", on[f]) for f, n in hidden.items())]))
    number = game_number(game_id, title)
    if not number:
        return line("pages", 1, 0)
    r = ask(f"Mod/Index?_nPerpage={PER_PAGE}&_nPage={page}&_sSort=Generic_MostDownloaded&_aFilters%5BGeneric_Game%5D={number}")
    for m in r["_aRecords"]:
        if str(m["_idRow"]) in mine or m.get("_sInitialVisibility") != "show" or not m.get("_bHasFiles"):
            continue
        line("mod", m["_idRow"], "-", m["_sName"], m["_aSubmitter"]["_sName"], (m.get("_aRootCategory") or {}).get("_sName", ""),
             T("{0} j'aime", m.get("_nLikeCount") or 0) + " · " + date(m.get("_tsDateModified") or m["_tsDateAdded"]))
    line("pages", page, -(-r["_aMetadata"]["_nRecordCount"] // PER_PAGE))


# ---- the card of a mod: its picture and its description ----
class _Text(html.parser.HTMLParser):
    """The words of a page and its line breaks: no link, no tag, nothing of a script."""
    HIDDEN = ("script", "style", "iframe", "noscript", "template", "title")
    BLOCKS = ("p", "div", "tr", "ul", "ol", "table", "blockquote", "hr", "h1", "h2", "h3", "h4", "h5", "h6")

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.out, self.hidden = [], 0

    def handle_starttag(self, tag, attrs):
        self.hidden += tag in self.HIDDEN
        self.out.append("\n" if tag in self.BLOCKS + ("br",) else "\n• " if tag == "li" else "")

    def handle_endtag(self, tag):
        self.hidden -= tag in self.HIDDEN and self.hidden > 0
        self.out.append("\n" if tag in self.BLOCKS else "")

    def handle_data(self, data):
        if not self.hidden:
            self.out.append(re.sub(r"\s+", " ", data))


def plain_text(page, most=4000, lines=100):
    p = _Text()
    p.feed(page)
    p.close()
    # no control characters: nor those that turn the direction of the text around
    text = "".join(c for c in "".join(p.out) if c == "\n" or unicodedata.category(c)[0] != "C")
    text = re.sub(r"\n{3,}", "\n\n", "\n".join(s.strip() for s in text.split("\n"))).strip()
    short = "\n".join(text[:most].split("\n")[:lines]).rstrip()
    return short + ("…" if short != text else "")


def date(t):
    return T("{0}/{1}/{2}", *time.strftime("%d %m %Y", time.localtime(t)).split())


def online(folder, mod_id, where):
    """What GameBanana says of a mod, in no language but its author's. Asked once a day, the last answer kept."""
    kept, picture = os.path.join(folder, mod_id + ".json"), os.path.join(folder, mod_id + ".img")
    old = {}
    try:
        with open(kept, encoding="utf-8") as f:
            old = json.load(f)
        if time.time() - os.path.getmtime(kept) < 86400:
            return old
    except (OSError, ValueError):
        pass
    try:
        page = ask(f"Mod/{mod_id}/ProfilePage")
        f, holds, patch = choose(page, where)
        said = {"author": page["_aSubmitter"]["_sName"], "version": page.get("_sVersion") or "",
                "date": page.get("_tsDateUpdated") or page.get("_tsDateModified") or page["_tsDateAdded"],
                "size": f and f["_nFilesize"], "holds": holds, "patch": patch,
                "text": plain_text((page.get("_sDescription") or "") + "<p>" + (page.get("_sText") or ""))}
        for i in ((page.get("_aPreviewMedia") or {}).get("_aImages") or [])[:1]:
            name, url = i.get("_sFile530") or i.get("_sFile") or "", i.get("_sBaseUrl") or ""
            if url.startswith("https://images.gamebanana.com/") and re.fullmatch(r"[\w.-]+", name):
                try:
                    data = fetch(f"{url}/{name}", 1 << 21)
                    if data[:3] == b"\xff\xd8\xff" or data[:4] in (b"\x89PNG", b"RIFF", b"GIF8"):
                        with open(picture + ".part", "wb") as out:
                            out.write(data)
                        os.replace(picture + ".part", picture)
                except (OSError, ValueError):
                    pass  # the text without it
        with open(kept + ".part", "w", encoding="utf-8") as out:
            json.dump(said, out, ensure_ascii=False)
        os.replace(kept + ".part", kept)
        return said
    except (OSError, ValueError, KeyError, TypeError):
        return old


def cards_dir():
    return os.path.join(cache_dir(), "cards")


def card(key, iso, mod_id):
    """cards/<key>/<mod id>.<language>.txt: "label<TAB>value" lines, an empty one, the description. <mod id>.img: its picture, if any."""
    made = next((p for p in patched_discs() if p["key"] == mod_id), None)
    mine = installed(key).get(mod_id)
    if not made and not mine and not mod_id.isdigit():
        raise ValueError(T("ce mod n'est pas installé"))
    folder = os.path.join(cards_dir(), key)
    os.makedirs(folder, exist_ok=True)
    number = (made or {}).get("mod") or mod_id
    said = online(folder, number, Disc(disc.list_files(iso))) if str(number).isdigit() else {}
    text = said.get("text")
    rows = [(T("Auteur"), said.get("author")), (T("Version"), said.get("version"))]
    if made:
        if number != mod_id and os.path.exists(os.path.join(folder, number + ".img")):
            shutil.copyfile(os.path.join(folder, number + ".img"), os.path.join(folder, mod_id + ".img"))
        build = sum(tree(g) for g in builds(made["key"] + "~"))
        size = size_text(on_disk(made["iso"]) + build)
        rows += [(T("Disque d'origine"), f"{os.path.basename(made.get('from', '')) or '?'} ({made['base']})"), (T("Patch"), made["patch"]),
                 (T("Installé"), date(made.get("installed", 0))),
                 (T("Place prise"), T("{0}, dont compilation {1}", size, size_text(build)) if build else size)]
        text = text or T("Un jeu complet, fait à partir du disque d'origine et du patch. Il a ses propres cartes mémoire et ses propres mods.")
        if made.get("own_code"):
            text += "\n\n" + T("Ce jeu charge son propre code pendant la partie, que dolnative ne traduit pas : il peut ne pas démarrer.")
    else:
        if said:
            rows.append((T("Mis à jour"), date(said["date"])))
        if mine:
            rows[0] = (T("Auteur"), mine["author"] or T("sur ce PC"))
            rows += [(T("Contenu"), note(mine)), (T("Installé"), date(mine.get("installed", 0))),
                     (T("Place prise"), size_text(tree(os.path.join(mods_dir(key), mod_id))))]
        elif said:
            rows += [(T("Téléchargement"), said["size"] and size_text(said["size"])),
                     (T("Contenu"), T("patch de disque : donne un jeu à part") if said["patch"] else describe(*said["holds"])),
                     (T("Place nécessaire"), said["size"] and T("{0} environ", size_text(2 * said["size"] + (1459978240 if said["patch"] else 0))))]
        if mod_id.startswith("local-"):
            text = T("Installé depuis une archive de ce PC : elle ne contient pas de description.")
    text = text or T("Description indisponible : GameBanana ne répond pas, ou ce mod n'en a pas.")
    path = os.path.join(folder, f"{mod_id}.{language()}.txt")
    with open(path + ".part", "w", encoding="utf-8", newline="\n") as f:
        f.writelines(a + "\t" + re.sub(r"\s+", " ", str(b)) + "\n" for a, b in rows if b)
        f.write("\n" + text)
    os.replace(path + ".part", path)
    print(f"fiche\t{path}", flush=True)
    kept = sorted((os.path.join(b, n) for b, _, names in os.walk(cards_dir()) for n in names), key=os.path.getmtime)
    total = sum(map(os.path.getsize, kept))
    while total > 30 << 20:
        total -= os.path.getsize(kept[0])
        os.remove(kept.pop(0))


# ---- room on the disk ----
def builds(prefix=""):
    games = os.path.join(cache_dir(), "games")
    return [os.path.join(games, d) for d in sorted(os.listdir(games)) if d.startswith(prefix)] if os.path.isdir(games) else []


# of a build that is freed: small, and what names other games' functions (refs.txt) or was learned while playing
KEPT = re.compile(r"main\.dol|symbols.*\.txt|initial_pipeline_cache\.db|rels|freed", re.I)


def free_build(folder):
    names = [n for n in os.listdir(folder) if not KEPT.fullmatch(n)]
    for n in sorted(names, key=lambda n: n not in ("dolnative.exe", "build.log")):  # first those in use while it runs or is made
        p = os.path.join(folder, n)
        shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
    open(os.path.join(folder, "freed"), "w").close()  # the menu does not make it again by itself


def free_engine(folder):
    import dolnative
    lock = os.path.join(cache_dir(), "build.lock")
    with open(lock, "a+b") as f:
        import msvcrt
        f.seek(0)
        msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)  # OSError: a game is compiling
        try:
            shutil.rmtree(folder)
        finally:
            dolnative.unlock_builds(f)


def compressed_original(name, folders):
    """The file of the user that a disc of the cache was made from: known by its name (dolnative.disc_name)."""
    import dolnative
    stem = os.path.splitext(name)[0].lower()
    for folder in folders:
        for base in [folder, *(e.path for e in os.scandir(folder) if e.is_dir())] if os.path.isdir(folder) else ():
            try:
                names = sorted(os.listdir(base))
            except OSError:
                continue
            for n in names:
                if n.lower().endswith((".rvz", ".wia", ".gcz", ".zip", ".7z")) and dolnative.disc_name(os.path.join(base, n)).lower() == stem:
                    return n
    return None


def stored():
    """What dolnative keeps: (id, game key, name, bytes, about, how to free it or None). Nothing else is ever freed."""
    import dolnative
    out, cache = [], os.path.normcase(os.path.abspath(cache_dir()))
    folders = [f for f in menu_folders() if not os.path.normcase(os.path.abspath(f)).startswith(cache)]
    for p in patched_discs():
        disc_size, build, files = on_disk(p["iso"]), sum(tree(b) for b in builds(p["key"] + "~")), tree(mods_dir(p["key"]))
        again = "mod" in p or any(map(os.path.isfile, [p.get("file", ""), *(os.path.join(f, p["patch"]) for f in folders)]))
        again = again and ("from" not in p or os.path.isfile(p["from"]))
        about = " + ".join([T("disque {0}", size_text(disc_size)), *([T("compilation {0}", size_text(build))] if build else []),
                            *([T("mods {0}", size_text(files))] if files else [])])
        local = any(i.startswith("local-") for i in installed(p["key"]))
        about = (T("gardé : un mod installé depuis une archive de ce PC y est (la page des mods peut le retirer)") if local
                 else T("à refaire avec {0}", p["patch"]) if again else T("gardé : son patch ou son disque d'origine n'a pas été retrouvé")) \
            + " · " + T("jeu patché : {0} · fait à partir de {1}", about, os.path.basename(p.get("from", "")) or p["base"])
        out.append((p["key"], "", p["name"], disc_size + build + files, about, (lambda p=p: remove_patched(p)) if again and not local else None))
    for b in builds():
        name = os.path.basename(b)
        small = sum(tree(q) if os.path.isdir(q) else os.path.getsize(q) for n in os.listdir(b) if KEPT.fullmatch(n) for q in [os.path.join(b, n)])
        if not name.startswith("mod-") and (size := tree(b) - small) > 0:
            out.append(("build:" + name, name.rsplit("-", 1)[0], name, size, T("compilation · refaite au prochain lancement, en quelques minutes"),
                        lambda b=b: free_build(b)))
    discs = os.path.join(cache_dir(), "discs")
    for n in sorted(os.listdir(discs)) if os.path.isdir(discs) else []:
        p = os.path.join(discs, n)
        if n.lower().endswith(dolnative.DISC_EXTS) and os.path.isfile(p):
            source = compressed_original(n, folders)
            out.append(("disc:" + n, "", n, on_disk(p), T("disque décompressé · refait au besoin depuis {0}", source) if source
                        else T("disque décompressé · gardé : son original n'a pas été retrouvé dans les dossiers du menu"), (lambda p=p: os.remove(p)) if source else None))
    root = os.path.join(cache_dir(), "mods")
    for key in sorted(os.listdir(root)) if os.path.isdir(root) else []:
        if not patched_key(key):
            for i, m in installed(key).items():
                out.append((f"mod:{key}/{i}", key, m["name"], tree(os.path.join(root, key, i)),
                            T("mod · gardé : installé depuis une archive de ce PC (la page des mods peut le retirer)" if i.startswith("local-")
                              else "mod · à télécharger de nouveau pour le remettre"),
                            None if i.startswith("local-") else lambda p=os.path.join(root, key, i): shutil.rmtree(p)))
    if size := tree(os.path.join(cache_dir(), "build")):
        out.append(("engine", "", T("Moteur commun compilé"), size, T("refait à la prochaine préparation d'un jeu : plus longue, et avec Internet"),
                    lambda: free_engine(os.path.join(cache_dir(), "build"))))
    if size := tree(cards_dir()):
        out.append(("cards", "", T("Images et descriptions des mods"), size, T("reprises sur GameBanana au besoin"), lambda: shutil.rmtree(cards_dir())))
    return sorted(out, key=lambda o: -o[3])


def patched_key(key):
    return any(p["key"] == key for p in patched_discs())


def menu_folders():
    try:
        with open(os.path.join(cache_dir(), "menu.json"), encoding="utf-8") as f:
            return [d for d in json.load(f).get("folders", "").split(";") if d]
    except (OSError, ValueError):
        return []


def space():
    usage = shutil.disk_usage(cache_dir())
    print(f"place\t{usage.free}\t{usage.total}\t{os.path.splitdrive(os.path.abspath(cache_dir()))[0]}", flush=True)
    for i, key, name, size, about, how in stored():
        print("\t".join(("objet", i, key, re.sub(r"\s+", " ", name), str(size), re.sub(r"\s+", " ", about), "oui" if how else "non")), flush=True)


def free(what):
    found = next((o for o in stored() if o[0] == what), None)  # only one that is there: never a path
    if not found or not found[5]:
        raise ValueError(T("rien à libérer ici"))
    try:
        found[5]()
    except OSError as e:
        raise ValueError(T("« {0} » est utilisé : fermez le jeu ou attendez la fin de sa préparation ({1})", found[2], e.strerror))
    print(f"libéré\t{found[2]}\t{size_text(found[3])}", flush=True)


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
    root = mods_dir(key(iso, game_id))
    mods = [m for m, i in installed(key(iso, game_id)).items() if i["enabled"]]
    if not mods:
        return {}
    out = os.path.join(game, "mods")
    made_of = json.dumps([os.path.getmtime(__file__), iso, [(m, os.path.getmtime(os.path.join(root, m, "files"))) for m in mods]])
    state = os.path.join(out, "state.json")
    try:
        with open(state, encoding="utf-8") as f:
            saved = json.load(f)
        if saved["key"] == made_of:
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
                        print(T("{0} laissé : fait pour une autre version du jeu", rel), flush=True)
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
        json.dump({"key": made_of, "env": env}, f)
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
    assert describe(0, 0, 1) != describe(0, 0, 0)
    assert d.target("dll/m.rel") == ("code",) and d.target("in.zip/PlMrBu.dat") is None and d.target("README.txt") is None


_selftest()


WRITES = ("install", "enable", "disable", "remove", "free")


def main():
    if len(sys.argv) < 3 and sys.argv[1:] != ["space"]:
        sys.exit(__doc__)
    command = sys.argv[1]
    try:
        if command != "card":
            with alone(20 if command in WRITES else 1) as mine:
                if not mine and command in WRITES:
                    raise ValueError(T("une autre installation est en cours"))
                if mine and (given := clean()):
                    print(f"nettoyé\t{size_text(given)}", flush=True)
                if command in WRITES:
                    return run(command, sys.argv[2], sys.argv[3:])
        run(command, *(sys.argv[2:3] or [None]), sys.argv[3:])  # reads only: beside an installation
    except (ValueError, OSError, KeyError) as e:  # the network (OSError), an answer of GameBanana without what is expected
        print(f"erreur\t{getattr(e, 'reason', None) or e}", flush=True)  # reason: urllib's own, without its brackets
        sys.exit(1)


def run(command, path, args):
    import dolnative
    if command == "space":
        return space()
    if command == "free":
        return free(path)
    iso = dolnative.plain_iso(os.path.abspath(path), cache_dir())
    with open(iso, "rb") as f:
        header = f.read(0x60)
    game_id, title = header[:6].decode("ascii", "replace"), header[0x20:].split(b"\0")[0].decode("latin-1")
    own = key(iso, game_id)
    if command == "list":
        listing(own, game_id, iso, title, int(args[0]) if args else 1)
    elif command == "card":
        card(own, iso, args[0])
    elif command == "install":
        install(own, game_id, iso, args[0])
    elif command == "remove" and (made := next((p for p in patched_discs() if p["key"] == args[0]), None)):
        remove_patched(made)
    elif command in ("enable", "disable", "remove"):
        mod = installed(own).get(args[0])  # only an id that is there: never a path
        if not mod:
            raise ValueError(T("ce mod n'est pas installé"))
        if command == "remove":
            shutil.rmtree(os.path.join(mods_dir(own), args[0]))
        else:
            if command == "enable" and not mod["enabled"]:
                mod["installed"] = time.time()  # last, so it wins
            mod["enabled"] = command == "enable"
            save(own, args[0], mod)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main()
