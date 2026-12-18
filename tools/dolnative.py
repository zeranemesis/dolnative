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
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import disc  # noqa: E402
import port_symbols  # noqa: E402


def find_config(decomp, dol_sha1):
    """The decomp config whose build.sha1 lists this exact main.dol."""
    for sha_file in glob.glob(os.path.join(decomp, "config", "*", "build.sha1")):
        for line in open(sha_file, encoding="utf-8"):
            parts = line.split()
            if len(parts) == 2 and parts[0].lower() == dol_sha1 and parts[1].endswith(".dol"):
                return os.path.dirname(sha_file)
    return None


def named_symbols(decomp, config_dir, game):
    """The config's symbols.txt, or, when its functions are mostly unnamed (a version not yet worked on), a copy
    named from the best-named other version of the same decomp whose DOL is in orig/<version>/sys."""
    symbols = os.path.join(config_dir, "symbols.txt")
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


def msvc_env():
    """The environment vcvars64.bat sets up (Windows SDK headers and libraries), plus LLVM on PATH."""
    installer = os.path.join(os.environ["ProgramFiles(x86)"], "Microsoft Visual Studio", "Installer")
    vs = subprocess.run([os.path.join(installer, "vswhere.exe"), "-latest", "-property", "installationPath"],
                        capture_output=True, text=True, check=True).stdout.strip()
    env = dict(os.environ)
    env["PATH"] = installer + os.pathsep + env["PATH"]
    vcvars = os.path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")
    out = subprocess.run(f'cmd /c ""{vcvars}" >nul && set"', capture_output=True, text=True, env=env,
                         check=True).stdout
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            env[k] = v
    env["PATH"] = r"C:\Program Files\LLVM\bin" + os.pathsep + env["PATH"]
    return env


DISC_EXTS = (".iso", ".gcm", ".rvz", ".wia", ".gcz")


def unpack(path, cache):
    """The disc image inside a .zip or .7z, extracted once into the cache (the archive is left as it is)."""
    out = os.path.join(cache, "discs")
    os.makedirs(out, exist_ok=True)
    if path.lower().endswith(".zip"):
        import zipfile
        with zipfile.ZipFile(path) as z:
            names = [n for n in z.namelist() if n.lower().endswith(DISC_EXTS)]
            if not names:
                sys.exit(f"no disc image in {path}")
            dest = os.path.join(out, os.path.basename(names[0]))
            if not os.path.exists(dest):
                print(f"extracting {names[0]}...", flush=True)
                with z.open(names[0]) as src, open(dest + ".part", "wb") as dst:
                    shutil.copyfileobj(src, dst, 1 << 22)
                os.replace(dest + ".part", dest)
            return dest
    seven = shutil.which("7z") or os.path.join(os.environ.get("ProgramFiles", ""), "7-Zip", "7z.exe")
    if not os.path.exists(seven):
        sys.exit(f"{path}: 7-Zip is needed to open it")
    listing = subprocess.run([seven, "l", "-slt", path], capture_output=True, text=True, check=True).stdout
    names = [l[7:] for l in listing.splitlines() if l.startswith("Path = ") and l.lower().endswith(DISC_EXTS)]
    if not names:
        sys.exit(f"no disc image in {path}")
    dest = os.path.join(out, os.path.basename(names[0]))
    if not os.path.exists(dest):
        step(f"extracting {names[0]}", [seven, "e", "-y", f"-o{out}", path, names[0]])
    return dest


def dolphin_tool():
    return os.environ.get("DOLPHINTOOL") or shutil.which("DolphinTool") or next(iter(
        glob.glob(os.path.join(os.environ.get("ProgramFiles", ""), "Dolphin*", "DolphinTool.exe"))), None)


def plain_iso(path, cache):
    """An ISO for a compressed disc (RVZ, WIA, GCZ), converted once by Dolphin's DolphinTool into the cache."""
    if path.lower().endswith((".zip", ".7z")):
        path = unpack(path, cache)
    if os.path.splitext(path)[1].lower() not in (".rvz", ".wia", ".gcz"):
        return path
    iso = os.path.join(cache, "discs", os.path.splitext(os.path.basename(path))[0] + ".iso")
    if os.path.exists(iso) and os.path.getmtime(iso) >= os.path.getmtime(path):
        return iso
    tool = dolphin_tool()
    if not tool:
        sys.exit(f"{path} is compressed: install Dolphin or set DOLPHINTOOL to DolphinTool.exe to convert it")
    os.makedirs(os.path.dirname(iso), exist_ok=True)
    step("disc conversion", [tool, "convert", "-i", path, "-o", iso + ".part", "-f", "iso"])
    os.replace(iso + ".part", iso)
    return iso


