#!/usr/bin/env python3
"""link_cycle_test.py - the online link layer after a match, many times in a row (9 Dec, branch link-queue; tag-team.md "Online link layer").

Two copies on this host go through one online Group Battle (mp_fast.walk_fast), then N cycles of: the battle ends (LOWHP aid), the Cross presses leave the result screens, the
Group Battle app comes back on its own (state 0 .. 37 in the app trace) and
  --kind post     the app must reach its setup screen without a rescue (the old POSTBATTLE white screen: the app's ready barrier never finished)
  --kind rematch  the same, then both copies pick a fighter again and Enter Battle (the old REMATCHLINK white screen in app state 38)
  --kind leave    the same, then the host presses Disconnect (Circle, Circle, YES): the member's dialog, both apps leave (app state 49, the old LEAVEWATCH white screen), the
                  Group Battle menu comes back, the room is made again, the member joins, the battle starts again
Each cycle is judged by the log: the next battle started, no `[LINKQUEUE] BAD` line (the net object lost its owner), none of the old rescue lines (`[POSTBATTLE]`, `[LEAVEWATCH]`,
`[REMATCHLINK] ... reported`), NETSYNC 0 mismatched frames in every battle. Exit 1 when a cycle failed. Needs the build's APP trace (set here).

  link_cycle_test.py --work W --kind rematch --cycles 10 [--mode team2|plain] [--slot N] [--out DIR] [--env 'K=V K=V'] [--secs-battle 20]

`--env PSPRECOMP_NET_SIMLAG=100,20,1` = a laggy lossy link; `--env PSPRECOMP_LINKQUEUE_OLD=1` = the old behaviour (the test must then fail or need its rescues).
"""
import argparse
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mp_test as m  # noqa: E402
import mp_fast as f  # noqa: E402


class Cp(m.Copy):
    """A copy whose text() holds only what the log got after the last mark() (so a later cycle never sees an earlier cycle's lines)."""
    off = 0

    def mark(self):
        try:
            self.off = os.path.getsize(self.log)
        except OSError:
            self.off = 0

    def text(self):
        try:
            with open(self.log, 'rb') as fh:
                fh.seek(self.off)
                return fh.read().decode(errors='replace')
        except OSError:
            return ''

    def full(self):
        try:
            with open(self.log, errors='replace') as fh:
                return fh.read()
        except OSError:
            return ''


def now():
    return time.strftime('%H:%M:%S')


def log(msg):
    print('[link_cycle] %s %s' % (now(), msg), file=sys.stderr, flush=True)


def app_states(c):
    return [int(x) for x in re.findall(r'\[APPST\] poll \d+ app \S+ P \S+ state (\d+) ', c.text())]


def back_at_setup(c):
    """The app restarted (state 0) and reached its setup screen (37) after the mark."""
    st = app_states(c)
    return 0 in st and 37 in st[st.index(0):]


def wait_until(pred, timeout, what, again=None, every=3.0):
    sc = m.SCALE
    end = time.time() + timeout * sc
    nxt = time.time() + every * sc
    while time.time() < end:
        if pred():
            return time.time()
        if again and time.time() >= nxt:
            nxt = time.time() + every * sc
            again()
        time.sleep(0.3)
    raise RuntimeError('timeout: ' + what)


