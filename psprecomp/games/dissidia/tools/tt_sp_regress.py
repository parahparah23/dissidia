#!/usr/bin/env python3
"""tt_sp_regress.py - ONE game process, single player: a Free-for-all (forfeited), then a real 5-member Group Battle Tag Team 2v2 (forfeited), then its lobby rows.

  tt_sp_regress.py --work DIR [--out DIR] [--env K=V ...]

Regression check `sp_group_regress` of tools/tagteam_test.py (--baseline). The rig is ffa_then_2v2.py's (PSPRECOMP_TEST_FB_THEN=ffa2v2: the runtime drives the real Quick Battle / Group Battle app through
the party records the menus write), plus a LOCAL spectator sink (tools/spectate_sink.py on 127.0.0.1, never the live server; PSPRECOMP_SPECTATE_OFFLINE=1 publishes the single player fight to it).
What it asserts (the fixes of 5-7 Dec; the opt-out env flag that makes each line FAIL in brackets):
  * the 2v2's Group Battle tally (test aids PSPRECOMP_TEST_TALLYLOG=1 `[TALLYROW]`, PSPRECOMP_TAGTEAM_TEST_BLANKROWS=1 = the enemy rows as an empty enemy party leaves them): every row of both records
    that the screen shows keeps / gets a character id, so retail draws icon and name, not just "Lv" [TALLYFILL_OLD]: no row of the written tally has char 0.
  * outfits: the 6 Dec memo decides each (side, character) once per match [LOOKPLAN_OLD]: `[LOOKPLAN]` lines, none repeated (the swap-twin outfit flip itself is not reproduced headless).
  * forfeit = a win for the other team [FORFEITWIN_OLD]: the human forfeits the 2v2 at full HP; the spectator RESULT (`[SPECSITE] ... ended ...: end_kind K winner team W`) names the CPU's team as winner
    (old: the HP / alive count, end_kind 2), and the local sink saw a RESULT with no [BAD] line.
  * single player Battle Lobby rows (test aid PSPRECOMP_TEST_LOBBYROWS=1 logs lobby_visible()'s rows at the rig's hand-overs): one CPU row (CPU FILL), no CPU STRENGTH row [SPCPUROWS_OLD], no Assist row.
Exit 0 = PASS, 1 = FAIL, 2 = could not run."""
import argparse
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import battle_test as bt  # noqa: E402

