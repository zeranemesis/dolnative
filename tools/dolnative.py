"""Run a GameCube game natively: python tools/dolnative.py game.iso --decomp <decomp checkout> [--no-run]
Without a disc: the game menu (menu/), built then opened.

First run: reads the DOL and RELs from the disc, translates them to C, compiles them with the runtime into
an executable kept in %LOCALAPPDATA%\\dolnative\\games\\<game id>-<DOL hash>. Later runs start it at once.
The decomp provides function names and boundaries (symbols.txt, config.yml); its version is chosen by the
DOL's SHA-1 against config/*/build.sha1.
"""
import argparse
import glob
import hashlib
import lzma
import mmap
import os
import re
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ENGINE, VERSION = os.path.join(ROOT, "engine"), os.path.join(ROOT, "version.txt")
PACKAGED = os.path.isdir(ENGINE)  # the package for players: the engine and the compiler come with it (tools/package.py)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import disc  # noqa: E402
import pc  # noqa: E402
import port_symbols  # noqa: E402
from texts import T  # noqa: E402


def find_config(decomp, dol_sha1, iso):
    """The decomp config whose build.sha1 lists this exact main.dol; of several (MP4's three European revisions differ by
    a few modules only), the one with the most modules identical to the disc's."""
    found = []
    for sha_file in sorted(glob.glob(os.path.join(decomp, "config", "*", "build.sha1"))):
        for line in open(sha_file, encoding="utf-8"):
            parts = line.split()
            if len(parts) == 2 and parts[0].lower() == dol_sha1 and parts[1].endswith(".dol"):
                found.append(os.path.dirname(sha_file))
                break
    if len(found) < 2:
        return found[0] if found else None
    files = disc.list_files(iso)
    on_disc = {hashlib.sha1(disc.read_file(iso, f, files)).hexdigest() for f in files if f.lower().endswith(".rel")}

    def same(config_dir):
        with open(os.path.join(config_dir, "config.yml"), encoding="utf-8") as f:
            return sum(h.lower() in on_disc for h in re.findall(r"^\s*hash: (\w+)", f.read(), re.M))
    return max(found, key=same)


def named_symbols(decomp, config_dir, game):
    """The config's symbols.txt, or, when its functions are mostly unnamed (a version not yet worked on), a copy
    named from the best-named other version of the same decomp whose DOL is in orig/<version>/sys."""
    symbols = os.path.join(config_dir, "symbols.txt")
    if not os.path.exists(symbols):  # a revision with the program of another: its config.yml names that one's
        with open(os.path.join(config_dir, "config.yml"), encoding="utf-8") as f:
            symbols = os.path.join(decomp, re.search(r"^symbols: (\S+)", f.read(), re.M)[1])
    def unnamed(path):
        names = [l.split(" ", 1)[0] for l in open(path, encoding="utf-8") if "type:function" in l]
        return sum(1 for n in names if port_symbols.UNNAMED.match(n)) / max(len(names), 1)
    if unnamed(symbols) < 0.5:
        return symbols
    refs = [(unnamed(s), os.path.dirname(s)) for s in glob.glob(os.path.join(decomp, "config", "*", "symbols.txt"))
            if os.path.dirname(s) != config_dir]
    refs = [(u, d) for u, d in refs if u < 0.5 and os.path.exists(os.path.join(decomp, "orig", os.path.basename(d), "sys", "main.dol"))]
    if not refs:
        return symbols
    ref = min(refs)[1]
    ported = os.path.join(game, "symbols.txt")
    step(f"names from {os.path.basename(ref)}", [sys.executable, os.path.join(ROOT, "tools", "port_symbols.py"),
         os.path.join(decomp, "orig", os.path.basename(ref), "sys", "main.dol"), os.path.join(ref, "symbols.txt"),
         os.path.join(game, "main.dol"), symbols, ported])
    return ported


def best_named_config(decomp):
    """The config of the decomp whose functions are best named (fewest unnamed), if most are named."""
    def unnamed(path):
        names = [l.split(" ", 1)[0] for l in open(path, encoding="utf-8") if "type:function" in l]
        return sum(1 for n in names if port_symbols.UNNAMED.match(n)) / max(len(names), 1)
    refs = [(unnamed(s), os.path.dirname(s)) for s in glob.glob(os.path.join(decomp, "config", "*", "symbols.txt"))]
    refs = [r for r in refs if r[0] < 0.5]
    return min(refs)[1] if refs else None


def visual_studio():
    """The newest Visual Studio with the C++ x64 tools: any edition, Build Tools and previews included."""
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio",
                           "Installer", "vswhere.exe")
    vs = ""
    if os.path.exists(vswhere):
        vs = subprocess.run([vswhere, "-latest", "-prerelease", "-products", "*", "-requires",
                             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                            capture_output=True, text=True).stdout.strip()
    if not vs:
        sys.exit("Visual Studio not found: install Visual Studio or its Build Tools with the workload "
                 "\"Desktop development with C++\" (MSVC x64 tools and the Windows SDK)")
    return vs


def llvm_bin(vs=None):
    """The folder of clang-cl: on PATH, LLVM's installer folder, or the one Visual Studio ships (C++ Clang tools)."""
    if PACKAGED:
        return os.path.join(ROOT, "llvm", "bin")
    found = shutil.which("clang-cl")
    if found:
        return os.path.dirname(found)
    for d in [os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "LLVM", "bin")] + \
             ([os.path.join(vs, "VC", "Tools", "Llvm", "x64", "bin")] if vs else []):
        if os.path.exists(os.path.join(d, "clang-cl.exe")):
            return d
    return None


def msvc_env():
    """The environment vcvars64.bat sets up (Windows SDK headers and libraries), plus LLVM on PATH."""
    env = dict(os.environ)
    if env.get("VSCMD_ARG_TGT_ARCH") == "x64" and env.get("INCLUDE") and shutil.which("clang-cl"):
        return env  # already in that environment (several games built from one process)
    vs = visual_studio()
    installer = os.path.join(os.environ.get("ProgramFiles(x86)", ""), "Microsoft Visual Studio", "Installer")
    env["PATH"] = installer + os.pathsep + env["PATH"]  # vcvars64 calls vswhere itself
    vcvars = os.path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")
    out = subprocess.run(f'cmd /c ""{vcvars}" >nul && set"', capture_output=True, text=True, env=env,
                         check=True).stdout
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            env[k] = v
    llvm = llvm_bin(vs)
    if not llvm:
        sys.exit("clang-cl not found: install LLVM (https://github.com/llvm/llvm-project/releases) or the "
                 "\"C++ Clang tools for Windows\" of Visual Studio")
    env["PATH"] = llvm + os.pathsep + env["PATH"]
    return env


