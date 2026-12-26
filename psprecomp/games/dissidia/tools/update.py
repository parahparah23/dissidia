#!/usr/bin/env python3
"""Check for and apply a new release of the installed runtime (the wizard runs this; the game's own files are never touched).

  update.py check --root RELEASE_DIR [--manifest URL] [--components]
  update.py apply --root RELEASE_DIR [--manifest URL] [--components]

RELEASE_DIR is the unpacked release (the folder with psprecomp_setup, release.json). The manifest is the manifest.json of a GitHub
Release (release/make_manifest.py); by default the URL written into release.json at build time (the fork's latest release).

check   prints exactly one line and exits 0 whatever happens (a failed check must never stop the game from starting):
          UPDATE version=<new> current=<installed> size=<bytes> rebuild=<0|1> relink=<0|1>
          NOUPDATE current=<installed>
          ERROR <message>
        rebuild=1: the translation inputs changed (recompiler, analysis, game tools, toolchain), the game has to be generated and
        compiled again; relink=1: only the prebuilt runtime core changed (a fast relink); both 0: files only.
apply   downloads the archive for this platform, verifies its sha256, unpacks the files that differ from the installed ones to
        RELEASE_DIR/.update (always removed again), replaces them (the running wizard is moved aside on Windows), removes files the
        new release dropped and writes the new release.json last, so an interrupted update is simply run again. Prints
        "[update] PROGRESS <percent>" lines and "[update] DONE" or "[update] ERROR <message>".

--components (the wizard since the installer / game split, docs/installer.md "Separate installer and game releases"): the release is
two parts with their own versions, the installer (the wizard program) and the game (everything else). check prints the same one line
with two more fields, parts=<installer,game> and installer=<new installer version or ->; version / current / rebuild / relink are
the game's. apply downloads only the parts that are newer (the installer first), each its own archive, and replaces only that part's
files. A manifest from before the split (no "components") is handled as without --components. An install from before the split
(release.json without "components") is migrated by its first update: the combined archive brings the new release.json.

The install's work folder (disc0, saves, settings.ini, mods) lives outside the release folder and is not touched.
Signed manifests: with game/update_key.pub present, <manifest url>.sig must verify (see load_manifest).
Downloads: fetch_changed.py (of a .zip only the files that changed, a broken one is continued).
Opt-out: settings.ini "check_updates=0" in the work folder, or PSPRECOMP_UPDATE_CHECK=0 (checked by the wizard before it calls this).
Python 3 standard library only.
"""
import argparse
import json
import os
import shutil
import sys
import tarfile
import time
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ed25519  # noqa: E402
import fetch_changed  # noqa: E402
import tls  # noqa: E402  (HTTPS with the shipped CA bundle)

TIMEOUT = 8


def say(msg):
    print(msg, flush=True)


def fetch(url, timeout=TIMEOUT, headers=None):
    req = urllib.request.Request(url, headers=dict({"User-Agent": "psprecomp-updater/1"}, **(headers or {})))
    return urllib.request.urlopen(req, timeout=timeout, context=tls.context())


def load_json_url(url):
    with fetch(url) as r:
        return json.loads(r.read().decode("utf-8"))


def load_manifest(root, url):
    """The manifest at `url`. When the installed release carries game/update_key.pub (an Ed25519 public key, 64 hex
    characters) the manifest must also have a valid signature at <url>.sig (release/sign_manifest.py): a wrong or missing
    signature is an error, so a hijacked download host cannot push an update. Without a key file only the archive's sha256
    from the manifest protects the download (development builds)."""
    with fetch(url) as r:
        body = r.read()
    keyfile = os.path.join(root, "game", "update_key.pub")
    if os.path.isfile(keyfile):
        pub = bytes.fromhex(open(keyfile).read().strip())
        try:
            with fetch(url + ".sig") as r:
                sig = bytes.fromhex(r.read().decode("ascii").strip())
        except Exception as e:  # noqa: BLE001
            raise RuntimeError("manifest signature missing (%s)" % e)
        if not ed25519.verify(pub, body, sig):
            raise RuntimeError("manifest signature is not valid")
    return json.loads(body.decode("utf-8"))


def version_key(v):
    out = []
    for part in v.lstrip("v").replace("-", ".").split("."):
        out.append((0, int(part)) if part.isdigit() else (-1, part))
    return out


def installed(root):
    path = os.path.join(root, "release.json")
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def newer(manifest, cur):
    p = manifest.get("platforms", {}).get(cur["platform"])
    if not p:
        return None
    if manifest.get("min_wizard_version", 1) > 1:   # wizard version 1 is this one
        return None
    if version_key(manifest["version"]) <= version_key(cur["version"]):
        return None
    return p


