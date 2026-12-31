"""The engine compiled once, for a package that needs no Visual Studio: each game is then a game.dll of its own.

python engine.py build OUT [--cpu avx2|sse2 ...]   OUT/<cpu>: dolnative.exe, its DLLs, engine.lib and game.c (needs the
                                                   tools of tools/dolnative.py)
compile_game() is what a player's PC runs: clang-cl and lld-link alone, no Windows SDK (tools/include stands for it).
"""
import argparse
import concurrent.futures
import contextlib
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys

import pc

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# the C library as translated code calls it, by itself or through the compiler
CRT = "memcpy memset memmove memcmp strlen strcmp __chkstk".split()
# exported through a function of ours: lld takes a C name it is asked for as the C++ overload of the same name, sqrt(float)
MATH = {"double x": "nearbyint sqrt floor ceil sin cos tan fabs", "double x, double y": "atan2 pow fmod",
        "double x, double y, double z": "fma", "double x, int y": "ldexp",
        "float x": "sqrtf floorf ceilf nearbyintf fabsf"}  # the compiler's own shortening of the double ones (Metroid Prime)
MATH = [(n, args) for args, names in MATH.items() for n in names.split()]
TABLES = [("PPCFuncEntry", "ppc_funcs", "ppc_func_count"), ("PPCVar", "ppc_vars", "ppc_var_count"),
          ("PPCRelSection", "ppc_rel_sections", "ppc_rel_section_count"),
          ("PPCRelModule", "ppc_rel_modules", "ppc_rel_module_count"),
          ("StaticDL", "static_dls", "static_dl_count"), ("EASound", "ea_sounds", "ea_sound_count")]
FIELDS = ["funcs", "vars", "rel_sections", "rel_modules", "static_dls", "ea_sounds"]
DATA = "ppc_sprs ppc_rel_bases ppc_late ppc_catch_pc ppc_last_native ppc_efb ppc_efb_poked ppc_hw_ignore gx_pipe_dl_addr".split()


# A compiler or a linker that crashed, not one that found an error: a busy PC does it now and then (0xC0000005 in clang-cl and
# in lld-link), and the same command then passes. A worn processor does it more often, twice in a row at times: up to three tries.
CRASHED = re.compile(r"PLEASE submit a bug report|Access violation|Exception Code: 0x|command failed due to signal|0xC00000", re.I)
TRIES = 3


def run_tool(cmd, cache=None):
    """(its exit code, what it said), tried again if it crashed (or failed without a word: an error says what it is), without the
    files it was then writing in its cache"""
    said = ""
    for again in range(TRIES):
        if again and cache:
            shutil.rmtree(cache, ignore_errors=True)
        r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
        said += r.stdout + r.stderr
        if not r.returncode or not (r.returncode & 0xC0000000 or not (r.stdout + r.stderr).strip() or CRASHED.search(r.stdout + r.stderr)):
            break
        said += f"(code {r.returncode & 0xFFFFFFFF:X}, try {again + 1} of {TRIES})\n"
    return r.returncode, said


@contextlib.contextmanager
def whole_cache(folder):
    """Around a link that keeps its optimised files in this folder. Killed while it writes one (window closed, PC turned off),
    lld leaves it cut short, and every later link took it as it was: "undefined symbol", whatever was built again. A link that
    did not come to its end leaves a mark, and the next one starts with an empty folder."""
    mark = folder + ".used"
    if os.path.exists(mark):
        shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(os.path.dirname(mark), exist_ok=True)
    open(mark, "w").close()
    yield
    os.remove(mark)


def drop_torn(folder):
    """Whether files of this folder of built files held nothing but zeros at their start: a PC that stops at once (power, crash)
    leaves those written last with their size and date but not their contents, and they then pass for up to date for ever. They are
    removed; for one of the libraries downloaded, all of these."""
    found = False
    for root, _, files in os.walk(folder):
        for name in files:
            path = os.path.join(root, name)
            try:
                with open(path, "rb") as f:
                    start = f.read(64)
                if len(start) < 64 or any(start):
                    continue
                os.remove(path)
            except OSError:
                continue
            found = True
            if "_deps" in os.path.relpath(path, folder).split(os.sep):
                shutil.rmtree(os.path.join(folder, "_deps"), ignore_errors=True)
                with contextlib.suppress(OSError):
                    os.remove(os.path.join(folder, "dependencies.stamp"))
    return found


