#!/usr/bin/env python3
"""mp_group5v5.py - a whole RETAIL Group Battle (no tag team), N copies all human, N/2 in Party A and N/2 in Party B, played to its tally screen.

  mp_group5v5.py --work DIR [--n 10] [--out DIR] [--slot N] [--ko-frame 240] [--env 'K=V ...']      (lock-step; PSPRECOMP_ROLLBACK=1 in --env: rollback netcode)

The lobby is walked by mp_fast.walk_fast_n (real ad-hoc room, retail setup screen, Tournament). Every fight is ended by PSPRECOMP_NETLINK_TEST_KO at lock-step
frame --ko-frame, fighter slot 0, 1, 0, 1 ... (alternating losers: N-1 fights, the most there can be, and everybody fights). Checked: every fight starts on every
copy (2 fighters, N-2 watchers), is KO'd with the same loser and pair on every copy, the winner stays and the next member of the loser's party comes in; after
the last one every copy shows the retail result scene with the final tally ([TALLYSCREEN], test aid PSPRECOMP_TEST_TALLYLOG), Cross leaves it, no DESYNC.
Each step has its own time limit; a failure names the fight, the phase and the copies. PSPRECOMP_NETLINK_TEST_KO_SKIP=<n> (--env): fight n's KO is not applied.
(Retail fights have no NETSYNC counter: "in step" is the pad link's own state check, compared every 10th frame.)
Exit 0 = PASS, 1 = FAIL."""
import argparse
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mp_fast  # noqa: E402
import mp_test as m  # noqa: E402
import xdev_test as x  # noqa: E402

START_RE = re.compile(r'\[NETLINK\] battle starts: (watching|player 0|player 1), announcing \(tag (\w+)')
LINK_RE = re.compile(r'\[NETLINK\] (?:linked with the other fighter|watching on the leader)')
KO_RE = re.compile(r'\[NETLINK\] test KO: slot (\d) .*chars (-?\d+) (-?\d+), (\d+) checks agreed')
TALLY_RE = re.compile(r'\[TALLYSCREEN\] char/wins/flags \| party 0:([^|]*)\| party 1:(.*)')


