#!/usr/bin/env python3
"""controller_test.py - controller identification, Steam Input duplicates and remapping, on this host with fake pads (uinput, fake_pad.py).

  controller_test.py [ident|flow|steam|remap|remapkeys|all] [--work DIR] [--out DIR]

Each scenario starts fake pads (psprecomp/games/dissidia/tools/fake_pad.py) and boots the game headless (fast_start's menu-free start, BT_GPU=1 where there is no
display) with SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT limited to the fake pads' VID/PID (the host's real pads are never opened), then checks the log:
  ident   [PAD] connected lines for an Xbox pad, the ROG Ally identities (0b05:1abe, 0b05:1b4c) and an unknown pad without any SDL mapping (generic fallback)
  flow    a button / trigger press reaches the game as the right PSP button word ([KEYS] lines, PSPRECOMP_KEY_LOG)
  steam   a Steam Input virtual pad (28de:11ff) together with the real pad behind it: no double input; without a Steam launch SDL leaves the virtual one out
  remap   Settings > Controls > Controller Layout: capture by pad button, swap, timeout, saved to settings.ini, the game sees the new layout, screenshots
  remapkeys   Keyboard Controls: capture by key (events pushed by PSPRECOMP_TEST_SDL_EVENTS), Esc / click on Cancel, saved, the game sees it
Prints PASS / FAIL per check; exit 1 when one failed. Uses the work folder's save read-only (copied, saving blocked).
"""
import argparse
import os
import re
import subprocess
import sys
import threading
import time
import queue

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import battle_test as bt  # noqa: E402
import fast_start as fs  # noqa: E402
from fake_pad import FakePad, PROFILES  # noqa: E402

RESULTS = []


def check(name, ok, detail=''):
    RESULTS.append((name, ok))
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', name, ('  (' + detail + ')') if detail and not ok else ''), flush=True)


class Session:
    """one game run with a driver thread: waits for log lines (a blocking tail -F, no polling) and sends pad events"""

    def __init__(self, work, out, env, seconds, events=None):
        self.work, self.out, self.env, self.seconds = os.path.abspath(work), os.path.abspath(out), dict(env), seconds
        os.makedirs(self.out, exist_ok=True)
        self.lines, self.q, self.port = [], queue.Queue(), None
        self.events = events
        self.err = None

    def _tail(self, logf):
        open(logf, 'a').close()
        p = subprocess.Popen(['tail', '-n', '+1', '-F', logf], stdout=subprocess.PIPE, text=True, errors='replace')
        self.tailp = p
        for l in p.stdout:
            l = l.rstrip('\n')
            self.lines.append(l)
            m = re.search(r'Debug socket listening on port (\d+)', l)
            if m:
                self.port = int(m.group(1))
            self.q.put(l)

    def wait(self, pattern, timeout=60):
        rx = re.compile(pattern)
        for l in self.lines:   # already seen
            if rx.search(l) and not getattr(self, '_skip', None) == l:
                pass
        end = time.time() + timeout
        while True:
            try:
                l = self.q.get(timeout=max(0.1, end - time.time()))
            except queue.Empty:
                raise RuntimeError('timeout waiting for /%s/' % pattern)
            if rx.search(l):
                return l

    def shot(self, name):
        import socket
        with socket.create_connection(('127.0.0.1', self.port), timeout=15) as s:
            s.sendall(('V ' + os.path.join(self.out, name) + '\n').encode())
            return s.makefile('rb').readline().decode(errors='replace').strip()

    def run(self, driver):
        args = argparse.Namespace(mode='1v1', work=self.work, out=self.out, boot='direct', player='squall', cpu=None, partner=None, enemy2=None, stage=None, stage_index=None,
                                  rules=None, judge=None, strength=None, party_save=False, env=['%s=%s' % kv for kv in self.env.items()], fps=30)
        env = fs.build_env(args)
        env['PSPRECOMP_NO_SAVE'] = '1'
        env['PSPRECOMP_SPECTATE_DEBUG'] = '1'
        script = os.path.join(self.out, 'script.txt')
        with open(script, 'w') as f:
            f.write('%d quit\n' % ((self.seconds + 6) * 1000))
        os.environ['BT_NO_FREEZE'] = '1'
        os.environ['BT_BOOT'] = 'direct'
        logf = os.path.join(self.out, 'run_30.log')
        if os.path.exists(logf):
            os.remove(logf)
        t = threading.Thread(target=self._tail, args=(logf,), daemon=True)
        t.start()

        def drv():
            try:
                driver(self)
            except Exception as e:   # noqa: BLE001
                self.err = e
        d = threading.Thread(target=drv, daemon=True)
        d.start()
        ns = argparse.Namespace(work=self.work, script=script, fps=30, out=self.out, char='squall', timeout=300, ff=True, ff_menus=4,
                                direct=os.path.abspath(fs.WALK), env=env, stage=12, record=None, watch=None, shots=None)
        try:
            bt.run(ns)
        except Exception as e:   # noqa: BLE001
            print('run ended:', e)
        d.join(timeout=5)
        self.tailp.terminate()
        t.join(timeout=2)
        if self.err:
            print('driver error:', self.err)
        return self.lines


