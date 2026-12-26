#!/usr/bin/env python3
"""Self-test for `update.py apply` on made-up releases: no game data, no network (file:// addresses). Runs on Linux, macOS and Windows.
Run: python3 -I test_update_apply.py

  - only the files that differ are unpacked and replaced, dropped ones go with their empty folders, the player's own files stay;
  - an update that fails (no space, a damaged list, a file in use) or is stopped at any point leaves a release folder that the next run
    finishes, no download folder, and nothing changed at all when it failed before the first file was replaced.
"""
import errno
import hashlib
import io
import json
import os
import pathlib
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import types
import zipfile
from contextlib import redirect_stdout

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "..", "..", "release")]
import assemble
import update

PLAT = "windows-x86_64"
OLD = {"DissidiaRecomp.exe": "wizard 1", "bin/psprecomp.exe": "recompiler 1", "game/game.toml": "same", "game/tools/psp_build.py": "tool 1",
       "sdk/lib/core.a": "core 1", "toolchain/zig/zig.exe": "same", "toolchain/zig/lib/libc/musl/a.c": "gone", "toolchain/zig/lib/libc/musl/b/c.c": "gone",
       "toolchain/zig/lib/std/std.zig": "same"}
NEW = {"DissidiaRecomp.exe": "wizard 2", "bin/psprecomp.exe": "recompiler 2", "game/game.toml": "same", "game/tools/psp_build.py": "tool 2",
       "sdk/lib/core.a": "core 2, longer", "sdk/src/vk/vkgl.h": "added", "toolchain/zig/zig.exe": "same", "toolchain/zig/lib/std/std.zig": "same"}
CHANGED = {"bin/psprecomp.exe", "game/tools/psp_build.py", "sdk/lib/core.a", "sdk/src/vk/vkgl.h"}
MINE = {"toolchain/zig/lib/libc/musl/b/notes.txt": "mine", "game/tools/.venv/pyvenv.cfg": "mine", "my list.txt": "mine"}


def entry(text):
    b = text.encode()
    return {"sha256": hashlib.sha256(b).hexdigest(), "size": len(b)}


