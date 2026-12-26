#!/usr/bin/env python3
"""The downloads of update.py (HTTP Range requests; without them everything is downloaded from the start as a plain file).

whole     an archive. It arrives in RELEASE_DIR/.update-<part>-<sha256>.part; a broken connection is continued where it stopped, and so is the
          file a stopped or failed update left behind.
changed   of a .zip only what differs from the installed files: its component.json, and the entries whose sha256 the installed files do not
          have, copied out of the published archive into a small .zip of the same form. The manifest names the sha256 of component.json
          ("files_sha256"), component.json that of every file, and all of it is checked here, so the small .zip is as trustworthy as the
          whole archive with the sha256 of the manifest. Anything unexpected: the whole archive is downloaded.
Python 3 standard library only.
"""
import concurrent.futures
import errno
import glob
import hashlib
import http.client
import json
import os
import struct
import time
import urllib.error
import zipfile
import zlib

TRIES = 5                  # broken connections in a row without a new byte
PAUSE = 1.0                # seconds before the second try, doubled each time
CHUNK = 1 << 18
KEEP_BACK = 1 << 20        # the end of a file that a power cut left may never have reached the disk
GAP = 256 << 10            # unchanged bytes between two changed files that are fetched along: cheaper than one more request
WORTH_IT = 8 << 20         # below this size the whole archive is fetched at once
EOCD, CENTRAL = struct.Struct("<4s4H2LH"), struct.Struct("<4s6H3L5H2L")


class NoRange(Exception):
    """The server sends the whole file whatever part is asked for."""


class Damaged(Exception):
    pass


_hashes = {}   # an update looks at the 20,000 installed files twice: before the download and before it replaces them


def sha256_file(path):
    st = os.stat(path)
    key = (path, st.st_size, st.st_mtime_ns, st.st_ino)
    if key not in _hashes:
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        _hashes[key] = h.hexdigest()
    return _hashes[key]


class Source:
    """One published file. open_url(url, headers) gives a response object as urllib.request does."""

    def __init__(self, url, open_url):
        self.url, self.open_url = url, open_url
        self.at = url          # where the server sent us last (GitHub: a signed address that is valid for a while)
        self.total = 0         # the file's size, once an answer named it

    def blocks(self, start, end=None):
        """(offset, data) from `start` up to `end` (None: the end of the file). After a broken connection the rest is asked for. A server that does not
        know ranges sends the whole file: with `end` that is NoRange, without it the offsets begin at 0 again (once)."""
        fails, again = 0, False
        while end is None or start < end:
            try:
                headers = {} if end is None and start == 0 else {"Range": "bytes=%d-%s" % (start, "" if end is None else end - 1)}
                with self.open_url(self.at, headers) as r:
                    length = r.headers.get("Content-Length")
                    if getattr(r, "status", None) == 206:
                        where = r.headers.get("Content-Range", "")          # bytes <first>-<last>/<size>
                        if not where.startswith("bytes %d-" % start):
                            raise OSError("the server sent another part: " + where)
                        stop = int(where.split("-", 1)[1].split("/")[0]) + 1
                        size = where.rsplit("/", 1)[1]
                        self.total = int(size) if size.isdigit() else self.total
                    elif end is not None:
                        raise NoRange()
                    else:
                        again = start > 0
                        start, stop = 0, int(length) if length else None
                        self.total = stop or self.total
                    self.at = r.geturl()
                    if end is not None:
                        stop = min(stop, end)
                    while stop is None or start < stop:
                        data = r.read(CHUNK if stop is None else min(CHUNK, stop - start))
                        if not data:
                            if stop is None:                                # no size given: the end of the answer is the end of the file
                                return
                            raise OSError("the connection was closed after %d of %d bytes" % (start, stop))
                        yield start, data
                        start += len(data)
                        fails = 0
                if end is None and start >= (self.total or start):
                    return
            except (OSError, http.client.HTTPException) as e:
                fails += 1
                gone = isinstance(e, urllib.error.HTTPError) and e.code in (404, 410, 416) and self.at == self.url
                if fails >= TRIES or gone or again:
                    raise
                self.at = self.url
                time.sleep(2 ** (fails - 1) * PAUSE)

    def get(self, start, end):
        return b"".join(d for _, d in self.blocks(start, end))


def part_file(root, p, sha=None):
    kind = p["asset"].split("-")[1]        # DissidiaRecomp-game-<version>-..., -installer-..., or a combined archive's version
    return os.path.join(root, ".update-%s-%s.part" % (kind if kind in ("game", "installer") else "all", sha or p["sha256"][:16]))


def forget_parts(root, p, but_this=False):
    """The unfinished downloads of this part of a release go (those of other versions; also this one's unless but_this)."""
    keep = part_file(root, p) if but_this else None
    for old in glob.glob(part_file(glob.escape(root), p, "*")):
        if old != keep:
            try:
                os.remove(old)
            except OSError:
                pass


def whole(p, dest, root, open_url, progress):
    """The archive of the manifest entry `p` into `dest`."""
    part = part_file(root, p)
    forget_parts(root, p, True)
    for last_try in (False, True):
        try:
            pos = max(0, os.path.getsize(part) - KEEP_BACK)
        except OSError:
            pos = 0
        resumed = pos > 0
        src = Source(p["url"], open_url)
        f = None
        try:
            for start, data in src.blocks(pos):
                if f is None:
                    f = open(part, "r+b" if resumed else "wb")
                    f.seek(pos)
                    f.truncate()
                if start != pos:           # the whole file again
                    f.seek(start)
                    f.truncate()
                f.write(data)
                pos = start + len(data)
                progress(pos, src.total or p["size"])
        except OSError as e:
            too_long = resumed and getattr(e, "code", None) == 416   # what is here is longer than the file: from the start
            if too_long or e.errno == errno.ENOSPC:
                if f:
                    f.close()
                forget_parts(root, p)
            if not too_long or last_try:
                raise
            continue
        finally:
            if f:
                f.close()
        if f and sha256_file(part) == p["sha256"]:
            os.replace(part, dest)
            return
        forget_parts(root, p)
        if not resumed or last_try:
            raise Damaged("the downloaded file is damaged (checksum mismatch); nothing was changed")