class Fail(Exception):
    pass


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--n', type=int, default=10)
    ap.add_argument('--out', default=os.path.join(os.getcwd(), 'mp_group5v5_out'))
    ap.add_argument('--slot', type=int, default=20)
    ap.add_argument('--ko-frame', type=int, default=0, help='default 240; 900 without the short-intro save (a long intro)')
    ap.add_argument('--env', default='')
    a = ap.parse_args(argv)
    rb = 'PSPRECOMP_ROLLBACK=1' in a.env.split()
    work, out, n = os.path.abspath(os.path.expanduser(a.work)), os.path.abspath(a.out), a.n
    os.makedirs(out, exist_ok=True)
    sides = 'ABCDEFGHIJ'[:n]
    udp = 49600 + 64 * a.slot   # (copies past the 8th: ports outside the slot's own range, as mp_menus.py)
    ports = [udp + 8 * k if k < 8 else 56000 + 64 * a.slot + 8 * (k - 8) for k in range(n)]
    kv = dict(p.split('=', 1) for p in a.env.split() if '=' in p)
    short = os.environ.get('TT_SHORT_SAVE', os.path.expanduser('~/dissidia/saves/laptop/ms0'))   # "Movie at Battle Start: Short" on the host: no long intros
    quick = os.path.isdir(os.path.join(short, 'PSP', 'SAVEDATA'))
    ko_frame = a.ko_frame or (240 if quick else 900)
    m.configure_fast('plain')
    cs = []
    for k, s in enumerate(sides):
        m.PORT[s] = 9760 + 8 * a.slot + k if k < 8 else 9300 + 8 * a.slot + (k - 8)
        e = {'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_NET_LINK_LOG': '1', 'PSPRECOMP_NETLINK_TEST_KO': str(ko_frame), 'PSPRECOMP_NETLINK_TEST_KO_SLOT': 'alt',
             'PSPRECOMP_TEST_TALLYLOG': '1', 'PSPRECOMP_ROLLBACK': '0',   # (retail Group Battle runs rollback by default: --env PSPRECOMP_ROLLBACK=1) 'MP_FPS': '30', 'PSPRECOMP_ADHOC_SPAN': '4', 'PSPRECOMP_ADHOC_PORT': str(ports[k]),
             'PSPRECOMP_ADHOC_PEERS': ','.join('127.0.0.1:%d' % p for q, p in enumerate(ports) if q != k)}
        if k == 0 and quick:
            e['MP_SAVE'] = short
        cs.append(m.Copy(s, work, out, {**e, **kv}))
    x.PARTY_B = tuple(range(1, n, 2))   # A, C, E ...: Party A (slot 0), B, D, F ...: Party B (slot 1)
    fails, t0 = [], time.time()

    def say(msg):
        print('%s  (+%.0f s)' % (msg, time.time() - t0), flush=True)

    def check(cond, msg):
        say(('PASS  ' if cond else 'FAIL  ') + msg)
        if not cond:
            fails.append(msg)
        return cond

    def fast(x_):
        for c in cs:
            try:
                c.cmd('FF 90000 %d' % x_ if x_ else 'FF 0')
            except OSError:
                pass

    def step(what, done, limit, press=False, after={}):
        """Wait until done(copy) on every copy; press: Cross (result screens, opponent pages) on the copies that are not there yet."""
        end, nxt = time.time() + limit * m.SCALE, time.time() + 1.0
        while True:
            texts = {c.side: c.text() for c in cs}
            busy = [c for c in cs if not done(texts[c.side][after.get(c.side, 0):])]
            for c in cs:
                for rx, bad in x.PLAIN_BAD + ((r'[^\n]*DESYNC[^\n]*', 'DESYNC'),):
                    hit = re.search(rx, texts[c.side])
                    if hit:
                        raise Fail('%s: %s on copy %s: %s' % (what, bad, c.side, hit.group(0)[:200]))
                if c.proc.poll() is not None:
                    raise Fail('%s: copy %s exited (%s)' % (what, c.side, c.proc.returncode))
            if not busy:
                return texts
            if time.time() > end:
                for c in cs:
                    m.shot(c, out, 'stuck')
                raise Fail('%s: not reached in %.0f s on copy %s (%s)' % (what, limit * m.SCALE, ' '.join(c.side for c in busy),
                                                                          '; '.join('%s last: %s' % (c.side, (re.findall(r'\[(?:NETLINK|TTGB|TALLYSCREEN|ADHOC)\][^\n]*', texts[c.side]) or ['-'])[-1][:90]) for c in busy[:3])))
            if press and time.time() >= nxt:
                nxt = time.time() + 1.5
                for c in busy:
                    try:
                        c.cmd('B %X 120' % m.BTN['cross'])
                    except OSError:
                        pass
            time.sleep(0.5)

    try:
        for c in cs:
            c.start()
            time.sleep(0.4)
        try:
            # one character per row of a party (the parties alternate A, B, A, B): with rights i the 7th copy on wrapped onto its own party's picks, the host refused them
            mp_fast.walk_fast_n(m, cs, 'plain', out, rights={c.side: i // 2 for i, c in enumerate(cs)})
        except RuntimeError as ex:
            for c in cs:
                m.shot(c, out, 'stuck')
            raise Fail('lobby (%d copies): %s' % (n, ex))
        say('PASS  lobby: %d copies are in fight 1' % n)
        half = n // 2
        lost, wins, chars, pair = {0: [], 1: []}, {}, {}, None
        for k in range(1, n):
            tag = 'fight %d/%d' % (k, n - 1)
            step('%s stuck in phase START' % tag if k == 1 else 'fight %d/%d stuck in phase FINISH (knocked out, but fight %d did not start)' % (k - 1, n - 1, k),
                 lambda t: len(START_RE.findall(t)) >= k and len(LINK_RE.findall(t)) >= k, 90, press=k > 1)
            fast(0)
            say('      fight %d/%d is on on every copy' % (k, n - 1))
            texts = step('%s stuck in phase KO (no knockout)' % tag, lambda t: len(KO_RE.findall(t)) >= k, 90)
            roles = {c.side: START_RE.findall(texts[c.side])[k - 1] for c in cs}
            kos = {c.side: KO_RE.findall(texts[c.side])[k - 1] for c in cs}
            agreed = {s: int(v[3]) for s, v in kos.items()}
            kos = {s: v[:3] for s, v in kos.items()}
            if len(set(kos.values())) != 1 or len({r[1] for r in roles.values()}) != 1:
                raise Fail('%s: the copies disagree: KO (slot, chars) %s, battle tag %s' % (tag, kos, {s: r[1] for s, r in roles.items()}))
            if rb:   # (rollback fighters compare inside the engine: only the watchers count)
                agreed = {s: v for s, v in agreed.items() if roles[s][0] == 'watching'}
            check(all(agreed.values()), '%s: state checks agreed before the KO on every %s (fewest %d, mismatched none)' % (tag, 'watcher' if rb else 'copy', min(agreed.values(), default=0)))
            slot, ch = int(kos['A'][0]), (int(kos['A'][1]), int(kos['A'][2]))
            players = sorted((r[0], s) for s, r in roles.items() if r[0] != 'watching')
            if [p[0] for p in players] != ['player 0', 'player 1']:
                raise Fail('%s: fighters %s, wanted one player 0, one player 1 and %d watchers' % (tag, players, n - 2))
            now = tuple(p[1] for p in players)
            for i, s in enumerate(now):
                if sides.index(s) % 2 != i or chars.setdefault(s, ch[i]) != ch[i]:
                    raise Fail('%s: copy %s fights as player %d with character %d (its party %d, its character %s)' % (tag, s, i, ch[i], sides.index(s) % 2, chars.get(s)))
            if slot != (k - 1) % 2:
                raise Fail('%s: slot %d was KO\'d, wanted %d' % (tag, slot, (k - 1) % 2))
            if pair and (now[1 - (slot ^ 1)] != pair[1 - (slot ^ 1)] or now[slot ^ 1] in lost[slot ^ 1]):
                raise Fail('%s: pair %s after %s (the winner stays, the loser\'s next member comes in)' % (tag, now, pair))
            loser = now[slot]
            lost[slot].append(loser)
            wins[now[1 - slot]] = wins.get(now[1 - slot], 0) + 1
            say('PASS  %s: %s (char %d) vs %s (char %d), %s KO\'d, the same on all %d copies' % (tag, now[0], ch[0], now[1], ch[1], loser, n))
            pair = now
            fast(4)
        check(len(chars) == n, 'every one of the %d players fought (%s)' % (n, ' '.join(sorted(chars))))
        check(len(lost[0]) == half or len(lost[1]) == half, '%d fights, Party A lost %d of %d, Party B %d of %d' % (n - 1, len(lost[0]), half, len(lost[1]), half))

        def tally(t):
            r = TALLY_RE.findall(t)
            if not r:
                return None
            return [[tuple((int(p.split('/')[0]), int(p.split('/')[1]), int(p.split('/')[2], 16)) for p in side.split())] for side in r[-1]]

        def final(t):   # the result scene's rows with one party all fallen
            tl = tally(t)
            return bool(tl) and any(tl[p][0] and len(tl[p][0]) == half and all(row[2] & 2 for row in tl[p][0]) for p in (0, 1))

        texts = step('after fight %d: stuck before the retail TALLY screen' % (n - 1), final, 90, press=True)
        fast(0)
        time.sleep(4.0 * m.SCALE)   # (the rows slide in)
        for c in cs:
            m.shot(c, out, 'tally')
        texts = {c.side: c.text() for c in cs}
        tls = {c.side: tally(texts[c.side]) for c in cs}
        check(len({str(t) for t in tls.values()}) == 1, 'every copy shows the same tally')
        want = [[(chars[s], wins.get(s, 0), s in lost[p]) for s in sides[p::2]] for p in (0, 1)]
        got = [[(r[0], r[1], bool(r[2] & 2)) for r in tls['A'][p][0]] for p in (0, 1)]
        say('tally (character/wins/fell), copy A: party A %s | party B %s' % tuple(' '.join('%d/%d/%d' % r for r in side) for side in got))
        check([sorted(s) for s in got] == [sorted(s) for s in want], 'the tally\'s %d rows have the right characters, wins and falls (wanted %s)' % (n, want))
        check(all(len(START_RE.findall(t)) == n - 1 for t in texts.values()), 'no further fight started after the %dth' % (n - 1))
        step('the TALLY screen was not left with Cross', lambda t: re.search(r'\[TTGB\] setup screen|matching \d+ started|\[PARTYSEL\] up', t) is not None, 60, press=True, after={s: len(t) for s, t in texts.items()})
        time.sleep(3.0)
        for c in cs:
            m.shot(c, out, 'after')
        say('PASS  every copy left the tally screen with Cross')
        for c in cs:
            t = c.text()
            mm = re.findall(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', t)
            differ = re.findall(r'state after frame \d+ differs|check at frame \d+ differs|\[ROLLBACK\] resync from frame', t)
            check((not mm or int(mm[-1]) == 0) and not differ and 'DESYNC' not in t, 'copy %s: in step (differing state checks / resyncs %d%s)' % (c.side, len(differ), ', NETSYNC mismatched %s' % mm[-1] if mm else ''))
    except Fail as ex:
        check(False, str(ex))
    finally:
        for c in cs:
            c.stop()
    say('RESULT: ' + ('FAIL' if fails else 'PASS'))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