def except_list(profiles):
    return ','.join(sorted({PROFILES[p]['vid'] and '0x%04x/0x%04x' % (PROFILES[p]['vid'], PROFILES[p]['pid']) for p in profiles}))


BASE_ENV = {'PSPRECOMP_PAD_LOG': '1', 'PSPRECOMP_KEY_LOG': '1', 'PSPRECOMP_PAD_BACKGROUND': '1'}


def keys_after(lines, start_pat):
    """the [KEYS] masks logged after the first line matching start_pat"""
    out, on = [], False
    for l in lines:
        if not on and re.search(start_pat, l):
            on = True
        m = re.search(r'\[KEYS\] buttons 0x([0-9a-f]+)', l)
        if on and m:
            out.append(int(m.group(1), 16))
    return out


def scen_ident(a):
    profiles = ['xbox', 'ally', 'ally-x', 'generic']
    pads = [FakePad(p) for p in profiles]
    try:
        env = dict(BASE_ENV, SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=except_list(profiles))
        s = Session(a.work, os.path.join(a.out, 'ident'), env, 12)
        lines = s.run(lambda s: s.wait(r'\[TEST\] battle started', 90))
    finally:
        for p in pads:
            p.close()
    con = [l for l in lines if l.startswith('[PAD] connected')]
    print('\n'.join(con))
    check('ident: 4 pads logged', len(con) == 4, str(len(con)))
    for vp, tag in (('045e:028e', 'xbox'), ('0b05:1abe', 'ally'), ('0b05:1b4c', 'ally-x'), ('1234:5678', 'generic')):
        l = next((x for x in con if 'vid:pid=' + vp in x), '')
        check('ident: %s has vid:pid, guid, type, mapping' % tag, bool(l) and 'guid=' in l and 'sdl_type=' in l and ('mapping=' in l) and 'mapping=no mapping' not in l, l[:200])
    g = next((x for x in con if '1234:5678' in x), '')
    check('ident: the unknown pad gets a generic fallback mapping', 'generic-fallback' in g, g[:200])
    check('ident: the log says what the unmapped joystick was', any('had no controller mapping: using a generic' in l for l in lines))
    check('ident: the database loaded', any('built-in controller database' in l and 'mappings' in l for l in lines))


