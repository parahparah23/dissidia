#!/usr/bin/env python3
"""A Bravery number that would KO keeps all its digits solid on the pictures between two game frames.

    test_lethal_digits.py --work W [--seconds 12] [--out DIR] [--env K=V ...]

Kain (1316 Bravery) stands before Lightning (1260 HP) at 90 fps; every picture's four digits are looked at. A digit is a solid quad with a
pulsing glow in the same place; paired with the glow of the frame before it was see-through every 40 game frames.
PSPRECOMP_INTERP_2DPICK_OLD=1 in the environment (or --env) must make it fail. Needs numpy, Pillow and a graphics card; about 25 s.
"""
import argparse, glob, os, re, socket, struct, subprocess, sys, tempfile, time

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
DIGITS = {'first 1': (63, 211), '3': (82, 216), 'second 1': (101, 207), '6': (120, 214)}   # top left of each 26 x 36 quad, PSP pixels
BOX = (50, 200, 160, 256)


def game_of(mark):   # the (pid, debug port) of the game started with this variable
    for q in glob.glob('/proc/[0-9]*/environ'):
        try:
            with open(q, 'rb') as f: env = f.read()
            with open(q[:-7] + 'cmdline', 'rb') as f: name = f.read().split(b'\0')[0]
        except OSError: continue
        if mark.encode() in env and name.endswith(b'psprecomp_runtime'):
            m = re.search(rb'PSPRECOMP_DEBUG_PORT=(\d+)', env)
            if m: return int(q.split('/')[2]), int(m[1])
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True); ap.add_argument('--seconds', type=float, default=12); ap.add_argument('--out'); ap.add_argument('--env', nargs='*', default=[])
    a = ap.parse_args(); out = os.path.abspath(a.out or tempfile.mkdtemp(prefix='lethal_')); os.makedirs(out, exist_ok=True)
    mark = 'PSPRECOMP_TEST_MARK=' + out
    cmdline = [sys.executable, os.path.join(HERE, 'fast_start.py'), 'plain', '--work', os.path.abspath(a.work), '--out', out, '--player', '24', '--cpu', '31', '--fps', '90',
               '--seconds', str(int(a.seconds) + 60), '--stage', '8']
    for e in [mark, 'PSPRECOMP_NO_PADS=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_RUMBLE=0', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_TEST_FREEZE_CPU=1', 'PSPRECOMP_RENDERER=vulkan'] + a.env: cmdline += ['--env', e]
    with open(os.path.join(out, 'start.txt'), 'w') as log: p = subprocess.Popen(cmdline, stdout=log, stderr=log, env=dict(os.environ, BT_GPU='1'))
    game = None; shot = os.path.join(out, 'shot.tga'); pics = []

    def cmd(line):
        with socket.create_connection(('127.0.0.1', game[1]), 10) as s: s.sendall(line.encode() + b'\n'); return s.recv(8192)

    def r32(at): return int.from_bytes(cmd('RAW %08x 4' % at)[-4:], 'little')
    try:
        end = time.time() + 60; battle = 0
        while time.time() < end and p.poll() is None:
            try:
                game = game or game_of(mark)
                if game:
                    battle = r32(0x089D6A10)
                    if 0x08800000 <= battle < 0x0A000000 and r32(battle + 0x48) == 3: break
            except OSError: pass
            time.sleep(0.2)
        else: raise SystemExit('FAILED: no fight, see ' + out)
        time.sleep(3)
        me, other = [r32(r32(battle + 56 + 4 * i) + 0x52C) for i in (0, 1)]
        brave = 'W %08x %s' % (me + 0x14, struct.pack('<h', 1316).hex())
        cmd(brave); cmd('W %08x %s' % (other + 8, struct.pack('<I', r32(other + 0xC) - 1260).hex())); time.sleep(4)
        end = time.time() + a.seconds
        while time.time() < end:
            if r32(me + 0x14) & 0xFFFF != 1316: cmd(brave)
            if not cmd('V ' + shot).startswith(b'OK'): raise SystemExit('FAILED: no picture, see ' + out)
            with Image.open(shot) as im: s = im.width / 480; pics.append(np.asarray(im.convert('RGB').crop([int(c * s) for c in BOX])))
    finally:
        if game:
            try: os.kill(game[0], 15)
            except ProcessLookupError: pass
        p.terminate(); p.wait()
    blue = np.stack(pics)[..., 2].astype(np.float32); usual = np.median(blue, 0); part = []
    for x, y in DIGITS.values():
        b = (slice(int((y - BOX[1]) * s), int((y + 36 - BOX[1]) * s)), slice(int((x - BOX[0]) * s), int((x + 26 - BOX[0]) * s))); core = usual[b] > usual[b].max() * 0.85
        if core.sum() < 20 or usual[b].max() < 150: raise SystemExit('FAILED: the number is not where it should be, see ' + shot)   # else nothing would be checked
        v = blue[(slice(None),) + b][:, core].mean(1); part.append(v / np.median(v))
    part = np.stack(part, 1); weak = [(i, d) for i in range(len(pics)) for j, d in enumerate(DIGITS) if part[i, j] < 0.93 and np.delete(part[i], j).min() > 0.96]
    if len(pics) < 200: raise SystemExit('FAILED: only %d pictures' % len(pics))
    if weak:
        Image.fromarray(pics[weak[0][0]]).save(os.path.join(out, 'weak.png'))
        raise SystemExit('FAILED: one digit alone see-through on %d of %d pictures (%s), see %s' % (len(weak), len(pics), ', '.join(sorted({d for _, d in weak})), os.path.join(out, 'weak.png')))
    print('PASS: all digits solid on %d pictures' % len(pics)); return 0


if __name__ == '__main__':
    sys.exit(main())