def installed_as(root, rel, info):
    p = os.path.join(root, *rel.split("/"))
    try:
        return ("size" not in info or os.path.getsize(p) == info["size"]) and sha256_file(p) == info["sha256"]
    except OSError:
        return False


class Entry:
    def __init__(self, name, offset, record):
        self.name, self.offset, self.record = name, offset, record
        self.rel = name.split("/", 1)[1] if "/" in name else ""


def directory(src, size):
    """The archive's entries by their position, and where the directory behind them begins."""
    tail = src.get(size - EOCD.size, size)
    sig, disk, cd_disk, here, count, cd_size, cd_at, comment = EOCD.unpack(tail)
    if sig != b"PK\5\6" or disk or cd_disk or here != count or count == 0xFFFF or comment or cd_at + cd_size + EOCD.size != size:
        raise ValueError("not a plain zip file")
    cd = src.get(cd_at, cd_at + cd_size)
    out, at = [], 0
    for _ in range(count):
        f = CENTRAL.unpack_from(cd, at)
        n = CENTRAL.size + f[10] + f[11] + f[12]
        if f[0] != b"PK\1\2" or f[16] == 0xFFFFFFFF or f[8] == 0xFFFFFFFF or f[9] == 0xFFFFFFFF or at + n > len(cd):
            raise ValueError("unexpected zip directory")
        name = cd[at + CENTRAL.size:at + CENTRAL.size + f[10]]
        out.append(Entry(name.decode("utf-8" if f[3] & 0x800 else "cp437"), f[16], cd[at:at + n]))
        at += n
    out.sort(key=lambda e: e.offset)
    return out, cd_at


def small_zip(src, picked, path, progress):
    """A .zip of the picked (entry, end of its data), copied as they are."""
    runs = []                              # [start, end, entries]: neighbours share a request
    for e, end in sorted(picked, key=lambda x: x[0].offset):
        if runs and e.offset - runs[-1][1] <= GAP:
            runs[-1][1] = max(runs[-1][1], end)
            runs[-1][2].append(e)
        else:
            runs.append([e.offset, end, [e]])
    total, got, records = sum(b - a for a, b, _ in runs), 0, []
    with open(path, "wb") as f:
        for a, b, entries in runs:
            base = f.tell()
            for start, data in src.blocks(a, b):
                f.seek(base + start - a)
                f.write(data)
                got += len(data)
                progress(min(got, total), total)
            for e in entries:              # the position in the record's last field before the name
                records.append(e.record[:CENTRAL.size - 4] + struct.pack("<L", base + e.offset - a) + e.record[CENTRAL.size:])
        cd_at = f.tell()
        f.write(b"".join(records))
        f.write(EOCD.pack(b"PK\5\6", 0, 0, len(records), len(records), f.tell() - cd_at, cd_at, 0))
    return total


def changed(p, dest, root, open_url, progress, say):
    """The small .zip into `dest`; False when the whole archive is needed."""
    size = p["size"]
    if not (p["url"].startswith("http") and p["asset"].endswith(".zip") and p.get("files_sha256") and size > WORTH_IT):
        return False
    try:
        src = Source(p["url"], open_url)
        entries, cd_at = directory(src, size)
        ends = dict(zip((e.offset for e in entries), [e.offset for e in entries[1:]] + [cd_at]))
        by_rel = {e.rel: e for e in entries}
        listing = by_rel["component.json"]
        small_zip(src, [(listing, ends[listing.offset])], dest, lambda a, b: None)
        with zipfile.ZipFile(dest) as z:
            text = z.read(listing.name)
        if hashlib.sha256(text).hexdigest() != p["files_sha256"]:
            raise ValueError("its file list is not the one the manifest names")
        files = json.loads(text)["files"]
        say("[update] Comparing the installed files")
        with concurrent.futures.ThreadPoolExecutor(4) as ex:
            same = dict(zip(files, ex.map(lambda rel: installed_as(root, rel, files[rel]), files)))
        need = [rel for rel in files if not same[rel]]
        picked = [(e, ends[e.offset]) for e in [listing] + [by_rel[rel] for rel in need]]
        n = sum(end - e.offset for e, end in picked)
        if n > size * 0.7:
            return False
        say("[update] %d of %d files differ: %.1f MB of %.0f MB are needed" % (len(need), len(files), n / 1e6, size / 1e6))
        small_zip(src, picked, dest, progress)
        with zipfile.ZipFile(dest) as z:
            if hashlib.sha256(z.read(listing.name)).hexdigest() != p["files_sha256"]:
                raise ValueError("its file list changed")
            for rel in need:
                h = hashlib.sha256()
                with z.open(by_rel[rel].name) as f:
                    for chunk in iter(lambda: f.read(1 << 20), b""):
                        h.update(chunk)
                if h.hexdigest() != files[rel]["sha256"]:
                    raise ValueError("%s does not match the list" % rel)
        forget_parts(root, p)
        return True
    except (NoRange, OSError, http.client.HTTPException, ValueError, KeyError, struct.error, zipfile.BadZipFile, zlib.error, NotImplementedError) as e:
        say("[update] Downloading the whole archive (%s)" % (str(e) or type(e).__name__))
        return False
