"""Function lists of the games already worked on, shipped with dolnative (tools/names/<ID>-<DOL hash>.txt.xz).

What functions a game's program is cut into, and their names, depend on the PC: other games translated there, a decomp,
Dolphin's signatures. Without them a game that works on one PC stops at boot on another. These files give every PC the
same translation of the same disc: addresses, sizes and names only, nothing of the game's code. Another version of the
game (another hash) goes the long way.

Usage: python known_names.py collect <games folder>             writes tools/names from the games built here
       python known_names.py config <config.yml> <ID-DOL hash>  the same for a game translated with its decomp: the config
                                                                and the symbols and sections of its RELs (CC0 decomps)
"""
import glob
import lzma
import os
import re
import shutil
import sys
import tarfile

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "names")


def unpack_list(packed, symbols):
    with lzma.open(packed) as f, open(symbols, "wb") as out:
        shutil.copyfileobj(f, out)


def pack_config(config, key):
    """What recomp.py and static_dl.py read of a decomp: the files its config names, at their places."""
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(config))))
    named = sorted(set(re.findall(r"^\s*(?:-\s*)?(?:symbols|splits):\s*(\S+)", open(config, encoding="utf-8").read(), re.M)))
    with tarfile.open(os.path.join(HERE, key + ".config.tar.xz"), "w:xz") as tar:
        for f in [os.path.relpath(config, root).replace("\\", "/")] + named:
            info = tarfile.TarInfo(f)  # no date, no owner: the same file on every PC
            info.size = os.path.getsize(os.path.join(root, f))
            with open(os.path.join(root, f), "rb") as data:
                tar.addfile(info, data)


def unpack_config(packed, folder):
    """(config.yml, symbols of the main program) of a packed config."""
    with tarfile.open(packed) as tar:
        config = os.path.join(folder, tar.getnames()[0])
        tar.extractall(folder, filter="data")
    symbols = re.search(r"^symbols: (\S+)", open(config, encoding="utf-8").read(), re.M)[1]
    return config, os.path.join(folder, symbols)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "collect":
        os.makedirs(HERE, exist_ok=True)
        for path in sorted(p for g in "GP" for p in glob.glob(os.path.join(sys.argv[2], g + "*", "symbols.txt"))):
            key = os.path.basename(os.path.dirname(path))
            if not os.path.exists(os.path.join(HERE, key + ".config.tar.xz")):
                with open(path, "rb") as f, lzma.open(os.path.join(HERE, key + ".txt.xz"), "wb") as out:
                    shutil.copyfileobj(f, out)
    elif len(sys.argv) == 4 and sys.argv[1] == "config":
        pack_config(sys.argv[2], sys.argv[3])
    else:
        sys.exit(__doc__)