def step(title, cmd, env=None, log=None):
    t = time.time()
    print(f"{title}...", flush=True)
    with open(log, "a", encoding="utf-8") if log else open(os.devnull, "w") as out:
        r = subprocess.run(cmd, env=env, stdout=out, stderr=subprocess.STDOUT)
    if r.returncode:
        sys.exit(f"{title} failed (exit {r.returncode})" + (f": see {log}" if log else ""))
    print(f"{title}: {time.time() - t:.0f} s", flush=True)


def host_cpu_profile():
    # Use the same feature requirements as direct CMake builds. Older caches required AVX2 + FMA.
    compiler = shutil.which("clang-cl", path=r"C:\Program Files\LLVM\bin" + os.pathsep + os.environ["PATH"])
    if not compiler:
        return "sse2"
    result = subprocess.run([compiler, "--driver-mode=gcc", "-march=native", "-E", "-P",
                             os.path.join(ROOT, "tools", "cpu_profile.c")], capture_output=True, text=True)
    profile = result.stdout.strip()
    return profile if result.returncode == 0 and profile in ("sse2", "avx2", "avx512") else "sse2"


def game_creation_flags():
    # Only the game is prioritized. Keep compilation and shader preparation
    # at their existing priority, and leave the rest of Windows untouched.
    priority = os.environ.get("DOLN_GAME_PRIORITY", "above_normal")
    if os.name == "nt" and priority == "above_normal":
        return subprocess.ABOVE_NORMAL_PRIORITY_CLASS
    return 0


def shaders_prepared(game, exe, seed):
    # A previous build's cache may require a long recompilation. Only wait
    # automatically when this executable has finished its preparation pass.
    done = os.path.join(game, "shaders.done")
    try:
        return os.path.getmtime(done) >= max(os.path.getmtime(exe), os.path.getmtime(seed))
    except OSError:
        return False


