#!/usr/bin/env python3
"""Fetch what a release reuses from the latest published one (docs/installer.md "Separate installer and game releases").

  fetch_part.py manifest  --url URL -o manifest.json            the latest manifest (signature checked with the committed key)
  fetch_part.py part      --manifest FILE --component installer|game --platform P -o DIR
  fetch_part.py android   --manifest FILE -o FILE               the Android setup app (the installer part's APK) of the release that built it

`part` downloads that part's component archive (sha256 from the manifest) into DIR and prints its path; for the installer it also
unpacks the wizard program and component.json next to it (DIR/DissidiaRecomp[.exe], DIR/component.json). Exit 2 when the manifest
has no such part (a release from before the split: build both parts). Python 3 standard library only.
"""
import argparse
import hashlib
import json
import os
import sys
import tarfile
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))
sys.path.insert(0, os.path.join(REPO, "games", "dissidia", "tools"))
import ed25519  # noqa: E402


def get(url):
    req = urllib.request.Request(url, headers={"User-Agent": "psprecomp-release/1"})
    with urllib.request.urlopen(req, timeout=120) as r:
        return r.read()


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def download(url, dest, sha):
    req = urllib.request.Request(url, headers={"User-Agent": "psprecomp-release/1"})
    with urllib.request.urlopen(req, timeout=300) as r, open(dest, "wb") as f:
        while True:
            b = r.read(1 << 20)
            if not b:
                break
            f.write(b)
    if sha256_file(dest) != sha:
        os.remove(dest)
        sys.exit("fetch_part: %s does not match the manifest's sha256" % url)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("manifest")
    m.add_argument("--url", required=True)
    m.add_argument("-o", "--output", required=True)
    m.add_argument("--key", default=os.path.join(REPO, "games", "dissidia", "update_key.pub"), help="the public key (tests)")
    p = sub.add_parser("part")
    p.add_argument("--manifest", required=True)
    p.add_argument("--component", required=True, choices=["installer", "game"])
    p.add_argument("--platform", required=True)
    p.add_argument("-o", "--output", required=True)
    d = sub.add_parser("android")
    d.add_argument("--manifest", required=True)
    d.add_argument("-o", "--output", required=True)
    a = ap.parse_args()

    if a.cmd == "manifest":
        body = get(a.url)
        key = a.key
        if os.path.isfile(key):
            sig = bytes.fromhex(get(a.url + ".sig").decode("ascii").strip())
            if not ed25519.verify(bytes.fromhex(open(key).read().strip()), body, sig):
                sys.exit("fetch_part: the latest manifest's signature is not valid")
        json.loads(body)
        open(a.output, "wb").write(body)
        print(a.output)
        return 0

    man = json.load(open(a.manifest))
    if a.cmd == "android":
        e = ((man.get("components") or {}).get("installer") or {}).get("platforms", {}).get("android-aarch64") \
            or (man.get("platforms") or {}).get("android-aarch64")   # a manifest from before the split
        if not e:
            sys.exit("fetch_part: the manifest has no Android setup app")
        download(e["url"], a.output, e["sha256"])
        print(a.output)
        return 0

    c = (man.get("components") or {}).get(a.component)
    e = (c or {}).get("platforms", {}).get(a.platform)
    if not e:
        print("fetch_part: the latest release has no %s part for %s" % (a.component, a.platform), file=sys.stderr)
        return 2
    os.makedirs(a.output, exist_ok=True)
    arch = os.path.join(a.output, e["asset"])
    download(e["url"], arch, e["sha256"])
    if a.component == "installer":   # the wizard program and its component.json, for build_release.py --installer-from
        want = ("DissidiaRecomp", "DissidiaRecomp.exe", "component.json")
        if arch.endswith(".zip"):
            with zipfile.ZipFile(arch) as z:
                for n in z.namelist():
                    if n.count("/") == 1 and n.split("/")[1] in want:
                        open(os.path.join(a.output, n.split("/")[1]), "wb").write(z.read(n))
        else:
            with tarfile.open(arch) as t:
                for n in t.getnames():
                    if n.count("/") == 1 and n.split("/")[1] in want:
                        open(os.path.join(a.output, n.split("/")[1]), "wb").write(t.extractfile(n).read())
        for f in ("DissidiaRecomp", "DissidiaRecomp.exe"):
            if os.path.isfile(os.path.join(a.output, f)):
                os.chmod(os.path.join(a.output, f), 0o755)
    print(arch)
    return 0


if __name__ == "__main__":
    sys.exit(main())