def mended(folder, work):
    """work(), and once more if it failed on files that a stop of the PC emptied in this folder"""
    try:
        return work()
    except SystemExit:
        if not drop_torn(folder):
            raise
        print("files left empty when the PC stopped: once more", flush=True)
        return work()


def symbols(nm, files):
    """What these objects define, and what they miss."""
    have, want = set(), set()
    for f in files:
        for line in subprocess.run([nm, "--no-sort", f], capture_output=True, text=True, errors="replace").stdout.splitlines():
            p = line.split()
            if len(p) > 1 and p[-2] in "Uw":
                want.add(p[-1])
            elif len(p) > 1 and p[-2] in "TDBRC":  # (small letters: a file's own statics)
                have.add(p[-1])
    return have, want - have


def glue(have, want, build):
    """(engine side in C, game side in C, the engine's exports)"""
    originals = sorted(s for s in want if re.fullmatch(r"g_\w+_orig", s))
    missing = sorted(s for s in want if s.startswith("g_") and s not in originals)
    if missing:
        sys.exit(f"the engine calls game functions directly: {missing}")
    engine = ['#include "engine_game.h"', "#include <windows.h>", "#include <stdio.h>"]
    engine += [f"const {t}* {a}; unsigned {n};" for t, a, n in TABLES]
    engine += ["static const PPCFunc* originals;"]
    engine += [f"void {s}(PPCContext* __restrict c) {{ originals[{i}](c); }}" for i, s in enumerate(originals)]
    engine += [f"{args.split()[0]} doln_{n}({args}) {{ return {n}({', '.join(a.split()[-1] for a in args.split(','))}); }}" for n, args in MATH]
    engine += ["uint8_t** engine_game_mem;", "int engine_load_game(void) {",
               '    HMODULE dll = LoadLibraryA("game.dll");',
               '    const DolnGame* g = dll ? (const DolnGame*)GetProcAddress(dll, "doln_game") : NULL;',
               f'    if (!g || strcmp(g->build, "{build}")) {{',
               '        fprintf(stderr, "dolnative: game.dll is %s: prepare this game again\\n", g ? "of another version" : "missing");',
               "        return 0;", "    }"]
    engine += [f"    {a} = g->{f}; {n} = g->{n.removeprefix('ppc_')};" for (_, a, n), f in zip(TABLES, FIELDS)]
    engine += ["    originals = g->originals; engine_game_mem = g->mem;", "    return 1;", "}"]
    game = ['#include "engine_game.h"', "uint8_t* ppc_mem;", "int _fltused;",
            "const EASound ea_sounds_none[1] = {{0, 0, 0}}; const unsigned ea_sound_count_none = 0; /* most games have none */",
            '#pragma comment(linker, "/alternatename:ea_sounds=ea_sounds_none")',
            '#pragma comment(linker, "/alternatename:ea_sound_count=ea_sound_count_none")']
    game += [f"void {s}(PPCContext* __restrict c);" for s in originals]
    game += ["static const PPCFunc originals[] = {"] + [f"    {s}," for s in originals] + ["};"]
    # filled when the DLL loads: the counts are variables of another file, no constant for C
    game += ["__declspec(dllexport) DolnGame doln_game;", "int DllMain(void* dll, unsigned why, void* r) {", "    (void)dll; (void)r;",
             "    if (why != 1) return 1;", f'    doln_game.build = "{build}";']
    game += [f"    doln_game.{f} = {a}; doln_game.{n.removeprefix('ppc_')} = {n};" for (_, a, n), f in zip(TABLES, FIELDS)]
    game += ["    doln_game.originals = originals; doln_game.mem = &ppc_mem;", "    return 1;", "}"]
    late = {s[3:] for s in have if s.startswith("dn_")}
    names = {s for s in have if re.fullmatch(r"g_\w+|GX\w+|ppc_\w+|gx_pipe_\w+|dolnative_\w+", s) and s != "ppc_mem"}
    exports = [f"    g_{s}=dn_{s}" for s in sorted(late)] + [f"    {n}=doln_{n}" for n, _ in MATH] + ["    doln_setjmp=__intrinsic_setjmp"]
    exports += [f"    {s}{' DATA' if s in DATA else ''}" for s in sorted(names - {f"g_{s}" for s in late}) + CRT]
    return "\n".join(engine) + "\n", "\n".join(game) + "\n", "LIBRARY dolnative.exe\nEXPORTS\n" + "\n".join(exports) + "\n"


