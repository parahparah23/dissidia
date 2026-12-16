#!/usr/bin/env python3
"""The macOS parts of a release (ALPHA; docs/installer.md "macOS releases"). Run by .github/workflows/psprecomp-macos-release.yml
AFTER a release is published, and again on a schedule until the newest release has them, so a busy or failing Mac runner never
holds a release up.

  mac_parts.py plan  --manifest M                      prints the JSON list of {platform, runner} still missing a part (or [])
  mac_parts.py build --manifest M --platform P --work W -o DIST [--bundle DIR] [--dry-run]
        on a Mac of that architecture: builds the parts M lists without P, each from the commit that built it (its "commit"):
          both missing, one commit   one build of both parts
          both missing, two commits  the game part at its commit, then the installer at its commit with that game part
          one missing                that part, reusing the other's published Mac part (release/fetch_part.py)
        DIST gets the component archives, their .sha256, and the combined archive (what a Mac player unpacks: there is no
        single-file Setup on macOS).
  mac_parts.py merge --manifest M --assets DIST --repo owner/name --tag T -o OUT [--base-url URL]
        adds the Mac entries to M's components (only for a part whose version is still M's), urls on release T; prints the
        asset files to upload. Nothing is replaced on Linux, Windows or Android.

Python 3 standard library only.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))
PLATFORMS = {"darwin-arm64": "macos-15", "darwin-x86_64": "macos-15-intel"}   # GitHub's runner label per platform


def say(msg):
    print("[mac_parts] " + msg, file=sys.stderr, flush=True)


def missing(m, plat):
    comps = m.get("components") or {}
    return [c for c in ("installer", "game") if c in comps and plat not in (comps[c].get("platforms") or {})]


def cmd_plan(a):
    m = json.load(open(a.manifest))
    if not m.get("components"):
        say("the release has no parts (from before the split): nothing to build")
        print("[]")
        return 0
    todo = [{"platform": p, "runner": r} for p, r in PLATFORMS.items() if missing(m, p)]
    for t in todo:
        say("%s: missing %s" % (t["platform"], ", ".join(missing(m, t["platform"]))))
    print(json.dumps(todo))
    return 0


def run(cmd, dry, cwd=None):
    say("$ " + " ".join(cmd))
    if not dry:
        r = subprocess.run(cmd, cwd=cwd)
        if r.returncode != 0:
            sys.exit("[mac_parts] %s failed (%d)" % (os.path.basename(cmd[1] if cmd[0].endswith("python3") or cmd[0] == sys.executable else cmd[0]), r.returncode))


def checkout(ref, work, dry):
    """a worktree of the repository at ref; returns its psprecomp/ dir"""
    wt = os.path.join(work, "src-" + ref[:12])
    if not os.path.isdir(wt):
        run(["git", "-C", REPO, "worktree", "add", "--detach", wt, ref], dry)
    top = (subprocess.run(["git", "-C", REPO, "rev-parse", "--show-prefix"], capture_output=True, text=True).stdout.strip()
           if not dry else "psprecomp/")
    return os.path.join(wt, top) if top else wt


def cmd_build(a):
    m = json.load(open(a.manifest))
    comps = m["components"]
    need = missing(m, a.platform)
    if not need:
        say("%s has every part already" % a.platform)
        return 0
    work = os.path.abspath(a.work)
    dist = os.path.abspath(a.output)
    os.makedirs(work, exist_ok=True)
    os.makedirs(dist, exist_ok=True)
    bundle = ["--bundle", os.path.abspath(a.bundle)] if a.bundle and os.path.isfile(os.path.join(a.bundle, "toolchain.json")) else []
    gv = comps["game"]["version"]
    gref, iref = comps["game"].get("commit"), comps["installer"].get("commit")
    for c, ref in (("game", gref), ("installer", iref)):
        if c in need and not ref:
            sys.exit("[mac_parts] the %s part has no source commit in the manifest (a release from before the commits were recorded)" % c)

    def build(ref, args, tag):
        src = checkout(ref, work, a.dry_run)
        bw = os.path.join(work, "build-" + tag)
        run([sys.executable, os.path.join(src, "release", "build_release.py"), "--platform", a.platform, "--work", bw] + bundle + args,
            a.dry_run)
        return bw

    def collect(bw, comps_wanted):
        if a.dry_run:
            return
        for fn in os.listdir(bw):
            p = os.path.join(bw, fn)
            cm = re.fullmatch(r"DissidiaRecomp-(installer|game)-(.+)-%s\.tar\.xz(\.sha256)?" % re.escape(a.platform), fn)
            whole = re.fullmatch(r"DissidiaRecomp-(\d[\w.\-]*)-%s\.tar\.xz" % re.escape(a.platform), fn)
            if (cm and cm.group(1) in comps_wanted) or whole:
                shutil.copy2(p, os.path.join(dist, fn))
                say("built " + fn)

    def fetch(comp):
        d = os.path.join(work, "fetched-" + comp)
        run([sys.executable, os.path.join(HERE, "fetch_part.py"), "part", "--manifest", a.manifest, "--component", comp,
             "--platform", a.platform, "-o", d], a.dry_run)
        if a.dry_run:
            return d, os.path.join(d, "DissidiaRecomp-%s-x-%s.tar.xz" % (comp, a.platform))
        arch = [f for f in os.listdir(d) if f.startswith("DissidiaRecomp-%s-" % comp) and f.endswith(".tar.xz")]
        return d, os.path.join(d, arch[0])

    if need == ["installer", "game"] and gref == iref:
        collect(build(gref, ["--version", gv], "both"), ("installer", "game"))
    elif need == ["installer", "game"]:
        bw = build(gref, ["--version", gv], "game")
        collect(bw, ("game",))
        game_arch = os.path.join(bw, "DissidiaRecomp-game-%s-%s.tar.xz" % (gv, a.platform))
        collect(build(iref, ["--game-from", game_arch], "installer"), ("installer",))
    elif need == ["game"]:
        d, _ = fetch("installer")
        collect(build(gref, ["--version", gv, "--installer-from", d], "game"), ("game",))
    else:
        _, arch = fetch("game")
        collect(build(iref, ["--game-from", arch], "installer"), ("installer",))
    return 0


def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def component_json(path):
    with tarfile.open(path) as t:
        n = next(n for n in t.getnames() if n.count("/") == 1 and n.endswith("/component.json"))
        return json.load(t.extractfile(n))


def cmd_merge(a):
    m = json.load(open(a.manifest))
    comps = m.get("components") or {}

    def url(fn):
        return (a.base_url.rstrip("/") + "/" + fn) if a.base_url else "https://github.com/%s/releases/download/%s/%s" % (a.repo, a.tag, fn)

    upload, added = [], []
    for fn in sorted(os.listdir(a.assets)):
        p = os.path.join(a.assets, fn)
        cm = re.fullmatch(r"DissidiaRecomp-(installer|game)-(.+)-(darwin-(?:arm64|x86_64))\.tar\.xz", fn)
        if cm:
            comp, ver, plat = cm.groups()
            meta = component_json(p)
            if meta.get("component") != comp or meta.get("version") != ver or meta.get("platform") != plat:
                sys.exit("[mac_parts] %s: its component.json says %s %s %s" % (fn, meta.get("component"), meta.get("version"), meta.get("platform")))
            c = comps.get(comp)
            if not c or c.get("version") != ver:
                say("%s: the release's %s is %s, not %s: left out" % (fn, comp, (c or {}).get("version"), ver))
                continue
            if comp == "game" and int(meta.get("min_layout_api", 1)) > int(comps.get("installer", {}).get("layout_api", 1)):
                say("%s needs a newer installer layout than the release's: left out" % fn)
                continue
            e = {"asset": fn, "url": url(fn), "sha256": sha256(p), "size": os.path.getsize(p), "alpha": True}
            if comp == "game":
                for k in ("bundle_version", "rebuild_fingerprint", "relink_fingerprint"):
                    e[k] = meta[k]
            c.setdefault("platforms", {})[plat] = e
            added.append("%s %s %s" % (comp, ver, plat))
            upload.append(p)
        elif re.fullmatch(r"DissidiaRecomp-(\d[\w.\-]*)-(darwin-(?:arm64|x86_64))\.tar\.xz", fn):
            upload.append(p)   # the combined archive: the Mac "setup"
    if not added:
        say("no Mac part to add")
    json.dump(m, open(a.output, "w"), indent=1, sort_keys=True)
    open(a.output, "a").write("\n")
    say("added: " + (", ".join(added) or "nothing"))
    for p in upload:
        print(p)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("plan")
    p.add_argument("--manifest", required=True)
    b = sub.add_parser("build")
    b.add_argument("--manifest", required=True)
    b.add_argument("--platform", required=True, choices=sorted(PLATFORMS))
    b.add_argument("--work", required=True)
    b.add_argument("-o", "--output", required=True)
    b.add_argument("--bundle")
    b.add_argument("--dry-run", action="store_true")
    g = sub.add_parser("merge")
    g.add_argument("--manifest", required=True)
    g.add_argument("--assets", required=True)
    g.add_argument("--repo", required=True)
    g.add_argument("--tag", required=True)
    g.add_argument("--base-url")
    g.add_argument("-o", "--output", required=True)
    a = ap.parse_args()
    return {"plan": cmd_plan, "build": cmd_build, "merge": cmd_merge}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
