#!/usr/bin/env python3
"""Offline checks of the HD texture download (fetch_textures.py --pack ai): only our own pack, schindlershadow/dissidia-hd-textures.

The three installers (fetch_textures.py for desktop installs and unpacking on Android, setup/extras.cpp for the Android app's download,
games/dissidia/runtime/texpack_download.cpp for the game's own Download row) must download nothing else. Also checks that an install
from a local archive unpacks the <id>.png files flat, and that a bad archive leaves the installed pack alone. No network.
"""
import os
import re
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
TOOL = os.path.join(HERE, "fetch_textures.py")

fails = []


def check(ok, what):
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        fails.append(what)


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


# every GitHub download of the three installers is our own repository
for rel in ("games/dissidia/tools/fetch_textures.py", "setup/extras.cpp", "games/dissidia/runtime/texpack_download.cpp"):
    repos = set(re.findall(r"(?:codeload\.github|raw\.githubusercontent|api\.github)\.com/(?:repos/)?([\w.%-]+/[\w.%-]+)", read(rel)))
    repos -= {"%s/zip", "%s/commits"}   # fetch_textures.py builds those URLs from IDS_REPO
    check(repos <= {"schindlershadow/dissidia-hd-textures"}, rel + " downloads only schindlershadow/dissidia-hd-textures %s" % sorted(repos))

tmp = tempfile.mkdtemp(prefix="ft_test_")


def make_zip(name, files):
    p = os.path.join(tmp, name)
    with zipfile.ZipFile(p, "w") as z:
        for n, data in files.items():
            z.writestr(n, data)
    return p


def run(*args):
    return subprocess.run([sys.executable, "-I", TOOL] + list(args), capture_output=True, text=True)


work = os.path.join(tmp, "work")
os.makedirs(os.path.join(work, "disc0", "PSP_GAME"))
dest = os.path.join(work, "mods", "texpacks", "recomp-hd")

good = make_zip("good.zip", {"dissidia-hd-textures-x/textures/0123456789abcdef.png": b"png", "dissidia-hd-textures-x/README.md": b"r"})
r = run(work, "--ids-zip", good)
check(r.returncode == 0, "an install from a local archive works (%s)" % r.stdout.strip()[-200:])
check(sorted(f for f in os.listdir(dest) if not f.startswith(".")) == ["0123456789abcdef.png", "PACK_CREDITS.txt"], "only the <id>.png files, flat, plus the credits")
check(os.path.exists(good), "an archive given with --ids-zip is not deleted without --consume-zips")

for name, files in (("empty.zip", {"x/README.md": b"r"}), ("broken.zip", None)):
    if files is None:
        bad = os.path.join(tmp, name)
        with open(bad, "wb") as f:
            f.write(b"PK not a zip")
    else:
        bad = make_zip(name, files)
    r = run(work, "--ids-zip", bad)
    check(r.returncode != 0, "%s is refused" % name)
    check(os.path.isfile(os.path.join(dest, "0123456789abcdef.png")), "the installed pack is left as it was after %s" % name)

print("ALL PASSED" if not fails else "%d FAILED" % len(fails))
sys.exit(1 if fails else 0)
