#!/usr/bin/env python3
"""texpack_upscale.py - batch-upscale texpack_extract.py output with realesrgan-ncnn-vulkan, with the safety rules we settled on.

    texpack_upscale.py <extract dir> <out dir> --esrgan DIR_WITH_BINARY [--limit N]

Reads <extract>/index.tsv, upscales every uncovered texture (covered=0) into <out>/<id>.png:
  - map/stage textures (sources under map/ ) use realesrgan-x4plus, everything else realesrgan-x4plus-anime;
  - near-uniform textures (colour+alpha std < 3) get a plain Lanczos 4x: a model would invent detail on flat art;
  - small cut-out textures (<=128 px with transparency: face icons, sprites) are 60% Lanczos + 40% model, because the model
    invents faces from so few pixels;
  - the original alpha channel is resized (bilinear) and re-attached, and the original colour is restored where alpha ~ 0;
  - textures whose larger side is > --max4x (256) are brought back down to 2x (repo size), the rest stay 4x (the 480x272 slides and
    backgrounds are run with --max4x 480).
Finished ids are skipped, so a run can be resumed. Needs numpy + Pillow.
"""
import argparse, os, shutil, subprocess, sys
import numpy as np
from PIL import Image

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ext'); ap.add_argument('out'); ap.add_argument('--esrgan', required=True)
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--max4x', type=int, default=256, help='textures with a larger side up to this get the full 4x (default 256; larger ones 2x)')
    ap.add_argument('--only-src', default='', help='regex: only textures whose source path matches (e.g. chara_image)')
    ap.add_argument('--only-in', default='', help='only ids that already have a PNG in this folder (redo our own upscales, leave the rest to the other pack)')
    ap.add_argument('--full-model-src', default='', help='regex: these sources keep the full model output, no Lanczos blend (the battle HUD portraits: ~100 px of real art)')
    a = ap.parse_args()
    import re
    rows = []
    for l in open(os.path.join(a.ext, 'index.tsv')):
        if l.startswith('#'): continue
        f = l.rstrip('\n').split('\t')
        if a.only_src and not re.search(a.only_src, f[5]): continue
        if a.only_in and not os.path.exists(os.path.join(a.only_in, f[0] + '.png')): continue
        if f[4] == '0' or a.only_src: rows.append((f[0], f[5]))
    if a.limit: rows = rows[:a.limit]
    a.out = os.path.abspath(a.out); a.ext = os.path.abspath(a.ext); a.esrgan = os.path.abspath(a.esrgan)
    os.makedirs(a.out, exist_ok=True)
    work = os.path.join(a.out, '.work'); shutil.rmtree(work, ignore_errors=True)
    todo = {'x4plus': [], 'x4plus-anime': []}
    flat = []
    for i, src in rows:
        if os.path.exists(os.path.join(a.out, i + '.png')): continue
        im = np.array(Image.open(os.path.join(a.ext, 'src', i + '.png')).convert('RGBA')).astype(float)
        if im.std(axis=(0, 1)).max() < 3: flat.append(i); continue
        todo['x4plus' if ' ' not in src and src.startswith('map/') or src.split('#')[0].startswith('map/') else 'x4plus-anime'].append(i)
    print('flat', len(flat), {k: len(v) for k, v in todo.items()}, flush=True)
    raw = {}
    for model, ids in todo.items():
        if not ids: continue
        d_in = os.path.join(work, model, 'in'); d_out = os.path.join(work, model, 'out')
        os.makedirs(d_in); os.makedirs(d_out)
        for i in ids: shutil.copy(os.path.join(a.ext, 'src', i + '.png'), os.path.join(d_in, i + '.png'))
        r = subprocess.run([os.path.join(a.esrgan, 'realesrgan-ncnn-vulkan'), '-i', d_in, '-o', d_out, '-n', 'realesrgan-' + model, '-s', '4', '-g', '0'],
                           cwd=a.esrgan, stderr=None)
        for i in ids: raw[i] = os.path.join(d_out, i + '.png')
    srcs = dict(rows)
    def finish(i, up):
        o = Image.open(os.path.join(a.ext, 'src', i + '.png')).convert('RGBA')
        w, h = o.size
        s = 4 if max(w, h) <= a.max4x else 2
        tgt = (w * s, h * s)
        if up is None: u = o.resize(tgt, Image.LANCZOS)
        else:
            u = Image.open(up).convert('RGBA')
            if u.size != tgt: u = u.resize(tgt, Image.LANCZOS)
            cut = o.getchannel('A').getextrema() != (255, 255)
            if cut and max(w, h) <= 128 and not (a.full_model_src and re.search(a.full_model_src, srcs.get(i, ''))):
                # small cut-out art (portraits, icons): the model redraws faces from ~40 px of source; keep 60% Lanczos
                u = Image.blend(o.resize(tgt, Image.LANCZOS), u, 0.4)
            if cut:
                # The model turns the colour of fully transparent pixels black (the game's own is often white), and a
                # blend that still reads those texels (title screen: grey wash and boxes) shows it. Where alpha is ~0
                # the original colour is put back; alpha comes from the original with bilinear (no ringing).
                alpha = np.asarray(o.getchannel('A').resize(tgt, Image.BILINEAR)).astype(np.float32)
                orgb = np.asarray(o.convert('RGB').resize(tgt, Image.NEAREST)).astype(np.float32)
                urgb = np.asarray(u.convert('RGB')).astype(np.float32)
                m = np.clip(1 - alpha / 16.0, 0, 1)[..., None]
                rgb = np.clip(urgb * (1 - m) + orgb * m + 0.5, 0, 255)
                u = Image.fromarray(np.concatenate([rgb, alpha[..., None]], -1).astype(np.uint8), 'RGBA')
            else:
                u.putalpha(255)
        arr = np.array(u.convert('RGBA'))
        arr[(arr[..., :3] >= 251).all(-1), :3] = 255      # the model drifts white to 254; layered textures darken
        u = Image.fromarray(arr, 'RGBA')
        u.save(os.path.join(a.out, i + '.png'), optimize=True)
    n = 0
    for i in flat: finish(i, None); n += 1
    for i, p in raw.items():
        if os.path.exists(p): finish(i, p); n += 1
    shutil.rmtree(work, ignore_errors=True)
    print('wrote', n, 'of', len(rows), '->', a.out)

if __name__ == '__main__': main()