FORFEIT_FFA = (['start'], ['down'], ['down'], ['cross'], ['left'], ['cross'])   # pause > Forfeit > YES (Free-for-all menu)
FORFEIT_2V2 = FORFEIT_FFA


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--out', default=None)
    ap.add_argument('--env', action='append', default=[], metavar='K=V')
    a = ap.parse_args()
    out = os.path.abspath(a.out or os.path.join('/tmp', 'tt_sp_regress_%d' % os.getpid()))
    os.makedirs(out, exist_ok=True)
    work = os.path.abspath(a.work)
    for root, dirs, files in os.walk(os.path.join(work, 'ms0') if os.path.isdir(os.path.join(work, 'ms0')) else work):
        if 'cloud.ini' in files or 'cloud' in dirs:
            print('FAIL  the save dir holds cloud.ini / cloud/ (never in a test dir)')
            return 1
        break
    port = bt.free_port()
    sink_log = open(os.path.join(out, 'sink.log'), 'w')
    sink = subprocess.Popen([sys.executable, os.path.join(HERE, 'spectate_sink.py'), '--port', str(port), '--bind', '127.0.0.1', '--idle-exit', '600'], stdout=sink_log, stderr=subprocess.STDOUT)
    env = bt.fast_boot_env(cpu=31, stage=12)
    env.update({'PSPRECOMP_TAGTEAM': '1', 'PSPRECOMP_TAGTEAM_LOG': '1', 'PSPRECOMP_TEST_FB_THEN': 'ffa2v2', 'PSPRECOMP_TEST_PLAYER_CHAR': '24', 'PSPRECOMP_TEST_FB_2V2': '11,24,20,22,15',
                'PSPRECOMP_TEST_FB_2V2_CPU': '31', 'PSPRECOMP_NO_SAVE': '1', 'PSPRECOMP_SPECTATE_DEBUG': '1', 'PSPRECOMP_CLOUD': '0',
                'PSPRECOMP_SPECTATE_SERVER': '127.0.0.1:%d' % port, 'PSPRECOMP_SPECTATE_OFFLINE': '1',   # (a LOCAL sink only: never the live spectator server)
                'PSPRECOMP_TEST_TALLYLOG': '1', 'PSPRECOMP_TEST_LOBBYROWS': '1', 'PSPRECOMP_TAGTEAM_TEST_BLANKROWS': '1'})
    for kv in a.env:
        k, v = kv.split('=', 1)
        env[k] = v
    os.environ['BT_NO_FREEZE'] = '1'
    xp, disp = bt.start_xvfb()
    g = bt.Game(work, 30, out, disp, bt.free_port(), script=None, extra_env=env)
    lines, ok = [], True
    keep, state = [], {'pos': 0}
    KEYS = ('LOOKPLAN', 'SAMELOOK', 'FB2V2', 'setup bs=', '[LOBBY]', 'TALLYROW', 'tally', 'SPECSITE', 'TTLOBBYROWS', 'TTLOBBY]', 'CLOUD', '[TAGTEAM] t=', 'forfeit', 'group battle', 'TTGB')

    def pump():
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
        ok = ok and bool(cond)

    def walk(seq):
        for names in seq:
            g.press(*names)
            time.sleep(1.5)
    try:
        g.start()
        g.wait_log(r'Debug socket listening', 60)
        g.cmd('FF 120000 4')
        wait(r'\[FB2V2\] first battle', 120)
        wait(r'setup bs=', 120)
        time.sleep(10)
        g.cmd('FF 0')
        time.sleep(8)
        walk(FORFEIT_FFA)
        back, t0, tries = -1, time.time(), 1
        while time.time() - t0 < 240 and back < 0:   # the result screens: Cross until the app is back in its setup screen and the 2v2 is handed over
            time.sleep(4)
            if not g.alive():
                break
            pump()
            back = next((i for i, l in enumerate(keep) if '[FB2V2] back in the app' in l), -1)
            if back < 0:
                g.press('cross')
            if back < 0 and tries < 4 and time.time() - t0 > 30 * tries:
                tries += 1
                walk(FORFEIT_FFA)
        if back < 0:
            print('could not run: the first Free-for-all never ended')
            return 2
        g.cmd('FF 120000 4')
        wait(r'setup bs=', 200, back)   # the 2v2's setup
        for _ in range(80):             # the VS page needs Cross; stop when the fight's clock runs
            pump()
            if any(re.search(r'\[TAGTEAM\] t=[1-9]\.[0-9]+s', l) for l in keep[back:]):
                break
            g.press('cross')
            time.sleep(1.5)
        g.cmd('FF 0')
        time.sleep(10)                  # full HP on both sides: an HP / alive count has no winner
        n2 = len(keep)
        g.press('start'); time.sleep(1.5)
        try:
            g.shot().save(os.path.join(out, 'pause_2v2.png'))
        except Exception:  # noqa: BLE001
            pass
        walk(FORFEIT_2V2[1:])
        end = time.time() + 120
        while time.time() < end and not any('SPECSITE' in l and 'ended at tick' in l for l in keep[n2:]):   # the forfeit's result is booked
            time.sleep(2)
            pump()
        end = time.time() + 120
        while time.time() < end and not any(l.startswith('[TALLYROW] post') for l in keep[n2:]):   # the result screens up to the tally: Cross
            g.press('cross')
            time.sleep(4)
            pump()
        time.sleep(3)
        pump()
    except Exception as e:  # noqa: BLE001
        lines.append('FAIL  the run broke: %s' % e)
        ok = False
    finally:
        g.stop()
        xp.terminate()
        sink.terminate()
        sink_log.close()
    text = keep
    if any('[CLOUD] Google Drive sync on' in l for l in text):
        lines.append('FAIL  CLOUD SYNC WAS ON')
        ok = False
    cut = next((i for i, l in enumerate(text) if '[FB2V2] second battle' in l), None)
    first = text[:cut] if cut is not None else text
    second = text[cut:] if cut is not None else []
    # --- outfits decided once per match (6 Dec, LOOKPLAN_OLD=1: decided at every make from the living fighters, no [LOOKPLAN] line at all)
    lp = [re.search(r'\[LOOKPLAN\] t=\S+ side (\d+) char (\d+)', l) for l in second if '[LOOKPLAN]' in l]
    keys = [(m[1], m[2]) for m in lp if m]
    lines.append('outfit decisions of the 2v2: %s' % (', '.join('side %s char %s' % k for k in keys) or 'none'))
    check(keys and len(keys) == len(set(keys)), 'every (side, character) outfit is decided once for the match ([LOOKPLAN]; %d decisions, %d distinct)' % (len(keys), len(set(keys))))
    # --- the 2v2's tally
    rows = [l for l in second if l.startswith('[TALLYROW] post')]
    chars = {}
    for l in rows:
        m = re.match(r'\[TALLYROW\] post r(\d)\.(\d) char (\d+) level (\d+) -> (\d+)', l)
        if m:
            chars[(int(m[1]), int(m[2]))] = int(m[3])   # the last write wins
    lines.append('tally rows written (post): %s' % ', '.join('r%d.%d=%d' % (k[0], k[1], v) for k, v in sorted(chars.items())))
    check(len(chars) >= 2 and all(c > 0 for c in chars.values()), 'every tally row of both records has a character id, so retail draws its icon and name (%d rows, %d without a character)' % (len(chars), sum(1 for c in chars.values() if c == 0)))
    # --- forfeit = a win for the other team
    res = [l for l in second if 'SPECSITE' in l and 'ended at tick' in l]
    wt, ek = None, None
    if res:
        m = re.search(r'end_kind (\d+) winner team (-?\d+)', res[-1])
        wt = int(m[2]) if m else None
        ek = int(m[1]) if m else None
    hum = None
    for l in second:
        m = re.search(r'\[SPECSITE\].*human team (\d+)', l)
        if m:
            hum = int(m[1])
    lines.append('spectator RESULT: %s' % (res[-1][:140] if res else 'none'))
    check(res and wt is not None and wt >= 0 and ek == 1, 'the 2v2 forfeited at full HP: the spectator RESULT winner is the other team, decided (end_kind 1, not the HP count\'s 2): winner team %s, end_kind %s' % (wt, ek))
    sinkt = open(os.path.join(out, 'sink.log'), errors='replace').read()
    check('[BAD]' not in sinkt, 'the local spectator sink saw no [BAD] datagram')
    # --- single player Battle Lobby rows (logged by the rig at each hand-over, through the real lobby_visible())
    lr = [l for l in text if l.startswith('[TTLOBBYROWS]') and ' sp 1 ' in l]
    m1 = [l.split(': ', 1)[1] for l in lr if ' mode 1 ' in l]
    last = m1[-1] if m1 else ''
    lines.append('single player lobby rows (Team 2v2): ' + (last or 'none'))
    rw = last.split(',')
    check(bool(m1) and 'CPU FILL' in rw and 'CPU STRENGTH' not in rw and 'ASSIST' not in rw, 'the single player Battle Lobby has the CPU FILL row only (no CPU STRENGTH row, no Assist row)')
    # 13 Dec (user: "remove cpu fill option from FFA"; "the cursor starts at P2 ... should be P1"): the single player Free-for-all lobby has no CPU FILL / CPU STRENGTH row
    # (PSPRECOMP_TAGTEAM_FFAFILL_OLD=1 makes it fail). The players screen's P1 cursor ([FFACUR] log) is not reached by this rig (it skips the players screen).
    m3 = [l.split(': ', 1)[1] for l in lr if ' mode 3 ' in l]
    lines.append('single player lobby rows (Free-for-all): ' + (m3[-1] if m3 else 'none'))
    check(bool(m3) and all('CPU FILL' not in r.split(',') and 'CPU STRENGTH' not in r.split(',') for r in m3), 'the single player Free-for-all lobby has no CPU FILL / CPU STRENGTH row')
    print('\n'.join(lines))
    print('RESULT: ' + ('PASS' if ok else 'FAIL') + '  (logs in %s)' % out)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
