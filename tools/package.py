"""The package for players: unzip, open dolnative.exe, choose a disc. Nothing to install, nothing of any game in it.

python package.py OUT ENGINE LAUNCHER VERSION
    OUT       the folder to make (new or empty)
    ENGINE    the folder tools/engine.py wrote
    LAUNCHER  the build folder of menu/ (-DDOLN_ROOT=.)
It takes clang-cl and lld-link from the LLVM of this PC, and the Python that runs it.
"""
import glob
import os
import re
import shutil
import subprocess
import sys

import dolnative

ROOT = dolnative.ROOT
# not needed to run the tools
PYTHON_OUT = shutil.ignore_patterns("__pycache__", "test", "tests", "idlelib", "tkinter", "turtledemo", "ensurepip", "site-packages",
                                    "lib2to3", "pydoc_data", "venv", "_tkinter.pyd", "tcl*.dll", "tk*.dll", "_test*.pyd", "*.pdb")


def tracked(*folders):
    """Files of the project itself, never what else lies in its folders."""
    out = subprocess.run(["git", "ls-files", "-co", "--exclude-standard", *folders], cwd=ROOT, capture_output=True, text=True, check=True)
    return [f for f in out.stdout.splitlines() if os.path.isfile(os.path.join(ROOT, f))]


def copy(source, dest):
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    shutil.copy2(source, dest)


def private(folder):
    """Files that name a folder or a person of this PC."""
    home = os.path.basename(os.path.expanduser("~")).encode()
    marks = [b"Users\\" + home, b"Users/" + home, ROOT.encode(), ROOT.replace("\\", "/").encode()]
    marks += [os.environ["LOCALAPPDATA"].encode(), os.environ["LOCALAPPDATA"].replace("\\", "/").encode()]
    found = []
    for root, _, names in os.walk(folder):
        for n in names:
            data = open(os.path.join(root, n), "rb").read().lower()
            found += [(os.path.relpath(os.path.join(root, n), folder), m.decode()) for m in marks if m.lower() in data]
    return found


def main(out, engine, launcher, version):
    if os.path.isdir(out) and os.listdir(out):
        sys.exit(f"{out} is not empty")
    if sys.version_info < (3, 14):
        sys.exit("Python 3.14 or newer: the package's reads the .rvz discs with its compression.zstd")
    copy(os.path.join(launcher, "dolnative_menu.exe"), os.path.join(out, "dolnative.exe"))
    copy(os.path.join(launcher, "SDL3.dll"), os.path.join(out, "SDL3.dll"))
    shutil.copytree(engine, os.path.join(out, "engine"))
    # Visual C++'s redistributable DLLs, which SDL3 and Dawn need and a new Windows does not have
    redist = max(glob.glob(os.path.join(dolnative.visual_studio(), "VC", "Redist", "MSVC", "*", "x64", "*.CRT")))
    for folder in [out] + glob.glob(os.path.join(out, "engine", "*")):
        for f in ("vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_atomic_wait.dll"):
            copy(os.path.join(redist, f), os.path.join(folder, f))
    with open(os.path.join(out, "version.txt"), "w") as f:
        f.write(version)
    for f in tracked("tools", "runtime"):
        if not f.endswith((".ps1", ".xlsx")) and os.path.basename(f) not in ("package.py",):
            copy(os.path.join(ROOT, f), os.path.join(out, f))
    shutil.copytree(os.path.join(ROOT, "extern", "aurora", "include"), os.path.join(out, "extern", "aurora", "include"))
    llvm = dolnative.llvm_bin()
    for f in ("clang-cl.exe", "lld-link.exe"):
        copy(os.path.join(llvm, f), os.path.join(out, "llvm", "bin", f))
    headers = max(glob.glob(os.path.join(llvm, "..", "lib", "clang", "*", "include")))
    kept = shutil.ignore_patterns("cuda*", "openmp*", "opencl*", "hlsl*", "ppc*", "arm*", "riscv*", "sifive*", "llvm_*", "openacc*", "orc", "sanitizer",
                                  "profile", "fuzzer", "xray", "*wasm*", "*hexagon*", "hvx*", "s390*", "altivec*", "vec*", "velintrin*", "lasx*", "lsx*", "msa*",
                                  "amdgpu*", "nvptx*", "spirv*", "andes*", "*sve*", "*sme*", "*neon*")
    shutil.copytree(headers, os.path.join(out, "llvm", "lib", "clang", os.path.basename(os.path.dirname(headers)), "include"), ignore=kept)
    home = sys.base_prefix
    for f in ["python.exe", "LICENSE.txt"] + [os.path.basename(p) for p in glob.glob(os.path.join(home, "*.dll"))]:
        copy(os.path.join(home, f), os.path.join(out, "python", f))
    for d in ("Lib", "DLLs"):
        shutil.copytree(os.path.join(home, d), os.path.join(out, "python", d), ignore=PYTHON_OUT)
    for f in glob.glob(os.path.join(ROOT, "docs", "paquet", "*")):
        copy(f, os.path.join(out, os.path.basename(f)))
    named = private(out)
    if named:
        sys.exit("this PC is named in:\n" + "\n".join(f"  {f}: {m}" for f, m in named[:40]))
    size = sum(os.path.getsize(os.path.join(r, n)) for r, _, ns in os.walk(out) for n in ns)
    print(f"{out}: {size >> 20} MB")


if __name__ == "__main__":
    if len(sys.argv) != 5 or not re.fullmatch(r"[\w.\-]+", sys.argv[4]):
        sys.exit(__doc__)
    main(*map(os.path.abspath, sys.argv[1:4]), sys.argv[4])