def scen_flow(a):
    from evdev import ecodes as e  # noqa: F401
    profiles = ['ally', 'generic']
    pads = {p: FakePad(p) for p in profiles}
    try:
        env = dict(BASE_ENV, SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=except_list(profiles), PSPRECOMP_P1_CONTROLLER='any')

        def drv(s):
            s.wait(r'\[TEST\] battle started', 90)
            ally, gen = pads['ally'], pads['generic']
            ally.tap('BTN_A'); ally.tap('BTN_B'); ally.tap('BTN_X'); ally.tap('BTN_Y'); ally.tap('BTN_TL'); ally.tap('BTN_TR'); ally.tap('BTN_START'); ally.tap('BTN_SELECT')
            ally.axis('ABS_Z', 255); time.sleep(0.2); ally.axis('ABS_Z', 0); time.sleep(0.2)
            ally.axis('ABS_RZ', 255); time.sleep(0.2); ally.axis('ABS_RZ', 0); time.sleep(0.2)
            ally.tap('BTN_THUMBR')
            ally.hat(0, -1); time.sleep(0.2); ally.hat(0, 0); time.sleep(0.2)
            s.lines.append('--- generic')
            gen.tap('BTN_TRIGGER'); gen.tap('BTN_THUMB'); gen.tap('BTN_THUMB2'); gen.tap('BTN_TOP'); gen.tap('BTN_TOP2'); gen.tap('BTN_PINKIE')
            gen.hat(1, 0); time.sleep(0.2); gen.hat(0, 0); time.sleep(0.3)
        s = Session(a.work, os.path.join(a.out, 'flow'), env, 70)
        lines = s.run(drv)
    finally:
        for p in pads.values():
            p.close()
    i = lines.index('--- generic') if '--- generic' in lines else len(lines)
    ally = [m for m in keys_after(lines[:i], r'battle started') if m]
    exp = [0x4000, 0x2000, 0x8000, 0x1000, 0x0100, 0x0200, 0x0008, 0x0001, 0x1000000, 0x2000000]   # LT / RT are the lock-on: the game reads the lock-left / lock-right command
    check('flow (Ally, xpad layout): A B X Y LB RB Start Select LT RT -> Cross Circle Square Triangle L R Start Select lock-left lock-right', ally[:10] == exp, '%s' % [hex(x) for x in ally[:12]])
    check('flow (Ally): D-pad up (hat) -> Up', 0x0010 in ally, '%s' % [hex(x) for x in ally])
    check('flow (Ally): R3 acts as camera re-center, not a PSP button', ally.count(0) == 0 and not any(x & 0xf0ff0000 for x in ally))
    gen = [m for m in keys_after(lines[i:], r'--- generic') if m]
    check('flow (unknown pad, generic mapping): buttons 0-5 -> Cross Circle Square Triangle L R', gen[:6] == [0x4000, 0x2000, 0x8000, 0x1000, 0x0100, 0x0200], '%s' % [hex(x) for x in gen])
    check('flow (unknown pad): hat right -> Right', 0x0020 in gen)


def scen_steam(a):
    # 1: launched by Steam: the Deck's pad (real, 28de:1205) and Steam's virtual pad (28de:11ff) at once, plus a real Xbox pad
    profiles = ['deck', 'steam-virtual', 'xbox']
    pads = {p: FakePad(p) for p in profiles}
    try:
        env = dict(BASE_ENV, SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=except_list(profiles), SteamGameId='12345', SteamDeck='1', PSPRECOMP_P1_CONTROLLER='any')

        def drv(s):
            s.wait(r'\[TEST\] battle started', 90)
            s.lines.append('--- virtual A')
            pads['steam-virtual'].tap('BTN_A')
            s.lines.append('--- deck B (the real one: ignored)')
            pads['deck'].tap('BTN_B')
            s.lines.append('--- xbox X (the real pad behind the virtual one: ignored)')
            pads['xbox'].tap('BTN_X')
            s.lines.append('--- end')
            time.sleep(0.3)
        s = Session(a.work, os.path.join(a.out, 'steam1'), env, 60)
        lines = s.run(drv)
    finally:
        for p in pads.values():
            p.close()
    con = [l for l in lines if l.startswith('[PAD] connected')]
    print('\n'.join(con))
    check('steam (launched by Steam): all three pads logged, the virtual one marked', len(con) == 3 and sum('steam_virtual=yes' in x for x in con) == 1, str(len(con)))
    check('steam: ALLOW_STEAM_VIRTUAL_GAMEPAD set by us', any('ALLOW_STEAM_VIRTUAL_GAMEPAD=1' in l for l in lines))
    check('steam: the real Deck pad is ignored (virtual one forwards it)', any(re.match(r'\[PAD\] ignoring ".*Deck.*" \(id \d+\): Steam Input already forwards', l) for l in lines))
    sec = lambda t, u: [m for m in keys_after(lines[lines.index(t):lines.index(u)], re.escape(t)) if m] if t in lines and u in lines else None  # noqa: E731
    check('steam: the virtual pad plays (A -> Cross)', sec('--- virtual A', '--- deck B (the real one: ignored)') == [0x4000], str(sec('--- virtual A', '--- deck B (the real one: ignored)')))
    check('steam: the real Deck pad adds no second input', sec('--- deck B (the real one: ignored)', '--- xbox X (the real pad behind the virtual one: ignored)') == [], str(sec('--- deck B (the real one: ignored)', '--- xbox X (the real pad behind the virtual one: ignored)')))
    # 2: PSPRECOMP_STEAM_REAL_PADS=keep: the real pads count too
    pads = {p: FakePad(p) for p in ['steam-virtual', 'xbox']}
    try:
        env = dict(BASE_ENV, SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=except_list(['steam-virtual', 'xbox']), SteamGameId='12345', PSPRECOMP_STEAM_REAL_PADS='keep')

        def drv2(s):
            s.wait(r'\[TEST\] battle started', 90)
            s.lines.append('--- xbox X')
            pads['xbox'].tap('BTN_X')
            s.lines.append('--- end')
            time.sleep(0.3)
        s = Session(a.work, os.path.join(a.out, 'steam2'), env, 40)
        lines = s.run(drv2)
    finally:
        for p in pads.values():
            p.close()
    check('steam (PSPRECOMP_STEAM_REAL_PADS=keep): the real pad counts', sec('--- xbox X', '--- end') == [0x8000], str(sec('--- xbox X', '--- end')))
    # 3: not launched by Steam: SDL leaves the virtual pad out (the real pad is used alone)
    pads = {p: FakePad(p) for p in ['steam-virtual', 'xbox']}
    try:
        env = dict(BASE_ENV, SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=except_list(['xbox']))
        for k in ('SteamGameId', 'SteamAppId', 'SteamDeck'):
            os.environ.pop(k, None)

        def drv3(s):
            s.wait(r'\[TEST\] battle started', 90)
            s.lines.append('--- xbox X')
            pads['xbox'].tap('BTN_X')
            s.lines.append('--- end')
            time.sleep(0.3)
        s = Session(a.work, os.path.join(a.out, 'steam3'), env, 40)
        lines = s.run(drv3)
    finally:
        for p in pads.values():
            p.close()
    con = [l for l in lines if l.startswith('[PAD] connected')]
    check('steam (no Steam launch): only the real pad is opened', len(con) == 1 and 'steam_virtual=no' in con[0], '%d lines' % len(con))
    check('steam (no Steam launch): the log has the hints (IGNORE_DEVICES, ALLOW_STEAM_VIRTUAL_GAMEPAD ...)', any('ALLOW_STEAM_VIRTUAL_GAMEPAD=' in l and 'Steam launch: no' in l for l in lines))


