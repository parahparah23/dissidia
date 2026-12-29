#!/usr/bin/env python3
"""Frame generation checks (Vulkan renderer), on an Xvfb display of its own.
  fg_check.py hud --work <work folder> [--out DIR] [--scale N] [--wide] [--mode 2v2] [--script FILE]
  fg_check.py run --work <work folder> --mako <MAKO FG folder> [--cases 2x,pause,...] [--base <work folder of the base build>]
      PSPRECOMP_FRAME_GEN_ENGINE=lsfg in the environment (or --env) runs the cases with the LSFG engine (Lossless.dll from Steam)
      A case that needs LSFG where Lossless Scaling is not installed is skipped: the run ends "SKIPPED", exit code 77, not PASS.
run: frame generation in a direct battle, mode 2x at a frame rate of 60 unless the case says otherwise (cases: 2x hudsame 3x 4x fill modes
noroom burst summon pause end cut kill kill3 resize scale long off switch quality dynres).
  gates   no test switch: a slow processor (generator stays), no generator to be had (replay stays), a GPU load that ends (back to replay)
  gate    frame replay and the generator change places every 4 s (the other cases keep the generator on: replay would
          show the pictures wherever it reaches the rate)
  2x      at 120: [FG] real 60 shown 120 generated 60 (+-2), and dumped generated frames: the newest real HUD layer over the
          host's output (pictures in <out>/2x/dump), and no HUD in that output
  hudsame at 120, the player attacking: over 1000 generated frames, each carries byte for byte the HUD of its real frame, is
          that HUD over the host's output, and the host is fed the scene without HUD (all read back)
  3x, 4x  at 180 and 240: the game draws 60, N - 1 generated frames per real one
  fill    at 120: without a slowdown nothing is generated and the added delay is 0; with the renderer slowed
          (--slow) shown 118-120 and generated = 120 - real (+-3), and the
          same again slower (GE_SLOW 11:1), a second rate that is no exact part of 120
  modes   2x at 90: real 60, shown 90; 4x at 60: real 30, shown 60; 30 Hz logic stays at 30.00
  late    2x with a frame just over 1/60 s (GE_SLOW 16:1): 40 real frames or more, each doubled
  noroom  2x at 30 (the game cannot go below it): real frames as with Off: nothing generated, added delay 0
  burst   an EX Burst of Terra (menu-free start): no generated frame while it runs, generation goes on after it
  summon  a summon cut-in (2 v 2): no generated frame while the game holds the fight
  pause   no generated frame once the pause menu is open
  end     no generated frame on the victory and result screens (a fighter is knocked out)
  cut     a camera cut is logged ([FG] cut) and generation goes on
  kill    the host is killed: no gap between presents of 150 ms, then a restart
  kill3   three kills within 60 s: off for the session, with the toast (<out>/kill3/toast.tga)
  resize  the window is resized: the context is reopened at the new size
  minimize  the window is minimised for 12 s (openbox): nothing generated, no new swapchain, no step back, back within 3 s
  scale   render scale 4 in a small window works at the window's size, scale 1 in a large one at the target's
  dynres  Dynamic Resolution steps through five scales (test aid): the generator opens once, at one size
  long    10 minutes: memory grows less than 20 MB
  quality Frame Gen Mode is changed 13 times in a fight: each one opens a context with its values and generates, same host
  switch  the engine is changed 10 times in a fight: each one generates, nothing is lost, one host at the end; then
          three kills (off for the session) and one more change: it generates again
  dips    fill at 120 with the slowdown on for 4 s, off for 11 s, four times: generating within 2 s each time, never a
          measuring pause, never a step back
  layer   the team HUD over the picture (3v3, ffa4, 2v2; bars and side panels): on every picture, never an older one
          (--env PSPRECOMP_TEST_LAYER_STALL=300,1000: also right after long frames; with --env PSPRECOMP_LAYER_CLOCK_OLD=1 that fails)
  off     PSPRECOMP_FRAME_GEN=off: no host process; with --base, [FPS] and the thread count as in the base build
The same direct battle at fixed game times with PSPRECOMP_FG_SPLIT=0 and =1:
  (a) the presented pictures are identical (in one pair of up to --tries runs each: the fight is not the same in every boot);
  (b) min(scene * (1 - hud.a) + hud.rgb, white) equals the presented picture within 3 per channel (stacked 8-bit rounding),
      at every pixel; white = the HUD drawn over white (it holds additive draws that saturated under a later blended one);
  (c) the split is usable ([FGSPLIT] usable N / M) on at least 95 % of the presented frames.
--script: another test script (framerate.cpp "Test driver"); its `shot NAME` lines (bare names) are the pictures compared.
Each shot is written to <out>/split{0,1}/NAME.tga, with NAME.tga.scene.tga / .hud.tga / .white.tga next to the split=1 one."""
import statistics
import argparse
import functools, glob, os, re, shutil, signal, subprocess, sys, tempfile, threading, time
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

# a fight on the spot: the player stands close to the frozen dummy and attacks (damage numbers, gauges, lock-on)
SCRIPT = """14000 home 3 -8 8
14600 tap CIRCLE
15100 tap CIRCLE
15500 shot a
15800 tap SQUARE
16400 shot b
17000 home 2 -8 8
17200 tap CIRCLE
17600 shot c
18200 tap SQUARE
18900 shot d
20000 tap CIRCLE
20500 shot e
23000 quit
"""


def rgba(path):
    return np.asarray(Image.open(path).convert('RGBA'), np.int32)


def play(a, split, names, res, attempt=0):
    import battle_test as bt
    out = os.path.join(a.out, 'split%d_%d' % (split, attempt))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    script = os.path.join(out, 'script.txt')
    with open(a.script) if a.script else tempfile.TemporaryFile('w+') as f:
        if not a.script:
            f.write(SCRIPT)
            f.seek(0)
        text = f.read()
    with open(script, 'w') as f:
        f.write(re.sub(r'(?m)^(\+?\d+ shot )(\S+)$', lambda m: m.group(1) + os.path.join(out, m.group(2) + '.tga'), text))
    env = {'PSPRECOMP_NO_SAVE': '1', 'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_RUMBLE': '0', 'PSPRECOMP_NO_DEVICE_RUMBLE': '1', 'PSPRECOMP_DYNAMIC_RES': '0',
           'PSPRECOMP_AUTO_DESYNC': '0', 'PSPRECOMP_ADHOC_SERVER': '127.0.0.1', 'SDL_AUDIODRIVER': 'dummy', 'PSPRECOMP_RENDERER': 'vulkan', 'PSPRECOMP_VSYNC': '0',
           'PSPRECOMP_SHOT_FULL': '1', 'PSPRECOMP_FIXED_TIME': '1', 'PSPRECOMP_VCLOCK': '1', 'PSPRECOMP_FG_SPLIT': str(split), 'PSPRECOMP_FG_DUMP': '1',
           'PSPRECOMP_WIND_STEP': '16.667',   # wind, air and water move by the picture, not by the wall clock: two runs draw the same
           'PSPRECOMP_FG_LAYER_POSE_OLD': '1',   # the lock-on ring in the picture: else it is painted on the window at present time (ring_over), which no shot here has
           'PSPRECOMP_HUD_SCALE': '0',   # the HUD layer in the scene's size, so that the two can be put together here (the sharp HUD: run, case hudsame)
           'PSPRECOMP_TEST_GO': '/dev/null',   # the clock starts with the battle, not when the harness sees the HUD (wall-clock timed)
           'PSPRECOMP_TEST_DIRECT_BATTLE': os.path.abspath(bt.DIRECT_WALK), 'PSPRECOMP_TEST_PLAYER_CHAR': str(bt.CHAR_ID['squall'])}
    if a.mode:
        import fast_start
        env.update(fast_start.build_env(argparse.Namespace(mode=a.mode, player='squall', cpu=None, partner=None, enemy2=None, stage=None,
                                                           stage_index=None, rules=None, judge=None, strength=None, party_save=False, boot='direct', env=[])))
    env.update(kv.split('=', 1) for kv in a.env)
    xp, disp = bt.start_xvfb()
    g = bt.Game(os.path.abspath(os.path.expanduser(a.work)), a.fps, out, disp, bt.free_port(), script=script, extra_env=env)
    try:
        g.start()
        end = time.time() + a.timeout
        while g.alive() and time.time() < end:
            time.sleep(0.5)
        if g.alive():
            raise RuntimeError('the script did not finish within %d s' % a.timeout)
    finally:
        g.stop()
        xp.terminate()
    res[split] = (out, open(g.log, errors='replace').read())


def pair(a, names, attempt):
    res = {}
    runs = [threading.Thread(target=play, args=(a, s, names, res, attempt)) for s in (0, 1)]
    for t in runs:
        t.start()
    for t in runs:
        t.join()
    return res


def differ(res, names):   # the shots whose presented pictures are not identical
    out = []
    for n in names:
        p0, p1 = (os.path.join(res[s][0], n + '.tga') for s in (0, 1))
        if not (os.path.exists(p0) and os.path.exists(p1) and np.array_equal(rgba(p0)[..., :3], rgba(p1)[..., :3])):
            out.append(n)
    return out


