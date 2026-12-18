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
apply   downloads the archive for this platform, verifies its sha256, replaces the release's files (the running wizard is moved
        aside on Windows), removes files the new release dropped and writes the new release.json last, so an interrupted update
        is simply run again. Prints "[update] PROGRESS <percent>" lines and "[update] DONE" or "[update] ERROR <message>".

--components (the wizard since the installer / game split, docs/installer.md "Separate installer and game releases"): the release is
two parts with their own versions, the installer (the wizard program) and the game (everything else). check prints the same one line
with two more fields, parts=<installer,game> and installer=<new installer version or ->; version / current / rebuild / relink are
the game's. apply downloads only the parts that are newer (the installer first), each its own archive, and replaces only that part's
files. A manifest from before the split (no "components") is handled as without --components. An install from before the split
(release.json without "components") is migrated by its first update: the combined archive brings the new release.json.

The install's work folder (disc0, saves, settings.ini, mods) lives outside the release folder and is not touched.
Signed manifests: with game/update_key.pub present, <manifest url>.sig must verify (see load_manifest).
Opt-out: settings.ini "check_updates=0" in the work folder, or PSPRECOMP_UPDATE_CHECK=0 (checked by the wizard before it calls this).
Python 3 standard library only.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import tarfile
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ed25519  # noqa: E402
import tls  # noqa: E402  (HTTPS with the shipped CA bundle)

TIMEOUT = 8


def say(msg):
    print(msg, flush=True)


def fetch(url, timeout=TIMEOUT):
    req = urllib.request.Request(url, headers={"User-Agent": "psprecomp-updater/1"})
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


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def err(msg):
    say("[update] ERROR " + msg)
    return 1


def extract(archive, dest):
    os.makedirs(dest)
    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            for info in z.infolist():
                parts = [p for p in info.filename.split("/") if p]
                if ".." in parts or not parts[1:]:
                    continue
                t = os.path.join(dest, *parts[1:])
                if info.is_dir():
                    os.makedirs(t, exist_ok=True)
                    continue
                os.makedirs(os.path.dirname(t), exist_ok=True)
                with z.open(info) as s, open(t, "wb") as o:
                    shutil.copyfileobj(s, o)
                mode = (info.external_attr >> 16) & 0o777
                os.chmod(t, mode or 0o644)
    else:
        with tarfile.open(archive) as tf:
            for m in tf:
                parts = [p for p in m.name.split("/") if p]
                if ".." in parts or not parts[1:]:
                    continue
                t = os.path.join(dest, *parts[1:])
                if m.isdir():
                    os.makedirs(t, exist_ok=True)
                elif m.isfile():
                    os.makedirs(os.path.dirname(t), exist_ok=True)
                    with tf.extractfile(m) as s, open(t, "wb") as o:
                        shutil.copyfileobj(s, o)
                    os.chmod(t, m.mode & 0o777)


def place(src, dst):
    """Move src over dst; a running executable cannot be overwritten on Windows but can be renamed."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    try:
        os.replace(src, dst)
    except OSError:
        if os.path.exists(dst):
            old = dst + ".old"
            if os.path.exists(old):
                os.remove(old)
            os.replace(dst, old)
        os.replace(src, dst)


def download(p, dest, step, steps):
    say("[update] STEP %d/%d Downloading %s" % (step, steps, p["asset"]))
    try:
        with fetch(p["url"], 60) as r, open(dest, "wb") as f:
            total = int(r.headers.get("Content-Length") or p["size"])
            got = 0
            last = -1
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                f.write(chunk)
                got += len(chunk)
                pc = min(100, got * 100 // max(1, total))
                if pc != last:
                    say("[update] PROGRESS %d" % pc)
                    last = pc
    except Exception as e:  # noqa: BLE001
        return "download failed: %s" % e
    if sha256_file(dest) != p["sha256"]:
        return "the downloaded file is damaged (checksum mismatch); nothing was changed"
    return None


def write_release_json(root, rj):
    with open(os.path.join(root, "release.json.tmp"), "w", encoding="utf-8") as f:
        json.dump(rj, f, indent=1, sort_keys=True)
    place(os.path.join(root, "release.json.tmp"), os.path.join(root, "release.json"))


def install_component(root, rj, comp, new_dir):
    """Put one part's files (an unpacked component archive: its files + component.json) into the release and update release.json.
    Files of that part the new archive no longer has are removed; the other part's files are not touched."""
    meta = json.load(open(os.path.join(new_dir, "component.json"), encoding="utf-8"))
    if meta.get("component") != comp or meta.get("platform") != rj["platform"]:
        raise RuntimeError("the download is the %s part for %s, not the %s part for %s" % (meta.get("component"), meta.get("platform"), comp, rj["platform"]))
    files = meta["files"]
    if any(component_of(rel) != comp for rel in files):
        raise RuntimeError("the %s part lists files of the other part" % comp)
    n = 0
    for rel, info in files.items():
        dst = os.path.join(root, *rel.split("/"))
        if os.path.isfile(dst) and sha256_file(dst) == info["sha256"]:
            continue
        src = os.path.join(new_dir, *rel.split("/"))
        if sha256_file(src) != info["sha256"]:
            raise RuntimeError("%s in the download does not match its list" % rel)
        place(src, dst)
        n += 1
    old = rj.get("files", {})
    for rel in old:
        if component_of(rel) == comp and rel not in files:
            try:
                os.remove(os.path.join(root, *rel.split("/")))
            except OSError:
                pass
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
    return n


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
    stage = os.path.join(a.root, ".update")
    shutil.rmtree(stage, ignore_errors=True)
    os.makedirs(stage)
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
        new_dir = os.path.join(stage, comp)
        try:
            extract(arch, new_dir)
            total += install_component(a.root, rj, comp, new_dir)
        except Exception as e:  # noqa: BLE001
            return err("cannot install the %s part: %s" % (comp, e))
        say("[update] %s part %s installed" % (comp, rj["components"][comp]["version"]))
    shutil.rmtree(stage, ignore_errors=True)
    say("[update] %d files replaced" % total)
    say("[update] DONE")
    return 0


