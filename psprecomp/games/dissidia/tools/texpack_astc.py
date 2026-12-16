#!/usr/bin/env python3
"""Convert an id-named texture pack (<16 hex>.png) to ASTC files (<id>.astc, ARM's .astc container) for phones (issue #145).

Each texture gets the largest block (6x6, then 5x5, then 4x4) whose decoded picture stays within the quality floor (alpha-weighted
PSNR, --min-psnr), so world art shrinks to ~3.6 bits per pixel while text and fine UI keep 4x4. Incremental: a texture whose PNG
did not change (fnv1a64 in the out dir's .astc_src) is not encoded again. Writes <out>/hashes.txt (<id> <fnv1a64 of the .astc>,
the format the game's updater reads, texpack_download.cpp).

  texpack_astc.py --astcenc ~/tools/astc/src/build/Source/astcenc-avx2 SRC_DIR OUT_DIR [-j 8] [--min-psnr 40] [--no-mips]

Mip levels (default on): after level 0 each file carries its smaller levels, so a GPU with ASTC samples the blocks as they are
(no CPU decode, no glGenerateMipmap, which compressed textures cannot do). Layout after level 0's blocks: "PRMP", version 1, the
count of extra levels, 10 zero bytes, then levels 1..n (each max(1, w >> i) x max(1, h >> i), level 0's block size, down to 1x1).
Readers of the plain .astc container (older game builds, astcenc -dl) decode level 0 and ignore the tail. Each level is a 2x2 box
filter of the one above (straight alpha, like glGenerateMipmap). About +33% file size. runtime/src/psp_astc.cpp psp_astc_levels.
"""
import argparse, concurrent.futures as cf, hashlib, os, shutil, subprocess, sys, tempfile

import numpy as np
from PIL import Image

BLOCKS = ("6x6", "5x5", "4x4")


def fnv_file(path):
    # the game's updater hash (fnv1a64 over the file bytes, as tools/make_hashes.py in the texture repo)
    h = 1469598103934665603
    with open(path, "rb") as f:
        for b in f.read():
            h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def sha_file(path):
    return hashlib.sha1(open(path, "rb").read()).hexdigest()[:16]


def psnr(a, b):
    a = a.astype(np.float64); b = b.astype(np.float64)
    w = a[..., 3:] / 255.0
    mse = (((a[..., :3] - b[..., :3]) ** 2) * w).mean() + ((a[..., 3] - b[..., 3]) ** 2).mean() * 0.25
    return 99.0 if mse < 1e-6 else 10 * np.log10(255.0 ** 2 / mse)


def _area_axis(a, n, axis):
    """Resample axis `axis` of a float array to n samples, each the mean over the source span it covers (area / box filter)."""
    m = a.shape[axis]
    if m == n:
        return a
    edges = np.arange(n + 1) * (m / n)
    c = np.concatenate([np.zeros_like(np.take(a, [0], axis)), np.cumsum(a, axis=axis)], axis=axis)

    def at(x):   # integral of the source from 0 to x (linear inside a sample)
        i = np.minimum(np.floor(x).astype(int), m - 1)
        f = (x - i).reshape([-1 if k == axis else 1 for k in range(a.ndim)])
        return np.take(c, i, axis) + f * np.take(a, i, axis)
    s = at(edges)
    return (np.take(s, np.arange(1, n + 1), axis) - np.take(s, np.arange(n), axis)) / (m / n)


def box_down(a):
    """One mip step of a float RGBA array: size max(1, n >> 1) on each axis (as GL sizes levels), each pixel the mean of the
    source area it covers (a 2x2 box for even sizes; straight alpha, like glGenerateMipmap)."""
    h, w = a.shape[:2]
    a = _area_axis(a, max(1, h >> 1), 0)
    return _area_axis(a, max(1, w >> 1), 1)


