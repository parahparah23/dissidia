#!/usr/bin/env python3
"""part_shots.py - close-up renders of a fighter's face and body parts in game (model ports: NT models, mods).

Boots straight into a plain 1v1 (fast_start.py, no tag team, the CPU's AI off), puts the two fighters 3 m apart
facing each other (`home`), reads their positions (`where`), then turns the debug camera on (the game stops) and
aims it at fixed points on the chosen fighter from fixed angles (debug socket DCAM LOOK, world space), one
screenshot per view. Same views every run: before / after pictures of a model change line up.

    python3 part_shots.py --work <workdir> --out <dir> --char 13 [--who cpu|player] [--mods <mods dir>]
                          [--height 1.7] [--views face,face_l,face_r,...] [--full]

Views (distances below --min-dist are reached by zooming; target = feet + fraction x --height, the feet = the body root - --root; distance in game units, yaw: 0 = in front of the fighter, 90 = its left):
  face face_l face_r face_3q hair_back top  upper torso torso_back hands legs feet  body body_back body_l body_r
Output: <out>/<view>.tga (+ .png with --png). The game's own log is in <out>/run_*.log.
"""
import argparse, math, os, re, socket, subprocess, sys, time, glob

HERE = os.path.dirname(os.path.abspath(__file__))

# name: (target height fraction, distance m, yaw deg, pitch deg (+ = camera above the target)[, side m (+ = the fighter's right)])
VIEWS = {
    'face':       (0.89, 0.45,   0,   0),
    'face_l':     (0.89, 0.45,  90,   0),
    'face_r':     (0.89, 0.45, -90,   0),
    'face_3q':    (0.89, 0.50,  35,   8),
    'hair_back':  (0.93, 0.60, 180,  10),
    'top':        (0.95, 0.60,  20,  60),
    'head_top_back': (0.95, 0.45, 160, 45),   # the back of the head from above, close (Kain's helmet fins against the sky)
    'upper':      (0.74, 1.10,   0,   3),
    'torso':      (0.70, 0.90,   0,   0),
    'torso_back': (0.70, 0.90, 180,   0),
    'hands':      (0.50, 1.00,  30,  10),
    'hand_hi_r':  (0.88, 0.45,   0,   0, 0.25),   # a hand raised beside the head (Squall's gunblade on his shoulder)
    'legs':       (0.30, 1.10,   0,   0),
    'feet':       (0.05, 0.80,  25,  15),
    'body':       (0.55, 2.40,   0,   5),
    'body_back':  (0.55, 2.40, 180,   5),
    'body_l':     (0.55, 2.40,  90,   5),
    'body_r':     (0.55, 2.40, -90,   5),
    'calib':      (0.60, 5.00,  90,   0),   # side view, far out, centred 0.6 of --height up, far out: to measure --height
}


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('--work', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--char', required=True, help='charId or a fast_start name (both fighters)')
    a.add_argument('--cpu', help='the other fighter (default: the same character)')
    a.add_argument('--who', default='cpu', choices=['cpu', 'player'], help='which fighter to shoot (default cpu: it stands still)')
    a.add_argument('--mods', help='PSPRECOMP_MODS folder')
    a.add_argument('--height', type=float, default=1.6, help='the fighter height (game units; Cloud ~1.6): view heights and distances scale with it')
    a.add_argument('--root', type=float, default=0.96, help='how far the body root (the position `where` logs) is above the feet for a 1.6 fighter; scaled with --height (the calib view shows it: centre row = root)')
    a.add_argument('--views', default=','.join(VIEWS), help='comma list (default: all)')
    a.add_argument('--min-dist', type=float, default=1.6, help='the camera never comes closer than this (game units); nearer views zoom instead')
    a.add_argument('--settle', type=float, default=0.5, help='seconds between aiming and the shot')
    a.add_argument('--full', action='store_true', help='full-resolution shots (PSPRECOMP_SHOT_FULL=1) instead of 480x272')
    a.add_argument('--png', action='store_true', help='also write a .png next to each .tga (needs Pillow)')
    a.add_argument('--env', action='append', default=[], help='extra K=V for the game')
    a.add_argument('--timeout', type=float, default=300)
    o = a.parse_args()
    views = [v for v in o.views.split(',') if v]
    bad = [v for v in views if v not in VIEWS]
    if bad: sys.exit('unknown view(s): %s (have: %s)' % (', '.join(bad), ', '.join(VIEWS)))
    out = os.path.abspath(o.out); os.makedirs(out, exist_ok=True)
    for f in glob.glob(os.path.join(out, 'run_*.log')): os.remove(f)
    go = os.path.join(out, 'go.txt')
    if os.path.exists(go): os.remove(go)
    script = os.path.join(out, 'q.txt')
    with open(script, 'w') as f:
        f.write('1000 mark start\n+0 waitidle 6000\n+0 home 3.0\n+500 where\n+0 mark parts_ready\n+0 batch %s\n' % go)
    env = ['PSPRECOMP_TEST_NO_AI=1'] + (['PSPRECOMP_SHOT_FULL=1'] if o.full else []) + (['PSPRECOMP_MODS=' + o.mods] if o.mods else []) + o.env
    cmd = [sys.executable, os.path.join(HERE, 'fast_start.py'), 'plain', '--work', o.work, '--out', out, '--player', str(o.char),
           '--cpu', str(o.cpu or o.char), '--script', script, '--seconds', str(int(o.timeout))]
    for e in env: cmd += ['--env', e]
    fs = subprocess.Popen(cmd, stdout=open(os.path.join(out, 'fs.txt'), 'w'), stderr=subprocess.STDOUT)
    try:
        where, t0 = {}, time.time()
        while time.time() - t0 < o.timeout:
            logs = glob.glob(os.path.join(out, 'run_*.log'))
            txt = open(logs[0], errors='replace').read() if logs else ''
            for m in re.finditer(r'\[TEST\] where (\d) (\S+) (\S+) (\S+)', txt): where[int(m.group(1))] = tuple(map(float, m.group(2, 3, 4)))
            if 'mark parts_ready' in txt and len(where) == 2: break
            if fs.poll() is not None: sys.exit('the game ended before the fighters were ready (see %s)' % out)
            time.sleep(0.5)
        else: sys.exit('timed out waiting for the fight')
        port = None
        for pid in os.listdir('/proc'):
            if not pid.isdigit(): continue
            try: e = open('/proc/%s/environ' % pid, 'rb').read().split(b'\0')
            except OSError: continue
            if any(x.startswith(b'PSPRECOMP_') and out.encode() in x for x in e):
                for x in e:
                    if x.startswith(b'PSPRECOMP_DEBUG_PORT='): port = int(x.split(b'=')[1])
        if not port: sys.exit('no debug port for the game')
        s = socket.create_connection(('127.0.0.1', port)); f = s.makefile()
        def c(x): s.sendall((x + '\n').encode()); return f.readline().strip()
        who = 1 if o.who == 'cpu' else 0
        x, y, z = where[who]
        face = -1.0 if who == 1 else 1.0   # after `home` the player looks along +x, the dummy along -x
        c('DCAM 1'); time.sleep(0.3)
        for v in views:
            h, d, yaw, pitch = VIEWS[v][:4]
            side = VIEWS[v][4] if len(VIEWS[v]) > 4 else 0.0
            d, side = d * o.height / 1.6, side * o.height / 1.6     # the table is for a 1.6 fighter: Garland's upper was inside him
            ty = y - o.root * o.height / 1.6 + h * o.height      # the root (hips) sits lower on a short fighter
            x, z = where[who][0], where[who][2] + face * side   # (checked: + face is his right)
            yr, pr = math.radians(yaw), math.radians(pitch)
            md = o.min_dist * max(1.0, o.height / 1.6)            # a big fighter reaches nearer the camera: the game hides a head it gets too close to
            zoom = max(1.0, md / d); d = max(d, md)   # the game fades a model the camera comes close to: stand back and zoom in
            # the fighter's forward (face, 0) turned by yaw about +y; yaw 90 = the fighter's left side
            fx, fz = face * math.cos(yr), face * math.sin(yr)
            ex, ey, ez = x + fx * d * math.cos(pr), ty + d * math.sin(pr), z + fz * d * math.cos(pr)
            c('DCAM LOOK %.4f %.4f %.4f %.4f %.4f %.4f %.4f' % (ex, ey, ez, x, ty, z, zoom))
            time.sleep(o.settle)
            r = c('S %s' % os.path.join(out, v + '.tga'))
            print(v, r)
        c('DCAM 0'); s.close()
    finally:
        open(go, 'w').write('+0 quit\n')
        try: fs.wait(timeout=60)
        except subprocess.TimeoutExpired: fs.kill()
    if o.png:
        from PIL import Image
        for v in views:
            p = os.path.join(out, v + '.tga')
            if os.path.exists(p): Image.open(p).convert('RGB').save(p[:-4] + '.png')
    print('shots in', out)


if __name__ == '__main__':
    main()
