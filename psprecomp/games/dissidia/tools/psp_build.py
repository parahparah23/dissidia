#!/usr/bin/env python3
"""Build the player's game from an extracted work folder (the step after setup_from_iso.py).

The same four steps as pipeline.sh, in Python so a Windows install needs no bash, and with progress lines a wizard can read:

  1. analysis   hydrate the shipped analysis metadata with the bytes of the player's own binaries (hash-checked)
  2. recompile  psprecomp recompile -> <work>/output, then the four overlay/module sets -> <work>/overlays
  3. configure  cmake, from either an installed SDK (a release: prebuilt runtime core, only the generated C++ is compiled)
                or the source tree's runtime/ (developers)
  4. build      cmake --build -> <work>/build/psprecomp_runtime

The game that is already in <work>/build stays and can be played until the new one is finished: a build with an SDK links into
<work>/build/new and moves the result into place at the end.

  psp_build.py <workdir> [--sdk DIR | --repo DIR] [--game DIR] [--psprecomp BIN] [--toolchain DIR]
                         [--jobs N] [--force] [--progress]

  --sdk DIR       an installed SDK (cmake --install <build> --component sdk): lib/libpsprecomp_core.a + CMakeLists.txt
  --repo DIR      the psprecomp source tree (default: the tree this script is in); used when --sdk is not given
  --game DIR      games/dissidia (game.toml, overlay_*.toml, analysis/, tools/); default: next to this script
  --psprecomp BIN the recompiler (default: <repo>/target/release/psprecomp, built with cargo when missing and cargo exists)
  --toolchain DIR the portable toolchain bundle of the release (toolchain/build_bundle.py: zig clang + libc++, cmake, ninja,
                  static SDL2/FreeType/zlib/libavcodec). Used through its toolchain.cmake, so no system compiler or library is
                  needed. An SDK built with a bundle (it carries toolchain.json) is only linked with the identical bundle.
  --allow-system-compiler  build an SDK that carries a toolchain.json with the system compiler anyway (will not link unless the
                  system compiler happens to be the same one)
  --android [DIR] build the Android APK (<work>/android/dissidia.apk) instead of the desktop binary: needs the release's android/ folder
                  (default: next to --game's parent) and downloads Google's NDK once (games/dissidia/tools/android_build.py).
                  On a phone (the setup app) nothing is downloaded: the bundled zig compiles against the sysroot of the Android part.
  --progress      print machine-readable lines:  [psp-build] STEP <i>/<n> <name>   [psp-build] PROGRESS <percent>
                  [psp-build] DONE <binary>   [psp-build] ERROR <message>

Resumable: step 2 is skipped when <work>/.recompile.stamp matches a fingerprint of its inputs (same as pipeline.sh); the compile
resumes where it stopped. Python 3 standard library only.
"""
import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import time

# On Android the bundled Python is started through the app's loader (psprecomp/setup/proc.cpp): child pythons need the same prefix
PYEXE = ([os.environ["PSPRECOMP_PY_LOADER"]] if os.environ.get("PSPRECOMP_PY_LOADER") else []) + [sys.executable]
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import discdir   # noqa: E402  where disc0 is (the phone keeps it only in the game's folder)
ANALYSES = ["analysis", "analysis_battle", "analysis_menu", "analysis_extra", "analysis_supacc"]
STEPS = ["analysis", "recompile", "overlays", "configure", "build"]
PROGRESS = False


def say(msg):
    print(msg, flush=True)


def safe_output():
    """A letter that the PC's code page does not have (in a folder name, in a compiler message) is printed as "?": it must not end the build."""
    for f in (sys.stdout, sys.stderr):
        if hasattr(f, "reconfigure"):
            f.reconfigure(errors="replace")


def tag(kind, text=""):
    if PROGRESS:
        print("[psp-build] %s %s" % (kind, text), flush=True)


SOFT = False   # the optional v3 build: a failure raises instead of ending the program


def die(msg):
    if SOFT:
        raise RuntimeError(msg)
    tag("ERROR", msg)
    print("error: " + msg, file=sys.stderr, flush=True)
    sys.exit(1)


def step(i, name):
    tag("STEP", "%d/%d %s" % (i, len(STEPS), name))
    say("\n=== %s" % name)


def sha256_files(paths):
    h = hashlib.sha256()
    for p in paths:
        with open(p, "rb") as f:
            h.update(hashlib.sha256(f.read()).hexdigest().encode())
    return h.hexdigest()