def install(f, folder, name=None):
    """Copies a built file into the game's folder, even while the game is running: Windows lets a file in use be renamed,
    not overwritten."""
    to = os.path.join(folder, name or os.path.basename(f))
    for old in glob.glob(to + ".old*"):
        try:
            os.remove(old)
        except OSError:
            pass  # still running
    shutil.copy2(f, to + ".part")  # whole or nothing: a full disk left half a program, kept as built
    for wait in (0, 0, 1, 2, 4, 8):  # in use: set aside; then an antivirus may be reading the new file
        time.sleep(wait)
        try:
            return os.replace(to + ".part", to)
        except PermissionError:
            if os.path.exists(to):
                os.replace(to, f"{to}.old{time.time_ns()}")
    os.replace(to + ".part", to)


def dependencies_stamp():
    """What decides the libraries CMake downloads (FetchContent): while it does not change, the ones in the build
    folder are the right ones, and checking them again took 13 s per game, and an Internet connection."""
    h = hashlib.sha1()
    files = [os.path.join(ROOT, "CMakeLists.txt"), os.path.join(ROOT, "patches", "aurora.patch")]
    files += sorted(glob.glob(os.path.join(ROOT, "extern", "aurora", "**", "CMakeLists.txt"), recursive=True))
    files += sorted(glob.glob(os.path.join(ROOT, "extern", "aurora", "**", "*.cmake"), recursive=True))
    for f in files:
        with open(f, "rb") as g:
            h.update(g.read())
    return h.hexdigest()


def lock_builds(path):
    """One build at a time in the shared engine folder: a second launch (menu, two windows) waits its turn
    instead of breaking the first one's CMake files. Released by unlock_builds, or when the process ends."""
    import msvcrt
    f = open(path, "a+b")
    said = False
    # a whole collection being built (DOLN_BATCH=1) lets a game someone is waiting for go first
    batch, asked = os.environ.get("DOLN_BATCH") == "1", path + ".first"
    if not batch:
        open(asked, "w").close()
    while True:
        try:
            if batch and os.path.exists(asked) and time.time() - os.path.getmtime(asked) < 1800:
                raise OSError
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
            if not batch and os.path.exists(asked):
                os.remove(asked)
            return f
        except OSError:
            if not said:
                print("another game is compiling: waiting for it", flush=True)
                said = True
            time.sleep(2)


def unlock_builds(f):
    import msvcrt
    f.seek(0)
    msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)
    f.close()


DISC_EXTS = (".iso", ".gcm", ".rvz", ".wia", ".gcz")


def fail(reason):
    """Stops with a reason the player can do something about: the launcher shows it as it is (menu.cpp)."""
    sys.exit("erreur\t" + reason)


def disc_name(path):
    """What the plain disc made from this file is called in the cache; menu.cpp, converted(), finds it by that name."""
    path = os.path.abspath(path)
    stem = os.path.splitext(os.path.basename(path))[0]
    # the console's loaders name them all "game", each in the folder of its game
    return f"{os.path.basename(os.path.dirname(path))} {stem}" if stem.lower() in ("game", "disc2") else stem


def need(size):
    """Stops before a disc is written that the disk has no room for."""
    import mods
    try:
        mods.room(size)
    except ValueError as e:
        fail(str(e))


def unpack(path, cache):
    """The disc image inside a .zip or .7z, extracted once into the cache (the archive is left as it is)."""
    out = os.path.join(cache, "discs")
    os.makedirs(out, exist_ok=True)

    def dest_of(name):  # after the archive: two of them may both hold a "game.iso"
        ext = os.path.splitext(name)[1].lower()
        return os.path.join(out, disc_name(path) + (".iso" if ext == ".gcm" else ext))

    if path.lower().endswith(".zip"):
        import zipfile
        with zipfile.ZipFile(path) as z:
            names = [n for n in z.namelist() if n.lower().endswith(DISC_EXTS)]
            if not names:
                fail(T("Aucune image de disque GameCube dans cette archive."))
            dest = dest_of(names[0])
            if not os.path.exists(dest):
                need(z.getinfo(names[0]).file_size)
                print(f"extracting {names[0]}...", flush=True)
                with z.open(names[0]) as src, open(dest + ".part", "wb") as dst:
                    shutil.copyfileobj(src, dst, 1 << 22)
                os.replace(dest + ".part", dest)
            return dest
    seven = shutil.which("7z") or os.path.join(os.environ.get("ProgramFiles", ""), "7-Zip", "7z.exe")
    if not os.path.exists(seven):
        fail(T("Il faut 7-Zip (7-zip.org) pour ouvrir une archive .7z. Installez-le, ou extrayez vous-même le disque, puis réessayez."))
    listing = subprocess.run([seven, "l", "-slt", "-sccUTF-8", path], capture_output=True, encoding="utf-8", errors="replace",
                             check=True).stdout
    names = [l[7:] for l in listing.splitlines() if l.startswith("Path = ") and l.lower().endswith(DISC_EXTS)]
    if not names:
        fail(T("Aucune image de disque GameCube dans cette archive."))
    dest = dest_of(names[0])
    if not os.path.exists(dest):
        need(1459978240)
        step(f"extracting {names[0]}", [seven, "e", "-y", f"-o{dest}.part", path, names[0]])
        os.replace(os.path.join(dest + ".part", os.path.basename(names[0])), dest)  # not there half written if it is stopped
        os.rmdir(dest + ".part")
    return dest


def compile_jobs():
    """How many files are compiled at once: about 1 GB of memory each, and never more than the processor's threads."""
    return max(1, min(pc.processors(), pc.memory()[0] >> 30))


