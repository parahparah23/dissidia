#!/usr/bin/env python3
"""Real-hardware online 1v1 (Online Lobby) rollback test. Copy A and B are any of host | deck | rp6.
  rt.py --a host --b deck --out DIR [--relay local|live] [--simlag 0,0,0] [--secs 90]
Uses the repo's xdev_test/mp_test classes (read only) from ~/code/dissidia-rollback; own Deck launch (x11 on gamescope's game display, the user's graphics settings)."""
import argparse, os, shlex, shutil, signal, subprocess, sys, time, socket, re

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)   # games/dissidia/tools (mp_test, mp_diverge, xdev_test)
sys.path.insert(0, TOOLS)
os.environ.setdefault("MP_WALK", "walk")   # (the old menu walk + lobby_step; mp_fast boots into Group Battle, not the Online Lobby)
import mp_test as m      # noqa
import mp_diverge as d   # noqa
import xdev_test as x    # noqa
# RT_INI="key=value;key=value": extra settings.ini lines for every copy (e.g. tagteam_lobby=0,1,0,0,11,0,0,0,0,1 = the lobby's stage list index 11 = stage id 12)
def _ini_extra(stage_fn):
    def w(self, *a, **k):
        ms0, ini = stage_fn(self, *a, **k)
        extra = [l for l in (os.environ.get('RT_INI', '') + ';' + os.environ.get('RT_INI_' + self.side, '')).split(';') if '=' in l]   # RT_INI_A / RT_INI_B: one copy only
        if extra:
            keys = {l.split('=')[0] for l in extra}
            lines = [l for l in open(ini).read().splitlines() if l.split('=')[0] not in keys] + extra
            open(ini, 'w').write('\n'.join(lines) + '\n')
        return ms0, ini
    return w
x.XCopy.stage = _ini_extra(x.XCopy.stage)

SHIP = os.path.expanduser(os.environ.get('RT_SHIP', '~/dissidia/ship_rollback'))   # ship.sh's output: the Deck runtime + shaders and the APK
HOSTWORK = os.path.expanduser(os.environ.get('RT_HOSTWORK', '~/dissidia/rollback_rt/hostwork'))
SAVE = os.path.expanduser(os.environ.get('RT_SAVE', '~/dissidia/work_rollback/ms0'))   # the save both copies start from
APK = SHIP + '/dissidia_rollback.apk'
os.environ['XDEV_APK'] = APK
WORKDIR_DECK = os.environ.get('RT_DECK_WORKDIR') or subprocess.run(['ssh', 'deck', 'sed -n "s/^workdir=//p" ~/.local/share/psprecomp/setup/install.ini'], capture_output=True, text=True).stdout.strip()   # the user's install (its graphics settings are copied)
log = x.log


