#!/usr/bin/env python3
"""Space warp: does the motion given to the headset lead from each picture back to the one before? (docs/VR.md)

warp_check.py FOLDER [--png OUT]   FOLDER: what PSPRECOMP_XR_WARP_TEST=FOLDER,<first>,<number> wrote.
Prints per picture the mean difference to the picture before: as it is, moved along the motion, and moved the wrong way up / backwards."""
import argparse, glob, os, re
import numpy as np

def load(path, kind):
    w, h = map(int, re.search(r"_(\d+)x(\d+)\.raw$", path).groups())
    if kind == "c":
        return np.fromfile(path, np.uint8).reshape(h, w, 4)[::-1, :, :3].astype(np.float32)
    return np.fromfile(path, np.float16).reshape(h, w, 4).astype(np.float32)

def sample(img, x, y):   # bilinear, one eye
    h, w = img.shape[:2]
    x = np.clip(x, 0, w - 1.001); y = np.clip(y, 0, h - 1.001)
    x0, y0 = x.astype(int), y.astype(int); fx, fy = (x - x0)[..., None], (y - y0)[..., None]
    return (img[y0, x0] * (1 - fx) + img[y0, x0 + 1] * fx) * (1 - fy) + (img[y0 + 1, x0] * (1 - fx) + img[y0 + 1, x0 + 1] * fx) * fy

def main():
    a = argparse.ArgumentParser(); a.add_argument("dir"); a.add_argument("--png"); a = a.parse_args()
    cs = {int(os.path.basename(p)[1:5]): p for p in glob.glob(a.dir + "/c*.raw")}
    ms = {int(os.path.basename(p)[1:5]): p for p in glob.glob(a.dir + "/m*.raw")}
    tot = np.zeros(4); n = 0
    for i in sorted(cs):
        if i - 1 not in cs or i not in ms: continue
        now, was, mv = load(cs[i], "c"), load(cs[i - 1], "c"), load(ms[i], "m")
        if now.shape != was.shape: continue
        h, w = now.shape[0], now.shape[1] // 2; mw = mv.shape[1] // 2
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32); err = np.zeros(4); shown = []
        for e in range(2):
            N, W, M = now[:, e * w:(e + 1) * w], was[:, e * w:(e + 1) * w], mv[:, e * mw:(e + 1) * mw]
            m = M[(yy * mv.shape[0] / h).astype(int), (xx * mw / w).astype(int)]
            dx, dy = m[..., 0] * w / 2, -m[..., 1] * h / 2   # (given with y upwards)
            for k, (sx, sy) in enumerate([(0, 0), (1, 1), (1, -1), (-1, -1)]):
                d = np.abs(sample(W, xx - sx * dx, yy - sy * dy) - N).mean(-1); err[k] += d.mean() / 2
                if k < 2 and e == 0: shown.append(np.repeat(np.clip(d * 3, 0, 255)[..., None], 3, -1))
            if e == 0: shown = [N, np.dstack([np.clip(128 + dx * 4, 0, 255), np.clip(128 + dy * 4, 0, 255), np.full_like(dx, 128)])] + shown; big = np.hypot(dx, dy)
        tot += err; n += 1
        print(f"{i}: as it is {err[0]:.2f}, along the motion {err[1]:.2f}, upside down {err[2]:.2f}, backwards {err[3]:.2f}; motion mean {big.mean():.1f} max {big.max():.0f} pixels")
        if a.png:
            from PIL import Image
            os.makedirs(a.png, exist_ok=True)
            Image.fromarray(np.vstack([np.hstack(shown[:2]), np.hstack(shown[2:])]).astype(np.uint8)).save(f"{a.png}/w{i:04d}.png")
    if n: print("mean of %d: as it is %.2f, along the motion %.2f, upside down %.2f, backwards %.2f" % (n, *(tot / n)))

main()