def hud(a):
    text = open(a.script).read() if a.script else SCRIPT
    names = re.findall(r'(?m)^\+?\d+ shot (\S+)$', text)
    # The game rolls the CPU fighter's build afresh in some boots (his max HP on the HUD differs), so two runs are not always the
    # same fight: a pair whose pictures differ is played again. A split that changes the picture differs in every pair.
    # Every run with the split is held against every run without it, so a few pairs are enough.
    seen = {0: [], 1: []}
    for attempt in range(a.tries):
        res = pair(a, names, attempt)
        if len(res) != 2:
            print('FAIL: a run did not finish')
            return 1
        for k in (0, 1):
            seen[k].append(res[k])
        new = [(x, y) for x in seen[0] for y in seen[1] if x is res[0] or y is res[1]]
        res = min(({0: x, 1: y} for x, y in new), key=lambda c: len(differ(c, names)))
        if not differ(res, names):
            break
        print('%d / %d runs each: no two alike (closest: %s differ)' % (attempt + 1, a.tries, ' '.join(differ(res, names))), flush=True)
    bad = []
    log = res[1][1]
    if 'NVIDIA' in log or 'AMD' in log:
        print(next(l for l in log.splitlines() if l.startswith('[VK] device: ')))
    for n in names:
        off, on = (os.path.join(res[s][0], n + '.tga') for s in (0, 1))
        if not os.path.exists(off) or not os.path.exists(on):
            bad.append('%s: no picture' % n)
            continue
        p0, p1 = rgba(off)[..., :3], rgba(on)[..., :3]
        same = p0.shape == p1.shape and np.array_equal(p0, p1)
        if not same:
            bad.append('(a) %s: the split changed the presented picture (%s pixels)' % (n, p0.shape != p1.shape or int((p0 != p1).any(2).sum())))
        if not os.path.exists(on + '.scene.tga'):
            bad.append('(b) %s: no split' % n)
            print('%-8s (a) %s  (b) no scene / HUD layer' % (n, 'identical' if same else 'DIFFERENT'))
            continue
        s, h = rgba(on + '.scene.tga'), rgba(on + '.hud.tga')
        comp = np.minimum((s[..., :3] * (255 - h[..., 3:]) + 127) // 255 + h[..., :3], rgba(on + '.white.tga')[..., :3])
        if comp.shape != p1.shape:
            bad.append('(b) %s: layers %s, picture %s' % (n, comp.shape, p1.shape))
            continue
        d = np.abs(comp - p1).max(2)
        dark = (p1 - comp > 3).any(2)
        bright = (comp - p1 > 3).any(2) & ~dark
        allowed = 0
        covered = (h[..., 3] > 0) | (h[..., :3].max(2) > 0)
        print('%-8s (a) %s  (b) max difference %d, %d pixels darker, %d brighter (allowed %d); HUD layer covers %.1f %%' %
              (n, 'identical' if same else 'DIFFERENT', d.max(), dark.sum(), bright.sum(), allowed, 100 * covered.mean()))
        if dark.any() or bright.sum() > allowed:
            bad.append('(b) %s: %d pixels darker, %d brighter (max difference %d)' % (n, dark.sum(), bright.sum(), d.max()))
            Image.fromarray(((d > 3) * 255).astype(np.uint8)).save(on + '.diff.png')
        if not covered.any():
            bad.append('(b) %s: the HUD layer is empty' % n)
        Image.fromarray(comp.astype(np.uint8)).save(on + '.composite.png')
    # (c): the counters from the first line after the fight began to the last
    fight = log[log.find(' home: dummy at'):]
    c = [tuple(map(int, m)) for m in re.findall(r'\[FGSPLIT\] usable (\d+) / (\d+) \((\d+) presents without a mark', fight)]
    if len(c) < 2:
        bad.append('(c) no [FGSPLIT] usable lines in the fight')
    else:
        usable, marked, unmarked = (c[-1][i] - c[0][i] for i in range(3))
        share = 100.0 * usable / max(1, marked + unmarked)
        print('(c) usable %d / %d presented frames in the fight (%d of them without a mark) = %.1f %%' % (usable, marked + unmarked, unmarked, share))
        if share < 95:
            bad.append('(c) usable only %.1f %%' % share)
    for l in bad:
        print('FAIL', l)
    print('PASS' if not bad else 'FAIL (%d)' % len(bad))
    return 1 if bad else 0


GONE = []   # runs whose game had exited before the check closed it


def crashes(a):   # the crash files the games leave in their work folders
    return {f for w in (a.work, a.base) if w for f in glob.glob(os.path.join(os.path.expanduser(w), 'crash-*.txt'))}


class Run:
    """One game with frame generation, its own log and its own copy (links) of MAKO FG's folder, so that the host it starts
    can be told apart from any other by its command line."""

    def __init__(self, a, name, seconds, env=None, window='960x544', scale=2, work=None, extra_script='', fps=60):
        import battle_test as bt
        self.out = os.path.join(a.out, name)
        shutil.rmtree(self.out, ignore_errors=True)
        os.makedirs(os.path.join(self.out, 'dump'))
        mako = os.path.join(self.out, 'mako')
        os.makedirs(mako)
        for f in ('LICENSE', 'model', 'runtime'):
            os.symlink(os.path.join(os.path.abspath(a.mako), f), os.path.join(mako, f))
        self.host = os.path.join(mako, 'runtime/x64/bin/mako-fg-host')
        # LSFG's host is our helper beside the game
        self.lsfg_host = os.path.join(os.path.abspath(os.path.expanduser(work or a.work)), 'build/psprecomp-fg-lsfg')
        self.engine_file = os.path.join(self.out, 'engine')
        # a fight on the spot for `seconds`: walk about and attack (no HP attack: the fight must not end)
        lines = ['14000 home 3 -8 8']
        for t in range(15000, 15000 + seconds * 1000, 700):
            k = (t // 700) % 8
            lines.append('%d %s' % (t, 'home %d -8 8' % (2 + k % 3) if k == 7 else 'tap CIRCLE' if k % 2 else 'analog %d 128' % (40 if k < 4 else 215)))
        script = os.path.join(self.out, 'script.txt')
        with open(script, 'w') as f:
            f.write(extra_script or '\n'.join(lines) + '\n')
        e = {'PSPRECOMP_NO_SAVE': '1', 'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_RUMBLE': '0', 'PSPRECOMP_NO_DEVICE_RUMBLE': '1',
             'SDL_AUDIODRIVER': 'dummy', 'PSPRECOMP_RENDERER': 'vulkan', 'PSPRECOMP_VSYNC': '0', 'PSPRECOMP_L30_PACE': 'clock',
             'PSPRECOMP_ADHOC_SERVER': '127.0.0.1',   # a test game stays off the public lobby
             'PSPRECOMP_FPS_LOG': '1',   # the "30 Hz logic:" lines
             'PSPRECOMP_DYNAMIC_RES': '0', 'PSPRECOMP_PRESENT_STATS': '1', 'PSPRECOMP_FRAME_GEN': '2', 'PSPRECOMP_MAKO_FG_DIR': mako,
             'PSPRECOMP_FG_DUMP_GEN': os.path.join(self.out, 'dump'), 'PSPRECOMP_FG_ENGINE_FILE': self.engine_file,
             'PSPRECOMP_TEST_DIRECT_BATTLE': os.path.abspath(bt.DIRECT_WALK),
             # without it the fighter seen first (the CPU) counts as the player, and PSPRECOMP_TEST_FREEZE_CPU freezes the one the pad drives
             'PSPRECOMP_TEST_PLAYER_CHAR': str(bt.CHAR_ID['squall']),
             # frame replay would show the pictures wherever it reaches the rate: these cases are about generated ones
             # 2: the back-off stays as it is (rate tests); the picture-counting cases take 1, without it
             'PSPRECOMP_FG_TEST_GATE': '2'}
        e.update(env or {})
        e.update(kv.split('=', 1) for kv in a.env)
        if e.get('PSPRECOMP_FRAME_GEN_ENGINE', os.environ.get('PSPRECOMP_FRAME_GEN_ENGINE')) == 'lsfg':
            self.host = self.lsfg_host
        os.environ.update(BT_RENDER_SCALE='%g' % scale, BT_WIDESCREEN='0', BT_WINDOW=window)
        self.xp, self.display = bt.start_xvfb()
        self.g = bt.Game(os.path.abspath(os.path.expanduser(work or a.work)), fps, self.out, self.display, bt.free_port(), script=script, extra_env=e)
        self.g.start()
        self.g.touch_go()

    def log(self):
        return open(self.g.log, errors='replace').read() if os.path.exists(self.g.log) else ''

    def wait(self, pattern, count=1, timeout=240, after=0):
        """The text length at which `pattern` occurred `count` times after position `after`."""
        end = time.time() + timeout
        while True:
            m = list(re.finditer(pattern, self.log()[after:]))
            if len(m) >= count:
                return after + m[count - 1].end()
            if not self.g.alive() or time.time() > end:
                raise RuntimeError('%s: no %r x%d (%s)' % (os.path.basename(self.out), pattern, count,
                                                         'the game is gone' if not self.g.alive() else 'timeout'))
            time.sleep(0.2)

    def lines(self, after=0):
        return [tuple(map(int, m)) for m in re.findall(r'\[FG\] real (\d+) shown (\d+) generated (\d+)', self.log()[after:])]

    def presenter(self, after=0):   # (late, replaced) per summary line
        return [tuple(map(int, m)) for m in re.findall(r'late (\d+), replaced (\d+)', self.log()[after:])]

    def pids(self):   # the hosts this run started
        out = []
        for p in os.listdir('/proc'):
            try:
                if p.isdigit() and open('/proc/%s/cmdline' % p, 'rb').read().split(b'\0')[0] == self.host.encode():
                    out.append(int(p))
            except OSError:
                pass
        return out

    def game_pid(self):
        for p in os.listdir('/proc'):
            try:
                if p.isdigit() and os.getpgid(int(p)) == self.g.proc.pid and os.readlink('/proc/%s/exe' % p).endswith('psprecomp_runtime'):
                    return int(p)
            except OSError:
                pass
        raise RuntimeError('no game process')

    def close(self):
        if not self.g.alive():
            GONE.append('%s: the game exited by itself' % os.path.basename(self.out))
        self.g.stop()
        self.xp.terminate()


class Skip(Exception):
    """The case needs something this machine does not have: not run, never a pass."""


def generating(r, after=0):
    r.wait(r'\[FG\] generating at|Lossless Scaling was not found', after=after)
    if 'Lossless Scaling was not found' in r.log()[after:]:
        raise Skip('Lossless Scaling not found')
    return r.wait(r'\[FG\] real \d+ shown \d+ generated [1-9]', after=after)


def near(line):
    return abs(line[0] - 60) <= 2 and abs(line[1] - 120) <= 2 and abs(line[2] - 60) <= 2


def check_dumps(d, moving=3):
    """What is wrong with the dumped generated frames in `d` (psp_fg.cpp, PSPRECOMP_FG_DUMP_GEN): a list, empty = fine.
    The interpolation part compares the host's output with the two real scenes (no HUD on any of them) and shows "not a copy,
    not damaged". It does not show motion compensation: a plain cross-fade of the two scenes passes."""
    n, worst, over, opaque, damaged, copies, far = 0, 0, 0, 0, [], [], []
    inside, told = 0, 0   # HUD pixels (opaque or not: the BRV digits are not) that stand apart from the scene: how many of them the host's output shows
    cells = {}            # the same per 32 x 32 square: (inside, told)
    while os.path.exists(os.path.join(d, 'g%02d_next.tga' % n)):
        raw, hud, white, gen, prev, nxt = (rgba(os.path.join(d, 'g%02d_%s.tga' % (n, k))) for k in ('raw', 'hud', 'white', 'gen', 'prev', 'next'))
        # "gen" is the picture that was presented: the host's output with the newest HUD layer over it
        comp = np.minimum((raw[..., :3] * (255 - hud[..., 3:]) + 127) // 255 + hud[..., :3], white[..., :3])
        diff = np.abs(comp - gen[..., :3]).max(2)
        full = hud[..., 3] == 255
        worst, over, opaque = max(worst, int(diff.max())), over + int((diff > 2).sum()), opaque + int(full.sum())
        if full.any():
            worst = max(worst, int(np.abs(hud[..., :3] - gen[..., :3]).max(2)[full].max()))
        # the host never gets the HUD: where the HUD changes the scene a lot, its output is the scene, not the scene with HUD
        with_hud = np.minimum((nxt[..., :3] * (255 - hud[..., 3:]) + 127) // 255 + hud[..., :3], white[..., :3])
        apart_hud = (np.abs(with_hud - nxt[..., :3]).max(2) > 64) & (np.abs(prev - nxt)[..., :3].max(2) <= 8)
        leak = apart_hud & (np.abs(raw[..., :3] - with_hud).max(2) <= 16)   # looks like the HUD; "nearer to it than to the scene" also counts a limb that moved there
        told += int(apart_hud.sum())
        inside += int(leak.sum())
        for y, x in zip(*np.nonzero(apart_hud)):
            c = cells.setdefault((y // 32, x // 32), [0, 0])
            c[0] += int(leak[y, x])
            c[1] += 1
        # where the two real scenes agree the output must show the same (0.5% of the picture may be off by more than 32)
        apart = np.abs(prev - nxt)[..., :3].max(2)
        bad_still = float(((apart <= 4) & (np.abs(raw - prev)[..., :3].max(2) > 32)).mean())
        if bad_still > 0.005:
            damaged.append((n, round(bad_still, 3)))
        moved = apart > 16
        if moved.sum() >= moved.size // 1000:   # the scene moves: how far from each neighbour, 1 = as far as they are apart
            dist = lambda x, y: float(np.abs(x - y)[..., :3].mean(2)[moved].mean())
            to = (dist(raw, prev) / dist(prev, nxt), dist(raw, nxt) / dist(prev, nxt))
            if min(to) <= 0.1:   # a copy of a real frame gives 0 and 1
                copies.append((n, round(to[0], 2), round(to[1], 2)))
            far.append(max(to))
        n += 1
    print('dumps: %d generated frames; HUD over the host output: max difference %d, %d pixels over 2, %d opaque HUD pixels; '
          'still parts damaged: %s; %d on a moving scene, copies: %s, median distance to the farther neighbour %.2f'
          % (n, worst, over, opaque, damaged[:5], len(far), copies[:5], np.median(far) if far else 0))
    bad = []
    if n < 24 or over or worst > 2:
        bad.append('generated frames do not carry the newest HUD layer (%d dumps, max %d)' % (n, worst))
    if not opaque:
        bad.append('no dumped frame has an opaque HUD pixel: the HUD was not checked')
    # A host output without HUD has a few such pixels by chance, scattered (measured: 45 of 574472 with MAKO, 49 of 441172
    # with LSFG, the same with the HUD mask moved elsewhere); one leaking number is 1.5 % of all and every pixel of its squares
    leaking = {(x * 32, y * 32): tuple(c) for (y, x), c in cells.items() if c[0] >= 16 and c[0] > c[1] // 20}
    print('dumps: %d of %d HUD pixels that stand apart from the scene are in the host output; squares of 32 where they gather: %s'
          % (inside, told, sorted(leaking.items())[:6]))
    if not told or inside > told // 1000 or leaking:
        bad.append('the HUD goes through the engine (%d of %d HUD pixels in its output, %d squares)' % (inside, told, len(leaking)))
    if damaged:
        bad.append('the host output differs where the real frames agree (%d frames)' % len(damaged))
    if len(far) < moving or copies or np.median(far) > 1.1:
        bad.append('interpolation not shown (%d moving frames, %d copies, median distance %.2f)' % (len(far), len(copies), np.median(far) if far else 0))
    return bad


def moved(text):
    """The share of `text`'s position samples ([TEST] where 0, the player) at which he had moved 0.2 m or more since the one before."""
    p = [tuple(map(float, m)) for m in re.findall(r'\[TEST\] where 0 (\S+) (\S+) (\S+)', text)]
    far = [sum((i - j) ** 2 for i, j in zip(x, y)) >= 0.04 for x, y in zip(p, p[1:])]
    return sum(far) / len(far) if far else 0.0


def case_2x(a, bad):
    # the player circles the dummy without a rest, so that the dumped frames are of a moving scene whenever they are taken (no attacks:
    # a hit can start a cut-in that holds the fight, and the script with it)
    lines = ['14000 home 3 -8 8']
    for t in range(15000, 105000, 4000):
        lines += ['%d analog %d 128' % (t, 255 if t // 4000 % 2 else 0)]
        lines += ['%d where' % (t + d) for d in range(0, 4000, 500)]
    lines.sort(key=lambda l: int(l.split()[0]))
    r = Run(a, '2x', 90, window=a.window, fps=120, extra_script='\n'.join(lines) + '\n')
    try:
        first = generating(r)
        r.wait(r'\[FG\] real ', count=6, after=first)
        lines = r.lines(first)
        print('2x: real / shown (on screen) / generated', lines)
        print('2x: presenter', r.presenter(first))
        if not all(near(l) for l in lines):
            bad.append('2x: a line is not 60 / 120 / 60 (+-2): %s' % lines)
        # dump after the rate lines: writing the pictures costs frames
        at = len(r.log())
        open(os.path.join(r.out, 'dump', 'go'), 'w').close()
        end = time.time() + 60
        while not os.path.exists(os.path.join(r.out, 'dump', 'g23_next.tga')) and time.time() < end:
            time.sleep(0.5)
        time.sleep(1)
        share = moved(r.log()[at:])
        print('2x: the player moved in %.0f %% of the position samples during the dumps' % (100 * share))
        if share < 0.5:
            bad.append('2x: the player stood still in %.0f %% of the samples: the dumps show no movement' % (100 * (1 - share)))
    finally:
        r.close()
    bad.extend('2x: ' + b for b in check_dumps(os.path.join(r.out, 'dump'), moving=18))


def case_hudsame(a, bad):
    r = Run(a, 'hudsame', 60, env={'PSPRECOMP_FG_TEST_HUDHASH': '1', 'PSPRECOMP_FG_TEST_GATE': '1'}, window='480x272', scale=1, fps=120)
    try:
        first = generating(r)
        r.wait(r'\[FGHUD\] real=0', count=1200, after=first)
        log = r.log()[first:]
    finally:
        r.close()
    seen = re.findall(r'\[FGHUD\] real=(\d) ([0-9a-f]{16})', log)
    composed, inputs = ([int(n) for n in re.findall(r'\[FGHUD\] %s (\d+)' % k, log)] for k in ('composed', 'input'))
    gens, other, reals = 0, 0, []
    for real, h in seen:   # a batch's generated pictures are composed after their real frame, before the next one
        if real == '1':
            reals.append(h)
        elif reals:
            gens += 1
            other += h != reals[-1]
    changes = sum(x != y for x, y in zip(reals, reals[1:]))
    print('hudsame: %d generated frames, %d with other HUD bytes than their real frame; the HUD changed %d times in %d real frames'
          % (gens, other, changes, len(reals)))
    if gens < 1000 or other:
        bad.append('hudsame: %d of %d generated frames do not carry their real frame\'s HUD' % (other, gens))
    print('hudsame: %d composed generated pictures, %d not the HUD over the host output; %d inputs of the host, %d not the scene without HUD'
          % (len(composed), sum(n > 0 for n in composed), len(inputs), sum(n > 0 for n in inputs)))
    if len(composed) < 1000 or any(composed):
        bad.append('hudsame: a generated picture is not the HUD over the host output (%d of %d, up to %d pixels)'
                   % (sum(n > 0 for n in composed), len(composed), max(composed, default=0)))
    if len(inputs) < 1000 or any(inputs):
        bad.append('hudsame: the engine is fed something else than the scene without HUD (%d of %d, up to %d pixels)'
                   % (sum(n > 0 for n in inputs), len(inputs), max(inputs, default=0)))
    if changes < 50:
        bad.append('hudsame: the HUD changed only %d times: nothing was shown' % changes)


def case_pointer(a, bad):
    """The blue pointer to a target off the screen belongs to the HUD: not in what the engine is fed (PSPRECOMP_FG_POINTER_OLD=1 fails it), and every picture stays usable."""
    import fast_start
    env = fast_start.build_env(argparse.Namespace(mode='2v2', player='squall', cpu=None, partner=None, enemy2=None, stage=None,
                                                  stage_index=None, rules=None, judge=None, strength=None, party_save=False, boot='direct', env=[]))
    env.update(PSPRECOMP_TEST_NO_AI='1', PSPRECOMP_FG_TEST_GATE='1')
    for name, scale in (('pointer', 2), ('pointer_sharp', 1)):   # sharp: the HUD is drawn in the window's size
        r = Run(a, name, 40, env=env, scale=scale, extra_script='500 rstick 255 128\n200000 quit\n')
        try:
            first = generating(r)
            r.wait(r'\[FG\] real \d+ shown \d+ generated [1-9]', count=8, after=first)
            log = r.log()
        finally:
            r.close()
        n, unusable = len(re.findall(r'\[FGPTR\] the pointer is drawn with the HUD', log)), re.findall(r'\[FGSPLIT\] frame unusable.*', log)
        print('%s: pointer with the HUD: %s; unusable pictures: %s' % (name, 'yes' if n else 'no', unusable[:3] or 'none'))
        if not n or unusable:
            bad.append('%s: the pointer is %s, %d unusable pictures' % (name, 'with the HUD' if n else 'part of the scene', len(unusable)))


def case_layer(a, bad):
    """The team HUD the game module lays over the picture (menu_layer.cpp: overhead bars, side panels, lock eye; and as triangle meshes the target lines and the mini map): on every
    presented picture, generated ones too, never an older one than the picture before, and a new one for at least every fourth
    real picture (a layer that is no longer recomposed carries one serial; a normal run has one for 8 of 10 or more). (The
    generator cannot get it: it is drawn at present time, after the engine's inputs are made.)
    And in the order they are shown the marks and lines are placed for a later moment each time (PSPRECOMP_FG_LAYER_POSE_OLD=1 fails: a generated
    picture had those of the next real frame).
    Not caught: a layer drawn twice, and a single missing sprite (hudsame and the hud check cover what the engine is fed)."""
    import concurrent.futures
    with concurrent.futures.ThreadPoolExecutor(2) as pool:   # two fights at a time
        list(pool.map(lambda c: layer_fight(a, bad, *c), (('3v3', '1', '2'), ('ffa4', '1', 'fill'), ('2v2', '0', '2'), ('3v3', '0', 'fill'))))


def layer_fight(a, bad, mode, over, fg):
    import fast_start
    env = fast_start.build_env(argparse.Namespace(mode=mode, player='squall', cpu=None, partner=None, enemy2=None, stage=None,
                                                  stage_index=None, rules=None, judge=None, strength=None, party_save=False, boot='direct', env=[]))
    env.update(PSPRECOMP_TAGTEAM_OVERHEAD=over, PSPRECOMP_FG_TEST_LAYER='1', PSPRECOMP_FRAME_GEN=fg, PSPRECOMP_FG_TEST_GATE='1')
    name = 'layer_%s_%s_%s' % (mode, 'bars' if over == '1' else 'panels', fg)
    r = Run(a, name, 60, env=env, fps=120 if fg == 'fill' else 60)
    try:
        first = r.wait(r'\[FG\] generating at')
        r.wait(r'\[FGLAYER\] real=0', count=600, after=first, timeout=200)
        rows = re.findall(r'\[FGLAYER\] real=(\d) quads=(\d+) mesh=(\d+) serial=(\d+) due=([\d.]+)', r.log()[first:])
        seen = [tuple(map(int, m[:4])) for m in rows]
        shown = [tuple(map(int, m[:4])) for m in sorted(rows, key=lambda m: float(m[4]))]   # as they are shown: a generated picture can be queued after the real one that follows it
        placed = sorted((float(d), float(w)) for d, w in re.findall(r'\[FGLAYER\] .* due=([\d.]+) when=([\d.]+)', r.log()[first:]) if float(w) > 0)
        stalls = re.findall(r'\[TEST\] layer stall (\d+) ms', r.log()[first:])
        seen = seen[next((i for i, s in enumerate(seen) if s[1] and s[2]), len(seen)):]   # from the first picture with the whole HUD on
    finally:
        r.close()
    gens, reals = ([q for real, q, _, _ in seen if real == k] for k in (0, 1))
    back = sum(b[3] < a_[3] for a_, b in zip(seen, seen[1:]))
    meshes = [s[2] for s in shown[next((i for i, s in enumerate(shown) if s[1] and s[2]), len(shown)):]]
    layers = len({s for _, _, _, s in seen})
    print('%s: %d generated and %d real pictures, without the layer %d and %d, fewest sprites %d and %d, without a mesh %d (fewest %d vertices), older layer than before %d, different layers %d'
          % (name, len(gens), len(reals), gens.count(0), reals.count(0), min(gens), min(reals), meshes.count(0), min(meshes), back, layers))
    # the moment (in game frames) the bars and lines of each picture were placed for, in the order the pictures are shown
    steps = [y[1] - x[1] for x, y in zip(placed, placed[1:])]
    wrong = sum(q < -0.02 for q in steps)
    print('%s: marks placed for %d pictures, %d times for an earlier moment than the picture before' % (name, len(placed), wrong))
    if len(placed) < 300 or wrong > len(steps) / 100:
        bad.append('%s: the bars and lines jump back and forth: %d of %d pictures' % (name, wrong, len(placed)))
    if stalls:
        print('%s: stalls during them: %s' % (name, ', '.join('%d of %s ms' % (stalls.count(v), v) for v in sorted(set(stalls), key=int))))
    if gens.count(0) or reals.count(0) or meshes.count(0) or back:
        bad.append('%s: the team HUD is missing from, or goes back in, some pictures' % name)
    if layers < len(reals) / 4:
        bad.append('%s: the team HUD stands still: %d different layers in %d real pictures' % (name, layers, len(reals)))


def case_nx(n, a, bad):
    name = '%dx' % n
    r = Run(a, name, 60, env={'PSPRECOMP_FRAME_GEN': str(n)}, window='480x272', fps=60 * n)
    try:
        first = generating(r)
        r.wait(r'\[FG\] real ', count=6, after=first)
        lines = r.lines(first)[1:]
        print('%s: real / shown (on screen) / generated' % name, lines)
        print('%s: presenter' % name, r.presenter(first))
        if not all(l[2] >= 0.95 * (n - 1) * l[0] for l in lines):
            bad.append('%s: fewer than %d generated frames per real one: %s' % (name, n - 1, lines))
        if not all(l[1] >= 0.9 * n * l[0] for l in lines):
            bad.append('%s: fewer than %d frames on screen per real one: %s' % (name, n, lines))
    finally:
        r.close()


def full(r, after=0):   # the summary lines with all their numbers: (real, shown, generated, added delay ms)
    return [(int(a), int(b), int(c), float(d)) for a, b, c, d in
            re.findall(r'\[FG\] real (\d+) shown (\d+) generated (\d+) .*?added delay ([\d.]+) ms', r.log()[after:])]


def logic30(r, after, bad, name):
    # a game at 30 fps (interval 2) has no drawn-only frames and no "30 Hz logic" line: its frame rate is the logic rate
    v = [float(a or b) for a, b in re.findall(r'30 Hz logic: ([\d.]+) gameplay|\[FPS\] logic ([\d.]+) Hz, interval 2', r.log()[after:])][1:]
    print('%s: 30 Hz logic %s' % (name, v))
    if not v or any(abs(x - 30) > 0.6 for x in v):
        bad.append('%s: 30 Hz logic not at 30: %s' % (name, v))


def case_fill(a, bad, name='fill', slow=None):
    gate = os.path.join(a.out, 'slow_gate')
    if os.path.exists(gate):
        os.remove(gate)
    r = Run(a, name, 90, env={'PSPRECOMP_FRAME_GEN': 'fill', 'PSPRECOMP_GE_SLOW': slow or a.slow, 'PSPRECOMP_GE_SLOW_FILE': gate}, window='480x272', fps=120)
    try:
        r.wait(r'\[FG\] real frames: the game is on its frame rate')
        at = len(r.log())
        r.wait(r'\[FG\] real ', count=5, after=at)
        lines = full(r, at)[1:]
        print(name + ': on its rate (real, shown, generated, delay)', lines)
        if any(l[2] or l[3] for l in lines) or '[FG] generating at' in r.log():
            bad.append(name + ': generated or delayed without a missing frame: %s' % lines)
        open(gate, 'w').close()
        at = len(r.log())
        r.wait(r'\[FG\] real ', count=8, after=at, timeout=60)
        lines = full(r, at)[2:]   # the window the gate opened in and the one after it are the transition
        print(name + ': slowed (real, shown, generated, delay)', lines)
        if not all(l[0] <= 110 and 118 <= l[1] <= 120 and abs(l[2] - (120 - l[0])) <= 3 for l in lines):
            bad.append(name + ': not slowed, or not shown 118-120 with generated = 120 - real (+-3): %s' % lines)
        logic30(r, at, bad, name)
    finally:
        if os.path.exists(gate):
            os.remove(gate)
        r.close()
    if slow is None:   # once more, slower: at a rate that is no exact part of the target the generated slots slide against the real frames
        case_fill(a, bad, 'fill_slower', '11:1')


def case_dips(a, bad):
    gate = os.path.join(a.out, 'dips_gate')
    if os.path.exists(gate):
        os.remove(gate)
    r = Run(a, 'dips', 150, env={'PSPRECOMP_FRAME_GEN': 'fill', 'PSPRECOMP_GE_SLOW': a.slow, 'PSPRECOMP_GE_SLOW_FILE': gate}, window='480x272', fps=120)
    try:
        r.wait(r'\[FG\] real frames: the game is on its frame rate')
        time.sleep(10)
        took = []
        for _ in range(4):
            at, t0 = len(r.log()), time.time()
            open(gate, 'w').close()
            r.wait(r'\[FG\] generating at', after=at, timeout=20)
            took.append(round(time.time() - t0, 1))
            time.sleep(4)
            os.remove(gate)
            time.sleep(11)
        log = r.log()
        pauses, steps = log.count('measuring the rate without generation'), log.count('[FG] stepping back')
        print('dips: generating after %s s; measuring pauses %d, steps back %d, new fights %d; lines' % (took, pauses, steps, log.count('[FG] new fight')), r.lines())
        if max(took) > 2 or pauses or steps:
            bad.append('dips: generating after %s s, %d measuring pauses, %d steps back' % (took, pauses, steps))
    finally:
        if os.path.exists(gate):
            os.remove(gate)
        r.close()


def case_modes(a, bad):
    for name, n, fps, real, shown in (('2x_at_90', 2, 90, 60, 90), ('4x_at_60', 4, 60, 30, 60)):
        r = Run(a, name, 60, env={'PSPRECOMP_FRAME_GEN': str(n)}, window='480x272', fps=fps)
        try:
            first = generating(r)
            r.wait(r'\[FG\] real ', count=6, after=first)
            lines = r.lines(first)[1:]
            print('%s: real / shown / generated' % name, lines)
            if not all(abs(l[0] - real) <= 2 and abs(l[1] - shown) <= 3 for l in lines):
                bad.append('%s: not real %d shown %d: %s' % (name, real, shown, lines))
            logic30(r, first, bad, name)
        finally:
            r.close()


def case_late(a, bad):
    # 2x with a game frame just over a 60th of a second: it is let through late, not held to every second vblank (30)
    gate = os.path.join(a.out, 'late_gate')
    if os.path.exists(gate):
        os.remove(gate)
    r = Run(a, 'late', 90, env={'PSPRECOMP_GE_SLOW': '16:1', 'PSPRECOMP_GE_SLOW_FILE': gate}, window='480x272', fps=120)
    try:
        first = generating(r)
        open(gate, 'w').close()
        r.wait(r'\[FG\] real ', count=8, after=first, timeout=90)
        lines = full(r, first)[2:]
        print('late: (real, shown, generated, delay)', lines)
        if not all(l[0] >= 40 and l[1] >= 1.8 * l[0] for l in lines):
            bad.append('late: under 40 real frames or not doubled: %s' % lines)
        logic30(r, first, bad, 'late')
    finally:
        if os.path.exists(gate):
            os.remove(gate)
        r.close()


def case_noroom(a, bad):
    r = Run(a, 'noroom', 60, window='480x272', fps=30)
    try:
        at = r.wait(r'\[FG\] real frames: no room', timeout=240)
        r.wait(r'\[FG\] real ', count=5, after=at)
        lines = full(r, at)[1:]
        print('noroom: (real, shown, generated, delay)', lines)
        if any(l[2] or l[3] or abs(l[1] - l[0]) > 1 for l in lines) or '[FG] generating at' in r.log()[at:]:
            bad.append('noroom: not presented as with Off: %s' % lines)
    finally:
        r.close()


def held_case(a, bad, name, script, env, begin, fps=120):
    """Generation stops after the log line `begin`, stays off for the cut (2.5 s or more) and goes on after it."""
    r = Run(a, name, 90, env=dict(env, PSPRECOMP_FG_TEST_GATE='1'), window='480x272', extra_script=script, fps=fps)
    try:
        generating(r)
        t0 = r.wait(begin, timeout=200)
        off = r.wait(r'\[FG\] real frames: not in a running fight', after=t0 - 400, timeout=30)
        start = time.time()
        generating(r, off)   # "generating at" is printed once per restart: the first one ends the hold
        held = time.time() - start
        print('%s: held %.1f s, lines %s' % (name, held, r.lines(off)[:3]))
        if held < 2.5:
            bad.append('%s: generation went on %.1f s into the held fight' % (name, held))
    finally:
        r.close()


def case_burst(a, bad):
    import battle_test as bt
    lines = ['14000 home 3 -8 8', '24000 exburst player'] + ['%d tap CIRCLE 60' % t for t in range(25000, 34000, 120)]
    lines += ['%d home %d -8 8' % (t, 2 + t // 1000 % 3) for t in range(36000, 60000, 1400)] + ['%d tap CIRCLE' % t for t in range(36700, 60000, 1400)]
    script = '\n'.join(sorted(lines, key=lambda l: int(l.split()[0]))) + '\n'
    env = dict(bt.fast_boot_env(cpu=9), PSPRECOMP_TEST_DIRECT_BATTLE='')   # the menu-free start: Terra against Bartz
    held_case(a, bad, 'burst', script, env, r'\[TEST\] gt=\d+ exburst on \w+: started')


def case_summon(a, bad):
    import fast_start
    env = fast_start.build_env(argparse.Namespace(mode='2v2', player='squall', cpu=None, partner=None, enemy2=None, stage=None,
                                                  stage_index=None, rules=None, judge=None, strength=None, party_save=False, boot='direct', env=[]))
    env.update(PSPRECOMP_TAGTEAM_TESTSTONE='18,18', PSPRECOMP_TAGTEAM_TESTSTONE_SLOT0='18', PSPRECOMP_TAGTEAM_FORCESUMMON_SLOT='0:30')
    lines = ['14000 home 3 -8 8'] + ['%d home %d -8 8' % (t, 2 + t // 1000 % 3) for t in range(15000, 60000, 1400)]
    held_case(a, bad, 'summon', '\n'.join(lines) + '\n', env, r'summon request let through')


def case_pause(a, bad):
    # the pad script presses START itself: a socket press is overridden by it, and its attacks would close the menu
    script = '14000 home 3 -8 8\n15000 analog 40 128\n20000 analog 215 128\n25000 analog 128 128\n30000 tap START 150\n'
    r = Run(a, 'pause', 90, env={'PSPRECOMP_FG_TEST_GATE': '1'}, extra_script=script)
    try:
        first = generating(r)   # START comes after 16 s of fight
        at = r.wait(r'\[FG\] real frames: not in a running fight', after=first, timeout=90)
        time.sleep(17)
        r.g.cmd('V ' + os.path.join(r.out, 'menu.tga'))
        later = r.log()[at:]
        print('pause: after the menu opened:', r.lines(at), '"generating at" lines:', later.count('[FG] generating at'))
        if '[FG] generating at' in later or any(l[2] for l in r.lines(at)[1:]):
            bad.append('pause: frames generated after the pause menu opened')
    finally:
        r.close()


def case_end(a, bad):
    # the fight is played to its end: one fighter is knocked out ("ko player" gives the VICTORY scene here), then confirm goes through the victory scene and the result screens
    lines = ['14000 home 3 -8 8', '30000 ko player'] + ['%d tap %s' % (t, 'CIRCLE' if t < 30000 else 'CROSS') for t in range(15000, 90000, 1500)]
    script = '\n'.join(sorted(lines, key=lambda l: int(l.split()[0]))) + '\n'
    r = Run(a, 'end', 90, env={'PSPRECOMP_FG_TEST_GATE': '1'}, extra_script=script, window='480x272', fps=120)
    try:
        first = generating(r)
        t0 = r.wait(r'\[TEST\] gt=\d+ ko player', after=first, timeout=200)
        before = r.lines(first)[1:]
        r.wait(r'\[FG\] real frames: not in a running fight', after=t0, timeout=60)
        for i in range(12):   # the victory scene and the screens after it, 5 s each ([FG] prints no summary out of a fight)
            r.wait(r'\[FPS\] [\d.]+ GE frames/s', after=len(r.log()), timeout=60)
            r.g.cmd('V ' + os.path.join(r.out, 'after%d.tga' % i))
        later = r.log()[t0:]
        after = r.lines(t0)[1:]   # the first summary is partly from before the end
        print('end: in the fight', before[:3], '- after its end: "generating at" x%d, summary lines %s, GE frames/s %s'
              % (later.count('[FG] generating at'), after, re.findall(r'\[FPS\] ([\d.]+) GE frames/s', later)))
        if not any(l[2] for l in before):
            bad.append('end: nothing generated before the end: %s' % before)
        if '[FG] generating at' in later or any(l[2] for l in after):
            bad.append('end: frames generated after the battle ended: %s' % after)
    finally:
        r.close()


def case_cut(a, bad):
    # the fight's own camera does not cut: the two are moved across the stage and back, so that it has to jump
    lines = ['14000 home 3 -8 8'] + ['%d home 3 %d %d' % (t, *((8, -8) if t // 3000 % 2 else (-8, 8))) for t in range(18000, 90000, 3000)]
    r = Run(a, 'cut', 90, env={'PSPRECOMP_FG_TEST_GATE': '1'}, extra_script='\n'.join(lines) + '\n')
    try:
        first = generating(r)
        at = r.wait(r'\[FG\] cut', after=first, timeout=90)
        r.wait(r'\[FG\] real \d+ shown \d+ generated [1-9]', after=at)
        print('cut: %d cuts logged, lines' % r.log().count('[FG] cut'), r.lines(first))
    finally:
        r.close()


def gaps(text):
    return [float(x) for x in re.findall(r'\[PRESENT_STATS\].*?max ([\d.]+)', text)]


def kill(r):
    pids = r.pids()
    if len(pids) != 1:
        raise RuntimeError('expected one host of this run, found %s' % pids)
    at = len(r.log())
    os.kill(pids[0], signal.SIGKILL)
    return at


def case_kill(a, bad):
    r = Run(a, 'kill', 90)
    try:
        first = generating(r)
        r.wait(r'\[PRESENT_STATS\]', after=first)
        at = kill(r)
        r.wait(r'\[FG\] host lost', after=at, timeout=20)
        again = r.wait(r'\[FG\] host started', after=at, timeout=60)
        generating(r, again - 200)
        r.wait(r'\[PRESENT_STATS\]', count=2, after=at, timeout=30)
        g = gaps(r.log()[at:])[:2]
        print('kill: worst gap between presents in the two windows after the kill %s ms; restarted, lines' % g, r.lines(at))
        # On the GTX 1660 the NVIDIA kernel driver holds a lock while it tears down a killed process's GPU objects, and our render
        # thread waits for it (up to 280 ms seen, the same without this branch's changes): 500 ms there still catches a real hang.
        limit = 500 if 'GTX 1660' in r.log() else 150
        if max(g) >= limit:
            bad.append('kill: %.0f ms between presents' % max(g))
    finally:
        r.close()


def case_kill3(a, bad):
    r = Run(a, 'kill3', 120)
    try:
        at = 0
        generating(r)
        t0 = time.time()
        for i in range(3):
            if i:
                generating(r, r.wait(r'\[FG\] host started', after=at, timeout=30) - 200)
            at = kill(r)
            r.wait(r'\[FG\] host lost', after=at, timeout=20)
        r.wait(r'\[FG\] off for this session', after=at, timeout=20)
        took = time.time() - t0
        time.sleep(1)
        r.g.cmd('V ' + os.path.join(r.out, 'toast.tga'))
        time.sleep(12)
        print('kill3: off after three kills in %.0f s; hosts left %s; lines after' % (took, r.pids()), r.lines(at))
        if r.pids() or '[FG] host started' in r.log()[at:] or any(l[2] for l in r.lines(at)[1:]):
            bad.append('kill3: not off after the third loss')
    finally:
        r.close()


def sizes(r):   # one "open:" line per context; "generating at" is printed again after every measuring pause
    return re.findall(r'\[FG\] (\d+x\d+) open:', r.log())


def case_resize(a, bad):
    r = Run(a, 'resize', 90, window='960x544', scale=3)
    try:
        generating(r)
        env = dict(os.environ, DISPLAY=r.display)
        wid = subprocess.check_output(['xdotool', 'search', '--onlyvisible', '--name', '.'], env=env).split()[-1]
        at = len(r.log())
        subprocess.check_call(['xdotool', 'windowsize', wid, '640', '360'], env=env)
        r.wait(r'\[FG\] real frames: the size changed', after=at, timeout=30)
        generating(r, at)
        print('resize: opened at', sizes(r), r.lines(at))
        if len(set(sizes(r))) < 2:
            bad.append('resize: the size did not change (%s)' % sizes(r))
    finally:
        r.close()


def case_minimize(a, bad):
    r = Run(a, 'minimize', 120)
    wm = None
    try:
        env = dict(os.environ, DISPLAY=r.display)
        wm = subprocess.Popen(['openbox', '--sm-disable'], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        generating(r)
        wid = subprocess.check_output(['xdotool', 'search', '--onlyvisible', '--name', 'Dissidia|PSP'], env=env).split()[-1]
        at = len(r.log())
        subprocess.check_call(['xdotool', 'windowminimize', wid], env=env)
        r.wait(r'\[FG\] real frames: window minimised', after=at, timeout=10)
        time.sleep(12)
        hidden = r.log()[at:]
        back = len(r.log())
        t = time.time()
        subprocess.check_call(['xdotool', 'windowactivate', wid], env=env)
        generating(r, back)
        took = time.time() - t
        r.wait(r'\[FG\] real \d+ shown', count=2, after=back, timeout=20)
        made = [l[2] for l in r.lines(at)[1:] if l in [tuple(map(int, m)) for m in re.findall(r'\[FG\] real (\d+) shown (\d+) generated (\d+)', hidden)]]
        chains, steps = hidden.count('[VK] swapchain format'), r.log()[at:].count('[FG] stepping back')
        print('minimize: hidden lines', r.lines(at), 'new swapchains %d, steps back %d, generating again after %.1f s' % (chains, steps, took))
        if any(made) or chains > 1 or steps or took > 8:
            bad.append('minimize: generated %s while hidden, %d new swapchains, %d steps back, %.1f s to generate again' % (made, chains, steps, took))
    finally:
        r.close()
        if wm:
            wm.terminate()


def case_scale(a, bad):
    for name, window, scale, want in (('scale4', '960x544', 4, '960x544'), ('scale1', '1280x720', 1, '480x272')):
        r = Run(a, name, 60, window=window, scale=scale)
        try:
            first = generating(r)
            r.wait(r'\[FG\] real ', count=2, after=first)
            print('%s: render scale %d in %s: opened at %s' % (name, scale, window, sizes(r)), r.lines(first))
            if sizes(r)[-1] != want:
                bad.append('%s: size %s, expected %s' % (name, sizes(r)[-1], want))
        finally:
            r.close()


def case_dynres(a, bad):
    """Dynamic Resolution steps through scales: the generator is sized by the chosen scale and opens once."""
    r = Run(a, 'dynres', 90, env={'PSPRECOMP_DYNAMIC_RES': '1', 'PSPRECOMP_TEST_RS_CYCLE': '3'}, scale=4)
    try:
        first = generating(r)
        r.wait(r'\[DYNRES\] \d', count=8, after=first)   # the cycle has five scales
        print('dynres: opened at %s' % sizes(r), r.lines(first)[-3:])
        if len(sizes(r)) != 1:
            bad.append('dynres: %d opens: %s' % (len(sizes(r)), sizes(r)))
    finally:
        r.close()


def rss(pid):
    return int(re.search(r'VmRSS:\s+(\d+)', open('/proc/%d/status' % pid).read()).group(1)) / 1024.0


def vram(pid):
    if not shutil.which('nvidia-smi'):
        return drm_vram(pid)
    q = subprocess.run(['nvidia-smi'], capture_output=True, text=True).stdout
    m = re.search(r'\s%d\s+\S+\s+.*?(\d+)MiB' % pid, q)
    return int(m.group(1)) if m else -1


def drm_vram(pid):
    """The GPU memory of `pid` in MB as the kernel's DRM drivers report it (AMD); -1: not reported."""
    clients = {}
    for fd in os.listdir('/proc/%d/fdinfo' % pid):
        try:
            text = open('/proc/%d/fdinfo/%s' % (pid, fd)).read()
        except OSError:
            continue
        client = re.search(r'drm-client-id:\s+(\d+)', text)
        kib = re.search(r'drm-memory-vram:\s+(\d+) KiB', text)
        if client and kib:
            clients[client.group(1)] = int(kib.group(1))
    return sum(clients.values()) / 1024.0 if clients else -1


def case_long(a, bad):
    r = Run(a, 'long', 660)
    try:
        first = generating(r)
        time.sleep(60)
        game, host = r.game_pid(), r.pids()[0]
        print('long: game pid %d, host pid %d' % (game, host), flush=True)
        start = (rss(game), rss(host), vram(game), vram(host))
        samples = [start]
        generated = []
        for _ in range(10):
            mark = len(r.log())
            time.sleep(60)
            if not (os.path.exists('/proc/%d' % game) and os.path.exists('/proc/%d' % host)):
                alive = os.path.exists('/proc/%d' % game)
                time.sleep(3)
                raise RuntimeError('a measured process is gone (game alive: %s, host now %s); the game logged: %s' %
                                   (alive, r.pids(), re.findall(r'\[FG\] host.*|\[RUN\] .*', r.log())[-3:]))
            samples.append((rss(game), rss(host), vram(game), vram(host)))
            generated.append(min([l[2] for l in r.lines(mark)] or [0]))
        print('long: MB (game RSS, host RSS, game GPU, host GPU) each minute', [tuple(int(v) for v in s) for s in samples])
        grew = [samples[-1][i] - start[i] for i in range(4)]
        print('long: lowest generated count in each minute', generated)
        if not all(generated):
            bad.append('long: generation stopped (lowest count per minute %s)' % generated)
        if any(v < 0 for s in samples for v in s):
            bad.append('long: nvidia-smi did not report the GPU memory of the game or the host')
        lines = r.lines(first)
        print('long: grew %s; %d lines, generated %d..%d' % ([round(g, 1) for g in grew], len(lines), min(l[2] for l in lines), max(l[2] for l in lines)))
        if max(grew[0] + grew[1], grew[2] + grew[3]) >= 20:
            bad.append('long: memory grew %s MB' % [round(g, 1) for g in grew])
        if '[FG] host lost' in r.log():
            bad.append('long: the host was lost')
    finally:
        r.close()


def case_switch(a, bad):
    r = Run(a, 'switch', 240, env={'PSPRECOMP_FRAME_GEN_ENGINE': 'lsfg'}, fps=120)
    mako_host = os.path.join(r.out, 'mako/runtime/x64/bin/mako-fg-host')
    try:
        generating(r)
        for i in range(10):
            engine = 'lsfg' if i % 2 else 'mako'
            r.host = r.lsfg_host if i % 2 else mako_host
            at = len(r.log())
            with open(r.engine_file, 'w') as f:
                f.write(engine)
            on = r.wait(r'\[FG\] engine ', after=at, timeout=20)
            # the second summary line: the first can still count frames of the engine before
            r.wait(r'\[FG\] real \d+ shown \d+ generated [1-9]', count=2, after=on, timeout=60)
            hosts = []
            for host in (r.lsfg_host, mako_host):
                r.host = host
                hosts.append(len(r.pids()))
            print('switch %d to %s: lines %s, hosts (lsfg, mako) %s' % (i + 1, engine, r.lines(on), hosts), flush=True)
            if hosts != ([1, 0] if engine == 'lsfg' else [0, 1]):
                bad.append('switch %d: hosts (lsfg, mako) %s' % (i + 1, hosts))
        for what in ('[FG] host lost', '[FG] off for this session', '[VK ERROR]'):
            n = sum(what in l and not (what == '[VK ERROR]' and 'ClipDistance' in l) for l in r.log().splitlines())
            if n > 0:
                bad.append('switch: %d x %s' % (n, what))
        r.host = r.lsfg_host   # the last switch left LSFG on: off for the session, and another engine starts afresh
        for i in range(3):
            if i:
                generating(r, r.wait(r'\[FG\] host started', after=at, timeout=30) - 200)
            at = kill(r)
            r.wait(r'\[FG\] host lost', after=at, timeout=20)
        r.wait(r'\[FG\] off for this session', after=at, timeout=20)
        at = len(r.log())
        with open(r.engine_file, 'w') as f:
            f.write('mako')
        generating(r, r.wait(r'\[FG\] engine ', after=at, timeout=20))
        print('switch: generating again after off for the session', r.lines(at), flush=True)
    finally:
        r.close()


def case_quality(a, bad):
    """Settings > Frame Gen Mode switched often in a running game: each time a context with the mode's values, frames go on
    being generated, the same host, nothing lost. (The engine of --env PSPRECOMP_FRAME_GEN_ENGINE, MAKO FG without.)"""
    lsfg = 'PSPRECOMP_FRAME_GEN_ENGINE=lsfg' in a.env
    r = Run(a, 'quality', 240, fps=120)
    try:
        generating(r)
        pids = r.pids()
        for i, mode in enumerate(['performance', 'quality', 'balanced'] * 3 + ['performance', 'quality', 'performance', 'balanced']):
            at = len(r.log())
            with open(r.engine_file, 'w') as f:
                f.write(('lsfg ' if lsfg else 'mako ') + mode)
            on = r.wait(r'\[FG\] \d+x\d+ open: flow', after=at, timeout=30)
            r.wait(r'\[FG\] real \d+ shown \d+ generated [1-9]', count=2, after=on, timeout=60)
            print('quality %d to %s: lines %s' % (i + 1, mode, r.lines(on)), flush=True)
        if r.pids() != pids:
            bad.append('quality: the host process changed %s -> %s' % (pids, r.pids()))
        for what in ('[FG] host lost', '[FG] off for this session', 'not supported', 'refused'):
            if what in r.log():
                bad.append('quality: %d x %s' % (r.log().count(what), what))
        lost = [int(n) for n in re.findall(r'real frames lost (\d+)', r.log())]
        if not lost or any(lost):
            bad.append('quality: real frames lost %s in %d summary lines' % (sum(lost), len(lost)))
    finally:
        r.close()


def case_off(a, bad):
    if not a.base:
        print('off: skipped, nothing to compare with without --base <work folder of the base build>')
        return
    res = {}
    for name, work in (('off', a.work), ('base', a.base)):
        r = Run(a, name, 60, env={'PSPRECOMP_FRAME_GEN': 'off'}, work=work)
        try:
            r.wait(r' home: dummy at')
            at = len(r.log())
            r.wait(r'\[FPS\] [\d.]+ GE frames', count=6, after=at)
            fps = [float(x) for x in re.findall(r'\[FPS\] ([\d.]+) GE frames', r.log()[at:])][1:]
            threads = len(os.listdir('/proc/%d/task' % r.game_pid()))
            res[name] = (sum(fps) / len(fps), threads)
            print('%s: [FPS] %.2f, %d threads, hosts %s, [FG] lines %d' % (name, res[name][0], threads, r.pids(), r.log().count('[FG]')))
            if name == 'off' and (r.pids() or '[FG]' in r.log()):
                bad.append('off: frame generation did something')
        finally:
            r.close()
    if (abs(res['off'][0] - res['base'][0]) > 0.5 or res['off'][1] != res['base'][1]):
        bad.append('off: differs from the base build: %s' % res)


def case_gate(a, bad):
    """Frame replay and the generator changing places every 4 s of a fight (PSPRECOMP_FG_TEST_GATE), 2x and Fill at 120: both
    directions happen, the generated pictures pass the HUD check, no real frame is lost and no picture is late at a change."""
    for fg in ('2', 'fill'):
        name = 'gate_' + fg
        r = Run(a, name, 75, env={'PSPRECOMP_FRAME_GEN': fg, 'PSPRECOMP_FG_TEST_GATE': '4000', 'PSPRECOMP_PRESENT_STATS': '2'}, fps=120)
        try:
            r.wait(r'\[FG\] gate: generator', timeout=200)
            open(os.path.join(r.out, 'dump', 'go'), 'w').close()
            r.wait(r'\[FG\] gate: replay', count=6, timeout=120)
            time.sleep(3)
            log = r.log()
        finally:
            r.close()
        gates = [m.start() for m in re.finditer(r'\[FG\] gate: ', log)]
        times = [(m.start(), float(m.group(1))) for m in re.finditer(r'\[PRESENT_T\] ([\d.]+) ', log)]
        first = [t for t in times if t[0] > gates[0]]
        # not the gaps in which the dumps were written: that alone stops the game for seconds
        gaps = [(b[0], b[1] - a_[1]) for a_, b in zip(first, first[1:]) if 'Screenshot saved' not in log[a_[0]:b[0]]]
        near_gate = [max([d for at, d in gaps if g < at][:40] or [0]) for g in gates[1:]]
        away = sorted(d for _, d in gaps)
        kinds = re.findall(r'\[FG\] gate: (\w+)', log)[1:]
        print('%s: longest gap after each change, ms: %s' % (name, {k: [round(g) for k2, g in zip(kinds, near_gate) if k2 == k] for k in ('replay', 'generator')}))
        lost = sum(int(x) for x in re.findall(r'real frames lost (\d+)', log))
        made = sum(int(x) for x in re.findall(r'generated (\d+) \(wanted', log))
        print('%s: %d changes, %d generated a second summed, real frames lost %d, longest gap in the 40 pictures after a change %.1f ms (median %.1f, 99th %.1f ms of all)'
              % (name, len(gates), made, lost, max(near_gate), statistics.median(near_gate), away[int(len(away) * 0.99)]))
        if len(gates) < 12:
            bad.append('%s: only %d changes' % (name, len(gates)))
        if not made:
            bad.append('%s: nothing generated' % name)
        if lost:
            bad.append('%s: %d real frames lost' % (name, lost))
        if max(near_gate) > 100:
            bad.append('%s: a picture %.0f ms late at a change' % (name, max(near_gate)))
        if '[REPLAY] on' not in log:
            bad.append('%s: frame replay never on' % name)
        bad.extend('%s: %s' % (name, l) for l in check_dumps(os.path.join(r.out, 'dump'), moving=1))


def gate_run(a, name, seconds, env, scale=1, on_at=None):
    """A fight with 2x at 120 and no test switch: (the log from replay's start, the gate's changes in it). on_at: (file, s) removes that file after s seconds."""
    e = {'PSPRECOMP_FG_TEST_GATE': '0'}
    e.update(env)
    r = Run(a, name, seconds + 60, env=e, window='480x272', scale=scale, fps=120)
    try:
        t0 = r.wait(r'\[REPLAY\] on', timeout=200)
        if on_at:
            time.sleep(on_at[1])
            os.remove(on_at[0])
            time.sleep(seconds - on_at[1])
        else:
            time.sleep(seconds)
        log = r.log()[t0:]
    finally:
        r.close()
    changes = re.findall(r'\[FG\] gate: (\w+) \((.*)\), switch', log)
    print('%s: %d changes in %d s %s' % (name, len(changes), seconds, changes))
    return log, changes


def case_pick(a, bad):
    """Started with the mode Off, 2x picked in a running fight that replay shows (as in the pause menu): it leads to generation, with no test switch where replay
    misses the target, and with the test switch that keeps the generator (PSPRECOMP_FG_TEST_GATE=2)."""
    for name, env in (('pick_player', {'PSPRECOMP_FG_TEST_GATE': '0', 'PSPRECOMP_TEST_TAKE_SLOW': '12'}), ('pick_held', {})):
        r = Run(a, name, 90, env=dict(env, PSPRECOMP_FRAME_GEN='off'), window='480x272', fps=120)
        try:
            t0 = r.wait(r'\[REPLAY\] on', timeout=200)
            time.sleep(8)
            with open(r.engine_file, 'w') as f:
                f.write('2x')
            try:
                r.wait(r'\[FG\] real \d+ shown \d+ generated [1-9]', after=t0, timeout=40)
            except Exception as e:
                bad.append('%s: 2x picked in the fight, nothing generated (%s)' % (name, e))
            print(name, [l for l in r.log()[t0:].splitlines() if l.startswith('[FG]') and ' real ' not in l][:8])
        finally:
            r.close()


def case_again(a, bad):
    """Two fights with replay too slow and 40 s of menu between them: the first starts with replay and the generator takes over, the second starts with the
    generator, also though the first one's time for another try with replay ran out meanwhile. Menu and second fight are raised through the engine file: the
    pad script runs on the fight's time, so it can neither close a pause menu nor get through the result screens to another battle."""
    r = Run(a, 'again', 110, env={'PSPRECOMP_FG_TEST_GATE': '0', 'PSPRECOMP_TEST_TAKE_SLOW': '12'}, window='480x272', fps=120)

    def say(word):
        with open(r.engine_file, 'w') as f:
            f.write(word)
    try:
        r.wait(r'\[FG\] gate: generator', timeout=200)
        time.sleep(5)
        paused = len(r.log())
        say('menu')
        time.sleep(40)
        say('newfight')
        r.wait(r'\[FG\] new fight', after=paused, timeout=30)
        time.sleep(12)
        log = r.log()[paused:]
    finally:
        r.close()
    changes = re.findall(r'\[FG\] gate: (\w+) \((.*)\), switch', log)
    made = [int(x) for x in re.findall(r'\[FG\] real \d+ shown \d+ generated (\d+)', log)]
    print('again: after the menu, gate changes %s, generated a second %s' % (changes, made))
    if changes or '[REPLAY] on' in log or 'stepping back' in log or not any(made):
        bad.append('again: the second fight did not start and go on with the generator: %s' % changes)


def case_plain(a, bad):
    """The generator steps back (raised through the engine file) where plain drawing is faster than replay: replay's own gate picks drawing during the hold, the retry
    comes after that comparison, and the take-over then measures the generator against plain drawing."""
    r = Run(a, 'plain', 120, env={'PSPRECOMP_FG_TEST_GATE': '0', 'PSPRECOMP_TEST_TAKE_SLOW': '20'}, window='480x272', fps=120)
    try:
        r.wait(r'\[FG\] gate: generator', timeout=200)
        time.sleep(5)
        at = len(r.log())
        with open(r.engine_file, 'w') as f:
            f.write('stepback')
        r.wait(r'\[REPLAY\] \d+ pictures/s with it, \d+ without: off', after=at, timeout=20)
        r.wait(r'\[FG\] gate: generator \(.*plain drawing \d+\)', after=at, timeout=60)
        time.sleep(10)
        log = r.log()[at:]
    finally:
        r.close()
    changes = re.findall(r'\[FG\] gate: (\w+) \((.*)\), switch', log)
    made = [int(x) for x in re.findall(r'\[FG\] real \d+ shown \d+ generated (\d+)', log)]
    print('plain: %s; %s; generated a second %s' % (re.findall(r'\[REPLAY\] \d+ pictures/s.*', log), changes, made[-8:]))
    if [c[0] for c in changes] != ['replay', 'generator'] or 'stepping back' in log or not any(made[-5:]):
        bad.append('plain: %s' % changes)


def case_gates(a, bad):
    """No test switch. Replay too slow and the GPU idle (a slow processor): the generator takes over, one more try with replay after 30 s, then the generator stays. With no
    generator to be had (its program missing) replay's own gate turns a dear replay off. A GPU too slow for replay (scale 16: at 11 a free GTX 1660 still made all 120) that then is not: back to
    replay at least once, for whatever reason (the check does not tell the GPU-time rule from the one more try)."""
    os.makedirs(a.out, exist_ok=True)
    # replay short of 120 (each of its pictures 12 ms late) with an idle GPU, as with a slow processor; the drawn path is not slowed
    _, ch = gate_run(a, 'gates_cpu', 60, {'PSPRECOMP_TEST_TAKE_SLOW': '12'})
    # the take-over, the one more try with replay after 30 s, and the take-over again for good
    if [c[0] for c in ch] != ['generator', 'replay', 'generator'] or 'one more try' not in ch[1][1]:
        bad.append('gates: with replay too slow and the GPU idle: %s in 60 s' % ch)
    # no generator and replay dear (each of its pictures 20 ms late): no take-over, and replay's own gate works as with Off
    log, ch = gate_run(a, 'gates_nogen', 40, {'PSPRECOMP_TEST_TAKE_SLOW': '20', 'PSPRECOMP_FG_TEST_PROGRAM': '/nonexistent'})
    if ch:
        bad.append('gates: replay gave way to a generator that cannot run')
    if 'without: off for' not in log:
        bad.append('gates: with no generator and drawing the faster way, replay stayed on')
    load = os.path.join(a.out, 'load_gates')
    open(load, 'w').close()
    import fast_start
    six = fast_start.build_env(argparse.Namespace(mode='3v3', player='squall', cpu=None, partner=None, enemy2=None, stage=None,
                                                  stage_index=None, rules=None, judge=None, strength=None, party_save=False, boot='direct', env=[]))
    _, ch = gate_run(a, 'gates_gpu', 90, dict(six, PSPRECOMP_DYNAMIC_RES='1', PSPRECOMP_TEST_RS_FILE=load), scale=16, on_at=(load, 30))
    # (where replay is short of 120 also without the load, the generator takes over once more after the return)
    if not ch or ch[0][0] != 'generator' or 'replay' not in [c[0] for c in ch]:
        bad.append('gates: a GPU load that ends: no return to replay (%s)' % [c[0] for c in ch])


CASES = {'gate': case_gate, 'gates': case_gates, 'pick': case_pick, 'again': case_again, 'plain': case_plain, '2x': case_2x, 'hudsame': case_hudsame, '3x': functools.partial(case_nx, 3), '4x': functools.partial(case_nx, 4), 'fill': case_fill, 'dips': case_dips, 'modes': case_modes, 'late': case_late,
         'noroom': case_noroom, 'burst': case_burst, 'summon': case_summon, 'pause': case_pause, 'end': case_end, 'cut': case_cut, 'kill': case_kill, 'kill3': case_kill3, 'resize': case_resize, 'minimize': case_minimize,
         'scale': case_scale, 'long': case_long, 'off': case_off, 'switch': case_switch, 'quality': case_quality, 'layer': case_layer, 'pointer': case_pointer, 'dynres': case_dynres}


def run(a):
    bad = GONE
    skipped = []
    for name in a.cases.split(','):
        print('=== %s (load %.1f %.1f %.1f)' % ((name,) + os.getloadavg()), flush=True)
        try:
            CASES[name](a, bad)
        except Skip as e:
            skipped.append(name)
            print('%s: skipped: %s' % (name, e))
        except Exception as e:
            bad.append('%s: %s' % (name, e))
        sys.stdout.flush()
    for l in bad:
        print('FAIL', l)
    print('FAIL (%d)' % len(bad) if bad else 'SKIPPED (%s): not a pass' % ','.join(skipped) if skipped else 'PASS')
    return 1 if bad else 77 if skipped else 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('check', choices=['hud', 'run'])
    p.add_argument('--mako', help='run: a folder with the files of MAKO FG')
    p.add_argument('--cases', default=','.join(CASES))
    p.add_argument('--slow', default='9:1', help='run, case fill: PSPRECOMP_GE_SLOW that makes the game reach about 90 of 120')
    p.add_argument('--window', default='960x544', help='run, case 2x: the window size')
    p.add_argument('--base', help='run, case off: the work folder of the base build')
    p.add_argument('--work', required=True)
    p.add_argument('--out', default=tempfile.mkdtemp(prefix='fg_check_', dir='/var/tmp'))
    p.add_argument('--scale', type=float, default=1)
    p.add_argument('--wide', action='store_true', help='widescreen on, in a 21:9 window')
    p.add_argument('--mode', help='fast_start.py mode (2v2, ffa4, ...); default: the 1v1')
    p.add_argument('--script')
    p.add_argument('--tries', type=int, default=10, help='runs of each kind to get two of the same fight')
    p.add_argument('--fps', type=int, default=60)
    p.add_argument('--timeout', type=int, default=300)
    p.add_argument('--env', action='append', default=[], metavar='K=V')
    p.add_argument('--hudfeed', choices=['all', 'part'], help='run, case hudsame / 2x: a fault the check must catch: the whole HUD, or only the '
                   "player's BRV number, goes through the engine")
    a = p.parse_args()
    before = crashes(a)
    if a.hudfeed:   # rectangle on the PSP's 480 x 272 screen, rows from the bottom (psp_fg.cpp)
        a.env.append('PSPRECOMP_FG_TEST_HUDFEED=' + {'all': '1', 'part': '60,32,140,77'}[a.hudfeed])
    a.out = os.path.abspath(a.out)
    os.environ.update(BT_RENDER_SCALE='%g' % a.scale, BT_WIDESCREEN='1' if a.wide else '0',
                      BT_WINDOW=os.environ.get('BT_WINDOW', '1280x544' if a.wide else '960x544'))
    os.environ.pop('BT_GPU', None)
    print('out:', a.out)
    rc = run(a) if a.check == 'run' else hud(a)
    new = sorted(crashes(a) - before)
    for f in new:
        print('FAIL: a run left a crash file:', f)
    return 1 if new else rc


if __name__ == '__main__':
    sys.exit(main())
