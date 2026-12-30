#!/usr/bin/env python3
"""Automated battle tests: boot the game headless, get to a Quick Battle (Squall vs a CPU fighter), play a
scripted pad input in game time, quit, and compare the same script at several frame rates.

The fight is reached by replaying a recorded pad walk inside the game (--direct, the default: ~30 s). The old
picture-by-picture menu walk (~100 s) is off unless asked for with --menu-walk or BT_MENU_WALK=1; use it only when
really needed (recording a walk for another character or stage, a runtime without direct_battle.cpp).

  battle_test.py run     --work DIR --script FILE [--fps 120] [--out DIR] [--char Squall] [--timeout 240]
  battle_test.py compare --work DIR --script FILE [--rates 30,120] [--out DIR]
  battle_test.py actions --work DIR --actions 2422,2423,... | --all [--rates 30,120] [--gap 4500] [--who 0] [--hold TRIANGLE --stick 'x,y;x,y']
                                            start each action by id (no button presses, whatever the setup) and compare
                                            how it moves at each rate; --all lists the fighter's actions first
  battle_test.py analyze LOG30 LOG120       (compare two finished logs)

What it needs: a work folder with a save (the Quick Battle has to be unlocked, `ms0/PSP/SAVEDATA/*GameData00`), the
runtime built with the test driver (games/dissidia/runtime/framerate.cpp), Xvfb and python3 with Pillow (for the menu
checks). The game runs on its own virtual X display (a GPU is used when the box has one; nothing appears on a real
screen), with its own settings file (--fps, no fullscreen, no HD textures) and a private copy of the work folder's
memory stick, so the user's settings and saves are never touched.

The menu trip is the one in docs/testing.md: title (CROSS), save list (CROSS), main menu (DOWN, CROSS, CROSS),
Player Select (cursor to the character, CROSS, YES), CPU Select (CROSS, YES), battle setup (CROSS = Enter Battle), then
CROSS on the loading / opponent info pages until the runtime logs "[TEST] battle started". Each press waits for the
picture to change and settle, so a slow load does not eat a press.

A test script (see framerate.cpp 'Test driver') is a list of `<game ms> set|tap|analog|mark|quit ...` lines; times count
from the first update of the fight, in game time, so they mean the same at every frame rate.

`compare` runs the script at each rate and lines the runs up by game time: for every fighter and spawned object it
compares where it was at the same game moments, and reports the largest horizontal-distance difference and the first
moment the paths part. Rates that disagree by more than --tolerance metres fail (exit 1)."""
import argparse
import math
import os
import random
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

BTN = {'select': 0x1, 'start': 0x8, 'up': 0x10, 'right': 0x20, 'down': 0x40, 'left': 0x80, 'l': 0x100, 'r': 0x200,
       'triangle': 0x1000, 'circle': 0x2000, 'cross': 0x4000, 'square': 0x8000}
HERE = os.path.dirname(os.path.abspath(__file__))

# Player Select grid: (row, column) of each character with the cursor starting on (0, 0); read off the screen
GRID = {'lightning': (0, 0), 'vaan': (0, 1), 'bartz': (1, 2), 'squall': (1, 5), 'kain': (0, 4), 'terra': (1, 3), 'jecht': (2, 7)}   # (down presses, right presses; negative = left)
CHAR_ID = {'lightning': 31, 'bartz': 9, 'squall': 15, 'kain': 24, 'terra': 11, 'jecht': 20}      # the game's charId (the fighter the tests drive; the other one is the dummy)


# stage id ([STAGESEL] "loaded stage id") -> index in the round dialog's stage list (the setup screen's round block
# byte; 0 = Random). Ids 2, 11, 13, 14 and the Omega entries (list 19+) have no verified index: use stage_index.
STAGE_INDEX = {0: 1, 1: 2, 3: 3, 4: 4, 5: 5, 6: 6, 7: 7, 8: 8, 9: 9, 10: 10, 12: 11, 15: 12, 16: 13, 17: 14, 21: 15, 20: 16, 18: 17, 19: 18}


def fast_boot_env(cpu=31, stage=None, rules=None, judge=None, strength=None, stage_index=None, party_save=False):
    """the runtime env of the menu-free start (PSPRECOMP_TEST_FAST_BOOT, docs/testing.md "Fast start"): the player is PSPRECOMP_TEST_PLAYER_CHAR,
    the foe charId cpu, stage = the stage id ([STAGESEL] "loaded stage id"; default 12 as the recorded walk; -1 random) or stage_index = the round
    dialog's list index, rules / judgement indexes and CPU strength 1-9 (None: as the setup screen builds them); party_save: Party A = the save's own
    Party A (up to five members, what Party Select > Party A gives) instead of the player's one fighter."""
    if stage_index is None:
        stage = 12 if stage is None else stage
        if stage != -1 and stage not in STAGE_INDEX:
            raise ValueError('stage id %d has no known list index (known: %s); pass a list index instead' % (stage, sorted(STAGE_INDEX)))
        stage_index = 0 if stage == -1 else STAGE_INDEX[stage]
    env = {'PSPRECOMP_TEST_FAST_BOOT': '1', 'PSPRECOMP_TAGTEAM_SPLOBBY_OFF': '1', 'PSPRECOMP_TEST_FB_CPU': str(cpu),
           'PSPRECOMP_TEST_FB_STAGE': str(stage_index)}
    if party_save:
        env['PSPRECOMP_TEST_FB_PARTY_SAVE'] = '1'
    for k, v in (('RULES', rules), ('JUDGE', judge), ('STRENGTH', strength)):
        if v is not None:
            env['PSPRECOMP_TEST_FB_' + k] = str(v)
    return env


def watched():
    """Command prefix for a game copy (with start_new_session): ends its process group when this runner dies, also by SIGTERM / SIGKILL, where no finally runs: games left over slowed every later check."""
    return ['bash', '-c', '(tail --pid="$0" -f /dev/null; kill -TERM -- -$$) & exec "$@"', str(os.getpid())]


