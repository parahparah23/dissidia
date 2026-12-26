#!/usr/bin/env python3
"""Tests of update.py's downloads (fetch_changed.py) against a web server on this machine (run: python3 test_fetch_changed.py): only the changed
files of a .zip are fetched, a broken download is continued, and whatever a server cannot do ends in the whole archive."""
import hashlib
import http.server
import json
import os
import random
import re
import shutil
import sys
import tempfile
import threading
import types
import unittest
from contextlib import redirect_stdout
from io import StringIO

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "..", "..", "release")]
import assemble  # noqa: E402
import fetch_changed  # noqa: E402
import update  # noqa: E402

PLAT = "windows-x86_64"


def noise(seed, n):
    return random.Random(seed).randbytes(n)


OLD = {"DissidiaRecomp.exe": noise(1, 3000), "bin/psprecomp.exe": noise(2, 50000), "game/tools/a.py": b"a = 1\n" * 50, "game/tools/b.py": b"b = 1\n" * 50,
       "python/python.exe": noise(3, 40000), "sdk/lib/core.a": noise(4, 300000), "sdk/include/x.h": b"// x\n", "sdk_v3/lib/core.a": noise(5, 300000),
       "sdk_v3/include/old.h": b"gone", "toolchain/zig/lib/std.zig": b"same\n" * 1000, "toolchain/zig/zig.exe": noise(6, 6000000), "toolchain/\u00e9.txt": b"same"}
NEW = dict(OLD, **{"DissidiaRecomp.exe": noise(11, 3100), "game/tools/b.py": b"b = 2\n" * 50, "sdk/lib/core.a": noise(14, 310000), "sdk_v3/lib/core.a": noise(15, 290000),
                   "sdk/src/new.h": b"new", "bin/empty.txt": b""})
del NEW["sdk_v3/include/old.h"]


class Server(http.server.ThreadingHTTPServer):
    """Serves one folder. ranges: answers Range requests; cut: bytes of a body after which the connection breaks, per request (the last one stays);
    moved: /x is sent on to /signed<n>/x, and only the newest <n> is served; flip: this byte of a file arrives wrong."""
    daemon_threads = True

    def __init__(self, folder):
        super().__init__(("127.0.0.1", 0), Handler)
        self.folder, self.ranges, self.cut, self.moved, self.flip = folder, True, [], False, None
        self.sent, self.asked, self.signed = 0, [], 0
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def url(self, name):
        return "http://127.0.0.1:%d/%s" % (self.server_address[1], name)


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        s, path = self.server, self.path
        if s.moved and not path.startswith("/signed"):
            s.signed += 1
            self.send_response(302)
            self.send_header("Location", "/signed%d%s" % (s.signed, path))
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if path.startswith("/signed"):
            n, path = re.fullmatch(r"/signed(\d+)(/.*)", path).groups()
            if int(n) != s.signed:
                self.send_error(403)
                return
        try:
            with open(os.path.join(s.folder, path[1:]), "rb") as f:
                data = f.read()
        except OSError:
            self.send_error(404)
            return
        if s.flip and path.endswith(s.flip[0]):
            data = bytearray(data)
            data[s.flip[1]] ^= 1
            data = bytes(data)
        a, b, size = 0, len(data) - 1, len(data)
        r = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        if r and s.ranges:
            a, b = int(r[1]), min(b, int(r[2] or b))
            if a >= size:
                self.send_error(416)
                return
            self.send_response(206)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (a, b, size))
        else:
            self.send_response(200)
        body = data[a:b + 1]
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if path.endswith(".zip"):
            s.asked.append((a, b + 1) if r else None)
            cut = (s.cut.pop(0) if len(s.cut) > 1 else s.cut[0]) if s.cut else None
            if cut is not None and cut < len(body):
                body = body[:cut]
                self.close_connection = True
            s.sent += len(body)
        self.wfile.write(body)


def put(root, files):
    for rel, data in files.items():
        p = os.path.join(root, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)


def tree(root):
    out = {}
    for dp, _, fns in os.walk(root):
        for fn in fns:
            with open(os.path.join(dp, fn), "rb") as f:
                out[os.path.relpath(os.path.join(dp, fn), root).replace("\\", "/")] = f.read()
    return out


