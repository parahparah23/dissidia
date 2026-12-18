#!/usr/bin/env python3
"""Release notes shown before an update (the part of a GitHub release body above the auto-made download table).

  release_notes.py --file releases.json --current 0.1.26 --version 0.1.27     (releases.json = GET /repos/OWNER/REPO/releases, saved by the caller)
  release_notes.py --current 0.1.26 --version 0.1.27 [--api URL]              (fetches it itself; desktop only, the Android app's Python has no DNS)
  release_notes.py --part installer --file releases.json --current 1.0.0 --version 1.0.1   (the Android setup app: --current/--version are
      installer versions; a release counts when it carries DissidiaRecomp-Setup-<version>-android.apk, whatever its tag)

Prints plain text: "# vX.Y.Z" before each version (newest first, only versions newer than --current and up to --version), "• " for list
items, headings and **bold** reduced to plain lines. Prints nothing and exits 0 when there is nothing to show (offline, no notes).
Python 3 standard library only.
"""
import argparse
import json
import os
import re
import sys
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from update import version_key  # noqa: E402

API = "https://api.github.com/repos/schindlershadow/dissidia/releases?per_page=15"
TABLE = re.compile(r"^#+\s*Download ONE file\b", re.I | re.M)   # release/make_notes.py INSTALL: everything from here is the auto download table
APK = re.compile(r"^DissidiaRecomp-Setup-(\d+(?:\.\d+)*)-android\.apk$")   # the setup app, as the release that built it uploads it
MAX_VERSIONS = 5
MAX_LINES = 80


def cut_notes(body):
    """the hand-written part of a release body"""
    m = TABLE.search(body or "")
    return (body[:m.start()] if m else (body or "")).strip()


def to_text(md):
    """simple markdown -> plain lines: headings become their text, '- x' / '* x' become '• x', **bold**, `code`, [t](url) become plain"""
    out = []
    for line in md.replace("\r", "").splitlines():
        s = line.rstrip()
        s = re.sub(r"<!--.*?-->", "", s)
        s = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", s)
        s = re.sub(r"(\*\*|__)(.+?)\1", r"\2", s)
        s = re.sub(r"`([^`]*)`", r"\1", s)
        m = re.match(r"^\s*(#+)\s*(.*)$", s)
        if m:
            s = m.group(2).strip()
            out.append("")
            if s:
                out.append(s)
            continue
        m = re.match(r"^(\s*)[-*+]\s+(.*)$", s)
        if m:
            s = ("  " if len(m.group(1)) >= 2 else "") + "• " + m.group(2)
        out.append(s)
    text = re.sub(r"\n{3,}", "\n\n", "\n".join(out)).strip()
    return text.splitlines()


def release_version(r, part):
    """the version `r` is a release of for `part` (None = not one): game = its vX.Y.Z tag, installer = the setup app APK it built"""
    if part == "installer":
        for a in r.get("assets") or []:
            m = APK.match(str(a.get("name", "")))
            if m:
                return m.group(1)
        return None
    tag = str(r.get("tag_name", ""))
    return tag.lstrip("v") if re.fullmatch(r"v?\d+(\.\d+)*", tag) else None


def build(releases, current, version, max_versions=MAX_VERSIONS, max_lines=MAX_LINES, part="game"):
    """the notes of every release newer than `current` and not newer than `version`, newest first ("" = none)"""
    sel = []
    for r in releases if isinstance(releases, list) else []:
        v = release_version(r, part)
        if v is None or r.get("draft") or r.get("prerelease"):
            continue
        if version_key(current) < version_key(v) <= version_key(version):
            sel.append((version_key(v), v, r.get("body") or ""))
    sel.sort(reverse=True)
    lines = []
    for _, v, body in sel[:max_versions]:
        text = to_text(cut_notes(body))
        if not text:
            continue
        lines += ["# " + ("Setup app " if part == "installer" else "v") + v] + text + [""]
    if len(sel) > max_versions:
        lines.append("(older versions: see the releases page)")
    if len(lines) > max_lines:
        lines = lines[:max_lines] + ["..."]
    return "\n".join(lines).strip()


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--file")
    ap.add_argument("--api", default=API)
    ap.add_argument("--current", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--part", choices=["game", "installer"], default="game")
    a = ap.parse_args(argv)
    try:
        if a.file:
            data = json.load(open(a.file, encoding="utf-8"))
        else:
            req = urllib.request.Request(a.api, headers={"User-Agent": "psprecomp-updater/1", "Accept": "application/vnd.github+json"})
            with urllib.request.urlopen(req, timeout=8) as r:
                data = json.loads(r.read().decode("utf-8"))
        text = build(data, a.current, a.version, part=a.part)
    except Exception:  # noqa: BLE001  (notes are a courtesy: never an error)
        text = ""
    if text:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
