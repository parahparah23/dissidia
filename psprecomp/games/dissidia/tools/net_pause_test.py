#!/usr/bin/env python3
"""net_pause_test.py - pause on disconnect (runtime/net_pause.cpp), two copies on this host, fast online start.

  net_pause_test.py --work A --work-b B --case reconnect|timeout [--mode team2|plain] [--drop-at 6] [--drop-len 12] [--pause-s 28] [--slot N] [--out DIR]

Copy A's network drops every packet (PSPRECOMP_TEST_NETDROP=<at>:<len>, seconds after the battle's first frame). Expected:
  reconnect: both copies log `[NETPAUSE] ... paused for everyone`, a screenshot of each shows the countdown, A's packets come back inside the time-out,
             both log `connection restored` and play on; NETSYNC mismatches 0 on both afterwards.
  timeout:   the drop outlasts PSPRECOMP_NETPAUSE_S (--pause-s): both copies log `the match ends` and leave the battle.
Exit 0 = PASS. Screenshots (pause_A.png / pause_B.png) and the logs are in --out."""
import argparse, os, re, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def main(argv):
    import mp_test as m
    import mp_fast
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--work-b', required=True)
    ap.add_argument('--case', choices=['reconnect', 'timeout'], default='reconnect')
    ap.add_argument('--mode', choices=['team2', 'plain'], default='team2')
    ap.add_argument('--drop-at', type=int, default=6)
    ap.add_argument('--drop-len', type=int, default=12)
    ap.add_argument('--pause-s', type=int, default=28)
    ap.add_argument('--slot', type=int, default=0)
    ap.add_argument('--ff', type=int, default=4)
    ap.add_argument('--net', choices=['lan', 'internet'], default='lan', help='internet = through a local adhoc_relay (mp_diverge.build_relay)')
    ap.add_argument('--out', default=os.path.join(os.getcwd(), 'net_pause_out'))
    ap.add_argument('--env', default='', help='extra env for both copies (K=V ...)')
    a = ap.parse_args(argv)
    out = os.path.abspath(os.path.expanduser(a.out)); os.makedirs(out, exist_ok=True)
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    m.configure_fast(a.mode)
    udp = 49600 + 64 * a.slot
    for k, s in enumerate('AB'):
        m.PORT[s] = 9760 + 8 * a.slot + k
    ports = [udp, udp + 8]
    cs = []
    for k, s in enumerate('AB'):
        e = {'PSPRECOMP_ADHOC_SPAN': '4', 'PSPRECOMP_ADHOC_PORT': str(ports[k]), 'MP_NETMODE': a.net,
             'PSPRECOMP_NETPAUSE_S': str(a.pause_s), **kv(a.env)}
        if a.net == 'lan':
            e['PSPRECOMP_ADHOC_PEERS'] = '127.0.0.1:%d' % ports[1 - k]
        else:
            e['PSPRECOMP_ADHOC_SERVER'] = '127.0.0.1:%d' % (47900 + a.slot); e['PSPRECOMP_ADHOC_ROOM'] = 'netpause%d' % a.slot
        if k == 0:
            e['MP_FILL'] = '1'
            e['PSPRECOMP_TEST_NETDROP'] = '%d:%d' % (a.drop_at, a.drop_len)
        cs.append(m.Copy(s, os.path.abspath(os.path.expanduser(a.work if k == 0 else a.work_b)), out, e))
    A, B = cs
    bad = []
    relay = None
    try:
        if a.net == 'internet':
            import subprocess, mp_diverge
            relay = subprocess.Popen([mp_diverge.build_relay(), '--port', str(47900 + a.slot), '--bind', '127.0.0.1'], stdout=open(os.path.join(out, 'relay.log'), 'w'),
                                     stderr=subprocess.STDOUT, start_new_session=True, preexec_fn=mp_diverge.end_with_parent)
            time.sleep(0.5)
        for c in cs:
            c.start(); time.sleep(0.4)
        mp_fast.walk_fast(m, A, B, 0.0, a.mode if a.mode != 'plain' else None, None, a.ff)
        pat = lambda c, p: re.search(p, c.text()) is not None
        deadline = time.time() + a.drop_at + a.drop_len + a.pause_s + 60
        shot = False
        while time.time() < deadline:
            m.exercise(A, B, 2.0)
            if pat(A, r'\[NETPAUSE\] frame \d+: nothing from') and pat(B, r'\[NETPAUSE\] frame \d+: nothing from') and not shot:
                time.sleep(2.0)   # a little into the countdown
                for c in cs:
                    m.shot(c, out, 'pause')
                shot = True
            if a.case == 'reconnect' and pat(A, r'connection restored') and pat(B, r'connection restored'):
                break
            if a.case == 'timeout' and pat(A, r'the match ends') and pat(B, r'the match ends'):
                break
        if a.case == 'reconnect':
            m.exercise(A, B, 15.0)
            time.sleep(6)
        else:
            time.sleep(8)
        for c in cs:
            t = c.text()
            print('--- %s' % c.side)
            for l in t.splitlines():
                if '[NETPAUSE]' in l or 'leaves the battle' in l or 'the battles differ' in l or 'DESYNC' in l:
                    print(l)
            mm = re.findall(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', t)
            print('NETSYNC last:', mm[-1] if mm else 'none')
            if not shot:
                bad.append('no pause on %s' % c.side)
            if a.case == 'reconnect':
                if 'connection restored' not in t: bad.append('%s: not restored' % c.side)
                if mm and int(mm[-1][1]) != 0: bad.append('%s: netsync mismatches' % c.side)
                if 'the match ends' in t: bad.append('%s: match ended' % c.side)
            else:
                if 'the match ends' not in t: bad.append('%s: no clean end' % c.side)
        print('PASS' if not bad else 'FAIL: ' + '; '.join(bad))
        return 0 if not bad else 1
    finally:
        for c in cs:
            c.stop()
        if relay:
            import signal
            try:
                os.killpg(relay.pid, signal.SIGTERM)
            except OSError:
                pass


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