def run(cmd, env=None, cwd=None, filt=None):
    """Run a command, streaming its output; `filt(line)` sees every line (progress parsing). Dies on failure."""
    say("$ " + " ".join(cmd))
    # Windows' CreateProcess looks a bare name up in the PARENT's PATH, not in env["PATH"] (where the bundle's cmake lives)
    exe = shutil.which(cmd[0], path=(env or os.environ).get("PATH"))
    if exe:
        cmd = [exe] + list(cmd[1:])
    p = subprocess.Popen(cmd, env=env, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    for line in p.stdout:
        sys.stdout.write(line)
        sys.stdout.flush()
        if filt:
            filt(line)
    if p.wait() != 0:
        die("%s failed (exit %d)" % (os.path.basename(cmd[0]), p.returncode))


def cache_value(build, name):
    """A value of a build folder's CMakeCache.txt, None without one. CMake writes that file in UTF-8, whatever the code page of the PC is."""
    try:
        with open(os.path.join(build, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            m = re.search(r"^%s:[A-Z]+=(.*)$" % re.escape(name), f.read(), re.M)
    except OSError:
        return None
    return m.group(1) if m else None


def same_path(a, b):
    """Two paths as text, None for "no path": CMake writes forward slashes on Windows too, and Windows ignores upper and lower case."""
    a, b = (os.path.normcase(os.path.normpath(p.strip())) if p else "" for p in (a, b))
    return a == b


def is_link(p):
    """A symlink or a Windows junction (os.path.islink() knows only the first)."""
    try:
        st = os.lstat(p)
    except OSError:
        return False
    return stat.S_ISLNK(st.st_mode) or getattr(st, "st_reparse_tag", 0) == 0xA0000003   # IO_REPARSE_TAG_MOUNT_POINT


def rm(p):
    """Deletes a file or a folder, read-only ones too; of a link only the link. True when nothing is there any more."""
    for last in (False, True):
        try:
            if os.path.isdir(p) and not is_link(p):
                for n in os.listdir(p):
                    rm(os.path.join(p, n))
                os.rmdir(p)
            else:
                os.remove(p)
        except PermissionError:
            if not last and not is_link(p):
                try:
                    os.chmod(p, stat.S_IRWXU)
                    continue
                except OSError:
                    pass
        except OSError:
            pass
        break
    return not os.path.lexists(p)


def set_aside(p):
    """Renames a file to a free name (<p>.replaced) and returns that: Windows lets a running program be renamed, not deleted or replaced."""
    for i in range(100):
        old = "%s.replaced%s" % (p, i or "")
        if rm(old):
            os.rename(p, old)
            return old
    raise OSError("no free name to move %s out of the way" % p)


def set_aside_files(p):
    """What set_aside(p) left because it was running, the latest last."""
    d, n = os.path.split(p)
    found = [os.path.join(d, f) for f in os.listdir(d) if re.match(re.escape(n) + r"\.replaced\d*$", f)]
    return sorted(found, key=lambda f: os.stat(f).st_mtime)


def put_back(old, target):
    """What set_aside() moved gets its name again."""
    for wait in (0.1,) * 30 + (0,):
        try:
            os.rename(old, target)
            return
        except OSError:
            if not wait:
                raise
        time.sleep(wait)


def put_in_place(new, target):
    """The finished file `new` becomes `target`. When that is not possible (OSError), the old target is still there."""
    try:
        with open(new, "rb+") as f:   # on the disk first: a power cut leaves the old file or the whole new one
            os.fsync(f.fileno())
    except OSError:
        pass
    for wait in (0.5,) * 10 + (0,):   # a virus scanner can hold a new program for a moment
        try:
            os.replace(new, target)
            return
        except OSError:
            if not os.path.lexists(new) or not (wait or os.path.lexists(target)):
                raise
        old = None
        try:
            if os.path.lexists(target):   # (set_aside() empties the name it uses: without a target the game of a power cut may be there)
                old = set_aside(target)
                os.replace(new, target)
                rm(old)
                return
        except OSError:
            if old:
                put_back(old, target)
            if not wait:
                raise
        time.sleep(wait)


def write_file(path, text):
    """A small text file, whole or unchanged. Not written at all (no space): the old one is deleted, it would say something wrong."""
    try:
        with open(path + ".part", "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        put_in_place(path + ".part", path)
    except OSError:
        rm(path + ".part")
        rm(path)


def read_file(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def mem_free_kb():
    import objcache
    return objcache.mem_free_kb()


def objcache_setup(work, env, build, extra_id=""):
    """The object cache of the generated code (objcache.py): returns the cmake argument that makes it the compiler launcher, or [] when
    it is off (PSPRECOMP_NO_OBJCACHE=1). An update then compiles only the generated files whose code changed.
    The cache is next to the build folder (<work>/objcache for <work>/build, <work>/android/objcache for the Android build made on
    a PC): each build folder has its own, so one does not remove what the other uses."""
    if os.environ.get("PSPRECOMP_NO_OBJCACHE"):
        return []
    import objcache
    cache = os.path.join(os.path.dirname(os.path.abspath(build)), "objcache")
    env["PSPRECOMP_OBJCACHE"] = cache
    env["PSPRECOMP_OBJCACHE_WORK"] = work
    env["PSPRECOMP_OBJCACHE_MANIFEST"] = os.path.join(build, "objcache.manifest")   # a folder: which cache entry each object uses
    env["PSPRECOMP_OBJCACHE_BUILD"] = "%d-%d" % (time.time(), os.getpid())          # this run (for its hit / miss count)
    if extra_id:
        env["PSPRECOMP_OBJCACHE_ID"] = extra_id
    os.makedirs(cache, exist_ok=True)
    objcache.gate_reset(cache)   # no compile is running, nothing is measured yet
    py = PYEXE + ([] if os.environ.get("PYTHONHOME") else ["-I"]) + [os.path.join(HERE, "objcache.py")]
    return ["-DCMAKE_CXX_COMPILER_LAUNCHER=" + ";".join(x.replace("\\", "/") for x in py)]


def objcache_done(work, env):
    """After the build: what was compiled and why, and the cache keeps only what this build folder uses."""
    if "PSPRECOMP_OBJCACHE_MANIFEST" not in env:
        return
    import glob
    import objcache
    n_src = sum(len(glob.glob(os.path.join(work, pat))) for pat in ("output/generated/*.cpp", "overlays/*/generated/*.cpp"))
    r = objcache.prune_build(env["PSPRECOMP_OBJCACHE"], env["PSPRECOMP_OBJCACHE_MANIFEST"], min_objects=n_src, build=env["PSPRECOMP_OBJCACHE_BUILD"])
    if r["hit"] or r["miss"]:
        say("Game code: %d files compiled%s, %d unchanged since the last build (reused)%s" % (
            r["miss"], " (why: %s)" % objcache.reasons_text(r["reasons"]) if r["miss"] else "", r["hit"],
            "; %d objects of an older build removed" % r["removed"] if r["removed"] else ""))
    else:
        say("Game code: nothing to compile (no file changed)")


def android_build(a, work, env, jobs, exe):
    """Steps 4-5 for Android: NDK (downloaded once), configure + compile the generated game against the release's Android core, pack the APK."""
    sys.path.insert(0, HERE)
    import android_build as ab
    adir = os.path.abspath(a.android if a.android != "auto" else os.path.join(os.path.abspath(a.game), "..", "android"))
    if not os.path.isdir(adir):
        die("%s: no Android part in this release" % adir)
    ab.check_prebuilt(adir, die)
    if ab.is_device():
        step(4, "Preparing the Android toolchain (the compiler that ships with the app)")
        step(5, "Compiling the game on this device (the long step)")
        lib = ab.device_build(adir, work, a.jobs or min(3, os.cpu_count() or 2), say, tag, die, jobs_fixed=bool(a.jobs))
        apk = ab.pack_apk(adir, work, lib, run, say, env)
        tag("DONE", apk)
        say("\nDone: %s" % apk)
        return
    step(4, "Preparing the Android toolchain (Google's NDK, downloaded once)")
    ab.fetch_ndk(adir, say, tag, die)
    bd, tc = ab.write_toolchain(adir, work)
    cache = os.path.join(bd, "CMakeCache.txt")
    home = cache_value(bd, "CMAKE_HOME_DIRECTORY")
    if os.path.isfile(cache) and not (home and same_path(os.path.realpath(home), os.path.realpath(os.path.join(adir, "sdk")))):
        shutil.rmtree(bd + os.sep + "CMakeFiles", ignore_errors=True)
        os.remove(cache)
    ovl = ";".join(os.path.join(work, "overlays", n) for n in ("battle", "menu", "extra", "supacc", "xmods"))
    v = ab.load_versions(adir)
    run(["cmake", "-S", os.path.join(adir, "sdk"), "-B", bd, "-G", "Ninja", "-DCMAKE_TOOLCHAIN_FILE=" + tc, "-DCMAKE_BUILD_TYPE=Release",
         "-DPSPRECOMP_OUTPUT_DIR=" + os.path.join(work, "output"), "-DPSPRECOMP_OVERLAY_DIRS=" + ovl] +
        objcache_setup(work, env, bd, "android ndk %s api %s" % (v.get("ndk", {}).get("version", "?"), v.get("api", "?"))), env=env)
    step(5, "Compiling the game for Android (the long step)")
    ninja = re.compile(r"^\[(\d+)/(\d+)\]")

    def prog(line):
        m = ninja.match(line)
        if m and int(m.group(2)):
            tag("PROGRESS", str(100 * int(m.group(1)) // int(m.group(2))))

    run(["cmake", "--build", bd, "-j", str(jobs), "--target", "psprecomp_runtime"], env=env, filt=prog)
    lib = os.path.join(bd, "libmain.so")
    if not os.path.isfile(lib):
        die("the build finished but %s is missing" % lib)
    objcache_done(work, env)
    apk = ab.pack_apk(adir, work, lib, run, say, env)
    tag("DONE", apk)
    say("\nDone: %s\nCopy it to the device with games/dissidia/tools/android_install.py (needs adb), or install the APK by hand and copy the game folder (see docs/android.md)." % apk)


def cpu_has_v3():
    """x86-64-v3 as the runtime's own check wants it (main.cpp): AVX, AVX2, FMA, BMI1/2, F16C, LZCNT, MOVBE. Linux x86-64: the same flags
    from /proc/cpuinfo. Windows x86-64: AVX2 as Windows reports it (every AVX2 CPU has the rest); only decides whether the optional build
    is made, the exe re-checks the real cpuid bits itself before it starts the v3 build."""
    if platform.machine() not in ("x86_64", "AMD64"):
        return False
    if os.name == "nt":
        try:
            import ctypes
            return bool(ctypes.windll.kernel32.IsProcessorFeaturePresent(40))   # PF_AVX2_INSTRUCTIONS_AVAILABLE
        except Exception:
            return False
    if not sys.platform.startswith("linux"):
        return False
    try:
        fl = set(re.search(r"^flags\s*:(.*)$", open("/proc/cpuinfo").read(), re.M).group(1).split())
    except Exception:
        return False
    return {"avx", "avx2", "fma", "bmi1", "bmi2", "f16c", "abm", "movbe"} <= fl


def tidy_work(work):
    """Wizard installs (PSPRECOMP_TIDY=1): delete the intermediates of a finished desktop build from the install folder: the generated
    code, the analysis, the extracted EBOOT / overlay files, and in the build folder the objects and libraries the game was linked from
    (the object cache has every object of the game, so an update still compiles only what changed). Everything is made again by the next
    run (hydrated from the shipped analysis and the disc in disc0; eboot_elf above) so updates still work. Never fatal."""
    gone = 0
    for n in sorted(os.listdir(work)):
        p = os.path.join(work, n)
        if n in ("output", "overlays", "eboot_image.bin", ".recompile.stamp") or \
           re.match(r"(analysis.*\.json|EBOOT\.(dec\.elf|enc\.bin)|OVL_[A-Z_]+\.bin)$", n):
            gone += rm(p)
    for d, dirs, files in os.walk(os.path.join(work, "build")):
        dirs[:] = [n for n in dirs if not is_link(os.path.join(d, n))]
        for n in files:
            if n.endswith((".o", ".obj", ".a", ".lib")) or n == ".ninja_deps":
                gone += rm(os.path.join(d, n))
    say("Tidied %d work items from %s" % (gone, work))


# what CMake, ninja and this file make in a build folder besides the game
BUILD_MADE = re.compile(r"(CMakeCache\.txt|CMakeFiles|cmake_install\.cmake|compile_commands\.json|build\.ninja|Makefile|\.ninja_.*|recomp_build|"
                        r"objcache\.manifest|new|toolchain\.sha256|.*\.(o|obj|a|lib))$")


def start_over(build):
    """Empties a build folder; the game the player starts, and what somebody else put there, stay."""
    for n in os.listdir(build):
        if BUILD_MADE.match(n):
            rm(os.path.join(build, n))
    if os.path.lexists(os.path.join(build, "CMakeCache.txt")):
        die("%s cannot be deleted: close the programs that use this folder and build again" % os.path.join(build, "CMakeCache.txt"))


def link_cache(d):
    """zig's cache folder of the link: libc++, the start-up code and the import libraries, made once. An older version kept a copy of every
    object of the game in it as well: such a folder is deleted once, as a whole, because zig keeps lists of what is in it."""
    old, mark = d + ".old", os.path.join(d, "link-only")
    rm(old)
    if os.path.isfile(mark):
        return
    try:
        if os.path.lexists(d):
            os.rename(d, old)
        os.makedirs(d)
        open(mark, "w").close()
    except OSError:   # in use: the next build
        return
    rm(old)


def release_id(sdk):
    """What tells one release's game from another's, from the release.json next to the SDK; None when the SDK is not in a release."""
    try:
        with open(os.path.join(os.path.dirname(os.path.abspath(sdk)), "release.json"), encoding="utf-8") as f:
            r = json.load(f)
        return {k: str(r[k]) for k in ("version", "rebuild_fingerprint", "relink_fingerprint")}
    except (OSError, ValueError, KeyError, TypeError):
        return None


def unknown_game(work, sdk, exe):
    """At the start of a build: a game without a record of its release (built_for.json, desktop_build) gets one that says "not known". When
    this build does not get to its end, the wizard then knows that the game is the one from before."""
    build = os.path.join(work, "build")
    record, release = os.path.join(build, "built_for.json"), release_id(sdk)
    if release and os.path.isfile(os.path.join(build, "psprecomp_runtime" + exe)) and not os.path.isfile(record):
        write_file(record, json.dumps(dict.fromkeys(release, "")) + "\n")


def desktop_build(a, work, game, repo, env, tc_file, jobs, exe):
    """Steps 4-5 for this PC: configure, compile the generated game, link it with the runtime."""
    global SOFT
    step(4, "Configuring the build")
    build = os.path.join(work, "build")
    src = os.path.abspath(a.sdk) if a.sdk else os.path.join(repo, "runtime")
    binary = os.path.join(build, "psprecomp_runtime" + exe)
    new = os.path.join(build, "new") if a.sdk else build   # where the link writes; a developer's build stays as CMake makes it
    linked = os.path.join(new, os.path.basename(binary))
    # x86_level.txt: the launchers compare it with the CPU, an install copied to an older PC must be built again.
    # built_for.json: the wizard compares it with its release.json, so that it notices a game from before an update that did not finish.
    level_file, record, tc_stamp = (os.path.join(build, n) for n in ("x86_level.txt", "built_for.json", "toolchain.sha256"))
    stale_v3 = (binary[:-4] + ".v3.exe") if exe else binary + ".v3"   # of an old two-binary install: the new game would hand over to it
    release = release_id(a.sdk) if a.sdk else None
    tidy = os.environ.get("PSPRECOMP_TIDY") == "1"
    os.makedirs(build, exist_ok=True)
    if a.sdk:
        was = set_aside_files(binary)
        if was and not os.path.lexists(binary):   # the power went between the two renames of put_in_place
            try:
                put_back(was.pop(), binary)
            except OSError as e:
                say("The game from before stays set aside (%s); this build makes a new one" % e)
        for p in was + set_aside_files(stale_v3) + [new]:
            rm(p)
        unknown_game(work, a.sdk, exe)

    # Another compiler, or another one under the same path (an update of the release folder): nothing it made can be used.
    tc_id = ""
    if tc_file and os.path.isfile(os.path.join(os.path.dirname(tc_file), "toolchain.json")):
        tc_id = sha256_files([os.path.join(os.path.dirname(tc_file), "toolchain.json")])
    if os.path.isfile(os.path.join(build, "CMakeCache.txt")) and \
            not (same_path(cache_value(build, "CMAKE_TOOLCHAIN_FILE"), tc_file) and read_file(tc_stamp).strip() == tc_id):
        say("Build dir was configured with a different toolchain; reconfiguring from scratch")
        start_over(build)
    if tc_id:
        write_file(tc_stamp, tc_id + "\n")
    if tc_file:
        env["PSPRECOMP_ZIG_OBJ_CACHE"] = os.path.join(work, ".zig-cache-obj")
        rm(env["PSPRECOMP_ZIG_OBJ_CACHE"])
        if tidy:
            link_cache(env["ZIG_GLOBAL_CACHE_DIR"])

    ovl = ";".join(os.path.join(work, "overlays", n) for n in ("battle", "menu", "extra", "supacc", "xmods"))
    sdk3 = os.path.join(os.path.dirname(os.path.abspath(a.sdk)), "sdk_v3") if a.sdk else ""
    # One compile, not two: on a CPU with x86-64-v3 the game binary itself is the v3 build (sdk_v3); the standard build is only the fallback
    # when that fails (or PSPRECOMP_NO_V3=1, a CPU without v3, no sdk_v3). main.cpp then finds no .v3 next to it and just runs.
    v3_only = bool(a.sdk and not os.environ.get("PSPRECOMP_NO_V3")
                   and os.path.isfile(os.path.join(sdk3, "CMakeLists.txt")) and cpu_has_v3())

    def configure_and_compile(level):
        src_dir = sdk3 if level == "v3" else src
        home = cache_value(build, "CMAKE_HOME_DIRECTORY")
        if home and not same_path(os.path.realpath(home), os.path.realpath(src_dir)):   # the other level's sources: reconfigure from this one
            for n in ("CMakeCache.txt", "CMakeFiles", ".ninja_log", ".ninja_deps"):
                rm(os.path.join(build, n))
        cfg = ["cmake", "-S", src_dir, "-B", build, "-DCMAKE_BUILD_TYPE=Release", "-DPSPRECOMP_OUTPUT_DIR=" + os.path.join(work, "output"),
               "-DPSPRECOMP_OVERLAY_DIRS=" + ovl, "-DPSPRECOMP_X86_LEVEL=" + level]
        if a.sdk:
            cfg.append("-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=" + (new.replace("\\", "/") if os.name == "nt" else new))
        else:
            cfg.append("-DPSPRECOMP_GAME=dissidia")
        if tc_file:
            cfg += ["-G", "Ninja", "-DCMAKE_TOOLCHAIN_FILE=" + tc_file, "-DCMAKE_EXE_LINKER_FLAGS=-s"]   # -s: no symbols in the game
        elif shutil.which("ninja", path=env["PATH"]):
            cfg += ["-G", "Ninja"] if not os.path.isfile(os.path.join(build, "CMakeCache.txt")) else []
        launcher = objcache_setup(work, env, build, level)   # ours works without anything installed and survives the release folder changing
        if launcher:
            cfg += launcher
        elif shutil.which("ccache", path=env["PATH"]):
            cfg.append("-DCMAKE_CXX_COMPILER_LAUNCHER=ccache")
        run(cfg, env=env)

        step(5, "Compiling the game (the long step; about 1.5 GB RAM per job)" + (" for this CPU (x86-64-v3)" if level == "v3" else ""))
        pct = re.compile(r"^\[\s*(\d+)%\]")
        ninja = re.compile(r"^\[(\d+)/(\d+)\]")

        def prog(line):
            m = pct.match(line)
            if m:
                tag("PROGRESS", m.group(1))
                return
            m = ninja.match(line)
            if m and int(m.group(2)):
                tag("PROGRESS", str(100 * int(m.group(1)) // int(m.group(2))))

        run(["cmake", "--build", build, "-j", str(jobs), "--target", "psprecomp_runtime"], env=env, filt=prog)
        if not os.path.isfile(linked):
            die("the build finished but %s is missing" % linked)
        objcache_done(work, env)

    level_built = ""
    if v3_only:
        SOFT = True   # a failure raises here instead of ending the program: the standard build below is the fallback
        try:
            configure_and_compile("v3")
            level_built = "v3"
        except BaseException as e:   # die() raises RuntimeError
            if isinstance(e, KeyboardInterrupt):
                raise
            say("The x86-64-v3 build failed (%s); building the standard version instead." % e)
            rm(linked)
        finally:
            SOFT = False
    if not level_built:
        configure_and_compile("")
        level_built = "baseline"

    try:
        if not rm(stale_v3):
            set_aside(stale_v3)
        rm(stale_v3 + ".tmp")
        if linked != binary:
            put_in_place(linked, binary)
    except OSError as e:
        die("the new game is finished but could not replace the old one (%s): close the game and build again" % e)
    write_file(level_file, level_built + "\n")
    if release:
        write_file(record, json.dumps(dict(release, level=level_built)) + "\n")
    else:
        rm(record)
    say("Game built for: %s" % level_built)
    if linked != binary:
        rm(new)
    if tc_file:
        rm(env["PSPRECOMP_ZIG_OBJ_CACHE"])
    if tidy:
        tidy_work(work)
    tag("DONE", binary)
    say("\nDone: %s\nRun it: %s" % (binary, os.path.join(game, "tools", "run.sh") + " " + work))


def main():
    global PROGRESS
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("workdir")
    ap.add_argument("--sdk")
    ap.add_argument("--repo", default=os.path.abspath(os.path.join(HERE, "..", "..", "..")))
    ap.add_argument("--game", default=os.path.abspath(os.path.join(HERE, "..")))
    ap.add_argument("--psprecomp")
    ap.add_argument("--toolchain")
    ap.add_argument("--allow-system-compiler", action="store_true")
    ap.add_argument("--jobs", type=int, default=0)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--progress", action="store_true")
    ap.add_argument("--no-compile", action="store_true", help="stop after the translation steps (analysis, recompile, overlays)")
    ap.add_argument("--android", nargs="?", const="auto", default=None, metavar="DIR",
                    help="build the Android version (an APK) instead of the desktop game; DIR = the release's android/ folder")
    a = ap.parse_args()
    PROGRESS = a.progress
    safe_output()

    work = os.path.abspath(a.workdir)
    game = os.path.abspath(a.game)
    repo = os.path.abspath(a.repo)
    if not os.path.isdir(work):
        die("workdir %s does not exist (run setup_from_iso.py first)" % work)
    disc = os.path.join(discdir.disc_dir(work, say), "PSP_GAME")
    if discdir.home() and not discdir.has_game(os.path.dirname(disc)):
        die("the game's files are not in %s (the folder was deleted?): pick your game file (.iso / .cso) again to build it from the disc" % os.path.dirname(disc))
    env = dict(os.environ)
    env.setdefault("PYTHONIOENCODING", ":replace")   # safe_output() for the Python tools started here
    # Compile jobs: unless `--jobs N` is given, one per core, and each compile waits in the launcher (objcache.py, the
    # memory gate) until the free memory covers it. Where free memory cannot be read (macOS) or the launcher is off: at
    # most 4. android_build.py has the same rule.
    cpus = os.cpu_count() or 2
    jobs = a.jobs or cpus
    if not a.jobs:
        avail_kb = mem_free_kb()
        if avail_kb and not os.environ.get("PSPRECOMP_NO_OBJCACHE") and not os.environ.get("PSPRECOMP_JOBS_FIXED"):
            env["PSPRECOMP_OBJCACHE_GATE"] = "1"
            say("Compile jobs: up to %d (one per core), started as the free memory allows (%.1f GB free now)" % (jobs, avail_kb / 1048576.0))
        else:
            jobs = max(1, min(cpus, int((avail_kb / 1048576.0 - 1.0) / 1.5))) if avail_kb else min(4, cpus)
            say("Compile jobs: %d (%d cores)" % (jobs, cpus))

    exe = ".exe" if os.name == "nt" else ""
    if a.sdk and not a.android and not a.no_compile:
        unknown_game(work, a.sdk, exe)
    tc_file = None   # the bundle's CMake toolchain file, when --toolchain is a bundle
    if a.toolchain:
        tc = os.path.abspath(a.toolchain)
        if not os.path.isdir(tc):
            die("toolchain %s does not exist" % tc)
        env["PATH"] = os.pathsep.join([os.path.join(tc, "bin"), os.path.join(tc, "cmake", "bin"), env.get("PATH", "")])
        if os.path.isfile(os.path.join(tc, "toolchain.cmake")):
            tc_file = os.path.join(tc, "toolchain.cmake")
            env["ZIG_GLOBAL_CACHE_DIR"] = os.path.join(work, ".zig-cache")   # libc++ etc. are built once per work folder
            env.pop("CC", None)
            env.pop("CXX", None)
        # A macOS bundle (ALPHA, toolchain/build_bundle_macos.py) compiles with the Xcode Command Line Tools' clang: the SDK and
        # Apple's frameworks only come with them.
        if sys.platform == "darwin" and not a.no_compile and \
                subprocess.run(["xcrun", "--find", "clang"], capture_output=True).returncode != 0:
            die("the Xcode Command Line Tools are needed to build the game on a Mac: run  xcode-select --install  in Terminal, "
                "then start the installer again")
        pc = os.path.join(tc, "lib", "pkgconfig")
        if os.path.isdir(pc):
            env["PKG_CONFIG_PATH"] = os.pathsep.join([pc, env.get("PKG_CONFIG_PATH", "")]).rstrip(os.pathsep)
    if a.sdk:
        # ABI guard: the prebuilt core and the code compiled here must come from the same compiler + C++ library.
        sdk_id = os.path.join(os.path.abspath(a.sdk), "toolchain.json")
        if os.path.isfile(sdk_id):
            want = json.load(open(sdk_id))
            if tc_file:
                have = json.load(open(os.path.join(os.path.dirname(tc_file), "toolchain.json")))
                diff = [k for k in ("bundle_version", "platform", "zig_target", "zig") if want.get(k) != have.get(k)]
                if diff:
                    die("the SDK was built with toolchain bundle %s but %s is a different one (differs in %s)" %
                        (json.dumps({k: want.get(k) for k in diff}), a.toolchain, ", ".join(diff)))
            elif not a.allow_system_compiler:
                die("this SDK was built with the release's toolchain bundle (zig %s, %s); pass --toolchain <bundle>" %
                    (want.get("zig"), want.get("zig_target")))

    # ------------------------------------------------------------------ prerequisites
    psprecomp = a.psprecomp or os.path.join(repo, "target", "release", "psprecomp" + exe)
    if not os.path.isfile(psprecomp):
        if not a.psprecomp and shutil.which("cargo", path=env["PATH"]):
            say("Building the psprecomp recompiler (cargo build --release)")
            run(["cargo", "build", "--release"], env=env, cwd=repo)
        if not os.path.isfile(psprecomp):
            die("the recompiler %s was not found (pass --psprecomp, or install Rust to build it)" % psprecomp)
    env["PSPRECOMP_BIN"] = os.path.abspath(psprecomp)   # build_overlay.py runs the recompiler too
    for tool in (() if a.no_compile or a.android else ("cmake",)):
        if not shutil.which(tool, path=env["PATH"]):
            die("%s not found in PATH (a release bundles it; pass --toolchain)" % tool)
    eboot = discdir.eboot_elf(work, say)   # the phone's cleanup removes it; made again from the disc's EBOOT.BIN
    if not eboot:
        die("%s missing: run setup_from_iso.py first" % os.path.join(work, "EBOOT.dec.elf"))

    # ------------------------------------------------------------------ 1. analysis
    step(1, "Rebuilding the analysis from your files")
    shipped = None
    for d in (work, os.path.join(game, "analysis"), HERE):
        if all(os.path.isfile(os.path.join(d, n + ".json.gz")) for n in ANALYSES):
            shipped = d
            break
    have_all = all(os.path.isfile(os.path.join(work, n + ".json")) for n in ANALYSES)
    if shipped is None and not have_all:
        die("no analysis*.json.gz found (looked in %s, %s)" % (work, os.path.join(game, "analysis")))
    sources = {
        "analysis": eboot,
        "analysis_battle": os.path.join(disc, "USRDIR", "DATA", "OVL_BATTLE_APP.ELF"),
        "analysis_menu": os.path.join(disc, "USRDIR", "DATA", "OVL_MENU_APP.ELF"),
        "analysis_extra": os.path.join(disc, "USRDIR", "DATA", "OVL_EXTRA_APP.ELF"),
        "analysis_supacc": os.path.join(disc, "USRDIR", "DATA", "MODULE", "LIBSUPPREACC.PRX"),
    }
    if shipped is not None:
        for n in ANALYSES:
            out = os.path.join(work, n + ".json")
            if os.path.isfile(out) and not a.force and os.path.getmtime(out) >= os.path.getmtime(os.path.join(shipped, n + ".json.gz")):
                continue
            run(PYEXE + ([] if os.environ.get("PYTHONHOME") else ["-I", "-X", "utf8"]) + [os.path.join(HERE, "ship_analysis.py"), "hydrate",   # -I ignores PYTHONIOENCODING
                 os.path.join(shipped, n + ".json.gz"), sources[n], out], env=env)
    for name, lo in (("analysis", 5000), ("analysis_battle", 3000), ("analysis_menu", 3000), ("analysis_extra", 40), ("analysis_supacc", 30)):
        with open(os.path.join(work, name + ".json")) as f:
            n = len(json.load(f)["functions"])
        say("  %-18s %6d functions" % (name, n))
        if n < lo:
            die("%s has only %d functions (expected at least %d): wrong game version?" % (name, n, lo))

    # ------------------------------------------------------------------ 2. recompile + 3. overlays
    stamp = os.path.join(work, ".recompile.stamp")
    fp_inputs = [psprecomp] + [os.path.join(work, n + ".json") for n in ANALYSES] + [os.path.join(game, "game.toml")]
    fp_inputs += sorted(os.path.join(game, f) for f in os.listdir(game) if f.startswith("overlay_") and f.endswith(".toml"))
    fp_inputs.append(os.path.join(HERE, "build_overlay.py"))
    fp = sha256_files(fp_inputs)
    complete = all(os.path.isfile(os.path.join(work, p)) for p in
                   ("output/include/recomp.h", "overlays/battle/dispatch.cpp", "overlays/supacc/dispatch.cpp"))
    old = open(stamp).read().strip() if os.path.isfile(stamp) else ""
    if a.force or old != fp or not complete:
        if os.path.exists(stamp):
            os.remove(stamp)
        step(2, "Translating the game to C++ (recompile)")
        shutil.rmtree(os.path.join(work, "output"), ignore_errors=True)
        renv = dict(env, PSPRECOMP_CROSS_MID="1")
        # Android: the recompiler is a file of the setup app's game part, started through musl's loader (setup/install.cpp android_env)
        loader = [os.environ["PSPRECOMP_EXE_LOADER"]] if os.environ.get("PSPRECOMP_EXE_LOADER") else []
        run(loader + [psprecomp, "recompile", os.path.join(work, "analysis.json"), "--config", os.path.join(game, "game.toml"),
             "-o", os.path.join(work, "output")], env=renv)
        rh = os.path.join(work, "output", "include", "recomp.h")
        if not os.path.isfile(rh):
            die("%s was not generated" % rh)
        with open(rh) as f:
            text = f.read()
        if "#include <cmath>" not in text:
            with open(rh, "w") as f:
                f.write("#include <cmath>\n#include <math.h>\n" + text)
        step(3, "Building the overlay sources")
        shutil.rmtree(os.path.join(work, "overlays"), ignore_errors=True)
        os.makedirs(os.path.join(work, "overlays"))
        bo = os.path.join(HERE, "build_overlay.py")
        ana = os.path.join(work, "analysis.json")
        for idx, prefix, name, extra in ((1, "ovl_battle", "battle", []), (2, "ovl_menu", "menu", []), (3, "ovl_extra", "extra", []),
                                         (0, "supacc", "supacc", ["--module"])):
            run(PYEXE + [bo, str(idx), prefix, os.path.join(work, "analysis_%s.json" % name), ana,
                 os.path.join(work, "overlays", name), os.path.join(game, "overlay_%s.toml" % name)] + extra, env=env)
            if not os.path.isfile(os.path.join(work, "overlays", name, "dispatch.cpp")):
                die("overlay %s was not generated" % name)
        with open(stamp, "w") as f:
            f.write(fp + "\n")
    else:
        step(2, "Translating the game to C++: up to date, skipping (--force to redo)")
        step(3, "Building the overlay sources: up to date, skipping")

    # xdelta (ISO patch) mods that change code: their functions, recompiled into overlays/xmods (always written, empty
    # without such mods, because the runtime links its table; quick, and only changed files are rewritten)
    run(PYEXE + [os.path.join(HERE, "xdelta_mod.py"), "build-code", "--work", work, "--psprecomp", psprecomp,
         "--game", game], env=env)

    if a.no_compile:
        tag("DONE", work)
        return
    if a.android:
        android_build(a, work, env, jobs, exe)
        return

    desktop_build(a, work, game, repo, env, tc_file, jobs, exe)


if __name__ == "__main__":
    main()
