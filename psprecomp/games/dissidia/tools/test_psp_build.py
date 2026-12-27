#!/usr/bin/env python3
"""Self-test for psp_build.py on made-up folders: no game data, no compiler, no download. Runs on Linux, macOS and Windows.
Run: python3 -I test_psp_build.py

  - the Android build on a PC gets as far as configuring, compiling and packing (with stand-ins for cmake, the NDK and the packer);
  - the desktop build (stand-ins for cmake and the compiler, the real object cache): the game that is there stays playable until the new
    one is finished, whatever stops the build; a clean-up after the build costs no compile the next time; what the build did not make stays.
"""
import errno
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import types

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import psp_build as pb


def write(path, text=""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def android_on_a_pc(base):
    import android_build as ab
    adir, work = os.path.join(base, "release", "android"), os.path.join(base, "work")
    write(os.path.join(adir, "versions.json"), json.dumps({"abi": "arm64-v8a", "api": 26, "ndk": {"version": "27.1"}}))
    write(os.path.join(adir, "android.json"), json.dumps({"ndk": "27.1", "api": 26}))
    os.makedirs(work)
    calls = []
    saved = ab.fetch_ndk, ab.pack_apk, ab.is_device, pb.run
    ab.fetch_ndk = lambda *a: calls.append(["ndk"])
    ab.pack_apk = lambda adir, work, lib, *a: calls.append(["pack", lib]) or os.path.join(work, "x.apk")
    ab.is_device = lambda: False

    def run(cmd, env=None, cwd=None, filt=None):
        calls.append(cmd)
        if "--build" in cmd:
            filt("[3/4] Building CXX object x.o\n")
            write(os.path.join(cmd[2], "libmain.so"))
    pb.run = run
    try:
        a = types.SimpleNamespace(android=adir, game=base, jobs=0, toolchain=None)
        for _ in range(2):   # the second time over its own CMakeCache.txt
            calls.clear()
            pb.android_build(a, work, dict(os.environ), 2, "")
            bd = os.path.join(work, "android", "build")
            assert [c[0] for c in calls] == ["ndk", "cmake", "cmake", "pack"], calls
            assert calls[1][calls[1].index("-B") + 1] == bd and "-DPSPRECOMP_OUTPUT_DIR=" + os.path.join(work, "output") in calls[1]
            write(os.path.join(bd, "CMakeCache.txt"), "CMAKE_HOME_DIRECTORY:INTERNAL=%s\n" % os.path.join(adir, "sdk").replace("\\", "/"))
    finally:
        ab.fetch_ndk, ab.pack_apk, ab.is_device, pb.run = saved


def the_app_packed(base):
    """The phone's app or the headset's: which skeleton and files go in, and nothing is packed when the headset's are missing."""
    import android_build as ab
    adir, work = os.path.join(base, "part"), os.path.join(base, "packwork")
    write(os.path.join(adir, "versions.json"), json.dumps({"abi": "arm64-v8a", "api": 29, "ndk": {"version": "27.1"}}))
    for f in ("fg/bin/libpsprecomp-fg-lsfg.so", "fg/bin/libpsprecomp-fg-mako.so", "fg/THIRD-PARTY-NOTICES.txt", "fg/lsfg4-vk-NOTICE.md", "apk/skeleton.apk"):
        write(os.path.join(adir, *f.split("/")))
    lib = os.path.join(base, "libmain.so")
    write(lib)
    saved, cmds = ab.is_device, []
    ab.is_device = lambda: True

    def pack(pkg):
        os.environ["PSPRECOMP_ANDROID_PACKAGE"] = pkg
        cmds.clear()
        ab.pack_apk(adir, work, lib, lambda c, env=None: cmds.append(" ".join(c).replace("\\", "/")), print, dict(os.environ))
        return cmds[0]
    try:
        c = pack("org.psprecomp.game")
        assert "/skeleton.apk" in c and "openxr" not in c and "gpu_driver" not in c, c
        for bad in ("org.psprecomp.vr", "org.example"):   # no headset files in this part; no such app
            try:
                pack(bad)
            except SystemExit:
                assert not cmds
            else:
                raise AssertionError(bad)
        for f in ("apk/skeleton_vr.apk", "vr/libopenxr_loader.so", "vr/gpu_driver.zip"):
            write(os.path.join(adir, *f.split("/")))
        c = pack("org.psprecomp.vr")
        assert "/skeleton_vr.apk" in c and "lib/arm64-v8a/libopenxr_loader.so=" in c and "assets/gpu_driver.zip=" in c, c
        assert "/skeleton.apk" in pack("") and "openxr" not in cmds[0]
    finally:
        ab.is_device = saved
        os.environ.pop("PSPRECOMP_ANDROID_PACKAGE", None)


# ------------------------------------------------------------------------------------------------------ the desktop build
EXE = ".exe" if os.name == "nt" else ""
CC = """import os, sys, time
a = sys.argv
src, obj, dep = a[a.index('-c') + 1], a[a.index('-o') + 1], a[a.index('-MF') + 1]
z = os.environ.get('ZIG_GLOBAL_CACHE_DIR')
if z:   # like zig: a copy of every object
    os.makedirs(z, exist_ok=True)
    open(os.path.join(z, 'copy.o'), 'w').write('x' * 1000)
text = open(src, encoding='utf-8').read()
open(os.environ['FAKE_LOG'], 'a', encoding='utf-8').write('cc %s %s\\n' % (os.path.basename(src), z or '-'))
if 'BROKEN' in text or os.environ.get('FAKE_FAIL') == 'cc ' + ('v3' if '-DV3' in a else 'base'):
    sys.exit(1)
if os.environ.get('FAKE_SLOW') and src.endswith('b2.cpp'):
    open(os.environ['FAKE_SLOW'], 'w').close()
    time.sleep(60)
open(obj, 'w', encoding='utf-8').write(text + ('v3' if '-DV3' in a else ''))
open(dep, 'w', encoding='utf-8').write(obj.replace(' ', '\\\\ ') + ': ' + src + ' /inc/caf\u00e9.h\\n')
"""


class Tree:
    """An installed release (<base>/release) and a work folder with translated code. build() runs step 4 and 5 of psp_build.py."""

    def __init__(self, base):
        self.base, self.work, self.rel = base, os.path.join(base, "work"), os.path.join(base, "release")
        self.build_dir = os.path.join(self.work, "build")
        self.game = os.path.join(self.build_dir, "psprecomp_runtime" + EXE)
        self.log = os.path.join(base, "log.txt")
        write(os.path.join(base, "cc.py"), CC)
        write(os.path.join(self.work, "disc0", "keep.bin"), "disc")
        self.release("1")
        self.translate()

    def release(self, version, zig="1", fp="r"):
        write(os.path.join(self.rel, "release.json"), json.dumps({"version": version, "rebuild_fingerprint": fp + version, "relink_fingerprint": "l"}))
        write(os.path.join(self.rel, "toolchain", "toolchain.json"), json.dumps({"zig": zig}))
        write(os.path.join(self.rel, "toolchain", "toolchain.cmake"))
        for n in ("sdk", "sdk_v3"):
            write(os.path.join(self.rel, n, "CMakeLists.txt"))
            write(os.path.join(self.rel, n, "core.a"), "core " + version)

    def translate(self, changed=""):
        """What step 2 leaves: all files new, the same text unless it is the changed one."""
        for m in ("output", "overlays/battle"):
            for i in range(4):
                write(os.path.join(self.work, m, "generated", "b%d.cpp" % i), "RECOMP %s %d %s\n" % (m, i, "changed" if changed == "b%d" % i else ""))
        write(os.path.join(self.work, ".recompile.stamp"), "x")
        write(os.path.join(self.work, "analysis.json"), "{}")

    def cmake(self, cmd, env=None, cwd=None, filt=None):
        """cmake as far as the script uses it."""
        d = {c[2:].split("=", 1)[0]: c.split("=", 1)[1] for c in cmd if c.startswith("-D")}
        cache = os.path.join(self.build_dir, "CMakeCache.txt")
        if "--build" not in cmd:
            src = cmd[cmd.index("-S") + 1]
            if os.path.isfile(cache):
                assert pb.same_path(pb.cache_value(self.build_dir, "CMAKE_HOME_DIRECTORY"), src), "cmake refuses a folder of another project"
                assert pb.same_path(pb.cache_value(self.build_dir, "CMAKE_TOOLCHAIN_FILE"), d["CMAKE_TOOLCHAIN_FILE"]), "cmake keeps the first toolchain"
            write(cache, "# x\nCMAKE_HOME_DIRECTORY:INTERNAL=%s\nCMAKE_TOOLCHAIN_FILE:FILEPATH=%s\n" % (
                src.replace("\\", "/"), d["CMAKE_TOOLCHAIN_FILE"].replace("\\", "/")))
            write(os.path.join(self.build_dir, "CMakeFiles", "rules.ninja"))
            write(os.path.join(self.build_dir, "vars.json"), json.dumps(d))
            if self.fail == "configure":
                pb.die("cmake failed (exit 1)")
            return
        with open(os.path.join(self.build_dir, "vars.json"), encoding="utf-8") as f:
            d = json.load(f)
        v3 = d["PSPRECOMP_X86_LEVEL"] == "v3"
        objs = []
        for m in ("output", "overlays/battle"):
            for i in range(4):
                src = os.path.join(self.work, m, "generated", "b%d.cpp" % i)
                o = os.path.join(self.build_dir, "CMakeFiles", m.replace("/", "_") + ".dir", "b%d.o" % i)
                objs.append(o)
                if os.path.isfile(o) and os.path.getmtime(o) >= os.path.getmtime(src):
                    continue
                os.makedirs(os.path.dirname(o), exist_ok=True)
                r = subprocess.run(d["CMAKE_CXX_COMPILER_LAUNCHER"].split(";") + [sys.executable, os.path.join(self.base, "cc.py")] +
                                   (["-DV3"] if v3 else []) + ["-MD", "-MT", o, "-MF", o + ".d", "-o", o, "-c", src], env=env)
                if r.returncode:
                    pb.die("ninja failed (exit 1)")
                dep = read(o + ".d")   # ninja reads it and deletes it
                assert dep.startswith(o.replace(" ", "\\ ") + ": ") and dep.endswith("b%d.cpp /inc/caf\u00e9.h\n" % i), dep
                os.remove(o + ".d")
                filt("[%d/9] Building CXX object x.o\n" % len(objs))
        write(os.path.join(self.build_dir, "libgame.a"), "".join(read(o) for o in objs))
        write(os.path.join(self.build_dir, ".ninja_deps"))
        out = os.path.join(d.get("CMAKE_RUNTIME_OUTPUT_DIRECTORY", self.build_dir), "psprecomp_runtime" + EXE)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        if self.fail == "link":
            write(out + ".tmp12", "half")
            pb.die("ninja failed (exit 1)")
        write(out, "game " + read(os.path.join(self.rel, "sdk", "core.a")) + (" v3 " if v3 else " base ") + "".join(read(o) for o in objs))

    def build(self, fail="", v3=False, tidy=True, ok=True, env=None, sdk=True):
        """One run; returns the names of the compiled files."""
        self.fail = fail
        open(self.log, "w").close()
        e = dict(os.environ, FAKE_LOG=self.log, ZIG_GLOBAL_CACHE_DIR=os.path.join(self.work, ".zig-cache"), **(env or {}))
        if fail.startswith("cc"):
            e["FAKE_FAIL"] = fail
        a = types.SimpleNamespace(sdk=os.path.join(self.rel, "sdk") if sdk else None)
        saved = pb.run, pb.cpu_has_v3
        pb.run, pb.cpu_has_v3 = self.cmake, lambda: v3
        os.environ["PSPRECOMP_TIDY"] = "1" if tidy else ""
        try:
            pb.desktop_build(a, self.work, self.rel, self.base, e, os.path.join(self.rel, "toolchain", "toolchain.cmake"), 2, EXE)
            assert ok, "this build should fail"
        except SystemExit:
            assert not ok, "this build should not fail"
        finally:
            pb.run, pb.cpu_has_v3 = saved
            del os.environ["PSPRECOMP_TIDY"]
        assert read(os.path.join(self.work, "disc0", "keep.bin")) == "disc"
        return [ln.split()[1] for ln in read(self.log).splitlines()]

    def record(self):
        p = os.path.join(self.build_dir, "built_for.json")
        return json.loads(read(p))["version"] if os.path.isfile(p) else None

    def files(self, *ends):
        return [os.path.join(d, f) for d, _, fs in os.walk(self.work) for f in fs if f.endswith(ends)]


def update_keeps_the_game(base):
    t = Tree(base)
    assert len(t.build()) == 8 and read(t.game).startswith("game core 1 base") and t.record() == "1"
    assert read(os.path.join(t.build_dir, "x86_level.txt")) == "baseline\n"
    first = read(t.game)
    # tidied: one copy of the objects is left, in the object cache
    assert len(t.files(".o")) == 8 and all(os.sep + "objcache" + os.sep in p for p in t.files(".o")), t.files(".o")
    assert not t.files(".a", ".d", ".ninja_deps", ".tmp") and not os.path.exists(os.path.join(t.work, "output"))
    assert not os.path.exists(os.path.join(t.work, ".zig-cache-obj")) and os.listdir(os.path.join(t.work, ".zig-cache")) == ["link-only"]
    assert "disc" == read(os.path.join(t.work, "disc0", "keep.bin"))
    # the next build finds every object in the cache, and a changed file is the only one compiled
    t.translate()
    assert t.build() == [] and read(t.game) == first
    t.translate(changed="b1")
    assert t.build() == ["b1.cpp", "b1.cpp"] and "changed" in read(t.game)
    # files of somebody else next to the game stay, also when the build starts over with another compiler
    write(os.path.join(t.build_dir, "dxgi.dll"), "mine")
    write(os.path.join(t.build_dir, "shaders.pack"), "pack")
    write(os.path.join(t.build_dir, "psprecomp_runtime%s.old" % EXE), "my backup")
    old = read(t.game)
    for fail in ("configure", "cc base", "link"):   # an update that fails: the old game stays and is known to be the old one
        t.release("2", zig="2")
        t.translate(changed="b2")
        t.build(fail=fail, ok=False)
        assert read(t.game) == old and t.record() == "1", fail
        assert read(os.path.join(t.build_dir, "x86_level.txt")) == "baseline\n"
    assert t.build() == [] and read(t.game).startswith("game core 2 base") and t.record() == "2", "only the link was missing"
    assert [read(os.path.join(t.build_dir, n)) for n in ("dxgi.dll", "shaders.pack", "psprecomp_runtime%s.old" % EXE)] == ["mine", "pack", "my backup"]
    # a build without a release.json next to the SDK leaves no record
    os.remove(os.path.join(t.rel, "release.json"))
    t.translate()
    t.build()
    assert t.record() is None


def first_update_of_an_old_install(base):
    """An install from before built_for.json: a two-binary build, zig's cache full of objects, dependency files as text."""
    t = Tree(base)
    t.build(tidy=False)
    for p in t.files(".dz"):
        import zlib
        with open(p, "rb") as f:
            data = zlib.decompress(f.read())
        os.remove(p)
        with open(p[:-3] + ".d", "wb") as f:
            f.write(data)
    for n in ("built_for.json", "toolchain.sha256"):
        os.remove(os.path.join(t.build_dir, n))
    v3 = os.path.join(t.build_dir, "psprecomp_runtime.v3" + EXE)
    write(v3, "old v3")
    zc = os.path.join(t.work, ".zig-cache")
    shutil.rmtree(zc, ignore_errors=True)
    write(os.path.join(zc, "o", "1", "b.obj"), "copy")
    old = read(t.game)
    t.release("2")
    t.translate()
    t.build(fail="link", ok=False)
    assert read(t.game) == old and read(v3) == "old v3" and t.record() == "", "the old pair stays, as a game of an unknown release"
    assert not os.path.exists(os.path.join(zc, "o"))
    t.translate()
    assert t.build() == [] and t.record() == "2" and not os.path.exists(v3)
    assert len(t.files(".dz")) == 8 and not t.files(".d"), "the text files are compressed when they are used"


def stopped_in_the_first_steps(base):
    """An update that ends before anything is compiled: the wizard must know that the game is the one from before."""
    t = Tree(base)
    t.build()
    record, saved = os.path.join(t.build_dir, "built_for.json"), sys.argv
    old = read(t.game)
    try:
        for had, args, want in ((True, [], "1"), (False, ["--no-compile"], None), (False, [], "")):
            if not had and os.path.isfile(record):
                os.remove(record)
            sys.argv = ["psp_build.py", t.work, "--sdk", os.path.join(t.rel, "sdk"), "--game", t.rel, "--psprecomp", os.path.join(base, "not there")] + args
            try:
                pb.main()
                assert False, "there is no recompiler"
            except SystemExit as e:
                assert e.code == 1
            assert t.record() == want and read(t.game) == old, (args, t.record())
    finally:
        sys.argv = saved


def v3_build_and_fallback(base):
    t = Tree(base)
    t.build(v3=True)
    assert " v3 " in read(t.game) and read(os.path.join(t.build_dir, "x86_level.txt")) == "v3\n"
    old = read(t.game)
    t.release("2", zig="2")
    t.translate()
    t.build(v3=True, fail="link", ok=False)   # both links fail
    assert read(t.game) == old and read(os.path.join(t.build_dir, "x86_level.txt")) == "v3\n"
    t.translate(changed="b1")
    t.build(v3=True, fail="cc v3")
    assert " base " in read(t.game) and read(os.path.join(t.build_dir, "x86_level.txt")) == "baseline\n" and t.record() == "2"


def developer_build(base):
    """Without an SDK the build folder is used as CMake makes it: linked in place, nothing deleted."""
    t = Tree(base)
    os.makedirs(os.path.join(base, "runtime"))
    write(os.path.join(t.build_dir, "mine.txt"), "x")
    assert len(t.build(sdk=False, tidy=False, v3=True)) == 8 and " base " in read(t.game) and t.record() is None
    n = len(t.files(".o"))
    assert t.build(sdk=False, tidy=False) == [] and len(t.files(".o")) == n == 16 and read(os.path.join(t.build_dir, "mine.txt")) == "x"
    # the same folder used with an SDK, and back
    old = read(t.game)
    t.build(fail="link", ok=False)
    assert read(t.game) == old
    t.build()
    assert t.record() == "1" and read(os.path.join(t.build_dir, "mine.txt")) == "x"
    t.translate()
    t.build(sdk=False, tidy=False)
    assert t.record() is None and os.path.isfile(t.game)


def killed_in_the_middle(base):
    t = Tree(base)
    t.build()
    old = read(t.game)
    t.release("2", zig="2")
    t.translate(changed="b2")
    ready = os.path.join(base, "ready")
    p = subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__), "--child", base, ready], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(600):
            if os.path.exists(ready) or p.poll() is not None:
                break
            time.sleep(0.05)
        assert os.path.exists(ready) and p.poll() is None, "the build should be in the middle of a compile"
    finally:
        p.kill()
        p.wait()
    assert read(t.game) == old and t.record() == "1"
    os.makedirs(os.path.join(t.build_dir, "new"), exist_ok=True)
    write(os.path.join(t.build_dir, "new", "psprecomp_runtime" + EXE), "half a file")
    done = t.build()   # goes on: what was compiled before the kill is not compiled again
    assert done == ["b2.cpp", "b2.cpp"] and read(t.game).startswith("game core 2 base") and t.record() == "2", done


