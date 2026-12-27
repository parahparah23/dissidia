#!/usr/bin/env python3
"""Build a platform's release from source: toolchain bundle -> header stub -> runtime core + SDK -> wizard -> assembled release.

  build_release.py --platform linux-x86_64|windows-x86_64 --version V --work DIR
                   [--bundle DIR] [--recompiler FILE] [--jobs N] [--no-archive] [--check-only]
                   [--installer-from DIR | --game-from ARCHIVE]

A release ships two parts (docs/installer.md "Separate installer and game releases"): the installer (the wizard program) and the
game (everything else). A game release reuses the published installer with --installer-from (a dir holding its DissidiaRecomp[.exe]
and component.json: release/fetch_part.py part --component installer); an installer release reuses the published game part with
--game-from (its component archive) and builds only the wizard (steps 1, 4, 5, 7). Without either, both parts are built.

Runs on a Linux host (Windows is cross-built; its recompiler comes from a Windows runner via --recompiler since cargo builds it
natively there). This is what the GitHub workflow runs per platform (.github/workflows/release.yml) and what can be run by hand
to check a release.

  0. checks      release/check_names.py (a name in a Python tool that nothing defines); with --check-only also the self-tests below
  1. bundle      toolchain/build_bundle.py (skipped with --bundle: an existing bundle dir of this platform)
  2. stub        psprecomp recompile --headers-only on the shipped analysis: the four small generated headers the core needs,
                 no game code and no game bytes (CI has no game)
  3. core + SDK  cmake with the bundle's toolchain file; psprecomp_core; cmake --install --component sdk
  4. wizard      setup/ built the same way
  5. assemble    release/assemble.py
  6. build test  release/test_build.py: the assembled folder compiles a small made-up game (not on macOS)
  7. single file release/make_single.py (not on macOS)
"""
import argparse
import gzip
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))
# need no game files, no compiler and no network
SELF_TESTS = ("games/dissidia/tools/test_psp_build.py", "games/dissidia/tools/test_objcache.py", "games/dissidia/tools/test_setup_from_iso.py",
              "games/dissidia/tools/test_discdir.py", "games/dissidia/tools/test_ship_analysis.py", "games/dissidia/tools/test_update_signature.py",
              "games/dissidia/tools/test_update_apply.py", "release/test_components.py", "release/test_mac_parts.py", "toolchain/test_relocate_bundle.py")


