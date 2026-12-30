#!/usr/bin/env python3
"""Two-copy multiplayer test (issue #66): boot two copies headless in LAN mode on this machine, walk both into a
Communications > Group Battle fight (A creates the room, B joins, Party A / Party B, Tournament, both Lightning), press a
fixed list of moves on both through the debug socket, then report the lock-step statistics and the desync check.

  mp_test.py --work-a DIR --work-b DIR [--secs 60] [--env 'K=V ...'] [--env-a ...] [--env-b ...] [--out DIR]

Examples:
  mp_test.py --work-a ~/dissidia/work --work-b ~/dissidia/work2                                    # plain match
  mp_test.py ... --env 'PSPRECOMP_NET_LAG_MS=100'                                                  # 200 ms round trip
  mp_test.py ... --env 'PSPRECOMP_NET_LAG_MS=100 PSPRECOMP_NET_INPUT_DELAY=3'                      # with input delay
  mp_test.py ... --env-a 'PSPRECOMP_NET_PERTURB=600'                                               # must report frame 601
  mp_test.py ... --rstick                                                                          # views turned while moving

Each work folder needs a save in ms0/ (copied for the run, the folder's own is not touched) and a runtime built with
games/dissidia/runtime/netplay.cpp. The copies get a private settings file (30 fps, LAN), debug ports 9311 / 9312 and
PSPRECOMP_NET_TRACE=1. Rendering goes to the GPU without a window (SDL offscreen + the NVIDIA EGL vendor file when present).
Prints, per copy: the last lock-step statistics line (frame, checks that agreed, frames waited for the other copy) and
a check mismatch if there was one. Exit 1 when the walk fails or the desync check found a mismatch (unless --expect-desync)."""
import argparse
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)   # (mp_fast; python -P does not add the script dir)
import battle_test as bt  # noqa: E402
BTN = {'select': 0x1, 'up': 0x10, 'down': 0x40, 'cross': 0x4000, 'circle': 0x2000, 'right': 0x20, 'left': 0x80, 'l': 0x100, 'r': 0x200, 'triangle': 0x1000, 'square': 0x8000}
PORT = {'A': int(os.environ.get('MP_PORT_A', 9311)), 'B': int(os.environ.get('MP_PORT_B', 9312))}   # MP_PORT_A / MP_PORT_B: when another rig holds 9311 / 9312
# the moves pressed on both sides: (stick x y ms) or (buttons ms); B runs the list three entries later
MOVES = [('A', '255 128 900'), ('B', '8000 150'), ('A', '128 0 700'), ('B', '2000 150'), ('B', '0 128 600'), ('B', '4000 150'),
         ('B', '1000 150'), ('A', '128 255 800'), ('B', '8000 150'), ('B', '2000 150'), ('A', '255 255 500'), ('B', '2000 150')]
# MP_ANGLE_MOVES=1 (mp_fast.py): also walk at angles that are none of the PSP's eight ways (stick processing must be the same on every copy)
ANGLE_MOVES = [('A', '230 40 900'), ('A', '60 20 900'), ('A', '30 200 900'), ('A', '215 235 900')]
# --rstick: also turn each player's view with the right stick ('R': x y ms) while the left stick moves (the camera must not
# leak into the simulation: docs/multiplayer.md "Camera and stick")
RSTICK_MOVES = [('R', '255 128 500'), ('A', '128 0 900'), ('R', '0 100 300')]


# The fast start (tools/mp_fast.py): the default; MP_WALK=walk (or --walk old on mp_diverge / mp_test / tagteam_test) = the old recorded walk from the title.
FAST = os.environ.get('MP_WALK', 'fast') != 'walk'
FAST_MODE = [None]


def configure_fast(menu_mode):
    """Tell Copy.start which lobby mode the fast start must set up (plain / team2 / team3 / tagduel / ffa); no-op with the old walk."""
    FAST_MODE[0] = menu_mode or 'plain'


