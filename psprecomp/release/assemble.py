#!/usr/bin/env python3
"""Assemble a release folder (and its archive) from the built pieces.

  assemble.py --platform linux-x86_64|windows-x86_64 --version V --out DIR
              --wizard FILE --recompiler FILE --toolchain DIR --sdk DIR [--repo DIR] [--cache DIR] [--no-archive]
              [--installer-meta FILE] [--component-archives installer,game]
  assemble.py --platform P --out DIR --wizard FILE --game-from ARCHIVE [--installer-meta FILE] [--component-archives ...] [--no-archive]

The release is two parts with their own versions (docs/installer.md "Separate installer and game releases"): the installer (the
wizard program, INSTALLER_FILES) and the game (everything else). --game-from takes the game part from a game component archive of an
earlier release instead of building it (an installer release); --installer-meta is the component.json of a reused installer (a game
release that keeps the last installer; default: release/components.json). --component-archives writes
DissidiaRecomp-installer-<v>-<platform> and/or DissidiaRecomp-game-<v>-<platform> (.tar.xz / .zip) next to OUT: that part's files and
its component.json (version, platform, files; the game part also its fingerprints), what update.py --components downloads.

The result is what the wizard (setup/install.h "Layout") expects, flat:

  DissidiaRecomp[.exe]   the wizard           bin/psprecomp[.exe]   the recompiler
  toolchain/              the portable compiler bundle (toolchain/build_bundle.py), trimmed
  sdk/                    prebuilt runtime core + headers + link project + toolchain.json
  game/                   games/dissidia: game.toml, overlay tomls, analysis/, features.ini, fx_shaders/, tools/*.py, d1_moves/, net_packs.json
  python/                 embedded Python (Windows only; Linux and macOS use python3 from PATH)
  licenses/               third-party licenses
  release.json            version, platform, bundle identity, sha256 of every file (the updater diffs against it)

and writes <out>.tar.xz (Linux) or <out>.zip (Windows) next to it plus <archive>.sha256.
Nothing game-derived is in a release: the analysis metadata carries no game bytes (psp_build.py "hydrate" adds them from the
player's own files). Python 3 standard library only.
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))



def game_keep(rel):
    """Which files of games/dissidia (path relative to it, '/' separated) a release carries in game/. The Android setup app's payload
    (android/pack_setup_app.py) uses this same list, so a file the tools need reaches both."""
    top = rel.split("/")[0]
    if top in ("analysis", "fx_shaders", "icon") and not rel.endswith(".py"):
        return True
    if rel in ("game.toml", "features.ini", "package_paths.txt", "README.md", "net_packs.json") or (rel.startswith("overlay_") and rel.endswith(".toml")):
        return True
    if top == "d1_moves" and rel.endswith((".json", ".npd")):   # Bartz's Dissidia 1 moves: patches against the player's discs
        return True
    if top == "tools" and rel.count("/") == 1 and rel.endswith((".py", ".json", ".txt", ".pem")) and not os.path.basename(rel).startswith("test_"):
        return True
    return False

def die(msg):
    print("assemble: " + msg, file=sys.stderr)
    sys.exit(1)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def copy_tree(src, dst, skip=lambda rel: False):
    for dp, dns, fns in os.walk(src):
        rel_dir = os.path.relpath(dp, src)
        dns[:] = [d for d in dns if not skip(os.path.normpath(os.path.join(rel_dir, d)).replace("\\", "/"))]
        os.makedirs(os.path.join(dst, rel_dir), exist_ok=True)
        for fn in fns:
            rel = os.path.normpath(os.path.join(rel_dir, fn)).replace("\\", "/")
            if skip(rel):
                continue
            s = os.path.join(dp, fn)
            d = os.path.join(dst, rel)
            if os.path.islink(s):
                os.symlink(os.readlink(s), d)
            else:
                shutil.copy2(s, d)


CMAKE_PROGRAMS = ("cmake-gui", "ccmake", "ctest", "cpack", "cmcldeps")   # no step of a build starts them
ZIG_LIBC = {   # platform: (folders of zig/lib/libc for other systems, the folders of zig/lib/libc/include its target uses)
    "windows-x86_64": (("musl", "glibc", "wasi", "darwin", "freebsd", "netbsd"), ("any-windows-any",)),
    "linux-x86_64": (("musl", "mingw", "wasi", "darwin", "freebsd", "netbsd"), ("any-linux-any", "generic-glibc", "x86-linux-any", "x86-linux-gnu")),
}


def toolchain_skip(rel, platform):
    """Files and folders of the bundle a release leaves out: what only developers read, and what a player's build never opens. The Vulkan
    headers are among them: only the core needs them, and it is built with the whole bundle. release/test_build.py builds a small game with
    what is left."""
    p = rel.split("/")
    if rel.startswith(("cmake/doc", "cmake/man", "zig/doc")) or rel.endswith(".pdb"):
        return True
    if len(p) >= 4 and p[0] == "cmake" and p[1] == "share" and p[2].startswith("cmake-") and p[3] == "Help":
        return True
    if platform not in ZIG_LIBC:
        return False
    other, include = ZIG_LIBC[platform]
    if p[:2] == ["cmake", "bin"]:
        return len(p) == 3 and os.path.splitext(p[2])[0] in CMAKE_PROGRAMS
    if p[:3] == ["zig", "lib", "libc"] and len(p) > 3:
        return p[3] in other or (p[3] == "include" and len(p) > 4 and p[4] not in include)
    return p[:3] in (["zig", "lib", "libtsan"], ["deps", "include", "vulkan"], ["deps", "include", "vk_video"])


INSTALLER_FILES = ("DissidiaRecomp", "DissidiaRecomp.exe")   # = games/dissidia/tools/update.py INSTALLER_FILES


def component_of(rel):
    return "installer" if rel in INSTALLER_FILES else "game"


def unpack_part(archive, dest):
    """A component archive (one top folder) into dest; returns its component.json (removed from dest)."""
    os.makedirs(dest, exist_ok=True)
    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            for info in z.infolist():
                parts = [p for p in info.filename.split("/") if p]
                if ".." in parts or not parts[1:] or info.is_dir():
                    continue
                t = os.path.join(dest, *parts[1:])
                os.makedirs(os.path.dirname(t), exist_ok=True)
                with z.open(info) as src, open(t, "wb") as o:
                    shutil.copyfileobj(src, o)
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
                elif m.issym():
                    os.makedirs(os.path.dirname(t), exist_ok=True)
                    os.symlink(m.linkname, t)
                elif m.isfile():
                    os.makedirs(os.path.dirname(t), exist_ok=True)
                    with tf.extractfile(m) as src, open(t, "wb") as o:
                        shutil.copyfileobj(src, o)
                    os.chmod(t, m.mode & 0o777)
    cj = os.path.join(dest, "component.json")
    if not os.path.isfile(cj):
        die("%s is not a component archive (no component.json)" % archive)
    meta = json.load(open(cj))
    os.remove(cj)
    return meta


def write_archive(arch, top, root, select, win, extra=None):
    """arch (.zip on Windows, .tar.xz otherwise) of the files under root that select(rel) keeps, below the folder `top`;
    extra = {rel: bytes} written as well, in front of the others (component.json: the updater reads it to know which files it needs)."""
    entries = []
    for dp, dns, fns in os.walk(root):
        dns.sort()
        for fn in sorted(fns):
            p = os.path.join(dp, fn)
            rel = os.path.relpath(p, root).replace("\\", "/")
            if select(rel):
                entries.append((p, rel))
    tmpdir = None
    if extra:
        tmpdir = arch + ".extra"
        shutil.rmtree(tmpdir, ignore_errors=True)
        os.makedirs(tmpdir)
        for rel, data in extra.items():
            with open(os.path.join(tmpdir, rel), "wb") as f:
                f.write(data)
            entries.insert(0, (os.path.join(tmpdir, rel), rel))
    if os.path.exists(arch):
        os.remove(arch)
    if win:
        # A zip entry's date has no time zone, so a CI runner's UTC time read as local time on Windows can lie in the
        # future, and ninja gives up ("manifest 'build.ninja' still dirty after 100 tries"). Every entry gets the build
        # time minus 14 h: past in every time zone, still later than the previous release (an update still relinks).
        stamp = time.gmtime(time.time() - 14 * 3600)[:6]
        with zipfile.ZipFile(arch, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for p, rel in entries:
                zi = zipfile.ZipInfo.from_file(p, top + "/" + rel)
                zi.date_time = stamp
                zi.compress_type = zipfile.ZIP_DEFLATED
                # open() reads the level from the entry: `compress_level` from 3.13, `_compresslevel` before (ZipInfo has
                # __slots__, so setting the other name raises AttributeError, e.g. on the CI runner's 3.10)
                if hasattr(zi, "compress_level"):
                    zi.compress_level = 9
                else:
                    zi._compresslevel = 9
                with open(p, "rb") as src, z.open(zi, "w", force_zip64=True) as dst:
                    shutil.copyfileobj(src, dst, 1 << 20)
    else:
        # Python's lzma is single threaded (about 3.5 min for this archive on a CI runner): write the tar, then compress
        # it with the xz tool on all cores (-T0). Same format, any xz reads it.
        xz = shutil.which("xz")
        tar_path = arch[: -len(".xz")] if xz else arch
        with tarfile.open(tar_path, "w" if xz else "w:xz", **({} if xz else {"preset": 6})) as t:
            t.add(root, arcname=top, recursive=False)
            for p, rel in entries:
                t.add(p, arcname=top + "/" + rel, recursive=False)
        if xz:
            subprocess.run([xz, "-T0", "-6", "-f", tar_path], check=True)   # replaces .tar by .tar.xz
    if tmpdir:
        shutil.rmtree(tmpdir, ignore_errors=True)
    open(arch + ".sha256", "w").write("%s  %s\n" % (sha256(arch), os.path.basename(arch)))
    print("archive %s (%.0f MB)" % (arch, os.path.getsize(arch) / 1e6))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--platform", required=True, choices=["linux-x86_64", "windows-x86_64", "darwin-arm64", "darwin-x86_64"])
    ap.add_argument("--version", help="the game part's version (not with --game-from: the part's own)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--wizard", required=True)
    ap.add_argument("--recompiler")
    ap.add_argument("--toolchain")
    ap.add_argument("--sdk")
    ap.add_argument("--game-from", help="a game component archive (DissidiaRecomp-game-*): its game part instead of building one")
    ap.add_argument("--installer-meta", help="component.json of the installer being reused (its version and layout_api)")
    ap.add_argument("--component-archives", default="", help="comma list of installer,game: write those component archives")
    ap.add_argument("--sdk-v3", default=None, help="x86-64 desktop: the SDK built with PSPRECOMP_X86_LEVEL=v3, shipped as sdk_v3/ (the player's build makes psprecomp_runtime.v3[.exe] from it when the CPU can run it)")
    ap.add_argument("--repo", default=REPO)
    ap.add_argument("--cache", default=None)
    ap.add_argument("--manifest-url", default=os.environ.get("PSPRECOMP_MANIFEST_URL") or
                    "https://github.com/%s/releases/latest/download/manifest.json" % (os.environ.get("GITHUB_REPOSITORY") or "schindlershadow/dissidia"))
    ap.add_argument("--no-archive", action="store_true")
    ap.add_argument("--android-part", default=None, help="the Android part of the release (release/build_android_sdk.py): shipped as android/ and switches the wizard's Android option on")
    a = ap.parse_args()
    win = a.platform.startswith("windows")
    exe = ".exe" if win else ""
    out = os.path.abspath(a.out)
    if os.path.isdir(out):
        shutil.rmtree(out)
    comps = json.load(open(os.path.join(a.repo, "release", "components.json")))
    commit = os.environ.get("GITHUB_SHA") or (subprocess.run(["git", "-C", a.repo, "rev-parse", "HEAD"], capture_output=True, text=True)
                                              .stdout.strip())   # the sources a part is built from (release/check_parts.py plan)
    a.commit = commit
    inst = {"version": comps["installer"]["version"], "layout_api": int(comps["installer"]["layout_api"]), "commit": commit}
    if a.installer_meta:
        im = json.load(open(a.installer_meta))
        inst = {"version": im["version"], "layout_api": int(im.get("layout_api", 1)), "commit": im.get("commit", "")}
    if a.game_from:
        gm = unpack_part(a.game_from, out)
        if gm.get("component") != "game" or gm.get("platform") != a.platform:
            die("%s is the %s part for %s, not the game part for %s" % (a.game_from, gm.get("component"), gm.get("platform"), a.platform))
        a.version = gm["version"]
        a.commit = gm.get("commit", "")
        game_min_layout = int(gm.get("min_layout_api", 1))
        meta = json.load(open(os.path.join(out, "toolchain", "toolchain.json")))
        shutil.copy2(a.wizard, os.path.join(out, "DissidiaRecomp" + exe))
        os.chmod(os.path.join(out, "DissidiaRecomp" + exe), 0o755)
        if game_min_layout > inst["layout_api"]:
            die("the game part needs installer layout %d, this installer has %d" % (game_min_layout, inst["layout_api"]))
        finish(a, out, win, meta, inst, game_min_layout)
        return
    if not (a.version and a.recompiler and a.toolchain and a.sdk):
        die("--version, --recompiler, --toolchain and --sdk are needed to build the game part (or --game-from)")
    game_min_layout = int(comps["game"]["min_layout_api"])
    if game_min_layout > inst["layout_api"]:
        die("the game part needs installer layout %d, the installer %s has %d" % (game_min_layout, inst["version"], inst["layout_api"]))
    os.makedirs(os.path.join(out, "bin"))

    shutil.copy2(a.wizard, os.path.join(out, "DissidiaRecomp" + exe))
    shutil.copy2(a.recompiler, os.path.join(out, "bin", "psprecomp" + exe))
    os.chmod(os.path.join(out, "DissidiaRecomp" + exe), 0o755)
    os.chmod(os.path.join(out, "bin", "psprecomp" + exe), 0o755)

    copy_tree(a.toolchain, os.path.join(out, "toolchain"), lambda rel: toolchain_skip(rel, a.platform))
    tj = os.path.join(out, "toolchain", "toolchain.json")
    if not os.path.isfile(tj):
        die("%s is not a toolchain bundle (no toolchain.json)" % a.toolchain)
    meta = json.load(open(tj))
    if meta.get("platform") != a.platform:
        die("the toolchain is for %s, not %s" % (meta.get("platform"), a.platform))

    copy_tree(a.sdk, os.path.join(out, "sdk"))
    sdk_id = os.path.join(out, "sdk", "toolchain.json")
    if not os.path.isfile(sdk_id):
        die("the SDK has no toolchain.json: build the core with the bundle's toolchain.cmake")
    sdk_meta = json.load(open(sdk_id))
    for k in ("bundle_version", "platform", "zig_target", "zig"):
        if sdk_meta.get(k) != meta.get(k):
            die("the SDK was built with another toolchain bundle (%s differs: %s vs %s)" % (k, sdk_meta.get(k), meta.get(k)))

    if a.sdk_v3:
        copy_tree(a.sdk_v3, os.path.join(out, "sdk_v3"))

    game_src = os.path.join(a.repo, "games", "dissidia")

    copy_tree(game_src, os.path.join(out, "game"), lambda rel: False)
    # (copy_tree cannot filter by "keep"; prune afterwards)
    for dp, dns, fns in os.walk(os.path.join(out, "game"), topdown=False):
        for fn in fns:
            rel = os.path.relpath(os.path.join(dp, fn), os.path.join(out, "game")).replace("\\", "/")
            if not game_keep(rel):
                os.remove(os.path.join(dp, fn))
        for d in dns:
            p = os.path.join(dp, d)
            if os.path.isdir(p) and not os.listdir(p):
                os.rmdir(p)
    for need in ("analysis/analysis.json.gz", "game.toml", "tools/psp_build.py", "tools/setup_from_iso.py"):
        if not os.path.isfile(os.path.join(out, "game", need)):
            die("game/%s is missing from the release" % need)

    if win:
        ver = json.load(open(os.path.join(a.repo, "toolchain", "versions.json")))
        ent = ver["python"]["files"][a.platform]
        cache = a.cache or out + ".cache"
        os.makedirs(cache, exist_ok=True)
        zp = os.path.join(cache, ent["url"].rsplit("/", 1)[1])
        if not os.path.isfile(zp):
            req = urllib.request.Request(ent["url"], headers={"User-Agent": "psprecomp-release/1"})
            with urllib.request.urlopen(req, timeout=120) as r, open(zp, "wb") as f:
                shutil.copyfileobj(r, f)
        if sha256(zp) != ent["sha256"]:
            os.remove(zp)
            die("python embed sha256 mismatch")
        with zipfile.ZipFile(zp) as z:
            z.extractall(os.path.join(out, "python"))
        # the embedded interpreter ignores the script's directory: put the tools folder on its path
        pth = [f for f in os.listdir(os.path.join(out, "python")) if f.endswith("._pth")][0]
        stem = pth[: -len("._pth")]
        with open(os.path.join(out, "python", pth), "w") as f:
            f.write("%s.zip\n.\n..\\game\\tools\nimport site\n" % stem)

    if a.android_part:
        copy_tree(a.android_part, os.path.join(out, "android"))
        fi = os.path.join(out, "game", "features.ini")
        txt = open(fi).read() if os.path.isfile(fi) else ""
        lines = [l for l in txt.splitlines() if not l.startswith("android=")] + ["android=1"]
        open(fi, "w").write("\n".join(lines) + "\n")
        for tool in ("android_build.py", "android_install.py"):   # (game/tools already has them when the whitelist includes *.py)
            if not os.path.isfile(os.path.join(out, "game", "tools", tool)):
                shutil.copy2(os.path.join(a.repo, "games", "dissidia", "tools", tool), os.path.join(out, "game", "tools", tool))

    os.makedirs(os.path.join(out, "licenses"))
    for src, name in ((os.path.join(a.repo, "LICENSE"), "psprecomp-LICENSE.txt"),
                      (os.path.join(a.repo, "setup", "third_party", "LICENSE-pfd.txt"), "portable-file-dialogs-LICENSE.txt"),
                      (os.path.join(a.repo, "setup", "third_party", "LICENSE-miniz.txt"), "miniz-LICENSE.txt"),
                      (os.path.join(out, "toolchain", "bin", "pspdecrypt-LICENSE.txt"), "pspdecrypt-LICENSE.txt")):
        if os.path.isfile(src):
            shutil.copy2(src, os.path.join(out, "licenses", name))

    # license texts of the bundled libraries, generated notices (incl. the FFmpeg source offer), the update signing key
    tlic = os.path.join(out, "toolchain", "licenses")
    if os.path.isdir(tlic):
        for fn in os.listdir(tlic):
            shutil.copy2(os.path.join(tlic, fn), os.path.join(out, "licenses", fn))
    subprocess.check_call([sys.executable, os.path.join(a.repo, "release", "third_party_notices.py"),
                           "--versions", os.path.join(a.repo, "toolchain", "versions.json"),
                           "-o", os.path.join(out, "licenses", "THIRD-PARTY-NOTICES.txt")])
    keyfile = os.path.join(a.repo, "games", "dissidia", "update_key.pub")
    if os.path.isfile(keyfile):
        shutil.copy2(keyfile, os.path.join(out, "game", "update_key.pub"))

    finish(a, out, win, meta, inst, game_min_layout)


def finish(a, out, win, meta, inst, game_min_layout):
    """release.json (both parts' versions, every file's sha256, the fingerprints) and the archives."""
    files = {}
    for dp, dns, fns in os.walk(out):
        for fn in sorted(fns):
            p = os.path.join(dp, fn)
            rel = os.path.relpath(p, out).replace("\\", "/")
            if not os.path.islink(p) and rel != "release.json":
                files[rel] = {"sha256": sha256(p), "size": os.path.getsize(p)}
    def fingerprint(select):
        h = hashlib.sha256()
        for rel in sorted(files):
            if select(rel):
                h.update(rel.encode() + b"\0" + files[rel]["sha256"].encode() + b"\0")
        return h.hexdigest()

    # What the updater compares (see docs/installer.md "Updater"): if the translation inputs changed the game has to be
    # regenerated and compiled again; if only the prebuilt core changed it just has to be relinked.
    rebuild_fp = fingerprint(lambda r: r.startswith(("bin/psprecomp", "game/analysis/", "game/overlay_", "game/tools/"))
                             or r in ("game/game.toml", "toolchain/toolchain.json"))
    relink_fp = fingerprint(lambda r: r.startswith("sdk"))
    components = {"installer": dict(inst), "game": {"version": a.version, "min_layout_api": game_min_layout, "commit": a.commit}}
    rj = {"version": a.version, "platform": a.platform, "bundle_version": meta["bundle_version"], "zig_target": meta["zig_target"],
          "rebuild_fingerprint": rebuild_fp, "relink_fingerprint": relink_fp, "manifest_url": a.manifest_url, "files": files,
          "components": components}
    json.dump(rj, open(os.path.join(out, "release.json"), "w"), indent=1, sort_keys=True)
    print("assembled %s: %d files, game %s, installer %s" % (out, len(files), a.version, inst["version"]))

    parent = os.path.dirname(out.rstrip("/\\"))
    ext = ".zip" if win else ".tar.xz"
    for comp in [c for c in a.component_archives.split(",") if c]:
        if comp not in ("installer", "game"):
            die("--component-archives: %s is not a part" % comp)
        ver = inst["version"] if comp == "installer" else a.version
        cm = {"component": comp, "version": ver, "platform": a.platform, "commit": inst["commit"] if comp == "installer" else a.commit,
              "files": {r: v for r, v in files.items() if component_of(r) == comp}}
        if comp == "installer":
            cm["layout_api"] = inst["layout_api"]
        else:
            cm.update({"min_layout_api": game_min_layout, "bundle_version": meta["bundle_version"], "zig_target": meta["zig_target"],
                       "rebuild_fingerprint": rebuild_fp, "relink_fingerprint": relink_fp})
        top = "DissidiaRecomp-%s-%s-%s" % (comp, ver, a.platform)
        write_archive(os.path.join(parent, top + ext), top, out, lambda r, c=comp: r != "release.json" and component_of(r) == c, win,   # (symlinks too: not in files, but the Setup keeps them)
                      {"component.json": json.dumps(cm, indent=1, sort_keys=True).encode()})

    if a.no_archive:
        return
    base = os.path.basename(out.rstrip("/\\"))
    write_archive(out + ext, base, out, lambda r: True, win)


if __name__ == "__main__":
    main()
