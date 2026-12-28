#!/usr/bin/env python3
"""N-copy (default 5) Group Battle on this host, every copy in Party A with the work folder's save (the host's "Ender" save), to check the tag-in
order: the KO list knocks out side 0's slot fighter again and again and the log shows who comes in ([TTCPU] side N order, [TTLOCK] order entry).
Copy i picks the character i-th from the right of the default one (MP_RIGHT_n), so the characters' order differs from the join order.
  mp_party5.py --work DIR [--n 5] [--out DIR] [--secs 150] [--slot N] [--env 'K=V ...']"""
import argparse, os, re, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mp_test as m
import xdev_test as x

SIDES = 'ABCDEFGH'

def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--work', required=True); ap.add_argument('--n', type=int, default=5)
    ap.add_argument('--out', default=None); ap.add_argument('--secs', type=float, default=150)
    ap.add_argument('--slot', type=int, default=20); ap.add_argument('--env', default='')
    ap.add_argument('--rights', default='', help='comma list: presses of Right on the character picker per copy (default 4,3,2,1,0 ...)')
    ap.add_argument('--kolist', default='slot0:30,slot0:50,slot0:70,slot0:90,slot0:110')
    a = ap.parse_args(argv)
    work = os.path.abspath(os.path.expanduser(a.work))
    out = os.path.abspath(a.out or os.path.expanduser('~/dissidia/tt/mpp5'))
    os.makedirs(out, exist_ok=True)
    n = a.n; sides = SIDES[:n]
    rights = [int(x) for x in a.rights.split(',')] if a.rights else [n - 1 - i for i in range(n)]
    for i, s in enumerate(sides):
        m.PORT[s] = 9700 + 2 * a.slot + i
    udp = 48200 + 64 * a.slot
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    copies = []
    for i, s in enumerate(sides):
        env = {'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_TAGTEAM_LOG': '1', 'PSPRECOMP_TTLOCK_LOG': '1', 'PSPRECOMP_TAGTEAM_KOLIST': a.kolist, 'PSPRECOMP_TAGTEAM_KOLIST_NAT': '1',
               'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME': '1', 'PSPRECOMP_ADHOC_SPAN': '4', 'MP_NETMODE': 'lan', 'MP_FPS': '30', 'MP_FILL': '1',
               'PSPRECOMP_ADHOC_PORT': str(udp + 8 * i), 'PSPRECOMP_TAGTEAM_STARTSLOT': '', **kv(a.env)}
        env.pop('PSPRECOMP_TAGTEAM_STARTSLOT')
        env['PSPRECOMP_ADHOC_PEERS'] = ','.join('127.0.0.1:%d' % (udp + 8 * j) for j in range(n) if j != i)
        copies.append(m.Copy(s, work, out, env))
    try:
        for c in copies: c.start(); time.sleep(4)
        m.SCALE = m.load_scale()
        for c in copies: m.wait(lambda c=c: 'Debug socket listening' in c.text(), 120, 'debug socket ' + c.side)
        for c in copies:
            end = time.time() + 150
            while not ('list dialog opened' in c.text() or 'complete: mode=4' in c.text()):
                if time.time() > end: raise RuntimeError('save list never opened ' + c.side)
                c.press('cross', gap=1.0)
            time.sleep(0.6); c.press('cross')
        for c in copies: m.wait(lambda c=c: 'complete: mode=4 result=0x00000000' in c.text(), 90, 'save load ' + c.side)
        m.nap(15)
        for c in copies: c.press('down', 'down', 'cross', gap=1.2)
        m.nap(2)
        for c in copies: c.press('up', 'cross', gap=1.2)          # Tag Team Battle
        m.nap(2)
        for c in copies: c.press('cross', gap=1.2)                # Mode Select: Team 2 vs 2 (the host's lobby decides)
        m.nap(4)
        A, others = copies[0], copies[1:]
        A.press('cross'); m.nap(4)                                # Create Room
        for c in others: c.press('down', 'down', 'cross'); m.nap(6)   # Search
        for c in others: c.press('cross'); m.nap(5)               # request entry
        for c in copies: m.shot(c, out, 'joined')
        A.press('up', 'cross'); m.nap(2)                          # Start Group Battle -> YES
        A.press('cross'); m.nap(8)
        for c in copies: c.press('cross', gap=1.0); m.nap(2)      # everybody Party A
        m.nap(12)
        for c in copies: m.shot(c, out, 'party')
        if '[TTFMT] battle format dialog answered' not in A.text(): A.press('cross')
        m.nap(5)
        for c in copies: m.shot(c, out, 'setup')
        for c in copies: c.press('cross', gap=2.0)
        for i, c in enumerate(copies):
            if rights[i]: c.press(*(['right'] * rights[i]), gap=0.5)
            c.press('cross', gap=1.5)
        for c in copies: c.press('cross', gap=3.0)
        x.lobby_down(copies, out)
        for c in copies: m.shot(c, out, 'before_enter')
        A.press('up', 'up', 'up', 'up', 'up', gap=0.5); m.shot(A, out, 'a_row1')
        A.press('l', gap=2.0); m.shot(A, out, 'a_cpu1')
        A.press('cross', gap=2.0); m.shot(A, out, 'a_cpu2')
        m.nap(3)
        x.lobby_down([A], out); m.shot(A, out, 'a_ready')
        for c in copies: c.press('cross', gap=0.2)
        end = time.time() + 150
        while time.time() < end:
            busy = [c for c in copies if not any(k in c.text() for k in m.IN_BATTLE)]
            if not busy: break
            m.nap(3)
            for c in busy:
                if c is not A and x.gb_state(c) and x.gb_state(c)[1:] != (5, 7): x.lobby_down([c], out, 10)
                c.press('cross', gap=0.1)
        else:
            for c in copies: m.shot(c, out, 'fail')
            raise RuntimeError('the battle never started')
        print('[mp_party5] in battle', file=sys.stderr)
        end = time.time() + a.secs
        while time.time() < end:
            m.exercise(copies[0], copies[1], 5)
    except RuntimeError as e:
        print('FAIL: %s' % e)
    finally:
        for c in copies: c.stop()
    for c in copies:
        t = c.text()
        print('== %s' % c.side)
        for l in t.splitlines():
            if re.search(r'side [01] order:|order entry|DESYNC|\[TTCPU\] battle setup', l): print(l[:200])
    return 0

if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
