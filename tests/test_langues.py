"""The texts in six languages (runtime/texts.inc): each T("...") of the code has its row, each row its six texts with the
same {0}, {1}..., and no text of the menus is left out of T."""
import ast
import json
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import texts  # noqa: E402

CPP = ("menu/menu.cpp", "menu/windows.hpp", "menu/linux.hpp", "menu/look.hpp", "menu/cards_page.hpp", "menu/mod_card.hpp", "menu/card.hpp", "runtime/overlay.cpp", "runtime/achievements.cpp")
PYTHON = ("mods.py", "xdelta.py", "nkit.py", "dolnative.py")
TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|R"\((?:.*?)\)"|(?:L|u8)?"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\]|\\.)+\'|\w+|\s+|.', re.S)
# texts of static tables, put through T where they are shown
TABLES = re.compile(r"kChoiceList\[kChoices\] =|kList\[kSettings\] =|kRegions\[\] =|names\[\] = \{\n|k\w+Shown\[\] =|bucket_name\(const")
# shown as they are: names, and the languages, each in its own
NAMES = {"OS names", "Select", "Start", "Stick", "Stick C", "Menu", "Consolas", "Software\\Dolphin Emulator", "Français", "English", "Deutsch", "Español", "Italiano", "Nederlands", "RetroAchievements", "Segoe UI", "DejaVu Sans Mono", "Noto Sans Mono", "Selawik", "Open Sans", "Noto Sans", "Ubuntu", "Cantarell", "Liberation Sans", "DolphinTool", "Dolphin Emulator"}
# what mods.py and the menu tell each other
WORDS = {"installé", "retiré", "libéré", "nettoyé", "erreur", "place", "objet", "fiche"}


def literals(path):
    """(text, inside T(...), inside a table, line, what precedes) of each string of a C++ file."""
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        source = f.read()
    stack, before, out, table = [], "", [], None
    for m in TOKEN.finditer(source):
        t = m[0]
        if t.isspace() or t.startswith(("//", "/*")):
            continue
        if table is None and TABLES.match(source, m.start()):
            table = len(stack)
        if t in "([{":
            stack.append(before[-12:])
        elif t in ")]}":
            stack.pop()
            if t == "}" and table == len(stack):
                table = None
        elif re.match(r'(L|u8)?"', t):
            text = json.loads(re.sub(r"\\x[0-9A-Fa-f]+|\\0", "", t[t.index('"'):]))
            if before.endswith('"') and out:  # "one" "text"
                out[-1][0] += text
            else:
                out.append([text, any(re.search(r"(^|\W)(T|count)$", s) for s in stack), table is not None, source.count("\n", 0, m.start()) + 1, before[-40:]])
        before += t if not t[0].isalnum() else " " + t if before[-1:].isalnum() else t
    return out


def for_people(text):
    """Words, not a file name, a key, a format or a variable."""
    return bool(re.search(r"[À-ÖØ-öø-ÿ]|[A-Za-z]{2,}[ '’\u00a0]+[A-Za-zÀ-ÿ({«]|^[A-Z][a-z]{3,}$", text)) and text not in NAMES | WORDS


class Langues(unittest.TestCase):
    def test_rows(self):
        with open(texts.TABLE, encoding="utf-8") as f:
            found = re.findall(r'"(?:[^"\\]|\\.)*"', re.sub(r"(?m)^\s*//.*", "", f.read()))
        self.assertEqual(len(found) % 6, 0)
        self.assertEqual(len(found) // 6, len(texts.rows()), "a text is there twice")
        for fr, row in texts.rows().items():
            for code, text in zip(texts.CODES, row):
                self.assertTrue(text.strip(), (fr, code))
                self.assertEqual(sorted(re.findall(r"\{\d\}", text)), sorted(re.findall(r"\{\d\}", fr)), (code, text))
                self.assertEqual(text.count("\n"), fr.count("\n"), (code, text))

    def test_menus(self):
        used, missing, left = set(), [], []
        for path in CPP:
            for text, inside, table, line, before in literals(path):
                if inside or table:
                    used.add(text)
                    words = re.search("[A-Za-z]{2}", text) if inside else for_people(text) and not text[0].islower()  # a step's name in the log
                    if words and not before.endswith("==") and text not in texts.rows():
                        missing.append((path, line, text))
                elif for_people(text) and not re.search(r"printf\((stderr,)?$|==$|with\($|_wgetenv\($|popen\($|find\($|include$|getValueW", before):
                    left.append((path, line, text))
        self.assertEqual(missing, [])
        self.assertEqual(left, [])
        used.update(text for text, _, table, *_ in literals("runtime/codes.cpp") if table)  # shown by overlay.cpp; its file's own words are in two languages
        for name in PYTHON:  # a row that nothing uses: a text that changed in the code
            with open(os.path.join(ROOT, "tools", name), encoding="utf-8") as f:
                used.update(n.value for n in ast.walk(ast.parse(f.read())) if isinstance(n, ast.Constant))
        self.assertEqual([fr for fr in texts.rows() if fr not in used], [])

    def test_tools(self):
        used, missing, left = set(), [], []
        for name in PYTHON:
            with open(os.path.join(ROOT, "tools", name), encoding="utf-8") as f:
                tree = ast.parse(f.read())
            shown, inside = set(), set()
            for node in ast.walk(tree):
                if isinstance(node, ast.Call) and getattr(node.func, "id", "") in ("T", "many", "room"):
                    inside.update(id(n) for a in node.args for n in ast.walk(a) if not isinstance(a, ast.Call) or n is a)
                    used.update(n.value for a in node.args for n in ast.walk(a) if isinstance(n, ast.Constant) and isinstance(n.value, str) and for_people(n.value))
                if name != "dolnative.py" and (isinstance(node, ast.Raise) or isinstance(node, ast.Call) and getattr(node.func, "id", "") in ("print", "line")):
                    shown.update(n for n in ast.walk(node) if isinstance(n, ast.Constant) and isinstance(n.value, str) and re.search("[À-ÿ]", n.value))
            left += [(name, n.lineno, n.value) for n in shown if id(n) not in inside and n.value not in texts.rows()
                     and n.value.split("\t")[0] not in WORDS]
        self.assertEqual([t for t in sorted(used) if t not in texts.rows()], [])
        self.assertEqual([x for x in left if not re.search("en-tête|fenêtres|vérifiées", x[2])], [])  # xdelta.py info


if __name__ == "__main__":
    unittest.main()
