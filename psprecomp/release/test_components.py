#!/usr/bin/env python3
"""Host test of the installer / game split (docs/installer.md "Separate installer and game releases"), with fake builds and no network:

  1. release A builds both parts (the first release after the split): combined archive + both component archives + manifest
  2. release B builds only the game (new recompiler), reusing A's installer: update.py --components updates only the game part
  3. release C builds only the installer (new wizard) from B's game archive: only the wizard is replaced
  4. an install from before the split (release.json without "components") follows the old path (combined archive) once, then
     updates by parts; the new updater on such an install also works directly
  5. Android: the setup app (APK, the installer part's android-aarch64) and the game part (zip) in the manifest across a first split
     release, a game-only and an app-only release, the key apps from before the split read, and the app's update checker
     (android/setup/updater/update_check.py): first start, a part-only update, an app-only update, signatures, layout
  6. what a release leaves out of the compiler bundle (assemble.py toolchain_skip)

  python3 release/test_components.py        (Linux; writes under $TMPDIR)
"""
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
IV = json.load(open(os.path.join(HERE, "components.json")))["installer"]["version"]   # the installer part is built at the repo's version
NEXT = ".".join(IV.split(".")[:2] + [str(int(IV.split(".")[2]) + 1)])   # a newer installer than the repo's
REPO = os.path.abspath(os.path.join(HERE, ".."))
UPDATE = os.path.join(REPO, "games", "dissidia", "tools", "update.py")
PLAT = "linux-x86_64"
# files of a bundle: in no release / in every release / only in the Windows one / only in the Linux one / dropped although a Mac keeps them
NEVER = ("cmake/doc/cmake-4.4/cmsys/Copyright.txt", "cmake/man/man1/cmake.1", "cmake/share/cmake-4.4/Help/manual/cmake.1.rst", "zig/doc/langref.html", "zig/zig.pdb")
ALWAYS = ("toolchain.cmake", "deps.cmake", "bin/ninja", "bin/zig-cc.exe", "bin/pspdecrypt", "cmake/bin/cmake", "cmake/bin/cmake.exe",
          "cmake/share/cmake-4.4/Modules/CTest.cmake", "cmake/share/cmake-4.4/Templates/CTestScript.cmake.in", "zig/zig", "zig/LICENSE", "zig/lib/std/std.zig",
          "zig/lib/compiler_rt.zig", "zig/lib/include/immintrin.h", "zig/lib/libcxx/include/vector", "zig/lib/libcxxabi/src/cxa_guard.cpp",
          "zig/lib/libunwind/src/libunwind.cpp", "zig/lib/libc/README.md", "deps/include/SDL2/SDL_vulkan.h", "deps/include/libavcodec/vulkan_video.h",
          "deps/lib/libglslang.a")
WINDOWS = ("zig/lib/libc/mingw/crt/crtexe.c", "zig/lib/libc/include/any-windows-any/windows.h")
LINUX = ("zig/lib/libc/glibc/abilists", "zig/lib/libc/include/any-linux-any/linux/futex.h", "zig/lib/libc/include/generic-glibc/stdio.h",
         "zig/lib/libc/include/x86-linux-any/asm/unistd.h", "zig/lib/libc/include/x86-linux-gnu/bits/wordsize.h")
MAC_ONLY = ("cmake/bin/ctest", "cmake/bin/cpack.exe", "cmake/bin/cmake-gui.exe", "zig/lib/libtsan/interception/interception.h", "zig/lib/libc/musl/src/math/sin.c",
            "zig/lib/libc/darwin/libSystem.tbd", "zig/lib/libc/include/aarch64-linux-gnu/bits/wordsize.h", "deps/include/vulkan/vulkan_core.h",
            "deps/include/vk_video/vulkan_video_codecs_common.h")
fails = 0


