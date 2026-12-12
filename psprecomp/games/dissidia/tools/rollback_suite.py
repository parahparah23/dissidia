#!/usr/bin/env python3
"""Rollback netcode QA suite: PASS / FAIL verdicts with JSON + a summary table, unattended, foreground with timeouts.
See docs/rollback-qa.md (pass criteria, scenarios, how to run, known failures).

  rollback_suite.py list                                   # scenarios and the sets they belong to
  rollback_suite.py run --set smoke [--jobs 2] [--repeats N] [--out DIR]
  rollback_suite.py run --set net,determinism --repeats 5
  rollback_suite.py run --only net_100_20_2,fault_stall5 --repeats 3
  rollback_suite.py analyze LOG_A LOG_B [--secs N]         # the same checks on two existing logs (no timing checks)
  rollback_suite.py device --a host --b deck [--simlag 0,0,0] [--secs 90]   # opt-in real devices through rt.py (claims.md rule)

Sets: smoke (< 10 min), determinism, net, soak, fault, modes, all (everything but soak and device). Every run is one pair of game copies on THIS host
(own work dir WORK=~/dissidia/work_rollback_qa, own rigs under RIG=~/dissidia/rollback_qa), walked through the real menus into an Online Lobby
1-on-1 (Lightning vs Lightning) or, for `modes`, a tag team battle (mp_diverge.py). A run is a subprocess of this script (`_run`), killed on its
timeout together with the game copies it started. No sleep/poll waits: the one event loop of a run drives the pads, tails both logs, samples RSS
and fires the scenario's timeline. Runs that never reach the fight (walk problems) are ERROR, not FAIL, and are left out of the failure rates."""
import argparse
import json
import math
import os
import random
import re
import signal
import socket
import threading
import statistics
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mp_test as m  # noqa: E402

HOME = os.path.expanduser('~')
WORK = os.path.expanduser(os.environ.get('RBQA_WORK', '~/dissidia/work_rollback_qa'))
SAVE = os.path.expanduser(os.environ.get('RBQA_SAVE', os.path.join(WORK, 'ms0')))   # (12 Dec) RBQA_SAVE=<ms0 folder>: another save for both copies (never written back)
RIG = os.path.expanduser(os.environ.get('RBQA_RIG', '~/dissidia/rollback_qa'))
CLAIMS = os.path.expanduser('~/dissidia/tt/headless/claims.md')
RT = os.path.expanduser('~/dissidia/rollback_rt/rt.py')

# ----------------------------------------------------------------------------------------------------------------- log parsing
TSSLIP = re.compile(r'time sync: theirs arrive [\d.]+ frames late here, mine [\d.]+ there, (\d+) ms slipped in (\d+) frames')   # (same line as 'nstat': not an EV, the first match wins there)
EV = [   # (kind, regex): lines that become timestamped events
    ('agree', re.compile(r'\[NETLINK\] check at frame (\d+) agrees')),
    ('differ', re.compile(r'\[ROLLBACK\] check at frame (\d+) differs')),
    ('linked', re.compile(r'\[NETLINK\] linked with')),
    ('bstart', re.compile(r'\[NETLINK\] battle starts')),
    ('bend', re.compile(r'\[NETLINK\] battle ends at frame (\d+): (.*)')),
    ('nstat', re.compile(r'\[NETLINK\] frame (\d+): (\d+) checks agreed, floor (\d+), (\d+) predicted, (\d+) rollbacks')),
    ('lsstat', re.compile(r'\[NETLINK\] frame (\d+): (\d+) checks agreed, (\d+) frames waited')),   # lock step (ROLLBACK=0): no per-check line, only this summary every 900 frames
    ('rbstat', re.compile(r'\[ROLLBACK\] (running|battle over|first \d+ frames): (\d+) frames tracked, undo (\d+) B / ([\d.]+) lines per frame.*?scan ([\d.]+) ms/frame; (\d+) predicted frames, (\d+) rollbacks, (\d+) frames re-simulated \(max depth (\d+)')),
    ('hist', re.compile(r'\[ROLLBACK\] depth histogram[^:]*:((?: \d+)+)')),
    ('resync', re.compile(r'\[ROLLBACK\] \w+ from the state after frame (\d+): (.*?) in (\d+) ms')),
    ('resync_host', re.compile(r'\[ROLLBACK\] resync \(serving frame (\d+) to \d+ player\(s\)\): (\w+).*?in (\d+) ms')),
    ('fps', re.compile(r'\[FPS\] ([\d.]+) GE frames/s')),
    ('spike', re.compile(r'\[SPIKE\] ([\d.]+)ms')),
    ('barriers', re.compile(r'\[ROLLBACK\] loading barriers (\d+).*?rollbacks that did cross one (\d+), resyncs (\d+)')),
    ('netsync', re.compile(r'\[NETSYNC\] (\d+) frames? compared.*?(\d+) mismatch', re.I)),
    ('cutin0', re.compile(r'\[ROLLBACK\] frame (\d+): no fighter stepped for a while')),
    ('kofin', re.compile(r'\[KOCAM\] t=\S+ retail finish start .*match-ending')),   # (12 Dec) the random pads won the match: the finish and the rematch follow   # the game holds the fight (EX Mode cut-in, summons): no checks are sent
    ('cutin1', re.compile(r'\[ROLLBACK\] frame (\d+): the fighters step again after')),
]
COUNT = {   # counters: name -> regex
    'verify': re.compile(r'\[ROLLBACK\] VERIFY:'),
    'forced_barrier': re.compile(r'test: forced rollback from frame'),
    'corrupt_applied': re.compile(r'test: fighter 0 moved|test: CORRUPT_PAD: this copy plays another pad'),
    'tt_outside': re.compile(r'\[TTLOCK\] frame \d+ delivered in lock step outside a root pass'),   # a tag rollback frame given out from the game's loading loop
    'rsinv': re.compile(r'\[ROLLBACK\] RSINV '),   # (11 Dec) a resync broke one of its rules (only the _OLD opt-outs log these): learned while split, patched unwritten / mixed lines, left a checked structure out
    'wait_other': re.compile(r'waiting for the other player'),
    'rb_wait': re.compile(r'\[NETLINK\] rollback: waiting at frame'),
    'strict_timeout': re.compile(r'\[NETLINK\] strict wait'),
    'drawsync': re.compile(r'DrawSync timeout', re.I),
    'ge_limit': re.compile(r'\[GE\] (Hit command limit|list .*stalled)'),
    'ge_garbage': re.compile(r'\[GE\] a list ran into data'),   # (11 Dec: + 'ran into data', the first sign of a list read while it was rewritten)
    'crash': re.compile(r'SIGSEGV|SIGABRT|SIGBUS|FATAL|Segmentation fault|abort\(\)|0xCDCDCDCD|unhandled exception|backtrace watchdog', re.I),
    'oos_toast': re.compile(r'Out of sync with another player|still out of sync'),
    'gave_up': re.compile(r'GAVE UP'),
    'resync_dropped': re.compile(r'\[ROLLBACK\] resync[^\n]*dropped'),
    'cannot_resim': re.compile(r'cannot re-simulate'),
    'late_not_resim': re.compile(r'late word for frame \d+ not re-simulated'),
    'cloud': re.compile(r'\[CLOUD\] Google Drive sync on'),
    'rb_on': re.compile(r'\[ROLLBACK\] rollback netcode on'),
    'rb_not_installed': re.compile(r'\[NETLINK\] (NOT installed|off:)'),
    'no_stream_fallback': re.compile(r'in 5 s: the game\'s own exchange'),
    'no_answer': re.compile(r'no answer from the other fighter'),
    'libc_wrong': re.compile(r'\[GAME\] libc:%s: something wrong'),
    'vals': re.compile(r'hashed values differ between the copies'),
    'resim_nostep': re.compile(r'\[ROLLBACK\] RESIM STEPPED NOTHING'),
    'noop_redo': re.compile(r'redone different \([1-9]\d* with unchanged pads\)'),   # (11 Dec) REDO totals: lines a rollback with unchanged pads redid differently
}


PREFIXES = ('[GAME]', '[NETLINK]', '[ROLLBACK]', '[FPS]', '[SPIKE]', '[GE]', '[NETSYNC]', '[CLOUD]', '[NETPLAY]', '[GE_', 'DrawSync', '[KOCAM]')   # ([KOCAM]: kofin, the match-ending finish)
CRASHKW = re.compile(r'SIGSEGV|SIGABRT|SIGBUS|FATAL|Segmentation|abort\(\)|0xCDCDCDCD|DrawSync timeout|unhandled exception|backtrace watchdog')


class Tail:
    """Reads what a game log gained since the last poll, stamping the lines with the poll time; keeps the events and counters."""

    def __init__(self, path, side, timed=True):
        self.path, self.side, self.timed = path, side, timed
        self.off, self.buf = 0, b''
        self.ev, self.cnt = [], {k: 0 for k in COUNT}
        self.wait_t = []   # times of 'waiting' lines (storm check)
        self.crash_lines = []

    def poll(self, final=False):
        try:
            with open(self.path, 'rb') as f:
                f.seek(self.off)
                data = f.read()
        except OSError:
            return
        if not data:
            return
        self.off += len(data)
        t = time.time() if self.timed else None
        self.buf += data
        lines = self.buf.split(b'\n')
        self.buf = lines.pop()
        for raw in lines:
            self.line(raw.decode(errors='replace'), t)

    def line(self, s, t):
        if not s.startswith(PREFIXES) and not CRASHKW.search(s):
            return
        for k, rx in COUNT.items():
            if rx.search(s):
                self.cnt[k] += 1
                if k in ('wait_other', 'rb_wait'):
                    self.wait_t.append(t)
                if k == 'crash' and len(self.crash_lines) < 5:
                    self.crash_lines.append(s[:200])
        if 'time sync: theirs' in s:
            mt = TSSLIP.search(s)
            if mt: self.ev.append((t, 'tsslip', mt.groups()))
        for k, rx in EV:
            mm = rx.search(s)
            if mm:
                self.ev.append((t, k, mm.groups()))
                break


def evs(tails, kind):
    return sorted([(t, side, g) for side, tl in tails.items() for (t, k, g) in tl.ev if k == kind], key=lambda x: (x[0] is None, x[0] or 0))


# ----------------------------------------------------------------------------------------------------------------- analysis
DEFAULT_LIM = dict(max_stall=1.5, repair_s=10.0, min_fps_frac=0.93, max_scan_ms=4.0, max_depth=8, max_undo_b=400000, rss_mb_min=25.0, storm=15,
                   min_fight_s=0.0)


def ck(name, ok, value, limit='', note=''):
    return {'name': name, 'ok': bool(ok), 'value': value, 'limit': limit, 'note': note}