def put(root, files):
    for rel, text in files.items():
        p = os.path.join(root, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(text.encode())


def tree(root):
    out = {}
    for dp, _, fns in os.walk(root):
        for fn in fns:
            p = os.path.join(dp, fn)
            with open(p, "rb") as f:
                out[os.path.relpath(p, root).replace("\\", "/")] = f.read()
    return out


class Case:
    """An installed release (version 1, both parts) and a published one (version 2)."""

    def __init__(self, base, kind, old=OLD, new=NEW, list_last=False, listed=None):
        self.root, self.dist = os.path.join(base, "Dissidia release"), os.path.join(base, "dist")
        self.kind, self.new = kind, new
        for d in (self.root, self.dist, os.path.join(base, "src")):
            shutil.rmtree(d, ignore_errors=True)
        os.makedirs(self.dist)
        put(self.root, old)
        put(self.root, MINE)
        parts = {"installer": {"version": "1.0.0", "layout_api": 1}, "game": {"version": "1", "min_layout_api": 1}}
        with open(os.path.join(self.root, "release.json"), "w") as f:
            json.dump({"version": "1", "platform": PLAT, "manifest_url": "file:///nowhere", "components": parts, "rebuild_fingerprint": "a", "relink_fingerprint": "a",
                       "files": {rel: entry(t) for rel, t in old.items()}}, f)
        src = os.path.join(base, "src")
        put(src, new)
        files = {rel: entry(t) for rel, t in (listed or new).items()}
        man = {"schema": 1, "version": "2", "platforms": {}, "components": {}}
        for comp, ver in (("installer", "1.0.1"), ("game", "2")):
            meta = {"component": comp, "version": ver, "platform": PLAT, "layout_api": 1, "min_layout_api": 1, "rebuild_fingerprint": "b", "relink_fingerprint": "b",
                    "files": {rel: e for rel, e in files.items() if update.component_of(rel) == comp}}
            man["components"][comp] = {"version": ver, "layout_api": 1, "min_layout_api": 1, "platforms": {
                PLAT: self.pack("DissidiaRecomp-%s-2" % comp, src, lambda rel, c=comp: update.component_of(rel) == c, "component.json", meta, list_last)}}
        meta = {"version": "2", "platform": PLAT, "files": files, "components": parts, "rebuild_fingerprint": "b", "relink_fingerprint": "b"}
        man["platforms"][PLAT] = self.pack("DissidiaRecomp-2", src, lambda rel: True, "release.json", meta, list_last)
        self.manifest = os.path.join(self.dist, "manifest.json")
        with open(self.manifest, "w") as f:
            json.dump(man, f)

    def pack(self, name, src, select, listing, meta, list_last):
        arch = os.path.join(self.dist, name + (".zip" if self.kind == "zip" else ".tar.xz"))
        extra = {listing: json.dumps(meta).encode()}
        if not list_last:
            assemble.write_archive(arch, name, src, select, self.kind == "zip", extra)
        else:   # as releases were packed before
            files = [(rel, data) for rel, data in sorted(tree(src).items()) if select(rel)] + list(extra.items())
            if self.kind == "zip":
                with zipfile.ZipFile(arch, "w") as z:
                    for rel, data in files:
                        z.writestr(name + "/" + rel, data)
            else:
                with tarfile.open(arch, "w:xz") as t:
                    for rel, data in files:
                        m = tarfile.TarInfo(name + "/" + rel)
                        m.size = len(data)
                        t.addfile(m, io.BytesIO(data))
        return {"asset": os.path.basename(arch), "url": pathlib.Path(arch).as_uri(), "sha256": update.sha256_file(arch), "size": os.path.getsize(arch),
                "rebuild_fingerprint": "b", "relink_fingerprint": "b"}

    def apply(self, components=True):
        """Runs the update in this process: (exit code, last line, the files it unpacked)."""
        unpacked, real, text = [], shutil.copyfileobj, io.StringIO()

        def copy(s, o, *a):
            unpacked.append(os.path.relpath(o.name, os.path.join(self.root, ".update")).replace("\\", "/").split("/", 1)[1])
            return real(s, o, *a)
        shutil.copyfileobj = copy
        try:
            with redirect_stdout(text):
                code = update.cmd_apply(types.SimpleNamespace(root=self.root, manifest=pathlib.Path(self.manifest).as_uri(), components=components))
        finally:
            shutil.copyfileobj = real
        assert not os.path.exists(os.path.join(self.root, ".update")), "the download folder stayed"
        return code, text.getvalue().strip().splitlines()[-1], sorted(unpacked)

    def check_new(self, extra=()):
        t = tree(self.root)
        rj = json.loads(t.pop("release.json"))
        for x in extra:
            t.pop(x)
        assert t == {rel: s.encode() for rel, s in dict(self.new, **MINE).items()}, sorted(t)
        assert rj["version"] == "2" and rj["files"] == {rel: entry(s) for rel, s in self.new.items()} and rj["rebuild_fingerprint"] == "b", rj


def marks(root, rels):
    return {rel: (os.stat(os.path.join(root, rel)).st_ino, os.stat(os.path.join(root, rel)).st_mtime_ns) for rel in rels}


def only_what_differs(base):
    for kind in ("zip", "tar"):
        c = Case(base, kind)
        same = [rel for rel in NEW if OLD.get(rel) == NEW[rel]]
        before = marks(c.root, same)
        code, last, unpacked = c.apply()
        assert code == 0 and last == "[update] DONE", last
        assert unpacked == sorted([*CHANGED, "DissidiaRecomp.exe", "component.json", "component.json"]), unpacked
        assert marks(c.root, same) == before, "a file that did not change was written"
        c.check_new()
        assert not os.path.exists(os.path.join(c.root, "toolchain", "zig", "lib", "libc", "musl", "a.c"))
        assert json.loads(tree(c.root)["release.json"])["components"]["installer"]["version"] == "1.0.1"
        assert c.apply()[1] == "[update] DONE (already up to date)"


def archives_of_older_releases(base):
    for kind in ("zip", "tar"):
        c = Case(base, kind, list_last=True)
        code, last, unpacked = c.apply()
        assert code == 0 and last == "[update] DONE", last
        assert len(unpacked) == (len(CHANGED) + 3 if kind == "zip" else len(NEW) + 2), unpacked   # a tar with the list at its end is unpacked whole
        c.check_new()


def one_archive_for_both_parts(base):
    for kind in ("zip", "tar"):
        for last_in in (False, True):
            c = Case(base, kind, list_last=last_in)
            code, last, unpacked = c.apply(components=False)
            assert code == 0 and last == "[update] DONE", last
            c.check_new()


def folders_go_with_their_files(base):
    c = Case(base, "zip")
    os.remove(os.path.join(c.root, "toolchain", "zig", "lib", "libc", "musl", "b", "notes.txt"))
    assert c.apply()[0] == 0
    assert not os.path.exists(os.path.join(c.root, "toolchain", "zig", "lib", "libc")) and os.path.isdir(os.path.join(c.root, "toolchain", "zig", "lib", "std"))


def a_damaged_download(base):
    for components in (True, False):
        c = Case(base, "zip", listed=dict(NEW, **{"sdk/lib/core.a": "not what is in it"}))
        before = tree(c.root)
        code, last, _ = c.apply(components)
        assert code == 1 and "sdk/lib/core.a in the download does not match its list" in last, last
        after = tree(c.root)
        if components:   # the installer part is in, the game part not at all
            assert after.pop("DissidiaRecomp.exe") == b"wizard 2" and before.pop("DissidiaRecomp.exe") and after.pop("release.json") != before.pop("release.json")
        assert after == before, "a part that is not complete was put in"
    c = Case(base, "zip")
    with open(os.path.join(c.dist, "DissidiaRecomp-game-2.zip"), "ab") as f:
        f.write(b"x")
    before = tree(c.root)
    code, last, _ = c.apply()
    assert code == 1 and "checksum mismatch" in last and tree(c.root) == before, last


def no_space(base):
    for kind in ("zip", "tar"):
        for components in (True, False):
            for at in range(1, 8):
                c = Case(base, kind)
                before, real, n = tree(c.root), shutil.copyfileobj, [0]

                def full(s, o, *a):
                    n[0] += 1
                    if n[0] == at:
                        o.write(s.read(3))
                        raise OSError(errno.ENOSPC, "No space left on device")
                    return real(s, o, *a)
                shutil.copyfileobj = full
                try:
                    code, last, _ = c.apply(components)
                finally:
                    shutil.copyfileobj = real
                if n[0] < at:
                    assert code == 0
                    continue
                assert code == 1 and "No space left" in last, last
                after = tree(c.root)
                if components:   # the installer part may be in already
                    before.pop("DissidiaRecomp.exe"), before.pop("release.json"), after.pop("DissidiaRecomp.exe"), after.pop("release.json")
                assert after == before, "a failed unpack changed the release"
                code, last, _ = c.apply(components)
                assert code == 0, last
                c.check_new()
    c = Case(base, "zip")   # every file in, no space for the new list
    real = update.json.dump

    def dump(*a, **k):
        raise OSError(errno.ENOSPC, "No space left on device")
    update.json.dump = dump
    try:
        code, last, _ = c.apply(components=False)
    finally:
        update.json.dump = real
    assert code == 1 and "No space left" in last and json.loads(tree(c.root)["release.json"])["version"] == "1", last
    code, last, unpacked = c.apply(components=False)
    assert code == 0 and unpacked == ["release.json"], unpacked
    c.check_new()


def stopped_at_any_point(base):
    for components in ("1", ""):
        for at in range(0, 20):
            c = Case(base, "zip")
            r = subprocess.run([sys.executable, "-B", os.path.abspath(__file__), "--child", c.root, c.manifest, components, str(at)], capture_output=True, text=True)
            assert r.returncode in (0, 9), r.stdout + r.stderr
            rj = json.loads(tree(c.root)["release.json"])
            assert all(rel in rj["files"] for rel in ("bin/psprecomp.exe", "game/game.toml"))
            if r.returncode == 0:
                assert at > 4
                break
            code, last, _ = c.apply(bool(components))
            assert code == 0, last
            c.check_new()
        else:
            raise AssertionError("the update was never finished")


def child(root, manifest, components, at):
    """An update that is stopped before it renames the file number at + 1."""
    real, n = os.replace, [0]

    def replace(a, b):
        n[0] += 1
        if n[0] > int(at):
            os._exit(9)
        return real(a, b)
    os.replace = replace
    sys.exit(update.cmd_apply(types.SimpleNamespace(root=root, manifest=pathlib.Path(manifest).as_uri(), components=bool(components))))


def files_that_resist(base):
    c = Case(base, "zip")   # read-only files, one with a read-only copy that an earlier update moved aside
    put(c.root, {"sdk/lib/core.a.old": "core 0"})
    for rel in ("sdk/lib/core.a", "sdk/lib/core.a.old", "bin/psprecomp.exe", "toolchain/zig/lib/libc/musl/a.c"):
        os.chmod(os.path.join(c.root, rel), stat.S_IREAD)
    code, last, _ = c.apply()
    assert code == 0, last
    left = [rel for rel in tree(c.root) if rel.endswith(".old")]
    for rel in left:
        os.chmod(os.path.join(c.root, rel), 0o666)
    c.check_new(left)
    for held_new, held_old in ((99, 3), (4, 0)):   # a virus scanner has the new program (and then the old one) for so many tries
        c, real, sleep, left = Case(base, "zip"), os.replace, time.sleep, {False: held_new, True: held_old}

        def held(a, b):
            if b.endswith("DissidiaRecomp.exe") and left[a.endswith(".old")] > 0:
                left[a.endswith(".old")] -= 1
                raise PermissionError(errno.EACCES, "Access is denied")
            return real(a, b)
        os.replace, time.sleep, before = held, lambda s: None, tree(c.root)
        try:
            code, last, _ = c.apply()
        finally:
            os.replace, time.sleep = real, sleep
        if held_new > 30:   # the old one is still there
            assert code == 1 and "cannot install the installer part" in last and left[True] == 0 and tree(c.root) == before, last
            assert c.apply()[0] == 0
        else:
            assert code == 0, last
        c.check_new([rel for rel in tree(c.root) if rel.endswith("DissidiaRecomp.exe.old")])
    if os.name == "nt":   # a file another program has open: the update says so, the release still works with it, the next run finishes
        c = Case(base, "zip")
        with open(os.path.join(c.root, "sdk", "lib", "core.a"), "rb"):
            code, last, _ = c.apply()
            assert code == 1 and last.startswith("[update] ERROR cannot install the game part"), last
            assert tree(c.root)["sdk/lib/core.a"] == b"core 1"
        code, last, _ = c.apply()
        assert code == 0, last
        c.check_new()


def a_name_that_changed_its_case(base):
    c = Case(base, "zip", old=dict(OLD, **{"licenses/Zig.txt": "text"}), new=dict(NEW, **{"licenses/ZIG.txt": "text"}))
    code, last, _ = c.apply()
    assert code == 0, last
    assert open(os.path.join(c.root, "licenses", "ZIG.txt")).read() == "text"


def not_a_release(base):
    root = os.path.join(base, "not there")
    text = io.StringIO()
    with redirect_stdout(text):
        code = update.cmd_apply(types.SimpleNamespace(root=root, manifest="file:///nowhere", components=True))
    assert code == 1 and "has no release.json" in text.getvalue() and not os.path.exists(root)


def main():
    if sys.argv[1:2] == ["--child"]:
        return child(*sys.argv[2:])
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(errors="replace")
    assemble.print = lambda *a, **k: None   # one line per archive
    for t in (only_what_differs, archives_of_older_releases, one_archive_for_both_parts, folders_go_with_their_files, a_damaged_download, no_space,
              stopped_at_any_point, files_that_resist, a_name_that_changed_its_case, not_a_release):
        base = tempfile.mkdtemp(prefix="update \u00e9\u4e2d ")   # a space and letters outside every single-byte code page
        try:
            t(base)
        finally:
            shutil.rmtree(base, ignore_errors=True)
        print("ok " + t.__name__)


if __name__ == "__main__":
    main()
