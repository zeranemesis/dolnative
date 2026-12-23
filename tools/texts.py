"""T("texte français", valeurs...): a text shown by a tool, in the language of DOLN_LANG (set by the menu), else of
Windows. The table is the menu's: runtime/texts.inc (see runtime/texts.hpp)."""
import ctypes
import functools
import json
import os
import re

CODES = ("fr", "en", "de", "es", "it", "nl")
WINDOWS = {0x0C: "fr", 0x09: "en", 0x07: "de", 0x0A: "es", 0x10: "it", 0x13: "nl"}
TABLE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "runtime", "texts.inc")


def language():
    code = os.environ.get("DOLN_LANG")
    return code if code in CODES else WINDOWS.get(ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF, "en")


@functools.cache
def rows():
    with open(TABLE, encoding="utf-8") as f:
        found = [json.loads(s) for s in re.findall(r'"(?:[^"\\]|\\.)*"', re.sub(r"(?m)^\s*//.*", "", f.read()))]
    return {found[i]: found[i:i + len(CODES)] for i in range(0, len(found), len(CODES))}


def T(fr, *values):
    row = rows().get(fr)
    return re.sub(r"\{(\d)\}", lambda m: str(values[int(m[1])]) if int(m[1]) < len(values) else m[0],
                  row[CODES.index(language())] if row else fr)
