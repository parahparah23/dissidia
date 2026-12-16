#!/usr/bin/env python3
"""Checks release/mac_parts.py (the macOS alpha parts added after a release): plan, merge, and the build steps it picks (dry run).
Python 3 standard library only; no Mac needed.  python3 release/test_mac_parts.py"""
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "mac_parts.py")
fails = 0


def check(ok, what):
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


def run(*args):
    r = subprocess.run([sys.executable, TOOL] + list(args), capture_output=True, text=True)
    return r.returncode, r.stdout, r.stderr


def part(d, comp, ver, plat, extra=None):
    top = "DissidiaRecomp-%s-%s-%s" % (comp, ver, plat)
    cm = {"component": comp, "version": ver, "platform": plat, "commit": "abc"}
    if comp == "game":
        cm.update({"min_layout_api": 1, "bundle_version": 4, "rebuild_fingerprint": "r", "relink_fingerprint": "l"})
    cm.update(extra or {})
    p = os.path.join(d, top + ".tar.xz")
    with tarfile.open(p, "w:xz") as t:
        b = json.dumps(cm).encode()
        i = tarfile.TarInfo(top + "/component.json"); i.size = len(b)
        t.addfile(i, io.BytesIO(b))
    return p


def manifest(path, inst_plats, game_plats, gc="g1", ic="g1", gv="0.2.0", iv="1.0.0"):
    e = {"asset": "x", "url": "file:///x", "sha256": "0", "size": 1}
    m = {"version": gv, "platforms": {}, "components": {
        "installer": {"version": iv, "layout_api": 1, "commit": ic, "platforms": {p: dict(e) for p in inst_plats}},
        "game": {"version": gv, "min_layout_api": 1, "commit": gc, "platforms": {p: dict(e) for p in game_plats}}}}
    json.dump(m, open(path, "w"))
    return path


def main():
    base = tempfile.mkdtemp(prefix="test_mac_parts_", dir=os.environ.get("TMPDIR"))
    pc = ["linux-x86_64", "windows-x86_64"]
    m = manifest(os.path.join(base, "m.json"), pc, pc)
    rc, out, _ = run("plan", "--manifest", m)
    plan = json.loads(out)
    check(rc == 0 and sorted(p["platform"] for p in plan) == ["darwin-arm64", "darwin-x86_64"], "plan: both Macs missing both parts")
    check({p["platform"]: p["runner"] for p in plan} == {"darwin-arm64": "macos-15", "darwin-x86_64": "macos-15-intel"}, "plan: runners")
    m2 = manifest(os.path.join(base, "m2.json"), pc + ["darwin-arm64", "darwin-x86_64"], pc + ["darwin-arm64"])
    check(json.loads(run("plan", "--manifest", m2)[1]) == [{"platform": "darwin-x86_64", "runner": "macos-15-intel"}],
          "plan: only the Intel game part missing")
    json.dump({"version": "0.1.39", "platforms": {}}, open(os.path.join(base, "old.json"), "w"))
    check(json.loads(run("plan", "--manifest", os.path.join(base, "old.json"))[1]) == [], "plan: a release from before the split: nothing")

    def steps(mf):
        rc, _, err = run("build", "--manifest", mf, "--platform", "darwin-arm64", "--work", os.path.join(base, "w"),
                         "-o", os.path.join(base, "d"), "--dry-run")
        return rc, [l for l in err.splitlines() if "build_release.py" in l or "fetch_part.py" in l]
    rc, s = steps(m)
    check(rc == 0 and len(s) == 1 and "--version 0.2.0" in s[0], "build: both missing, one commit: one build (%s)" % s)
    rc, s = steps(manifest(os.path.join(base, "m3.json"), pc, pc, gc="g1", ic="i2"))
    check(rc == 0 and len(s) == 2 and "--version" in s[0] and "--game-from" in s[1] and "DissidiaRecomp-game-0.2.0-darwin-arm64" in s[1],
          "build: both missing, two commits: game, then installer with it")
    rc, s = steps(manifest(os.path.join(base, "m4.json"), pc + ["darwin-arm64"], pc))
    check(rc == 0 and "fetch_part.py part" in s[0] and "--component installer" in s[0] and "--installer-from" in s[1], "build: game only")
    rc, s = steps(manifest(os.path.join(base, "m5.json"), pc, pc + ["darwin-arm64"]))
    check(rc == 0 and "--component game" in s[0] and "--game-from" in s[1], "build: installer only")
    rc, s = steps(m2)
    check(rc == 0 and s == [], "build: nothing missing, nothing built")

    dist = os.path.join(base, "dist"); os.makedirs(dist)
    part(dist, "game", "0.2.0", "darwin-arm64")
    part(dist, "installer", "0.9.0", "darwin-arm64")            # older than the release's installer: left out
    open(os.path.join(dist, "DissidiaRecomp-0.2.0-darwin-arm64.tar.xz"), "wb").write(b"whole")
    out_m = os.path.join(base, "out.json")
    rc, out, err = run("merge", "--manifest", m, "--assets", dist, "--repo", "o/r", "--tag", "v0.2.0", "-o", out_m)
    mm = json.load(open(out_m))
    ge = mm["components"]["game"]["platforms"].get("darwin-arm64")
    check(rc == 0 and ge and ge["url"] == "https://github.com/o/r/releases/download/v0.2.0/DissidiaRecomp-game-0.2.0-darwin-arm64.tar.xz"
          and ge["alpha"] and ge["rebuild_fingerprint"] == "r", "merge: the Mac game part is added, on this release")
    check("darwin-arm64" not in mm["components"]["installer"]["platforms"], "merge: a part of another version is left out")
    check(sorted(mm["components"]["game"]["platforms"]) == ["darwin-arm64", "linux-x86_64", "windows-x86_64"], "merge: the others untouched")
    ups = [os.path.basename(l) for l in out.split()]
    check(ups == ["DissidiaRecomp-0.2.0-darwin-arm64.tar.xz", "DissidiaRecomp-game-0.2.0-darwin-arm64.tar.xz"], "merge: uploads (%s)" % ups)
    bad = os.path.join(base, "bad"); os.makedirs(bad)
    part(bad, "game", "0.2.0", "darwin-arm64", {"platform": "darwin-x86_64"})
    check(run("merge", "--manifest", m, "--assets", bad, "--repo", "o/r", "--tag", "v", "-o", out_m + "2")[0] != 0,
          "merge: an archive whose component.json disagrees with its name is refused")
    if not fails:
        shutil.rmtree(base, ignore_errors=True)
    print("%s (test_mac_parts)" % ("FAILED %d" % fails if fails else "all passed"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
