#!/usr/bin/env python3
"""Checks for the installer / game release parts (docs/installer.md "Separate installer and game releases").

  check_parts.py pr --base REF
      the pull request check: when a change touches the installer's sources (release/components.json installer.sources), it must
      raise installer.version above REF's; components.json must be valid.
  check_parts.py plan --kind game|installer --version TAG --manifest PREVIOUS.json
      the release workflow's first job: prints reuse_installer=true|false and game_version=<v> for $GITHUB_OUTPUT. Refuses an
      installer tag that does not match components.json, an installer version already published, an installer release with no
      published game part, and a game release that would reuse a published installer built from different installer sources
      (the source commit is in the manifest) without a version bump.

Run in the checkout with history (fetch-depth: 0). Python 3 standard library only.
"""
import argparse
import fnmatch
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))
COMPONENTS = "release/components.json"


def git(*a, check=True):
    r = subprocess.run(["git", "-C", REPO] + list(a), capture_output=True, text=True)
    if check and r.returncode != 0:
        sys.exit("check_parts: git %s failed: %s" % (" ".join(a), r.stderr.strip()))
    return r.stdout if r.returncode == 0 else None


def vkey(v):
    if not re.fullmatch(r"\d+(\.\d+)*", v or ""):
        raise ValueError("not a version: %r" % v)
    return tuple(int(x) for x in v.split("."))


def load(text):
    c = json.loads(text)
    i, g = c["installer"], c["game"]
    vkey(i["version"])
    for k, v in (("installer.layout_api", i["layout_api"]), ("game.min_layout_api", g["min_layout_api"])):
        if not isinstance(v, int) or v < 1:
            raise ValueError("%s must be a whole number >= 1" % k)
    if g["min_layout_api"] > i["layout_api"]:
        raise ValueError("game.min_layout_api %d is above installer.layout_api %d" % (g["min_layout_api"], i["layout_api"]))
    if not i.get("sources"):
        raise ValueError("installer.sources is empty")
    return c


def installer_changes(comp, base, head="HEAD"):
    """the files (relative to psprecomp/) that changed between base and head and are installer sources"""
    out = git("diff", "--name-only", base, head, "--", ".")
    prefix = git("rev-parse", "--show-prefix").strip()   # "psprecomp/" in this repository
    files = [f[len(prefix):] if f.startswith(prefix) else f for f in out.split()]
    inc, exc = comp["installer"]["sources"], comp["installer"].get("not_sources", [])
    return [f for f in files if any(fnmatch.fnmatch(f, p) for p in inc) and not any(fnmatch.fnmatch(f, p) for p in exc)]


def err(msg):
    print("::error::" + msg if os.environ.get("GITHUB_ACTIONS") else "check_parts: " + msg, file=sys.stderr)
    sys.exit(1)


def cmd_pr(a):
    try:
        comp = load(open(os.path.join(REPO, COMPONENTS)).read())
    except (ValueError, KeyError, TypeError) as e:
        err("%s: %s" % (COMPONENTS, e))
    base = git("merge-base", a.base, "HEAD").strip()
    old_text = git("show", "%s:psprecomp/%s" % (base, COMPONENTS), check=False) or git("show", "%s:%s" % (base, COMPONENTS), check=False)
    changed = installer_changes(comp, base)
    if not old_text:   # the base has no parts yet: nothing to compare with
        print("check_parts: %s is new; installer %s" % (COMPONENTS, comp["installer"]["version"]))
        return 0
    old = json.loads(old_text)
    new_v, old_v = comp["installer"]["version"], old["installer"]["version"]
    if changed and vkey(new_v) <= vkey(old_v):
        err("this change touches the installer (%s) but release/components.json installer.version is still %s: raise it, or the next "
            "release keeps shipping the old installer" % (", ".join(changed[:8]) + (" ..." if len(changed) > 8 else ""), old_v))
    if vkey(new_v) < vkey(old_v):
        err("installer.version went down (%s -> %s)" % (old_v, new_v))
    if comp["game"]["min_layout_api"] > old["installer"]["layout_api"] and vkey(new_v) <= vkey(old_v):
        err("game.min_layout_api %d needs an installer newer than %s: raise installer.version and layout_api in the same change"
            % (comp["game"]["min_layout_api"], old_v))
    print("check_parts: installer %s%s; %d installer source file(s) changed" %
          (new_v, " (was %s)" % old_v if new_v != old_v else "", len(changed)))
    return 0


def cmd_plan(a):
    comp = load(open(os.path.join(REPO, COMPONENTS)).read())
    prev = json.load(open(a.manifest)).get("components") or {}
    want = comp["installer"]["version"]
    pub_i = prev.get("installer") or {}
    pub, game = pub_i.get("version"), (prev.get("game") or {}).get("version")
    if a.kind == "installer":
        v = re.sub(r"^installer-v", "", a.version)
        if v != want and not a.version.startswith("0.0.0"):
            err("tag %s: release/components.json says installer %s" % (a.version, want))
        if not game:
            err("the published release has no game part (from before the split): make a game release first")
        if pub and vkey(want) <= vkey(pub):
            err("installer %s is already published (%s): raise release/components.json installer.version" % (want, pub))
        print("reuse_installer=false")
        print("game_version=" + game)
        print("check_parts: installer release %s with the published game part %s" % (want, game), file=sys.stderr)
        return 0
    reuse = pub == want
    if reuse and pub_i.get("commit"):
        if git("cat-file", "-e", pub_i["commit"] + "^{commit}", check=False) is None:
            err("the published installer's source commit %s is not in this checkout (fetch-depth: 0?)" % pub_i["commit"])
        changed = installer_changes(comp, pub_i["commit"])
        if changed:
            err("the installer sources changed since installer %s was built (%s) but release/components.json installer.version is "
                "still %s: raise it (the release then builds both parts)" % (pub, ", ".join(changed[:8]), want))
    print("reuse_installer=" + ("true" if reuse else "false"))
    print("game_version=")
    print("check_parts: installer %s" % ("%s reused" % pub if reuse else "%s built (published: %s)" % (want, pub or "none")),
          file=sys.stderr)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pr")
    p.add_argument("--base", required=True)
    q = sub.add_parser("plan")
    q.add_argument("--kind", required=True, choices=["game", "installer"])
    q.add_argument("--version", required=True)
    q.add_argument("--manifest", required=True)
    a = ap.parse_args()
    return cmd_pr(a) if a.cmd == "pr" else cmd_plan(a)


if __name__ == "__main__":
    sys.exit(main())