def scen_remap(a):
    profiles = ['ally']
    pads = {p: FakePad(p) for p in profiles}
    out = os.path.join(a.out, 'remap')
    try:
        env = dict(BASE_ENV, SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=except_list(profiles), PSPRECOMP_P1_CONTROLLER='any', PSPRECOMP_TEST_OPEN_PAGE='padmap:9')

        def drv(s):
            ally = pads['ally']
            s.wait(r'\[SETTINGS\] menu open', 120)
            time.sleep(1.5)
            s.shot('padmap_page.tga')
            ally.hat(0, 1); time.sleep(0.12); ally.hat(0, 0); time.sleep(0.25)   # info row -> Cross
            ally.tap('BTN_A')   # confirm: waiting for a button
            s.wait(r'remap: waiting for a controller button for Cross', 10)
            time.sleep(0.8)
            s.shot('padmap_capture.tga')
            ally.tap('BTN_X')   # Cross <- X (Square swaps to A)
            s.wait(r'remap: Cross: ', 10)
            time.sleep(1.0)
            s.shot('padmap_after_swap.tga')
            # a second capture that nobody answers: it ends by itself (timeout) and changes nothing
            ally.tap('BTN_A')
            s.wait(r'remap: waiting for a controller button for Cross', 10)
            t0 = time.time()
            s.wait(r'remap ended: Timed out', 15)
            s.lines.append('--- timeout after %.1f s' % (time.time() - t0))
            time.sleep(0.5)
            s.shot('padmap_timeout.tga')
            ally.tap('BTN_MODE')   # Guide closes the menu
            s.wait(r'\[SETTINGS\] menu closing', 10)
            time.sleep(1.5)
            s.lines.append('--- game')
            ally.tap('BTN_X'); ally.tap('BTN_A'); ally.tap('BTN_B'); ally.axis('ABS_Z', 255); time.sleep(0.2); ally.axis('ABS_Z', 0); time.sleep(0.3)
            s.lines.append('--- end')
        s = Session(a.work, out, env, 50)
        lines = s.run(drv)
    finally:
        for p in pads.values():
            p.close()
    ini = open(os.path.join(out, 'settings_30.ini')).read()
    print(ini)
    check('remap: capture dialog opened', any('remap: waiting for a controller button for Cross' in l for l in lines))
    check('remap: X captured for Cross, Square swapped to A', re.search(r'^pad\.[0-9a-f]+=a:8000,x:4000$', ini, re.M) is not None, ini)
    check('remap: [PAD] layout line logged', any('[PAD] layout' in l for l in lines))
    w = [l for l in lines if l.startswith('--- timeout')]
    check('remap: an unanswered capture ends by itself after ~8 s', bool(w) and 7.0 <= float(re.search(r'after ([0-9.]+)', w[0]).group(1)) <= 10.5, str(w))
    g = [m for m in keys_after(lines, r'--- game') if m]
    check('remap: in game X = Cross, A = Square, B = Circle, LT = Dodge still', g[:4] == [0x4000, 0x8000, 0x2000, 0x4200], str([hex(x) for x in g]))