def cmd_apply(a):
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
    stage = os.path.join(a.root, ".update")
    shutil.rmtree(stage, ignore_errors=True)
    os.makedirs(stage)
    arch = os.path.join(stage, p["asset"])
    e = download(p, arch, 1, 3)
    if e:
        return err(e)
    say("[update] STEP 2/3 Checking the download")
    say("[update] STEP 3/3 Installing")
    new_dir = os.path.join(stage, "new")
    try:
        extract(arch, new_dir)
    except Exception as e:  # noqa: BLE001
        return err("cannot unpack the download: %s" % e)
    try:
        new_rj = json.load(open(os.path.join(new_dir, "release.json"), encoding="utf-8"))
    except (OSError, ValueError):
        return err("the download has no release.json")
    new_rj["manifest_url"] = cur.get("manifest_url", new_rj.get("manifest_url"))
    files = new_rj["files"]
    n = 0
    for rel, info in files.items():
        dst = os.path.join(a.root, *rel.split("/"))
        if os.path.isfile(dst) and sha256_file(dst) == info["sha256"]:
            continue
        place(os.path.join(new_dir, *rel.split("/")), dst)
        n += 1
    for rel in cur.get("files", {}):
        if rel not in files:
            try:
                os.remove(os.path.join(a.root, *rel.split("/")))
            except OSError:
                pass
    write_release_json(a.root, new_rj)
    shutil.rmtree(stage, ignore_errors=True)
    say("[update] %d files replaced" % n)
    say("[update] DONE")
    return 0


# ---- the Android setup app (setup/ on a phone): the app downloads manifest.json, its .sig and the APK itself (Java HttpURLConnection: the bundled Python
# has no DNS or CA store on Android), these commands only check what was downloaded.

def cmd_android_check(a):
    """android-check --manifest FILE --current VERSION [--sig FILE --key FILE]: prints UPDATE version=.. current=.. size=.. url=.. sha256=.. |
    NOUPDATE current=.. | ERROR ..."""
    try:
        body = open(a.manifest, "rb").read()
        if a.key and os.path.isfile(a.key):
            pub = bytes.fromhex(open(a.key).read().strip())
            try:
                sig = bytes.fromhex(open(a.sig).read().strip())
            except (OSError, ValueError) as e:
                raise RuntimeError("manifest signature missing (%s)" % e)
            if not ed25519.verify(pub, body, sig):
                raise RuntimeError("manifest signature is not valid")
        m = json.loads(body.decode("utf-8"))
        p = m.get("platforms", {}).get("android-aarch64")
        if not p or version_key(m["version"]) <= version_key(a.current):
            say("NOUPDATE current=%s" % a.current)
            return 0
        say("UPDATE version=%s current=%s size=%d url=%s sha256=%s" % (m["version"], a.current, p["size"], p["url"], p["sha256"]))
    except Exception as e:  # noqa: BLE001
        say("ERROR %s" % e)
    return 0


def cmd_android_verify(a):
    """android-verify --file APK --sha256 HEX --size N: OK or ERROR (the file is deleted when it does not match)."""
    try:
        if os.path.getsize(a.file) != a.size or sha256_file(a.file) != a.sha256.lower():
            os.remove(a.file)
            say("ERROR the download does not match the manifest (deleted)")
            return 1
        say("OK")
        return 0
    except OSError as e:
        say("ERROR %s" % e)
        return 1


def main_android(argv):
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("android-check")
    c.add_argument("--manifest", required=True)
    c.add_argument("--current", required=True)
    c.add_argument("--sig")
    c.add_argument("--key")
    v = sub.add_parser("android-verify")
    v.add_argument("--file", required=True)
    v.add_argument("--sha256", required=True)
    v.add_argument("--size", type=int, required=True)
    a = ap.parse_args(argv)
    return cmd_android_check(a) if a.cmd == "android-check" else cmd_android_verify(a)


def main():
    if len(sys.argv) > 1 and sys.argv[1].startswith("android-"):
        return main_android(sys.argv[1:])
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