def run(cmd, env=None, cwd=None):
    print("$ " + " ".join(cmd), flush=True)
    r = subprocess.run(cmd, env=env, cwd=cwd)
    if r.returncode != 0:
        print("build_release: %s failed (%d)" % (os.path.basename(cmd[0]), r.returncode), file=sys.stderr)
        sys.exit(1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--platform", required=True, choices=["linux-x86_64", "windows-x86_64", "darwin-arm64", "darwin-x86_64"])
    ap.add_argument("--version", help="the game part's version (not with --game-from)")
    ap.add_argument("--work", required=True)
    ap.add_argument("--bundle")
    ap.add_argument("--recompiler")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--no-archive", action="store_true")
    ap.add_argument("--check-only", action="store_true",
                    help="build the runtime core and the setup wizard for the platform, then stop (no recompiler needed, nothing assembled): the pull request check")
    ap.add_argument("--android-sdk", help="an Android SDK dir (ndk, build-tools, platforms; see build_android_sdk.py): adds the Android part to the release")
    ap.add_argument("--installer-from", help="dir with the published installer's DissidiaRecomp[.exe] and component.json: reuse it, build no wizard")
    ap.add_argument("--game-from", help="the published game component archive: reuse it, build only the wizard (an installer release)")
    a = ap.parse_args()
    if a.installer_from and a.game_from:
        sys.exit("build_release: --installer-from and --game-from build nothing new together")
    if not a.game_from and not a.version:
        sys.exit("build_release: --version is needed when the game part is built")
    if a.game_from:   # the folder and Setup carry the game version: the one inside the reused part
        import tarfile, zipfile, json
        g = os.path.abspath(a.game_from)
        if g.endswith(".zip"):
            with zipfile.ZipFile(g) as z:
                cj = json.loads(z.read(next(n for n in z.namelist() if n.count("/") == 1 and n.endswith("/component.json"))))
        else:
            with tarfile.open(g) as t:
                cj = json.load(t.extractfile(next(n for n in t.getnames() if n.count("/") == 1 and n.endswith("/component.json"))))
        if cj.get("component") != "game":
            sys.exit("build_release: %s is not a game part" % g)
        a.version = cj["version"]
        comp = json.load(open(os.path.join(REPO, "release", "components.json")))
        print("build_release: installer %s with the published game part %s" % (comp["installer"]["version"], a.version))
    plat = a.platform
    win = plat.startswith("windows")
    mac = plat.startswith("darwin")   # ALPHA: built natively on a Mac of that architecture (docs/installer.md "macOS releases")
    cross = plat not in ("linux-x86_64", "darwin-arm64", "darwin-x86_64")
    work = os.path.abspath(a.work)
    os.makedirs(work, exist_ok=True)
    j = str(a.jobs)

    # 0. checks
    run([sys.executable, "-I", os.path.join(HERE, "check_names.py")])
    for t in SELF_TESTS if a.check_only else ():
        run([sys.executable, os.path.join(REPO, t)])

    # 1. bundle
    bundle = os.path.abspath(a.bundle) if a.bundle else os.path.join(work, "bundle-" + plat)
    if not a.bundle:
        run([sys.executable, "-I", os.path.join(REPO, "toolchain", "build_bundle_macos.py" if mac else "build_bundle.py"), plat, "--out", bundle,
             "--cache", os.path.join(work, "cache")])
    if a.bundle and not mac:   # a bundle built or cached on another runner / directory: point its generated files at where it is now
        sys.path.insert(0, os.path.join(REPO, "toolchain"))
        import relocate_bundle
        relocate_bundle.relocate(bundle)
    if cross:
        host = bundle + ".host"
        tcfile = os.path.join(host, "toolchain-cross.cmake")
        tools = [os.path.join(host, "bin"), os.path.join(host, "cmake", "bin")]
    else:
        tcfile = os.path.join(bundle, "toolchain.cmake")
        tools = [os.path.join(bundle, "bin"), os.path.join(bundle, "cmake", "bin")]
    if not os.path.isfile(tcfile):
        sys.exit("build_release: %s not found (is --bundle a complete bundle of %s?)" % (tcfile, plat))
    env = dict(os.environ)
    env["PATH"] = os.pathsep.join(tools + [env["PATH"]])
    env["ZIG_GLOBAL_CACHE_DIR"] = os.path.join(work, "zig-cache")

    # the recompiler (a Windows one has to be passed in)
    rec = a.recompiler
    if a.game_from:
        rec = None
    elif not rec:
        if cross and not a.check_only:
            sys.exit("build_release: pass --recompiler for %s (built natively on a Windows runner)" % plat)
        run(["cargo", "build", "--release", "-p", "psp-cli"], cwd=REPO)
        rec = os.path.join(REPO, "target", "release", "psprecomp")
    if rec:
        rec = os.path.abspath(rec)
    sdk = sdk_v3 = stub = None
    if not a.game_from:
        sdk, sdk_v3, stub = build_core(a, plat, win, work, j, rec, tcfile, env)
    wizard = None
    if a.installer_from:
        d = os.path.abspath(a.installer_from)
        wizard = os.path.join(d, "DissidiaRecomp" + (".exe" if win else ""))
        if not os.path.isfile(wizard) or not os.path.isfile(os.path.join(d, "component.json")):
            sys.exit("build_release: %s needs DissidiaRecomp%s and component.json (release/fetch_part.py part --component installer)"
                     % (d, ".exe" if win else ""))
    else:
        wizard = build_wizard(work, plat, win, j, tcfile, env)

    if a.check_only:
        print("build_release: %s core and wizard build (check only)" % plat)
        return

    android_part = None
    if a.android_sdk and not a.game_from:
        android_part = build_android(a, work, cross, bundle, stub, env)

    # 5. assemble
    asm = os.path.join(work, "DissidiaRecomp-%s-%s" % (a.version, plat))
    cmd = [sys.executable, "-I", os.path.join(HERE, "assemble.py"), "--platform", plat,
           "--out", asm, "--wizard", wizard, "--cache", os.path.join(work, "cache")]
    if a.game_from:   # an installer release: the game part as published, a new installer part
        cmd += ["--game-from", os.path.abspath(a.game_from), "--component-archives", "installer"]
        if not mac:   # a Mac release's "setup" is the combined archive (no single file: see below)
            cmd.append("--no-archive")
    else:
        cmd += ["--version", a.version, "--recompiler", rec, "--toolchain", bundle, "--sdk", sdk]
        cmd += ["--component-archives", "game" if a.installer_from else "installer,game"]
        if a.installer_from:
            cmd += ["--installer-meta", os.path.join(os.path.abspath(a.installer_from), "component.json")]
        if a.no_archive:
            cmd.append("--no-archive")
        if android_part:
            cmd += ["--android-part", android_part]
        if sdk_v3:
            cmd += ["--sdk-v3", sdk_v3]
    run(cmd)
    if mac:
        return

    # 6. a small game built with the assembled folder: a file its toolchain or SDK lacks shows here and not on the players' PCs
    if not a.game_from:
        cmd = [sys.executable, "-I", os.path.join(HERE, "test_build.py"), asm, "--work", work, "--jobs", j]
        if cross:   # the release's own programs do not run here
            cmd += ["--tools", bundle + ".host", "--recompiler", os.path.join(REPO, "target", "release", "psprecomp")]
        run(cmd)

    # 7. single-file release: the wizard with the assembled folder appended (setup/payload.h); the archives stay too.
    # Not on macOS: data appended to a signed Mach-O breaks its code signature (arm64 runs only signed code), so a Mac player
    # unpacks the combined archive instead.
    single = os.path.join(work, "DissidiaRecomp-Setup-%s-%s%s" % (a.version, plat, ".exe" if win else ""))
    run([sys.executable, "-I", os.path.join(HERE, "make_single.py"), "--wizard", wizard, "--release-dir", asm,
         "--version", a.version, "-o", single])


def build_core(a, plat, win, work, j, rec, tcfile, env):
    vk = [] if plat.startswith("darwin") else ["-DPSPRECOMP_REQUIRE_VULKAN=ON"]   # no Vulkan on Apple (it would need MoltenVK)
    # 2. header stub
    stub = os.path.join(work, "stub")
    shutil.rmtree(stub, ignore_errors=True)
    os.makedirs(stub)
    ana = os.path.join(stub, "analysis.json")
    with gzip.open(os.path.join(REPO, "games", "dissidia", "analysis", "analysis.json.gz")) as g, open(ana, "wb") as f:
        shutil.copyfileobj(g, f)
    stub_env = dict(os.environ, PSPRECOMP_CROSS_MID="1")   # the player's output is generated with it too (psp_build.py)
    host_rec = rec
    if win:   # a Windows exe cannot run here: use the Linux recompiler for the stub (the headers are platform independent)
        host_rec = os.path.join(REPO, "target", "release", "psprecomp")
        if not os.path.isfile(host_rec):
            run(["cargo", "build", "--release", "-p", "psp-cli"], cwd=REPO)
    run([host_rec, "recompile", ana, "--config", os.path.join(REPO, "games", "dissidia", "game.toml"), "-o",
         os.path.join(stub, "out"), "--headers-only"], env=stub_env)

    # 3. core + SDK
    core = os.path.join(work, "core-" + plat)
    sdk = os.path.join(work, "sdk-" + plat)
    shutil.rmtree(core, ignore_errors=True)
    shutil.rmtree(sdk, ignore_errors=True)
    run(["cmake", "-S", os.path.join(REPO, "runtime"), "-B", core, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DCMAKE_TOOLCHAIN_FILE=" + tcfile, "-DPSPRECOMP_OUTPUT_DIR=" + os.path.join(stub, "out"),
         "-DPSPRECOMP_RELEASE_VERSION=" + a.version] + vk, env=env)   # fail instead of shipping an OpenGL-only release (v0.1.10 did)
    run(["cmake", "--build", core, "-j", j, "--target", "psprecomp_core"], env=env)
    run(["cmake", "--install", core, "--component", "sdk", "--prefix", sdk], env=env)
    # Frame generation's helper programs, separate from the core (one of them is GPL-3.0). psprecomp-fg-mako is for Windows only
    # (on Linux the game runs MAKO FG's own host) and needs a glslangValidator on this machine: without one its target does not
    # exist and the release fails here.
    if plat in ("linux-x86_64", "windows-x86_64"):
        run(["cmake", "--build", core, "-j", j, "--target", "psprecomp-fg-lsfg"] + (["psprecomp-fg-mako"] if win else []), env=env)
        run(["cmake", "--install", core, "--component", "fg", "--prefix", sdk], env=env)

    # 3b. x86-64 desktop (Linux, Windows): the same core again with -march=x86-64-v3 (sdk_v3). The player's build compiles the game ONCE: against
    # this one on a v3 CPU (psp_build.py; build/x86_level.txt = v3), against the standard sdk otherwise or when the v3 build fails.
    sdk_v3 = None
    if plat in ("linux-x86_64", "windows-x86_64"):
        core3 = os.path.join(work, "core-v3-" + plat)
        sdk_v3 = os.path.join(work, "sdk_v3-" + plat)
        shutil.rmtree(core3, ignore_errors=True)
        shutil.rmtree(sdk_v3, ignore_errors=True)
        run(["cmake", "-S", os.path.join(REPO, "runtime"), "-B", core3, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
             "-DCMAKE_TOOLCHAIN_FILE=" + tcfile, "-DPSPRECOMP_OUTPUT_DIR=" + os.path.join(stub, "out"), "-DPSPRECOMP_X86_LEVEL=v3",
             "-DPSPRECOMP_REQUIRE_VULKAN=ON", "-DPSPRECOMP_RELEASE_VERSION=" + a.version], env=env)
        run(["cmake", "--build", core3, "-j", j, "--target", "psprecomp_core"], env=env)
        run(["cmake", "--install", core3, "--component", "sdk", "--prefix", sdk_v3], env=env)
    return sdk, sdk_v3, stub


def build_wizard(work, plat, win, j, tcfile, env):
    # 4. wizard
    wiz = os.path.join(work, "setup-" + plat)
    shutil.rmtree(wiz, ignore_errors=True)
    strip = [] if plat.startswith("darwin") else ["-DCMAKE_EXE_LINKER_FLAGS=-s"]   # (ld64: -s is obsolete; the Mac wizard stays as linked)
    run(["cmake", "-S", os.path.join(REPO, "setup"), "-B", wiz, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DCMAKE_TOOLCHAIN_FILE=" + tcfile] + strip, env=env)
    run(["cmake", "--build", wiz, "-j", j], env=env)
    return os.path.join(wiz, "psprecomp_setup" + (".exe" if win else ""))


def build_android(a, work, cross, bundle, stub, env):
    # 4b. Android part (the same for every platform's archive: arm64 libraries built with the NDK, built once per work dir)
    if True:
        android_part = os.path.join(work, "android-part")
        stamp = os.path.join(android_part, "java.sha1")   # the skeleton's extra Java sources (android/game_java): a change rebuilds the part
        import glob, hashlib
        h = hashlib.sha1()
        # also the manifest, launch theme and skeleton tool: a new permission (VIBRATE) must not keep an old skeleton
        skel_src = glob.glob(os.path.join(REPO, "android", "game_java", "**", "*.java"), recursive=True) + \
            glob.glob(os.path.join(REPO, "android", "game_res", "**", "*"), recursive=True) + \
            [os.path.join(REPO, "android", "hello", "AndroidManifest.xml"), os.path.join(REPO, "android", "vr", "AndroidManifest.xml"),
             os.path.join(REPO, "android", "vr", "gpu_driver.zip"), os.path.join(REPO, "android", "versions.json"), os.path.join(REPO, "android", "make_skeleton.py")]
        for f in sorted(x for x in skel_src if os.path.isfile(x)):
            h.update(os.path.relpath(f, REPO).encode()); h.update(open(f, "rb").read())
        if os.path.isfile(os.path.join(android_part, "android.json")) and (open(stamp).read().strip() if os.path.isfile(stamp) else "") != h.hexdigest():
            print("build_release: the APK skeleton sources (android/game_java, game_res, manifest) changed since the Android part was built: rebuilding it")
            shutil.rmtree(android_part)
        if not os.path.isfile(os.path.join(android_part, "android.json")):
            run([sys.executable, "-I", os.path.join(HERE, "build_android_sdk.py"), "--sdk", a.android_sdk, "--cache", os.path.join(work, "cache"),
                 "--cmake", shutil.which("cmake", path=env["PATH"]) if not cross else os.path.join(bundle + ".host", "cmake", "bin", "cmake"),
                 "--ninja", shutil.which("ninja", path=env["PATH"]),
                 "--stub", os.path.join(stub, "out"), "--work", os.path.join(work, "android-work"), "--out", android_part], env=env)
            open(stamp, "w").write(h.hexdigest() + "\n")
    return android_part

if __name__ == "__main__":
    main()