def listing(files):
    return {rel: {"sha256": hashlib.sha256(d).hexdigest(), "size": len(d)} for rel, d in files.items()}


class T(unittest.TestCase):
    def setUp(self):
        self.base = tempfile.mkdtemp(prefix="fetch \u00e9 ")
        self.addCleanup(shutil.rmtree, self.base, True)
        self.root, self.dist, src = (os.path.join(self.base, d) for d in ("release", "dist", "src"))
        os.makedirs(self.dist)
        put(self.root, OLD)
        put(src, NEW)
        parts = {"installer": {"version": "1.0.0", "layout_api": 1}, "game": {"version": "1", "min_layout_api": 1}}
        with open(os.path.join(self.root, "release.json"), "w") as f:
            json.dump({"version": "1", "platform": PLAT, "components": parts, "files": listing(OLD)}, f)
        self.srv = Server(self.dist)
        self.addCleanup(self.srv.server_close)
        self.addCleanup(self.srv.shutdown)
        self.m = {"schema": 1, "version": "2", "platforms": {}, "components": {}}
        for comp, ver in (("installer", "1.0.1"), ("game", "2")):
            text = json.dumps({"component": comp, "version": ver, "platform": PLAT, "layout_api": 1, "min_layout_api": 1,
                               "files": {r: i for r, i in listing(NEW).items() if update.component_of(r) == comp}}).encode()
            name = "DissidiaRecomp-%s-%s-%s" % (comp, ver, PLAT)
            arch = os.path.join(self.dist, name + ".zip")
            with redirect_stdout(StringIO()):
                assemble.write_archive(arch, name, src, lambda rel, c=comp: update.component_of(rel) == c, True, {"component.json": text})
            self.m["components"][comp] = {"version": ver, "layout_api": 1, "min_layout_api": 1, "platforms": {PLAT: {
                "asset": name + ".zip", "url": self.srv.url(name + ".zip"), "sha256": update.sha256_file(arch), "size": os.path.getsize(arch),
                "files_sha256": hashlib.sha256(text).hexdigest(), "rebuild_fingerprint": "b", "relink_fingerprint": "b"}}}
        self.game = self.m["components"]["game"]["platforms"][PLAT]
        self.size = self.game["size"]
        fetch_changed.PAUSE, fetch_changed.WORTH_IT, fetch_changed.GAP, fetch_changed.KEEP_BACK = 0, 100000, 1000, 1000

    def apply(self):
        self.srv.sent, self.srv.asked = 0, []
        with open(os.path.join(self.dist, "manifest.json"), "w") as f:
            json.dump(self.m, f)
        text = StringIO()
        with redirect_stdout(text):
            code = update.cmd_apply(types.SimpleNamespace(root=self.root, manifest=self.srv.url("manifest.json"), components=True))
        self.text = text.getvalue()
        return code

    def check_old(self):
        self.assertTrue({r: d for r, d in tree(self.root).items() if r != "release.json" and not r.startswith(".update/")} == OLD, self.text)

    def check_new(self):
        t = tree(self.root)
        self.assertEqual(json.loads(t.pop("release.json"))["files"], listing(NEW), self.text)
        self.assertEqual({r: hashlib.sha256(d).hexdigest() for r, d in t.items()}, {r: hashlib.sha256(d).hexdigest() for r, d in NEW.items()})

    def test_only_the_changed_files(self):
        self.assertEqual(self.apply(), 0, self.text)
        self.check_new()
        self.assertIn("[update] PROGRESS 100", self.text)
        self.assertLess(self.srv.sent, 630000)                            # 3.1 + 600 KB changed of 7.0 MB
        self.assertLess(len(self.srv.asked), 10)

    def test_a_file_that_was_damaged_here_is_fetched_too(self):
        put(self.root, {"python/python.exe": b"not what was installed"})
        self.assertEqual(self.apply(), 0, self.text)
        self.check_new()

    def test_broken_connections(self):
        self.srv.cut = [100000]                                           # every answer ends after 100 KB
        self.assertEqual(self.apply(), 0, self.text)
        self.check_new()
        self.assertLess(self.srv.sent, 630000)

    def test_an_address_that_expires(self):
        self.srv.moved = True
        n = [0]
        self.assertEqual(self.apply(), 0, self.text)
        self.check_new()
        self.setUp()
        self.srv.moved, self.srv.cut = True, [50000]

        def expire():                                                     # each signed address works only for a moment
            n[0] += 1
            self.srv.signed += n[0] % 3 == 0
        orig = fetch_changed.Source.get
        fetch_changed.Source.get = lambda s, a, b: (expire(), orig(s, a, b))[1]
        try:
            self.assertEqual(self.apply(), 0, self.text)
        finally:
            fetch_changed.Source.get = orig
        self.check_new()

    def whole(self, sent=None):
        self.assertEqual(self.apply(), 0, self.text)
        self.check_new()
        self.assertGreaterEqual(self.srv.sent, self.size)
        if sent:
            self.assertLess(self.srv.sent, sent)

    def test_the_whole_archive_when_the_server_knows_no_ranges(self):
        self.srv.ranges = False
        self.whole()

    def test_the_whole_archive_for_a_manifest_without_the_list(self):
        del self.game["files_sha256"]
        self.whole(self.size + 10000)

    def test_the_whole_archive_when_the_list_is_another(self):
        self.game["files_sha256"] = "0" * 64
        self.whole()

    def test_the_whole_archive_when_a_part_arrives_damaged(self):
        with open(os.path.join(self.dist, self.game["asset"]), "rb") as f:
            at = f.read().index(NEW["sdk/lib/core.a"][:100])
        self.srv.flip = (self.game["asset"], at + 5)
        self.assertEqual(self.apply(), 1)                                 # the whole archive has the same wrong byte
        self.assertIn("checksum mismatch", self.text)
        self.check_old()
        self.srv.flip = None
        self.whole_or_part()

    def whole_or_part(self):
        self.assertEqual(self.apply(), 0, self.text)
        self.check_new()

    def test_a_download_is_continued(self):
        del self.game["files_sha256"]
        for share in (0.1, 0.5, 0.99):
            self.srv.cut = [10 ** 9, int(self.size * share), 0]           # (the first answer is the installer part)
            self.assertEqual(self.apply(), 1, self.text)                  # the connection does not come back
            self.assertIn("download failed", self.text)
            left = [n for n in os.listdir(self.root) if n.endswith(".part")]
            self.assertEqual([os.path.getsize(os.path.join(self.root, n)) for n in left], [int(self.size * share)])
            self.srv.cut = []
            self.whole_rest(int(self.size * (1 - share)) + 20000)
            self.setUp()
            del self.game["files_sha256"]

    def whole_rest(self, sent):
        self.whole_or_part()
        self.assertLess(self.srv.sent, sent)

    def test_a_download_that_breaks_goes_on_by_itself(self):
        del self.game["files_sha256"]
        self.srv.cut = [10 ** 9, 2000000, 1000000, 1500000, 10 ** 9]
        self.whole(self.size + 10000)

    def test_a_server_that_cannot_go_on_is_asked_once_more(self):
        del self.game["files_sha256"]
        self.srv.ranges = False
        self.srv.cut = [10 ** 9, 2000000, 10 ** 9]
        self.whole(self.size + 2100000)
        self.setUp()
        del self.game["files_sha256"]
        self.srv.ranges = False
        self.srv.cut = [10 ** 9, 2000000]
        self.assertEqual(self.apply(), 1)
        self.assertLess(self.srv.sent, 4100000)

    def test_the_rest_of_another_download_is_not_used(self):
        del self.game["files_sha256"]
        with open(fetch_changed.part_file(self.root, self.game), "wb") as f:   # the right name, wrong bytes
            f.write(noise(9, 3000000))
        with open(os.path.join(self.root, ".update-game-0123456789abcdef.part"), "wb") as f:
            f.write(b"an older version")
        self.whole_or_part()
        self.setUp()
        del self.game["files_sha256"]
        with open(fetch_changed.part_file(self.root, self.game), "wb") as f:   # more than the file has
            f.write(noise(9, self.size + 5000))
        self.whole(self.size + 10000)
        self.assertFalse([n for n in os.listdir(self.root) if n.endswith(".part")])

    def test_a_missing_archive(self):
        os.remove(os.path.join(self.dist, self.game["asset"]))
        self.assertEqual(self.apply(), 1)
        self.assertIn("download failed", self.text)
        self.check_old()


if __name__ == "__main__":
    unittest.main()