def check(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        fails += 1


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode != 0:
        print(r.stdout + r.stderr)
        raise SystemExit("failed: " + " ".join(cmd))
    return r.stdout


def fake_toolchain(d):
    meta = {"bundle_version": 9, "platform": PLAT, "zig_target": "x86_64-linux-gnu.2.28", "zig": "0.0"}
    for sub in ("tc", "sdk"):
        os.makedirs(os.path.join(d, sub, "bin"), exist_ok=True)
        json.dump(meta, open(os.path.join(d, sub, "toolchain.json"), "w"))
    for rel in NEVER + ALWAYS + WINDOWS + LINUX + MAC_ONLY:
        os.makedirs(os.path.dirname(os.path.join(d, "tc", rel)), exist_ok=True)
        open(os.path.join(d, "tc", rel), "w").write("bundle\n")
    open(os.path.join(d, "sdk", "lib.a"), "w").write("core\n")
    open(os.path.join(d, "tc", "bin", "zig"), "w").write("zig\n")
    os.symlink("zig", os.path.join(d, "tc", "bin", "cc"))   # the bundle has links: they must survive a reused game part
    return os.path.join(d, "tc"), os.path.join(d, "sdk")


def assemble(work, name, args):
    out = os.path.join(work, name)
    run([sys.executable, os.path.join(HERE, "assemble.py"), "--platform", PLAT, "--out", out, "--cache", os.path.join(work, "cache")] + args,
        env=dict(os.environ, PSPRECOMP_MANIFEST_URL="file:///nowhere"))
    return out


def manifest(assets, version, previous=None):
    cmd = [sys.executable, os.path.join(HERE, "make_manifest.py"), "--repo", "x/y", "--assets", assets, "--base-url", "file://" + assets,
           "-o", os.path.join(assets, "manifest.json")]
    if version:
        cmd += ["--version", version]
    if previous:
        cmd += ["--previous", previous]
    run(cmd)
    return os.path.join(assets, "manifest.json")


def install(archive, root):
    with tarfile.open(archive) as t:
        top = t.getnames()[0].split("/")[0]
        t.extractall(os.path.dirname(root))
    os.rename(os.path.join(os.path.dirname(root), top), root)


def updater(root, cmd, m, components=True):
    key = os.path.join(root, "game", "update_key.pub")   # the fake manifests are not signed
    if os.path.exists(key):
        os.remove(key)
    return run([sys.executable, UPDATE, cmd, "--root", root, "--manifest", "file://" + m] + (["--components"] if components else [])).strip()


def rj(root):
    return json.load(open(os.path.join(root, "release.json")))


def android_cases(base):
    import zipfile
    sys.path.insert(0, os.path.join(REPO, "games", "dissidia", "tools"))
    import ed25519
    AP = "android-aarch64"

    def apk(d, v):
        f = os.path.join(d, "DissidiaRecomp-Setup-%s-android.apk" % v)
        open(f, "w").write("apk %s\n" % v)
        json.dump({"component": "installer", "version": v, "platform": AP, "layout_api": 1, "commit": "a1"}, open(f + ".component.json", "w"))

    def gpart(d, v, fp, min_layout=1):
        with zipfile.ZipFile(os.path.join(d, "DissidiaRecomp-game-%s-%s.zip" % (v, AP)), "w") as z:
            z.writestr("component.json", json.dumps({"component": "game", "version": v, "platform": AP, "min_layout_api": min_layout,
                                                     "build_fingerprint": fp, "commit": "g1"}))
            z.writestr("android/build_fingerprint.txt", fp + "\n")

    # the published manifest of a release from before the split: an APK with everything under the old key
    P0 = os.path.join(base, "android-p0.json")
    json.dump({"schema": 1, "version": "0.1.39", "platforms": {AP: {"asset": "DissidiaRecomp-Setup-0.1.39-android.apk", "url": "old://apk",
               "sha256": "0" * 64, "size": 1, "build_fingerprint": "fp0"}, PLAT: {"asset": "x", "url": "old://linux"}}}, open(P0, "w"))
    R1 = os.path.join(base, "R1"); os.makedirs(R1); apk(R1, "1.0.0"); gpart(R1, "0.3.0", "fp1")
    m1 = json.load(open(manifest(R1, "0.3.0", P0)))
    ci, cg = m1["components"]["installer"], m1["components"]["game"]
    check(ci["version"] == "1.0.0" and ci["platforms"][AP]["url"].startswith("file://" + R1 + "/DissidiaRecomp-Setup-1.0.0"), "android R1: the app is the installer's android-aarch64")
    check(cg["platforms"][AP]["build_fingerprint"] == "fp1" and cg["platforms"][AP]["asset"].endswith("-android-aarch64.zip"), "android R1: the game part, with its fingerprint")
    old = m1["platforms"][AP]
    # ("version", which those apps compare with theirs, comes from the desktop combined archives every game release builds)
    check(old["url"] == ci["platforms"][AP]["url"] and old["build_fingerprint"] == "fp1",
          "android R1: apps from before the split are offered the new app (the built game sees the new fingerprint)")
    check(m1["platforms"][PLAT]["url"] == "old://linux", "android R1: the desktop keys of the previous release kept")

    R2 = os.path.join(base, "R2"); os.makedirs(R2); gpart(R2, "0.3.1", "fp2")
    mf2 = manifest(R2, "0.3.1", os.path.join(R1, "manifest.json")); m2 = json.load(open(mf2))
    check(m2["components"]["installer"]["platforms"][AP]["url"].startswith("file://" + R1 + "/"), "android R2 (game only): the app still points at R1")
    check(m2["components"]["game"]["platforms"][AP]["url"].startswith("file://" + R2 + "/"), "android R2: the new game part")
    check(m2["platforms"][AP]["url"].startswith("file://" + R1 + "/") and m2["platforms"][AP]["build_fingerprint"] == "fp2",
          "android R2: the old key: R1's app, R2's fingerprint")

    R3 = os.path.join(base, "R3"); os.makedirs(R3); apk(R3, "1.0.1")
    mf3 = manifest(R3, None, mf2); m3 = json.load(open(mf3))
    check(m3["components"]["game"]["platforms"][AP]["url"].startswith("file://" + R2 + "/") and m3["components"]["installer"]["version"] == "1.0.1"
          and m3["platforms"][AP]["url"].startswith("file://" + R3 + "/"), "android R3 (app only): the game part points at R2, the app at R3")

    # the app's checker, as the APK ships it (pack_setup_app.py shell): updater/ with ed25519.py, the key and shell.json
    up = os.path.join(base, "updater"); os.makedirs(up)
    shutil.copy2(os.path.join(REPO, "android", "setup", "updater", "update_check.py"), up)
    shutil.copy2(os.path.join(REPO, "games", "dissidia", "tools", "ed25519.py"), up)
    seed = bytes(range(1, 33))
    open(os.path.join(up, "update_key.pub"), "w").write(ed25519.public_key(seed).hex() + "\n")
    json.dump({"version": "1.0.0", "layout_api": 1}, open(os.path.join(up, "shell.json"), "w"))
    UC = os.path.join(up, "update_check.py")

    def plan(m, game, sign=True):
        f = os.path.join(base, "uc.json"); json.dump(m, open(f, "w"))
        body = open(f, "rb").read()
        open(f + ".sig", "w").write(ed25519.sign(seed, body if sign else body + b"x").hex() + "\n")
        return run([sys.executable, "-I", UC, "check", "--manifest", f, "--sig", f + ".sig", "--game", game]).strip().split("\n")

    out = plan(m1, "")
    check(len(out) == 1 and out[0].startswith("UPDATE part=game version=0.3.0 current=- ") and "fingerprint=fp1" in out[0], "checker: first start downloads the game part (%s)" % out)
    out = plan(m2, "0.3.0")
    check(len(out) == 1 and out[0].startswith("UPDATE part=game version=0.3.1 current=0.3.0 "), "checker: a game-only release is a part download, no APK (%s)" % out)
    out = plan(m3, "0.3.1")
    check(len(out) == 1 and out[0].startswith("UPDATE part=installer version=1.0.1 current=1.0.0 "), "checker: an app-only release is one APK, no game download (%s)" % out)
    out = plan(m2, "0.3.1")
    check(out == ["NOUPDATE current=1.0.0"], "checker: up to date (%s)" % out)
    out = plan(m2, "0.3.0", sign=False)
    check(out[0].startswith("ERROR") and "signature" in out[0], "checker: a bad signature is refused (%s)" % out)
    need = json.loads(json.dumps(m2)); need["components"]["game"]["min_layout_api"] = 2
    out = plan(need, "0.3.0")
    check(out[0].startswith("ERROR") and "newer setup app" in out[0], "checker: a game part needing a newer app, none published (%s)" % out)
    need3 = json.loads(json.dumps(m3)); need3["components"]["game"]["min_layout_api"] = 2; need3["components"]["game"]["version"] = "0.3.2"
    out = plan(need3, "0.3.1")
    check(len(out) == 1 and "part=installer" in out[0], "checker: ... with a newer app published: the app first (%s)" % out)
    z = os.path.join(R2, "DissidiaRecomp-game-0.3.1-%s.zip" % AP); e = m2["components"]["game"]["platforms"][AP]
    check(run([sys.executable, "-I", UC, "verify", "--file", z, "--sha256", e["sha256"], "--size", str(e["size"])]).strip() == "OK", "checker verify: the download matches")
    bad = os.path.join(base, "bad.zip"); open(bad, "w").write("x")
    r = subprocess.run([sys.executable, "-I", UC, "verify", "--file", bad, "--sha256", e["sha256"], "--size", "1"], capture_output=True, text=True)
    check(r.returncode == 1 and not os.path.exists(bad), "checker verify: a mismatch is deleted")
    got = os.path.join(base, "fetched.apk")
    run([sys.executable, "-I", os.path.join(HERE, "fetch_part.py"), "android", "--manifest", mf3, "-o", got])
    check(open(got).read() == "apk 1.0.1\n", "fetch_part android: the published app (the installer's APK)")


def trim_cases(release):
    from assemble import toolchain_skip
    for plat, keeps in (("windows-x86_64", ALWAYS + WINDOWS), ("linux-x86_64", ALWAYS + LINUX), ("darwin-arm64", ALWAYS + WINDOWS + LINUX + MAC_ONLY)):
        wrong = [rel for rel in NEVER + ALWAYS + WINDOWS + LINUX + MAC_ONLY if toolchain_skip(rel, plat) == (rel in keeps)]
        check(not wrong, "%s: what a release leaves out of the bundle %s" % (plat, wrong))
    tc = os.path.join(release, "toolchain")
    got = {os.path.relpath(os.path.join(dp, fn), tc) for dp, _, fns in os.walk(tc) for fn in fns}
    check(got == set(ALWAYS + LINUX) | {"toolchain.json", "bin/zig", "bin/cc"}, "the assembled release holds the rest of the bundle, without empty folders")
    check(not [dp for dp, dns, fns in os.walk(tc) if not dns and not fns], "... and no empty folders")
    check(sorted(rj(release)["files"]) == sorted(os.path.relpath(os.path.join(dp, fn), release) for dp, _, fns in os.walk(release) for fn in fns
                                                 if fn != "release.json" and not os.path.islink(os.path.join(dp, fn))), "... and its list names exactly its files")


def main():
    base = tempfile.mkdtemp(prefix="test_components_", dir=os.environ.get("TMPDIR"))
    tc, sdk = fake_toolchain(base)
    w1 = os.path.join(base, "wizard1"); open(w1, "w").write("wizard one\n")
    w2 = os.path.join(base, "wizard2"); open(w2, "w").write("wizard two\n")
    r1 = os.path.join(base, "rec1"); open(r1, "w").write("recompiler one\n")
    r2 = os.path.join(base, "rec2"); open(r2, "w").write("recompiler two\n")

    # A: both parts
    A = os.path.join(base, "A"); os.makedirs(A)
    outA = assemble(A, "DissidiaRecomp-0.2.0-" + PLAT, ["--version", "0.2.0", "--wizard", w1, "--recompiler", r1, "--toolchain", tc, "--sdk", sdk,
                                                        "--component-archives", "installer,game"])
    trim_cases(outA)
    mA = manifest(A, "0.2.0")
    ma = json.load(open(mA))
    check(ma["version"] == "0.2.0" and PLAT in ma["platforms"], "A: keys for installs from before the split")
    check(ma["components"]["installer"]["version"] == IV and ma["components"]["game"]["version"] == "0.2.0", "A: both parts in the manifest")
    gA = os.path.join(A, "DissidiaRecomp-game-0.2.0-%s.tar.xz" % PLAT)
    with tarfile.open(gA) as t:
        names = t.getnames()
    check(not any(n.endswith("/DissidiaRecomp") for n in names) and any(n.endswith("/bin/psprecomp") for n in names), "A: game archive has no wizard")
    check(any(n.endswith("/toolchain/bin/cc") for n in names), "A: game archive keeps the bundle's symlinks")

    root = os.path.join(base, "install"); install(os.path.join(A, "DissidiaRecomp-0.2.0-%s.tar.xz" % PLAT), root)
    check(rj(root)["components"]["installer"]["version"] == IV, "A installed: release.json knows its parts")
    check(updater(root, "check", mA).startswith("NOUPDATE"), "A installed: no update against A")

    # B: game only, A's installer reused
    B = os.path.join(base, "B"); os.makedirs(B)
    im = os.path.join(base, "installer-meta.json")
    with tarfile.open(os.path.join(A, "DissidiaRecomp-installer-%s-%s.tar.xz" % (IV, PLAT))) as t:
        open(im, "wb").write(t.extractfile(next(n for n in t.getnames() if n.endswith("/component.json"))).read())
    assemble(B, "DissidiaRecomp-0.2.1-" + PLAT, ["--version", "0.2.1", "--wizard", w1, "--recompiler", r2, "--toolchain", tc, "--sdk", sdk,
                                                 "--installer-meta", im, "--component-archives", "game"])
    mB = manifest(B, "0.2.1", mA)
    mb = json.load(open(mB))
    check(mb["components"]["installer"]["platforms"][PLAT]["url"].startswith("file://" + A + "/"), "B: the installer entry points at release A")
    check(mb["components"]["game"]["version"] == "0.2.1", "B: the new game part")
    line = updater(root, "check", mB)
    check("parts=game " in line and "rebuild=1" in line and "installer=-" in line, "B check: only the game, rebuild (" + line + ")")
    wiz_ino = os.stat(os.path.join(root, "DissidiaRecomp")).st_ino
    out = updater(root, "apply", mB)
    check(out.endswith("[update] DONE"), "B apply")
    check(open(os.path.join(root, "bin", "psprecomp")).read() == "recompiler two\n", "B applied: new recompiler")
    check(os.stat(os.path.join(root, "DissidiaRecomp")).st_ino == wiz_ino, "B applied: the wizard was not touched")
    j = rj(root)
    check(j["version"] == "0.2.1" and j["components"]["game"]["version"] == "0.2.1" and j["components"]["installer"]["version"] == IV,
          "B applied: release.json versions")
    check(updater(root, "check", mB).startswith("NOUPDATE"), "B applied: up to date")

    # C: installer only, built from B's game archive
    C = os.path.join(base, "C"); os.makedirs(C)
    im2 = os.path.join(base, "installer-meta2.json"); json.dump({"version": NEXT, "layout_api": 1, "commit": "c0ffee"}, open(im2, "w"))
    outC = assemble(C, "DissidiaRecomp-0.2.1-" + PLAT, ["--wizard", w2, "--game-from", os.path.join(B, "DissidiaRecomp-game-0.2.1-%s.tar.xz" % PLAT),
                                                         "--installer-meta", im2, "--component-archives", "installer", "--no-archive"])
    check(os.path.islink(os.path.join(outC, "toolchain", "bin", "cc")), "C: the reused game part keeps its symlinks (the Setup payload)")
    mC = manifest(C, None, mB)
    mc = json.load(open(mC))
    check(mc["components"]["game"]["platforms"][PLAT]["url"].startswith("file://" + B + "/"), "C: the game entry points at release B")
    check(mc["version"] == "0.2.1" and mc["platforms"][PLAT]["url"].startswith("file://" + B + "/"), "C: the old installs' keys kept from B")
    line = updater(root, "check", mC)
    check("parts=installer " in line and "installer=" + NEXT in line and "rebuild=0 relink=0" in line, "C check: only the installer (" + line + ")")
    rec_ino = os.stat(os.path.join(root, "bin", "psprecomp")).st_ino
    check(updater(root, "apply", mC).endswith("[update] DONE"), "C apply")
    check(open(os.path.join(root, "DissidiaRecomp")).read() == "wizard two\n", "C applied: new wizard")
    check(os.stat(os.path.join(root, "bin", "psprecomp")).st_ino == rec_ino, "C applied: the game part was not touched")
    check(rj(root)["components"]["installer"]["version"] == NEXT, "C applied: installer version")

    # a game part that needs a newer installer than any: refused, nothing changed
    bad = json.load(open(mC)); bad["components"]["game"]["version"] = "0.2.2"; bad["components"]["game"]["min_layout_api"] = 5
    mbad = os.path.join(base, "bad.json"); json.dump(bad, open(mbad, "w"))
    check(updater(root, "check", mbad).startswith("ERROR"), "a game needing a newer installer layout: check says so")
    r = subprocess.run([sys.executable, UPDATE, "apply", "--root", root, "--manifest", "file://" + mbad, "--components"], capture_output=True, text=True)
    check(r.returncode == 1 and rj(root)["components"]["game"]["version"] == "0.2.1", "... and apply changes nothing")

    check(all(e.get("commit") for e in (mC["components"]["installer"], mC["components"]["game"])) if isinstance(mC, dict) else
          all(json.load(open(mC))["components"][k].get("commit") for k in ("installer", "game")), "the manifest records each part's source commit")

    # what the release workflow reuses: release/fetch_part.py on C's (signed) manifest
    FETCH = os.path.join(HERE, "fetch_part.py")
    sys.path.insert(0, os.path.join(REPO, "games", "dissidia", "tools"))
    import ed25519
    seed = bytes(range(32)); keyf = os.path.join(base, "key.pub")
    open(keyf, "w").write(ed25519.public_key(seed).hex() + "\n")
    body = open(mC, "rb").read(); open(mC + ".sig", "w").write(ed25519.sign(seed, body).hex() + "\n")
    got = os.path.join(base, "fetched.json")
    run([sys.executable, "-I", FETCH, "manifest", "--url", "file://" + mC, "--key", keyf, "-o", got])
    check(open(got, "rb").read() == body, "fetch_part manifest: signed manifest fetched")
    open(mC + ".sig", "w").write(ed25519.sign(seed, body + b" ").hex() + "\n")
    r = subprocess.run([sys.executable, "-I", FETCH, "manifest", "--url", "file://" + mC, "--key", keyf, "-o", got + "2"], capture_output=True, text=True)
    check(r.returncode != 0 and not os.path.exists(got + "2"), "fetch_part manifest: a bad signature is refused")
    fi = os.path.join(base, "fetch_inst")
    run([sys.executable, "-I", FETCH, "part", "--manifest", got, "--component", "installer", "--platform", PLAT, "-o", fi])
    check(open(os.path.join(fi, "DissidiaRecomp")).read() == "wizard two\n" and
          json.load(open(os.path.join(fi, "component.json")))["version"] == NEXT, "fetch_part part installer: wizard and component.json")
    fg = os.path.join(base, "fetch_game")
    arch = run([sys.executable, "-I", FETCH, "part", "--manifest", got, "--component", "game", "--platform", PLAT, "-o", fg]).strip()
    check(os.path.basename(arch).startswith("DissidiaRecomp-game-0.2.1-"), "fetch_part part game: the archive (" + arch + ")")
    r = subprocess.run([sys.executable, "-I", FETCH, "part", "--manifest", got, "--component", "game", "--platform", "windows-x86_64", "-o", fg],
                       capture_output=True, text=True)
    check(r.returncode == 2, "fetch_part part: exit 2 for a part the release lacks")

    # 4. an install from before the split
    old = os.path.join(base, "old"); install(os.path.join(A, "DissidiaRecomp-0.2.0-%s.tar.xz" % PLAT), old)
    j = rj(old); del j["components"]; json.dump(j, open(os.path.join(old, "release.json"), "w"))
    # the updater an old install really has: main's update.py from before the split (when git can show it), next to its tools
    legacy = os.path.join(old, "game", "tools", "update_legacy.py")
    try:
        src = subprocess.run(["git", "-C", REPO, "show", "origin/main:psprecomp/games/dissidia/tools/update.py"], capture_output=True, check=True).stdout
        if b"--components" in src:
            raise OSError("main already has the split")
        open(legacy, "wb").write(src)
    except (OSError, subprocess.CalledProcessError):
        legacy = None
    if legacy:
        os.remove(os.path.join(old, "game", "update_key.pub"))
        line = run([sys.executable, legacy, "check", "--root", old, "--manifest", "file://" + mB]).strip()
        check(line.startswith("UPDATE version=0.2.1"), "old install, main's updater: the combined archive is offered (" + line + ")")
        out = run([sys.executable, legacy, "apply", "--root", old, "--manifest", "file://" + mB]).strip()
        check(out.endswith("[update] DONE") and rj(old)["components"]["game"]["version"] == "0.2.1", "old install, main's updater: applied, migrated")
        j = rj(old); del j["components"]; j["version"] = "0.2.0"; json.dump(j, open(os.path.join(old, "release.json"), "w"))   # again, the new updater's old path
    else:
        print("skip main's updater (no git / origin/main)")
    line = updater(old, "check", mB, components=False)   # what an old wizard asks
    check(line.startswith("UPDATE version=0.2.1") and "parts=" not in line, "old install, old way: the combined archive is offered (" + line + ")")
    check(updater(old, "apply", mB, components=False).endswith("[update] DONE"), "old install, old way: applied")
    check(rj(old)["components"]["game"]["version"] == "0.2.1", "old install migrated: release.json has its parts now")
    line = updater(old, "check", mC)
    check("parts=installer " in line, "old install migrated: then updates by parts (" + line + ")")
    old2 = os.path.join(base, "old2"); install(os.path.join(A, "DissidiaRecomp-0.2.0-%s.tar.xz" % PLAT), old2)
    j = rj(old2); del j["components"]; json.dump(j, open(os.path.join(old2, "release.json"), "w"))
    line = updater(old2, "check", mC)
    check("parts=installer,game" in line, "old install, new updater: both parts offered (" + line + ")")
    check(updater(old2, "apply", mC).endswith("[update] DONE") and open(os.path.join(old2, "DissidiaRecomp")).read() == "wizard two\n"
          and open(os.path.join(old2, "bin", "psprecomp")).read() == "recompiler two\n", "old install, new updater: both applied")

    android_cases(base)

    if not fails:
        shutil.rmtree(base, ignore_errors=True)
    print("%s (test_components)" % ("FAILED %d" % fails if fails else "all passed"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
