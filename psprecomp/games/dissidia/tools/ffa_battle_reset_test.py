#!/usr/bin/env python3
"""ffa_battle_reset_test.py - ONE game process plays a single player Free-for-all (fixed picks), forfeits it, and plays the same Free-for-all again; the second battle's early state must equal the first one's.

  ffa_battle_reset_test.py --work DIR [--out DIR] [--env K=V ...]

Regression check `sp_battle_reset` of tools/tagteam_test.py (--baseline). The rule it guards (9 Dec, user TODO "clear all tag-team state after every battle"): the N-th battle of an app run must behave exactly like
the first one (online a machine that played before and one that just launched run in lock-step, so any host-side leftover that decides a guest write is a desync: v0.1.36 FFA frame 4, ff1e1731, 66279cb6).
tt_battle_reset (tagteam.cpp, called by the battle setup hook right after g_battle_gen++) puts the per-battle tag state back to its start values.
How: PSPRECOMP_TEST_FB_THEN=ffa2ffa (tagteam_menu.cpp `fb_then_ffa`) with fixed picks (PSPRECOMP_TAGTEAM_FFA=4 + TEST_FFACUSTOM + TEST_FFACFG + TEST_FFAP1, CPU brains frozen) and PSPRECOMP_TAGTEAM_STATESIG=1:
`[TTSIG] battle N <when>: host H guest G` lines (tagteam.cpp tt_state_sig: a hash of the per-battle host state = ttser::battle, and of every fighter block's non-pointer words) at battle ages 2 and 120 ticks.
Checks: the second battle logs the same host and guest signatures as the first one (the first battle of a process is a fresh launch's battle), the same `[SUMUSED]` / `setup bs=` character lines, and
[TTRESET] ran for it. The model memory of the first battle is given back (#259): `[POOLGEN] setup: N KB ... freed` (the pool's total is no measure, it differs by 200 KB with the assists drawn); PSPRECOMP_TAGTEAM_NOPOOLSWEEP=1 in --env fails it.
The sound registry holds as many banks before the second battle as before the first; PSPRECOMP_TAGTEAM_VBANKFREE_OLD=1 in --env fails it.
The extras have pads (PSPRECOMP_TTLOCK_PADTEST=1), which are let go with their battle; PSPRECOMP_TTLOCK_STALEPAD_OLD=1 in --env fails it.
PSPRECOMP_TAGTEAM_BATTLERESET_OLD=1 in --env: the old behaviour (the host signature differs: FAIL).
Exit 0 = PASS, 1 = FAIL, 2 = could not run (the first battle never ended)."""
import argparse
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import battle_test as bt  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--out', default=None)
    ap.add_argument('--env', action='append', default=[], metavar='K=V')
    a = ap.parse_args()
    out = os.path.abspath(a.out or os.path.join('/tmp', 'ffa_battle_reset_%d' % os.getpid()))
    os.makedirs(out, exist_ok=True)
    work = os.path.abspath(a.work)
    for root, dirs, files in os.walk(os.path.join(work, 'ms0') if os.path.isdir(os.path.join(work, 'ms0')) else work):
        if 'cloud.ini' in files or 'cloud' in dirs:
            print('FAIL  the save dir holds cloud.ini / cloud/ (never in a test dir)')
            return 1
        break
    env = bt.fast_boot_env(cpu=31, stage=12)
    env.update({'PSPRECOMP_TAGTEAM': '1', 'PSPRECOMP_TAGTEAM_LOG': '1', 'PSPRECOMP_TEST_FB_THEN': 'ffa2ffa', 'PSPRECOMP_TEST_PLAYER_CHAR': '24', 'PSPRECOMP_NO_SAVE': '1',
                'PSPRECOMP_SPECTATE_DEBUG': '1', 'PSPRECOMP_CLOUD': '0',
                'PSPRECOMP_TAGTEAM_FFA': '4', 'PSPRECOMP_TAGTEAM_TEST_FFACUSTOM': '1', 'PSPRECOMP_TAGTEAM_TEST_FFACFG': '22,255;15,255;20,255', 'PSPRECOMP_TAGTEAM_TEST_FFAP1': '24,255',
                'PSPRECOMP_TAGTEAM_STATESIG': '1', 'PSPRECOMP_SNDREG_LOG': '1', 'PSPRECOMP_TTLOCK_PADTEST': '1'})   # fixed picks (no random mains / tag-ins), frozen CPU brains (BT_NO_FREEZE unset)
    for kv in a.env:
        k, v = kv.split('=', 1)
        env[k] = v
    os.environ.pop('BT_NO_FREEZE', None)
    xp, disp = bt.start_xvfb()
    g = bt.Game(work, 30, out, disp, bt.free_port(), script=None, extra_env=env)
    lines = []
    ok = True
    keep, state = [], {'pos': 0}
    KEYS = ('FB2V2', 'setup bs=', 'CLOUD', '[SUMUSED] side', '[TTSIG]', '[TTRESET]', 'chars', '[POOLGEN]', '[SNDREG]', 'is human-driven: controller', 'STALE PAD', '] portrait of char')

    def pump():
        """new log lines (own offset; only the interesting ones are kept: the log is large)"""
        try:
            with open(g.log, 'rb') as f:
                f.seek(state['pos'])
                data = f.read()
        except OSError:
            return
        cut = data.rfind(b'\n') + 1
        state['pos'] += cut
        keep.extend(l for l in data[:cut].decode(errors='replace').splitlines() if any(k in l for k in KEYS))

    def wait(rx, timeout, start=0):
        end = time.time() + timeout
        r = re.compile(rx)
        while time.time() < end:
            pump()
            for i in range(start, len(keep)):
                if r.search(keep[i]):
                    return i
            if not g.alive():
                break
            time.sleep(0.5)
        raise RuntimeError('timeout waiting for /%s/' % rx)

    def check(cond, msg):
        nonlocal ok
        lines.append(('PASS  ' if cond else 'FAIL  ') + msg)
        ok = ok and cond
    try:
        g.start()
        g.wait_log(r'Debug socket listening', 60)
        g.cmd('FF 120000 4')
        wait(r'\[FB2V2\] first battle', 120)
        wait(r'setup bs=', 120)
        g.cmd('FF 0')                                    # (forfeit early: a long fight can end in a KO instead, a different result flow)
        wait(r'\[TTSIG\] battle 1 age>=120', 120)
        time.sleep(2)
        for names in (['start'], ['down'], ['down'], ['cross'], ['left'], ['cross']):   # pause > Forfeit > YES
            g.press(*names)
            time.sleep(1.5)
        back = -1
        t0 = time.time()
        tries = 1
        while time.time() - t0 < 240 and back < 0:       # the result screens: Cross until the app is back in its setup screen and the second FFA is handed over
            time.sleep(4)
            if not g.alive():
                break
            pump()
            back = next((i for i, l in enumerate(keep) if '[FB2V2] back in the app' in l), -1)
            if back < 0:
                g.press('cross')
            if back < 0 and tries < 4 and time.time() - t0 > 30 * tries:   # a press of the forfeit walk was lost (loaded host): walk it again
                tries += 1
                for names in (['start'], ['down'], ['down'], ['cross'], ['left'], ['cross']):
                    g.press(*names)
                    time.sleep(1.5)
        if back < 0:
            print('could not run: the first Free-for-all never ended')
            return 2
        g.cmd('FF 120000 4')
        wait(r'setup bs=', 200, back)                    # the second battle's setup
        t0 = time.time()
        while time.time() - t0 < 120:                    # the VS page needs Cross; wait for the second battle's age>=120 signature
            pump()
            if any('[TTSIG] battle' in l and 'age>=120' in l for l in keep[back:]) and sum('age>=120' in l for l in keep) >= 2:
                break
            g.press('cross')
            time.sleep(1.5)
        t0 = time.time()
        while time.time() - t0 < 25 and sum('] portrait of char' in l for l in keep[back:]) < sum('] portrait of char' in l for l in keep[:back]):   # the extras come in later than that on a busy machine
            time.sleep(1)
            pump()
    except Exception as e:  # noqa: BLE001
        lines.append('FAIL  the run broke: %s' % e)
        ok = False
    finally:
        g.stop()
        xp.terminate()
    text = keep
    if any('[CLOUD] Google Drive sync on' in l for l in text):
        lines.append('FAIL  CLOUD SYNC WAS ON')
        ok = False
    cut = next((i for i, l in enumerate(text) if '[FB2V2] second battle' in l), None)
    second = text[cut:] if cut is not None else []
    check(any('is human-driven' in l for l in text) and not any('STALE PAD' in l for l in text), "a tag extra's pad slot is let go when its battle ends")
    freed = [re.search(r'\((load [1-9]\d*, spawn \d+, portrait [1-9]\d*) blocks\)', l) for l in second if '[POOLGEN] setup:' in l]
    check(any(freed), 'the first battle\'s model and portrait blocks were freed at the second setup')
    ports = [len({re.search(r'of char (\d+)', l).group(1) for l in part if '] portrait of char' in l and 'sprite 00000000' not in l}) for part in (text[:cut], second)]
    check(ports[0] > 0 and ports[0] == ports[1], 'the big panel can show the extras in the second battle too (portraits made: %d, %d)' % tuple(ports))   # (26 Dec, user: "im locked on to WoL but its showing the wrong retail hud")
    # the sound banks in the registry when a Free-for-all is handed over: the same before both (the tagged-in fighters' "(rare)" voice banks stayed, with freed data)
    used = [next((int(m.group(1)) for l in reversed(text[:next((i for i, l in enumerate(text) if '[FB2V2] %s battle' % w in l), 0)]) for m in [re.search(r'(\d+) of 32 used', l)] if m), None) for w in ('first', 'second')]
    rare = sum(1 for l in text[:cut] if "[voice](rare)'" in l)
    check(rare > 0 and used[0] is not None and used[0] == used[1], 'no sound bank of the first battle stayed registered (%s before it, %s after; %d rare voice banks loaded)' % (used[0], used[1], rare))
    if not any('setup bs=' in l for l in second):
        lines.append('FAIL  the second Free-for-all never started (no second setup line)')
        print('\n'.join(lines))
        print('RESULT: FAIL  (logs in %s)' % out)
        return 1
    first = text[:cut]
    sig = re.compile(r'\[TTSIG\] battle (\d+) (age>=\d+): host (\w+) guest (\w+)')

    def sigs(ls):
        d = {}
        for l in ls:
            m = sig.search(l)
            if m:
                d[m.group(2)] = (m.group(3), m.group(4))
        return d
    s1, s2 = sigs(first), sigs(second)
    lines.append('first battle %s / second battle %s' % (s1, s2))
    check(len(s1) == 2 and len(s2) == 2, 'both battles logged both [TTSIG] lines (%d, %d)' % (len(s1), len(s2)))
    for k in sorted(s1):
        if k in s2 and k == 'age>=2':   # (age>=120 is informational: the CPU fighters' brains run from the game's time-seeded LCG in single player, so later ticks differ run to run)
            check(s1[k][0] == s2[k][0], 'host state signature at %s equal (%s vs %s)' % (k, s1[k][0], s2[k][0]))
            check(s1[k][1] == s2[k][1], 'guest fighter signature at %s equal (%s vs %s)' % (k, s1[k][1], s2[k][1]))
    if not any(e.startswith('PSPRECOMP_TAGTEAM_BATTLERESET_OLD') for e in a.env):
        check(any('[TTRESET]' in l for l in second), 'tt_battle_reset ran for the second battle')
    rx = re.compile(r'\[SUMUSED\] side (\d): slot fighter char -?\d+ -> \d+, summon uses 0 -> 1')
    u1 = sorted({m.group(1) for l in first for m in [rx.search(l)] if m})
    u2 = sorted({m.group(1) for l in second for m in [rx.search(l)] if m})
    check(u1 == u2, 'same summon-use lines in both battles (%s / %s)' % (u1, u2))
    print('\n'.join(lines))
    print('RESULT: ' + ('PASS' if ok else 'FAIL') + '  (logs in %s)' % out)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
