#!/usr/bin/env python3
"""Offline checks of the HD texture pack's pin (fetch_textures.py PACK_REF / PACK_INI_SHA256).

On 15 Dec 2026 the community pack's old home (Niosa/D012FFRT) had every texture replaced by one photo on main, and installs that followed
main got it. The pack is now pinned to a checked commit of Niosa/D012HD and offered only while its textures.ini there matches a sha256.
Three places carry those values: fetch_textures.py (desktop installs, unpacking on Android), setup/extras.cpp (the Android app's
check and download) and games/dissidia/runtime/texpack_download.cpp (the game's own Download row). This test fails when they differ,
and checks that an archive with another textures.ini is refused before anything is unpacked. No network.
"""
import hashlib
import io
import os
import re
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, HERE)
import fetch_textures as ft  # noqa: E402

fails = []


def check(ok, what):
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        fails.append(what)


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


# the same pin everywhere
check(ft.REPO == "Niosa/D012HD", "fetch_textures.py downloads Niosa/D012HD")
check(re.fullmatch(r"[0-9a-f]{40}", ft.PACK_REF) is not None, "PACK_REF is a full commit id (not a branch)")
check(re.fullmatch(r"[0-9a-f]{64}", ft.PACK_INI_SHA256) is not None, "PACK_INI_SHA256 is a sha256")
for rel in ("setup/extras.cpp", "games/dissidia/runtime/texpack_download.cpp"):
    src = read(rel)
    check(ft.PACK_REF in src and ft.PACK_INI_SHA256 in src, rel + " has the same PACK_REF and PACK_INI_SHA256")
    check("D012FFRT/zip" not in src and "/zip/main\"" not in src.split("dissidia-hd-textures")[0], rel + " downloads no branch of the community pack")

# an archive is unpacked only with the checked textures.ini
ini = b"[options]\nversion = 1\n"
tmp = tempfile.mkdtemp(prefix="ft_test_")


def make_zip(name, files):
    p = os.path.join(tmp, name)
    with zipfile.ZipFile(p, "w") as z:
        for n, data in files.items():
            z.writestr(n, data)
    return p


real_sha = ft.PACK_INI_SHA256
try:
    ft.PACK_INI_SHA256 = hashlib.sha256(ini).hexdigest()
    check(ft.zip_ini_problem(make_zip("good.zip", {"D012HD-x/textures.ini": ini, "D012HD-x/a.png": b"x"})) == "", "the checked textures.ini passes")
    check(ft.zip_ini_problem(make_zip("bad.zip", {"D012FFRT-main/textures.ini": b"other"})) != "", "another textures.ini is refused")
    check(ft.zip_ini_problem(make_zip("none.zip", {"D012HD-x/a.png": b"x"})) != "", "an archive without textures.ini is refused")
    with open(os.path.join(tmp, "broken.zip"), "wb") as f:
        f.write(b"PK not a zip")
    check(ft.zip_ini_problem(os.path.join(tmp, "broken.zip")) != "", "a damaged archive is refused")
finally:
    ft.PACK_INI_SHA256 = real_sha

# the whole tool refuses a wrong archive and leaves the installed pack alone
work = os.path.join(tmp, "work")
os.makedirs(os.path.join(work, "disc0", "PSP_GAME"))
old = os.path.join(work, "mods", "texpacks", "recomp-hd")
os.makedirs(old)
with open(os.path.join(old, "textures.ini"), "wb") as f:
    f.write(b"installed before")
bad = make_zip("bad2.zip", {"D012FFRT-main/textures.ini": b"other", "D012FFRT-main/a.png": b"x"})
r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "fetch_textures.py"), work, "--no-ids", "--zip", bad], capture_output=True, text=True)
check(r.returncode != 0 and "not the checked version" in r.stdout, "fetch_textures.py refuses an archive that is not the checked version")
with open(os.path.join(old, "textures.ini"), "rb") as f:
    check(f.read() == b"installed before", "the installed pack is left as it was")
check(os.path.exists(bad), "an archive given with --zip is not deleted")

print("ALL PASSED" if not fails else "%d FAILED" % len(fails))
sys.exit(1 if fails else 0)