def dolphin_tool():
    return os.environ.get("DOLPHINTOOL") or shutil.which("DolphinTool") or next(iter(
        glob.glob(os.path.join(os.environ.get("ProgramFiles", ""), "Dolphin*", "DolphinTool.exe"))), None)


def plain_iso(path, cache):
    """An ISO for a compressed disc, converted once into the cache by gcz.py or rvz.py; DolphinTool, if there is one, for
    an RVZ that this Python cannot read (before 3.14 it has no Zstandard)."""
    if path.lower().endswith((".zip", ".7z")):
        path = unpack(path, cache)
    if os.path.splitext(path)[1].lower() not in (".rvz", ".wia", ".gcz"):
        return path
    iso = os.path.join(cache, "discs", disc_name(path) + ".iso")
    if os.path.exists(iso) and os.path.getmtime(iso) >= os.path.getmtime(path):
        return iso
    import rvz
    try:
        own = "gcz.py" if path.lower().endswith(".gcz") else "rvz.py" if rvz.readable(path) else None
    except ValueError as e:
        sys.exit(str(e))
    if own:
        os.makedirs(os.path.dirname(iso), exist_ok=True)
        need(1459978240)
        step("disc conversion", [sys.executable, os.path.join(ROOT, "tools", own), path, iso + ".part"])
        os.replace(iso + ".part", iso)
        return iso
    tool = dolphin_tool()
    if not tool:
        fail(T("Cette image de disque est compressée ({0}). Utilisez une image .iso, ou installez Dolphin (dolphin-emu.org), qui sait la convertir, puis réessayez.",
               os.path.splitext(path)[1]))
    os.makedirs(os.path.dirname(iso), exist_ok=True)
    need(1459978240)
    step("disc conversion", [tool, "convert", "-i", path, "-o", iso + ".part", "-f", "iso"])
    os.replace(iso + ".part", iso)
    return iso


def step(title, cmd, env=None, log=None, crashed=None, cache=None):
    """crashed: what the log says of a tool that crashed; the command is then run again (a build goes on where it was),
    without the linker's cache: the crash may have left a file of it cut short"""
    import engine
    t = time.time()
    print(f"{title}...", flush=True)
    for last in ((True,) if not crashed else (False,) * (engine.TRIES - 1) + (True,)):
        start = os.path.getsize(log) if log and os.path.exists(log) else 0
        with open(log, "a", encoding="utf-8") if log else open(os.devnull, "w") as out:
            r = subprocess.run(cmd, env=env, stdout=out, stderr=subprocess.STDOUT)
        if last or not r.returncode:
            break
        with open(log, "rb") as said:
            said.seek(start)
            if not crashed.search(said.read().decode("utf-8", "replace")):
                break
        if cache:
            shutil.rmtree(cache, ignore_errors=True)
    if r.returncode:
        free = shutil.disk_usage(os.environ["LOCALAPPDATA"]).free >> 20
        sys.exit(f"{title} failed (exit {r.returncode})" + (f": see {log}" if log else "")
                 + (f"; only {free} MB free on the disk of {os.environ['LOCALAPPDATA']}: make room (3 GB)" if free < 3072 else ""))
    print(f"{title}: {time.time() - t:.0f} s", flush=True)


def host_cpu_profile():
    if os.environ.get("DOLN_CPU") in ("sse2", "avx2", "avx512"):  # a game for an older processor than this one, to test it
        return os.environ["DOLN_CPU"]
    # Use the same feature requirements as direct CMake builds. Older caches required AVX2 + FMA.
    llvm = llvm_bin()
    if not llvm:  # msvc_env() then compiles with the one Visual Studio ships: the same one answers here
        try:
            llvm = llvm_bin(visual_studio())
        except SystemExit:
            pass  # no compiler left on this PC: a game already built for sse2 still starts
    compiler = llvm and os.path.join(llvm, "clang-cl.exe")
    if not compiler:
        return None
    try:
        result = subprocess.run([compiler, "--driver-mode=gcc", "-march=native", "-E", "-P",
                                 os.path.join(ROOT, "tools", "cpu_profile.c")], capture_output=True, text=True)
    except OSError:
        return None
    profile = result.stdout.strip()
    return profile if result.returncode == 0 and profile in ("sse2", "avx2", "avx512") else None


def game_creation_flags():
    # Only the game is prioritized. Keep compilation and shader preparation
    # at their existing priority, and leave the rest of Windows untouched.
    priority = os.environ.get("DOLN_GAME_PRIORITY", "above_normal")
    if os.name == "nt" and priority == "above_normal":
        return subprocess.ABOVE_NORMAL_PRIORITY_CLASS
    return 0


def shaders_mark(game):
    # what is compiled for one graphics interface is of no use to another
    backend = os.environ.get("DOLN_BACKEND", "d3d12")
    return os.path.join(game, "shaders.done" if backend == "d3d12" else f"shaders-{backend}.done")


def shaders_prepared(game, exe, seed):
    # A previous build's cache may require a long recompilation. Only wait
    # automatically when this executable has finished its preparation pass.
    done = shaders_mark(game)
    try:
        return os.path.getmtime(done) >= max(os.path.getmtime(exe), os.path.getmtime(seed))
    except OSError:
        return False


def supports(exe, marker):
    # The generated executables can be hundreds of MB. Search their mapped contents in place.
    with open(exe, "rb") as binary, mmap.mmap(binary.fileno(), 0, access=mmap.ACCESS_READ) as image:
        return image.find(marker.encode("ascii")) >= 0 or image.find(marker.encode("utf-16-le")) >= 0


def unfinished(folder):
    """A module the game made (runtime/rel.c) whose translation was stopped: newer than the game compiled."""
    built, rels = os.path.join(folder, "game.dll" if PACKAGED else "dolnative.exe"), os.path.join(folder, "rels")
    return os.path.exists(built) and os.path.isdir(rels) and any(
        os.path.getmtime(os.path.join(rels, n)) > os.path.getmtime(built) for n in os.listdir(rels))


