#!/usr/bin/env python3
"""clock_trace.py - who sets the actor clocks: CPU battles with every retail clock writer traced, then a report.

  clock_trace.py MODE --work DIR --out DIR [--runs N] [--seconds S] [--fps F] [--frozen] [--env K=V ...]
  clock_trace.py --report LOG [LOG ...]          (the report of logs that already exist)

An actor's clock (+0x3C8) scales its own step (actor step = clock x the global step 0x089D5EAC). It is the product of 6 channels at +0x1250 + 4 * ch,
set by FUN_08B34CB0(actor, ch, value). Known channels: ch0 = the chase (40 at the start, 15 in the slow motion, 1.0 at its end, from 08AB604C / 08AB61FC,
or 08AB5868 when the chase ends from state 4); ch1 = slows / hit stops (< 1); ch3 = 5.0 for ~1 s in some moves. A fighter moving in fast forward (or in slow
motion) outside a chase is a channel that was left off 1.0. This finds out which caller (ra) set it.

What it does: MODE (fast_start.py: 1v1 2v2 3v3 ffa3 ffa4 pve) x --runs battles in parallel (max 4: docs/testing.md host limit), the CPUs fighting each other
(BT_NO_FREEZE=1; --frozen keeps the dummy), PSPRECOMP_TAGTEAM_CLKLOG=1 ([CLKCH] every channel change: actor, old -> new, all 6 channels, caller, the chase
controller's state and pair; [CLKSET] every clock change through the other writers) and the tag team log ([CHASE] starts, [CHASEDBG] ends).
The report, per run:
  * chases: starts, reversals (a start while one is still running: the defender turned it round), ends
  * channel writes by (channel, caller, value) with counts: a new caller or value is where to look
  * channels still off 1.0 at the end of the log, per actor (the bug, when the actor is not in a chase)
  * [CLKWATCH] lines (always-on runtime detector: a clock above 1.5 for 3 s with no chase, with the last writer of each channel)
Use it for any "a fighter runs too fast / too slow" report, or to see what a move or a summon does to the clocks (--env for its test aids).
Exit 0 = no channel left off 1.0 outside a chase and no [CLKWATCH] report, 1 = found one, 2 = could not run.
Example: clock_trace.py 2v2 --work ~/dissidia/work_rel1211 --out /tmp/ct --runs 3 --seconds 600 --fps 120   (13 Dec: 37 chases, 13 reversals, all ch0 reset)"""
import argparse
import collections
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CH_RX = re.compile(r'\[CLKCH\] t=([\d.]+)s (\S+) ([0-9A-F]{8}) \(c(-?\d+)\) ch(\d) ([-\d.]+) -> ([-\d.]+) clock ([-\d.]+) \[([^\]]*)\] ra ([0-9A-F]{8}) ctl state (\d+)')


def report(log):
    starts = rev = ends = 0
    running = False
    writes = collections.Counter()
    last = {}   # actor -> (t, role, char, channels list, ctl state)
    watch = []
    with open(log, errors='replace') as f:
        for line in f:
            if line.startswith('[CHASE] t=') and ' start:' in line:
                starts += 1
                rev += running
                running = True
            elif '[CHASEDBG]' in line and 'chase over' in line:
                ends += 1
                running = False
            elif line.startswith('[CLKWATCH]') and 'no chase running' in line:
                watch.append(line.strip())
            elif line.startswith('[CLKCH]'):
                m = CH_RX.search(line)
                if not m:
                    continue
                t, role, actor, char, ch, _old, new, _clk, chans, ra, state = m.groups()
                writes[(int(ch), ra, float(new))] += 1
                last[actor] = (float(t), role, int(char), [float(x) for x in chans.split()], int(state))
    print('== %s' % log)
    print('  chases: %d starts, %d reversals, %d ends' % (starts, rev, ends))
    print('  channel writes (channel, caller, value: count):')
    for (ch, ra, val), n in sorted(writes.items()):
        print('    ch%d %s %8.3f: %d' % (ch, ra, val, n))
    stuck = [(a, v) for a, v in last.items() if any(abs(c - 1.0) > 1e-3 for c in v[3])]
    for a, (t, role, char, chans, state) in stuck:
        print('  OFF 1.0 at the end: %s %s (c%d) channels %s since %.2fs (chase state then %d)' % (role, a, char, chans, t, state))
    for w in watch:
        print('  ' + w[:400])
    if not writes:
        print('  no [CLKCH] lines (PSPRECOMP_TAGTEAM_CLKLOG=1 not set, or no clock changed)')
    return not stuck and not watch


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('mode', nargs='?', choices=['1v1', '2v2', '3v3', 'ffa3', 'ffa4', 'pve'])
    ap.add_argument('--work')
    ap.add_argument('--out')
    ap.add_argument('--runs', type=int, default=1)
    ap.add_argument('--seconds', type=int, default=300)
    ap.add_argument('--fps', type=int, default=120)
    ap.add_argument('--frozen', action='store_true', help='keep the frozen dummy (default: the CPUs fight, BT_NO_FREEZE=1)')
    ap.add_argument('--env', action='append', default=[], metavar='K=V')
    ap.add_argument('--report', nargs='+', metavar='LOG')
    a = ap.parse_args()
    if a.report:
        return 0 if all([report(l) for l in a.report]) else 1
    if not (a.mode and a.work and a.out):
        ap.error('MODE, --work and --out are needed (or --report LOG)')
    if a.runs > 4:
        ap.error('at most 4 battles at once on this host (docs/testing.md)')
    env = dict(os.environ, PSPRECOMP_CLOUD='0')
    if not a.frozen:
        env['BT_NO_FREEZE'] = '1'
    procs = []
    for i in range(a.runs):
        out = os.path.join(os.path.abspath(a.out), 'run%d' % (i + 1))
        if os.path.exists(out):
            subprocess.call(['rm', '-rf', out])   # (a reused out dir can keep the next run from starting: always a fresh one)
        cmd = [sys.executable, os.path.join(HERE, 'fast_start.py'), a.mode, '--work', a.work, '--out', out, '--fps', str(a.fps), '--seconds', str(a.seconds),
               '--env', 'PSPRECOMP_TAGTEAM_LOG=1', '--env', 'PSPRECOMP_TAGTEAM_CLKLOG=1'] + [x for kv in a.env for x in ('--env', kv)]
        procs.append((subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT), os.path.join(out, 'run_%d.log' % a.fps)))
    for p, _ in procs:
        p.wait()
    logs = [l for _, l in procs if os.path.exists(l)]
    if not logs:
        print('could not run: no battle log')
        return 2
    return 0 if all([report(l) for l in logs]) else 1


if __name__ == '__main__':
    sys.exit(main())