class Game:
    def __init__(self, work, fps, out, display, port, script=None, extra_env=None, record=None):
        self.work, self.fps, self.out, self.display, self.port = work, fps, out, display, port
        self.log = os.path.join(out, 'run_%d.log' % fps)
        self.script, self.extra_env, self.record = script, extra_env or {}, record
        self.proc = None
        self.go_file = os.path.join(out, 'go_%d' % fps)
        self.pos = 0
        self.n = 0
        self.window, self.render_scale, self.widescreen = os.environ.get('BT_WINDOW', '480x272'), float(os.environ.get('BT_RENDER_SCALE', '1')), int(os.environ.get('BT_WIDESCREEN', '0'))   # a visual test can ask for a bigger window / widescreen (BT_WINDOW=1088x272 BT_WIDESCREEN=1)

    def start(self):
        ms0 = os.path.join(self.out, 'ms0_%d' % self.fps)
        if os.path.exists(ms0):
            shutil.rmtree(ms0)
        src = os.path.abspath(os.environ.get('BT_MS0') or os.path.join(self.work, 'ms0'))   # BT_MS0=<dir>: another memory stick (a save data dir) instead of the work folder's
        shutil.copytree(src, ms0, ignore=shutil.ignore_patterns('cloud', 'cloud.ini', 'cloud*.json'))   # (never a cloud config in a test copy)
        ini = os.path.join(self.out, 'settings_%d.ini' % self.fps)
        with open(ini, 'w') as f:
            f.write('display=%s\nfps=%d\nrender_scale=%g\nwidescreen=%d\nvoice=%s\ncheck_updates=0\nquality=low\nhd_textures=%d\nnet_mode=%s\n' % (
                os.environ.get('BT_DISPLAY_MODE', 'window'),   # BT_DISPLAY_MODE=fullscreen: a real-display test the way players run (VRR, pacing)
                self.fps, self.render_scale, self.widescreen,
                os.environ.get('BT_VOICE', 'en'),              # BT_VOICE=jp: the Japanese voices (needs voice_jp/ next to the run's ms0, i.e. in --out)
                1 if os.environ.get('PSPRECOMP_TEXPACK') or os.environ.get('BT_HD_TEXTURES') == '1' else 0,   # BT_HD_TEXTURES=1: the installed packs
                os.environ.get('PSPRECOMP_ADHOC_MODE') or 'lan'))   # the game's own default is Internet: a test must not show up on the live party server
            for line in filter(None, os.environ.get('BT_SETTINGS_EXTRA', '').split(';')):   # e.g. "texture_pack=red-pack;texture_pack_at=3000"
                f.write(line.strip() + '\n')
        env = dict(os.environ, DISPLAY=self.display, PSPRECOMP_SETTINGS=ini, PSPRECOMP_MS0=ms0, PSPRECOMP_FIGHTER_LOG='1',
                   PSPRECOMP_DEBUG_PORT=str(self.port), PSPRECOMP_SAVEDATA_AUTO='0', PSPRECOMP_TEST_FREEZE_CPU='1')
        if not os.environ.get('BT_ALLOW_SAVE'):   # tests never write save data (utility writes / deletes, save manager, cloud are blocked in the runtime)
            env['PSPRECOMP_NO_SAVE'] = '1'; env['PSPRECOMP_CLOUD'] = '0'
        env.pop('PSPRECOMP_FPS', None)
        env.setdefault('PSPRECOMP_DYNAMIC_RES', '0')   # pictures and GPU times at the asked render scale
        env.setdefault('PSPRECOMP_SPECTATE_DEBUG', '1')   # automated runs never publish to the production spectator site as real matches (server: debug publisher, unlisted, unrated)
        env.setdefault('PSPRECOMP_ADHOC_SERVER', '127.0.0.1:9')   # nor join the public multiplayer server (24 Dec: single-player runs sat in its player list); a test that needs a server names one
        if gpu_headless():
            env.update(gpu_env())
        env.setdefault('PSPRECOMP_VK_RT', '0'); env.setdefault('PSPRECOMP_VK_RT_REFL', '0')   # on by default in the game; a test asks for it (builds before 23 Dec crash with both at 0)
        env.setdefault('PSPRECOMP_TEST_NO_AI', '1')   # the CPU brain never ticks: the dummy does not attack (BT_NO_FREEZE=1 lets it act)
        if os.environ.get('BT_NO_FREEZE'):
            env['PSPRECOMP_TEST_NO_AI'] = '0'      # let the CPU fighter act (the dummy is the default)
            env['PSPRECOMP_TEST_FREEZE_CPU'] = '0'
        if os.environ.get('BT_NO_AI_ONLY'):        # the CPU brains do not think but the CPU fighters are not frozen (they react to hits, fly when launched)
            env['PSPRECOMP_TEST_NO_AI'] = '1'
            env['PSPRECOMP_TEST_FREEZE_CPU'] = '0'
        for old in (self.go_file, self.log):       # (an earlier run's log in the same folder says the game is up already)
            if os.path.exists(old):
                os.remove(old)
        env['PSPRECOMP_TEST_GO'] = self.go_file
        if self.script:
            env['PSPRECOMP_TEST_SCRIPT'] = self.script
        if self.record:
            env['PSPRECOMP_INPUT_RECORD'] = self.record
        env.update(self.extra_env)
        env.setdefault('PSPRECOMP_RUMBLE', '0')   # the user's controller is on this computer (a check of the vibration sets its own level)
        walk = env.get('PSPRECOMP_TEST_DIRECT_BATTLE')
        if (walk and os.path.abspath(walk) == os.path.abspath(DIRECT_WALK) and os.environ.get('BT_BOOT', 'direct') != 'replay'
                and 'PSPRECOMP_TEST_FAST_BOOT' not in env):
            # the default recorded walk (Squall vs Lightning, stage 12) is replaced by the menu-free start with the same match-up (BT_BOOT=replay: the walk)
            for k, v in fast_boot_env().items():
                env.setdefault(k, v)
        hidden = []
        if env.get('PSPRECOMP_RENDERER') == 'vulkan':
            open(os.path.join(self.out, 'wants_vulkan'), 'w').close()   # tagteam_test.py: OpenGL in this run's log is a failure
            if gpu_headless() and shutil.which('gamescope'):   # SDL's offscreen driver has no Vulkan (the game fell back to OpenGL)
                env['SDL_VIDEODRIVER'] = 'x11'
                hidden = ['gamescope', '--backend', 'headless', '-r', '1000', '--']
        self.proc = subprocess.Popen(watched() + hidden + [
                                      os.path.join(HERE, 'run.sh'), self.work, '--window', self.window, '--log', self.log], env=env,
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

    def touch_go(self):
        open(self.go_file, 'w').close()

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def stop(self):
        if self.proc and self.alive():
            try:
                os.killpg(self.proc.pid, signal.SIGTERM)
            except OSError:
                pass
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                os.killpg(self.proc.pid, signal.SIGKILL)

    def cmd(self, line):
        with socket.create_connection(('127.0.0.1', self.port), timeout=15) as s:
            s.sendall(line.encode() + b'\n')
            return s.makefile('rb').readline().decode(errors='replace').strip()

    def press(self, *names, ms=120):
        mask = 0
        for n in names:
            mask |= BTN[n]
        self.cmd('B %X %d' % (mask, ms))

    def shot(self):
        from PIL import Image
        self.n += 1
        p = os.path.join(self.out, 'shot_%d.tga' % (self.n % 3))
        for _ in range(3):   # (ERR timeout on a slow host: the file is an older picture, or half written)
            if self.cmd('S ' + p).startswith('OK'):
                break
        else:
            raise RuntimeError('no screenshot: the game answered no S command')
        return Image.open(p).convert('RGB')

    def lines(self):
        try:
            with open(self.log, 'rb') as f:
                f.seek(self.pos)
                data = f.read()
        except OSError:
            return []
        cut = data.rfind(b'\n') + 1
        self.pos += cut
        return data[:cut].decode(errors='replace').splitlines()

    def wait_log(self, pattern, timeout):
        end = time.time() + timeout
        rx = re.compile(pattern)
        while time.time() < end:
            if not self.alive():
                raise RuntimeError('the game exited')
            for l in self.lines():
                if rx.search(l):
                    return l
            time.sleep(0.25)
        raise RuntimeError('timeout waiting for /%s/' % pattern)

    def settle(self, timeout=12, quiet=0.5):
        """wait until the picture stops changing (two shots `quiet` s apart are the same); one flat colour is a fade between two screens, not a settled one"""
        end = time.time() + timeout
        prev = None
        while time.time() < end:
            cur = self.shot().resize((60, 34)).tobytes()
            if prev is not None and max(cur) - min(cur) > 8 and sum(abs(a - b) for a, b in zip(cur, prev)) < 600:
                return
            prev = cur
            time.sleep(quiet)

    def step(self, *names, wait=0.3, settle=True):
        self.press(*names, ms=110)
        time.sleep(0.12 if settle else 0.22)   # a cursor move needs a release gap or the game merges / drops the next one
        if settle:
            self.settle(quiet=wait)


_HELD = []   # lock files kept open for the life of the process: parallel runs (tagteam_test.py --jobs) never pick the same display / port


def _claim(path):
    import fcntl
    f = open(path, 'w')
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        return False
    _HELD.append(f)
    import atexit
    atexit.register(lambda p=path: os.path.exists(p) and os.unlink(p))
    return True


def free_display():
    for n in range(90, 300):
        if not os.path.exists('/tmp/.X11-unix/X%d' % n) and not os.path.exists('/tmp/.X%d-lock' % n) and _claim('/tmp/bt_display_%d.lock' % n):
            return n
    raise RuntimeError('no free X display')


class _NoProc:
    def terminate(self):
        pass


NVIDIA_EGL = '/usr/share/glvnd/egl_vendor.d/10_nvidia.json'


def _default_egl():
    """NVIDIA's EGL when its driver answers, else Mesa's (a driver / library mismatch after an update kills NVIDIA EGL; full_regression.sh does the same)."""
    try:
        if subprocess.run(['nvidia-smi', '-L'], capture_output=True, timeout=10).returncode == 0:
            return NVIDIA_EGL
    except (OSError, subprocess.SubprocessError):
        pass
    return '/usr/share/glvnd/egl_vendor.d/50_mesa.json'


def gpu_headless():
    """BT_GPU=1: render on the NVIDIA GPU with no X server (SDL's offscreen video driver makes an EGL context; Xvfb only has
    llvmpipe). BT_GPU=auto: when the NVIDIA EGL vendor file is there."""
    v = os.environ.get('BT_GPU', '0')
    return v == '1' or (v == 'auto' and os.path.exists(NVIDIA_EGL))


def gpu_env():
    return {'SDL_VIDEODRIVER': 'offscreen', '__EGL_VENDOR_LIBRARY_FILENAMES': os.environ.get('BT_EGL_VENDOR', _default_egl())}


def start_xvfb():
    if gpu_headless():                         # no display at all: the game renders offscreen on the GPU
        return _NoProc(), ':gpu-offscreen'
    if os.environ.get('BT_DISPLAY'):           # no Xvfb on this machine: use an existing X display (the 480x272 test windows show on it)
        return _NoProc(), os.environ['BT_DISPLAY']
    n = free_display()
    # started through a randomly named symlink: other sessions clean up with `pkill Xvfb` and killed this display mid-run (the game then spins in
    # unrecompiled code logging GBs); a random process name is not matched
    link_dir = tempfile.mkdtemp(prefix='bt_x_')
    link = os.path.join(link_dir, 'x%08x' % random.getrandbits(32))
    os.symlink(shutil.which('Xvfb'), link)
    # setpriv --pdeathsig: the kernel stops the display when this runner dies, also on SIGKILL (no finally / atexit runs then)
    p = subprocess.Popen(['setpriv', '--pdeathsig', 'TERM', link, ':%d' % n, '-screen', '0', '1280x720x24', '-nolisten', 'tcp', '-ac', '+extension', 'GLX'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    for _ in range(50):
        if os.path.exists('/tmp/.X11-unix/X%d' % n):
            break
        time.sleep(0.1)
    return p, ':%d' % n


def free_port():
    for _ in range(200):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            p = s.getsockname()[1]
        if _claim('/tmp/bt_port_%d.lock' % p):   # (two parallel processes can be given the same ephemeral port: the lock decides)
            return p
    raise RuntimeError('no free port')


def hud_dark(im):
    """how many of the fight HUD's dark probes are dark (>= 3: the HUD is up). The two gauge segments at x 120 / 360 count double: the
    outer probes at x 30 / 450 sit next to the character portraits, which some settings (the RP6 with the player's own settings) draw bright."""
    w = im.size[0]
    best = 0
    # a wide picture (widescreen): the HUD centred in the middle 480 px, or (Spread HUD) its halves at the left / right edges
    for off_l, off_r in {(0, 0), ((w - 480) // 2, (w - 480) // 2), (0, w - 480)}:
        d = [sum(im.getpixel((x + (off_l if x < 240 else off_r), 262))) < 330 for x in (120, 360, 30, 450)]
        best = max(best, 4 if d[0] and d[1] else sum(d))
    return best


def walk_direct(g, ff_menus=4):
    """boot -> battle with no menu walk: the runtime replays a recorded pad sequence by poll number (PSPRECOMP_TEST_DIRECT_BATTLE,
    games/dissidia/runtime/direct_battle.cpp), so nothing here depends on screenshots until the fight's HUD is up."""
    g.wait_log(r'Debug socket listening', 60)
    if ff_menus != 0:
        g.cmd('FF 120000 %d' % max(ff_menus, 0))
    fin = g.wait_log(r'\[DIRECT\] replay finished', 240)
    if 'fast boot: the battle runs' in fin and os.environ.get('BT_HUD_PROBE') != '1':
        # the fast start logs this line when the battle scene's fight phase (bs+0x48) reaches 3, after the intro
        # (docs/battle-engine/scene.md "Fight phases"): the HUD is up, so the screenshot probes only add time.
        # BT_HUD_PROBE=1 keeps them.
        g.touch_go()
        g.wait_log(r'\[TEST\] battle started', 90)
        g.cmd('FF 0')
        return
    if os.environ.get('BT_NOPROBE'):                   # test aid: no HUD probing (its screenshots collide with the runtime's own PSPRECOMP_TAGTEAM_AGESHOTS captures in the intro)
        g.touch_go()
        g.wait_log(r'\[TEST\] battle started', 90)
        g.cmd('FF 0')
        return
    seen = 0
    for _ in range(90):
        if not g.alive():
            raise RuntimeError('the game exited')
        time.sleep(0.5)
        im = g.shot()
        if im.size != (480, 272):                      # PSPRECOMP_SHOT_FULL / widescreen: the probes are in 480x272 picture coordinates
            im = im.resize((480, 272))
        dark = hud_dark(im)
        seen = seen + 1 if dark >= 3 else 0
        if dark < 3 and _ % 4 == 3:
            g.press('cross')                           # a slow load (real GPU, ray tracing) can leave the replay's last presses on the loading / VS ("Next") page
        if seen >= 2:
            g.touch_go()
            g.wait_log(r'\[TEST\] battle started', 90)
            g.cmd('FF 0')
            return
    raise RuntimeError('the battle never started (direct)')


DIRECT_WALK = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tests', 'replays', 'quick_battle_walk.txt')
MENU_WALK_OFF = ('the picture-by-picture menu walk is off: it takes ~100 s to reach the fight (and needs the HUD probes to match). '
                 'Use the recorded walk instead (battle_test.py run/compare/actions/scan do by default; --direct FILE for another recording). '
                 'Only when it is really needed (recording a walk for another character or stage, a runtime without direct_battle.cpp, '
                 'a tool with no --direct): BT_MENU_WALK=1 or battle_test.py --menu-walk. docs/testing.md "Skipping the menu walk".')


def direct_walk(a):
    """the recorded walk a run replays (None = the menu walk, only with --menu-walk / BT_MENU_WALK=1)"""
    if getattr(a, 'menu_walk', False) or (os.environ.get('BT_MENU_WALK') and not getattr(a, 'direct', None)):
        os.environ['BT_MENU_WALK'] = '1'
        return None
    if not getattr(a, 'direct', None) and getattr(a, 'stage', 12) != 12:
        print('[battle_test] note: the default recorded walk is stage 12; --stage %d needs a walk recorded for it (--direct FILE) '
              'or --menu-walk' % a.stage, file=sys.stderr)
    return getattr(a, 'direct', None) or DIRECT_WALK


def remote_boot_env(a):
    """env for the tools that start the game on another machine (deck_battle.py, android_battle.py): the menu-free fast start (+ no saves) unless a.boot is
    'menu' / 'walk'; the match-up is a.char vs a.cpu on stage id a.stage (0 / None: the walk's 12). BT_BOOT=replay in the environment = the old walk."""
    if getattr(a, 'boot', 'fast') != 'fast' or os.environ.get('BT_BOOT') == 'replay':
        return {}
    env = {'PSPRECOMP_NO_SAVE': '1', 'PSPRECOMP_SPECTATE_DEBUG': '1', 'PSPRECOMP_CLOUD': '0'}
    cpu = str(getattr(a, 'cpu', None) or 'lightning').lower()
    env.update(fast_boot_env(cpu=int(cpu) if cpu.isdigit() else CHAR_ID[cpu], stage=getattr(a, 'stage', None) or 12))
    return env


def walk_menus(g, char, tries=14, stage=12, ff_menus=0):
    """boot -> battle. Raises when a stage does not come up. Slow (~100 s): off unless BT_MENU_WALK=1 (see MENU_WALK_OFF)."""
    if not os.environ.get('BT_MENU_WALK'):
        raise RuntimeError(MENU_WALK_OFF)
    t_start = time.time()
    lap = lambda what: print('[battle_test]   +%5.1f s %s' % (time.time() - t_start, what), file=sys.stderr) if os.environ.get('BT_TRACE') else None
    g.wait_log(r'Debug socket listening', 60)
    if ff_menus != 0:
        g.cmd('FF 120000 %d' % max(ff_menus, 0))       # the menu trip at ff_menus x real time (-1: as fast as frames render)
    # title: CROSS until the save list opens
    end = time.time() + 120
    while time.time() < end:
        g.press('cross')
        time.sleep(0.5)
        if any('list dialog opened' in l or 'complete: mode=4' in l for l in g.lines()):
            break
    else:
        raise RuntimeError('the save list never opened')
    lap('title done')
    time.sleep(0.4)
    g.press('cross')                                   # the save list
    g.wait_log(r'sceUtilitySavedata complete: mode=4 result=0x0+\b', 40)
    time.sleep(2.0)
    g.settle(20)
    lap('save loaded')
    g.step('down', wait=0.6)                                     # Story Mode -> Battle Mode
    g.step('cross')
    g.step('cross')                                    # Quick Battle (1-on-1) -> Player Select
    time.sleep(1.0)
    lap('player select')
    if os.environ.get('BT_PS_SHOT'):                   # debugging: the Player Select grid (where is a character?)
        time.sleep(3.0); g.shot().save(os.environ['BT_PS_SHOT'])
    if os.environ.get('BT_GRID'):                      # BT_GRID=down,right overrides the character's cursor steps (a character not in GRID)
        GRID[char.lower()] = tuple(int(x) for x in os.environ['BT_GRID'].split(','))
    row, col = GRID[char.lower()]
    for _ in range(row):
        g.step('down', settle=False)
    for _ in range(abs(col)):
        g.step('right' if col > 0 else 'left', settle=False)
    g.step('cross')
    g.step('cross')                                    # YES
    lap('char chosen')
    for _ in range(int(os.environ.get('BT_CPU_RIGHT', '0'))):   # another opponent: cursor steps right from Lightning (1 = Vaan)
        g.step('right', settle=False)
    g.step('cross')                                    # CPU Select: Lightning
    g.step('cross')                                    # YES
    time.sleep(2.0)
    g.settle(10)
    if os.environ.get('BT_SHOT_SETUP'):
        g.shot().save(os.path.join(g.out, 'setup.png'))      # the battle setup page (rules, stage)
    if stage:                                          # battle setup: STAGE row, entry `stage` of 20 (1 = Random), back to Enter Battle
        g.step('down', settle=False)
        for _ in range(stage - 1):
            g.step('right', settle=False)
        if os.environ.get('BT_SETUP_SHOT'):                # debugging: what the battle setup page shows before Enter Battle
            time.sleep(0.5)
            g.shot().save(os.environ['BT_SETUP_SHOT'])
        g.step('up', settle=False)
    lap('setup done')
    g.press('cross')                                   # Enter Battle
    # loading / opponent pages: CROSS ("Next") until the fight's HUD (dark gauge bar along the bottom) is on screen
    seen = 0
    for _ in range(tries * 6):
        if not g.alive():
            raise RuntimeError('the game exited')
        time.sleep(1.0)
        im = g.shot()
        dark = hud_dark(im)
        seen = seen + 1 if dark >= 3 else 0
        if seen >= 2:
            g.touch_go()                   # the runtime starts its game clock now
            for _ in range(10):                            # (a fade can look like the HUD: if the fight is not up yet, press on)
                try:
                    g.wait_log(r'\[TEST\] battle started', 8)
                    g.cmd('FF 0')
                    return
                except RuntimeError as e:
                    if not g.alive():
                        raise
                    g.press('cross')
            raise RuntimeError('the battle never started')
        if seen == 0:
            g.press('cross')
    raise RuntimeError('the battle never started')


def idle_script(out):
    """a test script that does nothing: the runtime's test driver (and with it '[TEST] battle started', which every walk
    waits for) only runs with PSPRECOMP_TEST_SCRIPT set, so a run with only --shots needs one"""
    p = os.path.join(os.path.abspath(out), 'idle_script.txt')
    with open(p, 'w') as f:
        f.write('0 mark idle\n')
    return p


def run(a, fps=None):
    fps = fps or a.fps
    os.makedirs(a.out, exist_ok=True)
    direct = direct_walk(a)
    xp, disp = start_xvfb()
    g = Game(os.path.abspath(a.work), fps, a.out, disp, free_port(), script=os.path.abspath(a.script) if a.script else idle_script(a.out),
             record=os.path.abspath(a.record) if getattr(a, 'record', None) else None,
             extra_env=dict(({'PSPRECOMP_TEST_PLAYER_CHAR': str(CHAR_ID[a.char.lower()])} if a.char.lower() in CHAR_ID else {}),
                            **dict(({'PSPRECOMP_TEST_DIRECT_BATTLE': os.path.abspath(direct)} if direct else {}), **(getattr(a, 'env', None) or {}))))
    try:
        g.start()
        t0 = time.time()
        if direct:
            walk_direct(g, ff_menus=4 if getattr(a, 'ff_menus', None) is None else a.ff_menus)
        else:
            walk_menus(g, a.char, stage=getattr(a, 'stage', 12), ff_menus=getattr(a, 'ff_menus', None) or 0)
        print('[battle_test] %d fps: in battle after %.0f s' % (fps, time.time() - t0), file=sys.stderr)
        if getattr(a, 'watch', None):                  # arm the runtime's memory-write watch (debug socket M) `watch_after` s after the clock starts
            time.sleep(a.watch_after)
            g.cmd('M ' + a.watch)
        if getattr(a, 'shots', None):                   # --shots 2,6,12: save a screenshot that many seconds after the fight starts, then quit
            t_start = time.time()
            for sec in [float(x) for x in a.shots.split(',') if x.strip()]:
                time.sleep(max(0.0, t_start + sec - time.time()))
                g.cmd(('V ' if os.environ.get('BT_WINDOW_SHOT') else 'S ') + os.path.join(os.path.abspath(a.out), 'battle_%s_%03d.tga' % (os.environ.get('PSPRECOMP_RENDERER', 'gl'), int(sec))))   # BT_WINDOW_SHOT=1: the whole window with the post passes (AA, sharpen, grade), not the 480x272 render target
            return g.log
        if a.script:
            end = time.time() + a.timeout
            ff, last_ff = getattr(a, 'ff', False), 0
            while g.alive() and time.time() < end:
                if ff and time.time() - last_ff > 60:   # fast-forward (as fast as frames render) for the script, renewed before the cap
                    try:
                        g.cmd('FF 120000')
                    except OSError:
                        pass
                    last_ff = time.time()
                time.sleep(0.5)
            if g.alive():
                raise RuntimeError('the script did not finish (no quit) within %d s' % a.timeout)
        else:
            input('in battle (virtual display %s, debug port %d); Enter to quit ' % (disp, g.port))
        return g.log
    finally:
        g.stop()
        xp.terminate()


# ---- per-action tests ------------------------------------------------------------------------------------------------

def list_actions(a, who):
    """run a short battle and return [(action id, script id)] of fighter slot `who` (0 = the player)"""
    path = os.path.join(a.out, 'list.txt')
    with open(path, 'w') as f:
        f.write('2000 action -1 %d\n3000 quit\n' % who)
    a2 = argparse.Namespace(**vars(a))
    a2.script, a2.fps = path, 30
    a2.out = os.path.join(a.out, 'list')
    log = run(a2)
    acts, take = [], False
    for l in open(log, errors='replace'):
        if '[TEST] plya actor' in l:
            take = not acts
        m = re.search(r'\[TEST\] plya action (\d+) script (-?\d+)', l)
        if m and take:
            acts.append((int(m[1]), int(m[2])))
    return acts


def action_windows(path):
    """[(action id, gt, fighter address)] from the [TEST] action lines, and the fighter tracks {addr: [(gt, x, z, scr)]}"""
    wins, tracks = [], {}
    for l in open(path, errors='replace'):
        m = re.match(r'\[TEST\] gt=(\d+) action (-?\d+) on ([0-9A-F]{8}) .*: (started|NOT started|no such record)', l)
        if m:
            wins.append((int(m[2]), int(m[1]), m[3], m[4]))
        elif l.startswith('[FIGHTER]'):
            m = re.search(r'gt=(\S+) t=\d+ ([0-9A-F]{8}) scr=(\d+) (?:cur=(-?\d+) )?.*?pos=(\S+),(\S+) y=', l)
            if m:
                tracks.setdefault(m[2], []).append((float(m[1]), float(m[5]), float(m[6]), int(m[4]) if m[4] else int(m[3])))
    return wins, tracks


def measure(track, t0, t1):
    """what the fighter did in game time [t0, t1): the scripts in order with their length (ms), and, for the FIRST script
    (the move itself; what follows is recovery and walking), the distance covered (m) and the peak speed (m/s over 200 ms)"""
    seg = [r for r in track if t0 <= r[0] < t1]
    if len(seg) < 3:
        return None
    scripts, last = [], None
    for r in seg:
        if r[3] != last:
            scripts.append([r[3], r[0], r[0]])
            last = r[3]
        scripts[-1][2] = r[0]
    scripts = [x for x in scripts if x[0] not in (65535, -1)]
    if not scripts:
        return None
    first = [r for r in seg if scripts[0][1] <= r[0] <= scripts[0][2]]
    dist = sum(math.hypot(v[1] - u[1], v[2] - u[2]) for u, v in zip(first, first[1:]))
    peak = 0.0
    for i, u in enumerate(first):
        for v in first[i + 1:]:
            if v[0] - u[0] >= 200:
                peak = max(peak, math.hypot(v[1] - u[1], v[2] - u[2]) / ((v[0] - u[0]) / 1000.0))
                break
    return [(x[0], x[2] - x[1]) for x in scripts], dist, peak


def actions_compare(a):
    rates = [int(x) for x in a.rates.split(',')]
    if a.all:
        acts = list_actions(a, a.who)
        print('%d actions' % len(acts), file=sys.stderr)
        ids = [i for i, _ in acts]
        scr_of = dict(acts)
    else:
        ids = [int(x) for x in a.actions.split(',')]
        scr_of = {}
    path = os.path.join(a.out, 'actions.txt')
    with open(path, 'w') as f:
        t = 3000
        sticks = a.stick.split(';')                     # one stick position per action in turn: '128,0;255,128'
        for k, i in enumerate(ids):
            f.write('%d action %d %d\n' % (t, i, a.who))
            if a.hold:                                  # keep the button (and stick) down, as a player holding the move on
                f.write('%d set %s %s\n' % (t + 40, a.hold, sticks[k % len(sticks)].replace(',', ' ')))
                f.write('%d set - 128 128\n' % (t + 40 + a.hold_ms))
            t += a.gap
        f.write('%d quit\n' % (t + 1000))
    a.script = path
    a.timeout = max(a.timeout, int(len(ids) * a.gap / 1000 * 6) + 120)
    logs = {}
    for r in rates:
        a.fps = r
        logs[r] = run(a, r)
    data = {r: action_windows(logs[r]) for r in rates}
    bad = 0
    print('%-7s %-7s %-6s  %s' % ('action', 'script', 'rate', 'result'))
    for k, i in enumerate(ids):
        rows = {}
        for r in rates:
            wins, tracks = data[r]
            w = [x for x in wins if x[0] == i][:]
            same = [x for x in ids[:k] if x == i]       # the same action listed again: take its n-th run
            w = w[len(same):] if len(w) > len(same) else []
            if not w:
                rows[r] = 'missing'
                continue
            _, gt, addr, state = w[0]
            if state != 'started':
                rows[r] = state
                continue
            m = measure(tracks.get(addr, []), gt, gt + a.gap)
            rows[r] = m if m else 'no data'
        base = rows[rates[0]]
        line_bad = False
        for r in rates:
            v = rows[r]
            if isinstance(v, str):
                print('%-7d %-7s %-6d  %s' % (i, scr_of.get(i, ''), r, v))
                line_bad = line_bad or r == rates[0] and False
                continue
            sc, dist, peak = v
            note = ''
            if isinstance(base, tuple) and r != rates[0]:
                b = base
                first = lambda m: m[0][0][1] if m[0] else 0
                if b[2] > 0.5 and peak > b[2] * a.speed_tol:
                    note += ' PEAK SPEED x%.2f' % (peak / b[2]); line_bad = True
                if b[1] > 0.5 and not (1 / a.dist_tol <= dist / b[1] <= a.dist_tol):
                    note += ' DISTANCE x%.2f' % (dist / b[1]); line_bad = True
                if b[0] and sc and b[0][0][0] == sc[0][0] and b[0][0][1] > 300 and abs(sc[0][1] - b[0][0][1]) > 0.25 * b[0][0][1] + 120:
                    note += ' DURATION %d vs %d ms' % (sc[0][1], b[0][0][1]); line_bad = True
            print('%-7d %-7s %-6d  scripts %s  moved %.2f m  peak %.2f m/s%s' % (
                i, scr_of.get(i, ''), r, ','.join('%d(%d)' % s for s in sc[:4]), dist, peak, note))
        bad += line_bad
    print('%d of %d actions differ between %s fps' % (bad, len(ids), '/'.join(map(str, rates))))
    return 1 if bad else 0


# ---- analysis -------------------------------------------------------------------------------------------------------

def parse_log(path):
    """{actor: [(gt, x, z, scr)]} from the [FIGHTER] and [MOTION] lines"""
    tracks = {}
    for l in open(path, errors='replace'):
        if l.startswith('[FIGHTER]'):
            m = re.search(r'gt=(\S+) t=\d+ ([0-9A-F]{8}) scr=(\d+) (?:cur=(-?\d+) )?.*?pos=(\S+),(\S+) y=(\S+)', l)
            if m:
                tracks.setdefault('fighter ' + m[2], []).append((float(m[1]), float(m[5]), float(m[6]), int(m[4]) if m[4] else int(m[3])))
        elif l.startswith('[MOTION]'):
            m = re.search(r'gt=(\S+) pos=(\S+),(\S+),(\S+) t=\d+ ([0-9A-F]{8}) kind=(\d+).*scr=(\d+)', l)
            if m:
                tracks.setdefault('object %s kind %s' % (m[5], m[6]), []).append((float(m[1]), float(m[2]), float(m[4]), int(m[7])))
    return tracks


def at(track, t):
    """position at game time t (linear between samples; None outside the track)"""
    if not track or t < track[0][0] or t > track[-1][0]:
        return None
    lo, hi = 0, len(track) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if track[mid][0] <= t:
            lo = mid
        else:
            hi = mid
    a, b = track[lo], track[hi]
    k = 0 if b[0] == a[0] else (t - a[0]) / (b[0] - a[0])
    return a[1] + k * (b[1] - a[1]), a[2] + k * (b[2] - a[2])


def analyze(logs, tolerance=0.5, quiet=False):
    """compare the same script run at different rates. Returns the worst disagreement (metres)."""
    runs = [(p, parse_log(p)) for p in logs]
    base_p, base = runs[0]
    worst = 0.0
    for p, other in runs[1:]:
        print('== %s vs %s' % (os.path.basename(base_p), os.path.basename(p)))
        # fighters/objects are matched by their rank in first appearance (addresses differ between runs)
        bk = sorted(base, key=lambda k: base[k][0][0])
        ok_ = sorted(other, key=lambda k: other[k][0][0])
        for i, k in enumerate(bk):
            if i >= len(ok_):
                break
            ta, tb = base[k], other[ok_[i]]
            if len(ta) < 5 or len(tb) < 5:
                continue
            t0, t1 = max(ta[0][0], tb[0][0]), min(ta[-1][0], tb[-1][0])
            maxd, first, t = 0.0, None, t0
            while t <= t1:
                pa, pb = at(ta, t), at(tb, t)
                if pa and pb:
                    d = math.hypot(pa[0] - pb[0], pa[1] - pb[1])
                    if d > maxd:
                        maxd = d
                    if first is None and d > tolerance:
                        first = t
                t += 33.3
            # total path length per game second: the rate the thing moves at
            def speed(tr):
                tot = 0.0
                for u, v in zip(tr, tr[1:]):
                    if u[0] >= t0 and v[0] <= t1:
                        tot += math.hypot(v[1] - u[1], v[2] - u[2])
                return tot / max((t1 - t0) / 1000.0, 1e-6)
            sa, sb = speed(ta), speed(tb)
            flag = 'FAIL' if maxd > tolerance else 'ok'
            print('  %-34s -> %-34s max gap %.2f m%s, travelled %.2f vs %.2f m/s  %s' % (
                k, ok_[i], maxd, (' from gt=%.0f' % first) if first is not None else '', sa, sb, flag))
            worst = max(worst, maxd)
    return worst


def compare(a):
    logs = []
    for r in [int(x) for x in a.rates.split(',')]:
        logs.append(run(a, r))
    worst = analyze(logs, a.tolerance)
    print('worst gap %.2f m (tolerance %.2f)' % (worst, a.tolerance))
    return 1 if worst > a.tolerance else 0


# ---- memory scan: find a value that changes per update instead of per game second --------------------------------------

def read_ram(g, lo, hi):
    """RAW reads (64 KB each) of guest memory lo..hi through the debug socket"""
    out = bytearray()
    for a in range(lo, hi, 0x10000):
        with socket.create_connection(('127.0.0.1', g.port), timeout=30) as s:
            s.sendall(('RAW %X %d\n' % (a, min(0x10000, hi - a))).encode())
            buf = b''
            n = min(0x10000, hi - a)
            while len(buf) < n:
                c = s.recv(n - len(buf))
                if not c:
                    break
                buf += c
            out += buf
    return bytes(out)


def game_ms(g):
    """the game clock (ms) of the last [FIGHTER] gt= line of the log"""
    try:
        with open(g.log, 'rb') as f:
            f.seek(0, 2)
            f.seek(max(0, f.tell() - 60000))
            m = re.findall(rb'\[FIGHTER\] gt=(\d+)', f.read())
        return int(m[-1]) if m else -1
    except OSError:
        return -1


def scan_run(a, fps):
    """one battle at `fps`; RAM snapshots at the game times of --at (ms); returns {gt: bytes}"""
    os.makedirs(a.out, exist_ok=True)
    lo, hi = (int(x, 16) for x in a.range.split('-'))
    direct = direct_walk(a)
    xp, disp = start_xvfb()
    g = Game(os.path.abspath(a.work), fps, a.out, disp, free_port(), script=os.path.abspath(a.script) if a.script else None,
             extra_env=dict({'PSPRECOMP_TEST_PLAYER_CHAR': str(CHAR_ID[a.char.lower()])},
                            **({'PSPRECOMP_TEST_DIRECT_BATTLE': os.path.abspath(direct)} if direct else {})))
    snaps = {}
    try:
        g.start()
        if direct:
            walk_direct(g)
        else:
            walk_menus(g, a.char, stage=a.stage)
        for t in [int(x) for x in a.at.split(',')]:
            end = time.time() + a.timeout
            while g.alive() and game_ms(g) < t and time.time() < end:
                time.sleep(0.02)
            snaps[t] = (game_ms(g), read_ram(g, lo, hi))
            print('[scan] %d fps: snapshot at gt=%d' % (fps, snaps[t][0]), file=sys.stderr)
        return snaps, lo
    finally:
        g.stop()
        xp.terminate()


def scan(a):
    import struct, math
    res = {}
    for fps in [int(x) for x in a.rates.split(',')]:
        snaps, lo = scan_run(argparse.Namespace(**dict(vars(a), out=os.path.join(a.out, 'scan_%d' % fps))), fps)
        ts = sorted(snaps)
        (g0, b0), (g1, b1) = snaps[ts[0]], snaps[ts[-1]]
        n = min(len(b0), len(b1)) // 4
        w0, w1 = struct.unpack('<%dI' % n, b0[:n * 4]), struct.unpack('<%dI' % n, b1[:n * 4])
        found = {}
        for i in range(n):
            if w0[i] == w1[i]:
                continue
            f0, f1 = struct.unpack('<ff', struct.pack('<II', w0[i], w1[i]))
            if not (math.isfinite(f0) and math.isfinite(f1)) or abs(f0) > 1e5 or abs(f1) > 1e5 or abs(f0) < 1e-6 and abs(f1) < 1e-6:
                continue
            found[lo + i * 4] = (f0, f1, (f1 - f0) / max(1, g1 - g0) * 1000.0)     # per game second
        res[fps] = found
        print('[scan] %d fps: %d float words changed over %d ms' % (fps, len(found), g1 - g0), file=sys.stderr)
    rates = sorted(res)
    lo_r, hi_r = rates[0], rates[-1]
    print('addr       %s -> %s   per-second change at %d fps | at %d fps | ratio' % ('A', 'B', lo_r, hi_r))
    for ad in sorted(set(res[lo_r]) & set(res[hi_r])):
        d0, d1 = res[lo_r][ad][2], res[hi_r][ad][2]
        if d0 == 0 or d1 == 0:
            continue
        r = d1 / d0
        if abs(d0) > a.min_rate and (r > a.ratio or r < 1 / a.ratio) and r > 0:
            print('%08X  %12.5g -> %-12.5g  %10.4g | %10.4g | x%.2f' % (ad, res[hi_r][ad][0], res[hi_r][ad][1], d0, d1, r))
    return 0


def gauge_drain(a):
    """the assist gauge's idle drain at each rate (runs in parallel): time for the draining bar word (+0x1C of the gauge struct) to
    go from `--from` to 0 must be the same at every rate. PSPRECOMP_GAUGE30=0 in the environment shows the unfixed behaviour."""
    out = a.out
    os.makedirs(out, exist_ok=True)
    script = os.path.join(out, 'noinput.txt')
    with open(script, 'w') as f:
        f.write('%d quit\n' % a.length)
    rates = [int(x) for x in a.rates.split(',')]
    procs = []
    for r in rates:
        env = dict(os.environ, PSPRECOMP_ASSIST_GAUGE='1')
        procs.append(subprocess.Popen([sys.executable, os.path.abspath(__file__), 'run', '--work', a.work, '--script', script, '--fps', str(r),
                                       '--out', os.path.join(out, 'r%d' % r), '--timeout', str(a.timeout)], env=env,
                                      stdout=subprocess.DEVNULL, stderr=open(os.path.join(out, 'r%d.err' % r), 'w')))
    for p in procs:
        p.wait()
    res = {}
    for r in rates:
        vals = []
        try:
            for l in open(os.path.join(out, 'r%d' % r, 'run_%d.log' % r), errors='replace'):
                m = re.match(r'\[GSTRUCT\] gt=(\d+) side=0 step=\S+ (.*)', l)
                if m:
                    w = dict(x.split('=') for x in m.group(2).split())
                    vals.append((int(m.group(1)), float(w['+1C'])))
        except OSError:
            pass
        hi = [t for t, v in vals if v >= a.start]
        z = [t for t, v in vals if hi and t >= max(hi) and v <= 0]
        res[r] = (z[0] - max(hi)) if z else None
        lg = os.path.join(out, 'r%d' % r, 'run_%d.log' % r)
        if not a.keep and os.path.exists(lg):     # the logs of a 120 fps run are huge; keep only the gauge lines
            with open(lg, errors='replace') as fi, open(lg + '.gauge', 'w') as fo:
                for l in fi:
                    if l.startswith(('[GSTRUCT]', '[GAUGE', '[ASSIST]', '[TEST]')):
                        fo.write(l)
            os.remove(lg)
        print('%4d fps: bar word %d -> 0 in %s ms' % (r, a.start, res[r]))
    ok = all(v is not None for v in res.values()) and max(res.values()) <= min(res.values()) * a.tol
    print('PASS' if ok else 'FAIL: the drain takes a different time at different frame rates')
    return 0 if ok else 1


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sub = ap.add_subparsers(dest='what', required=True)
    for name in ('run', 'compare'):
        p = sub.add_parser(name)
        p.add_argument('--work', required=True)
        p.add_argument('--script')
        p.add_argument('--out', default=tempfile.mkdtemp(prefix='battle_test_'))
        p.add_argument('--char', default='squall')
        p.add_argument('--stage', type=int, default=12, help='Quick Battle stage, 1-20 (1 = Random); default 12')
        p.add_argument('--timeout', type=int, default=240)
        p.add_argument('--direct', nargs='?', const=DIRECT_WALK,
                       help='the recorded walk to replay inside the game (the default: tests/replays/quick_battle_walk.txt, '
                            'Squall vs Lightning, stage 12); needs a runtime with direct_battle.cpp')
        p.add_argument('--menu-walk', dest='menu_walk', action='store_true',
                       help='the slow (~100 s) picture-by-picture menu walk instead; only when really needed (recording a walk for another --char / --stage)')
        p.add_argument('--ff-menus', dest='ff_menus', type=int, default=None, help='menu trip at N x real time (recorded walk default 4; the menu walk default 0)')
        if name == 'run':
            p.add_argument('--fps', type=int, default=30)
            p.add_argument('--record', help='write the pad input of this session as a test script')
            p.add_argument('--ff', action='store_true', help='fast-forward the test script too (as fast as frames render)')
            p.add_argument('--shots', help='comma separated seconds after the fight starts at which to save a screenshot (battle_<renderer>_<s>.tga), then quit')
            p.add_argument('--watch', help='hex guest address: log which functions change it ([MEM_WATCH] lines)')
            p.add_argument('--watch-after', dest='watch_after', type=float, default=4.0)
        else:
            p.add_argument('--rates', default='30,120')
            p.add_argument('--tolerance', type=float, default=0.5)
    p = sub.add_parser('actions')
    p.add_argument('--work', required=True)
    p.add_argument('--out', default=tempfile.mkdtemp(prefix='battle_test_'))
    p.add_argument('--char', default='squall')
    p.add_argument('--stage', type=int, default=12)
    p.add_argument('--actions', default='')
    p.add_argument('--all', action='store_true')
    p.add_argument('--who', type=int, default=0)
    p.add_argument('--rates', default='30,120')
    p.add_argument('--gap', type=int, default=4500)
    p.add_argument('--hold', default='', help='button(s) held down after the action starts, e.g. SQUARE (moves that stop when it is released)')
    p.add_argument('--hold-ms', dest='hold_ms', type=int, default=3000)
    p.add_argument('--stick', default='128,128', help='stick while holding, x,y (255 = down / back)')
    p.add_argument('--timeout', type=int, default=240)
    p.add_argument('--speed-tol', dest='speed_tol', type=float, default=1.35)
    p.add_argument('--dist-tol', dest='dist_tol', type=float, default=1.5)
    p.add_argument('--record', default=None)
    p.add_argument('--menu-walk', dest='menu_walk', action='store_true', help='the slow picture-by-picture menu walk (see run --menu-walk)')
    p = sub.add_parser('analyze')
    p.add_argument('logs', nargs='+')
    p.add_argument('--tolerance', type=float, default=0.5)
    p = sub.add_parser('scan', help='RAM snapshots at game times, at each rate: words whose change per game second differs between rates')
    p.add_argument('--work', required=True)
    p.add_argument('--script')
    p.add_argument('--out', default=tempfile.mkdtemp(prefix='battle_test_'))
    p.add_argument('--char', default='squall')
    p.add_argument('--stage', type=int, default=12)
    p.add_argument('--rates', default='30,120')
    p.add_argument('--at', default='3000,13000')
    p.add_argument('--range', default='08800000-0A000000')
    p.add_argument('--timeout', type=int, default=120)
    p.add_argument('--ratio', type=float, default=1.5)
    p.add_argument('--min-rate', dest='min_rate', type=float, default=0.001)
    p.add_argument('--menu-walk', dest='menu_walk', action='store_true', help='the slow picture-by-picture menu walk (see run --menu-walk)')
    p = sub.add_parser('gauge-drain', help='assist gauge idle drain takes the same time at every frame rate (parallel runs)')
    p.add_argument('--work', required=True)
    p.add_argument('--out', default=tempfile.mkdtemp(prefix='battle_test_'))
    p.add_argument('--rates', default='30,60,120')
    p.add_argument('--length', type=int, default=16000, help='ms of game time per run')
    p.add_argument('--start', type=float, default=1500.0)
    p.add_argument('--tol', type=float, default=1.15)
    p.add_argument('--keep', action='store_true', help='keep the full run logs')
    p.add_argument('--timeout', type=int, default=500)
    a = ap.parse_args(argv)
    if a.what == 'gauge-drain':
        return gauge_drain(a)
    if a.what == 'scan':
        return scan(a)
    if a.what == 'run':
        print(run(a))
        return 0
    if a.what == 'compare':
        return compare(a)
    if a.what == 'actions':
        os.makedirs(a.out, exist_ok=True)
        return actions_compare(a)
    return 1 if analyze(a.logs, a.tolerance) > a.tolerance else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