# ---- installer / game components ----
INSTALLER_FILES = ("DissidiaRecomp", "DissidiaRecomp.exe")   # the installer part; every other file of a release is the game part


def component_of(rel):
    return "installer" if rel in INSTALLER_FILES else "game"


def cur_components(cur):
    """The installed parts' versions; an install from before the split counts as installer "0" (any installer is newer) and game = its version."""
    c = cur.get("components")
    if isinstance(c, dict) and "installer" in c and "game" in c:
        return c
    return {"installer": {"version": "0", "layout_api": 1}, "game": {"version": cur["version"], "min_layout_api": 1}}


def pending(m, cur):
    """[(component, platform entry, component info)] newer than installed, installer first; None for a manifest without components.
    A game that needs a newer installer layout than the installer it would run with raises (nothing is changed)."""
    comps = m.get("components")
    if not isinstance(comps, dict):
        return None
    have = cur_components(cur)
    plat = cur["platform"]
    out = []
    layout = int(have["installer"].get("layout_api", 1))
    inst = comps.get("installer") or {}
    ie = (inst.get("platforms") or {}).get(plat)
    if ie and version_key(inst["version"]) > version_key(str(have["installer"].get("version", "0"))):
        out.append(("installer", ie, inst))
        layout = int(inst.get("layout_api", layout))
    game = comps.get("game") or {}
    ge = (game.get("platforms") or {}).get(plat)
    if ge and version_key(game["version"]) > version_key(str(have["game"].get("version", "0"))):
        if int(game.get("min_layout_api", 1)) > layout:
            raise RuntimeError("game %s needs installer layout %s, the newest installer has %d" % (game["version"], game.get("min_layout_api"), layout))
        out.append(("game", ge, game))
    return out


def cmd_check_components(a, cur, m):
    todo = pending(m, cur)
    if todo is None:
        return False
    have = cur_components(cur)
    if not todo:
        say("NOUPDATE current=%s" % have["game"]["version"])
        return True
    parts = [c for c, _, _ in todo]
    g = next((e for c, e, _ in todo if c == "game"), None)
    gi = next((i for c, _, i in todo if c == "game"), None)
    ii = next((i for c, _, i in todo if c == "installer"), None)
    rebuild = int(bool(g) and g.get("rebuild_fingerprint") != cur.get("rebuild_fingerprint"))
    relink = int(bool(g) and g.get("relink_fingerprint") != cur.get("relink_fingerprint"))
    say("UPDATE version=%s current=%s size=%d rebuild=%d relink=%d parts=%s installer=%s" % (
        gi["version"] if gi else have["game"]["version"], have["game"]["version"], sum(e["size"] for _, e, _ in todo), rebuild, relink,
        ",".join(parts), ii["version"] if ii else "-"))
    return True


def cmd_check(a):
    try:
        cur = installed(a.root)
        if not cur:
            say("ERROR %s has no release.json (not an installed release)" % a.root)
            return 0
        url = a.manifest or cur.get("manifest_url")
        if not url:
            say("ERROR no manifest url")
            return 0
        m = load_manifest(a.root, url)
        if getattr(a, "components", False) and cmd_check_components(a, cur, m):
            return 0
        p = newer(m, cur)
        if not p:
            say("NOUPDATE current=%s" % cur["version"])
            return 0
        rebuild = int(p["rebuild_fingerprint"] != cur.get("rebuild_fingerprint"))
        relink = int(p["relink_fingerprint"] != cur.get("relink_fingerprint"))
        say("UPDATE version=%s current=%s size=%d rebuild=%d relink=%d" % (m["version"], cur["version"], p["size"], rebuild, relink))
    except Exception as e:  # noqa: BLE001 - offline, DNS, 404, bad JSON: all just "no answer"
        say("ERROR %s" % e)
    return 0


sha256_file = fetch_changed.sha256_file


def err(msg):
    say("[update] ERROR " + msg)
    return 1


def installed_as(root, rel, info):
    """The release folder has this file with the content its list entry (sha256, size) names."""
    p = os.path.join(root, *rel.split("/"))
    try:
        return ("size" not in info or os.path.getsize(p) == info["size"]) and sha256_file(p) == info["sha256"]
    except OSError:
        return False


