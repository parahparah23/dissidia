#!/usr/bin/env python3
"""ffa_banter_test.py - ONE game process plays a single player Free-for-all and then a second one; fails when the second battle's start banters (the extras P3 / P4) come after the "vs <fighter>" display, or (9 Dec) when its slot fighters get no fresh summon use.

  ffa_banter_test.py --work DIR [--out DIR] [--env K=V ...]

Regression check `sp_ffa_banter_order` of tools/tagteam_test.py (--baseline). The bug (7 Dec, user: the banter lines of P3 / P4 played after the "VS" announcement): spawn_hold() (tagteam.cpp, the one
spawn gate of 6 Dec) kept the start partners' load back as "grace after the last one" for its 6 s cap in the SECOND battle of an app run: its "last busy" stamp was a battle age left by the first battle's
end (the age restarts), cleared only by a later tick. The partners then came after the retail intro's 1100 -> 1110 shot, where the banters are no longer put in front of the "vs" display. The first battle of a process was
always fine. How: PSPRECOMP_TEST_FB_THEN=ffa2ffa (tagteam_menu.cpp `fb_then_ffa`; like ffa_then_2v2.py's ffa2v2, but the second battle is a Free-for-all again). The first battle is forfeited through the pause menu.
Checks on the second battle (the log after `[FB2V2] second battle`): `intro script .. -> ..: the retail flow is held` is logged, no [SPAWNHOLD] for a late call-in, at least two `banter of` lines, every one before
`banters over: the retail intro goes on (vs display after them)`, and that line comes at a battle age of < 14 s. PSPRECOMP_TAGTEAM_SPAWNGEN_OLD=1 in --env: the old behaviour (FAIL).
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
    out = os.path.abspath(a.out or os.path.join('/tmp', 'ffa_banter_%d' % os.getpid()))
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
                'PSPRECOMP_TAGTEAM_TEST_SUMZERO': '1'})   # slot fighters start with 0 summon uses, as online
    for kv in a.env:
        k, v = kv.split('=', 1)
        env[k] = v
    os.environ['BT_NO_FREEZE'] = '1'
    xp, disp = bt.start_xvfb()
    g = bt.Game(work, 30, out, disp, bt.free_port(), script=None, extra_env=env)
    lines = []
    ok = True
    keep, state = [], {'pos': 0}
    KEYS = ('FB2V2', 'setup bs=', 'banter of', 'banters over', 'the retail flow is held', 'SPAWNHOLD', 'CLOUD', '[SUMUSED] side')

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
        time.sleep(10)                                   # the intro; the fight runs
        g.cmd('FF 0')
        time.sleep(8)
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
        for _ in range(120):                             # the VS page needs Cross: pressed while waiting; stop at the banters' end, or once two banters have played (old behaviour: no "banters over" line)
            pump()
            sec = [l for l in keep[back:]]
            if any('banters over' in l for l in sec) or sum('banter of' in l for l in sec) >= 2:
                break
            g.press('cross')
            time.sleep(1.5)
        time.sleep(3)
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
    if not any('setup bs=' in l for l in second):
        lines.append('FAIL  the second Free-for-all never started (no second setup line)')
        print('\n'.join(lines))
        print('RESULT: FAIL  (logs in %s)' % out)
        return 1
    held = [l for l in second if 'the retail flow is held' in l]
    ban = [i for i, l in enumerate(second) if 'banter of' in l]
    over = [i for i, l in enumerate(second) if 'banters over: the retail intro goes on' in l]
    spawn = [l for l in second if 'SPAWNHOLD' in l and 'late call-in' in l]
    lines.append('second battle: %d banter line(s), %d "banters over", %d hold line(s), %d late call-in SPAWNHOLD line(s)' % (len(ban), len(over), len(held), len(spawn)))
    check(bool(held), 'the retail intro is held for the start banters (intro script change, "the retail flow is held")')
    check(not spawn, 'the start partners are not held back by the spawn gate (%s)' % (spawn[0][:130] if spawn else 'no SPAWNHOLD line'))
    check(len(ban) >= 2, 'both extras (P3 / P4) play a banter (%d)' % len(ban))
    check(bool(over) and bool(ban) and max(ban) < over[0], 'every banter comes before the vs display ("banters over: the retail intro goes on")')
    m = re.search(r't=([\d.]+)s banters over', second[over[0]]) if over else None
    check(bool(m) and float(m.group(1)) < 14.0, 'the banters are over at a battle age of %s s (< 14: before retail\'s vs text would have come)' % (m.group(1) if m else '?'))
    # the summon-use bookkeeping (sum_track) was reset only when bs moved, and bs is at the same address every battle,
    # so the 2nd battle of an app run gave its slot fighters no fresh summon use when the same character stood in the
    # slot (a fresh launch did). Every side whose slot fighter got "summon uses 0 -> 1" in the first battle must get it
    # again in the second.
    first = text[:cut] if cut is not None else []
    rx = re.compile(r'\[SUMUSED\] side (\d): slot fighter char -?\d+ -> \d+, summon uses 0 -> 1')
    s1 = sorted({m.group(1) for l in first for m in [rx.search(l)] if m})
    s2 = sorted({m.group(1) for l in second for m in [rx.search(l)] if m})
    check(bool(s1) and set(s1) <= set(s2), 'the second battle gives the slot fighters a fresh summon use like the first (sides %s, then %s)' % (','.join(s1) or '-', ','.join(s2) or '-'))
    print('\n'.join(lines))
    print('RESULT: ' + ('PASS' if ok else 'FAIL') + '  (logs in %s)' % out)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
