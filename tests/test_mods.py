"""tools/mods.py on a tiny disc: a patched game kept apart from its original, then the order of two mods of one file."""
import contextlib
import io
import os
import struct
import sys
import tempfile
import unittest
import zipfile
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(os.path.dirname(HERE), "tools"), HERE]
import mods  # noqa: E402
from test_xdelta import ADD0, COPY_SELF, num, patch, window  # noqa: E402


def disc_image(text):
    """GTSE01 with one file, files/a.bin."""
    fst = struct.pack(">6I", 1 << 24, 0, 2, 0, 0x500, len(text)) + b"a.bin\0"
    head = bytearray(b"GTSE01".ljust(0x440, b"\0"))
    head[0x1C:0x20] = b"\xc2\x33\x9f\x3d"
    struct.pack_into(">2I", head, 0x424, 0x440, len(fst))
    return (bytes(head) + fst).ljust(0x500, b"\0") + text


class Mods(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = temp.name
        env = mock.patch.dict(os.environ, DOLN_LANG="fr", LOCALAPPDATA=os.path.join(self.dir, "local"),
                               APPDATA=os.path.join(self.dir, "roaming"))
        env.start()
        self.addCleanup(env.stop)
        self.original = disc_image(b"original")
        self.iso = self.write("discs/game.iso", self.original)

    def write(self, name, data):
        path = os.path.join(self.dir, *name.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def patch_to(self, text, header=b""):
        want, same = disc_image(text), 0x500
        w = window(want, text, bytes([COPY_SELF]) + num(same) + bytes([ADD0]) + num(len(text)), num(0), (len(self.original), 0))
        return patch(w, flags=4, extra=num(len(header)) + header)

    def run_mods(self, *args):
        out = io.StringIO()
        with mock.patch.object(sys, "argv", ["mods.py", *args]), contextlib.redirect_stdout(out), \
                mock.patch.object(mods, "game_number", lambda *a: None):  # no network
            try:
                mods.main()
            except SystemExit as e:
                self.assertTrue(e.code)
        return [line.split("\t") for line in out.getvalue().splitlines() if "\t" in line]

    def test_a_patch_is_another_game(self):
        p = self.write("patchs/Mon_Mod.xdelta", self.patch_to(b"modified"))
        self.assertEqual(self.run_mods("install", self.iso, p)[-1][:2], ["installé", "Mon Mod"])
        made, = mods.patched_discs()
        with open(made["iso"], "rb") as f:
            self.assertEqual(f.read(), disc_image(b"modified"))
        with open(self.iso, "rb") as f:
            self.assertEqual(f.read(), self.original)
        # the same ID, nothing shared
        self.assertEqual((mods.key(self.iso, "GTSE01"), mods.key(made["iso"], "GTSE01"), made["base"]), ("GTSE01", "mod-mon-mod", "GTSE01"))
        self.assertTrue(mods.user_dir(made).endswith("mod-mon-mod"))
        self.assertIn(["mod", "mod-mon-mod", "jeu"], [r[:3] for r in self.run_mods("list", self.iso)])
        # the same patch again: the same game; another of that name: another game
        self.run_mods("install", self.iso, p)
        self.assertEqual(len(mods.patched_discs()), 1)
        self.write("patchs/Mon_Mod.xdelta", self.patch_to(b"MODIFIED"))
        self.assertEqual(self.run_mods("install", self.iso, p)[-1][:2], ["installé", "Mon Mod (2)"])
        self.assertEqual([m["name"] for m in mods.patched_discs()], ["Mon Mod (2)", "Mon Mod"])
        # removed with its builds, not with those of the other, and the memory cards stay
        kept, gone = self.write("local/dolnative/games/mod-mon-mod-2~0/x", b""), self.write("local/dolnative/games/mod-mon-mod~0/x", b"")
        card = self.write("roaming/dolnative/mods/mod-mon-mod/card", b"")
        self.assertEqual(self.run_mods("remove", self.iso, "mod-mon-mod")[-1][0], "retiré")
        self.assertEqual([m["key"] for m in mods.patched_discs()], ["mod-mon-mod-2"])
        self.assertEqual([os.path.exists(x) for x in (kept, gone, card)], [True, False, True])

    def test_original_missing(self):
        p = self.write("patchs/m.xdelta", self.patch_to(b"modified", b"m.iso//Jeu attendu.iso/"))
        other = self.write("ailleurs/other.iso", disc_image(b"another"))
        os.rename(self.iso, self.write("discs/x", b"") + ".txt")
        kind, why = self.run_mods("install", other, p)[-1]
        self.assertEqual(kind, "erreur")
        self.assertIn("Jeu attendu.iso", why)
        self.assertEqual(os.listdir(mods.patched_dir()), [])

    def test_sizes(self):
        self.assertEqual([mods.size_text(n) for n in (1459978240, 999.6e6, 12e6, 1)], ["1,5 Go", "1,0 Go", "12 Mo", "1 Ko"])
        with mock.patch.dict(os.environ, DOLN_LANG="en"):
            self.assertEqual([mods.size_text(n) for n in (1459978240, 12e6)], ["1.5 GB", "12 MB"])

    def test_no_room(self):
        p = self.write("m.xdelta", self.patch_to(b"modified"))
        with mock.patch.object(mods.shutil, "disk_usage", lambda d: mock.Mock(free=200 << 20, total=1 << 40)):
            kind, why = self.run_mods("install", self.iso, p)[-1]
        self.assertEqual(kind, "erreur")
        self.assertIn("il reste 210 Mo", why)
        self.assertEqual(os.listdir(mods.patched_dir()), [])

    def test_what_a_stopped_installation_left_goes(self):
        kept = [self.write("local/dolnative/" + n, b"x") for n in (
            "discs/mods/a.iso", "discs/mods/a.json", "games/mod-a~0/main.dol", "games/GTSE01-0/main.dol", "mods/GTSE01/1/mod.json", "mods/GTSE01/main/x",
            "discs/game.iso.part")]  # the last one: dolnative.py may be writing it
        gone = [self.write("local/dolnative/" + n, b"x" * 2000) for n in (
            "discs/mods/b.iso.made.part", "discs/mods/original-1.part", "discs/mods/b.json", "games/mod-b~0/main.dol",
            "mods/GTSE01/.download/mod.json")]
        with mods.alone(1) as mine, mods.alone(1) as other:
            self.assertEqual((mine, other), (True, False))
        self.assertIn(["nettoyé", "10 Ko"], self.run_mods("space"))
        self.assertEqual([os.path.exists(p) for p in kept + gone], [True] * len(kept) + [False] * len(gone))

    def test_space(self):
        self.run_mods("install", self.iso, self.write("Mod A.xdelta", self.patch_to(b"modified")))
        card = self.write("roaming/dolnative/MemoryCardA.USA.raw", b"x" * 9000)
        self.write("local/dolnative/menu.json", b'{"folders": "%s"}' % self.dir.replace("\\", "/").encode() + b"")
        self.write("Zelda.rvz", b"")
        for n, size in (("games/mod-mod-a~0/dolnative.exe", 5000), ("games/GTSE01-0/dolnative.exe", 7000), ("games/GTSE01-0/gen/a.c", 1000),
                        ("games/GTSE01-0/main.dol", 100), ("discs/Zelda.iso", 3000), ("discs/Perdu.iso", 4000), ("mods/GTSE01/local-a/mod.json", 0)):
            self.write("local/dolnative/" + n, b"x" * size or b'{"id": "local-a", "name": "A", "author": "", "enabled": true, "installed": 1}')
        rows = {r[1]: r for r in self.run_mods("space") if r[0] == "objet"}
        self.assertEqual({k: r[6] for k, r in rows.items()},
                         {"mod-mod-a": "oui", "build:GTSE01-0": "oui", "disc:Zelda.iso": "oui", "disc:Perdu.iso": "non", "mod:GTSE01/local-a": "non"})
        self.assertEqual(rows["build:GTSE01-0"][4], "8000")  # without the kept main.dol
        self.assertIn("game.iso", rows["mod-mod-a"][5])  # its original
        patch = os.path.join(self.dir, "Mod A.xdelta")
        os.rename(patch, patch + "_")  # could not be made again
        self.assertEqual(self.run_mods("free", "mod-mod-a")[-1][0], "erreur")
        os.rename(patch + "_", patch)
        for bad in ("mod:GTSE01/local-a", "disc:Perdu.iso", "disc:..\\..\\..\\discs\\game.iso", "build:..", self.iso):
            self.assertEqual(self.run_mods("free", bad)[-1][0], "erreur")
        for good in ("mod-mod-a", "build:GTSE01-0", "disc:Zelda.iso"):
            self.assertEqual(self.run_mods("free", good)[-1][0], "libéré")
        self.assertEqual([r[1] for r in self.run_mods("space") if r[0] == "objet"], ["disc:Perdu.iso", "mod:GTSE01/local-a"])
        self.assertEqual(sorted(os.listdir(mods.builds()[0])), ["freed", "main.dol"])
        self.assertTrue(all(map(os.path.exists, (card, self.iso, os.path.join(self.dir, "Zelda.rvz"), os.path.join(self.dir, "Mod A.xdelta")))))

    def test_description_is_only_text(self):
        page = ("<h2>Titre</h2><p>Un <b>mod</b> &amp; <a href='http://x'>un lien</a></p><script>alert('non')</script>"
                "<ul><li>un</li><li>deux</li></ul>a<br>b\u202e\x07<style>p{}</style><img src=x onerror=y>\n\n  fin")
        self.assertEqual(mods.plain_text(page), "Titre\n\nUn mod & un lien\n\n• un\n• deux\na\nb fin")
        self.assertEqual(mods.plain_text("&lt;b&gt;"), "<b>")
        self.assertEqual(mods.plain_text("x" * 5000), "x" * 4000 + "…")
        self.assertEqual(mods.plain_text("a<br>" * 500).count("\n"), 99)

    def test_card(self):
        page = {"_aSubmitter": {"_sName": "Quelqu'un"}, "_tsDateAdded": 86400 * 365, "_sText": "<b>Bien</b>\tfait", "_sVersion": "v2",
                "_aFiles": [{"_idRow": 1, "_nFilesize": 5_000_000}],
                "_aPreviewMedia": {"_aImages": [{"_sBaseUrl": "https://images.gamebanana.com/img", "_sFile530": "a.jpg"}]}}
        answers = {"ProfilePage": __import__("json").dumps(page).encode(), "RawFileList": b"x/a.bin", "a.jpg": b"\xff\xd8\xffimage"}
        asked = []

        def fetch(url, *_):
            asked.append(url)
            return next(v for k, v in answers.items() if url.endswith(k))

        def shown():
            (kind, path), = self.run_mods("card", self.iso, "42")
            self.assertEqual((kind, path), ("fiche", os.path.join(mods.cards_dir(), "GTSE01", "42.fr.txt")))
            with open(path, encoding="utf-8") as f:
                rows, text = ("\n" + f.read()).split("\n\n", 1)
            return dict(r.split("\t") for r in rows.split("\n") if r), text
        with mock.patch.object(mods, "fetch", fetch):
            rows, text = shown()
            self.assertEqual((rows["Auteur"], rows["Téléchargement"], rows["Contenu"], text), ("Quelqu'un", "5 Mo", "1 fichier", "Bien fait"))
            self.assertTrue(os.path.exists(os.path.join(mods.cards_dir(), "GTSE01", "42.img")))
            shown()
            self.assertEqual(len(asked), 3)  # kept
        os.remove(os.path.join(mods.cards_dir(), "GTSE01", "42.json"))
        with mock.patch.object(mods, "fetch", mock.Mock(side_effect=OSError("hors ligne"))):
            self.assertIn("indisponible", shown()[1])
        self.assertEqual(self.run_mods("card", self.iso, "..\\x")[-1][0], "erreur")

    def test_not_a_disc(self):
        p = self.write("p.xdelta", patch(window(b"text", b"text", b"\5")))
        self.assertEqual(self.run_mods("install", self.iso, p)[-1][0], "erreur")
        self.assertEqual(os.listdir(mods.patched_dir()), [])

    def test_patch_in_an_archive(self):
        path = self.write("tout.zip", b"")
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("lisez-moi.txt", "")
            z.writestr("dossier/Le mod.xdelta", self.patch_to(b"modified"))
        self.assertEqual(self.run_mods("install", self.iso, path)[-1][:2], ["installé", "Le mod"])
        self.assertEqual(mods.installed("GTSE01"), {})

    def test_last_enabled_wins(self):
        for name in ("un", "deux"):
            path = self.write(name + ".zip", b"")
            with zipfile.ZipFile(path, "w") as z:
                z.writestr("a.bin", name)
            self.run_mods("install", self.iso, path)

        def notes():
            return {r[1]: r[6] for r in self.run_mods("list", self.iso) if r[0] == "mod"}

        def given():
            env = mods.prepare("GTSE01", self.iso, os.path.join(self.dir, "game"))
            with open(open(env["DOLN_MODS"], encoding="utf-8").read().split("\t")[1].strip(), encoding="utf-8") as f:
                return f.read()
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertIn("1 remplacé par « deux »", notes()["local-un"])
            self.assertEqual(given(), "deux")
            self.run_mods("disable", self.iso, "local-un")
            self.run_mods("enable", self.iso, "local-un")
            self.assertIn("1 remplacé par « un »", notes()["local-deux"])
            self.assertEqual(given(), "un")


if __name__ == "__main__":
    unittest.main()