class DeckCopy(x.XCopy):
    GFX = ('render_scale', 'rt_refl_level', 'rt_shadow_level', 'rt_soft', 'hdr', 'hdr_boost', 'hdr_paper', 'hdr_scene', 'post_aa', 'aniso', 'ssao',
           'contact_shadows', 'upscale', 'sharpen', 'soft_focus', 'fps', 'fps_counter', 'display', 'net_ping')

    def stage(self):
        ms0 = os.path.join(self.out, 'ms0_' + self.side)
        shutil.rmtree(ms0, ignore_errors=True)
        shutil.copytree(SAVE, ms0, ignore=shutil.ignore_patterns('cloud*', 'SAVEDATA_BACKUP'))
        ini = os.path.join(self.out, 'settings_%s.ini' % self.side)
        user = x.sh('deck', 'cat "%s/settings.ini"' % WORKDIR_DECK).stdout
        keep = [l for l in user.splitlines() if '=' in l and l.split('=')[0] in self.GFX]
        open(ini, 'w').write('\n'.join(keep) + '\nvoice=en\nwidescreen=0\ncheck_updates=0\nhd_textures=0\nnet_mode=internet\n')
        return ms0, ini

    def start(self):
        ms0, ini = self.stage()
        if os.path.exists(self.log):
            os.remove(self.log)
        open(self.log, 'w').close()
        fwd = ['-L', '127.0.0.1:%d:127.0.0.1:%d' % (m.PORT[self.side], self.rport)]
        R = 'dissidia/xdev'
        host = 'deck'
        x.sh(host, 'mkdir -p %s/work/build %s/run_%s' % (R, R, self.run_id))
        rs = lambda *a: subprocess.run(['rsync', '-a', '-e', ' '.join(x.SSH)] + list(a), capture_output=True, text=True)
        for r in (rs(SHIP + '/psprecomp_runtime.stripped', 'deck:%s/work/build/psprecomp_runtime' % R), rs(SHIP + '/build_deck/shaders.pack', 'deck:%s/work/build/shaders.pack' % R),
                  rs(ms0 + '/', 'deck:%s/run_%s/ms0/' % (R, self.run_id)), rs(ini, 'deck:%s/run_%s/settings.ini' % (R, self.run_id))):
            if r.returncode:
                raise RuntimeError('rsync to deck failed: ' + r.stderr[:200])
        r = x.sh(host, 'cd ~/%s/work && for f in ~/dissidia/work/*; do n=$(basename $f); case $n in build|build_*|ms0|cloud*|mods|*.log|frame.tga|settings.ini|play.sh|savemgr_tmp|breakshots) continue;; esac; ln -sfn $f $n; done; chmod +x build/psprecomp_runtime; rm -rf cloud cloud.ini; echo OK' % R)
        if 'OK' not in r.stdout:
            raise RuntimeError('deck setup failed')
        home = '/home/deck'
        paths = {'ini': '%s/%s/run_%s/settings.ini' % (home, R, self.run_id), 'ms0': '%s/%s/run_%s/ms0' % (home, R, self.run_id), 'disc0': '%s/%s/work/disc0' % (home, R)}
        e = self.game_env({'PSPRECOMP_XDEV_RUN': self.run_id, 'SDL_VIDEODRIVER': 'x11', 'DISPLAY': ':1', 'XDG_RUNTIME_DIR': '/run/user/1000', 'PSPRECOMP_RENDERER': 'vulkan',
                           'PSPRECOMP_HDR': '1', 'PSPRECOMP_PAD_BACKGROUND': '1'}, paths)
        e.pop('PSPRECOMP_VK_RECORD', None)
        line = 'cd ~/%s/work && exec env %s ./build/psprecomp_runtime' % (R, ' '.join('%s=%s' % (k, shlex.quote(v)) for k, v in e.items()))
        self.procs.append(subprocess.Popen(x.SSH + fwd + [host, line], stdout=subprocess.DEVNULL, stderr=open(self.log, 'ab'), start_new_session=True))


DeckCopy.stage = _ini_extra(DeckCopy.stage)


def make(kind, side, out, env):
    if kind == 'host':
        e = dict(env, MP_SAVE=SAVE)
        return m.Copy(side, HOSTWORK, out, e)
    if kind == 'deck':
        return DeckCopy(side, HOSTWORK, out, dict(env, MP_SAVE=SAVE), 'deck', 'rt_%d_%s' % (os.getpid(), side), 9400 + (1 if side == 'B' else 0))
    return x.XCopy(side, HOSTWORK, out, dict(env, MP_SAVE=SAVE), 'rp6', 'rt_%d_%s' % (os.getpid(), side), 9999)


FAST = os.environ.get('RT_FAST', '0') == '1'   # main's fast start (PSPRECOMP_TEST_FAST_BOOT + _FAST_COMM=0): straight into the Online Lobby; RT_FAST=0: the old menu walk


