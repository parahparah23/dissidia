#!/usr/bin/env python3
"""The Android setup app's update check (docs/installer.md "Separate installer and game releases", Android).

The app (its Java side) downloads manifest.json, its .sig and the parts itself (the bundled Python is musl: no DNS, no CA store on
Android); this only checks what was downloaded. It ships inside the APK (lib/arm64-v8a/libshell.so, next to ed25519.py,
update_key.pub and shell.json = this app's installer version and layout_api, written by android/pack_setup_app.py), so it runs
before any game part is installed.

  update_check.py check --manifest FILE --sig FILE --game VERSION     (VERSION: the installed game part, "" for none)
      one line per part that is newer, the app (part=installer, an APK) first:
        UPDATE part=installer version=.. current=.. size=.. url=.. sha256=..
        UPDATE part=game version=.. current=.. size=.. url=.. sha256=.. fingerprint=..
      or NOUPDATE current=<app version>, or ERROR <message>. A game part that needs a newer app (min_layout_api above this app's
      layout_api) is not listed: the app update comes first.
  update_check.py verify --file FILE --sha256 HEX --size N
      OK, or ERROR (the file is deleted when it does not match the manifest)

The signature is mandatory when update_key.pub is present (release builds). Python 3 standard library only.
"""
import argparse
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ed25519  # noqa: E402

PLAT = "android-aarch64"


def say(msg):
    print(msg, flush=True)


def version_key(v):   # as games/dissidia/tools/update.py
    return [(0, int(p)) if p.isdigit() else (-1, p) for p in (v or "").lstrip("v").replace("-", ".").split(".")]


def load(manifest, sig, key):
    body = open(manifest, "rb").read()
    if os.path.isfile(key):
        try:
            s = bytes.fromhex(open(sig).read().strip())
        except (OSError, ValueError, TypeError) as e:
            raise RuntimeError("manifest signature missing (%s)" % e)
        if not ed25519.verify(bytes.fromhex(open(key).read().strip()), body, s):
            raise RuntimeError("manifest signature is not valid")
    return json.loads(body.decode("utf-8"))


def offers(m, shell, layout_api, game):
    """[(part, entry, version)] newer than what is installed, app first"""
    comps = m.get("components") or {}
    inst, g = comps.get("installer") or {}, comps.get("game") or {}
    ie, ge = (inst.get("platforms") or {}).get(PLAT), (g.get("platforms") or {}).get(PLAT)
    out = []
    if ie and version_key(inst["version"]) > version_key(shell):
        out.append(("installer", ie, inst["version"]))
    if ge and (not game or version_key(g["version"]) > version_key(game)):
        if int(g.get("min_layout_api", 1)) <= layout_api:
            out.append(("game", ge, g["version"]))
        elif not out:
            raise RuntimeError("game %s needs a newer setup app (layout %s, this app has %d) and none is published"
                               % (g["version"], g.get("min_layout_api"), layout_api))
    return out


def cmd_check(a):
    try:
        shell = json.load(open(os.path.join(HERE, "shell.json")))
        m = load(a.manifest, a.sig, os.path.join(HERE, "update_key.pub"))
        found = offers(m, shell["version"], int(shell.get("layout_api", 1)), a.game)
        for part, e, v in found:
            cur = shell["version"] if part == "installer" else (a.game or "-")
            say("UPDATE part=%s version=%s current=%s size=%d url=%s sha256=%s%s" % (part, v, cur, e["size"], e["url"], e["sha256"],
                " fingerprint=" + e["build_fingerprint"] if e.get("build_fingerprint") else ""))
        if not found:
            say("NOUPDATE current=%s" % shell["version"])
    except Exception as e:  # noqa: BLE001  (one answer line whatever happens)
        say("ERROR %s" % e)
    return 0


def cmd_verify(a):
    try:
        h = hashlib.sha256()
        with open(a.file, "rb") as f:
            for c in iter(lambda: f.read(1 << 20), b""):
                h.update(c)
        if os.path.getsize(a.file) != a.size or h.hexdigest() != a.sha256.lower():
            os.remove(a.file)
            say("ERROR the download does not match the manifest (deleted)")
            return 1
        say("OK")
        return 0
    except OSError as e:
        say("ERROR %s" % e)
        return 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("check")
    c.add_argument("--manifest", required=True)
    c.add_argument("--sig", required=True)
    c.add_argument("--game", default="")
    v = sub.add_parser("verify")
    v.add_argument("--file", required=True)
    v.add_argument("--sha256", required=True)
    v.add_argument("--size", type=int, required=True)
    a = ap.parse_args()
    return cmd_check(a) if a.cmd == "check" else cmd_verify(a)


if __name__ == "__main__":
    sys.exit(main())