def extract(archive, dest, listing, root):
    """Unpack the files of a release archive that differ from the installed ones in root into dest, without the archive's top folder. `listing`
    is the archive's own list of its files (component.json, release.json). A .tar.xz can only be read from front to back: what comes before the
    list is unpacked as well. Returns (the content of the list, the paths of the files that differ)."""
    os.makedirs(dest)
    meta, changed = None, None

    def put(name, mode, opened):
        nonlocal meta, changed
        parts = [p for p in name.split("/") if p]
        if ".." in parts or not parts[1:]:
            return
        rel = "/".join(parts[1:])
        if changed is not None and rel not in changed:
            return
        t = os.path.join(dest, *parts[1:])
        os.makedirs(os.path.dirname(t), exist_ok=True)
        with opened() as s, open(t, "wb") as o:
            shutil.copyfileobj(s, o)
        os.chmod(t, (mode or 0o644) | 0o200)   # never read-only: the next update replaces it
        if rel == listing:
            with open(t, encoding="utf-8") as f:
                meta = json.load(f)
            changed = {r for r, info in meta["files"].items() if not installed_as(root, r, info)}

    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            for info in sorted(z.infolist(), key=lambda i: i.filename.split("/")[1:] != [listing]):   # the list first
                if not info.is_dir():
                    put(info.filename, (info.external_attr >> 16) & 0o777, lambda i=info: z.open(i))
    else:
        with tarfile.open(archive) as tf:
            for m in tf:
                if m.isfile():
                    put(m.name, m.mode & 0o777, lambda i=m: tf.extractfile(i))
    if meta is None:
        raise RuntimeError("the download has no " + listing)
    return meta, changed


def remove_file(path):
    try:
        os.remove(path)
    except PermissionError:   # read-only
        os.chmod(path, 0o666)
        os.remove(path)


def move(src, dst):
    """os.replace(), for three seconds again and again: a virus scanner can hold a file that was just written or renamed."""
    for wait in (0.1,) * 30 + (0,):
        try:
            os.replace(src, dst)
            return
        except OSError:
            if not wait:
                raise
        time.sleep(wait)


def place(src, dst):
    """Move src over dst; a running executable cannot be overwritten on Windows but can be renamed. When it fails, the old file is still there."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    try:
        os.replace(src, dst)
    except OSError:
        old = dst + ".old" if os.path.exists(dst) else None
        if old:
            if os.path.exists(old):
                remove_file(old)
            os.replace(dst, old)
        try:
            move(src, dst)
        except OSError:
            if old:
                move(old, dst)
            raise


def put_files(root, new_dir, files, changed, dropped):
    """The changed files from new_dir into the release folder, and the dropped ones out of it, with the folders that leaves empty. Nothing is
    touched before every new file is known to be complete."""
    for rel in changed:
        src = os.path.join(new_dir, *rel.split("/"))
        if not os.path.isfile(src) or sha256_file(src) != files[rel]["sha256"]:
            raise RuntimeError("%s in the download does not match its list" % rel)
    for rel in sorted(changed):
        place(os.path.join(new_dir, *rel.split("/")), os.path.join(root, *rel.split("/")))
    names = {rel.lower(): rel for rel in files}
    for rel in dropped:
        p, new = os.path.join(root, *rel.split("/")), names.get(rel.lower())
        try:
            if new and os.path.samefile(p, os.path.join(root, *new.split("/"))):   # only the case of its name changed (Windows, macOS)
                continue
            remove_file(p)
            while "/" in rel:
                rel = rel.rsplit("/", 1)[0]
                os.rmdir(os.path.join(root, *rel.split("/")))
        except OSError:   # gone already, in use, or the folder still holds something
            pass


def download(p, dest, step, steps):
    """The archive of the manifest entry `p` as RELEASE_DIR/.update/<asset>, checked; None or what went wrong. For a .zip it holds only the files that
    differ from the installed ones."""
    say("[update] STEP %d/%d Downloading %s" % (step, steps, p["asset"]))
    root, last = os.path.dirname(os.path.dirname(dest)), -1

    def progress(got, total):
        nonlocal last
        pc = min(100, got * 100 // max(1, total))
        if pc != last:
            say("[update] PROGRESS %d" % pc)
            last = pc

    def open_url(url, headers):
        return fetch(url, 60, headers)
    try:
        if not fetch_changed.changed(p, dest, root, open_url, progress, say):
            fetch_changed.whole(p, dest, root, open_url, progress)
    except fetch_changed.Damaged as e:
        return str(e)
    except Exception as e:  # noqa: BLE001
        return "download failed: %s" % e
    return None


def write_release_json(root, rj):
    tmp = os.path.join(root, ".update", "release.json")
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(rj, f, indent=1, sort_keys=True)
    place(tmp, os.path.join(root, "release.json"))


def install_component(root, rj, comp, archive, new_dir):
    """Put one part's files (its component archive: the files + component.json) into the release and update release.json.
    Files of that part the new archive no longer has are removed; the other part's files are not touched."""
    meta, changed = extract(archive, new_dir, "component.json", root)
    if meta.get("component") != comp or meta.get("platform") != rj["platform"]:
        raise RuntimeError("the download is the %s part for %s, not the %s part for %s" % (meta.get("component"), meta.get("platform"), comp, rj["platform"]))
    files = meta["files"]
    if any(component_of(rel) != comp for rel in files):
        raise RuntimeError("the %s part lists files of the other part" % comp)
    old = rj.get("files", {})
    put_files(root, new_dir, files, changed, [rel for rel in old if component_of(rel) == comp and rel not in files])
    rj["files"] = dict({k: v for k, v in old.items() if component_of(k) != comp}, **files)
    comps = cur_components(rj)
    if comp == "installer":
        comps["installer"] = {"version": meta["version"], "layout_api": int(meta.get("layout_api", 1))}
    else:
        comps["game"] = {"version": meta["version"], "min_layout_api": int(meta.get("min_layout_api", 1))}
        rj["version"] = meta["version"]
        for k in ("bundle_version", "zig_target", "rebuild_fingerprint", "relink_fingerprint"):
            if k in meta:
                rj[k] = meta[k]
    rj["components"] = comps
    write_release_json(root, rj)
    return len(changed)