class Copy:
    def __init__(self, side, work, out, env):
        self.side, self.work, self.out, self.env = side, work, out, env
        self.log = os.path.join(out, 'run_%s.log' % side)
        self.proc = None

    def start(self):
        # per-copy keys of self.env (divergent runs, tools/mp_diverge.py): MP_SAVE (source ms0 dir instead of the work folder's), MP_FPS, MP_RS (render_scale),
        # MP_NETMODE (lan | internet), MP_INI (extra settings.ini lines, ';'-separated), MP_TASKSET (cpu list for taskset: a slower copy), MP_PORT (debug port)
        ms0 = os.path.join(self.out, 'ms0_' + self.side)
        shutil.rmtree(ms0, ignore_errors=True)
        shutil.copytree(self.env.get('MP_SAVE') or os.path.join(self.work, 'ms0'), ms0, ignore=shutil.ignore_patterns('cloud*', 'SAVEDATA_BACKUP'))   # never a cloud file into a test dir
        ini = os.path.join(self.out, 'settings_%s.ini' % self.side)
        netmode = self.env.get('MP_NETMODE', 'lan')
        with open(ini, 'w') as f:
            f.write('display=window\nfps=%d\nrender_scale=%s\nwidescreen=0\nvoice=en\ncheck_updates=0\nquality=low\nhd_textures=0\nnet_mode=%s\n'
                    % (int(self.env.get('MP_FPS', os.environ.get('MP_FPS', '30'))), self.env.get('MP_RS', '1'), netmode))   # MP_FPS=60: both copies at 60 fps (30 Hz logic)
            if FAST:
                import mp_fast
                self.fast_env, fini = mp_fast.fast_env(self.side, FAST_MODE[0], bool(self.env.get('MP_FILL')))
                for l in fini:
                    f.write(l + '\n')
            elif self.env.get('MP_FILL'):
                f.write('tagteam_lobby=1,2,1,5,0,0,0,0,0\n')
            for l in self.env.get('MP_INI', '').split(';'):
                if l.strip():
                    f.write(l.strip() + '\n')
        env = dict(os.environ, PSPRECOMP_SETTINGS=ini, PSPRECOMP_MS0=ms0, PSPRECOMP_ADHOC_MODE=netmode, PSPRECOMP_ADHOC_NICK=self.side,
                   PSPRECOMP_DEBUG_PORT=str(PORT[self.side]), PSPRECOMP_CHARMOD='0', PSPRECOMP_AUDIO='0', PSPRECOMP_SAVEDATA_AUTO='0', PSPRECOMP_NO_SAVE='1', PSPRECOMP_SPECTATE_DEBUG='1',
                   PSPRECOMP_NET_TRACE='1', SDL_VIDEODRIVER=os.environ.get('MP_VIDEODRIVER', 'offscreen'),   # MP_VIDEODRIVER=wayland|x11: real windows on a desktop's display (the headless path renders slowly, #226)
                   PSPRECOMP_TAGTEAM_TEST_FILL_PLAYERS='1')   # online CPU fill no longer joins a players' side; the rigs (one player per side) keep the old fill partners, on every copy (lock-step)
        egl = os.environ.get('MP_EGL_VENDOR') or '/usr/share/glvnd/egl_vendor.d/10_nvidia.json'   # (MP_EGL_VENDOR: another vendor file, e.g. Mesa's when the NVIDIA driver is not loaded)
        if os.path.exists(egl):
            env['__EGL_VENDOR_LIBRARY_FILENAMES'] = egl
        env.setdefault('PSPRECOMP_NETSYNC_EVERY', '1')   # the desync check at every frame: a split gets its exact frame, and the checks count compared frames
        if FAST:
            env.update(self.fast_env)
        env.update(self.env)
        if os.environ.get('MP_NODRAW'):   # no GL draw calls (the game's own drawing code still runs): with several copies on one card the pictures were most of a frame
            env.setdefault('PSPRECOMP_NO_RASTER', '2')
        peers = env.get('PSPRECOMP_ADHOC_PEERS', '')
        if netmode == 'lan' and peers and all(q.startswith('127.') for q in peers.split(',')):
            env.setdefault('PSPRECOMP_ADHOC_TEST_LOCAL', '1')   # every copy runs here: the desktop and the server, testing at the same time on the same ports, joined each other's rooms (28 Dec)
        env.setdefault('PSPRECOMP_RUMBLE', '0')   # the user's controller is on this computer (a check of the vibration sets its own level)
        env.setdefault('PSPRECOMP_AUTO_DESYNC', '0')   # a test copy's desync log never goes to the report service (each one was a Gotify on the user's phone)
        if os.path.exists(self.log):
            os.remove(self.log)
        cmd = [os.path.join(HERE, 'run.sh'), self.work, '--window', os.environ.get('BT_WINDOW', '480x272'), '--log', self.log]
        if self.env.get('MP_TASKSET'):
            cmd = ['taskset', '-c', self.env['MP_TASKSET']] + cmd
        self.proc = subprocess.Popen(bt.watched() + cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

    def stop(self):
        if self.proc and self.proc.poll() is None:
            try:
                os.killpg(self.proc.pid, signal.SIGTERM)
                self.proc.wait(10)
            except (OSError, subprocess.TimeoutExpired):
                try:
                    os.killpg(self.proc.pid, signal.SIGKILL)
                except OSError:
                    pass

    def text(self):
        try:
            with open(self.log, 'rb') as f:
                return f.read().decode(errors='replace')
        except OSError:
            return ''

    def cmd(self, line):
        p = line.split()
        if XF > 1 and p[0] in ('A', 'A2', 'B') and len(p) > 2 and not getattr(self, 'real', False):   # a press lasts as long in the match's time as before
            chord = p[0] == 'B' and int(p[1], 16) & 1 and int(p[1], 16) != 1   # SELECT + another: the game waits up to 70 real ms for a chord
            line = ' '.join(p[:-1] + [str(max(150 if chord else 34, int(p[-1]) // XF))])
        with socket.create_connection(('127.0.0.1', PORT[self.side]), timeout=15) as s:
            s.sendall(line.encode() + b'\n')
            return s.makefile('rb').readline().decode(errors='replace').strip()

    def clock(self):
        """Seconds of battle on this copy (the game's own clock, tt.clock); None: no answer (a build without it, a closed copy)."""
        try:
            with socket.create_connection(('127.0.0.1', PORT[self.side]), timeout=15) as s:
                s.sendall(b'G tt.clock\n'); fh = s.makefile('rb'); h = fh.readline().decode(errors='replace').strip()
                return float(fh.read(int(h[3:]))) if h.startswith('OK ') else None
        except (OSError, ValueError):
            return None

    def press(self, *names, gap=0.8):
        for n in names:
            self.cmd('B %X 120' % BTN[n])
            time.sleep(gap)


def load_scale():
    """How much slower than an idle host this one is running the games, as a factor for open-loop waits (menu sleeps, timeouts) and fight budgets:
    1.0 up to half the cores' worth of load, then 1 per extra half-core-load, at most 3. TT_LOAD_SCALE=x forces it."""
    v = os.environ.get('TT_LOAD_SCALE')
    if v:
        return max(0.5, float(v))
    try:
        load = os.getloadavg()[0]
    except OSError:
        return 1.0
    return max(1.0, min(3.0, load / ((os.cpu_count() or 4) * 0.5)))


SCALE = 1.0   # set by walk()


SPEED = 4   # how many times real time the copies run now; the menu waits were tuned at 4


def menu_speed(cs, ff):
    """The menus at ff x real time (4 with simulated lag: it counts real milliseconds)."""
    global SPEED
    if ff > 4 and any(REAL_TIME.search(k) for c in cs for k in c.env): ff = 4
    SPEED = max(4, ff)
    for c in cs: c.cmd('FF 120000 %d' % ff if ff else 'FF 0')


def mnap(secs):
    """A menu wait (tuned at 4x real time)."""
    time.sleep(secs * 4 / SPEED)


def nap(secs):
    time.sleep(secs * SCALE)


def battle_until(c, at, t0, over=lambda: False):
    """Sleep until copy c's battle is `at` seconds old: a slow PC runs the battle slower, so wall time put presses at another moment of it. t0 = when the battle
    was seen to start, for a build without the clock. Ends early when over() or the clock has stood still for 60 s."""
    last = None; moved = time.time(); poll = 0.03 if over.__name__ != '<lambda>' else 0.2
    if poll == 0.2: WINDOWS.append((at - 4, at + 8))
    while not over():
        now = c.clock()
        if now is None:
            if time.time() - t0 >= at: return
        elif now >= at: return
        if now != last: last = now; moved = time.time()
        elif now is not None and time.time() - moved > 60: return
        time.sleep(min(poll, max(0.02, at - now)) if now is not None else poll)


REAL_TIME = re.compile(r'LAG|GE_SLOW|TV_DELAY|SLOWMO|NET_LOSS|MENUFPS|LATE_MS|TEST_LAYOUT')   # switches that count real milliseconds or pictures per second: such a match keeps the normal speed
XF = 1   # how many times real time the match runs now
WINDOWS = []   # (from, to) in seconds of battle: a script presses something there, so the match runs at 1x (battle_until)


def fight_speed(cs):
    """The whole match (loading, intro, fight, result) at up to MP_BATTLE_FF x real time (28 Dec: the fights ran at 1x and were most of the regression's time); 1x with simulated lag and in WINDOWS."""
    fast = 1 if any(REAL_TIME.search(k) for c in cs for k in c.env) else max(1, int(os.environ.get('MP_BATTLE_FF', '10')))
    def send(x):
        global XF, SPEED
        if x == 1: XF = 1   # (presses keep their length from now on)
        for c in cs:
            try: c.cmd('FF 120000 %d' % x if x > 1 else 'FF 0')
            except OSError: pass
        XF = x; SPEED = max(4, x)
    send(fast)
    if fast == 1 or getattr(cs[0], 'keeper', None): return
    def keep():
        sent = time.time()   # (one FF lasts at most 120 s)
        while any(c.proc and c.proc.poll() is None for c in cs):
            t = cs[0].clock() if WINDOWS else None
            x = 1 if t is not None and any(w[0] <= t <= w[1] for w in WINDOWS) else fast
            if x != XF or time.time() - sent > 50: send(x); sent = time.time()
            time.sleep(0.1 if WINDOWS else 1.0)
    cs[0].keeper = threading.Thread(target=keep, daemon=True); cs[0].keeper.start()


def fnap(secs):
    """secs of the match's time."""
    time.sleep(secs / XF)


def battle_nap(c, secs):
    """At least `secs` of match time, and `secs` of copy c's battle: a slow PC gets more time, until the battle is over (its clock stands still for 5 s). At least 8 s of wall time (the logs' statistics lines).
    c may be a list: the copy that is furthest counts (one that left the match has a clock that stands still)."""
    clock = lambda: max([x for x in (y.clock() for y in (c if isinstance(c, list) else [c])) if x is not None], default=None)
    t0 = t = time.time(); v = run = 0.0; last = clock(); moved = t
    while v < secs or time.time() - t0 < min(secs, 8) or (last is not None and run < secs and time.time() - moved < 5):
        yield
        now = clock(); v += (time.time() - t) * XF; t = time.time()
        if now is not None and last is not None and now > last: run += now - last; moved = t
        last = now


def wait(pred, timeout, what):
    end = time.time() + timeout * SCALE
    while time.time() < end:
        if pred():
            return
        time.sleep(0.5)
    raise RuntimeError('timeout: ' + what)


MENU_MODE_KEYS = {'team2': [], 'team3': ['down'], 'tagduel': ['down', 'down'], 'ffa': ['down', 'down', 'down'], 'duel': ['up']}   # Mode Select starts on Team 2 vs 2


def shot(c, out, name):   # a screenshot with the game layer (the debug socket's V command)
    if not out:
        return
    try:
        from PIL import Image
        tga = os.path.join(out, '%s_%s.tga' % (name, c.side))
        c.cmd('V ' + tga)
        Image.open(tga).convert('RGB').save(tga[:-4] + '.png')
        os.remove(tga)
    except Exception as e:   # a screenshot must not fail the walk
        print('[mp_test] shot %s failed: %s' % (name, e), file=sys.stderr)


def walk(a, b, slack=0.0, menu_mode=None, shots=None):   # slack: extra seconds at the lobby steps that go through the network (--slack, for runs with PSPRECOMP_NET_LAG_MS)
    global SCALE
    SCALE = load_scale()
    if FAST:
        import mp_fast
        return mp_fast.walk_fast(sys.modules[__name__], a, b, slack, menu_mode, shots)
    if SCALE > 1.0:
        print('[mp_test] host load %.1f: menu waits x%.1f' % (os.getloadavg()[0], SCALE), file=sys.stderr)
    both = (a, b)
    for c in both:
        wait(lambda: 'Debug socket listening' in c.text(), 90, 'debug socket ' + c.side)
    for c in both:   # title: CROSS until the save list opens, CROSS loads the save
        end = time.time() + 150 * SCALE
        while not ('list dialog opened' in c.text() or 'complete: mode=4' in c.text()):
            if time.time() > end:
                raise RuntimeError('the save list never opened (%s)' % c.side)
            c.press('cross', gap=1.0)
        time.sleep(0.6)
        c.press('cross')
    for c in both:
        wait(lambda: 'complete: mode=4 result=0x00000000' in c.text(), 60, 'save load ' + c.side)
    nap(15)
    for c in both:
        c.press('down', 'down', 'cross', gap=1.2)          # Communications Mode
    nap(2)
    if menu_mode:   # the MENU route: Communications > Tag Team Battle (the last row: Up from the first), Mode Select, then the game's Group Battle
        for c in both:
            c.press('up', 'cross', gap=1.2)
        nap(2)
        shot(a, shots, 'modeselect')
        for c in both:   # (the joiner's choice does not matter: the host's lobby decides)
            c.press(*MENU_MODE_KEYS[menu_mode], gap=0.5)
        shot(a, shots, 'modeselect_choice')
        for c in both:
            c.press('cross', gap=1.2)
    else:
        for c in both:
            c.press('down', 'cross', gap=1.2)              # Group Battle
    nap(4)
    a.press('cross'); nap(4)                        # A: Create Room (Custom)
    b.press('down', 'down', 'cross'); nap(6)        # B: Search for a Room
    b.press('cross'); nap(5)                        # B: request entry
    a.press('up', 'cross'); nap(2)                  # A: Start Group Battle -> YES
    a.press('cross'); nap(8 + slack)
    a.press('cross'); time.sleep(slack); b.press('right', 'cross')   # Party A / Party B
    nap(12 + slack)
    shot(a, shots, 'partyselect'); shot(b, shots, 'partyselect')
    if '[TTFMT] battle format dialog answered' not in a.text():
        a.press('cross')                                   # A: Tournament
    nap(5)
    shot(a, shots, 'setup'); shot(b, shots, 'setup')
    for c in both:
        c.press('cross', gap=2.0)                          # the 1st slot -> Player Select
    for c in both:
        if c.side == 'B' and int(os.environ.get('MP_B_RIGHT', '0')):
            c.press(*(['right'] * int(os.environ['MP_B_RIGHT'])), gap=0.5)   # MP_B_RIGHT=n: B picks the character n to the right of Lightning (default: both Lightning)
        c.press('cross', gap=1.5)                          # Lightning
    for c in both:
        c.press('cross', gap=3.0)                          # YES
    import xdev_test as x   # (it imports this file)
    x.lobby_down(both, shots, 60 * SCALE)
    shot(a, shots, 'before_enter'); shot(b, shots, 'before_enter')
    for c in both:
        c.press('cross', gap=0.2)                          # Enter Battle
    end = time.time() + 90 * SCALE
    while time.time() < end:                               # "Next" on the opponent pages until the lock-step runs
        busy = [c for c in both if not any(m in c.text() for m in IN_BATTLE)]
        if not busy:
            return
        nap(3)
        for c in busy:
            c.press('cross', gap=0.1)
    raise RuntimeError('the battle never started')


def exercise(a, b, secs, moves=MOVES):
    i = 0
    for _ in battle_nap(a, secs):
        for c, off in ((a, 0), (b, 3)):
            kind, arg = moves[(i + off) % len(moves)]
            c.cmd(('A ' if kind == 'A' else 'A2 ' if kind == 'R' else 'B ') + arg)
        i += 1
        fnap(0.7)


# log lines that say the lock-step battle runs: plain battles link the two copies' pads, a tag battle prints its network delay
IN_BATTLE = ('[NETLINK] linked with', '[RETAILBATTLE] first battle frame', '[NETPLAY] tag lock-step battle: network delay', '[NETPLAY] network delay')


def desynced(c):
    t = c.text()
    return 'the battles differ' in t or 'DESYNC' in t


def stats(c):
    last = None
    for l in c.text().splitlines():
        m = re.match(r'\[NETLINK\] (?:watching )?frame (\d+): (\d+) checks agreed, (\d+) frames waited', l)
        if m:
            last = tuple(int(x) for x in m.groups())
    if not last:
        return '%s: no lock-step statistics yet (one line per 900 frames)' % c.side
    bad = [l for l in c.text().splitlines() if 'the battles differ' in l or 'DESYNC' in l]
    return '%s: frame %d, %d checks agreed, %d frames waited%s' % (c.side, last[0], last[1], last[2], ('\n   ' + bad[0]) if bad else '')


# --net pro: the copies log in to a pro adhoc server (tools/pro_adhoc_server.py, a port of PPSSPP's own; started here on
# a loopback port, or --pro-server host:port for PPSSPP's built-in one) from their own loopback address
# (PSPRECOMP_PRO_BIND 127.0.0.2, .3, ...: PPSSPP maps a datagram's source IP to a player, so two copies on one host need
# two addresses), PDP on UDP port + offset, PTP on TCP.
def start_pro_server(out, port=27312, log='pro_server.log'):
    """Start tools/pro_adhoc_server.py (stdout / stderr into out/pro_server.err, packet log out/pro_server_wire.txt); returns the Popen."""
    err = open(os.path.join(out, 'pro_server.err'), 'w')
    p = subprocess.Popen([sys.executable, '-I', os.path.join(HERE, 'pro_adhoc_server.py'), '--port', str(port), '--verbose', '--log', os.path.join(out, 'pro_server_wire.txt')],
                         stdout=err, stderr=err, start_new_session=True)
    time.sleep(0.6)
    return p


def pro_env(k, out, port=27312, offset=10000, server=None, net=0):
    """Per-copy env of copy number k (0 = A) for the pro transport; runs side by side need their own `port` and `net` (127.0.<net>.x)."""
    e = {'MP_NETMODE': 'pro', 'PSPRECOMP_PRO_SERVER': server or '127.0.0.1:%d' % port, 'PSPRECOMP_PRO_BIND': '127.0.%d.%d' % (net, 2 + k),
            'PSPRECOMP_PRO_PORT_OFFSET': str(offset), 'PSPRECOMP_PRO_CAPTURE': os.path.join(out, 'pro_wire_%s.txt' % 'ABCDEFGH'[k]), }
    # extras on (NETSYNC checks, the pad link): between two copies of this game; MP_PRO_EXT=0 = the retail-compatible subset (pad link off, game's own exchange)
    if os.environ.get('MP_PRO_EXT', '1') != '0':
        e['PSPRECOMP_PRO_EXT'] = '1'
    else:
        e['PSPRECOMP_NET_LINK'] = '0'
    return e


def stop_proc(p):
    if p and p.poll() is None:
        try:
            os.killpg(p.pid, signal.SIGTERM)
            p.wait(5)
        except (OSError, subprocess.TimeoutExpired):
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except OSError:
                pass


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work-a', required=True)
    ap.add_argument('--work-b', required=True)
    ap.add_argument('--secs', type=float, default=60)
    ap.add_argument('--env', default='')
    ap.add_argument('--env-a', default='')
    ap.add_argument('--env-b', default='')
    ap.add_argument('--out', default=os.path.join(os.getcwd(), 'mp_test_out'))
    ap.add_argument('--rstick', action='store_true', help='also turn both views with the right stick while moving')
    ap.add_argument('--slack', type=float, default=0.0, help='extra seconds at the lobby steps (lag runs: the party screen comes later)')
    ap.add_argument('--menu-mode', choices=sorted(MENU_MODE_KEYS), help='go through Communications > Tag Team Battle > Mode Select (the menu route, no PSPRECOMP_TAGTEAM) and pick this mode')
    ap.add_argument('--fill', action='store_true', help='the host starts with CPU fill on (saved lobby in its settings.ini)')
    ap.add_argument('--shots', action='store_true', help='screenshots of the flow steps and the battle into --out')
    ap.add_argument('--keep', action='store_true', help='leave both copies running afterwards')
    ap.add_argument('--walk', choices=('fast', 'old'), default=None, help='fast = tools/mp_fast.py (no menu walk, default), old = the recorded walk from the title (also MP_WALK=walk)')
    ap.add_argument('--ff', type=int, default=None, help='fast walk: menus at N x real time (default 4)')
    ap.add_argument('--net', choices=('lan', 'internet', 'pro'), default=None, help='pro = through a pro adhoc server (PPSSPP-compatible transport); default: the env / MP_NETMODE')
    ap.add_argument('--pro-server', default=None, help='--net pro: use this server (host:port, e.g. PPSSPP\'s built-in one) instead of starting tools/pro_adhoc_server.py')
    ap.add_argument('--expect-desync', action='store_true', help='exit 0 only when a desync was reported (the perturbation test)')
    a = ap.parse_args(argv)
    a.out = os.path.abspath(os.path.expanduser(a.out))
    os.makedirs(a.out, exist_ok=True)
    global FAST
    if a.walk:
        FAST = a.walk == 'fast'
    if a.ff is not None:
        os.environ['MP_FF'] = str(a.ff)
    configure_fast(a.menu_mode)
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    srv = None
    pe = [{}, {}]
    if a.net == 'pro':
        srv = None if a.pro_server else start_pro_server(a.out)
        pe = [pro_env(k, a.out, server=a.pro_server) for k in range(2)]
    elif a.net:
        pe = [{'MP_NETMODE': a.net}] * 2
    A = Copy('A', os.path.abspath(os.path.expanduser(a.work_a)), a.out, {**pe[0], **kv(a.env), **kv(a.env_a), **({'MP_FILL': '1'} if a.fill else {})})
    B = Copy('B', os.path.abspath(os.path.expanduser(a.work_b)), a.out, {**pe[1], **kv(a.env), **kv(a.env_b)})
    try:
        A.start()
        B.start()
        t0 = time.time()
        walk(A, B, a.slack, a.menu_mode, a.out if a.shots else None)
        print('[mp_test] in battle after %.0f s' % (time.time() - t0), file=sys.stderr)
        shot(A, a.out if a.shots else None, 'battle'); shot(B, a.out if a.shots else None, 'battle')
        exercise(A, B, a.secs, RSTICK_MOVES + MOVES if a.rstick else MOVES)
        time.sleep(11)   # one more desync summary
        for c in (A, B):
            print(stats(c))
        desync = any(desynced(c) for c in (A, B))
        return 0 if desync == a.expect_desync else 1
    finally:
        if not a.keep:
            A.stop()
            B.stop()
            stop_proc(srv)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