def write(path, text):
    if not os.path.exists(path) or open(path, encoding="utf-8").read() != text:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)


def build_engine(out, cpu):
    import dolnative
    env = dolnative.msvc_env()
    build = os.path.join(os.environ["LOCALAPPDATA"], "dolnative", f"build-engine-{cpu}")
    os.makedirs(build, exist_ok=True)
    side = os.path.join(build, "engine_game.c")
    if not os.path.exists(side):
        write(side, "")
        write(os.path.join(build, "engine.def"), "LIBRARY dolnative.exe\nEXPORTS\n")
    flat = f"/clang:-ffile-prefix-map={ROOT}=dolnative /clang:-ffile-prefix-map={build}=build"  # no folder of this PC in it
    flat = flat.replace("\\", "/")
    subprocess.run(["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang-cl",
                    "-DCMAKE_CXX_COMPILER=clang-cl", "-DDOLN_ENGINE=ON", f"-DDOLN_CPU={cpu}",
                    f"-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS {flat}", f"-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc {flat}"],
                   env=env, check=True)
    subprocess.run(["cmake", "--build", build, "--target", "engine_parts"], env=env, check=True)
    nm = os.path.join(dolnative.llvm_bin(dolnative.visual_studio()), "llvm-nm.exe")
    parts = glob.glob(os.path.join(build, "CMakeFiles", "dolnative_runtime.dir", "**", "*.obj"), recursive=True)
    parts += glob.glob(os.path.join(build, "**", "*.lib"), recursive=True)
    parts = [p for p in parts if "_deps" not in p and os.path.basename(p) != "engine.lib"]
    have, want = symbols(nm, parts)
    h = hashlib.sha1()  # a game.dll only starts with the engine whose list it was compiled for
    for s in sorted(have | want):
        h.update(s.encode() + b"\n")
    for f in ("ppc.h", "engine_game.h", "static_dl.h", "ea_sounds.h"):
        h.update(open(os.path.join(ROOT, "runtime", f), "rb").read())
    engine, game, exports = glue(have, want, h.hexdigest()[:16])
    write(side, engine)
    write(os.path.join(build, "engine.def"), exports)
    subprocess.run(["cmake", "--build", build], env=env, check=True)
    dest = os.path.join(out, cpu)
    os.makedirs(dest, exist_ok=True)
    for f in glob.glob(os.path.join(build, "*.dll")) + [os.path.join(build, n) for n in ("dolnative.exe", "engine.lib", "cpu-profile.txt")]:
        if os.path.basename(f).lower() != "d3dcompiler_47.dll":  # Windows' own: taken from the player's PC
            shutil.copy2(f, dest)
    write(os.path.join(dest, "game.c"), game)
    print(f"engine ready: {dest}")