def walk(A, B, scale):
    nap = lambda s: time.sleep(s * scale)
    both = (A, B)
    for c in both:
        m.wait(lambda: 'Debug socket listening' in c.text(), 180, 'debug socket ' + c.side)
    bt = lambda c, mask, ms=120: c.cmd('B %x %d' % (mask, ms))
    def b2(mask, s):
        for c in both:
            bt(c, mask)
        nap(s)
    if FAST:
        for c in both:
            m.wait(lambda c=c: 'Communications launch' in c.text(), 120, 'the Communications launch ' + c.side)
        log('both copies are in the Online Lobby screen (fast start)')
        nap(3); b2(0x4000, 4)   # the list of 16 lobbies: X on lobby 1 (joins group LOBBY0; then the lobby step)
    else:
        nap(25)
        b2(0x4000, 6); b2(0x4000, 4); b2(0x4000, 8); b2(0x2000, 4)
        b2(0x40, .6); b2(0x40, .6); b2(0x4000, 5)
        b2(0x4000, 6); b2(0x4000, 11)
    sys.path.insert(0, HERE)
    from lobby_step import lobby_challenge
    if not lobby_challenge(A, B, scale, m.wait):   # (event-driven: the request / accept retried until both are in the battle group)
        log('lobby: B never joined the battle group'); return False
    nap(4)
    stage = os.environ.get('RT_STAGE_BYTE')   # the round dialog's stage (round 1 record 0x08C64F58, low byte; list index, 0 = Random): written on both copies before each confirm
    def put_stage():
        if stage:
            for c in both:
                try: c.cmd('W 08C64F58 %02X' % int(stage))
                except Exception as e: log('stage write: %s' % e)
    shots = os.environ.get('RT_SHOTS')
    def snap(name):
        if not shots: return
        for c in both:
            try: c.shot(shots, name) if isinstance(c, x.XCopy) else m.shot(c, shots, name)
            except Exception as e: log('shot %s: %s' % (name, e))
    snap('1_after_lobby')
    snap('2_before_x1'); put_stage(); b2(0x4000, 2.5); snap('3_after_x1'); put_stage(); b2(0x4000, 3); snap('4_after_x2'); put_stage()
    right = int(os.environ.get('RT_STAGE_RIGHT', '0'))   # the host's battle screen (cursor on Enter Battle): DOWN to the STAGE row, RIGHT x n from Random, UP back
    if right:
        bt(A, 0x40, 80); nap(0.5)
        for _ in range(right): bt(A, 0x20, 80); nap(0.4)
        snap('4b_stage'); bt(A, 0x10, 80); nap(0.5)   # matchup screen: X, ~3 s, X (then X every 3 s below until both copies are linked)
    end = time.time() + 90 * scale
    while time.time() < end:
        if all('[NETLINK] linked with' in c.text() for c in both):
            return True
        put_stage()
        loop_i = locals().get('loop_i', 0) + 1
        if loop_i <= 8: snap('5_loop%d' % loop_i)
        for c in both:
            if '[NETLINK] linked with' not in c.text():
                bt(c, 0x4000, 100)
        nap(3)
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--a', required=True); ap.add_argument('--b', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--relay', default='local'); ap.add_argument('--simlag', default='0,0,0')
    ap.add_argument('--secs', type=float, default=90); ap.add_argument('--scale', type=float, default=1.3)
    ap.add_argument('--extra', default=''); ap.add_argument('--extra-a', default=''); ap.add_argument('--extra-b', default='')
    a = ap.parse_args()
    out = os.path.abspath(a.out); os.makedirs(out, exist_ok=True)
    room = 'rt%d' % os.getpid()
    relay = None
    if a.relay == 'local':
        port = 47990
        relay = subprocess.Popen([d.build_relay(), '--port', str(port), '--bind', '0.0.0.0'], stdout=open(out + '/relay.log', 'w'), stderr=subprocess.STDOUT, start_new_session=True)
        server = '192.168.2.130:%d' % port
        time.sleep(0.5)
    else:
        server = 'party.schindlershadow.com:27500'
    kv = lambda s: dict(t.split('=', 1) for t in s.split() if '=' in t)
    base = {'MP_NETMODE': 'internet', 'PSPRECOMP_ADHOC_SERVER': server, 'PSPRECOMP_ADHOC_ROOM': room, 'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_NET_LINK_LOG': '1',
            'PSPRECOMP_NET_SIMLAG': a.simlag, 'PSPRECOMP_PAD_BACKGROUND': '1', 'MP_FPS': '30', 'MP_RS': '1',
            **({'PSPRECOMP_TEST_FAST_BOOT': '1', 'PSPRECOMP_TEST_FAST_COMM': '0'} if FAST else {}), **kv(a.extra)}
    m.PORT['A'], m.PORT['B'] = 9311, 9312
    A = make(a.a, 'A', out, dict(base, PSPRECOMP_ADHOC_PORT='48000', **kv(a.extra_a)))
    B = make(a.b, 'B', out, dict(base, PSPRECOMP_ADHOC_PORT='48008', **kv(a.extra_b)))
    ok = False
    try:
        A.start(); B.start()
        t0 = time.time()
        ok = walk(A, B, a.scale)
        log('in battle: %s after %.0f s' % (ok, time.time() - t0))
        if ok:
            time.sleep(8)
            subprocess.run([sys.executable, os.path.join(HERE, 'fight_drive.py'), str(a.secs), '9311', '9312'], timeout=a.secs + 120)
            time.sleep(4)
        else:
            for c in (A, B):
                c.shot(out, 'stuck') if isinstance(c, x.XCopy) else m.shot(c, out, 'stuck')
    finally:
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        A.stop(); B.stop()
        if relay:
            try: os.killpg(relay.pid, signal.SIGTERM)
            except OSError: pass
        for c in (A, B):
            open(out + '/log_%s_%s.txt' % (c.side, a.a if c is A else a.b), 'w').write(c.text())
    print('RESULT in_battle=%s out=%s' % (ok, out))


main()
