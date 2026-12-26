#!/usr/bin/env python3
"""Write manifest.json for a GitHub Release from the archives built by build_release.py.

  make_manifest.py --version V --repo owner/name --assets DIR [--tag vV] [--previous manifest.json] [-o manifest.json]

DIR holds DissidiaRecomp-<version>-<platform>.tar.xz / .zip (+ .sha256) and the parts below. The manifest is what the updater downloads first (a few KB):

  {"schema": 1, "version": "...", "min_wizard_version": 1, "published": "<utc>",
   "platforms": {"linux-x86_64": {"asset": name, "url": ..., "sha256": ..., "size": ..., "bundle_version": N,
                                  "rebuild_fingerprint": ..., "relink_fingerprint": ...}, ...}}

The fingerprints come from each archive's release.json: when rebuild_fingerprint differs from the installed one the game has to be
translated and compiled again, when only relink_fingerprint differs the new core is swapped in and relinked (fast), otherwise only
files are replaced.

Installer and game parts (docs/installer.md "Separate installer and game releases"): DIR may also hold component archives
DissidiaRecomp-installer-<v>-<platform>.* / DissidiaRecomp-game-<v>-<platform>.* (release/assemble.py --component-archives). They go
into "components":

  "components": {"installer": {"version": .., "layout_api": N, "platforms": {<platform>: {asset, url, sha256, size}}},
                 "game": {"version": .., "min_layout_api": N, "platforms": {<platform>: {asset, url, sha256, size, bundle_version,
                          rebuild_fingerprint, relink_fingerprint}}}}

A .zip part also has "files_sha256", the sha256 of its component.json: the updater then downloads only the files that changed.

Android (android/pack_setup_app.py): the setup app DissidiaRecomp-Setup-<installer version>-android.apk (+ .component.json) is the
installer part's "android-aarch64" platform, DissidiaRecomp-game-<v>-android-aarch64.zip (component.json at its root) the game part's,
whose entry carries "build_fingerprint" (the app rebuilds the game when it differs from the last build's). Apps from before the split
read only "version" and "platforms.android-aarch64" and install that APK: it is the newest setup app (this release's or carried over)
with the newest game part's build_fingerprint (the built game's UpdateNotice compares it), so they update to the new app once, and
that app then downloads the game part.

A release builds one part: --previous (the last release's manifest) gives the other part, its entries pointing at the release that
built it, and the keys of installs from before the split ("version", "platforms": the combined archive, the Android APK) when this
release has none of them. Python 3 standard library only.
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import sys
import tarfile
import zipfile

WIZARD_VERSION = 1   # bump when an old wizard cannot apply a new release (the updater then asks to download the new wizard first)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_release_json(path):
    if path.endswith(".zip"):
        with zipfile.ZipFile(path) as z:
            name = next(n for n in z.namelist() if n.endswith("/release.json") and n.count("/") == 1)
            return json.loads(z.read(name))
    with tarfile.open(path) as t:
        name = next(n for n in t.getnames() if n.endswith("/release.json") and n.count("/") == 1)
        return json.loads(t.extractfile(name).read())


def component_json(path):
    if path.endswith(".zip"):
        with zipfile.ZipFile(path) as z:   # one top folder (desktop parts) or none (the Android game part)
            name = next(n for n in z.namelist() if n == "component.json" or (n.endswith("/component.json") and n.count("/") == 1))
            return z.read(name)
    with tarfile.open(path) as t:
        name = next(n for n in t.getnames() if n.endswith("/component.json") and n.count("/") == 1)
        return t.extractfile(name).read()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--version", help="the version of the combined archives / APK in DIR (needed when there are any)")
    ap.add_argument("--repo", required=True)
    ap.add_argument("--assets", required=True)
    ap.add_argument("--tag")
    ap.add_argument("--previous", help="the previous release's manifest.json: the parts and keys this release does not build")
    ap.add_argument("--base-url", help="download base instead of the GitHub release url (tests: file:///dir)")
    ap.add_argument("-o", "--output", default="manifest.json")
    a = ap.parse_args()
    tag = a.tag or "v" + (a.version or "")
    prev = json.load(open(a.previous)) if a.previous else {}

    def url(fn):
        return (a.base_url.rstrip("/") + "/" + fn) if a.base_url else "https://github.com/%s/releases/download/%s/%s" % (a.repo, tag, fn)

    plats = {}
    comps = {}
    for fn in sorted(os.listdir(a.assets)):
        path = os.path.join(a.assets, fn)
        cm = (re.fullmatch(r"DissidiaRecomp-(installer|game)-(.+)-((?:linux|windows)-x86_64|darwin-(?:arm64|x86_64))\.(tar\.xz|zip)", fn)
              or re.fullmatch(r"DissidiaRecomp-(game)-(.+)-(android-aarch64)\.(zip)", fn))
        am = re.fullmatch(r"DissidiaRecomp-Setup-(.+)-android\.apk", fn)
        if cm or am:
            text = component_json(path) if cm else open(path + ".component.json", "rb").read()
            meta = json.loads(text)
            comp, ver, plat = cm.groups()[:3] if cm else ("installer", am.group(1), "android-aarch64")
            if meta.get("component") != comp or meta.get("version") != ver or meta.get("platform") != plat:
                sys.exit("%s: its component.json says %s %s %s" % (fn, meta.get("component"), meta.get("version"), meta.get("platform")))
            c = comps.setdefault(comp, {"version": ver, "platforms": {}})
            if c["version"] != ver:
                sys.exit("%s: two %s versions in one release (%s, %s)" % (fn, comp, c["version"], ver))
            if meta.get("commit"):   # the source commit (release/check_parts.py plan: a reused installer must match its sources)
                c["commit"] = meta["commit"]
            if comp == "installer":
                c["layout_api"] = int(meta.get("layout_api", 1))
            else:
                c["min_layout_api"] = int(meta.get("min_layout_api", 1))
            e = {"asset": fn, "url": url(fn), "sha256": sha256(path), "size": os.path.getsize(path)}
            if plat.startswith("windows") and fn.endswith(".zip"):   # with this the updater can take single files out of the archive (games/dissidia/tools/fetch_changed.py)
                e["files_sha256"] = hashlib.sha256(text).hexdigest()
            if comp == "game":
                for k in (("build_fingerprint",) if plat == "android-aarch64" else ("bundle_version", "rebuild_fingerprint", "relink_fingerprint")):
                    e[k] = meta[k]
            c["platforms"][plat] = e
            continue
        m = re.fullmatch(r"DissidiaRecomp-(.+)-((?:linux|windows)-x86_64)\.(tar\.xz|zip)", fn)
        if not m:
            continue
        if m.group(1) != a.version:
            sys.exit("%s: version %s does not match --version %s" % (fn, m.group(1), a.version))
        rj = read_release_json(path)
        plats[m.group(2)] = {
            "asset": fn, "url": url(fn), "sha256": sha256(path), "size": os.path.getsize(path),
            "bundle_version": rj["bundle_version"],
            "rebuild_fingerprint": rj["rebuild_fingerprint"],
            "relink_fingerprint": rj["relink_fingerprint"],
        }
    # the keys installs from before the split read (combined archives, APK): this release's, else the previous release's
    version = a.version if plats else prev.get("version")
    if not plats:
        plats = prev.get("platforms", {})
    for comp, c in (prev.get("components") or {}).items():
        if comp not in comps:
            comps[comp] = c
        elif comps[comp]["version"] == c["version"]:   # the same part, a platform this release did not build (e.g. the APK)
            for plat, e in c.get("platforms", {}).items():
                comps[comp]["platforms"].setdefault(plat, e)
    # the key Android apps from before the split read: the newest setup app, with the newest game part's fingerprint
    shell = (comps.get("installer") or {}).get("platforms", {}).get("android-aarch64")
    gpart = (comps.get("game") or {}).get("platforms", {}).get("android-aarch64")
    if shell:
        plats = dict(plats)
        plats["android-aarch64"] = dict(shell, build_fingerprint=(gpart or {}).get("build_fingerprint", ""))
    elif "android-aarch64" in (prev.get("platforms") or {}) and "android-aarch64" not in plats:   # no split app published yet
        plats = dict(plats, **{"android-aarch64": prev["platforms"]["android-aarch64"]})
    if not plats and not comps:
        sys.exit("no release archives found in " + a.assets)
    if "installer" in comps and "game" in comps and comps["game"].get("min_layout_api", 1) > comps["installer"].get("layout_api", 1):
        sys.exit("game %s needs installer layout %d, installer %s has %d" % (comps["game"]["version"], comps["game"]["min_layout_api"],
                 comps["installer"]["version"], comps["installer"]["layout_api"]))
    manifest = {"schema": 1, "version": version, "min_wizard_version": WIZARD_VERSION,
                "published": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"), "platforms": plats}
    if comps:
        manifest["components"] = comps
    with open(a.output, "w") as f:
        json.dump(manifest, f, indent=1, sort_keys=True)
        f.write("\n")
    print("wrote %s: %s%s" % (a.output, ", ".join(sorted(plats)),
          "".join("; %s %s (%s)" % (k, v["version"], ", ".join(sorted(v["platforms"]))) for k, v in sorted(comps.items()))))


if __name__ == "__main__":
    main()