def only_code(text):
    """A header without its comments and spaces at the ends of lines: another word in one is no reason to compile the games again"""
    text = re.sub(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', lambda m: m[0] if m[0][0] == '"' else " ", text, flags=re.S)
    return "\n".join(l for l in (re.sub(r"\s+", " ", l).strip() for l in text.split("\n")) if l)


def compile_game(engine, cpu, gen, game, llvm, log, jobs):
    """game.dll of the C in gen, in the folder game: its place until installed() is called, or None if the one there is the same."""
    obj = os.path.join(game, "obj")
    os.makedirs(obj, exist_ok=True)
    flags = ["/nologo", "/c", "/O2", "/GS-", "/fp:precise", "/clang:-ffp-contract=off", "-flto=thin", "-Wno-everything", "-nostdlibinc",
             "/DDOLN_GAME", "/DDOLN_FAST_MEM", "/DTARGET_PC", "/DAURORA", "/DAURORA_ENABLE_GX", "/DNDEBUG"]
    flags += {"sse2": [], "avx2": ["-mavx2", "-mfma"]}[cpu]
    clang, link = os.path.join(llvm, "clang-cl.exe"), os.path.join(llvm, "lld-link.exe")
    made_by = [l for l in subprocess.run([clang, "--version"], capture_output=True, text=True, errors="replace").stdout.split("\n") if "version" in l]
    stamp = hashlib.sha1("\n".join(flags + made_by).encode())  # (without the folders: dolnative may be put in another at each version)
    flags += [f"/I{os.path.join(ROOT, *p)}" for p in (("tools", "include"), ("runtime",), ("extern", "aurora", "include"))]
    for f in ("ppc.h", "engine_game.h", "static_dl.h", "ea_sounds.h", "gx_bridge.h"):
        stamp.update(only_code(open(os.path.join(ROOT, "runtime", f), encoding="utf-8").read()).encode())
    funcs = open(os.path.join(gen, "funcs.h"), "rb").read()

    def one(source):
        h = stamp.copy()
        text = open(source, "rb").read()
        h.update(funcs if b'"funcs.h"' in text else b"")
        h.update(text)
        to = os.path.join(obj, os.path.splitext(os.path.basename(source))[0] + "-" + h.hexdigest()[:12] + ".obj")
        if os.path.exists(to):
            return to, ""
        # the same program on another disc (Call of Duty 2 of France and of Europe) has the same C: compiled once for both
        for twin in glob.glob(os.path.join(glob.escape(os.path.dirname(game)), "*" + game[-12:], "obj", os.path.basename(to))):
            with contextlib.suppress(OSError):
                with open(twin, "rb") as f:
                    if not any(f.read(64)):  # emptied by a stop of the PC (drop_torn)
                        continue
                shutil.copy2(twin, to + ".part")
                os.replace(to + ".part", to)
                return to, ""
        # game.c without LTO: _fltused is asked for once the LTO is over, too late for a definition inside it
        own = [f for f in flags if f != "-flto=thin" or os.path.dirname(source) != engine]
        code, said = run_tool([clang, *own, source, f"/Fo{to}.part"])
        if code:
            return None, said
        os.replace(to + ".part", to)
        return to, ""

    sources = sorted(glob.glob(os.path.join(gen, "*.c"))) + [os.path.join(engine, "game.c")]
    objs = []
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool, open(log, "a", encoding="utf-8") as out:
        for n, (to, said) in enumerate(pool.map(one, sources), 1):
            if not to:
                out.write(said)
                sys.exit(f"compilation failed: see {log}")
            objs.append(to)
            if n % 10 == 0 or n == len(sources):
                print(f"  {n}/{len(sources)}", flush=True)
        for old in set(glob.glob(os.path.join(obj, "*.obj"))) - set(objs):
            os.remove(old)
        answers = os.path.join(obj, "link.rsp")
        with open(answers, "w", encoding="utf-8") as f:
            f.write("\n".join(f'"{o}"' for o in objs))
        # a new version of dolnative that changes nothing of this game: neither compiled nor linked again
        lib = os.path.join(engine, "engine.lib")
        options = ["/nologo", "/dll", "/nodefaultlib", "/entry:DllMain", "/opt:ref", "/noimplib"]
        linked, dll = os.path.join(obj, "linked.txt"), os.path.join(game, "game.dll")
        made = hashlib.sha1(open(lib, "rb").read() + "\n".join(options + made_by + [os.path.basename(o) for o in objs]).encode()).hexdigest()
        # (the game.dll that was made then, whole: not another version's, nor one emptied by a stop of the PC)
        if os.path.exists(dll) and os.path.exists(linked) and open(linked).read() == f"{made} {hashlib.sha1(open(dll, 'rb').read()).hexdigest()}":
            return None
        with contextlib.suppress(OSError):
            os.remove(linked)
        with whole_cache(os.path.join(obj, "lto")):
            code, said = run_tool([link, *options, f"/opt:lldltojobs={pc.link_jobs(pc.processors(), pc.memory()[0])}",
                                   f"/lldltocache:{os.path.join(obj, 'lto')}", f"/out:{os.path.join(game, 'game.dll.new')}",
                                   f"@{answers}", lib], os.path.join(obj, "lto"))
            out.write(said)
            if code:
                sys.exit(f"link failed: see {log}")
    with open(linked + ".new", "w") as f:
        f.write(f"{made} {hashlib.sha1(open(dll + '.new', 'rb').read()).hexdigest()}")
    return os.path.join(game, "game.dll.new")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["build"])
    ap.add_argument("out")
    ap.add_argument("--cpu", nargs="+", default=["avx2", "sse2"], choices=["avx2", "sse2"])
    a = ap.parse_args()
    for cpu in a.cpu:
        build_engine(os.path.abspath(a.out), cpu)