def child(base, ready):
    t = Tree.__new__(Tree)
    t.base, t.work, t.rel = base, os.path.join(base, "work"), os.path.join(base, "release")
    t.build_dir, t.log = os.path.join(t.work, "build"), os.path.join(base, "log.txt")
    t.build(env={"FAKE_SLOW": ready})


def files_that_resist(base):
    """Read-only files, a game that runs, a full disk."""
    t = Tree(base)
    t.build()
    for n in ("psprecomp_runtime" + EXE, "x86_level.txt", "built_for.json", "CMakeCache.txt", "toolchain.sha256"):
        os.chmod(os.path.join(t.build_dir, n), stat.S_IREAD)
    t.release("2", zig="2")
    t.translate()
    t.build()
    assert read(t.game).startswith("game core 2") and t.record() == "2"

    # Windows: the game runs. It is moved out of the way, and gone after the next build
    if os.name == "nt":
        shutil.copyfile(os.environ["COMSPEC"], t.game)
        p = subprocess.Popen([t.game, "/d", "/q"], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL)
        try:
            t.translate()
            t.build()
            assert read(t.game).startswith("game core 2") and p.poll() is None
            assert os.path.isfile(t.game + ".replaced")
            t.translate()
            t.build()
            assert os.path.isfile(t.game + ".replaced"), "still runs: stays"
        finally:
            p.stdin.close()
            p.wait()
        t.translate()
        t.build()
        assert not [n for n in os.listdir(t.build_dir) if ".replaced" in n]
        # the power went between the two renames
        os.rename(t.game, t.game + ".replaced")
        t.translate()
        t.build(fail="link", ok=False)
        assert read(t.game).startswith("game core 2") and not os.path.exists(t.game + ".replaced")

    # the new game cannot take its place: the old one is still there, also when its way back takes several tries, and an error is reported
    old, real, rename, tries, never = read(t.game), os.replace, os.rename, [0], []

    def no_replace(a, b):
        if b == t.game:
            raise OSError(errno.EACCES, "Access is denied")
        return real(a, b)

    def slow_rename(a, b):
        tries[0] += b == t.game
        if b == t.game and (never or tries[0] % 3):
            raise OSError(errno.EACCES, "Access is denied")
        return rename(a, b)
    os.replace, os.rename, sleep, time.sleep = no_replace, slow_rename, time.sleep, lambda s: None
    try:
        t.release("3")
        t.translate()
        t.build(ok=False)
    finally:
        os.replace, os.rename, time.sleep = real, rename, sleep
    assert read(t.game) == old and t.record() == "2" and tries[0] == 33 and not os.path.exists(t.game + ".replaced")
    # the game lies aside (a power cut) and nothing can get its name: it is not deleted, and the next build puts it back
    os.rename(t.game, t.game + ".replaced")
    never.append(True)
    os.replace, os.rename, time.sleep = no_replace, slow_rename, lambda s: None
    try:
        t.translate()
        t.build(ok=False)
    finally:
        os.replace, os.rename, time.sleep = real, rename, sleep
    assert read(t.game + ".replaced") == old and not os.path.exists(t.game)
    t.translate()
    t.build(fail="link", ok=False)
    assert read(t.game) == old and not os.path.exists(t.game + ".replaced")
    t.build()
    assert read(t.game).startswith("game core 3") and t.record() == "3"

    # a full disk: nothing half written is left
    import objcache as oc
    src, cache = os.path.join(base, "x.o"), os.path.join(base, "c")
    write(src, "obj")

    def full(a, b):
        write(b, "o")
        raise OSError(errno.ENOSPC, "No space left on device")
    copy, shutil.copyfile = shutil.copyfile, full
    try:
        oc.store(cache, "ab" * 32, src)
        assert False
    except OSError as e:
        assert e.errno == errno.ENOSPC
    finally:
        shutil.copyfile = copy
    assert os.listdir(os.path.join(cache, "ab")) == []