def netsync_bad(cs):
    bad = []
    for c in cs:
        for mm in re.finditer(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', c.full()):
            if int(mm.group(2)):
                bad.append('%s: %s' % (c.side, mm.group(0)))
    return bad


def red_flags(cs):
    out = []
    for c in cs:
        t = c.text()
        for pat in (r'\[LINKQUEUE\] BAD[^\n]*', r'\[POSTBATTLE\][^\n]*', r'\[LEAVEWATCH\][^\n]*', r'\[REMATCHLINK\] the app waited[^\n]*', r'\[HANGDUMP\][^\n]*'):
            for mm in re.finditer(pat, t):
                out.append('%s: %s' % (c.side, mm.group(0)[:160]))
    return out


def in_battle(c):
    return any(x in c.text() for x in m.IN_BATTLE)



PICKED = [False]


def start_battle_from_setup(cs, S, shots, plain=False):
    """The setup screen (app state 37) on every copy: pick a fighter again, Enter Battle, 'Next' on the opponent pages until the lock-step runs (walk_fast's tail)."""
    both = cs
    nrow = {c.side: len(re.findall(r"is this player's own", c.text())) for c in both}
    if not f.pick_old():   # the setup screen logs its [TTGB] state only on a change: move each copy's mark back to its last state line, so pick_fighters sees the current state
        for c in both:
            try:
                with open(c.log, 'rb') as fh:
                    data = fh.read()
                k = data.rfind(b'[TTGB] setup screen')
                if k >= c.off - 200000 and k >= 0:
                    c.off = min(c.off, k)
            except OSError:
                pass
    if not f.pick_old():   # every copy at once, each press timed by its [TTGB] setup screen state; the Player Select cursor starts on the last pick
        if plain:   # (the plain Group Battle logs no player row, which pick_fighters waits for)
            f.pick_plain(S, both, timeout=60, rights={c.side: 1 for c in both})
        else:
            f.pick_fighters(S, both, rights={c.side: 1 for c in both}, timeout=60)   # (one Right: another fighter each cycle, both copies the same: a mirror pick every cycle)
    for c in (both if f.pick_old() else []):
        S.press(c, 'cross', gap=2.2 * m.SCALE)    # the first slot -> Player Select (its cursor starts on the character picked last time: Right takes the next one)
        S.press(c, *(('down', 'up') if PICKED[0] else ('right',)), gap=0.5 * m.SCALE)   # (the cursor starts on the last pick, or on a blank cell the first time: Right takes the first character, Down / Up keeps the same one every later time)
        S.press(c, 'cross', gap=1.6 * m.SCALE)    # the character
        S.press(c, 'cross', gap=1.0 * m.SCALE)    # YES
    for c in (both if f.pick_old() else []):
        wait_until(lambda c=c: len(re.findall(r"is this player's own", c.text())) > nrow[c.side], 40, 'the player row (%s)' % c.side, lambda c=c: S.press(c, 'cross', 'cross', 'right', 'cross', 'cross', gap=1.0 * m.SCALE), 8)   # (retry: if the pick was refused or dropped, take the next character)
    PICKED[0] = True
    time.sleep(1.5)
    import xdev_test as x
    x.lobby_cursor(both, None, time.time() + 60 * m.SCALE)   # (checked: a Down lost in a slow frame left the cursor on another row)
    for c in both:
        S.press(c, 'cross')
    for c in both:
        c.mark()   # (the battle's own lines only)
    end = time.time() + 120 * m.SCALE
    while time.time() < end:
        busy = [c for c in both if not in_battle(c)]
        if not busy:
            return
        time.sleep(1.5)
        for c in busy:
            c.press('cross', gap=0.1)
    raise RuntimeError('the battle never started')


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--mode', choices=('team2', 'plain'), default='team2')
    ap.add_argument('--kind', choices=('post', 'rematch', 'leave'), default='rematch')
    ap.add_argument('--cycles', type=int, default=3)
    ap.add_argument('--out', default=os.path.join(os.getcwd(), 'link_cycle_out'))
    ap.add_argument('--env', default='')
    ap.add_argument('--slot', type=int, default=6, help='port slot: debug ports 9760 + 8N, UDP 49600 + 64N')
    ap.add_argument('--ff', type=int, default=4)
    ap.add_argument('--lowhp', type=int, default=15, help='PSPRECOMP_TAGTEAM_DEBUG_LOWHP: every fighter at 300 HP at this battle second (the fight ends by itself)')
    ap.add_argument('--battle-timeout', type=float, default=400, help='seconds a battle may take before the app is back (host load scaled)')
    ap.add_argument('--keep', action='store_true')
    a = ap.parse_args(argv)
    out = os.path.abspath(os.path.expanduser(a.out))
    os.makedirs(out, exist_ok=True)
    work = os.path.abspath(os.path.expanduser(a.work))
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    m.configure_fast(a.mode)
    udp = 49600 + 64 * a.slot
    names = 'AB'
    for k, s in enumerate(names):
        m.PORT[s] = 9760 + 8 * a.slot + k
    ports = [udp + 8 * k for k in range(2)]
    cs = []
    for k, s in enumerate(names):
        peers = ','.join('127.0.0.1:%d' % p for q, p in enumerate(ports) if q != k)
        e = {'PSPRECOMP_ADHOC_SPAN': '4', 'PSPRECOMP_ADHOC_PORT': str(ports[k]), 'PSPRECOMP_ADHOC_PEERS': peers, 'PSPRECOMP_TEST_APPTRACE': '1',
             'PSPRECOMP_TAGTEAM_DEBUG_LOWHP': str(a.lowhp), **kv(a.env)}
        if a.kind == 'leave':   # a room made again has no CPU fill (the host's lobby record is not restored): nobody fights, the first fighter is knocked out at 20 s to end the match
            e.setdefault('PSPRECOMP_TAGTEAM_LOG', '1'); e.setdefault('PSPRECOMP_TAGTEAM_KOLIST', 'slot0:20')
        if k == 0:
            e.setdefault('MP_FILL', '1')
        cs.append(Cp(s, work, out, e))
    A, B = cs
    S = f.Steps(m, cs, a.ff, out)
    fails, results = [], []
    try:
        for c in cs:
            c.start()
            time.sleep(0.4)
        f.walk_fast(m, A, B, 0.0, a.mode if a.mode != 'plain' else None, None, a.ff)
        for c in cs:
            c.mark()   # (nothing before the first battle counts)
        for cyc in range(1, a.cycles + 1):
            t0 = time.time()
            try:
                # 1. the battle ends by itself; Cross leaves the result screens; the app restarts (state 0) and reaches its setup screen without a rescue
                def cross_all():
                    for c in cs:
                        if 0 in app_states(c):   # (back already: a Cross would open its Player Select while a slower device still leaves the battle)
                            continue
                        try:
                            c.press('cross', gap=0.1)
                        except OSError:
                            pass
                def settled():
                    return all(back_at_setup(c) for c in cs)
                wait_until(lambda: all(0 in app_states(c) for c in cs), a.battle_timeout, 'the app restarts after the battle', cross_all, 3.0)
                wait_until(settled, 60, 'the app reaches its setup screen (state 37) with no rescue')   # (no more Cross: it would open Player Select)
                tb = time.time() - t0
                if netsync_bad(cs):
                    raise RuntimeError('NETSYNC mismatch: ' + '; '.join(netsync_bad(cs)))
                bad = red_flags(cs)
                if bad:
                    raise RuntimeError('rescue / bad owner lines: ' + ' | '.join(bad[:3]))
                if a.kind == 'post':
                    # no second battle in this kind: the next cycle needs one, so it is made all the same (that is the rematch path, judged only by "a battle starts")
                    pass
                time.sleep(2.0)
                for c in cs:   # (a Cross that landed late, before a remote copy's log arrived, opened Player Select: back to the setup screen)
                    if (app_states(c) or [37])[-1] == 41:
                        S.press(c, 'circle', gap=1.5)
                if a.kind == 'leave':
                    for c in cs:
                        c.mark()
                    for attempt in range(5):   # Player Select -> (Circle) setup screen -> (Circle) the Disconnect question -> YES; what screen the copy is on is read from the app trace
                        st = (app_states(A) or [37])[-1]
                        if st == 41:
                            S.press(A, 'circle', gap=1.5)
                            st = 37
                            time.sleep(1.0)
                            if (app_states(A) or [41])[-1] == 41:
                                continue
                        S.press(A, 'circle', gap=1.5)
                        S.press(A, 'left', gap=0.6)
                        S.press(A, 'cross', gap=0.6)
                        try:
                            wait_until(lambda: 49 in app_states(A) or 'left group' in A.text(), 12, 'host left the room', None)
                            break
                        except RuntimeError:
                            m.shot(A, out, 'leave_retry%d' % attempt)
                    wait_until(lambda: 49 in app_states(A) or 'left group' in A.text(), 5, 'host left the room', None)
                    wait_until(lambda: 49 in app_states(B), 40, 'the member leaves too (app state 49, the old LEAVEWATCH hang)', lambda: S.press(B, 'cross', gap=0.2), 3.0)
                    time.sleep(3.0)
                    for c in cs:
                        c.mark()
                    f.walk_fast(m, A, B, 0.0, a.mode if a.mode != 'plain' else None, None, a.ff, reentry=True)
                    for c in cs:
                        c.mark()
                else:
                    for c in cs:
                        c.mark()
                    start_battle_from_setup(cs, S, None, a.mode == 'plain')
                    for c in cs:
                        c.mark()
                    if a.ff:
                        for c in cs:
                            c.cmd('FF 0')
                results.append((cyc, 'ok', time.time() - t0, tb))
                log('cycle %d/%d %s: ok (battle + return %.0f s, cycle %.0f s)' % (cyc, a.cycles, a.kind, tb, time.time() - t0))
            except Exception as ex:   # noqa: BLE001
                results.append((cyc, 'FAIL ' + str(ex), time.time() - t0, 0))
                fails.append(cyc)
                log('cycle %d FAILED: %s' % (cyc, ex))
                for c in cs:
                    m.shot(c, out, 'fail%02d' % cyc)
                break
        bad = netsync_bad(cs)
        if bad:
            fails.append(-1)
            log('NETSYNC mismatches: ' + '; '.join(bad))
        sync = []
        for c in cs:
            ls = re.findall(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', c.full())
            sync.append('%s: %s' % (c.side, ('last %s compared, %s mismatched' % ls[-1]) if ls else 'no NETSYNC line'))
        log('NETSYNC ' + ' | '.join(sync))
        # [MIRRORLOOK]: every battle's per-side model entries (setup +0xF3A) must be the same on every copy (retail's
        # mirror-outfit dedupe kept each machine's own side: different model files per machine, the line-ups diverged at
        # a rematch).
        models = {c.side: re.findall(r'\[TAGTEAM\] setup block: side0 rec char \d+ lvl \d+ model (\d+) look \d+, side1 rec char \d+ lvl \d+ model (\d+)', c.full()) for c in cs}
        ref = models[cs[0].side]
        diff = [(i + 1, ref[i], models[c.side][i] if i < len(models[c.side]) else None, c.side) for c in cs[1:] for i in range(len(ref)) if i >= len(models[c.side]) or models[c.side][i] != ref[i]]
        if diff:
            fails.append(-2)
            log('MODELS differ between the copies (battle, %s, other, copy): %s' % (cs[0].side, diff[:6]))
        else:
            log('models (side 0 / side 1) the same on every copy in all %d battles: %s' % (len(ref), ref))
        skipped = sum(len(re.findall(r'\[LINKQUEUE\] net owner pop', c.full())) for c in cs)
        log('double-finish pops skipped (the fixed case): %d' % skipped)
        for r in results:
            print('cycle %d: %s (%.0f s)' % (r[0], r[1], r[2]))
        print('RESULT %s: %d cycles ok of %d' % ('PASS' if not fails and len(results) == a.cycles else 'FAIL', sum(1 for r in results if r[1] == 'ok'), a.cycles))
        return 0 if not fails and len(results) == a.cycles else 1
    finally:
        if not a.keep:
            for c in cs:
                c.stop()


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
