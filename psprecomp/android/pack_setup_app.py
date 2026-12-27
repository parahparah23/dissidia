#!/usr/bin/env python3
"""Assemble the Android setup app's two parts (docs/installer.md "Separate installer and game releases", Android):

  pack_setup_app.py shell --skeleton APK --engine SO --zig-tree DIR --python-tree DIR --musl FILE --pspdecrypt FILE
                          [--patchelf PATCHELF] [--update-key FILE] -o setup.apk
  pack_setup_app.py game  --android-part DIR --ndk NDK --zig-tree DIR --psprecomp FILE --version V [--game DIR]
                          [--update-key FILE] -o DissidiaRecomp-game-<V>-android-aarch64.zip

shell: the APK, i.e. the installer part's android-aarch64 platform (version = release/components.json installer.version, the APK's
versionCode comes from it). It holds what the app needs before any game part is there, and every program it executes: Android runs
programs only from the app's lib folder (since Android 10), so they go into lib/arm64-v8a/ as lib*.so: libzig.so (zig, static, clang +
lld in one), libpspdecrypt.so, libpython.so (python-build-standalone, musl; its interpreter is patched to
/data/data/org.psprecomp.setup/files/ld-musl, a link the app makes to libmusl.so = Alpine's musl loader), libsetupcore.so (the install
engine behind the app's Java pages, android/build_setup_app.py). lib/arm64-v8a/libshell.so is a zip the app unpacks on its first start
into files/shell-<hash>/: python/ (Python's library) and updater/ (android/setup/updater/update_check.py, ed25519.py, update_key.pub,
shell.json), so the app can check signed manifests and download the game part.

game: the game part's android-aarch64 platform, a zip the app downloads and unpacks into files/game-<V>/: android/ (the Android core +
libraries, zig's lib, the NDK sysroot, bin/psprecomp = the recompiler, a dynamically linked musl program the app runs through
libmusl.so, build_fingerprint.txt), game/ (the game's tools and analysis) and component.json. Standard library only (+ patchelf).
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, tempfile, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))
sys.path.insert(0, os.path.join(REPO, "release"))
from assemble import game_keep  # noqa: E402  (one list of game files for the desktop release and this part)
SYSROOT = "toolchains/llvm/prebuilt/linux-x86_64/sysroot"
CLANG_RT = "toolchains/llvm/prebuilt/linux-x86_64/lib/clang/18/lib/linux"
INTERP = "/data/data/org.psprecomp.setup/files/ld-musl"
PLAT = "android-aarch64"


def add_tree(z, src, arc, skip=lambda rel: False):
    for dp, dns, fns in os.walk(src):
        dns[:] = sorted(d for d in dns if not skip(os.path.relpath(os.path.join(dp, d), src).replace("\\", "/") + "/"))
        for fn in sorted(fns):
            p = os.path.join(dp, fn)
            rel = os.path.relpath(p, src).replace("\\", "/")
            if skip(rel) or os.path.islink(p):
                continue
            z.write(p, arc + "/" + rel)


def components():
    return json.load(open(os.path.join(REPO, "release", "components.json")))


def commit():
    return os.environ.get("GITHUB_SHA") or subprocess.run(["git", "-C", REPO, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def cmd_shell(a):
    work = tempfile.mkdtemp(prefix="setupapk-")
    inst = components()["installer"]
    shell_zip = os.path.join(work, "shell.zip")
    with zipfile.ZipFile(shell_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        # Python's library (no tests, GUI toolkits, pip: not needed by the build tools)
        pyskip = lambda rel: rel.startswith(("bin/", "share/", "include/", "lib/itcl", "lib/tcl", "lib/tk", "lib/thread", "lib/libpython", "lib/python3.13/test/",
                                             "lib/python3.13/idlelib/", "lib/python3.13/tkinter/", "lib/python3.13/ensurepip/", "lib/python3.13/site-packages/",
                                             "lib/python3.13/turtledemo/", "lib/python3.13/config-")) or rel.endswith(("libtcl9.0.so", "libtk9.0.so", "_tkinter.cpython-313-aarch64-linux-musl.so")) or "/__pycache__/" in "/" + rel or rel.endswith(".pyc")
        add_tree(z, a.python_tree, "python", pyskip)
        z.write(os.path.join(HERE, "setup", "updater", "update_check.py"), "updater/update_check.py")
        z.write(os.path.join(REPO, "games", "dissidia", "tools", "ed25519.py"), "updater/ed25519.py")
        keyfile = a.update_key or os.path.join(REPO, "games", "dissidia", "update_key.pub")   # the app only accepts manifests signed with this key
        if os.path.isfile(keyfile):
            z.write(keyfile, "updater/update_key.pub")
        z.writestr("updater/shell.json", json.dumps({"version": inst["version"], "layout_api": int(inst["layout_api"]), "commit": commit()}, indent=1) + "\n")

    # the python executable with the app's loader as interpreter
    py = os.path.join(work, "libpython.so")
    shutil.copy2(os.path.join(a.python_tree, "bin", "python3.13"), py)
    subprocess.check_call([a.patchelf, "--set-interpreter", INTERP, py])

    libs = [("libsetupcore.so", a.engine), ("libzig.so", os.path.join(a.zig_tree, "zig")), ("libpspdecrypt.so", a.pspdecrypt),
            ("libpython.so", py), ("libmusl.so", a.musl), ("libshell.so", shell_zip)]
    cmd = [sys.executable, "-I", os.path.join(HERE, "apk_pack.py"), "--skeleton", a.skeleton, "--key", os.path.join(HERE, "debug_key.json"), "-o", a.output]
    for name, path in libs:
        cmd += ["--lib", "lib/arm64-v8a/%s=%s" % (name, path)]
    subprocess.check_call(cmd)
    # what make_manifest.py lists it as: the installer part's Android platform
    json.dump({"component": "installer", "version": inst["version"], "platform": PLAT, "layout_api": int(inst["layout_api"]), "commit": commit()},
              open(a.output + ".component.json", "w"), indent=1, sort_keys=True)
    shutil.rmtree(work, ignore_errors=True)
    print("setup app (shell):", a.output, "%.0f MB" % (os.path.getsize(a.output) / 1e6))


def cmd_game(a):
    ap_ = a.android_part
    v = json.load(open(os.path.join(ap_, "versions.json")))
    # what the translated + compiled game depends on: when it differs from the fingerprint of the last build on the phone, the game is
    # built again. zig itself is in the APK: its pin (versions.json) stands for it.
    fp_inputs = [("libpsprecomp.so", a.psprecomp), ("android/versions.json", os.path.join(ap_, "versions.json")),
                 ("core", os.path.join(ap_, "sdk", "lib", "libpsprecomp_core.a"))]
    for fn in ("libSDL2.so", "libfreetype.a", "libavcodec.a", "libavutil.a"):
        q = os.path.join(ap_, "deps", "deps", "lib", fn)
        if os.path.isfile(q):
            fp_inputs.append(("deps/" + fn, q))
    # frame generation's helpers and licence texts (release/build_android_sdk.py): a helper-only change builds the game again
    fp_inputs += [("fg/bin/" + fn, os.path.join(ap_, "fg", "bin", fn)) for fn in ("libpsprecomp-fg-lsfg.so", "libpsprecomp-fg-mako.so")]
    # what only the headset app carries
    fp_inputs += [("vr/" + fn, os.path.join(ap_, "vr", fn)) for fn in ("libopenxr_loader.so", "gpu_driver.zip")]
    tmp = a.output + ".partial"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        add_tree(z, os.path.join(ap_, "sdk"), "android/sdk")
        add_tree(z, os.path.join(ap_, "deps"), "android/deps")
        add_tree(z, os.path.join(ap_, "apk"), "android/apk")
        add_tree(z, os.path.join(ap_, "fg"), "android/fg")
        add_tree(z, os.path.join(ap_, "vr"), "android/vr")
        for f in ("versions.json", "android.json", "libc++_shared.so", "shaders.pack"):
            if os.path.isfile(os.path.join(ap_, f)):
                z.write(os.path.join(ap_, f), "android/" + f)
        z.write(a.psprecomp, "android/bin/psprecomp")
        # zig's own library directory: its clang headers and std (the compiler looks for them next to ZIG_LIB_DIR)
        for sub in ("include", "std"):
            add_tree(z, os.path.join(a.zig_tree, "lib", sub), "android/zig-lib/" + sub)
        # the NDK sysroot, arm64 only: headers (with libc++) and the libraries of the pinned API level
        sysroot = os.path.join(a.ndk, SYSROOT)
        add_tree(z, os.path.join(sysroot, "usr", "include"), "android/ndk/" + SYSROOT + "/usr/include")
        lib = os.path.join(sysroot, "usr", "lib", "aarch64-linux-android")
        api = str(v["api"])
        for fn in sorted(os.listdir(lib)):
            if os.path.isfile(os.path.join(lib, fn)):
                z.write(os.path.join(lib, fn), "android/ndk/" + SYSROOT + "/usr/lib/aarch64-linux-android/" + fn)
        add_tree(z, os.path.join(lib, api), "android/ndk/" + SYSROOT + "/usr/lib/aarch64-linux-android/" + api)
        rt = os.path.join(a.ndk, CLANG_RT)
        for src, name in ((rt + "/libclang_rt.builtins-aarch64-android.a", "libclang_rt.builtins-aarch64-android.a"),
                          (rt + "/aarch64/libunwind.a", "libunwind.a"), (rt + "/aarch64/libatomic.a", "libatomic.a")):
            z.write(src, "android/ndk/clang-rt/" + name)
        z.writestr("android/ndk/.psprecomp-ndk", v["ndk"]["version"] + "\n")
        # the game's files: the same list as the desktop release (release/assemble.py game_keep), so the tools find what they need
        for dp, dns, fns in os.walk(a.game):
            dns[:] = sorted(d for d in dns if d not in ("__pycache__", ".venv"))
            for fn in sorted(fns):
                rel = os.path.relpath(os.path.join(dp, fn), a.game).replace("\\", "/")
                if game_keep(rel):
                    z.write(os.path.join(dp, fn), "game/" + rel)
                    fp_inputs.append(("game/" + rel, os.path.join(dp, fn)))
        keyfile = a.update_key or os.path.join(a.game, "update_key.pub")
        if os.path.isfile(keyfile):
            z.write(keyfile, "game/update_key.pub")
        h = hashlib.sha256()
        for name, path in sorted(fp_inputs):
            h.update(name.encode() + b"\0" + sha256(path).encode() + b"\0")
        fingerprint = h.hexdigest()
        z.writestr("android/build_fingerprint.txt", fingerprint + "\n")
        z.writestr("component.json", json.dumps({"component": "game", "version": a.version, "platform": PLAT, "commit": commit(),
                                                 "min_layout_api": int(components()["game"]["min_layout_api"]),
                                                 "build_fingerprint": fingerprint}, indent=1, sort_keys=True) + "\n")
    os.replace(tmp, a.output)
    print("game part (android):", a.output, "%.0f MB" % (os.path.getsize(a.output) / 1e6))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("shell")
    for n in ("skeleton", "engine", "zig-tree", "python-tree", "musl", "pspdecrypt"):
        s.add_argument("--" + n, required=True)
    s.add_argument("--patchelf", default="patchelf")
    g = sub.add_parser("game")
    for n in ("android-part", "ndk", "zig-tree", "psprecomp", "version"):
        g.add_argument("--" + n, required=True)
    g.add_argument("--game", default=os.path.join(REPO, "games", "dissidia"))
    for p in (s, g):
        p.add_argument("--update-key", help="the public key manifests must be signed with (default: games/dissidia/update_key.pub); tests only")
        p.add_argument("-o", "--output", required=True)
    a = ap.parse_args()
    return cmd_shell(a) if a.cmd == "shell" else cmd_game(a)


if __name__ == "__main__":
    main()