def links_are_not_followed(base):
    """rm() and the clean-up delete a link, never what it leads to."""
    far = os.path.join(base, "player")
    write(os.path.join(far, "save.o"), "save")
    d = os.path.join(base, "work", "build")
    os.makedirs(d)
    link = os.path.join(d, "l")
    if os.name == "nt":
        subprocess.run(["cmd", "/c", "mklink", "/J", link, far], stdout=subprocess.DEVNULL, check=True)
    else:
        os.symlink(far, link)
    assert pb.is_link(link) and not pb.is_link(far)
    pb.tidy_work(os.path.join(base, "work"))
    assert read(os.path.join(far, "save.o")) == "save"
    assert pb.rm(os.path.join(base, "work")) and read(os.path.join(far, "save.o")) == "save"
    assert pb.rm(os.path.join(base, "not there"))


def main():
    pb.safe_output()
    if sys.argv[1:2] == ["--child"]:
        return child(*sys.argv[2:])
    tests = [android_on_a_pc, the_app_packed, update_keeps_the_game, first_update_of_an_old_install, stopped_in_the_first_steps, v3_build_and_fallback, developer_build,
             killed_in_the_middle, files_that_resist, links_are_not_followed]
    for t in tests:
        base = tempfile.mkdtemp(prefix="psp build \u00e9\u4e2d ")   # a space and letters outside every single-byte code page
        try:
            t(base)
        finally:
            shutil.rmtree(base, ignore_errors=True)
        print("ok " + t.__name__)


if __name__ == "__main__":
    main()