def whole(folder, cpu):
    """A program prepared to its end, by this version of dolnative and for this processor."""
    said, profile = os.path.join(folder, "version.txt"), os.path.join(folder, "cpu-profile.txt")
    if PACKAGED and not (os.path.exists(profile) and open(profile).read().strip() == cpu):
        return False
    return os.path.exists(os.path.join(folder, "dolnative.exe")) and not unfinished(folder) and (
        not PACKAGED or os.path.exists(said) and open(said).read() == open(VERSION).read())


def other_programs(iso, dol):
    """{place on the disc: name} of the programs this one hands over to: the .dol and .tgc of the disc it names. "%s.dol"
    in it: a name made while playing (Call of Duty 2 has a program for each mission), so any of the disc's."""
    files, text = disc.list_files(iso), dol.upper()
    made = tuple(end for end in (".dol", ".tgc") if b"%S" + end.upper().encode() in text)
    return {at: name for name, (at, size) in files.items()
            if name.lower().endswith((".dol", ".tgc")) and (name.lower().endswith(made) or os.path.basename(name).upper().encode() in text)}


def program_dol(iso, at):
    """The code of the program at this place: a DOL, or the one of a TGC (a disc in a file)."""
    with open(iso, "rb") as f:
        f.seek(at)
        head = f.read(0x38)
        if head[:4] == b"\xae\x0f\x38\xa2":
            at += int.from_bytes(head[0x1C:0x20], "big")
            f.seek(at)
        else:
            f.seek(at)
        head = f.read(0x100)
        word = lambda i: int.from_bytes(head[i:i + 4], "big")  # noqa: E731
        f.seek(at)
        return f.read(max(word(4 * i) + word(0x90 + 4 * i) for i in range(18)))


def build_here(build, gen, cpu, env, log):
    """The game and the runtime, compiled in this folder."""
    import engine
    stamp, stamp_file = dependencies_stamp(), os.path.join(build, "dependencies.stamp")
    have_libs = os.path.exists(stamp_file) and open(stamp_file, errors="replace").read() == stamp
    # twice in a new folder: CMake (4.4) writes the paths of its first build file with \ and those of the next ones with /,
    # and the second game then compiled the whole engine again
    for libs in (have_libs,) if os.path.exists(os.path.join(build, "build.ninja")) else (have_libs, True):
        step("configuration", ["cmake", f"-DFETCHCONTENT_FULLY_DISCONNECTED={'ON' if libs else 'OFF'}", "-S", ROOT, "-B", build, "-G", "Ninja",
                               "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl",
                               "-DDOLN_TRAIN=OFF", "-DDOLN_PROFILE=", "-DDOLN_FAST_FLUSH=OFF", f"-DGEN_DIR={gen}", f"-DDOLN_CPU={cpu}"],
             env=env, log=log)
    if not have_libs:
        with open(stamp_file, "w") as f:
            f.write(stamp)
    with engine.whole_cache(os.path.join(build, "ltocache")):
        step("compilation", ["cmake", "--build", build], env=env, log=log, crashed=engine.CRASHED, cache=os.path.join(build, "ltocache"))