def cmd_apply_components(a, cur, m):
    try:
        todo = pending(m, cur)
    except RuntimeError as e:
        return err(str(e))
    if todo is None:
        return None   # a manifest from before the split: the combined archive (cmd_apply)
    if not todo:
        say("[update] DONE (already up to date)")
        return 0
    stage = new_stage(a.root)
    # every download first and checked, then the parts are put in (installer first): a failed download changes nothing
    steps = 2 * len(todo) + 1
    got = []
    for k, (comp, p, _) in enumerate(todo):
        arch = os.path.join(stage, p["asset"])
        e = download(p, arch, k + 1, steps)
        if e:
            return err(e)
        got.append((comp, arch))
    say("[update] STEP %d/%d Checking the download" % (len(todo) + 1, steps))
    say("[update] STEP %d/%d Installing" % (len(todo) + 2, steps))
    rj = dict(cur)
    rj["components"] = cur_components(cur)
    total = 0
    for comp, arch in got:
        try:
            total += install_component(a.root, rj, comp, arch, os.path.join(stage, comp))
        except Exception as e:  # noqa: BLE001
            return err("cannot install the %s part: %s" % (comp, e))
        say("[update] %s part %s installed" % (comp, rj["components"][comp]["version"]))
    say("[update] %d files replaced" % total)
    say("[update] DONE")
    return 0


def new_stage(root):
    """An empty RELEASE_DIR/.update for the download and what is unpacked from it (a stopped update leaves one)."""
    stage = os.path.join(root, ".update")
    shutil.rmtree(stage, ignore_errors=True)
    os.makedirs(stage, exist_ok=True)
    return stage


def cmd_apply(a):
    try:
        return apply_update(a)
    except OSError as e:   # no space, a folder without write access
        return err(str(e))
    finally:
        shutil.rmtree(os.path.join(a.root, ".update"), ignore_errors=True)


def apply_update(a):
    cur = installed(a.root)
    if not cur:
        return err("%s has no release.json" % a.root)
    try:
        m = load_manifest(a.root, a.manifest or cur["manifest_url"])
    except Exception as e:  # noqa: BLE001
        return err("cannot read the manifest: %s" % e)
    if getattr(a, "components", False):
        r = cmd_apply_components(a, cur, m)
        if r is not None:
            return r
    p = newer(m, cur)
    if not p:
        say("[update] DONE (already up to date)")
        return 0
    stage = new_stage(a.root)
    arch = os.path.join(stage, p["asset"])
    e = download(p, arch, 1, 3)
    if e:
        return err(e)
    say("[update] STEP 2/3 Checking the download")
    say("[update] STEP 3/3 Installing")
    new_dir = os.path.join(stage, "new")
    try:
        new_rj, changed = extract(arch, new_dir, "release.json", a.root)
    except Exception as e:  # noqa: BLE001
        return err("cannot unpack the download: %s" % e)
    new_rj["manifest_url"] = cur.get("manifest_url", new_rj.get("manifest_url"))
    files = new_rj["files"]
    try:
        put_files(a.root, new_dir, files, changed, [rel for rel in cur.get("files", {}) if rel not in files])
        write_release_json(a.root, new_rj)
    except Exception as e:  # noqa: BLE001
        return err("cannot install the update: %s" % e)
    say("[update] %d files replaced" % len(changed))
    say("[update] DONE")
    return 0


# The Android setup app checks with its own android/setup/updater/update_check.py (it ships in the APK: it must run
# before a game part is installed). Older apps run this file's android-check / android-verify from their own payload
# copy.


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("command", choices=["check", "apply"])
    ap.add_argument("--root", required=True)
    ap.add_argument("--manifest")
    ap.add_argument("--components", action="store_true", help="the release as two parts, installer and game (see above)")
    a = ap.parse_args()
    a.root = os.path.abspath(a.root)
    return cmd_check(a) if a.command == "check" else cmd_apply(a)


if __name__ == "__main__":
    sys.exit(main())