def supports(exe, marker):
    # The generated executables can be hundreds of MB. Search their mapped contents in place.
    with open(exe, "rb") as binary, mmap.mmap(binary.fileno(), 0, access=mmap.ACCESS_READ) as image:
        return image.find(marker.encode("ascii")) >= 0 or image.find(marker.encode("utf-16-le")) >= 0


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
    build_options = ap.add_mutually_exclusive_group()
    build_options.add_argument("--relink", action="store_true", help="rebuild native code using the existing translation")
    build_options.add_argument("--rebuild", action="store_true", help="translate and compile again")
    ap.add_argument("--trace", help="debugging: regex of functions that print a line when called")
    args = ap.parse_args()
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
        subprocess.Popen([os.path.join(build, "dolnative_menu.exe")], cwd=build, close_fds=True)
        return
    args.iso = plain_iso(os.path.abspath(args.iso), cache)
    print(f"disc: {args.iso}", flush=True)
    dol = disc.dol_bytes(args.iso)
    sha1 = hashlib.sha1(dol).hexdigest()
    with open(args.iso, "rb") as f:
        game_id = f.read(6).decode("ascii", "replace")
    config_dir = find_config(args.decomp, sha1) if args.decomp else None
    if args.decomp and not config_dir:
        print(f"no config in {args.decomp}/config lists this main.dol (SHA-1 {sha1}): working without the decomp")

    game =os.path.join(cache, "games", f"{game_id}-{sha1[:12]}")
    exe = os.path.join(game, "dolnative.exe")
    cpu = host_cpu_profile()
    profile_file = os.path.join(game, "cpu-profile.txt")
    cached_cpu = "avx2"
    if os.path.isfile(profile_file):
        with open(profile_file, encoding="ascii") as f:
            cached_cpu = f.read().strip()
    translate = args.rebuild or not os.path.exists(exe)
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
        open(log, "w").close()
        with open(os.path.join(game, "main.dol"), "wb") as f:
            f.write(dol)
        refs = os.path.join(cache, "refs.txt")  # "dol|symbols" of games translated with a decomp
        if config_dir:
            symbols = named_symbols(args.decomp, config_dir, game)
            line = f"{os.path.join(game, 'main.dol')}|{symbols}"
            known = open(refs, encoding="utf-8").read().splitlines() if os.path.exists(refs) else []
            if line not in known:
                with open(refs, "a", encoding="utf-8") as f:
                    f.write(line + "\n")
        else:
            symbols = os.path.join(game, "symbols.txt")
            # names aligned beforehand on another build of the game (tools/align_names.py: MKDD from the
            # MarioClub build) name nearly everything: kept, discovery would replace them with far fewer
            aligned = os.path.join(game, "symbols.aligned.txt")
            if os.path.exists(aligned):
                shutil.copyfile(aligned, symbols)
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
                dsy = os.environ.get("DOLPHIN_SIGNATURES") or next(iter(glob.glob(os.path.join(
                    os.path.dirname(dolphin_tool() or ""), "Sys", "totaldb.dsy"))), None)
                if dsy and os.path.exists(dsy):
                    step("names from Dolphin's signatures", [sys.executable, os.path.join(ROOT, "tools", "dsy_names.py"),
                         dsy, os.path.join(game, "main.dol"), symbols, symbols], log=log)
                # last, what the remaining ones call (SDK functions changed between versions keep their calls)
                pairs = [p for ref in (open(refs, encoding="utf-8").read().splitlines() if os.path.exists(refs) else [])
                         for p in ref.split("|") if os.path.exists(ref.split("|")[0]) and os.path.exists(ref.split("|")[1])]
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
            step("OS names", [sys.executable, os.path.join(ROOT, "tools", "os_names.py"), os.path.join(game, "main.dol"),
                              symbols, symbols], log=log)
        step("function list", [sys.executable, os.path.join(ROOT, "tools", "symbols_to_map.py"), symbols,
                               os.path.join(game, "main.map")], log=log)
        gen = os.path.join(game, "gen")  # kept: recomp.py rewrites only the files that change, the rest is not rebuilt
        step("translation", [sys.executable, os.path.join(ROOT, "tools", "recomp.py"), os.path.join(game, "main.dol"),
                             os.path.join(game, "main.map"), gen, "--symbols", symbols,
                             "--natives", os.path.join(ROOT, "runtime"), "--iso", args.iso]
             + (["--config", os.path.join(config_dir, "config.yml")] if config_dir else [])
             + (["--trace", args.trace] if args.trace else []), log=log)
        step("game display lists", [sys.executable, os.path.join(ROOT, "tools", "static_dl.py"), os.path.join(game, "main.dol"),
                                    symbols, os.path.join(gen, "static_dl.c"), "--iso", args.iso]
             + (["--config", os.path.join(config_dir, "config.yml")] if config_dir else []), log=log)
        step("model meshes", [sys.executable, os.path.join(ROOT, "tools", "j3d_meshes.py"), args.iso,
                              os.path.join(game, "meshes.bin")], log=log)
    if translate or args.relink or cached_cpu != cpu:
        env = msvc_env()
        build = os.path.join(cache, "build")  # shared: Aurora and MusyX are compiled once for every game
        step("configuration", ["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                               "-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl",
                               "-DDOLN_TRAIN=OFF", "-DDOLN_PROFILE=", "-DDOLN_FAST_FLUSH=OFF", f"-DGEN_DIR={gen}", f"-DDOLN_CPU={cpu}"],
             env=env, log=log)
        step("compilation", ["cmake", "--build", build], env=env, log=log)
        for f in glob.glob(os.path.join(build, "*.exe")) + glob.glob(os.path.join(build, "*.dll")) + glob.glob(os.path.join(build, "*.pdb")):
            shutil.copy2(f, game)
        for f in glob.glob(os.path.join(ROOT, "runtime", "data", "*")):  # replacement IPL fonts and their license
            shutil.copy2(f, game)
        shutil.copy2(os.path.join(build, "cpu-profile.txt"), game)
        print(f"ready: {exe}")
    # the shaders this game uses, recorded while testing it: Aurora compiles the ones it finds next to the game
    known, seed = os.path.join(ROOT, "runtime", "shaders", game_id + ".db.xz"), os.path.join(game, "initial_pipeline_cache.db")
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
            cache_db = os.path.join(os.environ["APPDATA"], "dolnative", "shaders", game_id, "pipeline_cache.db")
            try:
                merge_seed(seed, [cache_db])
            except (OSError, sqlite3.Error, ValueError) as error:
                print(f"keeping existing shader seed: {error}", file=sys.stderr)
        code = subprocess.run([exe, os.path.abspath(args.iso)], cwd=game, env=dict(os.environ, DOLN_SHADERS="1")).returncode
        if code == 0:
            open(os.path.join(game, "shaders.done"), "w").close()
        sys.exit(code)
    if not args.no_run:
        import mods
        env = mods.prepare(game_id, args.iso, game)
        if env and not supports(exe, "DOLN_TEXTURES"):
            sys.exit("this game was built before mods: --rebuild it, or disable its mods")
        launch_env = dict(os.environ, **env)
        game_flags = game_creation_flags()
        if args.wait_shaders:
            if not supports(exe, "DOLN_WAIT_SHADERS"):
                sys.exit("this build predates --wait-shaders: use --relink")
            launch_env["DOLN_WAIT_SHADERS"] = "1"
        elif not args.benchmark and "DOLN_USER_DIR" not in launch_env and shaders_prepared(game, exe, seed):
            launch_env.setdefault("DOLN_WAIT_SHADERS", "1")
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
        sys.exit(subprocess.run([exe, os.path.abspath(args.iso)], cwd=game, env=launch_env, creationflags=game_flags).returncode)


if __name__ == "__main__":
    main()