def is_main(name, code, dol):
    """Whether this program of the disc is the main one again (Call of Duty 2's: a .dol file with the same code): the main
    one's folder serves for it. Not inside a TGC, that has files of its own."""
    return name.lower().endswith(".dol") and code == dol


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso", nargs="?", help="the disc (.iso, .gcm, .rvz, .zip...); none: the game menu")
    ap.add_argument("--decomp", help="decomp-toolkit checkout of this game (symbols); without one the functions are "
                    "found in the DOL and named from the games built before with a decomp")
    ap.add_argument("--reuse-shaders", action="store_true", help="copy existing graphic caches into a timed benchmark")
    ap.add_argument("--wait-shaders", action="store_true", help="finish known shader pipelines before starting the game")
    ap.add_argument("--benchmark", metavar="DIR", help="record native frame and audio timings in a new directory")
    ap.add_argument("--benchmark-seconds", type=int, help="request a clean exit after this many seconds in an isolated benchmark")
    ap.add_argument("--no-run", action="store_true")
    ap.add_argument("--shaders", action="store_true", help="prepare the game and compile its known shaders, without running it")
    ap.add_argument("--program", metavar="NAME", help="another program of the disc (a .dol or .tgc file) instead of its own")
    ap.add_argument("--all-programs", action="store_true", help="prepare now every program of the disc (Call of Duty 2: one for each "
                    "mission), instead of each when the game first comes to it")
    build_options = ap.add_mutually_exclusive_group()
    build_options.add_argument("--relink", action="store_true", help="rebuild native code using the existing translation")
    build_options.add_argument("--rebuild", action="store_true", help="translate and compile again")
    build_options.add_argument("--translate-only", action="store_true", help="translate again without compiling (then --relink): "
                               "a translation needs one core and none of the shared build folder")
    ap.add_argument("--names-only", metavar="FILE", help="name the game's functions into FILE and stop: nothing is built")
    ap.add_argument("--trace", help="debugging: regex of functions that print a line when called")
    args = ap.parse_args()
    os.environ.pop("DOLN_TGC", None)  # another program's, when this one prepares what comes after it
    asked = args.rebuild and not os.environ.pop("DOLN_NEW_MODULE", None)  # by the player: every program of the disc
    if args.reuse_shaders and not args.benchmark_seconds:
        ap.error("--reuse-shaders requires --benchmark-seconds")
    if args.wait_shaders and (not args.iso or args.shaders or args.no_run):
        ap.error("--wait-shaders requires a disc and a normal game launch")
    if args.benchmark_seconds is not None and (not args.benchmark or args.benchmark_seconds < 1):
        ap.error("--benchmark-seconds requires --benchmark and a positive duration")
    if args.benchmark and (not args.iso or args.shaders or args.no_run):
        ap.error("--benchmark requires a disc and a normal game launch")

    cache = os.path.join(os.environ["LOCALAPPDATA"], "dolnative")
    if not args.iso:  # the menu: built (incrementally), then opened apart from this console
        build, env = os.path.join(cache, "build-menu"), msvc_env()
        step("menu configuration", ["cmake", "-S", os.path.join(ROOT, "menu"), "-B", build, "-G", "Ninja",
                                    "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_CXX_COMPILER=clang-cl"], env=env)
        step("menu compilation", ["cmake", "--build", build], env=env)
        subprocess.Popen([os.path.join(build, "dolnative_menu.exe")], cwd=build, close_fds=True,
                         env=dict(os.environ, DOLN_PYTHON=sys.executable))  # the menu runs the tools with this Python
        return
    args.iso = plain_iso(os.path.abspath(args.iso), cache)
    print(f"disc: {args.iso}", flush=True)
    dol = disc.dol_bytes(args.iso)
    programs = other_programs(args.iso, dol)
    if args.program:
        at = next((a for a, name in programs.items() if os.path.basename(name).lower() == args.program.lower()), None)
        if at is None:
            sys.exit(f"no program {args.program} on this disc: {', '.join(map(os.path.basename, programs.values())) or 'none'}")
        dol = program_dol(args.iso, at)
        if programs[at].lower().endswith(".tgc"):  # its files, for the tools below (disc.py)
            os.environ["DOLN_TGC"] = f"{at:x}"
    sha1 = hashlib.sha1(dol).hexdigest()
    with open(args.iso, "rb") as f:
        game_id = f.read(6).decode("ascii", "replace")
    config_dir = find_config(args.decomp, sha1, args.iso) if args.decomp else None
    if args.decomp and not config_dir:
        print(f"no config in {args.decomp}/config lists this main.dol (SHA-1 {sha1}): working without the decomp")

    import mods
    made = mods.patched(args.iso)  # a disc made by a patch: its own folder even with the original's ID and code
    game = os.path.join(cache, "games", f"{made['key']}~{sha1[:12]}" if made else f"{game_id}-{sha1[:12]}")
    if args.program:  # not "ID-...": that one is the disc's own
        game = os.path.join(cache, "games", f"{made['key'] if made else game_id}.program-{sha1[:12]}")
    exe = os.path.join(game, "dolnative.exe")
    cpu = host_cpu_profile()
    if PACKAGED:
        cpu = "avx2" if cpu == "avx512" else cpu
        said = os.path.join(game, "version.txt")  # prepared by another version of dolnative: again, with this one
        if os.path.exists(exe) and not (os.path.exists(said) and open(said).read() == open(VERSION).read()):
            args.rebuild = True
    profile_file = os.path.join(game, "cpu-profile.txt")
    cached_cpu = "avx2"
    if os.path.isfile(profile_file):
        with open(profile_file, encoding="ascii") as f:
            cached_cpu = f.read().strip()
    cpu = cpu or (cached_cpu if os.path.exists(exe) else "sse2")  # not known: a game ready stays as it is
    if not (args.relink or args.translate_only) and unfinished(game):
        args.rebuild = True
    translate = (args.rebuild or args.translate_only or args.names_only
                 or not os.path.exists(exe) and not (args.relink and os.path.isfile(os.path.join(game, "gen", "table.c"))))
    if not translate and (args.relink or cached_cpu != cpu):
        if cached_cpu != cpu:
            print(f"CPU profile changed from {cached_cpu} to {cpu}", flush=True)
        # Reuse the most recent translation, including the legacy gen2 cache.
        translations = [os.path.join(game, name) for name in ("gen", "gen2")
                        if os.path.isfile(os.path.join(game, name, "table.c"))]
        if translations:
            gen = max(translations, key=lambda d: os.path.getmtime(os.path.join(d, "table.c")))
        else:
            translate = True
    log = os.path.join(game, "build.log")
    if translate:
        os.makedirs(game, exist_ok=True)
        if PACKAGED and not args.names_only:
            need(1 << 30)  # its C, its objects and the game: 742 MB for the largest one seen
        open(log, "w").close()
        with open(os.path.join(game, "main.dol"), "wb") as f:
            f.write(dol)
        refs = os.path.join(cache, "refs.txt")  # "dol|symbols" of games translated with a decomp
        packed = os.path.join(ROOT, "tools", "names", f"{game_id}-{sha1[:12]}.config.tar.xz")
        if not config_dir and not args.program and os.path.exists(packed) and os.environ.get("DOLN_KNOWN_NAMES") != "0":
            import known_names
            config, symbols = known_names.unpack_config(packed, os.path.join(game, "decomp"))
            config_dir = os.path.dirname(config)
        elif config_dir:
            symbols = named_symbols(args.decomp, config_dir, game)
            line = f"{os.path.join(game, 'main.dol')}|{symbols}"
            known = open(refs, encoding="utf-8").read().splitlines() if os.path.exists(refs) else []
            if line not in known:
                with open(refs, "a", encoding="utf-8") as f:
                    f.write(line + "\n")
        else:
            symbols = args.names_only or os.path.join(game, "symbols.txt")
            # names aligned beforehand on another build of the game (tools/align_names.py: MKDD from the
            # MarioClub build) name nearly everything: kept, discovery would replace them with far fewer
            aligned = os.path.join(game, "symbols.aligned.txt")
            # a disc already worked on: its function list comes with dolnative, the same on every PC (DOLN_KNOWN_NAMES=0
            # finds it again from the references of this one)
            # (by the program alone: the European Crash Nitro Kart holds the American one's)
            lists = sorted(glob.glob(os.path.join(ROOT, "tools", "names", f"*-{sha1[:12]}.txt.xz")))
            known = next(iter(lists), None) if os.environ.get("DOLN_KNOWN_NAMES") != "0" else None
            if os.path.exists(aligned):
                shutil.copyfile(aligned, symbols)
            elif known:
                import known_names
                known_names.unpack_list(known, symbols)
            else:
                step("function discovery", [sys.executable, os.path.join(ROOT, "tools", "discover.py"),
                                            os.path.join(game, "main.dol"), symbols], log=log)
                for ref in open(refs, encoding="utf-8").read().splitlines() if os.path.exists(refs) else []:
                    ref_dol, ref_symbols = ref.split("|")
                    if os.path.exists(ref_dol) and os.path.exists(ref_symbols):
                        step(f"names from {os.path.basename(os.path.dirname(ref_dol))}",
                             [sys.executable, os.path.join(ROOT, "tools", "port_symbols.py"), ref_dol, ref_symbols,
                              os.path.join(game, "main.dol"), symbols, symbols], log=log)

                # then the SDK and common libraries from Dolphin's signature database, if Dolphin is installed
                # next to DolphinTool, or in any Dolphin install (older ones have no DolphinTool)
                dsy = os.environ.get("DOLPHIN_SIGNATURES") or next(iter(glob.glob(os.path.join(
                    os.path.dirname(dolphin_tool() or ""), "Sys", "totaldb.dsy")) + glob.glob(os.path.join(
                    os.environ.get("ProgramFiles", ""), "Dolphin*", "Sys", "totaldb.dsy"))), None)
                if dsy and os.path.exists(dsy):
                    step("names from Dolphin's signatures", [sys.executable, os.path.join(ROOT, "tools", "dsy_names.py"),
                         dsy, os.path.join(game, "main.dol"), symbols, symbols], log=log)
                # the lists shipped with dolnative hold no code, but the sizes of a library's functions, one after the
                # other, tell it as well: a disc nobody worked on starts on a PC where nothing else was translated
                step("names from the lists", [sys.executable, os.path.join(ROOT, "tools", "size_names.py"), "--dol",
                     os.path.join(game, "main.dol"), symbols, symbols], log=log)
                # last, what the remaining ones call (SDK functions changed between versions keep their calls)
                pairs = [p for ref in (open(refs, encoding="utf-8").read().splitlines() if os.path.exists(refs) else [])
                         for p in ref.split("|") if os.path.exists(ref.split("|")[0]) and os.path.exists(ref.split("|")[1])
                         # never its own earlier names: a wrong one would come back at each build
                         and os.path.abspath(ref.split("|")[0]) != os.path.abspath(os.path.join(game, "main.dol"))]
                gone = [ref for ref in (open(refs, encoding="utf-8").read().splitlines() if os.path.exists(refs) else [])
                        if ref.strip() and not all(os.path.exists(p) for p in ref.split("|"))]
                if gone:  # without them about 200 SDK functions stay unnamed and games stop at boot
                    print(f"warning: naming references missing ({'; '.join(gone)}): names from calls skipped", flush=True)
                if pairs:
                    step("names from calls", [sys.executable, os.path.join(ROOT, "tools", "call_names.py")]
                         + (["--dsy", dsy] if dsy and os.path.exists(dsy) else [])
                         + [os.path.join(game, "main.dol"), symbols, symbols] + pairs, log=log)
                    step("names from their place", [sys.executable, os.path.join(ROOT, "tools", "order_names.py"),
                         os.path.join(game, "main.dol"), symbols, symbols] + pairs, log=log)
                # a decomp of another release of this game (MP5 PAL from the US one), its DOL not at hand: its
                # names moved onto this DOL around the ones found above (tools/shift_names.py)
                other = best_named_config(args.decomp) if args.decomp else None
                if other:
                    step(f"names from {os.path.basename(other)}", [sys.executable, os.path.join(ROOT, "tools", "shift_names.py"),
                         os.path.join(game, "main.dol"), symbols, os.path.join(other, "symbols.txt"), symbols], log=log)
                if pairs:
                    step("names from likeness", [sys.executable, os.path.join(ROOT, "tools", "like_names.py"),
                         os.path.join(game, "main.dol"), symbols, symbols] + pairs, log=log)
                    # built with SN's tools: compared again without the small data register, then what the new names tell
                    if port_symbols.uses_r13_only(port_symbols.dol_reader(dol), open(symbols, encoding="utf-8").read().splitlines()):
                        for ref_dol, ref_symbols in zip(pairs[::2], pairs[1::2]):
                            step(f"names from {os.path.basename(os.path.dirname(ref_dol))}, small data on r13",
                                 [sys.executable, os.path.join(ROOT, "tools", "port_symbols.py"), "--r13", ref_dol, ref_symbols,
                                  os.path.join(game, "main.dol"), symbols, symbols], log=log)
                        for tool in ("call_names.py", "order_names.py", "like_names.py"):
                            step(f"names again ({tool})", [sys.executable, os.path.join(ROOT, "tools", tool),
                                 os.path.join(game, "main.dol"), symbols, symbols] + pairs, log=log)
            step("OS names", [sys.executable, os.path.join(ROOT, "tools", "os_names.py"), os.path.join(game, "main.dol"),
                              symbols, symbols], log=log)
        if args.names_only:
            if os.path.abspath(symbols) != os.path.abspath(args.names_only):
                shutil.copyfile(symbols, args.names_only)
            return
        step("function list", [sys.executable, os.path.join(ROOT, "tools", "symbols_to_map.py"), symbols,
                               os.path.join(game, "main.map")], log=log)
        gen = os.path.join(game, "gen")  # kept: recomp.py rewrites only the files that change, the rest is not rebuilt
        step("translation", [sys.executable, os.path.join(ROOT, "tools", "recomp.py"), os.path.join(game, "main.dol"),
                             os.path.join(game, "main.map"), gen, "--symbols", symbols,
                             "--natives", os.path.join(ROOT, "runtime"), "--iso", args.iso,
                             "--saved-rels", os.path.join(game, "rels")]
             + (["--config", os.path.join(config_dir, "config.yml")] if config_dir else [])
             + (["--trace", args.trace] if args.trace else []), log=log)
        step("game display lists", [sys.executable, os.path.join(ROOT, "tools", "static_dl.py"), os.path.join(game, "main.dol"),
                                    symbols, os.path.join(gen, "static_dl.c"), "--iso", args.iso]
             + (["--config", os.path.join(config_dir, "config.yml")] if config_dir else []), log=log)
        step("sound routines", [sys.executable, os.path.join(ROOT, "tools", "ea_sounds.py"), args.iso,
                                os.path.join(gen, "ea_sounds.c")], log=log)
        step("model meshes", [sys.executable, os.path.join(ROOT, "tools", "j3d_meshes.py"), args.iso,
                              os.path.join(game, "meshes.bin")], log=log)
    if PACKAGED and (translate or args.relink or cached_cpu != cpu) and not args.translate_only:
        import engine
        lock = lock_builds(os.path.join(cache, "build.lock"))
        t = time.time()
        print("compilation...", flush=True)  # (a step of the launcher's list: menu.cpp, Run::line)
        built = engine.mended(os.path.join(game, "obj"), lambda: engine.compile_game(os.path.join(ENGINE, cpu), cpu, gen, game, llvm_bin(), log, compile_jobs()))
        print(f"compilation: {time.time() - t:.0f} s", flush=True)
        if built:
            install(built, game, "game.dll")
            os.remove(built)
            os.replace(os.path.join(game, "obj", "linked.txt.new"), os.path.join(game, "obj", "linked.txt"))
        else:
            os.utime(os.path.join(game, "game.dll"))  # (unfinished() goes by its date)
        parts = glob.escape(os.path.join(ENGINE, cpu))  # "Games [PC]" is a folder, not a pattern
        for f in glob.glob(os.path.join(parts, "*.exe")) + glob.glob(os.path.join(parts, "*.dll")):
            install(f, game)
        # Dawn's D3D11 finds Windows' own shader compiler next to the program only (CMakeLists.txt)
        for f in [os.path.join(os.environ["SystemRoot"], "System32", "d3dcompiler_47.dll")] + glob.glob(os.path.join(glob.escape(ROOT), "runtime", "data", "*")):
            if os.path.exists(f):
                shutil.copy2(f, game)
        shutil.copy2(os.path.join(ENGINE, cpu, "cpu-profile.txt"), game)
        shutil.copy2(VERSION, game)
        unlock_builds(lock)
        print(f"ready: {exe}")
    elif (translate or args.relink or cached_cpu != cpu) and not args.translate_only:
        import engine
        build = os.path.join(cache, "build")  # shared: Aurora and MusyX are compiled once for every game
        os.makedirs(build, exist_ok=True)
        lock = lock_builds(os.path.join(cache, "build.lock"))
        engine.mended(build, lambda: build_here(build, gen, cpu, msvc_env(), log))
        for f in glob.glob(os.path.join(build, "*.exe")) + glob.glob(os.path.join(build, "*.dll")) + glob.glob(os.path.join(build, "*.pdb")):
            install(f, game)
        for f in glob.glob(os.path.join(ROOT, "runtime", "data", "*")):  # replacement IPL fonts and their license
            shutil.copy2(f, game)
        shutil.copy2(os.path.join(build, "cpu-profile.txt"), game)
        unlock_builds(lock)
        print(f"ready: {exe}")
    if not args.program:  # the programs it hands over to, each once (two films of Zelda's share their code)
        again, done = translate or args.relink or cached_cpu != cpu, set()
        for at, name in programs.items():
            code = program_dol(args.iso, at)
            folder = os.path.join(cache, "games", f"{made['key'] if made else game_id}.program-{hashlib.sha1(code).hexdigest()[:12]}")
            if code in done or is_main(name, code, dol) or whole(folder, cpu) and not again:
                continue
            # a program not needed yet is prepared when the game first hands over to it: Call of Duty 2 has one for each of its
            # fourteen missions, each as long to compile as the game
            # (nor after an update of dolnative, for those already played: whole() says it then)
            if not args.all_programs and (PACKAGED and not asked or not os.path.exists(os.path.join(folder, "dolnative.exe"))):
                continue
            done.add(code)
            try:
                step(f"program {os.path.basename(name)}", [sys.executable, os.path.abspath(__file__), args.iso, "--no-run", "--program",
                     os.path.basename(name)] + (["--rebuild"] if args.rebuild else ["--translate-only"] if args.translate_only
                                                else ["--relink"] if args.relink else []))
            except SystemExit as e:
                if again:
                    raise
                print(e, flush=True)  # one that was missing and still fails: the disc's others play
    if args.translate_only:
        return
    # the shaders this game uses, recorded while testing it: Aurora compiles the ones it finds next to the game
    known, seed = os.path.join(ROOT, "runtime", "shaders", game_id + ".db.xz"), os.path.join(game, "initial_pipeline_cache.db")
    if made and not os.path.exists(known):
        known = os.path.join(ROOT, "runtime", "shaders", made["base"] + ".db.xz")
    if os.path.exists(known) and (not os.path.exists(seed) or os.path.getmtime(seed) < os.path.getmtime(known)):
        with lzma.open(known) as src, open(seed + ".part", "wb") as dst:
            shutil.copyfileobj(src, dst)
        os.replace(seed + ".part", seed)
    if args.shaders:
        if not supports(exe, "DOLN_SHADERS"):  # older executables would start the game
            sys.exit("this game was built before --shaders: --rebuild it")
        # Keep the game's own pipeline descriptions, including those learned
        # on previous runs. Isolated profiles must never update a local seed.
        if ("DOLN_USER_DIR" not in os.environ and os.environ.get("APPDATA")
                and game_id.isascii() and game_id.isalnum()):
            import sqlite3
            from shader_seeds import merge_seed
            cache_db = os.path.join(mods.user_dir(made) if made else os.path.join(os.environ["APPDATA"], "dolnative", "shaders", game_id),
                                    "pipeline_cache.db")
            try:
                merge_seed(seed, [cache_db])
            except (OSError, sqlite3.Error, ValueError) as error:
                print(f"keeping existing shader seed: {error}", file=sys.stderr)
        shaders_env = dict(os.environ, DOLN_SHADERS="1")
        # no game is running: a compiler per core (half of them while playing), at the low priority
        shaders_env.setdefault("AURORA_PIPELINE_THREADS", str(max(1, min(pc.processors(), 8))))
        if made and "DOLN_USER_DIR" not in shaders_env:
            os.makedirs(mods.user_dir(made), exist_ok=True)
            shaders_env["DOLN_USER_DIR"] = mods.user_dir(made)
        code = subprocess.run([exe, os.path.abspath(args.iso)], cwd=game, env=shaders_env).returncode
        if code == 0:
            open(shaders_mark(game), "w").close()
        sys.exit(code)
    if not args.no_run:
        env = mods.prepare(game_id, args.iso, game)
        if env and not supports(exe, "DOLN_TEXTURES"):
            sys.exit("this game was built before mods: --rebuild it, or disable its mods")
        launch_env = dict(os.environ, **env)
        game_flags = game_creation_flags()
        if args.wait_shaders:
            if not supports(exe, "DOLN_WAIT_SHADERS"):
                sys.exit("this build predates --wait-shaders: use --relink")
            launch_env["DOLN_WAIT_SHADERS"] = "1"
        elif not args.benchmark and "DOLN_USER_DIR" not in launch_env:
            launch_env.setdefault("DOLN_WAIT_SHADERS", "1")
        if made:
            launch_env["DOLN_RA_HARDCORE"] = "0"  # not the game RetroAchievements knows
            if "DOLN_USER_DIR" not in launch_env:  # its own memory cards: its saves may break the original's
                os.makedirs(mods.user_dir(made), exist_ok=True)
                launch_env["DOLN_USER_DIR"] = mods.user_dir(made)
        if args.benchmark:
            import json
            from pathlib import Path
            from benchmark import summarize, audio_summary, idle_summary, snapshot_shaders
            from process_metrics import monitor
            if not supports(exe, "DOLN_FRAME_TIMES"):
                sys.exit("this build predates frame timing support: use --relink")
            dest = Path(args.benchmark).resolve()
            if dest.exists():
                sys.exit(f"choose a new benchmark directory: {dest}")
            dest.mkdir(parents=True)
            snapshots = []
            if args.benchmark_seconds:
                state = dest / "state"
                state.mkdir()
                if args.reuse_shaders:
                    if not game_id.isalnum():
                        sys.exit("invalid game ID for shader cache")
                    source = Path(os.environ["APPDATA"]) / "dolnative" / "shaders" / game_id
                    try:
                        snapshots = snapshot_shaders(source, state)
                    except (ValueError, OSError) as error:
                        sys.exit(str(error))
                    if not snapshots:
                        sys.exit("no cached shaders available for this game")
                launch_env.update(DOLN_USER_DIR=str(state), DOLN_RA="0")
            frames = dest / "frames.csv"
            launch_env.update(DOLN_FRAME_TIMES=str(frames),
                              PARTYBOARD_AUDIO_TIMING_DIAGNOSTICS=str(dest / "audio.log"))
            with (dest / "runtime.log").open("wb") as log:
                launch_env["DOLN_PERF"] = "1"
                with subprocess.Popen([exe, os.path.abspath(args.iso)], cwd=game, env=launch_env,
                                      creationflags=game_flags, stdout=log, stderr=subprocess.STDOUT) as proc:
                    metrics = monitor(proc, args.benchmark_seconds,
                                      frames if launch_env.get("DOLN_WAIT_SHADERS") == "1" else None)
                    code = proc.returncode
            result = {"game": game_id, "dol_sha1": sha1, "cpu": cpu, "exit_code": code}
            try:
                result.update(metrics)
                result["priority_requested"] = "above_normal" if game_flags else "normal"
                if args.benchmark_seconds:
                    result["shader_snapshots"] = snapshots
                result.update(summarize(frames))
                result.update(audio_summary(dest / "audio.log"))
                idle = idle_summary(dest / "runtime.log")
                if idle:
                    result.update(idle)
                    result["idle_event_requested"] = launch_env.get("DOLN_IDLE_EVENT") == "1"
            except (OSError, KeyError, ValueError, TypeError) as error:
                result["error"] = str(error)
            report = json.dumps(result, indent=2)
            (dest / "summary.json").write_text(report + "\n", encoding="utf-8")
            print(report)
            sys.exit(code or int("error" in result))
        if args.program:
            launch_env["DOLN_BOOT"] = f"{at:x}"
        else:
            at = 0
        own = bool(at)  # a program built in a folder of its own
        hurried = 0
        changed = os.path.join(os.path.dirname(exe), "boot.env")
        if os.path.exists(changed):
            os.remove(changed)
        while True:
            started = time.monotonic()
            code = subprocess.run([exe, os.path.abspath(args.iso)], cwd=os.path.dirname(exe), env=launch_env, creationflags=game_flags).returncode
            if code != 4:
                break
            # it hands over to another program of the disc, or starts again (runtime/host.c, boot_next)
            hurried = hurried + 1 if time.monotonic() - started < 3 else 0
            if hurried > 3:
                sys.exit("the game keeps starting again")
            changed = os.path.join(os.path.dirname(exe), "boot.env")
            if os.path.exists(changed):  # started again from the in-game menu: with the settings chosen there
                with open(changed, encoding="ascii") as f:
                    launch_env.update(line.rstrip("\r\n").split("=", 1) for line in f if line.startswith("DOLN_") and "=" in line)
                launch_env["DOLN_SMS_FPS"] = launch_env.get("DOLN_TARGET_FPS", "")
                os.remove(changed)
            launch_env["DOLN_BOOT"] = os.path.join(os.path.dirname(exe), "boot.next")
            with open(launch_env["DOLN_BOOT"], "rb") as f:
                at = int.from_bytes(f.read(4), "little")
            first = disc.dol_bytes(args.iso)
            code = program_dol(args.iso, at) if at else first
            own = bool(at) and not is_main(programs.get(at, ""), code, first)
            code = hashlib.sha1(code).hexdigest()[:12]
            owner = made["key"] if made else game_id
            exe = os.path.join(cache, "games", f"{owner}.program-{code}" if own else f"{owner}{'~' if made else '-'}{code}", "dolnative.exe")
            if own and not whole(os.path.dirname(exe), cpu):
                print("the game goes on with another program: preparing it, this once", flush=True)
                subprocess.run([sys.executable, os.path.abspath(__file__), args.iso, "--no-run", "--program", os.path.basename(programs[at])])
            if not os.path.exists(exe):
                sys.exit(f"the program at 0x{at:X} of the disc is not built: --rebuild the game")
        if code == 3:  # the game made a module itself (runtime/rel.c saved it in rels): translate it, then play again
            print("the game made a module of its own: translating it", flush=True)
            argv = [a for a in sys.argv[1:] if a not in ("--rebuild", "--relink")]
            if own and not args.program:
                argv += ["--program", os.path.basename(programs[at])]
            sys.exit(subprocess.run([sys.executable, os.path.abspath(__file__)] + argv + ["--rebuild"],
                                    env=dict(os.environ, DOLN_NEW_MODULE="1")).returncode)
        sys.exit(code)


if __name__ == "__main__":
    main()