def analyze(sc, tails, rss, fight_t0, fight_t1, windows, procs_alive, timed=True, timing=None):
    """Per-run metrics + checks. tails: side -> Tail; rss: side -> [(t, MB)]; windows: [(t0, t1)] fault intervals excluded from stall / fps checks."""
    lim = dict(DEFAULT_LIM, **sc.get('limits', {}))
    M, C = {}, []
    cnt = {k: sum(tl.cnt[k] for tl in tails.values()) for k in COUNT}
    M['counts'] = cnt
    rb_off = sc.get('rollback') is False
    agree, differ = evs(tails, 'agree'), evs(tails, 'differ')
    M['checks_agree'] = {s: sum(1 for a in agree if a[1] == s) for s in tails}
    # (11 Dec) A lock-step link (ROLLBACK=0) logs no 'check at frame N agrees' line (comm_battle.cpp prints those for rollback links only; a lock-step
    # mismatch ends the battle with 'the battles differ', caught by battle_not_ended_early): its checks are counted from the summary line. The baselines
    # mode_rb0_0 / mode_rb0_100 failed checks_ran with 0 although 90+ checks had agreed. RBQA_LSCHECKS_OLD=1: the old count.
    if rb_off and not os.environ.get('RBQA_LSCHECKS_OLD'):
        for _, s_, g in evs(tails, 'lsstat'):
            M['checks_agree'][s_] = max(M['checks_agree'].get(s_, 0), int(g[1]))
    M['checks_differ'] = {s: sum(1 for a in differ if a[1] == s) for s in tails}
    ns = evs(tails, 'nstat')
    M['frames'] = max([int(g[0]) for _, _, g in ns] + [int(g[0]) for _, _, g in agree] + [0])
    M['first_check_frame'] = min([int(g[0]) for _, _, g in agree] + [10 ** 9]) if agree else None
    M['first_differ_frame'] = min([int(g[0]) for _, _, g in differ]) if differ else None
    be = evs(tails, 'bend')
    M['battle_end'] = [(s, int(g[0]), g[1][:80]) for _, s, g in be]
    # ---- statistics lines
    rbs = evs(tails, 'rbstat')
    run_lines = [g for _, _, g in rbs if g[0] in ('running', 'battle over')]
    M['rollbacks'] = max([int(g[6]) for _, _, g in rbs] + [0])
    M['predicted_frames'] = max([int(g[5]) for _, _, g in rbs] + [0])
    M['max_depth'] = max([int(g[8]) for _, _, g in rbs] + [0])
    M['scan_ms_max'] = max([float(g[4]) for g in run_lines] + [0.0])
    M['undo_b_max'] = max([int(g[2]) for _, _, g in rbs] + [0])
    h9 = 0
    for _, _, g in evs(tails, 'hist'):
        h = [int(x) for x in g[0].split()]
        if len(h) >= 9:
            h9 = max(h9, h[8])
    M['depth_9plus'] = h9
    # ---- resyncs
    rs = evs(tails, 'resync')
    M['resyncs_requested'] = len(rs)
    M['resyncs_done'] = sum(1 for _, _, g in rs if g[1].lower().startswith('done'))
    M['resync_ms'] = [int(g[2]) for _, _, g in rs if g[1].lower().startswith('done')]
    # ---- divergence episodes and repair time (per copy: a differ with no agree after it on that copy)
    episodes, unrep = [], 0
    for side in tails:
        ev = sorted([(t, k, int(g[0])) for (t, k, g) in tails[side].ev if k in ('agree', 'differ')], key=lambda x: (x[0] is None, x[0] or 0))
        i, open_t = 0, None
        for t, k, fr in ev:
            if k == 'differ' and open_t is None:
                open_t = (t, fr)
            elif k == 'agree' and open_t is not None:
                episodes.append(((t - open_t[0]) if t is not None else None, open_t[1], side))
                open_t = None
        if open_t is not None:
            unrep += 1
            episodes.append((None, open_t[1], side))
    M['divergences'] = len(episodes)
    M['repair_s'] = [round(e[0], 1) for e in episodes if e[0] is not None]
    M['divergence_frames'] = [e[1] for e in episodes][:12]
    M['unrepaired_at_end'] = unrep
    slow = [e for e in episodes if e[0] is None or e[0] > lim['repair_s']]
    # ---- timing
    if timed:
        start = fight_t0
        gaps = {}
        for side in tails:
            ts = [t for (t, k, g) in tails[side].ev if k in ('agree', 'differ') and t is not None and t >= start]
            gp = [(b - a, a, b) for a, b in zip(ts, ts[1:])]
            if ts and fight_t1:   # the tail of the run: no check for a long time
                gp.append((fight_t1 - ts[-1], ts[-1], fight_t1))
            gaps[side] = gp
        # (11 Dec) A gap that spans a stretch where the game itself held the fight (no fighter stepped: the EX Mode cut-in, ~1.3 s; seed 2 runs at frame ~1998
        # failed no_stall at 1.62 s in det_force7_30 and the corrupt scenarios alike, fps 30 throughout) is the game's pause, not a netcode stall: kept apart
        # as max_gap_cutin_s. RBQA_CUTIN_GAP_OLD=1: counted as a stall, as before.
        cutins = {}
        for side in tails:
            iv, t0 = [], None
            for (t, k, g) in tails[side].ev:
                if t is None: continue
                if k == 'cutin0' and t0 is None: t0 = t
                elif k == 'cutin1' and t0 is not None: iv.append((t0, t)); t0 = None
            if t0 is not None: iv.append((t0, t0 + 3.0))
            cutins[side] = iv
        # (12 Dec, all1v1h2 det_force_30v240 42.6 s, net_jit 6.7 s: the random pads won the match; the finish, the results and the rematch walk sent no checks)
        # a gap that ends after the side's first match-ending finish is the end of the match, not a stall: kept apart as max_gap_after_ko_s. RBQA_KO_GAP_OLD=1: counted.
        ko_t = {side: min([t for (t, k, g) in tails[side].ev if k == 'kofin' and t is not None] + [None], key=lambda x: (x is None, x)) for side in tails}
        ko_old = bool(os.environ.get('RBQA_KO_GAP_OLD'))
        kgap = 0.0
        cut_old = bool(os.environ.get('RBQA_CUTIN_GAP_OLD'))
        worst, fgap, cgap = 0.0, 0.0, 0.0
        for side, gp in gaps.items():
            for d, a, b in gp:
                if not ko_old and ko_t.get(side) is not None and b > ko_t[side]:
                    kgap = max(kgap, d)
                elif any(a < w1 and b > w0 for (w0, w1) in windows):
                    fgap = max(fgap, d)
                elif not cut_old and any(a <= c1 and b >= c0 and d <= (c1 - c0) + lim['max_stall'] for (c0, c1) in cutins.get(side, [])):   # (the rest of the gap still within the limit)
                    cgap = max(cgap, d)
                else:
                    worst = max(worst, d)
        M['max_gap_s'] = round(worst, 2)
        M['max_gap_in_fault_s'] = round(fgap, 2)
        M['max_gap_cutin_s'] = round(cgap, 2)
        M['max_gap_after_ko_s'] = round(kgap, 2)
        fp = {}
        for side, tl in tails.items():
            fp[side] = [float(g[0]) for (t, k, g) in tl.ev if k == 'fps' and t is not None and t >= fight_t0 + 6
                        and not any(w0 - 6 < t < w1 + 6 for (w0, w1) in windows)]
        M['fps_min'] = {s: (min(v) if v else None) for s, v in fp.items()}
        M['fps_median'] = {s: (statistics.median(v) if v else None) for s, v in fp.items()}
        storm = 0
        for tl in tails.values():
            ts = sorted(x for x in tl.wait_t if x)
            j = 0
            for i in range(len(ts)):
                while ts[i] - ts[j] > 10:
                    j += 1
                storm = max(storm, i - j + 1)
        M['wait_storm_10s'] = storm
        slope, slope_all = {}, {}
        def fit(pts):
            xs = [(t - pts[0][0]) / 60.0 for t, _ in pts]; ys = [mb for _, mb in pts]
            mx, my = sum(xs) / len(xs), sum(ys) / len(ys)
            den = sum((x - mx) ** 2 for x in xs) or 1e-9
            return round(sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / den, 1)
        # (11 Dec) the slope over the whole window failed 90 s runs on ONE late allocation step (net_jit: +16 MB at 40-48 s, flat 459 -> 463 MB after; the same in the
        # corrupt scenarios, patched one by one before). A leak keeps growing, so the check takes the slope of the window's second half; the whole-window slope is
        # kept as rss_mb_per_min_all. RBQA_RSS_FULL_OLD=1: the whole window decides, as before.
        full_old = bool(os.environ.get('RBQA_RSS_FULL_OLD'))
        for side, v in rss.items():
            pts = [(t, mb) for t, mb in v if t >= fight_t0 + sc.get('rss_from', 20)]   # (rss_from: warm-up seconds skipped; fast-GE scenarios keep growing ~1.5 min, see rollback-qa.md)
            if len(pts) >= 6:
                slope_all[side] = fit(pts)
                half = pts[len(pts) // 2:]
                slope[side] = slope_all[side] if full_old or len(half) < 4 else fit(half)
        M['rss_mb_per_min'] = slope
        M['rss_mb_per_min_all'] = slope_all
        M['rss_series'] = {s: [(round(t - fight_t0), round(mb)) for t, mb in v if t >= fight_t0][::2] for s, v in rss.items()}   # (every 8 s: the plateau check reads it)
        M['rss_mb_last'] = {s: round(v[-1][1]) for s, v in rss.items() if v}
        M['rss_mb_first'] = {s: round(v[0][1]) for s, v in rss.items() if v}
    elif timing:   # reanalysis of an old run: the timing metrics measured live
        M.update(timing); timed = True
    # ---- checks
    exp = sc.get('expect', 'normal')
    C.append(ck('copies_alive', all(procs_alive.values()) or exp in ('peer_leaves',), procs_alive, 'all running at the end'))
    C.append(ck('no_crash', cnt['crash'] == 0, cnt['crash'], 0, '; '.join(c for tl in tails.values() for c in tl.crash_lines)[:300]))
    C.append(ck('no_game_error_loop', cnt['libc_wrong'] == 0, cnt['libc_wrong'], 0, 'the game spins in its libc error path ([GAME] libc: something wrong, GBs of log)'))
    C.append(ck('no_cloud_sync', cnt['cloud'] == 0, cnt['cloud'], 0))
    if exp == 'peer_leaves':
        return M, C
    # (12 Dec) a contained garbage list (psp_ge.cpp guard: the slice ends, the GE state is restored, no transfer / SIGNAL) in the second after a resync is
    # a known limitation (docs/rollback-qa.md "after a resync the GE runs into data"): it fails only outside the fault scenarios, which inject the split on
    # purpose; a drawsync timeout / command limit fails everywhere. RBQA_GE_GARBAGE_STRICT=1: every one fails.
    gg_counts = sc.get('cls') != 'fault' or bool(os.environ.get('RBQA_GE_GARBAGE_STRICT'))
    M['ge_garbage_lists'] = cnt['ge_garbage']
    C.append(ck('no_drawsync_timeout', cnt['drawsync'] == 0 and cnt['ge_limit'] == 0 and (cnt['ge_garbage'] == 0 or not gg_counts), [cnt['drawsync'], cnt['ge_limit'], cnt['ge_garbage']], 0))
    C.append(ck('rb_resim_stepped', cnt['resim_nostep'] == 0, cnt['resim_nostep'], 0, 'a re-simulation of 3+ frames that left the state hash unchanged (the game was in its loading loop: the scene ran with the pause filter, no fighter stepped)'))
    envs = [sc.get('env', {}), sc.get('env_a', {}), sc.get('env_b', {})]
    # (13 Dec) and the diagnostic RBQA_ENV / RBQA_ENV_B variables: forced FFA runs set ROLLBACK_FORCE there (ffa5 / ffa6), and no_noop_rollbacks failed in every
    # one of them on the forced rollbacks' by-design differences
    envs += [{kv.partition('=')[0].strip(): kv.partition('=')[2] for kv in filter(None, os.environ.get(n_, '').split(';'))} for n_ in ('RBQA_ENV', 'RBQA_ENV_B')]
    # (12 Dec) and not with an injected fault: ROLLBACK_CORRUPT / CORRUPT_PAD make B's live pass differ from what a re-simulation with the same pads does, by design
    # (fault_corrupt_300 / fault_corrupt_pad_300: 93 lines on B only, all in the fault window). The same for det_orb_resync's injected split (CRYSTAL_STOP on B
    # alone) and forced resync (RESYNC_AT): its re-simulation starts from the patched state (12 Dec: 30 lines in 3 of 16 runs, with and without the sphere ranges)
    if not rb_off and not any(k.startswith(('PSPRECOMP_ROLLBACK_FORCE', 'PSPRECOMP_ROLLBACK_CORRUPT', 'PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP', 'PSPRECOMP_ROLLBACK_RESYNC_AT')) for e in envs for k in e):
        # (11 Dec, ffa_rb_100) a late word of a player out of the FFA differed from the guess but changed no stream (the out player's word is read as 0):
        # each such word started a rollback with unchanged pads, and A's re-simulations redid 306,794 lines differently. PSPRECOMP_TTRB_UNUSED_OLD=1 makes this fail.
        C.append(ck('no_noop_rollbacks', cnt['noop_redo'] == 0, cnt['noop_redo'], 0, 'REDO totals: no line redone differently by a rollback with unchanged pads (only forced rollbacks have unchanged pads)'))
    if not rb_off and exp != 'rb_off_one':
        C.append(ck('rollback_active', cnt['rb_on'] >= len(tails), cnt['rb_on'], len(tails), 'both copies logged "rollback netcode on"'))
    min_checks = sc.get('min_checks', 8)
    if exp != 'rb_off_one':
      C.append(ck('checks_ran', all(v >= min_checks for v in M['checks_agree'].values()), M['checks_agree'], '>=%d each' % min_checks))
    fault_expect = exp in ('corrupt', 'rb_off_one')
    if exp == 'corrupt':
        # (11 Dec) the hook only runs in tracked frames: CORRUPT=20 never applied and the run looked like a silent desync. Check that the fault went in first.
        if any(k in e for k in ('PSPRECOMP_ROLLBACK_CORRUPT', 'PSPRECOMP_ROLLBACK_CORRUPT_PAD') for e in (sc.get('env', {}), sc.get('env_a', {}), sc.get('env_b', {}))):
          C.append(ck('corrupt_applied', cnt['corrupt_applied'] >= 1, cnt['corrupt_applied'], '>=1', 'the test hook logged "fighter 0 moved" / "CORRUPT_PAD" (else the injection frame is before the tracked battle)'))
        C.append(ck('fault_detected', M['divergences'] >= 1, M['divergences'], '>=1', 'a silent desync would show no differing check'))
    if not rb_off:   # (11 Dec, fault_corrupt_300) the resync rules: PSPRECOMP_ROLLBACK_NOISE_SPLIT_OLD / RS_UNWRITTEN_OLD / RS_STRUCT_FOREIGN_OLD / RS_PTRLINE_OLD each make this fail
        C.append(ck('resync_invariants', cnt['rsinv'] == 0, cnt['rsinv'], 0, '[ROLLBACK] RSINV lines: by-design learning while split, unwritten / mixed lines patched, checked structures not served'))
    if exp != 'rb_off_one':
        C.append(ck('repaired_in_time', not slow, {'slow': [(e[0], e[1], e[2]) for e in slow][:6]}, '<=%.0f s each, none open at the end' % lim['repair_s']))
        C.append(ck('agree_at_end', unrep == 0 and (M['checks_agree'] and True), unrep, 0))
    if sc.get('max_divergences') is not None:
        C.append(ck('divergences', M['divergences'] <= sc['max_divergences'], M['divergences'], '<=%d' % sc['max_divergences']))
    elif not fault_expect and exp not in ('corrupt', 'orb'):   # (orb: det_orb_resync parts the copies' spheres on purpose)
        C.append(ck('no_divergence', M['divergences'] == 0, M['divergences'], 0, 'first at frame %s' % M['first_differ_frame']))
    if sc.get('min_holds'):   # (12 Dec) a scenario built around cut-in holds (scripted summons): each copy must have held the fight that often, or it tested nothing
        nh = {side: sum(1 for (t, k, g) in tails[side].ev if k == 'cutin0') for side in tails}
        C.append(ck('holds_happened', all(n >= sc['min_holds'] for n in nh.values()), nh, '>=%d per copy' % sc['min_holds'], '"no fighter stepped for a while" (a cut-in held the fight)'))
    if sc.get('verify'):
        C.append(ck('resim_exact', cnt['verify'] == 0, cnt['verify'], 0, 'VERIFY lines: a re-simulation with unchanged pads gave a different hash'))
        need = sc.get('min_rollbacks', 5)
        if sc.get('forced_barrier'):
            C.append(ck('forced_rollbacks_ran', cnt['forced_barrier'] >= 1, cnt['forced_barrier'], '>=1', 'forced rollbacks across a loading barrier'))
        else:
            C.append(ck('forced_rollbacks_ran', M['rollbacks'] >= need, M['rollbacks'], '>=%d' % need))
    if timed and exp not in ('rb_off_one',):
        if not sc.get('baseline'):
            C.append(ck('no_stall', M['max_gap_s'] <= lim['max_stall'], M['max_gap_s'], '<=%.1f s between checks (outside injected faults)' % lim['max_stall']))
            fl = {s: v for s, v in M['fps_min'].items() if v is not None}
            tgt = sc.get('fps_target', {'A': 30, 'B': 30})
            bad = {s: v for s, v in fl.items() if tgt.get(s, 30) <= 60 and v < lim['min_fps_frac'] * tgt.get(s, 30)}
            C.append(ck('fps', not bad and bool(fl), {'min': M['fps_min'], 'median': M['fps_median']}, '>= %.0f%% of the setting (copies <= 60 fps)' % (100 * lim['min_fps_frac'])))
            if sc.get('fps_median_frac'):   # (net_mobile) the typical rate, where min_fps_frac must stay loose: a cut-in's lock-step barrier is ~5 s at 650 ms ping
                md = {s_: v for s_, v in M['fps_median'].items() if v is not None}
                C.append(ck('fps_median', bool(md) and all(v >= sc['fps_median_frac'] * tgt.get(s_, 30) for s_, v in md.items()), M['fps_median'], '>= %.0f%% of the setting' % (100 * sc['fps_median_frac'])))
            C.append(ck('no_wait_storm', M['wait_storm_10s'] <= lim['storm'], M['wait_storm_10s'], '<=%d lines / 10 s' % lim['storm']))
        if not rb_off:
            dl = lim['max_depth'] + (4 if sc.get('verify') else 0)   # a forced rollback goes back 4 frames from the newest, on top of the guessed ones
            C.append(ck('rollback_depth', M['max_depth'] <= dl and (sc.get('verify') or M['depth_9plus'] == 0), [M['max_depth'], M['depth_9plus']], '<=%d' % dl))
            C.append(ck('scan_cost', M['scan_ms_max'] <= lim['max_scan_ms'], M['scan_ms_max'], '<=%.1f ms/frame' % lim['max_scan_ms']))
            C.append(ck('undo_size', M['undo_b_max'] <= lim['max_undo_b'], M['undo_b_max'], '<=%d B/frame' % lim['max_undo_b']))
        if sc.get('ts_slip_ms') is not None:   # (11 Dec) the time-sync slowdown of a copy on a lossy asymmetric link must stay a few frames' worth, not 9 % of the fight
            sl = {}
            for _, s_, g in evs(tails, 'tsslip'): sl[s_] = max(sl.get(s_, 0), int(g[0]))
            M['ts_slip_ms'] = sl
            C.append(ck('ts_slip_ms', all(v <= sc['ts_slip_ms'] for v in sl.values()) and bool(sl), sl, '<=%d ms slipped by time sync' % sc['ts_slip_ms']))
        lm = sc.get('rss_mb_min', lim['rss_mb_min'])
        C.append(ck('no_memory_growth', all(v <= lm for v in M['rss_mb_per_min'].values()) and bool(M['rss_mb_per_min']), M['rss_mb_per_min'], '<=%.0f MB/min' % lm))
    if exp in ('normal', 'corrupt') and sc.get('battle_must_last', True):
        early = [b for b in M['battle_end'] if b[1] < 30 * max(10, (fight_t1 - fight_t0 if timed else 0) - 15)] if timed else []
        C.append(ck('battle_not_ended_early', not early, M['battle_end'], 'no "battle ends" before the run time'))
    return M, C


def rb_off_one_verdict(sc, tails, M, C):
    """ROLLBACK=0 on one copy: PASS when the mix is detected or harmless: both fall back to the same link (checks agree), or the copies say so; FAIL on a silent desync."""
    cnt = M['counts']
    div = M['divergences']
    ended = bool(M['battle_end'])
    detected = ended or cnt['oos_toast'] > 0 or cnt['no_stream_fallback'] > 0 or cnt['no_answer'] > 0 or cnt['rb_not_installed'] > 0
    M['mixed_mode'] = {'checks_agree': M['checks_agree'], 'divergences': div, 'unrepaired': M['unrepaired_at_end'], 'announced': detected, 'battle_ended': M['battle_end'][:2],
                       'rb_on_lines': cnt['rb_on']}
    ok = (div == 0 and M['unrepaired_at_end'] == 0 and all(v >= 3 for v in M['checks_agree'].values())) or (div > 0 and (detected or M['unrepaired_at_end'] == 0))
    C.append(ck('graceful_mixed_rollback', ok, M['mixed_mode'], 'agree and play on, or the mix is reported; never a silent desync'))
    C.append(ck('no_silent_desync', not (M['unrepaired_at_end'] and not detected), [M['unrepaired_at_end'], detected], 'an open divergence must be reported to the player'))


# ----------------------------------------------------------------------------------------------------------------- scenarios
LAGS = {'0': '0,0,0', '50': '50,10,0', '100': '100,20,2', '150': '150,40,5', '250': '250,60,10', 'jit': '100,80,0', 'reorder': '20,120,0'}


def S(name, cls, sets, desc, **kw):
    d = dict(name=name, cls=cls, sets=sets, desc=desc, secs=90, kind='1v1', fps_a=30, fps_b=30, env={}, env_a={}, env_b={}, timeline=[], limits={})
    d.update(kw)
    return d


def scenarios():
    L = []
    # 1 determinism / exactness: forced rollbacks with unchanged pads
    L.append(S('det_force7_30', 'determinism', ['smoke', 'determinism', 'all'], 'forced rollback (4 frames) every 7 frames, unchanged pads, no lag, 30 fps both: re-simulated hash == original',
               secs=90, rss_from=40, env={'PSPRECOMP_ROLLBACK_FORCE': '7'}, verify=True, min_rollbacks=20))   # (13 Dec: 60 s measured only the warm-up, 24 MB in 64 s: 28.5 / 36 MB/min with the malloc fix; as det_force5_start)
    L.append(S('det_force5_start', 'determinism', ['determinism', 'all'], 'FORCE=5 from the first frames on (fight start, loading passes)', secs=90, rss_from=40,
               env={'PSPRECOMP_ROLLBACK_FORCE': '5'}, verify=True, min_rollbacks=20))   # (12 Dec: 45 s never got past the fight-start warm-up, ~+20 MB in 40 s: 24 / 43 MB/min on the same build)
    # (11 Dec) A 1-on-1 fight has no loading barrier any more: the rollback engine starts once the battle proper runs (after the fight-start loads; release
    # regression: 'loading barriers 0', forced_rollbacks_ran 0). Only tag battles load during the fight (call-ins, rebuilds) and roll back across those loads
    # by design, so the barrier test runs as a 2v2 tag fight (mp_diverge's KO list brings the call-ins). RBQA_BARRIER_1V1_OLD=1: the old 1-on-1 form.
    if os.environ.get('RBQA_BARRIER_1V1_OLD'):
        L.append(S('det_force_barrier', 'determinism', ['determinism', 'all'], 'FORCE_BARRIER: roll back across every loading barrier with unchanged pads', secs=60,
                   env={'PSPRECOMP_ROLLBACK_FORCE_BARRIER': '1'}, verify=True, forced_barrier=True))
    else:
        L.append(S('det_force_barrier', 'determinism', ['determinism', 'all'], 'FORCE_BARRIER in a tag 2v2 (mp_diverge): roll back across every loading barrier (call-ins) with unchanged pads',
                   kind='tag', secs=100, timeout=1500, env={'PSPRECOMP_ROLLBACK_FORCE_BARRIER': '1'}, verify=True, forced_barrier=True))
    L.append(S('det_force_30v60', 'determinism', ['determinism', 'all'], 'FORCE=7, A 30 fps / B 60 fps', secs=120, rss_from=50, fps_b=60, fps_target={'A': 30, 'B': 60},
               # (11 Dec) RSS: the fast copy's GE side warms up for ~1.5 min (a step of ~65 MB 20 s in at 240 fps, then a falling slope: 180 s run 30v240 B 13.7 / 9.9 / 6.7 MB/min
               # from 20 / 60 / 90 s), so the slope is measured from 50 s of a 120 s fight (30v240: 20-22 MB/min there in the 180 s run, limit 30; longer fights risk the random pads' KO ending the fight, no checks after it). fps: a forced rollback every 7 frames (4 frames re-simulated, full hashing) is
               # ~6 ms of logic per frame on average and over 16.7 ms in some, so a 60 fps copy dips to ~87 % in a 5 s window: 85 % here, not 93 %.
               env={'PSPRECOMP_ROLLBACK_FORCE': '7'}, verify=True, min_rollbacks=20, limits={'min_fps_frac': 0.85}))
    L.append(S('det_force_30v240', 'determinism', ['determinism', 'all'], 'FORCE=7, A 30 fps / B 240 fps (8 root passes per logic frame)', secs=120, rss_from=50, rss_mb_min=30, fps_b=240, fps_target={'A': 30, 'B': 240},
               env={'PSPRECOMP_ROLLBACK_FORCE': '7'}, verify=True, min_rollbacks=20, limits={'min_fps_frac': 0.85}))   # (fps limit: see det_force_30v60)
    # (12 Dec, memory) a summon loads and frees its assets in steps of 25-70 MB on the 240 fps copy inside the 50-120 s window (37-65 MB/min measured, the old hold
    # path alike); a 180 s run plateaued at ~4 MB/min after them (and longer fights risk the random pads' KO, which starts a rematch): rss_mb_min 90 here.
    # (12 Dec) a summon cut-in on cue at mixed rates: the work save's Vaan (one right of Lightning) has a manual summon; A summons at 20 s, B at 45 s. The copies split
    # when the cut-in ended one frame apart (the 240 fps copy ended the hold in a drawn-only pass, docs/rollback-qa.md known failure 00).
    L.append(S('det_summon_30v240', 'determinism', ['determinism', 'all'], 'FORCE=7, A 30 / B 240 fps, Vaan vs Vaan, a summon by each at frames 840 / 1590 (test aid TEST_SUMMON: the timed R + Circle missed whenever the fighter was trapped or busy)', secs=120, rss_from=50, rss_mb_min=90, fps_b=240, fps_target={'A': 30, 'B': 240},
               pick='right', env={'PSPRECOMP_ROLLBACK_FORCE': '7', 'PSPRECOMP_NETLINK_TEST_SUMMON': '0:840:28,1:1590:28'}, min_holds=2, verify=True, min_rollbacks=20, limits={'min_fps_frac': 0.85}))
    L.append(S('det_summon_lt_30v240', 'determinism', ['determinism'], 'FORCE=7, A 30 / B 240 fps, Lightning vs Lightning, a summon by each at frames 840 / 1590 (test aid)', secs=120, rss_from=50, rss_mb_min=90, fps_b=240, fps_target={'A': 30, 'B': 240},
               env={'PSPRECOMP_ROLLBACK_FORCE': '7', 'PSPRECOMP_NETLINK_TEST_SUMMON': '0:840:28,1:1590:28'}, min_holds=2, verify=True, min_rollbacks=20, limits={'min_fps_frac': 0.85}))
    # (12 Dec) the EX Mode activation pause on cue at mixed rates: both EX gauges kept full over frames 400-2000 (test aid PSPRECOMP_NETLINK_TEST_EXFULL), R + Square by A at
    # 25 s and by B at 45 s (EX Mode and summons are separate holds; this one needs no save setup).
    L.append(S('det_exmode_30v240', 'determinism', ['determinism', 'all'], 'FORCE=7, A 30 / B 240 fps, EX Mode entered on cue by each (gauge kept full, R + Square) at 25 / 45 s', secs=120, rss_from=50, rss_mb_min=30, fps_b=240,
               fps_target={'A': 30, 'B': 240}, timeline=[(25, 'exmode', 'A'), (45, 'exmode', 'B')],
               env={'PSPRECOMP_ROLLBACK_FORCE': '7', 'PSPRECOMP_NETLINK_TEST_EXFULL': '0:400-2000,1:400-2000'}, verify=True, min_rollbacks=20, limits={'min_fps_frac': 0.85}))
    # (12 Dec) the two halves of det_exmode_30v240's split: mixed rates without forced rollbacks / forced rollbacks at one rate
    L.append(S('det_exmode_30v240_nf', 'determinism', ['determinism'], 'A 30 / B 240 fps, no forced rollbacks, EX Mode on cue (as det_exmode_30v240)', secs=120, rss_from=50, rss_mb_min=30, fps_b=240,
               fps_target={'A': 30, 'B': 240}, timeline=[(25, 'exmode', 'A'), (45, 'exmode', 'B')], env={'PSPRECOMP_NETLINK_TEST_EXFULL': '0:400-2000,1:400-2000'}, limits={'min_fps_frac': 0.85}))
    L.append(S('det_exmode_30v30', 'determinism', ['determinism'], 'FORCE=7 at 30 fps both, EX Mode on cue (as det_exmode_30v240)', secs=120, rss_from=50,
               timeline=[(25, 'exmode', 'A'), (45, 'exmode', 'B')], env={'PSPRECOMP_ROLLBACK_FORCE': '7', 'PSPRECOMP_NETLINK_TEST_EXFULL': '0:400-2000,1:400-2000'}, verify=True, min_rollbacks=20))
    L.append(S('det_force_fullscan', 'determinism', ['determinism', 'all'], 'FORCE=7 with FULLSCAN=1 (every page every frame: separates late-found lines from logic)', secs=60,
               env={'PSPRECOMP_ROLLBACK_FORCE': '7', 'PSPRECOMP_ROLLBACK_FULLSCAN': '1'}, verify=True, min_rollbacks=20, limits={'max_scan_ms': 50}))
    # 2 network matrix
    for key, lag in LAGS.items():
        sets = ['net', 'all'] + (['smoke'] if key == '100' else [])
        L.append(S('net_' + key, 'net', sets, 'random pads, SIMLAG %s (one-way ms, jitter ms, loss %%)' % lag, simlag=lag, secs=90))
    # (10 Dec) the Pixel on mobile data: the relay measured 100-540 ms round trips and 40-65 % of its upload lost for minutes, the lobby dropped it
    # every few seconds. Asymmetric loss on every packet (SIM_ALL: presence and control too) from the start, so the lobby walk runs on it as well.
    # The lobby walk of this suite is timed (fixed naps) and breaks under that lag, so the link starts at the fight (net_mobile); net_mobile_lobby
    # runs it from the first packet on (an event-driven 1v1 lobby walk is still to do: today it ends in the wrong menu, ERROR).
    L.append(S('net_mobile', 'net', ['net', 'all'], 'phone on mobile data: 250 ms one-way, jitter 150, loss 20 % into A / 50 % into B on every packet, from the fight on',
               secs=90, timeout=900, env={'PSPRECOMP_NET_SIM_ALL': '1'}, simlag_ab=('250,150,20', '250,150,50'), ts_slip_ms=800, fps_median_frac=0.88, rss_from=40,   # (rss_from: the 90 s fight's GE side steps up ~100 MB at 20-40 s)
               # (11 Dec) 650 ms ping is over the 8-frame depth bound: a cut-in / special move is a loading-pass barrier (lock step, ~5 s here) that no netcode can hide, so the
               # worst 5 s window may fall to ~35 %; what the netcode owns is the typical rate (median, fps_median_frac) and the time-sync slowdown (ts_slip_ms).
               limits={'min_fps_frac': 0.35, 'max_stall': 5.0}))
    L.append(S('net_mobile_lobby', 'net', [], 'net_mobile from the first packet on (lobby, match start, fight); the timed walk does not survive it yet',
               secs=90, timeout=900, env={'PSPRECOMP_NET_SIM_ALL': '1'}, lag_from_start=('250,150,20', '250,150,50')))
    # (12 Dec, issue #223) a summon cut-in on cue under lag: the game holds the fight ~1.3 s per summon; every frame of the hold used to be a barrier delivered on the
    # real pad (lock step: one frame per one-way trip, ~8 fps at 100 ms). Vaan vs Vaan (work save: manual summon), A summons at 20 s, B at 45 s.
    L.append(S('net_summon_100', 'net', ['net'], 'SIMLAG 100,20,0, a summon by each at frames 840 / 1590 (test aid; cut-in holds under lag, issue #223)', simlag='100,20,0', secs=70,
               pick='right', env={'PSPRECOMP_NETLINK_TEST_SUMMON': '0:840:28,1:1590:28'}, min_holds=2))
    # (12 Dec, RP6 60 fps vs host 30 fps on Wi-Fi, ping 5 ms: one copy started the fight ~7.5 frames ahead; theirs arrived at the depth bound there, time sync took that for a
    # long link and never slowed down, and the other copy held 2 frames of input delay for ~30 s) B hitches 240 ms once at frame 300 (its 30 Hz schedule restarts: ~7.2 frames behind)
    L.append(S('net_ts_lead', 'net', ['net', 'all'], 'no lag, B hitches 240 ms at frame 300 (one copy ~7 frames ahead on a short link): time sync must slow A at once', secs=90, rss_from=40,
               env_b={'PSPRECOMP_TEST_TS_HITCH': '300:240'}))
    # (12 Dec, the RP6 case itself: the lead comes out of the intro, which plays with 8 frames of input delay) B hitches 330 ms at frame 150, in the intro: ~8 frames behind (the intro delay caps it; 260 ms gave 6.7, under the bound) at the battle proper
    L.append(S('net_ts_start', 'net', ['net', 'all'], 'no lag, B hitches 330 ms at frame 150 (intro): A ~8 frames ahead at the battle proper on a short link; no input delay for it', secs=90, rss_from=40,
               env_b={'PSPRECOMP_TEST_TS_HITCH': '150:330'}))
    L.append(S('net_30v60_100', 'net', ['net', 'all'], 'SIMLAG 100,20,2, A 30 fps / B 60 fps', simlag=LAGS['100'], secs=120, rss_from=50, fps_b=60, fps_target={'A': 30, 'B': 60}))
    # 3 soak
    sched = []
    cycle = ['100,20,2', '0,0,0', '200,50,5', '50,10,0', '150,40,3']
    for i in range(0, 600, 40):
        sched.append([20 + i, 'lag', cycle[(i // 40) % len(cycle)]])
    L.append(S('soak_10min', 'soak', ['soak'], '10 minute fight, random pads, lag changes every 40 s (SIMLAG file)', secs=600, timeline=sched, timeout=1500,
               limits={'rss_mb_min': 8.0, 'repair_s': 15.0}, rss_mb_min=8.0, battle_must_last=True))
    # (13 Dec, user: "do a fight over and over again without restarting and see if the memory leaks") 30 min of fights in one process: the random pads end a
    # match every ~3 min and the rematch starts the next; the soak (3 fights) kept ~15 MB after each KO (post-KO lows 416 -> 433 MB). Read the RSS at each
    # match end (rss_series) to see whether the lows keep rising. No lag changes, so only the fight count varies.
    L.append(S('soak_rematch', 'soak', ['soak'], '30 minutes of fights in one process (rematch after each KO), random pads, no lag: memory after each KO', secs=1800, timeout=2400,
               limits={'rss_mb_min': 8.0, 'repair_s': 15.0, 'min_fps_frac': 0.8}, rss_mb_min=8.0))   # (13 Dec, rematch2: the KO / rematch screens between the fights run at 26-28 fps)
    # 4 faults
    # (11 Dec) the corrupt scenarios run 90 s with the memory window from 40 s: in 60 s fights both copies (the uncorrupted one alike) grew 27-31 MB/min after 20 s and
    # flattened by ~50 s (388 -> 422 MB, 15 MB/min in the last 8 s): the GE warm-up det_force showed (rollback-qa.md), not the resyncs.
    # (12 Dec) the EX Force spheres after a resync (tagteam_test mp_rb_orb_resync reads its logs): B alone stops its spheres over frames 900-1000 (the copies' sphere
    # pools part: lists, cursors, positions; random pads, so the fight has live spheres by then), a resync is asked for at 1100; it must patch the whole pool
    # (rollback.cpp sim_ranges / orb_line; PSPRECOMP_ROLLBACK_RS_ORBS_OLD=1 = left mixed: the copies stay apart or the patched copy hangs).
    # (12 Dec: 90 s, rss_from 40 as fault_corrupt_300: in 60 s the slope had 4 points after warm-up and the 10-18 MB step at the resync (its buffers, freed but
    # not given back) alone read as 45-130 MB/min in 2 of 5 runs, with and without the billboard test aid)
    L.append(S('det_orb_resync', 'fault', ['fault'], 'B stops its EX Force spheres over frames 900-1000, a resync at 1100: the pools must agree after it', secs=90, rss_from=40, rss_mb_min=40,
               env={'PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP': 'B:900-1000', 'PSPRECOMP_ROLLBACK_RESYNC_AT': '1100', 'PSPRECOMP_ORBDIG': '2', 'PSPRECOMP_ROLLBACK_WATCHDOG': '1'}, expect='orb'))
    L.append(S('fault_corrupt_300', 'fault', ['smoke', 'fault', 'all'], 'ROLLBACK_CORRUPT=300 (fighter drifts on B for 40 frames): detected and repaired by a resync', secs=90, rss_from=40,
               env_b={'PSPRECOMP_ROLLBACK_CORRUPT': '300'}, expect='corrupt'))
    # (11 Dec) the drift spans the second by-design learning (planned ~120 frames after the first, frame ~383): it must wait until the copies agree, or the split
    # fighter lines are learned as by-design and no resync repairs them again (PSPRECOMP_ROLLBACK_NOISE_SPLIT_OLD=1 fails agree_at_end / resync_invariants)
    L.append(S('fault_corrupt_learn', 'fault', ['fault', 'all'], 'ROLLBACK_CORRUPT=360 (the drift spans the second by-design learning): repaired, nothing learned while split', secs=90, rss_from=40,
               env_b={'PSPRECOMP_ROLLBACK_CORRUPT': '360'}, expect='corrupt'))
    L.append(S('fault_corrupt_20_load', 'fault', ['fault', 'all'], 'ROLLBACK_CORRUPT=236 (the first frames of the battle proper: the hook runs only in tracked frames, 20 was never applied)', secs=90, rss_from=40, env_b={'PSPRECOMP_ROLLBACK_CORRUPT': '236'}, expect='corrupt'))
    L.append(S('fault_corrupt_pad_300', 'fault', ['fault', 'all'], 'ROLLBACK_CORRUPT_PAD=300 (B plays another pad than it sent)', secs=90, rss_from=40, env_b={'PSPRECOMP_ROLLBACK_CORRUPT_PAD': '300', 'PSPRECOMP_ROLLBACK_CORRUPT_PAD_N': '10'}, expect='corrupt'))
    L.append(S('fault_corrupt_pad_lag', 'fault', ['fault', 'all'], 'CORRUPT_PAD=400 under SIMLAG 100,20,2', secs=90, rss_from=40, simlag=LAGS['100'], env_b={'PSPRECOMP_ROLLBACK_CORRUPT_PAD': '400', 'PSPRECOMP_ROLLBACK_CORRUPT_PAD_N': '10'}, expect='corrupt'))
    L.append(S('fault_loss_burst', 'fault', ['fault', 'all'], 'two 100% loss bursts of 1.5 s and 3 s on both directions at 100,20,0', secs=75, simlag='100,20,0',
               timeline=[[25, 'lag', '100,20,100'], [26.5, 'lag', '100,20,0'], [45, 'lag', '100,20,100'], [48, 'lag', '100,20,0']], windows=[[25, 29.5], [45, 51]]))
    L.append(S('fault_stall5', 'fault', ['fault', 'all'], 'copy B frozen (SIGSTOP) for 5 s mid-fight', secs=75, timeline=[[25, 'stop', 'B:5']], windows=[[25, 33]]))
    L.append(S('fault_peer_leaves', 'fault', ['fault', 'all'], 'copy B killed mid-fight: A must not crash or hang', secs=60, expect='peer_leaves', timeline=[[25, 'kill', 'B']]))
    L.append(S('fault_fps_mix_30v120', 'fault', ['fault', 'all'], 'A 30 fps / B 120 fps at SIMLAG 100,20,2', secs=75, fps_b=120, fps_target={'A': 30, 'B': 120}, simlag=LAGS['100']))
    L.append(S('fault_rb_off_one', 'fault', ['fault', 'all'], 'PSPRECOMP_ROLLBACK=0 on B only: must fail gracefully, never a silent desync', secs=60, env_b={'PSPRECOMP_ROLLBACK': '0'}, expect='rb_off_one'))
    # gate scenarios (the 'rock solid' exit criteria, docs/rollback-qa.md "Exit gate"): `run --set gate`, `gate`
    for nm, fb, tgt, extra in (('gate_det_30', 30, {'A': 30, 'B': 30}, {}), ('gate_det_30v120', 120, {'A': 30, 'B': 120}, {}), ('gate_det_30v1000', 1000, {'A': 30, 'B': 1000}, {}),
                               ('gate_det_chords', 30, {'A': 30, 'B': 30}, {'chords': True})):
        L.append(S(nm, 'gate', ['gate'], 'exit gate determinism: FORCE=7, 180 s' + (' with EX Burst / summon chords in the random pads' if extra else ''), secs=180, fps_b=fb, fps_target=tgt,
                   env={'PSPRECOMP_ROLLBACK_FORCE': '7'}, verify=True, min_rollbacks=20, repeats=10, timeout=1200, **extra))
    L.append(S('gate_net100', 'gate', ['gate'], 'exit gate: SIMLAG 100,20,2, 180 s, 0 divergences, 0 resyncs', secs=180, simlag='100,20,2', repeats=20, timeout=1200, max_divergences=0))
    L.append(S('gate_net250', 'gate', ['gate'], 'exit gate: SIMLAG 250,60,10, 180 s, <= 1 resync per run, each < 500 ms', secs=180, simlag='250,60,10', repeats=10, timeout=1200))
    # 5 modes
    L.append(S('mode_rb0_0', 'modes', ['modes', 'all'], 'baseline: ROLLBACK=0 (lock step), no lag', secs=60, env={'PSPRECOMP_ROLLBACK': '0'}, rollback=False, baseline=True))
    L.append(S('mode_rb0_100', 'modes', ['modes', 'all'], 'baseline: ROLLBACK=0 under SIMLAG 100,20,2', secs=60, env={'PSPRECOMP_ROLLBACK': '0'}, simlag=LAGS['100'], rollback=False, baseline=True))
    for lag, tag in (('0,0,0', '0'), ('100,20,1', '100')):
        L.append(S('tag2_rb_' + tag, 'modes', ['modes', 'all'] + (['gate'] if tag == '100' else []), 'tag team 2 vs 2, 2 humans (mp_diverge), rollback on, SIMLAG %s' % lag, kind='tag', secs=100, simlag=lag, timeout=1500, repeats=10 if tag == '100' else 1))
        L.append(S('tag2_rb0_' + tag, 'modes', ['modes', 'all'], 'tag team 2 vs 2, 2 humans, ROLLBACK=0 baseline, SIMLAG %s' % lag, kind='tag', secs=100, simlag=lag, timeout=1500,
                   env={'PSPRECOMP_ROLLBACK': '0'}, rollback=False, baseline=True))
    # 11 Dec (user: FFA and 2v2 are the focus): the online free-for-all through mp_diverge --mode ffa (two humans and CPU teams), rollback on and its lock-step baseline
    # (11 Dec, release regression: since #222 the match goes on while a fallen CPU's tag-in comes, so after the three scripted KOs the AI must finish the tag-ins:
    #  100 s was not enough in any run (every run in sync, no result yet). 200 s.)
    for lag, tag in (('0,0,0', '0'), ('100,20,1', '100')):
        L.append(S('ffa_rb_' + tag, 'modes', ['modes', 'all'] + (['gate'] if tag == '100' else []), 'online free-for-all, 2 humans (mp_diverge --mode ffa), rollback on, SIMLAG %s' % lag, kind='tag', mode='ffa', secs=200, simlag=lag, timeout=1500, repeats=10 if tag == '100' else 1))
    L.append(S('ffa_rb0_100', 'modes', ['modes', 'all'], 'online free-for-all, 2 humans, ROLLBACK=0 baseline, SIMLAG 100,20,1', kind='tag', mode='ffa', secs=200, simlag='100,20,1', timeout=1500,
               env={'PSPRECOMP_ROLLBACK': '0'}, rollback=False, baseline=True))
    return L


def pick(args):
    allsc = scenarios()
    if args.only:
        names = args.only.split(',')
        sel = [s for s in allsc if s['name'] in names]
        missing = set(names) - {s['name'] for s in sel}
        if missing:
            raise SystemExit('unknown scenarios: %s' % ','.join(sorted(missing)))
        return sel
    sets = (args.set or 'smoke').split(',')
    return [s for s in allsc if any(x in s['sets'] for x in sets)]


# ----------------------------------------------------------------------------------------------------------------- one run
def group_rss(pgid):
    """Largest RSS (MB) of a process in the process group pgid (the game child of run.sh)."""
    best = 0
    try:
        for d in os.listdir('/proc'):
            if not d.isdigit():
                continue
            try:
                with open('/proc/%s/stat' % d) as f:
                    st = f.read()
                if int(st.rsplit(')', 1)[1].split()[3]) != pgid:
                    continue
                with open('/proc/%s/status' % d) as f:
                    for l in f:
                        if l.startswith('VmRSS:'):
                            best = max(best, int(l.split()[1]) // 1024)
            except (OSError, ValueError, IndexError):
                continue
    except OSError:
        pass
    return best


def game_pids(pgid):
    out = []
    try:
        for d in os.listdir('/proc'):
            if d.isdigit():
                try:
                    with open('/proc/%s/stat' % d) as f:
                        if int(f.read().rsplit(')', 1)[1].split()[3]) == pgid:
                            out.append(int(d))
                except (OSError, ValueError, IndexError):
                    pass
    except OSError:
        pass
    return out


def killgroup(pgid, sig=signal.SIGKILL):
    try:
        os.killpg(pgid, sig)
    except OSError:
        pass


def lagfile(path, val):
    try:
        if val is None:
            if os.path.exists(path):
                os.remove(path)
        else:
            with open(path + '.tmp', 'w') as f:
                f.write(val)
            os.replace(path + '.tmp', path)
    except OSError:
        pass


BTN = [0x4000, 0x2000, 0x8000, 0x1000, 0x4000, 0x8000, 0x0100 | 0x4000]   # cross circle square triangle ... (+ L)


class Driver:
    """Random attack / move presses on every copy (the fight_drive.py pattern), as steps of the run's event loop."""

    def __init__(self, copies, seed, chords=False):
        self.chords = chords
        self.copies = copies
        self.rnd = {c.side: random.Random(seed * 100 + i) for i, c in enumerate(copies)}
        self.nxt = {c.side: 0.0 for c in copies}

    def step(self, now):
        for c in self.copies:
            if now < self.nxt[c.side] or c.proc is None or c.proc.poll() is not None or getattr(c, 'frozen', False) or now < getattr(c, 'scripted_until', 0):
                continue
            r = self.rnd[c.side]
            try:
                with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=2) as s:
                    if self.chords and r.random() < 0.15:   # L+R, R+Circle (summon), Triangle+Circle, Square+Cross: EX Burst / summon / assist chords, held a bit longer
                        s.sendall(('B %x %d\n' % (r.choice([0x300, 0x2200, 0x3000, 0xC000, 0x1200]), r.randint(150, 400))).encode())
                    elif r.random() < 0.6:
                        s.sendall(('B %x %d\n' % (r.choice(BTN), r.randint(60, 220))).encode())
                    else:
                        s.sendall(('A %d %d %d\n' % (r.choice([0, 64, 128, 192, 255]), r.choice([0, 64, 128, 192, 255]), r.randint(100, 500))).encode())
                    s.makefile('rb').readline()
            except OSError:
                pass
            self.nxt[c.side] = now + r.uniform(0.08, 0.4)


def walk_1v1(A, B, slack=1.0):
    """boot -> title -> save -> Communications -> Online Lobby -> battle request -> Lightning -> Enter Battle (rt.py / mp_drive.sh sequence).
    Returns True when both logged the link. The caller's lag file is written by `at_enter` after the last press, like mp_drive's gate."""
    nap = lambda s: time.sleep(s * m.SCALE * slack)
    both = (A, B)
    for c in both:
        m.wait(lambda c=c: 'Debug socket listening' in c.text(), 180, 'debug socket ' + c.side)
    nap(25)
    bt = lambda c, mask, ms=120: c.cmd('B %x %d' % (mask, ms))

    shots = [0]

    def b2(mask, s):
        for c in both:
            bt(c, mask)
        nap(s)
        if os.environ.get('RBQA_WALK_SHOTS'):   # diagnostics: a screenshot of both copies after every step of the walk
            shots[0] += 1
            for c in both:
                c.cmd('S %s' % os.path.join(c.out, 'walk_%s_%02d.tga' % (c.side, shots[0])))
    b2(0x4000, 6); b2(0x4000, 4); b2(0x4000, 8); b2(0x2000, 4)
    b2(0x40, .6); b2(0x40, .6); b2(0x4000, 5)
    b2(0x4000, 6); b2(0x4000, 11)
    if os.environ.get('RBQA_WALK_OLD'):
        bt(A, 0x10); nap(.8); bt(A, 0x4000); nap(3); bt(A, 0x4000); nap(6)
        bt(B, 0x4000); nap(4)
    else:
        # (11 Dec) the lobby steps wait for the matching session instead of fixed naps: most walk ERRORs (10-13 % of runs on this host, every run on the
        # desktop) were A pressing "request" before B's hello (every 5 s) had listed B, so no request went out ('matching 1 request sent' missing on A).
        # Waits: both copies' matching started, then B listed on A (`first hello from`, runtime log), A's request out, B's request in, then established.
        def logw(c, pat, secs, what):
            end = time.time() + secs * m.SCALE * slack
            while time.time() < end:
                if re.search(pat, c.text()):
                    return True
                time.sleep(0.3)
            print('[suite] walk: no %s on %s within %.0f s' % (what, c.side, secs * m.SCALE * slack), file=sys.stderr, flush=True)
            return False
        for c in both:
            logw(c, r'\[ADHOC\] matching \d+ started', 30, 'matching start')
        logw(A, r'\[ADHOC\] matching \d+ first hello from', 20, 'hello from B')
        nap(.5)
        for i in range(3):   # (a press lost to a busy screen: the request again)
            bt(A, 0x10); nap(.8); bt(A, 0x4000); nap(3); bt(A, 0x4000)
            if logw(A, r'\[ADHOC\] matching \d+ request sent to', 6, 'request sent'):
                break
        if logw(B, r'\[ADHOC\] matching \d+ request from', 10, 'request in'):
            nap(.5)
        for i in range(3):
            bt(B, 0x4000)
            if logw(B, r'\[ADHOC\] matching \d+ (accept sent|established)', 4, 'accept'):
                break
        logw(A, r'\[ADHOC\] matching \d+ accepted by', 10, 'established')
        nap(3)
    for k in (A.env.get('PICK') or '').split(','):   # extra d-pad presses on the character grid before Cross (scenario `pick`; 12 Dec: they came after the first Cross, inside the
        if k:                                         # 'Play as this character?' dialog, and moved it to NO: every pick stayed Lightning)
            b2(m.BTN[k], 0.8)
    b2(0x4000, 2.5)
    b2(0x4000, 5.5)
    b2(0x4000, 25); b2(0x4000, 20)
    return True


def finish_walk(A, B, slack=1.0):
    nap = lambda s: time.sleep(s * m.SCALE * slack)
    for c in (A, B):
        c.cmd('B %x 120' % 0x4000)
    nap(1)
    end = time.time() + 90 * m.SCALE
    while time.time() < end:
        if all('[NETLINK] linked with' in c.text() for c in (A, B)):
            return True
        for c in (A, B):
            if '[NETLINK] linked with' not in c.text():
                c.cmd('B %x 100' % 0x4000)
        nap(3)
    return False


def run_1v1(sc, out, slot):
    # 11 Dec: walk_1v1 presses through the title and the menus on fixed timings; mp_test's copies have booted menu-free by default since the harness speed-ups
    # (#211, MP_WALK=fast), which put every press one screen late (both copies ended on Search for a Room: every 1v1 scenario was ERROR, no link). The 1v1 runs boot the full way.
    m.FAST = False
    env_common = {'PSPRECOMP_ROLLBACK': '1', 'PSPRECOMP_NET_LINK_LOG': '1', 'PSPRECOMP_NET_TRACE': '0', 'PSPRECOMP_PAD_BACKGROUND': '1', 'PSPRECOMP_ADHOC_SPAN': '4', 'MP_NETMODE': 'lan',
                  'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_AUDIO': '0', 'PSPRECOMP_SPECTATE_DEBUG': '1'}
    for kv in filter(None, os.environ.get('RBQA_ENV', '').split(';')):   # extra variables for both copies (diagnostic runs): RBQA_ENV='K=V;K2=V2'
        k, _, v = kv.partition('='); env_common[k.strip()] = v
    m.PORT['A'], m.PORT['B'] = 9500 + 2 * slot, 9501 + 2 * slot
    udp = 49000 + 32 * slot
    lagA, lagB = os.path.join(out, 'lag_A'), os.path.join(out, 'lag_B')
    ea = dict(env_common, **sc['env'], **sc['env_a'], PSPRECOMP_ADHOC_PORT=str(udp), PSPRECOMP_ADHOC_PEERS='127.0.0.1:%d' % (udp + 8), MP_FPS=str(sc['fps_a']), PSPRECOMP_NET_SIMLAG_FILE=lagA,
              MP_SAVE=SAVE)
    eb = dict(env_common, **sc['env'], **sc['env_b'], PSPRECOMP_ADHOC_PORT=str(udp + 8), PSPRECOMP_ADHOC_PEERS='127.0.0.1:%d' % udp, MP_FPS=str(sc['fps_b']), PSPRECOMP_NET_SIMLAG_FILE=lagB,
              MP_SAVE=SAVE)
    for kv in filter(None, os.environ.get('RBQA_ENV_B', '').split(';')):   # copy B only (diagnostic runs; MP_INI=... adds settings lines)
        kk, _, vv = kv.partition('='); eb[kk.strip()] = vv
    if sc.get('pick'):
        ea['PICK'] = eb['PICK'] = sc['pick']
    ea.setdefault('PSPRECOMP_ROLLBACK_DESYNCSHOT', os.path.join(out, 'desync_A')); eb.setdefault('PSPRECOMP_ROLLBACK_DESYNCSHOT', os.path.join(out, 'desync_B'))   # (12 Dec) frames recorded at each split
    A, B = m.Copy('A', WORK, out, ea), m.Copy('B', WORK, out, eb)
    m.SCALE = m.load_scale()
    res = {'walk': False}
    tails = {'A': Tail(A.log, 'A'), 'B': Tail(B.log, 'B')}
    rss = {'A': [], 'B': []}
    windows, notes = [], []
    pidfile = os.path.join(out, 'pgids.txt')
    try:
        if sc.get('lag_from_start'):   # (10 Dec) the lossy link from the first packet on: lobby, match start and fight (net_mobile)
            lagfile(lagA, sc['lag_from_start'][0]); lagfile(lagB, sc['lag_from_start'][1])
        A.start(); B.start()
        with open(pidfile, 'w') as f:
            f.write('%d %d\n' % (A.proc.pid, B.proc.pid))
        walk_1v1(A, B)
        if sc.get('simlag'):   # the test lag starts when the fight is entered (the menu walk is not slowed down)
            lagfile(lagA, sc['simlag']); lagfile(lagB, sc['simlag'])
        if sc.get('simlag_ab'):   # (10 Dec) a different link per direction from the fight on: (into A, into B)
            lagfile(lagA, sc['simlag_ab'][0]); lagfile(lagB, sc['simlag_ab'][1])
        ok = finish_walk(A, B)
        for t in tails.values():
            t.poll()
        res['walk'] = ok
        if any('[CLOUD] Google Drive sync on' in c.text() for c in (A, B)):
            raise RuntimeError('cloud sync active in a test copy')
        if not ok:
            res['walk_failed'] = 'no [NETLINK] linked with within the walk'
            return res, tails, rss, 0, 0, windows, {'A': False, 'B': False}
        drv = Driver([A, B], sc.get('seed', 1), sc.get('chords', False))
        t_link = time.time()
        settle = 8 * m.SCALE
        fight_t0 = t_link + settle
        fight_end = fight_t0 + sc['secs']
        tl = sorted(sc['timeline'], key=lambda x: x[0])
        done = [False] * len(tl)
        pending_cont = []
        killed = set()
        next_poll = next_rss = 0
        while time.time() < fight_end:
            now = time.time()
            rel = now - fight_t0
            for i, (t, act, arg) in enumerate(tl):
                if not done[i] and rel >= t:
                    done[i] = True
                    if act == 'lag':
                        lagfile(lagA, arg); lagfile(lagB, arg)
                    elif act == 'stop':
                        side, dur = arg.split(':')
                        c = A if side == 'A' else B
                        killgroup(c.proc.pid, signal.SIGSTOP); c.frozen = True
                        pending_cont.append((now + float(dur), c))
                    elif act == 'exmode':   # (12 Dec) EX Mode on cue: R + Square held (the gauge filled by PSPRECOMP_NETLINK_TEST_EXFULL around this time)
                        c = A if arg == 'A' else B
                        c.scripted_until = now + 3.0
                        def eseq(c=c, rel=rel):
                            time.sleep(0.8)
                            for cmd in ('B 8200 400', 'S %s' % os.path.join(c.out, 'exmode_%s_%02d_a.tga' % (c.side, int(rel)))):
                                try:
                                    with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=2) as so:
                                        so.sendall((cmd + '\n').encode()); so.makefile('rb').readline()
                                except OSError:
                                    pass
                                time.sleep(0.6)
                        threading.Thread(target=eseq, daemon=True).start()
                        notes.append('EX Mode pressed on %s at %.1f s' % (arg, rel))
                    elif act == 'summon':   # (12 Dec) a manual summon on cue: neutral, R, R + Circle, R (docs/tag-team.md "Summonstones, fifth round"); the work save's Vaan has one
                        c = A if arg == 'A' else B
                        c.scripted_until = now + 3.0
                        def bseq(c=c, rel=rel):
                            def shot(tag):
                                try:
                                    with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=2) as so:
                                        so.sendall(('S %s\n' % os.path.join(c.out, 'summon_%s_%02d_%s.tga' % (c.side, int(rel), tag))).encode()); so.makefile('rb').readline()
                                except OSError:
                                    pass
                            def rd(cc, addr, n):
                                with socket.create_connection(('127.0.0.1', m.PORT[cc.side]), timeout=2) as so:
                                    so.sendall(('R %x %d\n' % (addr, n)).encode()); f = so.makefile('rb'); hd = f.readline().split()
                                    return f.read(int(hd[1])) if hd and hd[0] == b'OK' else b''
                            def sumstate(tag):   # summon manager entries (bs + 0x754, 40 bytes per side: +8 use pending, +20 stone id) and the slot fighters' uses left (actor + 0x10CE)
                                for cc in (A, B):
                                    try:
                                        bs = struct.unpack('<I', rd(cc, 0x089D6A10, 4))[0]
                                        e = rd(cc, bs + 0x754, 80); fs = struct.unpack('<2I', rd(cc, bs + 56, 8))
                                        uses = [struct.unpack('<h', rd(cc, a + 0x10CE, 2))[0] for a in fs]
                                        line = '[SUMSTATE] %s %s: bs %08X side0 pend %d stone %d, side1 pend %d stone %d, uses %s' % (tag, cc.side, bs, struct.unpack_from('<I', e, 8)[0], struct.unpack_from('<I', e, 20)[0],
                                                                                                                                   struct.unpack_from('<I', e, 48)[0], struct.unpack_from('<I', e, 60)[0], uses)
                                    except (OSError, struct.error, IndexError, ValueError) as ex:
                                        line = '[SUMSTATE] %s %s: read failed (%s)' % (tag, cc.side, ex)
                                    notes.append(line)
                            time.sleep(0.8); shot('pre'); sumstate('pre')
                            for mask in (0x200, 0x2200, 0x200):
                                try:
                                    with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=2) as so:
                                        so.sendall(('B %x 320\n' % mask).encode()); so.makefile('rb').readline()
                                except OSError:
                                    pass
                                time.sleep(0.3)
                            time.sleep(0.4); shot('a'); sumstate('a'); time.sleep(1.0); shot('b'); sumstate('b')
                        threading.Thread(target=bseq, daemon=True).start()
                        notes.append('summon pressed on %s at %.1f s' % (arg, rel))
                    elif act == 'kill':
                        c = A if arg == 'A' else B
                        killgroup(c.proc.pid, signal.SIGKILL); killed.add(arg)
                        notes.append('killed %s at %.1f s' % (arg, rel))
            for pc in list(pending_cont):
                if now >= pc[0]:
                    killgroup(pc[1].proc.pid, signal.SIGCONT); pc[1].frozen = False; pending_cont.remove(pc)
            drv.step(now)
            if now >= next_poll:
                for t in tails.values():
                    t.poll()
                next_poll = now + 0.4
            if now >= next_rss:
                for c in (A, B):
                    if c.side not in killed:
                        rss[c.side].append((now, group_rss(c.proc.pid)))
                next_rss = now + 4
                if not all(c.proc.poll() is None or c.side in killed for c in (A, B)):
                    notes.append('a copy exited at %.1f s' % (now - fight_t0))
                    break
            time.sleep(0.01)
        fight_t1 = time.time()
        for (w0, w1) in sc.get('windows', []):
            windows.append((fight_t0 + w0, fight_t0 + w1))
        if sc.get('expect') == 'peer_leaves':
            # A must stay alive and answer on its debug socket; record what its link did in the next 30 s
            a_end = time.time() + 30 * m.SCALE
            while time.time() < a_end:
                for t in tails.values():
                    t.poll()
                if tails['A'].ev and any(k == 'bend' and t >= fight_t0 + 25 for (t, k, g) in tails['A'].ev):
                    break
                time.sleep(0.25)
            fight_t1 = time.time()
        for c in (A, B):
            if getattr(c, 'frozen', False):
                killgroup(c.proc.pid, signal.SIGCONT)
        for t in tails.values():
            t.poll()
        alive = {c.side: (c.proc.poll() is None and bool(game_pids(c.proc.pid))) for c in (A, B)}
        resp = {}
        for c in (A, B):
            if alive[c.side]:
                try:
                    resp[c.side] = c.cmd('B 0 10') is not None
                except OSError:
                    resp[c.side] = False
        res['debug_socket_responds'] = resp
        res['notes'] = notes
        return res, tails, rss, fight_t0, fight_t1, windows, alive
    finally:
        A.stop(); B.stop()
        for c in (A, B):
            killgroup(c.proc.pid) if c.proc else None


def run_tag(sc, out, slot):
    """Tag team through mp_diverge.py (its own walk, relay and compare), then the rollback checks on its logs."""
    env = dict(sc['env'])
    # (rollback is opt-in through the settings (net_rollback=1, 12 Dec); set explicitly so a run does not depend on the copy's settings.ini. A baseline's ROLLBACK=0 turns all three off.)
    rb = '0' if env.get('PSPRECOMP_ROLLBACK') == '0' else '1'
    for k in ('PSPRECOMP_ROLLBACK', 'PSPRECOMP_TTROLLBACK', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK'): env.setdefault(k, rb)
    if sc.get('simlag'):
        env['PSPRECOMP_NET_SIMLAG'] = sc['simlag']
    for kv in filter(None, os.environ.get('RBQA_ENV', '').split(';')):   # extra variables for both copies (diagnostic runs), as in run_1v1
        k, _, v = kv.partition('='); env[k.strip()] = v
    envs = ' '.join('%s=%s' % kv for kv in env.items())
    cmd = [sys.executable, os.path.join(HERE, 'mp_diverge.py'), '--work', WORK, '--mode', sc.get('mode', 'team2'), '--net', 'lan', '--slot', str(10 + slot), '--out', out,
           '--secs', str(sc['secs']), '--save-b', SAVE, '--env', envs + ' PSPRECOMP_NET_LINK_LOG=1']
    envb = ' '.join(kv.strip() for kv in filter(None, os.environ.get('RBQA_ENV_B', '').split(';')))   # copy B only (diagnostic runs), as in run_1v1
    if envb:
        cmd += ['--env-b', envb]
    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=open(os.path.join(out, 'mp_diverge.out'), 'w'), stderr=subprocess.STDOUT, start_new_session=True)
    res = {'walk': True, 'cmd': ' '.join(cmd)}
    open(os.path.join(out, 'pgids.txt'), 'w').write('%d\n' % p.pid)
    try:
        rc = p.wait(sc.get('timeout', 1200) - 60)
    except subprocess.TimeoutExpired:
        killgroup(p.pid)
        rc = -9
    res['mp_diverge_rc'] = rc
    t1 = time.time()
    tails = {}
    for s in 'AB':
        tl = Tail(os.path.join(out, 'run_%s.log' % s), s, timed=False)
        tl.poll()
        tails[s] = tl
    res['walk'] = rc in (0, 1)
    if rc not in (0, 1):
        res['walk_failed'] = 'mp_diverge rc=%s' % rc
    return res, tails, {}, t0, t1, [], {'A': True, 'B': True}


def tag_checks(sc, res, tails, M, C):
    rep = os.path.join(res.get('out', ''), 'report.txt')
    txt = ''
    try:
        txt = open(rep).read()
    except OSError:
        pass
    M['mp_diverge_rc'] = res.get('mp_diverge_rc')
    M['report_head'] = txt[:600]
    C[:] = [c for c in C if c['name'] in ('no_crash', 'no_cloud_sync', 'no_drawsync_timeout', 'rollback_active', 'resim_exact', 'forced_rollbacks_ran', 'no_noop_rollbacks')] if not sc.get('rollback', True) is False else \
        [c for c in C if c['name'] in ('no_crash', 'no_cloud_sync', 'no_drawsync_timeout')]
    C.append(ck('mp_diverge_pass', res.get('mp_diverge_rc') == 0, res.get('mp_diverge_rc'), 0, 'line-up / NETSYNC / banter / result compare, battle finished'))
    # (11 Dec) a tag rollback frame delivered from outside a root pass (the game's loading loop, after a 'wait' answer) left that copy one battle-clock step apart in every
    # run that had one (tag2_rb_100 5 of 10, ffa_rb 4 of 6; strict intro window with a re-simulation pending); none in the passing runs. PSPRECOMP_TTRB_INTRO_FIRE_OLD=1 fails it.
    if sc.get('rollback', True) is not False:
        no = sum(tl.cnt.get('tt_outside', 0) for tl in tails.values())
        M['tt_outside_frames'] = no
        C.append(ck('tt_no_outside_frame', no == 0, no, 0, 'no frame delivered from the loading loop'))
    nm = 0
    for tl in tails.values():
        for (_, k, g) in tl.ev:
            if k == 'netsync':
                nm += int(g[1])
    M['netsync_mismatches'] = nm
    C.append(ck('netsync_no_mismatch', nm == 0, nm, 0))
    mt = re.findall(r'(\d+) mismatched', txt)
    if mt:
        C.append(ck('report_mismatch', all(int(x) == 0 for x in mt), mt, 0))


def inner_run(spec_path):
    sc = json.load(open(spec_path))
    out = sc['_out']
    slot = sc['_slot'] + int(os.environ.get('RBQA_SLOT0', '0'))   # RBQA_SLOT0: offset (ports / UDP) so two suite runs can share the machine
    os.makedirs(out, exist_ok=True)
    t0 = time.time()
    result = {'name': sc['name'], 'run': sc['_run'], 'cls': sc['cls'], 'out': out, 'status': 'ERROR', 'checks': [], 'metrics': {}}
    try:
        fn = run_tag if sc['kind'] == 'tag' else run_1v1
        res, tails, rss, f0, f1, windows, alive = fn(sc, out, slot)
        result.update({k: v for k, v in res.items() if k not in ('out',)})
        result['walk'] = res.get('walk')
        if not res.get('walk'):
            result['error'] = res.get('walk_failed', 'walk failed')
        else:
            M, C = analyze(sc, tails, rss, f0, f1, windows, alive, timed=(sc['kind'] != 'tag'))
            if sc.get('expect') == 'rb_off_one':
                rb_off_one_verdict(sc, tails, M, C)
            if sc['kind'] == 'tag':
                tag_checks(sc, dict(res, out=out), tails, M, C)
            if sc.get('expect') == 'peer_leaves':
                be = [b for b in M['battle_end']]
                a_alive = alive.get('A') and result.get('debug_socket_responds', {}).get('A', False)
                M['peer_leave_behaviour'] = {'A_battle_end': [b for b in be if b[0] == 'A'], 'A_alive': alive.get('A'), 'A_debug_socket': result.get('debug_socket_responds')}
                C.append(ck('survivor_responsive', a_alive, M['peer_leave_behaviour'], 'A alive and answering'))
                C.append(ck('survivor_ends_battle', any(b[0] == 'A' for b in be), [b for b in be if b[0] == 'A'], 'A logs "battle ends" within 30 s of B leaving', 'otherwise A waits for the missing player forever'))
            result['metrics'], result['checks'] = M, C
            result['status'] = 'PASS' if all(c['ok'] for c in C) else 'FAIL'
            result['failed_checks'] = [c['name'] for c in C if not c['ok']]
    except Exception as e:   # noqa
        import traceback
        result['error'] = '%s: %s' % (type(e).__name__, e)
        result['trace'] = traceback.format_exc()[-1500:]
    result['seconds'] = round(time.time() - t0)
    json.dump(result, open(os.path.join(out, 'result.json'), 'w'), indent=1, default=str)


# ----------------------------------------------------------------------------------------------------------------- orchestration
def spawn(sc, run_i, outroot, slot):
    d = os.path.join(outroot, '%s_r%d' % (sc['name'], run_i))
    os.makedirs(d, exist_ok=True)
    spec = dict(sc, _out=d, _slot=slot, _run=run_i, seed=run_i + 1)
    sp = os.path.join(d, 'spec.json')
    json.dump(spec, open(sp, 'w'), indent=1)
    p = subprocess.Popen([sys.executable, os.path.abspath(__file__), '_run', sp], stdout=open(os.path.join(d, 'runner.out'), 'w'), stderr=subprocess.STDOUT, start_new_session=True)
    return {'p': p, 'sc': sc, 'run': run_i, 'dir': d, 'slot': slot, 'deadline': time.time() + sc.get('timeout', 900)}


def reap(job, why):
    killgroup(job['p'].pid)
    try:
        for tok in open(os.path.join(job['dir'], 'pgids.txt')).read().split():
            killgroup(int(tok))
    except OSError:
        pass
    try:
        job['p'].wait(10)
    except subprocess.TimeoutExpired:
        pass


def load_result(job):
    try:
        return json.load(open(os.path.join(job['dir'], 'result.json')))
    except (OSError, ValueError):
        return {'name': job['sc']['name'], 'run': job['run'], 'status': 'ERROR', 'error': 'no result (runner died or timed out)', 'out': job['dir'], 'checks': [], 'metrics': {}}


def summarize(results, scs):
    rows = []
    by = {}
    for r in results:
        by.setdefault(r['name'], []).append(r)
    for sc in scs:
        rs = by.get(sc['name'], [])
        n = len(rs)
        ok = sum(1 for r in rs if r['status'] == 'PASS')
        fail = sum(1 for r in rs if r['status'] == 'FAIL')
        err = sum(1 for r in rs if r['status'] == 'ERROR')
        reasons = {}
        for r in rs:
            for c in r.get('failed_checks', []):
                reasons[c] = reasons.get(c, 0) + 1
            if r['status'] == 'ERROR':
                reasons['ERROR:' + (r.get('error') or '')[:40]] = reasons.get('ERROR:' + (r.get('error') or '')[:40], 0) + 1
        valid = ok + fail
        rows.append({'scenario': sc['name'], 'class': sc['cls'], 'runs': n, 'pass': ok, 'fail': fail, 'error': err,
                     'fail_rate': (round(fail / valid, 2) if valid else None), 'verdict': ('PASS' if valid and not fail else 'FAIL' if fail else 'ERROR'), 'reasons': reasons})
    return rows


def table(rows):
    w = max([len(r['scenario']) for r in rows] + [8])
    out = ['%-*s  %-11s %4s %4s %4s %4s  %6s  %s' % (w, 'scenario', 'class', 'runs', 'pass', 'fail', 'err', 'rate', 'failing checks')]
    for r in rows:
        rs = ', '.join('%s x%d' % kv for kv in sorted(r['reasons'].items(), key=lambda x: -x[1]))
        out.append('%-*s  %-11s %4d %4d %4d %4d  %6s  %s  %s' % (w, r['scenario'], r['class'], r['runs'], r['pass'], r['fail'], r['error'],
                                                               ('%d%%' % round(100 * r['fail_rate'])) if r['fail_rate'] is not None else '-', r['verdict'], rs))
    return '\n'.join(out)


def cmd_run(a):
    scs = pick(a)
    if not scs:
        raise SystemExit('no scenarios selected')
    if os.environ.get('RBQA_SECS'):   # diagnostic: longer / shorter fights (e.g. RBQA_SECS=180 for an RSS plateau check)
        for sc in scs: sc['secs'] = int(os.environ['RBQA_SECS'])
    ts = time.strftime('%Y%m%d_%H%M%S')
    outroot = os.path.abspath(a.out or os.path.join(RIG, 'runs', ts))
    os.makedirs(outroot, exist_ok=True)
    if not os.path.exists(os.path.join(WORK, 'build', 'psprecomp_runtime')):
        raise SystemExit('no runtime in %s/build (build it: see docs/rollback-qa.md)' % WORK)
    for bad in ('cloud.ini', 'cloud'):
        if os.path.exists(os.path.join(WORK, bad)):
            raise SystemExit('%s/%s exists: test dirs must not carry cloud sync' % (WORK, bad))
    if a.repeats is None:
        queue = [(sc, r) for sc in scs for r in range(sc.get('repeats', 1))]
    else:
        queue = [(sc, r) for r in range(a.repeats) for sc in scs]
    free = list(range(a.jobs))
    running, results = [], []
    t_start = time.time()
    print('[suite] %d runs of %d scenarios, %d at a time, out %s' % (len(queue), len(scs), a.jobs, outroot), flush=True)
    while queue or running:
        while queue and free:
            sc, r = queue.pop(0)
            slot = free.pop(0)
            running.append(spawn(sc, r, outroot, slot))
            print('[suite] start %s r%d (slot %d)' % (sc['name'], r, slot), flush=True)
        # wait for any job: block on the oldest with a timeout (no poll loop: wait() with the nearest deadline)
        j = min(running, key=lambda x: x['deadline'])
        try:
            j['p'].wait(max(1, j['deadline'] - time.time()))
        except subprocess.TimeoutExpired:
            pass
        for j in list(running):
            rc = j['p'].poll()
            late = time.time() > j['deadline']
            if rc is None and not late:
                continue
            if rc is None:
                reap(j, 'timeout')
            reap(j, 'done')
            r = load_result(j)
            if rc is None:
                r['status'] = 'ERROR'; r['error'] = 'timeout after %ds' % j['sc'].get('timeout', 900)
            results.append(r)
            running.remove(j); free.append(j['slot'])
            print('[suite] %-5s %s r%d %s %s' % (r['status'], j['sc']['name'], j['run'], r.get('failed_checks', r.get('error', '')), '(%ss)' % r.get('seconds', '?')), flush=True)
    rows = summarize(results, scs)
    doc = {'time': ts, 'seconds': round(time.time() - t_start), 'host': socket.gethostname(), 'commit': subprocess.run(['git', '-C', HERE, 'rev-parse', '--short', 'HEAD'], capture_output=True, text=True).stdout.strip(),
           'summary': rows, 'runs': results}
    json.dump(doc, open(os.path.join(outroot, 'results.json'), 'w'), indent=1, default=str)
    tb = table(rows)
    open(os.path.join(outroot, 'summary.txt'), 'w').write(tb + '\n')
    print(tb)
    print('[suite] results: %s/results.json' % outroot)
    bad = [r for r in rows if r['verdict'] != 'PASS']
    return 1 if any(r['verdict'] == 'FAIL' for r in rows) else (2 if bad else 0)


def load_runs(dirs):
    import glob
    out = []
    for d in dirs:
        for p in sorted(glob.glob(os.path.join(os.path.expanduser(d), '**', 'result.json'), recursive=True)):
            try:
                out.append(json.load(open(p)))
            except (OSError, ValueError):
                pass
    return out


def cmd_gate(a):
    """The 'rock solid' exit gate (~/dissidia/rollback/opus_design_review.md section 4): PASS / FAIL / INCOMPLETE per criterion over the results under --dirs."""
    runs = [r for r in load_runs(a.dirs.split(',')) if r.get('status') in ('PASS', 'FAIL')]
    by = {}
    for r in runs:
        by.setdefault(r['name'], []).append(r)
    rows = []

    def crit(name, scen, need, bad_fn, what, strict_need=True):
        rs = [r for n in scen for r in by.get(n, [])]
        bad = [r for r in rs if bad_fn(r)]
        n = len(rs)
        if n < need:
            v = 'INCOMPLETE' if not bad else 'FAIL'
        else:
            v = 'FAIL' if bad else 'PASS'
        rows.append((name, v, '%d runs (need %d), %d bad' % (n, need, len(bad)), what))
    M = lambda r: r.get('metrics', {})
    cnt = lambda r, k: M(r).get('counts', {}).get(k, 0)
    crit('determinism 30', ['gate_det_30', 'det_force7_30'], a.det_runs, lambda r: cnt(r, 'verify') > 0, '0 VERIFY mismatches in forced-rollback runs at 30 fps')
    crit('determinism 30v120', ['gate_det_30v120'], a.det_runs, lambda r: cnt(r, 'verify') > 0, '0 VERIFY at 30 vs 120 fps')
    crit('determinism 30v1000', ['gate_det_30v1000'], a.det_runs, lambda r: cnt(r, 'verify') > 0, '0 VERIFY at 30 vs 1000 fps')
    crit('determinism chords', ['gate_det_chords'], a.det_runs, lambda r: cnt(r, 'verify') > 0, '0 VERIFY with EX Burst / summon chords pressed (coverage of the moves themselves is not verified)')
    crit('lag 100: no divergence', ['gate_net100'], 20, lambda r: M(r).get('divergences', 1) > 0, '0 divergences (per check) in >= 20 runs at SIMLAG 100,20,2')
    crit('lag 100: no resync', ['gate_net100'], 20, lambda r: M(r).get('resyncs_requested', 1) > 0, '0 resyncs in those runs')
    crit('lag 250: resyncs', ['gate_net250'], 10, lambda r: M(r).get('resyncs_requested', 9) > 1 or any(x >= 500 for x in M(r).get('resync_ms', [])), '<= 1 resync per run, each < 500 ms (SIMLAG 250,60,10, >= 10 runs)')
    for nm in ('fault_corrupt_300', 'fault_corrupt_20_load', 'fault_corrupt_pad_300', 'fault_loss_burst', 'fault_stall5', 'fault_peer_leaves', 'fault_rb_off_one'):
        crit('fault ' + nm[6:], [nm], 1, lambda r: r['status'] != 'PASS', 'the fault scenario PASSes (detected, repaired or degraded, battle continues)')
    crit('soak 10 min', ['soak_10min'], 1, lambda r: r['status'] != 'PASS' or M(r).get('divergences', 1) > 0, 'PASS with 0 divergences, RSS slope <= 8 MB/min')
    crit('tag 2v2 SIMLAG 100', ['tag2_rb_100'], 10, lambda r: r['status'] != 'PASS', '>= 10 runs, 0 divergences')
    crit('FFA SIMLAG 100', ['ffa_rb_100'], 10, lambda r: r['status'] != 'PASS', '>= 10 runs, 0 divergences')
    crit('ROLLBACK=0 baselines', ['mode_rb0_0', 'mode_rb0_100', 'tag2_rb0_0', 'tag2_rb0_100', 'ffa_rb0_100'], 5, lambda r: r['status'] != 'PASS', 'lock-step baselines still PASS')
    dev = [r for r in load_runs([os.path.join(RIG, 'device')]) if r.get('name') == 'device']
    rows.append(('devices Deck-vs-RP6', 'PASS' if len(dev) >= 10 and not any(r['status'] != 'PASS' for r in dev) else ('FAIL' if any(r['status'] != 'PASS' for r in dev) else 'INCOMPLETE'),
                 '%d device fights (need 10), %d bad' % (len(dev), sum(1 for r in dev if r['status'] != 'PASS')), '0 divergences, 0 DrawSync timeouts (BGM / flashing need eyes or ears: not judged here)'))
    w = max(len(r[0]) for r in rows)
    for r in rows:
        print('%-*s  %-10s %-34s %s' % (w, r[0], r[1], r[2], r[3]))
    allv = [r[1] for r in rows]
    print('GATE: %s' % ('PASS' if all(v == 'PASS' for v in allv) else 'FAIL' if 'FAIL' in allv else 'INCOMPLETE'))
    json.dump([dict(zip(('criterion', 'verdict', 'counts', 'what'), r)) for r in rows], open(os.path.join(os.path.expanduser(a.dirs.split(',')[0]), 'gate.json'), 'w'), indent=1)
    return 0 if all(v == 'PASS' for v in allv) else 1


TIMING_KEYS = ('max_gap_s', 'max_gap_in_fault_s', 'fps_min', 'fps_median', 'wait_storm_10s', 'rss_mb_per_min', 'rss_mb_last', 'rss_mb_first')


def cmd_reanalyze(a):
    """Recompute counts / divergences / checks of finished 1-on-1 runs from their logs (after a parser fix); the live timing metrics are kept."""
    import glob
    n = 0
    for rj in sorted(glob.glob(os.path.join(a.dir, '*', 'result.json'))):
        d = os.path.dirname(rj)
        r = json.load(open(rj))
        sp = os.path.join(d, 'spec.json')
        if r.get('status') in ('ERROR',) or not os.path.exists(sp) or not r.get('metrics') or json.load(open(sp)).get('kind') == 'tag':
            continue
        sc = json.load(open(sp))
        old = r['metrics']
        tails = {}
        for sd in 'AB':
            t = Tail(os.path.join(d, 'run_%s.log' % sd), sd, timed=False)
            t.poll(); tails[sd] = t
        timing = {k: old[k] for k in TIMING_KEYS if k in old}
        if old.get('divergences'):
            timing['max_gap_s'] = 0.0   # the old stall metric counted missing 'agrees' during a divergence as a stall: not measured for this run
            timing['stall_note'] = 'unmeasured (old metric)'
        alive = {'A': True, 'B': True}
        if sc.get('expect') == 'peer_leaves':
            alive = {'A': True, 'B': False}
        M, C = analyze(sc, tails, {}, 0, 0, [], alive, timed=False, timing=timing or None)
        if sc.get('expect') == 'rb_off_one':
            rb_off_one_verdict(sc, tails, M, C)
        if sc.get('expect') == 'peer_leaves':
            be = M['battle_end']
            C.append(ck('survivor_responsive', r.get('debug_socket_responds', {}).get('A', False), r.get('debug_socket_responds'), 'A alive and answering'))
            C.append(ck('survivor_ends_battle', any(b[0] == 'A' for b in be), [b for b in be if b[0] == 'A'], 'A logs "battle ends" within 30 s of B leaving'))
        r['metrics'], r['checks'] = M, C
        r['status'] = 'PASS' if all(c['ok'] for c in C) else 'FAIL'
        r['failed_checks'] = [c['name'] for c in C if not c['ok']]
        json.dump(r, open(rj, 'w'), indent=1, default=str)
        n += 1
    res = [json.load(open(p)) for p in sorted(glob.glob(os.path.join(a.dir, '*', 'result.json')))]
    names = []
    for r in res:
        if r['name'] not in names:
            names.append(r['name'])
    allsc = {s['name']: s for s in scenarios()}
    rows = summarize(res, [allsc[nm] for nm in names if nm in allsc])
    tb = table(rows)
    json.dump({'summary': rows, 'runs': res}, open(os.path.join(a.dir, 'results.json'), 'w'), indent=1, default=str)
    open(os.path.join(a.dir, 'summary.txt'), 'w').write(tb + '\n')
    print('[reanalyze] %d runs' % n); print(tb)
    return 0


def cmd_analyze(a):
    tails = {}
    for s, p in (('A', a.log_a), ('B', a.log_b)):
        t = Tail(p, s, timed=False)
        t.poll()
        tails[s] = t
    sc = {'name': 'adhoc', 'secs': a.secs, 'rollback': not a.rb_off, 'limits': {}}
    M, C = analyze(sc, tails, {}, 0, 0, [], {'A': True, 'B': True}, timed=False)
    print(json.dumps({'metrics': M, 'checks': C}, indent=1, default=str))
    return 0 if all(c['ok'] for c in C) else 1


def claims_blocked(dev):
    """True when another session holds `dev` (a DEVICE <dev> ... line with no later DEVICE <dev> ... DONE line, ours excepted)."""
    state = None
    try:
        for l in open(CLAIMS, errors='replace'):
            mm = re.search(r'DEVICE (\w+) (\S+)(.*)$', l)
            if mm and mm.group(1) == dev:
                state = (mm.group(2), 'DONE' in mm.group(3), l.strip())
    except OSError:
        return None
    if state and not state[1] and state[0] != 'rollback-qa':
        return state[2]
    return None


def cmd_device(a):
    devs = [a.a, a.b]
    for d in devs:
        if d == 'host':
            continue
        b = claims_blocked(d)
        if b:
            print('[device] %s is claimed: %s' % (d, b)); return 2
    out = os.path.abspath(a.out or os.path.join(RIG, 'device', time.strftime('%Y%m%d_%H%M%S')))
    os.makedirs(out, exist_ok=True)
    stamp = lambda s: open(CLAIMS, 'a').write('%s DEVICE %s rollback-qa %s\n' % (time.strftime('%a %b %e %I:%M:%S %p %Z %Y'), s[0], s[1]))
    real = [d for d in devs if d != 'host']
    for d in real:
        stamp((d, 'rt.py %s<->%s rollback_suite' % (a.a, a.b)))
    try:
        cmd = [sys.executable, RT, '--a', a.a, '--b', a.b, '--out', out, '--simlag', a.simlag, '--secs', str(a.secs)]
        p = subprocess.run(cmd, timeout=a.secs + 1500)
        rc = p.returncode
    except subprocess.TimeoutExpired:
        rc = -9
    finally:
        for d in real:
            stamp((d, 'DONE'))
    import glob
    la, lb = glob.glob(out + '/log_A_*.txt'), glob.glob(out + '/log_B_*.txt')
    if not (la and lb):
        print('[device] no logs; rt.py rc=%s' % rc); return 2
    tails = {}
    for sd, pth in (('A', la[0]), ('B', lb[0])):
        t = Tail(pth, sd, timed=False); t.poll(); tails[sd] = t
    sc = {'name': 'device', 'secs': a.secs, 'limits': {}}
    M, C = analyze(sc, tails, {}, 0, 0, [], {'A': True, 'B': True}, timed=False)
    st = 'PASS' if all(c['ok'] for c in C) else 'FAIL'
    json.dump({'name': 'device', 'status': st, 'metrics': M, 'checks': C, 'devices': [a.a, a.b], 'simlag': a.simlag}, open(os.path.join(out, 'result.json'), 'w'), indent=1, default=str)
    print(st, [c['name'] for c in C if not c['ok']])
    return 0 if st == 'PASS' else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    p = sp.add_parser('list'); p.set_defaults(fn=lambda a: [print('%-24s %-11s %-28s %s' % (s['name'], s['cls'], ','.join(s['sets']), s['desc'])) for s in scenarios()] and 0)
    p = sp.add_parser('run')
    p.add_argument('--set', default=None); p.add_argument('--only', default=None)
    p.add_argument('--repeats', type=int, default=None, help='runs per scenario (default 1; the fight-start split happens in ~40%% of runs: use >= 5 for rates)')
    p.add_argument('--jobs', type=int, default=3, help='pairs of copies in parallel (each 2 game processes)')
    p.add_argument('--out', default=None); p.set_defaults(fn=cmd_run)
    p = sp.add_parser('analyze'); p.add_argument('log_a'); p.add_argument('log_b'); p.add_argument('--secs', type=float, default=0); p.add_argument('--rb-off', action='store_true'); p.set_defaults(fn=cmd_analyze)
    p = sp.add_parser('reanalyze'); p.add_argument('dir'); p.set_defaults(fn=cmd_reanalyze)
    p = sp.add_parser('gate'); p.add_argument('--dirs', required=True, help='comma list of run dirs (searched recursively for result.json)'); p.add_argument('--det-runs', type=int, default=10, dest='det_runs'); p.set_defaults(fn=cmd_gate)
    p = sp.add_parser('device'); p.add_argument('--a', required=True); p.add_argument('--b', required=True); p.add_argument('--simlag', default='0,0,0')
    p.add_argument('--secs', type=float, default=90); p.add_argument('--out', default=None); p.set_defaults(fn=cmd_device)
    p = sp.add_parser('_run'); p.add_argument('spec'); p.set_defaults(fn=lambda a: inner_run(a.spec) or 0)
    a = ap.parse_args()
    return a.fn(a)


if __name__ == '__main__':
    sys.exit(main())