def mip_tail(astcenc, ref, blk, quality, td):
    """The PRMP tail (header + levels 1..n) for an RGBA uint8 picture, encoded in block size blk."""
    lv = ref.astype(np.float64)
    out = []
    while lv.shape[0] > 1 or lv.shape[1] > 1:
        lv = box_down(lv)
        i = len(out) + 1
        png = os.path.join(td, "mip%d.png" % i); o = os.path.join(td, "mip%d.astc" % i)
        Image.fromarray(np.clip(np.rint(lv), 0, 255).astype(np.uint8), "RGBA").save(png)
        subprocess.run([astcenc, "-cl", png, o, blk, quality, "-silent", "-j", "1"], check=True)
        data = open(o, "rb").read()
        bx, by = (int(v) for v in blk.split("x"))
        assert lv.shape[:2] == (max(1, ref.shape[0] >> i), max(1, ref.shape[1] >> i)), (lv.shape, ref.shape, i)
        want = ((lv.shape[1] + bx - 1) // bx) * ((lv.shape[0] + by - 1) // by) * 16
        if len(data) != 16 + want:
            raise RuntimeError("astcenc wrote %d bytes for a %dx%d level, expected %d" % (len(data), lv.shape[1], lv.shape[0], 16 + want))
        out.append(data[16:])
    if not out:
        return b""
    return b"PRMP" + bytes([1, len(out)]) + bytes(10) + b"".join(out)


def encode(astcenc, src, dst, min_psnr, quality, mips=True):
    ref = np.asarray(Image.open(src).convert("RGBA"))
    with tempfile.TemporaryDirectory() as td:
        last = None
        for blk in BLOCKS:
            o = os.path.join(td, blk + ".astc"); d = os.path.join(td, blk + ".png")
            subprocess.run([astcenc, "-cl", src, o, blk, quality, "-silent", "-j", "1"], check=True)
            subprocess.run([astcenc, "-dl", o, d, "-silent", "-j", "1"], check=True)
            q = psnr(ref, np.asarray(Image.open(d).convert("RGBA")))
            last = (o, blk, q)
            if q >= min_psnr:
                break
        shutil.copyfile(last[0], dst + ".tmp")
        if mips:
            tail = mip_tail(astcenc, ref, last[1], quality, td)
            with open(dst + ".tmp", "ab") as fh:
                fh.write(tail)
        os.replace(dst + ".tmp", dst)
        return last[1], last[2]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("src"); ap.add_argument("out")
    ap.add_argument("--astcenc", default=os.path.expanduser("~/tools/astc/src/build/Source/astcenc-avx2"))
    ap.add_argument("-j", type=int, default=os.cpu_count())
    ap.add_argument("--min-psnr", type=float, default=40.0)
    ap.add_argument("--quality", default="-medium")
    ap.add_argument("--no-mips", action="store_true", help="level 0 only (the files of the first ASTC pack)")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    state_f = os.path.join(a.out, ".astc_src")
    state = {}
    if os.path.isfile(state_f):
        for line in open(state_f):
            p = line.split()
            if len(p) >= 2: state[p[0]] = p[1:]
    ids = sorted(f[:-4] for f in os.listdir(a.src) if len(f) == 20 and f.endswith(".png"))
    todo = []
    src_hash = {}
    for i in ids:
        h = sha_file(os.path.join(a.src, i + ".png"))
        src_hash[i] = h
        st = state.get(i, [None])
        mips_ok = (len(st) >= 4 and st[3] == "m") != a.no_mips   # (a file of the other kind is made again)
        if st[0] != h or not mips_ok or not os.path.isfile(os.path.join(a.out, i + ".astc")):
            todo.append(i)
    for f in os.listdir(a.out):   # textures removed from the source
        if f.endswith(".astc") and f[:-5] not in src_hash:
            os.remove(os.path.join(a.out, f)); state.pop(f[:-5], None)
    print("texpack_astc: %d textures, %d to encode" % (len(ids), len(todo)), flush=True)
    counts = {}
    with cf.ThreadPoolExecutor(a.j) as ex:
        futs = {ex.submit(encode, a.astcenc, os.path.join(a.src, i + ".png"), os.path.join(a.out, i + ".astc"), a.min_psnr, a.quality, not a.no_mips): i for i in todo}
        for n, f in enumerate(cf.as_completed(futs), 1):
            i = futs[f]
            blk, q = f.result()
            state[i] = [src_hash[i], blk, "%.1f" % q, "-" if a.no_mips else "m"]
            counts[blk] = counts.get(blk, 0) + 1
            if n % 100 == 0 or n == len(todo):
                print("  %d/%d %s" % (n, len(todo), counts), flush=True)
                with open(state_f, "w") as fh:
                    fh.writelines("%s %s\n" % (k, " ".join(v)) for k, v in sorted(state.items()))
    with open(state_f, "w") as fh:
        fh.writelines("%s %s\n" % (k, " ".join(v)) for k, v in sorted(state.items()))
    with open(os.path.join(a.out, "hashes.txt"), "w") as fh:
        fh.write("# <id> <fnv1a64 of textures/<id>.astc> - written by texpack_astc.py\n")
        for i in ids:
            fh.write("%s %s\n" % (i, fnv_file(os.path.join(a.out, i + ".astc"))))
    tot_src = sum(os.path.getsize(os.path.join(a.src, i + ".png")) for i in ids)
    tot_out = sum(os.path.getsize(os.path.join(a.out, i + ".astc")) for i in ids)
    print("texpack_astc: PNG %.0f MB -> ASTC %.0f MB (%.0f%%)" % (tot_src / 1e6, tot_out / 1e6, 100.0 * tot_out / max(1, tot_src)))


if __name__ == "__main__":
    main()
