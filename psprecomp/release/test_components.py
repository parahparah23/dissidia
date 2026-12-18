#!/usr/bin/env python3
"""Host test of the installer / game split (docs/installer.md "Separate installer and game releases"), with fake builds and no network:

  1. release A builds both parts (the first release after the split): combined archive + both component archives + manifest
  2. release B builds only the game (new recompiler), reusing A's installer: update.py --components updates only the game part
  3. release C builds only the installer (new wizard) from B's game archive: only the wizard is replaced
  4. an install from before the split (release.json without "components") follows the old path (combined archive) once, then
     updates by parts; the new updater on such an install also works directly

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
REPO = os.path.abspath(os.path.join(HERE, ".."))
UPDATE = os.path.join(REPO, "games", "dissidia", "tools", "update.py")
PLAT = "linux-x86_64"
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


def main():
    base = tempfile.mkdtemp(prefix="test_components_", dir=os.environ.get("TMPDIR"))
    tc, sdk = fake_toolchain(base)
    w1 = os.path.join(base, "wizard1"); open(w1, "w").write("wizard one\n")
    w2 = os.path.join(base, "wizard2"); open(w2, "w").write("wizard two\n")
    r1 = os.path.join(base, "rec1"); open(r1, "w").write("recompiler one\n")
    r2 = os.path.join(base, "rec2"); open(r2, "w").write("recompiler two\n")

    # A: both parts
    A = os.path.join(base, "A"); os.makedirs(A)
    assemble(A, "DissidiaRecomp-0.2.0-" + PLAT, ["--version", "0.2.0", "--wizard", w1, "--recompiler", r1, "--toolchain", tc, "--sdk", sdk,
                                                 "--component-archives", "installer,game"])
    mA = manifest(A, "0.2.0")
    ma = json.load(open(mA))
    check(ma["version"] == "0.2.0" and PLAT in ma["platforms"], "A: keys for installs from before the split")
    check(ma["components"]["installer"]["version"] == "1.0.0" and ma["components"]["game"]["version"] == "0.2.0", "A: both parts in the manifest")
    gA = os.path.join(A, "DissidiaRecomp-game-0.2.0-%s.tar.xz" % PLAT)
    with tarfile.open(gA) as t:
        names = t.getnames()
    check(not any(n.endswith("/DissidiaRecomp") for n in names) and any(n.endswith("/bin/psprecomp") for n in names), "A: game archive has no wizard")
    check(any(n.endswith("/toolchain/bin/cc") for n in names), "A: game archive keeps the bundle's symlinks")

    root = os.path.join(base, "install"); install(os.path.join(A, "DissidiaRecomp-0.2.0-%s.tar.xz" % PLAT), root)
    check(rj(root)["components"]["installer"]["version"] == "1.0.0", "A installed: release.json knows its parts")
    check(updater(root, "check", mA).startswith("NOUPDATE"), "A installed: no update against A")

    # B: game only, A's installer reused
    B = os.path.join(base, "B"); os.makedirs(B)
    im = os.path.join(base, "installer-meta.json")
    with tarfile.open(os.path.join(A, "DissidiaRecomp-installer-1.0.0-%s.tar.xz" % PLAT)) as t:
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
    check(j["version"] == "0.2.1" and j["components"]["game"]["version"] == "0.2.1" and j["components"]["installer"]["version"] == "1.0.0",
          "B applied: release.json versions")
    check(updater(root, "check", mB).startswith("NOUPDATE"), "B applied: up to date")

    # C: installer only, built from B's game archive
    C = os.path.join(base, "C"); os.makedirs(C)
    im2 = os.path.join(base, "installer-meta2.json"); json.dump({"version": "1.0.1", "layout_api": 1, "commit": "c0ffee"}, open(im2, "w"))
    outC = assemble(C, "DissidiaRecomp-0.2.1-" + PLAT, ["--wizard", w2, "--game-from", os.path.join(B, "DissidiaRecomp-game-0.2.1-%s.tar.xz" % PLAT),
                                                         "--installer-meta", im2, "--component-archives", "installer", "--no-archive"])
    check(os.path.islink(os.path.join(outC, "toolchain", "bin", "cc")), "C: the reused game part keeps its symlinks (the Setup payload)")
    mC = manifest(C, None, mB)
    mc = json.load(open(mC))
    check(mc["components"]["game"]["platforms"][PLAT]["url"].startswith("file://" + B + "/"), "C: the game entry points at release B")
    check(mc["version"] == "0.2.1" and mc["platforms"][PLAT]["url"].startswith("file://" + B + "/"), "C: the old installs' keys kept from B")
    line = updater(root, "check", mC)
    check("parts=installer " in line and "installer=1.0.1" in line and "rebuild=0 relink=0" in line, "C check: only the installer (" + line + ")")
    rec_ino = os.stat(os.path.join(root, "bin", "psprecomp")).st_ino
    check(updater(root, "apply", mC).endswith("[update] DONE"), "C apply")
    check(open(os.path.join(root, "DissidiaRecomp")).read() == "wizard two\n", "C applied: new wizard")
    check(os.stat(os.path.join(root, "bin", "psprecomp")).st_ino == rec_ino, "C applied: the game part was not touched")
    check(rj(root)["components"]["installer"]["version"] == "1.0.1", "C applied: installer version")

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
          json.load(open(os.path.join(fi, "component.json")))["version"] == "1.0.1", "fetch_part part installer: wizard and component.json")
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

    if not fails:
        shutil.rmtree(base, ignore_errors=True)
    print("%s (test_components)" % ("FAILED %d" % fails if fails else "all passed"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