def scen_remapkeys(a):
    out = os.path.join(a.out, 'remapkeys')
    os.makedirs(out, exist_ok=True)
    ev = os.path.join(out, 'events.txt')
    with open(ev, 'w') as f:
        f.write('\n'.join([
            '17000 key Return down', '17100 key Return up',          # Cross row: wait for a key
            '18500 key J down', '18600 key J up',                    # Cross <- J
            '20000 key Return down', '20100 key Return up',          # again ...
            '21000 key Escape down', '21100 key Escape up',          # Esc cancels
            '22000 key Return down', '22100 key Return up',          # again ...
            '23500 mouse 240 176 down', '23600 mouse 240 176 up',    # a click on Cancel
            '24500 key F1 down', '24600 key F1 up',                  # close the menu
            '25500 key J down', '25700 key J up',                    # J twice
            '26000 key J down', '26300 key J up',                    # J = Cross in game
            '26600 key X down', '26900 key X up',                    # X: Cross was swapped away: nothing now (Return / J / X were Cross keys; X is free)
            '27200 key Z down', '27500 key Z up']) + '\n')
    env = dict(BASE_ENV, SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT='0x1234/0x0001', PSPRECOMP_TEST_OPEN_PAGE='keys:9', PSPRECOMP_TEST_SDL_EVENTS=ev)

    def drv(s):
        s.wait(r'\[SETTINGS\] menu open', 120)
        time.sleep(1.0)
        s.shot('keys_page.tga')
        s.wait(r'remap: waiting for a key for Cross', 20)
        time.sleep(0.5)
        s.shot('keys_capture.tga')
        s.wait(r'remap: Cross: J', 20)
        time.sleep(1.0)
        s.shot('keys_after.tga')
        s.wait(r'menu closing', 30)
        s.lines.append('--- game')
        time.sleep(4)
        s.lines.append('--- end')
    s = Session(a.work, out, env, 60)
    lines = s.run(drv)
    ini = open(os.path.join(out, 'settings_30.ini')).read()
    print(ini)
    check('remap keys: capture waits for a key', any('waiting for a key for Cross' in l for l in lines))
    check('remap keys: J captured for Cross (the old Cross keys X and Return stay: they only lose the action when J replaces ALL of them)', any('[KEYS] Cross <- J' in l for l in lines))
    check('remap keys: saved as keymap=', re.search(r'^keymap=', ini, re.M) is not None, ini)
    n = sum(1 for l in lines if 'waiting for a key for Cross' in l)
    check('remap keys: Esc and a click on Cancel both end a capture', n == 3 and sum(1 for l in lines if '[KEYS] Cross <-' in l) == 1)
    g = [m for m in keys_after(lines, r'--- game') if m]
    check('remap keys: in game J = Cross; X (rebound away) does nothing; Z = Circle', g == [0x4000, 0x4000, 0x2000], str([hex(x) for x in g]))


SC = {'ident': scen_ident, 'flow': scen_flow, 'steam': scen_steam, 'remap': scen_remap, 'remapkeys': scen_remapkeys}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('scenario', nargs='?', default='all', choices=list(SC) + ['all'])
    p.add_argument('--work', default=os.path.expanduser('~/dissidia/work_faststart'))
    p.add_argument('--out', default='/tmp/controller_test')
    a = p.parse_args()
    if not os.environ.get('BT_GPU') and not os.environ.get('BT_DISPLAY'):
        os.environ['BT_GPU'] = '1'
    for n in (list(SC) if a.scenario == 'all' else [a.scenario]):
        print('=== %s' % n, flush=True)
        SC[n](a)
    bad = [n for n, ok in RESULTS if not ok]
    print('%d checks, %d failed' % (len(RESULTS), len(bad)))
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
