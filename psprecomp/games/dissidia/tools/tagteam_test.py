#!/usr/bin/env python3
"""Tag team (2v2) regression test: boots the game headless straight into a Quick Battle (battle_test.py --direct), with the tag team
on, lets the four fighters fight for a while and checks, from the runtime log:

  * four fighters were seen and each one changed its script (the extras think and act: an idle extra changes it only once or twice),
  * the game camera stayed sane (the camera log's eye = (0,0,0) or -480 garbage frames stay under --max-bad-cam),
  * the extra fighters were spawned and started.
With --baseline it also runs sp_trap_after_finish (a Banish Trap must still take the surviving slot fighter after a mid-battle KO's finish), sp_ffa_banter_order (tools/ffa_banter_test.py: a second Free-for-all in one process must play its start banters before the vs display), the same battle with the tag team off and checks the 1v1 is unchanged (two fighters, no garbage frames), and the
two-copy ONLINE checks (tools/mp_diverge.py): identical copies (control) and divergent copies (A: the work folder's save, 30 fps, one CPU core;
B: the Deck's save, 120 fps, render scale 2) in Team 2v2, 3v3 and Free-for-all, LAN and Internet (local relay), through the real menus, comparing
NETSYNC, the VS line-up, the banters, the roster and the result of the two copies.

With --extended it also runs the release-only single-player checks listed in EXTENDED (sp_ffa_ko, sp_ffa_tagin, sp_lockhold_combo, sp_chase_noslow, sp_dlc_look, sp_3v3_extras, sp_ffa_then_2v2, sp_ffa_mirror_tagin: tools/fast_start.py fights, docs/tag-team.md
"Regression: extended / release-only checks"); --env K=V adds environment to those fights (an _OLD opt-out to see a check fail).

  tagteam_test.py --work DIR [--out DIR] [--seconds 24] [--baseline] [--extended] [--env K=V] [--jobs 4] [--no-online] [--only NAME[,NAME]] [--max-bad-cam 5] [--min-changes 8]
                  [--remote HOST [--remote-jobs 3]]

The checks are independent and run in parallel (--jobs N, default 4; each in its own subdir of --out with its own log, display, debug port and
UDP / relay ports). The summary lists every check as PASS / FAIL with its first failure line; a failing online check has report.txt in its subdir
(docs/tag-team.md, "Regression: reading a failure"). --only runs the named checks (sp_tag, sp_plain, mp_div_<mode>_<lan|internet>, mp_div_stale_team2_lan, sp_3v3_extras). --extended adds the release-only
checks of EXTENDED (sp_3v3_extras: a single player 3v3 whose every extra has to attack).

The work folder is a built one (see docs/testing.md); the runtime needs tagteam.cpp, framerate.cpp's test driver and direct_battle.cpp.
Load awareness: --jobs is a ceiling; a new local check starts only while the other sessions' load (load average minus this run's own) leaves room on the
cores (--no-throttle turns it off), and the walk waits / fight budget / single-player seconds scale with the host load (mp_test.load_scale: x1 up to half the cores
busy, x3 at most; TT_LOAD_SCALE=x forces it); the online fight also goes on past its budget while the battle still progresses, and a mismatch ends it at once.
--remote HOST (the desktop, 192.168.2.131): a share of the checks runs there over ssh (tools/tt_remote.py), only when it is idle (no psprecomp_runtime / play_*.sh /
run.sh running, low load, ssh works; else everything runs locally). The checks are handed out dynamically (a free slot, local or remote, takes the next one); each
check's dir is copied back so the summary is unchanged; "placement:" lists where each ran. A remote failure that is not a real desync / line-up / banter / roster / result
difference is rerun locally (a desktop timing or ssh problem must not fail the merge).
Needs Xvfb locally. Exit status 0 = pass."""
import argparse
import glob
import hashlib
import inspect
import json
import os
import re
import math
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import battle_test as bt  # noqa: E402
import mp_test  # noqa: E402
import tt_remote  # noqa: E402


def run_battle(work, out, seconds, tag, fps=30, partner=0, enemy2=0):
    os.makedirs(out, exist_ok=True)
    script = os.path.join(out, 'script.txt')
    with open(script, 'w') as f:
        f.write('%d quit\n' % ((seconds + 6) * 1000))
    os.environ['BT_NO_FREEZE'] = '1'   # read by battle_test.py itself: the CPU fighters fight (the default is a standing dummy)
    env = {'PSPRECOMP_CAMX_LOG': '800', 'PSPRECOMP_FIGHTER_LOG': '1', 'PSPRECOMP_TAGTEAM_LOG': '1'}
    if tag:
        env['PSPRECOMP_TAGTEAM'] = '1'
        env['PSPRECOMP_TAGTEAM_CLONES'] = '1'   # the quick battle has no party: the extras are copies (off in play: a team without a second member has no partner)
        if partner: env['PSPRECOMP_TAGTEAM_PARTNER_CHAR'] = str(partner)   # extras of other characters (load_character)
        if enemy2: env['PSPRECOMP_TAGTEAM_ENEMY2_CHAR'] = str(enemy2)
    a = argparse.Namespace(work=work, script=script, fps=fps, out=out, char='Squall', timeout=400, ff=True, ff_menus=4,
                           direct=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tests', 'replays', 'quick_battle_walk.txt'),
                           env=env, stage=12, record=None, watch=None, shots=str(seconds))
    bt.run(a)
    return os.path.join(out, 'run_%d.log' % fps)


def analyse(log):
    per, cam, bad, spawn, started = {}, 0, 0, 0, 0
    for l in open(log, errors='replace'):
        m = re.match(r'\[FIGHTER\] gt=(\d+) .*? (0[0-9A-F]{7}) .*?cur=(-?\d+)', l)
        if m:
            per.setdefault(m[2], []).append(m[3])
        if '[CAMX]' in l:
            cam += 1
            if 'eye=(0.00,0.00,0.00)' in l or '-480.00' in l:
                bad += 1
        if '[TAGTEAM] spawn' in l:
            spawn += 1
        if re.search(r'\[TAGTEAM\] extra \S+ \(side \d\) started', l):
            started += 1
    changes = {a: len([x for i, x in enumerate(v) if i == 0 or x != v[i - 1]]) for a, v in per.items()}
    return changes, cam, bad, spawn, started



ONLINE = [  # name, mp_diverge.py arguments (the slow copy alternates between host and joiner)
    ('mp_div_team2_lan', ['--mode', 'team2', '--net', 'lan', '--slow', 'a']),
    ('mp_div_team2_internet', ['--mode', 'team2', '--net', 'internet', '--slow', 'b']),
    # a member that is not listening yet must still get every word: the 100 ms link (input delay 5-6, the lead runs 9
    # words ahead) and the member sends nothing for its first 1.5 s (PSPRECOMP_TEST_TTLOCK_MUTE_MS).
    # mp_rb_team3_force: tag rollback with every 5th frame re-simulated across the extras' set-up (damage-module copies,
    # sound heap). Its failures hit about 1 run in 2-3, so one run of it is not a proof.
    ('mp_rb_team3_force', ['--mode', 'team3', '--net', 'lan', '--slow', 'a', '--env', 'PSPRECOMP_ROLLBACK=1 PSPRECOMP_TTROLLBACK=1 PSPRECOMP_ROLLBACK_FORCE=5 PSPRECOMP_ROLLBACK_FORCE_LIGHT=1']),
    ('mp_div_team2_mute', ['--mode', 'team2', '--net', 'lan', '--slow', 'a', '--env', 'PSPRECOMP_NET_SIMLAG=100,20,1 PSPRECOMP_TEST_TTLOCK_MUTE_MS=1500']),
    ('mp_div_stale_team2_lan', ['--mode', 'team2', '--net', 'lan', '--slow', 'b', '--stale']),   # B has played before (stale team records): the VS line-up / banter bug
    ('mp_div_team3_internet', ['--mode', 'team3', '--net', 'internet', '--slow', 'a']),
    ('mp_div_ffa_lan', ['--mode', 'ffa', '--net', 'lan', '--slow', 'a']),
    ('mp_pack_bartz_internet', ['--same', '--mode', 'team2', '--net', 'internet', '--pack']),
    ('mp_div_fps90_internet', ['--mode', 'team2', '--net', 'internet', '--slow', 'a', '--fps-a', '120', '--fps-b', '90']),   # an uneven-step rate (90) against 120: the fighters' first update took each machine's own frame step
    ('mp_div_unlocked_lan', ['--mode', 'team2', '--net', 'lan', '--slow', 'b', '--fps-a', '90', '--fps-b', '1000']),   # 1000 = the Unlocked setting
    ('mp_div_ffa_internet', ['--mode', 'ffa', '--net', 'internet', '--slow', 'b']),
]


EXTENDED = [   # release-only single-player checks (run with --extended; tools/full_regression.sh --release): one name per line, each handled by run_check()
    'sp_vig_wide',
    'sp_ffa_ko',
    'sp_ffa_tagin',
    'sp_lockhold_combo',
    'sp_chase_noslow',
    'sp_excore_ring',
    'sp_excore_light',
    'sp_dlc_look',
    'sp_3v3_extras',
    'sp_ffa_then_2v2',
    'sp_ffa_mirror_tagin',
    'mp_tag_forfeit',
    'mp_tag_forfeit_host',
    'mp_tag_forfeit_down',
    'mp_link_cycle',
]

ONLINE_EXT = [  # release-only online checks (EXTENDED names, mp_diverge.py --forfeit: one player forfeits from the pause menu, BOTH copies must end the match as a forfeit, no disconnect pause)
    ('mp_tag_forfeit', ['--same', '--mode', 'team2', '--net', 'lan', '--forfeit', 'B', '--secs', '20']),   # the joiner forfeits
    ('mp_tag_forfeit_host', ['--same', '--mode', 'team2', '--net', 'lan', '--forfeit', 'A', '--secs', '20']),   # the host forfeits
    ('mp_tag_forfeit_down', ['--same', '--mode', 'team2', '--net', 'lan', '--forfeit', 'A', '--secs', '20', '--env', 'PSPRECOMP_TAGTEAM_TEST_FORFEITNOBODY=1']),   # the forfeiter drives nobody at that frame (the AI holds his slot after a swap): the match must still end
]

KNOWN_FAIL = {   # check name -> why it is expected to fail (a TODO in docs/tag-team.md): the summary labels it KNOWN FAIL and it does not fail the run; empty once fixed
}


def fast_run(a, out, mode, env=(), seconds=20, fps=30, player=None, script=None, extra=(), penv=None):
    """One fast_start.py fight (tools/fast_start.py, ~7 s to the fight) as a child process; returns (Popen, log path). env = ('K=V', ...). The caller waits (several run in parallel)."""
    os.makedirs(out, exist_ok=True)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fast_start.py'), mode, '--work', os.path.abspath(a.work), '--out', out, '--fps', str(fps), '--seconds', str(seconds)]
    if player:
        cmd += ['--player', str(player)]
    if script:
        cmd += ['--script', script]
    for kv in env:
        cmd += ['--env', kv]
    cmd += list(extra)
    lf = open(os.path.join(out, 'fast_start.out'), 'w')
    return subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT, env=dict(os.environ, **penv) if penv else None), os.path.join(out, 'run_%d.log' % fps)


def fast_wait(procs):
    """Wait for the (Popen, log) pairs of fast_run; returns the log paths (a missing log = the run failed to start)."""
    for p, _ in procs:
        p.wait()
    return [lg for _, lg in procs]


def log_lines(log):
    try:
        return open(log, errors='replace').read().splitlines()
    except OSError:
        return []


def first_t(lines, pat, after=-1.0):
    """(battle seconds, line) of the first line matching pat (its t=<s> group is group 1) at or after `after`, else (None, None)."""
    rx = re.compile(pat)
    for l in lines:
        m = rx.search(l)
        if m and float(m.group(1)) >= after:
            return float(m.group(1)), l
    return None, None


class Verdict:
    def __init__(self):
        self.ok, self.lines = True, []

    def check(self, cond, msg):
        self.lines.append(('PASS  ' if cond else 'FAIL  ') + msg)
        self.ok = self.ok and bool(cond)
        return cond

    def note(self, msg):
        self.lines.append(msg)


def check_sp_job_bonus(a, out):
    """10 Dec (#197): the job bonuses of a tag-team fighter come from retail's own path (the init block FUN_08B01090 + the fighter's init), per member and per team. Three single player fights
    in parallel (fast_start, PSPRECOMP_TAGTEAM_JOBLOG=1 logs [JOBFX] / [JOBBUF] / [JOBST]):
    base = the extras without a job; jobs = Squall's extra a Berserker (initial bravery x 2: +100 percentage points over the base run) and Lightning's a Thief (EX and assist gauge +50%);
    party = the save's party (Warrior ATK +3 in the fighter's ability block, a tag-in with HIS job not member 0's) with a held advanced job (Knight) that the next fighters get until the team loses a fall.
    PSPRECOMP_TAGTEAM_JOBFX_OLD=1 (--env) makes it fail."""
    v = Verdict()
    ev = ['PSPRECOMP_TAGTEAM_JOBLOG=1'] + a.env_extra
    pb = fast_run(a, os.path.join(out, 'base'), '2v2', ev + ['PSPRECOMP_TAGTEAM_TEST_CHARJOB=15:0,31:0'], 12)
    time.sleep(15)
    pj = fast_run(a, os.path.join(out, 'jobs'), '2v2', ev + ['PSPRECOMP_TAGTEAM_TEST_CHARJOB=15:12,31:3'], 12)
    time.sleep(15)
    pp = fast_run(a, os.path.join(out, 'party'), '2v2', ev + ['PSPRECOMP_TAGTEAM_TEST_ADVJOB=0:10', 'PSPRECOMP_TAGTEAM_KOLIST=human:14', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=4'], 30, extra=['--party-save'])
    lb, lj, lp = [log_lines(x) for x in fast_wait([pb, pj, pp])]

    def pct(lines, ch):   # the percentage points of character ch's initial-bravery bonus (0 = no such line); found by his actor address (the CPU's random gear can give other fighters a line too)
        acts = set(m[1] for l in lines for m in [re.search(r'\[JOBFX\] init actor (\S+) char %d side' % ch, l)] if m)
        for l in lines:
            m = re.search(r'\[JOBFX\] actor (\S+) initial bravery (\d+) \+ (-?\d+)% = (\d+)', l)
            if m and m[1] in acts:
                return int(m[3]), int(m[2]), int(m[4])
        return 0, 0, 0
    pb0, _, cb = pct(lb, 15); pj0, bj, cj = pct(lj, 15)
    v.check(any(re.search(r'\[JOBFX\] init actor \S+ char 15 side 0: .* job 12 .*effects.* 1417', l) for l in lj), 'the Berserker job reaches the extra\'s init block (effect 1417)')
    v.check(pj0 - pb0 == 100 and cj > cb, 'Berserker: initial bravery bonus +100 points over the base run (%d%% vs %d%%: bravery %d -> %d)' % (pj0, pb0, cb, cj))
    def gauges(lines, ch):
        for l in lines:
            m = re.search(r'\[JOBST\] extra after init actor \S+ char %d: .*EX gauge (\d+) assist gauge (\d+)' % ch, l)
            if m:
                return int(m[1]), int(m[2])
        return -1, -1
    gb, gj = gauges(lb, 31), gauges(lj, 31)
    thief = any(re.search(r'\[JOBBUF\] extra after init actor \S+ char 31 .*effects 1415\{ 233\*\(n1 50\)', l) for l in lj)   # (the gauges also carry the CPU's random gear: base runs vary, so the job's own effect + at least +50%)
    v.check(thief and gj[0] >= 5000 and gj[1] >= 5000, 'Thief: initial EX and assist gauge +50%% on the tag fighter (effect 233 x50 in the block: %s; base %s, with the job %s)' % (thief, gb, gj))
    v.check(any(re.search(r'\[JOBBUF\] .*effects.* 1099\{ 107\*\(n1 3', l) for l in lp), 'Warrior: ATK +3 (effect 107, value 3) is in the fighter\'s ability block')
    v.check(any(re.search(r'\[JOBFX\] init actor \S+ char 6 side 0: member 2 job 7 .*effects 1104', l) for l in lp) and any(re.search(r'\[JOBBUF\] .*effects.* 1104\{ 136\*\(n1 50', l) for l in lp),
            'a tag-in has HIS job (Black Mage, member 2: magic x1.5 in the block), not member 0\'s')
    adv = [l for l in lp if re.search(r'\[JOBFX\] init actor \S+ char \d+ side 0: .* advanced 1 \[10', l)]
    after = [l for l in lp if re.search(r'\[JOBFX\] init actor \S+ char \d+ side 0: .* advanced 0', l) and 'member 2' in l]
    v.check(adv and re.search(r'effects.* 1100', adv[0]), 'an advanced job the team holds (Knight, effect 1100) reaches its next fighter')
    v.check(bool(after), 'the team lost a fall: its next fighter has no advanced job any more')
    return v.ok, v.lines


def check_sp_job_slot(a, out):
    """16 Dec (user: "jobs other than thief dont actually work, I dont think thief works correctly"): the single player Free-for-all's chosen jobs were written into the team records after the
    battle setup had made the two slot fighters (P1 and P2's mains), so only extras / tag-ins had a job; and the Ninja's assist gauge was never filled on a slot fighter. P1 as a Monk (effect 135
    in his ability block), a Ninja (assist gauge full) and a Thief (EX and assist gauge +50%), one fight each (test aid TEST_FFAJOBS, JOBPROBE logs [JOBHIT] / [JOBPROBE] a second after the
    body is seen). PSPRECOMP_TAGTEAM_JOBSLOT_OLD=1 (--env) makes it fail."""
    v = Verdict()
    ev = ['PSPRECOMP_TAGTEAM_JOBLOG=1', 'PSPRECOMP_TAGTEAM_JOBPROBE=1', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,0;24,0;9,0', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=28,29'] + a.env_extra   # (P1 else Random: now and then P2's 31, and this path keeps a job per character)
    def run(name, jobs):
        return fast_run(a, os.path.join(out, name), 'ffa4', ev + ['PSPRECOMP_TAGTEAM_TEST_FFAJOBS=' + jobs], 14, player='kain')
    pm, pn = run('monk', '2,0;0,0;0,0;0,0'), run('ninja', '14,0;0,0;0,0;0,0')
    lm, ln = [log_lines(x) for x in fast_wait([pm, pn])]
    pt = run('thief', '3,0;0,0;0,0;0,0')
    lt = log_lines(fast_wait([pt])[0])
    def probe(lines, job):
        for l in lines:
            m = re.search(r'\[JOBPROBE\] .* seat 0 \(job %d\) EX (\d+) assist (\d+)' % job, l)
            if m:
                return int(m[1]), int(m[2])
        return -1, -1
    v.check(any(re.search(r'\[JOBHIT\] actor \S+ char \d+ job 2 effect 1102 base effects: 135\* .*\| offence: 135\[\d+ (\d+)', l) and int(re.search(r'offence: 135\[\d+ (\d+)', l)[1]) >= 50 for l in lm) and probe(lm, 2) != (-1, -1),
            "Monk slot fighter (P1): BRV attack offence % (effect 135) +50 in his ability block (physical attack x1.5)")
    ex, asg = probe(ln, 14)
    v.check(asg == 10000, 'Ninja slot fighter (P1): assist gauge filled (%d)' % asg)
    ex, asg = probe(lt, 3)
    v.check(ex >= 5000 and asg >= 5000, 'Thief slot fighter (P1): EX %d and assist gauge %d at least 50%%' % (ex, asg))
    return v.ok, v.lines


def check_mp_jobs_online(a, out):
    """16 Dec (#232, user: "jobs other than thief dont actually work ... I dont think thief works correctly" / "so you can confirm that for example monk give 1.5x physical atk?" /
    "Also check if a tag in has their job effects"): online Teams (A B A, no CPUs; copy B's main falls at 20 s and copy C's at 35 s, so both tag-ins come in: with the pads fighting it out, a run without a KO in time failed), every copy sets a main job and a tag-in job
    (copy k: main job k+1 = Warrior, Monk, Thief; tag-in job k+3 = Thief, Dark Knight, Dragoon). On EVERY copy:
    - the Monk's fighter has +50 in the BRV attack offence %% (effect 135 = 0x87, docs/battle-engine/damage-model.md: damage x (1 + offence/100), so x1.5 with no other bonus);
      [JOBHIT] prints the ability block's 135 / 136 entries (s16 param at +4; ~5-15 from gear);
    - the Thief main starts with EX and assist at 50 %% or more ([JOBPROBE], a second after his body is seen);
    - a tag-in that comes in has HIS job's effects in his ability block ([JOBHIT] job 4 / job 5 with every base effect set, '*');
    - NETSYNC 0.
    A verification check, no fix behind it: online jobs already worked (it passes with PSPRECOMP_TAGTEAM_JOBSLOT_OLD=1, the offline fix only touches single player)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_JOBLOG=1', 'PSPRECOMP_TAGTEAM_JOBPROBE=1', 'PSPRECOMP_TAGTEAM_KOLIST=slot1:20,extra0:35', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '0',
           '--ffa-teams', '3', '--my-team', 'A:0,B:1,C:0', '--tag', '--job', '--secs', '70', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran on every copy (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for c in 'ABC':
        p_ = os.path.join(out, 'run_%s.log' % c); L = log_lines(p_) if os.path.exists(p_) else []
        mk = [int(m[1]) for m in (re.search(r'\[JOBHIT\] actor \S+ char \d+ job 2 effect 1102 base effects: 135\* .*\| offence: 135\[\d+ (-?\d+)', l) for l in L) if m]
        v.check(bool(mk) and mk[0] >= 50, 'copy %s: the Monk\'s fighter has BRV attack offence %%+50 or more (effect 135 param %s; x1.5 physical attack)' % (c, mk[0] if mk else 'none'))
        th = [re.search(r'\[JOBPROBE\] .* seat \d+ \(job 3\) EX \d+ assist \d+ -> EX (\d+) assist (\d+)', l) for l in L]; th = [m for m in th if m]
        v.check(bool(th) and int(th[0][1]) >= 5000 and int(th[0][2]) >= 5000, 'copy %s: a Thief starts with EX / assist at 50%% or more (%s)' % (c, '%s / %s' % (th[0][1], th[0][2]) if th else 'no probe'))
        tg = [l for l in L if re.search(r'\[JOBHIT\] actor \S+ char \d+ job [45] effect \d+ base effects: \d', l)]
        v.check(bool(tg) and all('-' not in re.search(r'base effects:([^|]*)\|', l)[1] for l in tg), 'copy %s: a tag-in came in with his own job (Dark Knight / Dragoon), every base effect set (%s)' % (c, [re.search(r'job \d+ effect \d+ base effects:[^|]*', l)[0] for l in tg[:2]] or 'no tag-in job line'))
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    return v.ok, v.lines


def check_mp_cpu_jobs12(a, out):
    """17 Dec (user: "CPU rows past the 4th show a different default job in the menu than they get in battle"): online Teams, 2 humans + 6 CPU rows (8 seats, FIGHTERS 5 per team:
    CPU tag-ins), low HP so the waiting rows and the tag-ins come in. Every CPU fighter that enters the battle ([JOBFX] init, the job its ability block is built with) has the
    job the players screen showed for him ([CPUJOB], char:job), rows 5 and 6 included, on both copies; rows 5-6 have their own jobs (from the host's line-up seed), not
    rows 1-2's. PSPRECOMP_TAGTEAM_CPUJOB_OLD=1 fails it (rows 5.. took row 4's jobs, a tag-in its main's); PSPRECOMP_TAGTEAM_CPUJOB12_OLD=1 too (rows 5.. repeat rows 1-2)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_JOBLOG=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=5', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '6',
           '--ffa-teams', '8', '--my-team', 'A:0,B:1', '--cpu-teams', '0,1,0,1,0,1', '--secs', '240', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran on both copies (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for c in 'AB':
        p_ = os.path.join(out, 'run_%s.log' % c); L = log_lines(p_) if os.path.exists(p_) else []
        bt = next((i for i, l in enumerate(L) if '[OVL] resident overlay id=1 (battle)' in l), len(L))
        mj = [l for l in L[:bt] if '[CPUJOB] players screen' in l]
        rows = [[tuple(int(x) for x in t.split(':')) for t in seg.split()] for seg in mj[-1].split('):', 1)[1].split('|')] if mj else []
        rows = [r_ for r_ in rows if r_]
        want = {ch: (k, j) for k, r_ in enumerate(rows) for ch, j in r_}
        got = {}
        for l in L[bt:]:
            m = re.search(r'\[JOBFX\] init actor \S+ char (\d+) side \d: member \d+.* job (\d+) ', l)
            if m and int(m[1]) in want and int(m[1]) not in got: got[int(m[1])] = int(m[2])
        bad = {ch: (want[ch][1], j) for ch, j in got.items() if want[ch][1] != j}
        v.note('copy %s: screen rows %s; fighters that came in: %s' % (c, rows, got))
        v.check(len(rows) == 6 and len(got) >= 4 and not bad, 'copy %s: every CPU fighter that came in has the job the players screen showed (%d compared, mismatches char:(screen, battle) %s)' % (c, len(got), bad))
        bj = [l for l in L[bt:] if "[CPUJOB] battle CPU fighters' jobs" in l]   # the battle's rule for every CPU fighter (rows 5-6 come in only if the match lasts)
        brow = [[tuple(int(x) for x in t.split(':')) for t in seg.split()] for seg in bj[0].split('):', 1)[1].split('|')] if bj else []
        brow = [r_ for r_ in brow if r_]
        v.check(len(brow) == 6 and brow == rows, 'copy %s: the battle\'s jobs of all six CPU rows (rows 5-6 too) are the screen\'s (battle %s)' % (c, brow))
        rj = [r_[0][1] for r_ in rows]
        v.check(len(rj) == 6 and rj[4:6] != rj[0:2], 'copy %s: CPU rows 5-6 have their own jobs, not rows 1-2\'s (mains %s; PSPRECOMP_TAGTEAM_CPUJOB12_OLD=1: repeated)' % (c, rj))
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    return v.ok, v.lines


def check_mp_cpu_pool(a, out):
    """17 Dec (user: "Adding a Random fighter to a CPU when no character is left for that slot shows nothing"): online Teams, 2 humans + 2 CPU rows (one per team), FIGHTERS 5
    per team, so each CPU row gets 4 fighters, with a short pool of 14 characters (test aid PSPRECOMP_TAGTEAM_TEST_CPUPOOL=14): the line-up's picks 3.. came from the back of
    the list only and ran out, the slots stayed empty. Now the free places of the list fill them: on both copies the players screen shows 4 different fighters per CPU row
    ([CPUJOB]) and the battle plans the same ones. PSPRECOMP_TAGTEAM_CPURAND_OLD=1 fails it (the 3rd / 4th are empty)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=5', 'PSPRECOMP_TAGTEAM_TEST_CPUPOOL=14'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '2',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1', '--cpu-teams', '0,1', '--secs', '20', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started on both copies (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    def table(lines, tag):
        t = [l for l in lines if "[CPUJOB] %s CPU fighters' jobs" % tag in l]
        return [[int(x.split(':')[0]) for x in seg.split()] for seg in t[-1].split('):', 1)[1].split('|') if seg.split()] if t else []
    for c in 'AB':
        p_ = os.path.join(out, 'run_%s.log' % c); L = log_lines(p_) if os.path.exists(p_) else []
        bt = next((i for i, l in enumerate(L) if '[OVL] resident overlay id=1 (battle)' in l), len(L))
        sc, ba = table(L[:bt], 'players screen'), table(L[bt:], 'battle')
        allc = [x for r_ in sc for x in r_]
        v.check(len(sc) == 2 and all(len(r_) == 4 for r_ in sc) and len(set(allc)) == len(allc), 'copy %s: each CPU row shows 4 different fighters (%s)' % (c, sc))
        v.check(ba == sc, 'copy %s: the battle plans the fighters the screen showed (%s)' % (c, ba))
    return v.ok, v.lines


def check_ffa_ko(a, out):
    """FFA single player, the human is KO'd by a real lethal hit (TEST_KILLHUMAN: 50 HP, the foes at 9000 BRV): he dies at once (no 12 s stall with the booking held), the kill cam plays once,
    spectating starts while he waits for his tag-in. Fixes: KCR_NOPHASE / KCHOLD / KCONCE / SPEC_WAIT (docs/tag-team.md \"regression: extended checks\").
    29 Dec: the Random P3 is told to take the human's tag-in (TEST_FFAP1 + FILLCHAR): he must not, or his reserve is gone and he is out at once. PSPRECOMP_TAGTEAM_FILLRES_OLD=1 fails it."""
    v = Verdict()
    secs = 44
    for attempt in (1, 2):
        d = os.path.join(out, 'run%d' % attempt)
        lines = log_lines(fast_wait([fast_run(a, d, 'ffa4', ['PSPRECOMP_TAGTEAM_TEST_KILLHUMAN=3', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=31,29', 'PSPRECOMP_TAGTEAM_FILLCHAR=29,0'] + a.env_extra, secs)])[0])
        ko, _ = first_t(lines, r'\[KOCAM\] t=([\d.]+)s mid-battle KO of slotH')
        if ko is not None:
            break
        v.note('attempt %d: no lethal hit on the human within %d s (the foes are CPUs: timing varies); %s' % (attempt, secs, 'retrying with more time' if attempt == 1 else 'giving up'))
        secs = int(secs * 1.6)
    if not v.check(ko is not None, 'the human was KO\'d by a lethal hit ([KOCAM] mid-battle KO of slotH)'):
        return v.ok, v.lines
    book, _ = first_t(lines, r'\[KODESPAWN\] t=([\d.]+)s kill cam over: KO booking of slot 0', ko)
    v.check(book is not None and book - ko <= 9.0, 'the KO is booked within 9 s of the lethal hit (%s; the 12 s stall at 0 HP is the old behaviour)' % ('%.1f s' % (book - ko) if book else 'never booked'))
    end = (book if book else ko + 12.0) + 0.5
    cams = [l for l in lines if re.search(r'\[KOCAM\] t=([\d.]+)s retail finish start', l) and ko - 0.1 <= float(re.search(r't=([\d.]+)s', l).group(1)) <= end]
    v.check(len(cams) == 1, 'the kill cam plays once for the KO (%d retail finish starts in the window; the old build played it 3 times)' % len(cams))
    acting = [l for l in lines if 'slotH' in l and 'but is still acting' in l and ko - 0.1 <= float(re.search(r't=([\d.]+)s', l).group(1)) <= end]
    v.check(not acting, 'the human at 0 HP does not keep acting before his KO is booked (%d [KOFIX] still-acting lines)' % len(acting))
    fell, _ = first_t(lines, r'\[FFA\] t=([\d.]+)s slot 0 \(P1\) fell', ko)
    v.check(fell is not None and (book is None or fell - book <= 0.5), 'the human fell (his KO flow ran: [FFA] slot 0 (P1) fell%s)' % (' at %.1f s' % fell if fell else ''))
    watch, _ = first_t(lines, r'\[SPECTATE\] t=([\d.]+)s watching', fell if fell else ko)
    v.check(fell is not None and watch is not None and watch - fell <= 4.5, 'spectating starts while he waits for his tag-in (watching %s after the fall)' % ('%.1f s' % (watch - fell) if watch and fell else 'never'))
    return v.ok, v.lines


def check_wide_hp_bar(a, out):
    """(13 Dec, user: "hit terra 2 times with an hp move but her hp bar still shows full. strangely when I pause the game I can see the hp bar correctly missing hp") Ultrawide
    with Spread HUD (the desktop's settings): the lost part of a slanted HP bar is cut off by huge solid quads drawn after the bar's pieces; they stayed centred while the bar went to
    the screen edge, so the opponent's bar showed full whatever its HP. 2v2 at 650x272 (BT_WIDESCREEN=1), the right panel's fighter loses 1500 HP every 4 s from 14 s (the fight HUD is up by 13 s of battle age)
    (TEST_DMGLOCK); the bright bar pixels on the right HP bar row at 31 s (about 20 % HP) must be well under a full bar's (~530). PSPRECOMP_WIDE_HUD_COVER_OLD=1 (--env) fails it."""
    v = Verdict()
    from PIL import Image
    d = os.path.join(out, 'run'); shots = os.path.join(out, 'shots'); os.makedirs(shots, exist_ok=True)
    lines = log_lines(fast_wait([fast_run(a, d, '2v2', ['PSPRECOMP_TAGTEAM_TEST_DMGLOCK=14', 'PSPRECOMP_TAGTEAM_AGESHOTS=%s:31:31:1' % shots, 'PSPRECOMP_TAGTEAM_AGESHOTS_WIN=1'] + a.env_extra, 34,
                                         penv={'BT_WINDOW': '650x272', 'BT_WIDESCREEN': '1'})])[0])
    hits = [l for l in lines if l.startswith('[TEST]') and 'DMGLOCK' in l]
    v.note('%d forced HP losses: %s' % (len(hits), ' | '.join(h.split('DMGLOCK ')[-1] for h in hits[:5])))
    v.check(len(hits) >= 4, 'the right panel\'s fighter lost HP 4+ times (%d)' % len(hits))
    def bright(path):
        im = Image.open(path).convert('RGB'); w, _ = im.size; n = 0
        for y in range(249, 257):
            for x in range(w // 2 + 20, w):
                r, g, b = im.getpixel((x, y))
                n += 1 if (g > 150 and b > 120 and r < 140) else 0
        return w, n
    f = sorted(os.listdir(shots))
    v.check(len(f) >= 1, 'a screenshot after the losses (%s)' % ' '.join(f))
    if f:
        w0, low = bright(os.path.join(shots, f[-1]))
        # the full bar is about 530 bright pixels on these rows (the old Spread HUD drew it so at any HP: 500-533 measured at 20-38 % HP); at about 20 % the fixed bar has ~240
        v.note('picture %d px wide; %d bright pixels on the right HP bar after the losses (%s; a full bar has about 530)' % (w0, low, f[-1]))
        v.check(w0 > 480, 'a wide picture (%d px)' % w0)
        v.check(low > 30, 'the HP bar is drawn (%d bright pixels)' % low)
        v.check(low < 400, 'the damaged bar is drawn shorter than a full one (%d < 400; the old Spread HUD drew it full, ~530)' % low)
    return v.ok, v.lines


def check_ffa_finpark(a, out):
    """(13 Dec, desktop FFA, user: "when I killed the last enemy, cloud spawnin in doing his death animation") FFA single player, no tag-ins: the slot CPU is KO'd first (it leaves the stage),
    then both extras; the last KO ends the match. The slot CPU that fell earlier must stay away through the finish: no [SPECTATE] "comes back next to", no second fall ([KOFINFALL]) for it,
    no [EVT] parked 1->0 for it and its x ~5000 at the [STATE] lines of the finish phase (TEST_FINQUIT ends the run 8 s into the finish). PSPRECOMP_TAGTEAM_FINPARK_OLD=1 (--env) fails it."""
    v = Verdict()
    shots = os.path.join(out, 'shots'); os.makedirs(shots, exist_ok=True)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_TEST_FFANOTAG=1', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:5,extra0:11,extra1:15',
                                                                               'PSPRECOMP_TAGTEAM_AGESHOTS=%s:15:22:1' % shots, 'PSPRECOMP_TAGTEAM_TEST_FINQUIT=8'] + a.env_extra, 40)])[0])
    out_l = [l for l in lines if re.search(r'\[FFA\] t=[\d.]+s slot \d+ \S+ is out', l)]
    end = [l for l in lines if 'one fighter is left standing' in l or '[TEAMS]' in l and 'only team' in l]
    v.note((out_l[0].strip() if out_l else 'no slot fighter out') + ' | ' + (end[0].strip() if end else 'no match end'))
    if not v.check(bool(out_l) and bool(end), 'a slot fighter was out for good before the match-ending KO'):
        return v.ok, v.lines
    S = re.search(r'is out', out_l[0]) and re.search(r'slot \d+ (\S+) is out', out_l[0]).group(1)
    back = [l for l in lines if '[SPECTATE]' in l and 'comes back next to' in l and S in l.split('comes back')[0]]
    fall = [l for l in lines if '[KOFINFALL]' in l and S in l]
    v.check(not back, 'the fighter that fell earlier (%s) does not come back for the finish (%d "comes back" lines)' % (S, len(back)))
    v.check(not fall, 'it plays no second fall in the finish (%d [KOFINFALL] lines)' % len(fall))
    st = [l for l in lines if l.startswith('[STATE]') and 'phase 4' in l and S in l]
    xs = [float(m.group(1)) for l in st for m in [re.search(re.escape(S) + r' c\d+ s\d \((-?[\d.]+),', l)] if m]
    v.note('%s x in the finish: %s' % (S, xs[:6]))
    unp = [l for l in lines if l.startswith('[EVT]') and S in l and 'parked 1->0' in l]
    v.check(not unp and all(abs(x - 5000.0) < 500 for x in xs), 'it stays parked (x ~5000) through the finish (%d [EVT] parked 1->0 lines)' % len(unp))
    v.check(any(re.search(r'battle phase 3 -> 4', l) for l in lines), 'the finish runs (phase 3 -> 4)')
    return v.ok, v.lines


def check_ffa_finwinner(a, out):
    """22 Dec (user, online FFA: "vaan was shown as victorious when it was kain who won", "it showed I leveled up from lv1", "camera was in darkness"): retail's match end names "the other slot
    fighter" the winner, also when he fell long ago and lies at the park spot and an EXTRA is the last one standing. FFA single player, no tag-ins of the CPUs: extra0 and the slot CPU fall, then the
    human twice (his tag-in is made into the slot): extra1 is left. Passes when the finish machine's winner is a standing fighter ([FINWIN]), both sides get their own result rows (one [RESLEVEL]
    line per side) and no level change between two different characters is shown. PSPRECOMP_TAGTEAM_FINWINNER_OLD=1 or PSPRECOMP_TAGTEAM_RESLEVEL_OLD=1 (--env) fails it."""
    v = Verdict()
    shots = os.path.join(out, 'shots'); os.makedirs(shots, exist_ok=True)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFANOTAG=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=28,29', 'PSPRECOMP_TAGTEAM_KOLIST=human:5,extra0:11,cpu:17,human:26',
                                                                               'PSPRECOMP_TAGTEAM_AGESHOTS=%s:26:38:1' % shots, 'PSPRECOMP_TAGTEAM_TEST_FINQUIT=20'] + a.env_extra, 48)])[0])
    end = next((l for l in lines if '[FINDIAG] finish start' in l and 'match end' in l), None)
    if not v.check(end is not None, 'the match-ending finish starts'):
        return v.ok, v.lines
    fw = [l for l in lines if l.startswith('[FINWIN]')]
    v.check(any('the winner is extra' in l for l in fw) and any('finish machine: winner' in l for l in fw) and any('the loser slotH' in l for l in fw), 'the winner is the fighter who still stands (%s)' % (fw[0].strip()[-120:] if fw else 'no [FINWIN] line'))
    rl = [l for l in lines if l.startswith('[RESLEVEL] side')]
    v.check(sorted(re.search(r'side (\d)', l).group(1) for l in rl) == ['0', '1'], 'each side gets its own result rows (%s)' % [l[11:17] for l in rl])
    v.check(bool(rl) and not any('a level change is shown' in l for l in rl) and any('no level change shown' in l for l in rl), 'no level change between two characters (%s)' % ' | '.join(l.strip()[11:] for l in rl))
    return v.ok, v.lines


def check_ffa_finpose(a, out):
    """23 Dec (user, online FFA: "the laptop who lost early had a gray screen on the defeated animation"): the results pose programs the camera of the fighter it shows, but the screen stayed on the camera
    of the human's parked body. FFA single player: the human falls twice (out for good), then the slot CPU and extra0; extra1 is left. Passes when the pose shows the human's own fighter on the pose spot
    with a camera slot ([FINPOSE]), and the screen's camera block is that fighter's (the picture has detail, not one flat colour). PSPRECOMP_TAGTEAM_FINPOSE_OLD=1 (--env) fails it."""
    from PIL import Image, ImageStat
    v = Verdict()
    shots = os.path.join(out, 'shots'); os.makedirs(shots, exist_ok=True)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFANOTAG=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=28,29', 'PSPRECOMP_TAGTEAM_KOLIST=human:5,human:26,cpu:36,extra0:44',
                                                                               'PSPRECOMP_TAGTEAM_AGESHOTS=%s:46:66:1' % shots, 'PSPRECOMP_TAGTEAM_TEST_FINQUIT=24'] + a.env_extra, 90)])[0])
    v.check(any('[FINDIAG] finish start' in l and 'match end' in l for l in lines), 'the match-ending finish starts')
    fp = next((l for l in lines if l.startswith('[FINPOSE]')), '')
    v.check('(lost): slotH' in fp and 'at (0.0,0.0,10.0)' in fp and 'camera slot -1' not in fp, "the pose is the human's own fighter (%s)" % (fp.strip()[10:] or 'no [FINPOSE] line'))
    dev = []
    for n in sorted(os.listdir(shots)):
        try:
            im = Image.open(os.path.join(shots, n)).convert('L'); dev.append((n, round(ImageStat.Stat(im.crop((im.width // 4, im.height // 4, im.width * 3 // 4, im.height * 3 // 4))).stddev[0], 1)))
        except OSError:
            pass
    v.note('detail of the shots (std dev): %s' % dev)
    late = [d for n, d in dev if 'a054' <= n < 'a060']   # (the pose starts at ~50 s and the scene fades out at ~61 s; the void: 0 to 1)
    v.check(len(late) >= 5 and min(late) > 5.0, 'the pose is on the screen (least detail %s in %d shots)' % (min(late) if late else '-', len(late)))
    return v.ok, v.lines


def check_ffa_lockpark(a, out):
    """22 Dec (user, online FFA: "it was locking on to a nonexisting player until I changed targets"): with every enemy down and a tag-in still to come, the lock stayed on a body at the park spot, or
    took the EX core by itself and kept it when the tag-in stood there. FFA single player, the slot CPU has no tag-in and falls first, then both extras (each with one). Passes when the lock is
    released from the parked body or never sits on it, never goes to a non-fighter by itself, and the human is locked on a standing fighter at the end. PSPRECOMP_TAGTEAM_LOCKCORE_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=15,11', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,255;3,7;26,25', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=6',
                                                                               'PSPRECOMP_TAGTEAM_KOLIST=cpu:5,extra0:14,extra1:14.2', 'PSPRECOMP_TAGTEAM_TESTLOCKBODY=16'] + a.env_extra, 32)])[0])
    fx = [l for l in lines if l.startswith('[LOCKFIX]') and 'slotH' in l.split(':')[0]]
    v.note(' || '.join(l.strip()[:170] for l in fx[-6:]))
    core = [l for l in fx if re.search(r'is bad \([^)]*\) -> \? ', l) or re.search(r'-> (?!slot|extra)\S+ [0-9A-F]{8} \(kept', l)]
    v.check(not core, 'the lock never goes to a non-fighter by itself (%d)' % len(core))
    rel = next((i for i, l in enumerate(fx) if 'lock released' in l), None)
    v.check(rel is not None, 'the lock on the body at the park spot is released')
    v.check(rel is not None and any('locked on extra' in l or '-> extra' in l for l in fx[rel + 1:]), 'the next tag-in is locked on')
    return v.ok, v.lines


def scripted_fight(a, out, mode, env, seconds, script):
    """The log lines of a fast_run whose pad script was played once: now and then the test driver sees the battle start again mid-fight and replays the script, which counts every press twice (an EX Burst's cut-in; up to 6 tries)."""
    for k in range(6):
        lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run%d' % k), mode, env, seconds, script=script)])[0])
        if sum('[TEST] battle started' in l for l in lines) == 1:
            break
    return lines


def _lockon_script():
    """Pad bits of psp_padmap.h: 0x10000 lock left, 0x20000 lock right (L2 / R2), 0x100 L."""
    ev = []
    def press(t, mask, ms=90):
        ev.append((t, 'set 0x%X 128 128' % mask)); ev.append((t + ms, 'set 0x0 128 128'))
    for t in (3000, 5000, 7000):
        press(t, 0x20000)                   # right, three times: round the three enemies
    press(9000, 0x10000)                    # left
    press(11000, 0x30000)                   # both: nearest
    press(13000, 0x20000, 900)              # held: EX core (none out this early)
    ev.extend([(15000, 'set 0x100 128 128'), (15800, 'set 0x120 128 128'), (15900, 'set 0x100 128 128'), (16500, 'set 0x0 128 128')])   # list, one to the right, let go
    press(18000, 0x100, 1200)               # list, nothing chosen
    ev.extend([(21000, 'set 0x100 128 128'), (21300, 'set 0x8100 128 128'), (22500, 'set 0x0 128 128')])   # L then Square: the assist call, no list
    press(27000, 0x100, 1200)               # one enemy left: the list still opens
    return ''.join('%d %s\n' % e for e in sorted(ev, key=lambda e: e[0])) + '30000 quit\n'


def check_lockon(a, out):
    """The NT style lock-on (lock_input.h, lockhold.cpp). FFA single player, scripted pad: R2 R2 R2 goes right round the three enemies, L2 goes back one, L2+R2 takes the nearest (and switches nothing),
    held R2 asks for the EX core (none out), held L opens the enemy list (right + let go locks the next one; let go alone changes nothing; L + Square opens none). A 3 vs 3 on stage 19, R2 held every
    4 s from 50 s: once a core is out the lock goes to it. PSPRECOMP_LOCKON_OLD=1 (--env) fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    sc = os.path.join(out, 'script.txt')
    open(sc, 'w').write(_lockon_script())
    core_sc = os.path.join(out, 'core.txt')
    open(core_sc, 'w').write(''.join('%d set 0x20000 128 128\n%d set 0x0 128 128\n' % (t, t + 900) for t in range(50000, 100000, 4000)) + '101000 quit\n')
    core = fast_run(a, os.path.join(out, 'core'), '3v3', ['PSPRECOMP_TEST_FB_STAGE=19', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_LOCKON_GAMETIME=1', 'PSPRECOMP_TEST_NO_AI=1'] + a.env_extra, 110, script=core_sc)   # (nobody moves: a CPU took the only core before the first R2, 28 Dec)
    lines = scripted_fight(a, out, 'ffa4', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=15,11', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,255;3,255;26,255',
                                            'PSPRECOMP_TAGTEAM_KOLIST=cpu:39.5,extra0:40', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_LOCKON_GAMETIME=1'] + a.env_extra, 33, sc)
    cmds = [int(m.group(1)) for l in lines for m in [re.search(r'\[LOCKON\] t=\S+ owner \w+ command (\d+)', l)] if m]
    v.check(cmds == [2, 2, 2, 1, 3, 4], 'the taps, the pair and the hold became right right right left nearest core (%s)' % cmds)
    sw = [(m.group(1), m.group(2), m.group(3)) for l in lines for m in [re.search(r'\[LOCKON\] (right|left) of \w+: (\w+) -> (\w+)', l)] if m]
    v.note(' | '.join('%s %s->%s' % x for x in sw))
    r, lf = [x for x in sw if x[0] == 'right'], [x for x in sw if x[0] == 'left']
    v.check(len(r) == 3 and r[0][2] == r[1][1] and r[1][2] == r[2][1] and r[2][2] == r[0][1] and len({x[2] for x in r}) == 3, 'three taps right go round the three enemies')
    v.check(len(lf) == 1 and bool(r) and lf[0][1] == r[0][1] and lf[0][2] == r[1][2], 'a tap left goes one back')
    near = next((m for l in lines for m in [re.search(r'\[LOCKON\] nearest of \w+: (\w+) of(.*)', l)] if m), None)
    d = dict((k, float(x)) for k, x in re.findall(r'(\w{8})=([\d.]+)', near.group(2))) if near else {}
    v.check(bool(d) and d[near.group(1)] <= min(d.values()) + 0.05, 'L2+R2 takes the nearest enemy (%s)' % (near.group(0)[9:] if near else 'no line'))
    v.check(any('[LOCKON] no EX core out' in l for l in lines), 'held R2 with no core out changes nothing')
    closed = [l.split('list closed, ')[1] for l in lines if '[LOCKON] list closed' in l]
    v.check(len(closed) == 3 and closed[0].startswith('lock on') and closed[1].startswith('nothing') and closed[2].startswith('nothing'),
            'the list: a pick, then nothing chosen, then one enemy left; none for L + Square (%s)' % closed)
    after = next((i for i, l in enumerate(lines) if '[LOCKON] list closed, lock on' in l), None)
    v.check(after is not None and any('locks on %s (mode 1' % lines[after].split()[-1] in l for l in lines[after:after + 20]), 'the lock went to the picked enemy')
    rows = [l for l in lines if l.startswith('[LOCKON] list "LOCK ON":')]
    v.check(any(len(l.split(':', 1)[1].split()) >= 3 for l in rows), 'the list showed the three enemies (%s)' % (rows[0] if rows else 'no list'))
    clines = log_lines(fast_wait([core])[0])
    got = [l for l in clines if re.search(r'\[LOCKON\] \w+ locks the EX core', l)]
    v.check(bool(got) and 'selector 2' in got[0], 'held R2 with a core out locks it (%d times, %d asked without one)' % (len(got), sum('no EX core out' in l for l in clines)))
    return v.ok, v.lines


def check_lock_aim(a, out):
    """A lock taken with a lock command after L had taken it off gives the fighter his aim target back, as retail's own L does: the same input (stick up + Circle, stick down + Circle) starts the same
    moves as with the lock never touched, and other ones while the lock is off. 1 v 1 with and without the tag team. PSPRECOMP_LOCKHOLD_AIM_OLD=1 (--env) fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    ev, marks = [], {}
    def moves(name, t):
        for k, y in enumerate((0, 255)):   # towards, away
            marks[name, k] = t
            ev.extend([(t, 'set 0x0 128 %d' % y), (t + 200, 'set 0x2000 128 %d' % y), (t + 300, 'set 0x0 128 %d' % y), (t + 2000, 'set 0x0 128 128')])   # (sped up, a button works up to 0.7 s late: let go at 1 s, the stick was sometimes back first)
            t += 3000
    def tap(t, mask):
        ev.extend([(t, 'set 0x%X 128 128' % mask), (t + 90, 'set 0x0 128 128')])
    moves('locked', 3000)
    tap(9500, 0x100)
    moves('off', 11000)
    tap(17500, 0x30000)                     # L2 + R2: nearest, what the touch button sends
    moves('again', 19000)
    sc = os.path.join(out, 'script.txt')
    open(sc, 'w').write(''.join('%d %s\n' % e for e in sorted(ev, key=lambda e: e[0])) + '26000 quit\n')
    env = ['PSPRECOMP_LOCKHOLD_LOG=1', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_LOCKON_GAMETIME=1'] + a.env_extra
    got = {}
    ts = [threading.Thread(target=lambda m=m: got.update({m: scripted_fight(a, os.path.join(out, m), m, env, 30, sc)})) for m in ('1v1', 'plain')]
    for t in ts: t.start()
    for t in ts: t.join()
    runs = list(got.items())
    for mode, lines in runs:
        seq = [int(m.group(1)) for l in lines for m in [re.search(r'\[LOCKHOLD\] t=\S+ script (\d+) aim', l)] if m and int(m.group(1)) >= 100]
        v.check(any('-> mode 0' in l for l in lines) and any(re.search(r'\[LOCKON\] \w+ locks on .*mode 1', l) for l in lines), '%s: L took the lock off, the command put it on' % mode)
        v.check(len(seq) == 6 and len({seq[0], seq[1], seq[2]}) == 3 and seq[2] == seq[3] and seq[4:] == seq[:2], '%s: towards / away: locked %s, off %s, locked again by command %s' % (mode, seq[:2], seq[2:4], seq[4:]))
    return v.ok, v.lines


def check_lock_list(a, out):
    """28 Dec (user): the lock-on list (L held): the enemies that have you as target come first, the right stick moves in it, a card's face button locks that enemy at once and does not reach the game.
    A free-for-all of 4. PSPRECOMP_LOCKLIST_OLD=1 (--env) fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    sc = os.path.join(out, 'script.txt')
    L = 'set 0x%X 128 128'
    ev = [(3000, L % 0x100), (4500, 'rstick 255 128'), (4800, 'rstick 128 128'), (5500, 'rstick 255 128'), (5800, 'rstick 128 128'), (6500, L % 0),
          (9000, L % 0x100), (10500, L % 0x1100), (10700, L % 0x100), (11500, L % 0),
          (14000, L % 0x100), (15500, L % 0x4100), (15700, L % 0x100), (16500, L % 0), (18000, 'quit')]
    open(sc, 'w').write(''.join('%d %s\n' % e for e in ev))
    # (no target words of its own: the 2nd and 3rd enemy are told to aim at the player, the first is not)
    lines = scripted_fight(a, out, 'ffa4', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_TEST_LOCKLIST_AIMS=6'] + a.env_extra, 21, sc)
    opens = [m.group(1).split() for l in lines for m in [re.search(r'\[LOCKON\] list of \w+ opens:(.*)', l)] if m]
    v.check(len(opens) == 3 and all(len(o) == 3 for o in opens), 'the list opened three times with three enemies (%s)' % opens)
    v.check(bool(opens) and all([x.endswith('!') for x in o] == [True, True, False] for o in opens), 'who has you as target comes first')
    lit = [m.group(1) for l in lines for m in [re.search(r'\[LOCKON\] list "LOCK ON":(.*)', l)] if m]
    at = [len(re.findall('!', o[:o.index('*') - 1])) if '*' in o else -1 for o in lit]   # (two "!" cards, then the third)
    v.check(any(b == (c + 2) % 3 and a0 == c and m == (c + 1) % 3 for a0, m, b in zip(dedup(at), dedup(at)[1:], dedup(at)[2:]) for c in [a0]), 'two pushes of the right stick move two cards (%s)' % dedup(at))
    cmds = [int(m.group(1)) for l in lines for m in [re.search(r'\[LOCKON\] t=\S+ owner \w+ command (\d+)', l)] if m]
    want = [8 + int(opens[1][0].rstrip('!')), 8 + int(opens[2][2].rstrip('!'))] if len(opens) == 3 and all(len(o) == 3 for o in opens) else None
    v.check(cmds == want, 'Triangle locked card 1, Cross card 3 (commands %s, expected %s)' % (cmds, want))
    return v.ok, v.lines


def dedup(x):
    return [b for i, b in enumerate(x) if i == 0 or x[i - 1] != b]


def check_exb_extra_camera(a, out):
    """28 Dec (user, RP6: "tifa is doing a burst and my camera is wrong"): the EX Burst of a fighter outside the two slots ran on the slot fighter's camera track. 2 v 2, the second enemy (Tifa) bursts at 8 s:
    his camera keeps his own file. PSPRECOMP_TAGTEAM_EXBCAMBANK_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_EXBAT=x0:8'] + a.env_extra, 12, extra=['--enemy2', '26'])])[0])
    m = next((m for l in lines for m in [re.search(r'EX Burst by the extra \S+ (\w+): .*camera file (\w+), the slot fighter\'s (\w+)\)', l)] if m), None)
    v.check(bool(m), 'the second enemy burst')
    v.check(bool(m) and int(m.group(2), 16) != 0 and m.group(2) != m.group(3), 'the burst camera is not the slot fighter\'s (%s, the slot fighter\'s %s)' % (m.group(2) if m else '-', m.group(3) if m else '-'))
    return v.ok, v.lines


def check_banter_frame(a, out):
    """28 Dec (user: "gilgamesh's banter camera is completely broken"): the shots of a banter have the fighter in them. Gilgamesh, Garland and Feral Chaos leave their spot or
    hold the head elsewhere than Lightning, on whom retail's shot was measured. PSPRECOMP_BANTER_FOLLOW_OLD=1 (--env) fails it."""
    import math
    v = Verdict()
    runs = [fast_run(a, os.path.join(out, 'p%d' % p), '2v2', ['PSPRECOMP_ENTRCAM_LOG=1', 'PSPRECOMP_L30_PACE=clock'] + a.env_extra, 1, extra=['--partner', str(p), '--enemy2', str(q)]) for p, q in ((24, 25), (32, 2))]
    seen = {}
    for lg in fast_wait(runs):
        for l in log_lines(lg):
            m = re.search(r'\[ENTRCAM\] frame char (\d+) since (-?\d+) body (\S+) (\S+) head (\S+) (\S+)', l)
            if m:
                seen.setdefault(int(m.group(1)), []).append((int(m.group(2)),) + tuple(float(x) for x in m.groups()[2:]))
    for c, name in ((24, 'Kain'), (25, 'Gilgamesh'), (32, 'Feral Chaos'), (2, 'Garland')):
        s = seen.get(c, [])
        wide = [f for f in s if 0 <= f[0] < 122]; close = [f for f in s if f[0] >= 122]
        # -1..1 is the picture (x to the right, y up); this is the body's middle. Kain's crouch reads -0.93, on a busy PC -1.02 (the shot's smoothing runs per drawn frame)
        v.check(len(wide) >= 5 and all(max(abs(f[1]), abs(f[2])) < (1.1 if c == 24 else 0.95) for f in wide), '%s: the wide shot has the body in it (%d samples, worst %.2f)' % (name, len(wide), max([max(abs(f[1]), abs(f[2])) for f in wide] or [math.nan])))
        v.check(len(close) >= 2 and all(abs(f[3]) < 0.85 and abs(f[4]) < 0.85 for f in close), '%s: the close-up has the head in it (%d samples, worst %.2f)' % (name, len(close), max([max(abs(f[3]), abs(f[4])) for f in close] or [math.nan])))
    return v.ok, v.lines


def check_summon_card(a, out):
    """28 Dec (user: "there is no way of knowing who is doing it to who"): a summon shows whom it is used on (large, opposite the summon) and whose it is, with both
    pictures, from either side. PSPRECOMP_TAGTEAM_SUMCARD_OLD=1 or PSPRECOMP_TAGTEAM_SUMSIDE_OLD=1 (--env) fails it."""
    v = Verdict()
    base = ['PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_TAGTEAM_LOG=1'] + a.env_extra
    runs = [fast_run(a, os.path.join(out, 'side%d' % i), '2v2', e + base, 18) for i, e in enumerate((
        ['PSPRECOMP_TAGTEAM_FORCESUMMON_SLOT=0:14', 'PSPRECOMP_TAGTEAM_TESTSTONE_SLOT0=18'], ['PSPRECOMP_TAGTEAM_FORCESUMMON_SLOT=1:9', 'PSPRECOMP_TAGTEAM_TESTSTONE=18,18']))]
    for side, lg in enumerate(fast_wait(runs)):
        text = '\n'.join(log_lines(lg))
        who = re.search(r'\[SUMCARD\] (\S+) \d+ \((ally|foe)\) summons on (\S+) \d+ \((ally|foe)\), side %d' % side, text)
        v.check(who and (who.group(2), who.group(4)) == (('foe', 'ally') if side else ('ally', 'foe')), 'side %d: %s' % (side, who.group(0) if who else 'no summon card'))
        v.check(re.search(r'\[HUDCARD\] summon by the %s side: on \S+ \(picture\), by \S+ \(picture\)' % ('right' if side else 'left'), text), 'side %d: both pictures are on the cards' % side)
        v.check('[SUMSIDE] the picture stands on the %s' % ('right' if side else 'left') in text, 'side %d: the summon stands on the side of its user' % side)
    return v.ok, v.lines


def check_hide_hud(a, out):
    """29 Dec: Debug > Hide HUD (here DCAM HUD 0 / 1, the row's own setter) takes the whole fight HUD away while the fight runs, the retail one and the Tag Team one, and brings it back."""
    from PIL import Image, ImageChops, ImageStat
    v = Verdict()
    p, lg = fast_run(a, out, '2v2', ['PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_TAGTEAM_LOG=1'] + a.env_extra, 20, penv={'BT_FF': '0'})
    pics = []
    try:
        end = time.time() + 90
        while time.time() < end and p.poll() is None and not any('[TEST] battle started' in l for l in log_lines(lg)):
            time.sleep(0.3)
        port = next((int(m[1]) for l in log_lines(lg) for m in [re.search(r'Debug socket listening\D+(?:127\.0\.0\.1:)?(\d+)', l)] if m), 0)
        time.sleep(2)

        def c(x):   # (a connection each: the game closes an idle one)
            with socket.create_connection(('127.0.0.1', port), 20) as s:
                s.sendall((x + '\n').encode()); return s.makefile().readline().strip()
        c('DCAM 1'); time.sleep(4)   # (the game stands: only the HUD differs; the camera's message goes away)
        for i, hud in enumerate((1, 0, 1)):
            c('DCAM HUD %d' % hud); time.sleep(1.5)
            f = os.path.join(os.path.abspath(out), 'hud%d.tga' % i); c('V ' + f); pics.append(Image.open(f).convert('RGB'))
    except (OSError, ValueError) as e:
        v.lines.append('  %s' % e)
    finally:
        fast_wait([(p, lg)])
    if not v.check(len(pics) == 3, '%d of 3 pictures' % len(pics)):
        return False, v.lines
    def diff(x, y, box):   # mean difference, 0 to 255, box in parts of the picture
        w, h = x.size; b = tuple(int(q * (w, h)[k % 2]) for k, q in enumerate(box))
        return sum(ImageStat.Stat(ImageChops.difference(x.crop(b), y.crop(b))).mean) / 3
    for name, box in (('gauges and portraits', (0, .8, 1, 1)), ('mini map', (.82, .08, .99, .4))):
        off, back = diff(pics[0], pics[1], box), diff(pics[0], pics[2], box)
        v.check(off > 8 and back < off / 4, '%s: gone with the HUD hidden and back after it (difference %.1f, then %.1f)' % (name, off, back))
    return v.ok, v.lines


def check_ko_band(a, out):
    """28 Dec (user, design B): a knock-out shows a low band with the fallen fighter and who did it. PSPRECOMP_TAGTEAM_KOBAND_OLD=1 (--env) fails it."""
    v = Verdict()
    lg, = fast_wait([fast_run(a, out, 'ffa4', ['PSPRECOMP_TAGTEAM_KOLIST=extra0:15:31', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_TAGTEAM_LOG=1'] + a.env_extra, 24)])
    text = '\n'.join(log_lines(lg))
    kos, bands = len(re.findall(r'ledger: KO of', text)), re.findall(r'\[KOBAND\] .*', text)
    v.check(kos >= 1 and len(bands) >= 1, '%d knock-outs, %d bands: %s' % (kos, len(bands), bands[:1]))
    v.check(bands and re.match(r'\[KOBAND\] \S.* [1-9]\d* \((ally|foe)\) by \S.* [1-9]\d* \((ally|foe)\)', bands[0]), 'both have their name and number')
    v.check(re.search(r'\[HUDCARD\] knock-out: \S.* \(picture\), by \S.* \(picture\)', text), 'both pictures are on the band')
    return v.ok, v.lines


def check_touch_onelock(a, out):
    """With one opponent the touch screen has one lock button and it presses L: scripted fingers tap its place every 1.5 s, the game's L toggle switches the lock off and on. PSPRECOMP_TOUCH_ONELOCK_OLD=1
    (--env) fails it (there it is one of three buttons that send a lock command)."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    fingers = os.path.join(out, 'fingers.txt')
    with open(fingers, 'w') as f:
        for t in range(3000, 120000, 1500):
            f.write('%d finger 0.312 0.894 down\n%d finger 0.312 0.894 up\n' % (t, t + 150))
    env = ['PSPRECOMP_TOUCH=on', 'PSPRECOMP_TOUCH_LOG=1', 'PSPRECOMP_LOCKHOLD_LOG=1', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_TEST_SDL_EVENTS=' + os.path.abspath(fingers)] + a.env_extra
    sc = os.path.join(out, 'pad.txt')
    open(sc, 'w').write('0 padlive\n14000 quit\n')
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'plain', env, 25, script=sc, penv={'BT_FF': '0'})])[0])
    modes = [int(m.group(1)) for l in lines for m in [re.search(r'\[LOCKHOLD\] t=\S+   -> mode (\d)', l)] if m]
    v.check(len(modes) >= 4 and set(modes) == {0, 1}, 'taps on the lock button switch the lock off and on with L (%s)' % modes)
    v.check(not any(re.search(r'\[LOCKON\] t=\S+ owner \w+ command', l) for l in lines), 'no lock command was sent')
    return v.ok, v.lines


def check_lock_touch(a, out):
    """A tap on a card of a game window (psp_touch_set_rows), with scripted fingers (PSPRECOMP_TEST_SDL_EVENTS) on the 480x272 window: the enemy list (FFA, L held) locks the tapped
    enemy; the TAG-IN window (online only: Team 1 vs 1, mp_menus, copy A holds SELECT for 15 s and presses no face button) chooses the tapped bench place.
    PSPRECOMP_TOUCH_ROWS_OLD=1 (--env) fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    fingers = os.path.join(out, 'fingers.txt')
    with open(fingers, 'w') as f:   # (ms since the start of the program; taps off a window do nothing, so they just go on)
        for i, t in enumerate(range(5000, 240000, 600)):
            x = 0.5 if i % 2 else 0.39
            f.write('%d finger %g 0.515 down\n%d finger %g 0.515 up\n' % (t, x, t + 150, x))
    env = ['PSPRECOMP_TOUCH=on', 'PSPRECOMP_TOUCH_LOG=1', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TEST_SDL_EVENTS=' + os.path.abspath(fingers)] + list(a.env_extra)
    sc = os.path.join(out, 'list.txt')
    open(sc, 'w').write('3000 set 0x100 128 128\n60000 set 0x0 128 128\n61000 quit\n')
    ll = log_lines(fast_wait([fast_run(a, os.path.join(out, 'list'), 'ffa4', env + ['PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_L30_PACE=clock'], 65, script=sc)])[0])
    picks = [l for l in ll if re.search(r'\[LOCKON\] t=\S+ owner \w+ command (9|1[0-4])$', l)]
    v.check(bool(picks) and any('[TOUCH] row' in l for l in ll) and any('[LOCKON] ' in l and ' locks on ' in l for l in ll), 'a tapped card of the enemy list locks that enemy (%d picks)' % len(picks))
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    tag = os.path.join(out, 'tagin')
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team1', '--battle', '--n', '2', '--cpus', '0',
           '--tag', '--secs', '40', '--tagmenu', '8:0:tap:15000', '--slot', str(lock[0]), '--out', tag, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1'] + env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.note('mp_menus rc %d' % r.returncode)
    path = os.path.join(tag, 'run_A.log')
    tl = log_lines(path) if os.path.exists(path) else []
    chosen = [l for l in tl if re.search(r'\[TAGMENU\] .*bench place \d chosen', l)]
    v.check(bool(chosen) and any('[TOUCH] row' in l for l in tl), 'a tapped TAG-IN card chooses its bench place (%d)' % len(chosen))
    return v.ok, v.lines


def check_touch_dpad(a, out):
    """The on-screen D-pad is gone while a fight runs and back in the pause menu (Settings > Controls > D-Pad in Battle, default off). A scripted finger taps the D-pad's centre on the
    480x272 window all the time: in the fight it starts the floating stick there, in the pause menu it is on the D-pad. With the setting on it is always on the D-pad.
    PSPRECOMP_TOUCH_DPAD_BATTLE=1 (--env) fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    fingers, sc = os.path.join(out, 'fingers.txt'), os.path.join(out, 'script.txt')
    with open(fingers, 'w') as f:
        for t in range(3000, 30000, 400):
            f.write('%d finger 0.153 0.68 down\n%d finger 0.153 0.68 up\n' % (t, t + 100))
            if t % 4000 == 3000:   # the Start button: opens the pause menu, closes it (the pad script's clock stands still in the menu)
                f.write('%d finger 0.5907 0.9125 down\n%d finger 0.5907 0.9125 up\n' % (t + 200, t + 300))
        f.write('30000 quit x\n')   # (in real time: the script's clock stands still in the pause menu)
    open(sc, 'w').write('0 padlive\n')   # (padlive: else the script's pad replaces the fingers' Start)
    env = ['PSPRECOMP_TOUCH=on', 'PSPRECOMP_TOUCH_LOG=1', 'PSPRECOMP_TEST_NO_AI=1', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_TEST_SDL_EVENTS=' + os.path.abspath(fingers)]
    # (BT_FF=0: the fight at real speed; the fingers tap in real time, and at 6x one tap lasts many game frames)
    logs = fast_wait([fast_run(a, os.path.join(out, n), 'ffa4', env + e, 25, script=sc, penv={'BT_FF': '0'}) for n, e in (('off', list(a.env_extra)), ('on', ['PSPRECOMP_TOUCH_DPAD_BATTLE=1']))])
    for name, log in zip(('off', 'on'), logs):
        parts = []   # [fight, fingers on the D-pad, fingers that started the stick] from one change of the fight to the next
        for l in log_lines(log):
            m = re.search(r'\[TOUCH\] t=\d+ fight (\d)', l)
            if m:
                parts.append([int(m.group(1)), 0, 0])
            m = re.search(r'\[TOUCH\] finger down 73,\d+ stick=(\d)', l)
            if m and parts:
                parts[-1][1 + int(m.group(1))] += 1
        while parts and (not parts[0][0] or parts[0][1] + parts[0][2] < 3):   # (the first fight part is short when the fight starts just before a Start press)
            parts.pop(0)
        v.note('%s: fight / on the D-pad / stick: %s' % (name, parts))
        v.check([p[0] for p in parts[:3]] == [1, 0, 1] and all(p[1] + p[2] >= 3 for p in parts[:3]), '%s: fight, pause menu, fight, with fingers in each' % name)
        if name == 'off':
            v.check(all(p[1] == 0 if p[0] else p[2] == 0 for p in parts[:3]), 'the D-pad is gone in the fight and back in the pause menu')
        else:
            v.check(all(p[2] == 0 for p in parts[:3]), 'with the setting on the D-pad stays')
    return v.ok, v.lines


def check_out_summon(a, out):
    """28 Dec (mp_rb_summon_tt failed about one run in five: a summon was refused for 20 s): retail starts no summon while any fighter carries the KO bit, and a fighter who is out for good
    keeps it while he stands parked, so after the first one nobody could summon. FFA single player: extra0 falls at 6 s with no tag-in left (KOLIST_MARK: with the state bits a real lethal hit leaves; HP 0 alone has none), side 1's slot fighter (stone 18; side 0's is an automatic one, which no press starts) asks at 22 s. Passes when his use
    is spent and the cut-in runs. PSPRECOMP_TAGTEAM_KOGATE_OLD=1 (--env) fails it ([SUMGATE] names the parked fighter)."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    sc = os.path.join(out, 'script.txt')
    open(sc, 'w').write('1000 set 0x0 128 128\n19000 quit\n')
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=15,255', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,255;3,255;26,255', 'PSPRECOMP_TAGTEAM_KOLIST=extra0:6', 'PSPRECOMP_TAGTEAM_KOLIST_MARK=1',
                                            'PSPRECOMP_TAGTEAM_FORCESUMMON_SLOT=1:22,1:23,1:24', 'PSPRECOMP_TAGTEAM_TESTSTONE=18,18', 'PSPRECOMP_TEST_NO_AI=1'] + a.env_extra, 20, script=sc)])[0])   # (no scripted_fight: the summon's cut-in looks like a new battle to the driver, and this script has no presses to repeat)
    at = lambda pat: next((i for i, l in enumerate(lines) if re.search(pat, l)), None)
    parked, ask, used = at(r'\[EVT\] .*: .*parked 0->1'), at(r'test: side 1 slot fighter \w+ .*asks for a summon'), at(r'\[SUMUSED\] .*summon use spent')
    v.check(parked is not None and ask is not None and parked < ask, 'a fighter was out for good and parked before the summon was asked for (lines %s, %s)' % (parked, ask))
    v.check(ask is not None and used is not None and used > ask, 'the summon started (use spent: line %s)' % used)
    gate = [l for l in lines if l.startswith('[SUMGATE]')]
    v.note(gate[0][:260] if gate else 'no refused request')
    return v.ok, v.lines


def check_dlg_swallow(a, out):
    """(13 Dec, user: "offline: I did a FFA then went to 2v2 but it skipped the screenshotted screen where I can set cpu team mates") the single player Battle Lobby is closed by
    Cross over retail's setup screen, whose cursor opens on Enter Battle. The pad filter hid the pad for only 12 polls after one of our dialogs closed, so a slower Cross reached
    the screen as a new press and the battle started. The runtime self-test (PSPRECOMP_TAGTEAM_TEST_DLGSWALLOW=1) runs the real filter: a Cross held 20 polls past a dialog's
    close must reach the screen on none of them, and a new press after the release must pass. PSPRECOMP_TAGTEAM_DLGSWALLOW_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TAGTEAM_TEST_DLGSWALLOW=1'] + a.env_extra, 5)])[0])
    st = [l for l in lines if '[DLGSWALLOW] self-test' in l]
    v.note(st[0].strip() if st else 'no [DLGSWALLOW] self-test line')
    m = st and re.search(r'reached the screen on (\d+) of 20 polls; a new press after the release (\w+)', st[0])
    v.check(bool(m) and m.group(1) == '0', 'the held Cross that closed a dialog never reaches the screen')
    v.check(bool(m) and m.group(2) == 'passed', 'a new press after the release reaches the screen')
    return v.ok, v.lines


def check_clkwatch(a, out):
    """(13 Dec, desktop 2v2, user: "cloud of darkness on my team is going insane. teleporting and moving in fast forward": his actor clock stayed at 16.67, writer unknown) the
    always-on CLKWATCH detector: TEST_CLKSTICK=8 has retail's channel setter (through dispatch) leave slot 1's ch5 at 16.67. A [CLKWATCH] line must name the clock, the 6 channels
    and the writer of ch5, and the run must not change the clock back (CLKWATCH only logs: retail's own ch3 5.0 moves must stay). PSPRECOMP_TAGTEAM_CLKWATCH_OFF=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TAGTEAM_TEST_CLKSTICK=8'] + a.env_extra, 20)])[0])
    w = [l for l in lines if '[CLKWATCH]' in l and 'with no chase running' in l]
    v.note(w[0].strip()[:300] if w else 'no [CLKWATCH] report')
    v.check(bool(w) and '16.670' in w[0] and 'ch5=16.670 by 08800000' in w[0], 'the stuck clock is reported with its channels and the writer of ch5')
    return v.ok, v.lines


def check_ffa6_teams(a, out):
    """15 Dec (#232 phase 2, own teams): a Free-for-all of SIX fighters (PSPRECOMP_TAGTEAM_FFA=6: the 3 v 3 spawn, two extras per game side) whose friend / foe is the team model's:
    PSPRECOMP_TAGTEAM_TEAMS=0,0,1,1,2,2 (2 v 2 v 2). The model must know six players in three teams, the six bodies must get the fids 0..5 (assists take 6..), and every hit ([HPDMG] ... [teams a>b])
    must be between two different teams. PSPRECOMP_TAGTEAM_OWNTEAMS_OLD=1 (--env) fails it (the model stays at four players)."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '3v3', ['PSPRECOMP_TAGTEAM_FFA=6', 'PSPRECOMP_TAGTEAM_TEAMS=0,0,1,1,2,2'] + a.env_extra, 100)])[0])
    tm = [l for l in lines if '[TEAMS]' in l and 'players,' in l]
    v.note(tm[-1].strip() if tm else 'no [TEAMS] model line')
    v.check(bool(tm) and '6 players, 3 teams: 0,0,1,1,2,2 (assigned)' in tm[-1], 'the team model knows six players in three teams (2 v 2 v 2)')
    fids = set(int(m.group(1)) for m in (re.search(r'\[TEAMS\] fighter \w+ .* is fid (\d+)', l) for l in lines) if m)
    v.check(set(range(6)) <= fids, 'the six fighters got the fids 0..5 (%s; 6.. = assist bodies)' % sorted(fids))
    hits = [re.search(r'\[teams (-?\d+)>(-?\d+)\]', l) for l in lines if '[HPDMG]' in l]
    hits = [(int(m.group(1)), int(m.group(2))) for m in hits if m]
    same = [h for h in hits if h[0] == h[1]]
    v.note('%d hit(s) between teams, %d inside a team' % (len(hits) - len(same), len(same)))
    v.check(len(hits) - len(same) >= 2 and not same, 'fighters hit only other teams (at least two hits, none inside a team)')
    return v.ok, v.lines


def check_win_pread(a, out):
    """21 Dec (user: desync in a full FFA, laptop (Windows) against Deck / RP6): on Windows pread_ moved the file position, so after sceIoOpen's 8-byte EDAT peek every DLC file was
    read from byte 8: the add-on rows of the fighter table were garbage, the extras got no assists there and the CPUs chose other attacks. tools/win_pread_test.cpp, built with the
    Windows cross compiler and run under wine. PSPRECOMP_WINPREAD_OLD=1 (--env) fails it."""
    v = Verdict(); os.makedirs(out, exist_ok=True)
    here = os.path.dirname(os.path.abspath(__file__)); w = os.path.expanduser('~/dissidia/winrel')
    exe = os.path.join(out, 'win_pread.exe')
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=w + '/zig-cache', WINEPREFIX=os.path.join(os.path.abspath(out), 'wineprefix'), WINEDEBUG='-all', WINEDLLOVERRIDES='mscoree,mshtml=', DISPLAY='')
    env.update(kv.split('=', 1) for kv in a.env_extra)
    b = subprocess.run([w + '/bundle-windows-x86_64.host/bin/zig-c++', '-std=c++20', '-O1', '-I', os.path.join(here, '../../../runtime/include'), os.path.join(here, 'win_pread_test.cpp'), '-o', exe, '-lws2_32'],
                       capture_output=True, text=True, env=env)
    if not v.check(b.returncode == 0, 'the test builds for Windows (%s)' % (b.stderr.strip()[-300:] or 'ok')):
        return v.ok, v.lines
    r = subprocess.run(['wine', exe], capture_output=True, text=True, env=env, cwd=out, timeout=180)
    v.check('peek 8' in r.stdout, 'it ran under wine (%s)' % (r.stdout.strip() or r.stderr.strip()[-200:]))
    v.check(r.returncode == 0, 'a positioned read leaves the file position alone (also with four threads)')
    return v.ok, v.lines


def check_ffa_vshold(a, out):
    """21 Dec (user: "with a full FFA lobby, cpus are able to start fighting before the banters are all finished"): six-fighter Free-for-all; the start partners' CPUs must not attack
    ([HOMING] attack script) before retail lets its own two fighters go (battle phase 2 -> 3, the end of the "vs" display), and every start partner's banter must be over by then.
    PSPRECOMP_TAGTEAM_VSHOLD_OLD=1 (--env) fails it (the hold's 12 s cap ran out during the banters: let go right after the last one)."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '3v3', ['PSPRECOMP_TAGTEAM_FFA=6', 'PSPRECOMP_TAGTEAM_TEAMS=0,1,2,3,4,5'] + a.env_extra, 40)])[0])
    go = next((i for i, l in enumerate(lines) if '[EVT]' in l and 'battle phase 2 -> 3' in l), None)
    ban = [i for i, l in enumerate(lines) if '] banter of ' in l]
    if not v.check(go is not None and len(ban) >= 4, 'four banters played and the fight started (%d banters, phase 3 %s)' % (len(ban), 'seen' if go is not None else 'never')):
        return v.ok, v.lines
    ex = set(m.group(1) for i in ban for m in [re.search(r'banter of (\w+)', lines[i])] if m)
    hit = lambda ls: [l for l in ls for m in [re.search(r'\[HOMING\] t=\S+ (\w+) .*attack script', l)] if m and m.group(1) in ex]
    early = hit(lines[:go])
    let = [l for l in lines[:go] if 'is let go before the fight' in l]
    v.check(not let, 'no partner is let go before the "vs" display is over (%d%s)' % (len(let), ': ' + let[0].strip()[:110] if let else ''))
    v.check(max(ban) < go, 'every banter comes before the fight')
    v.check(not early, 'no partner attacks before the "vs" display is over (%d%s)' % (len(early), ': ' + early[0][:90] if early else ''))
    v.check(bool(hit(lines[go:])), 'the partners do fight afterwards')
    return v.ok, v.lines


def check_mp_rb_layout_split(a, out):
    """21 Dec (user, laptop against Deck and RP6): one copy's extras had no assists, so the extra fighters sat at other addresses there; a resync patched the host's memory over the
    Deck's objects (fighters at 0,0,0 with HP -131, the clock stopped, the fighter list cut). After the host was gone the fight could not be torn down: the netcode badge stayed over the
    menus, then a white screen (Deck) / a crash (RP6). Two copies, FFA of four with two CPUs, the host's extras without assists and 0x8C20 further up (PSPRECOMP_TAGTEAM_TEST_LAYOUT), killed about 25 s into
    the fight; B leaves the menus. Passes when B refuses the resync, tears the fight down, draws no battle HUD in the menus and calls no garbage address.
    PSPRECOMP_ROLLBACK_RS_LAYOUT_OLD=1 (--env) fails it, and so does PSPRECOMP_ROLLBACK_RS_LAYOUTPEEK_OLD=1 (B's compare never lists the lines that tell, TEST_ROWSKIP: about 1 fight in 5 without it)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--cpus', '2',
           '--secs', '45', '--exit-menus', '4', '--slot', str(lock[0]), '--out', out, '--kill', r'A:\[NETSYNC\] so far: frames compared (9\d\d|\d{4})', '--env', ' '.join(env), '--env-k', '0:PSPRECOMP_TAGTEAM_TEST_LAYOUT=1',
           '--env-k', '1:PSPRECOMP_ROLLBACK_TEST_ROWSKIP=1']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    open(os.path.join(out, 'mp_menus.out'), 'w').write(r.stdout + r.stderr)
    lines = log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('[NETSYNC] DESYNC' in l for l in lines), 'the copies split (the case under test)')
    done = [l for l in lines if 'resync from the state after frame' in l and ': done (' in l]
    v.check(any('resync refused' in l for l in lines), 'B refuses the resync (the host has its fighters elsewhere)')
    v.check(not done, 'no resync was patched in (%d)' % len(done))
    gone = next((i for i, l in enumerate(lines) if 'this machine leaves the battle' in l), None)
    if not v.check(gone is not None, 'B leaves the fight once the host is gone'):
        return v.ok, v.lines
    v.check(any('battle teardown (fighter' in l or '[STALEBS]' in l for l in lines[gone:]), 'the fight is torn down')
    menu = next((i for i, l in enumerate(lines) if i > gone and 'resident overlay id=2' in l), None)
    v.check(menu is not None, 'B is back in the menus')
    hud = [l for l in lines[menu or gone:] if l.startswith('[MENUSPR] hud:battle')]
    v.check(len(hud) <= 1, 'no battle HUD over the menus (%d counts of 600 frames)' % len(hud))   # (the first window can hold the fight's end)
    bad = [l for l in lines[gone:] if l.startswith('[LOOKUP_MISS] addr') or 'heap 0x00000000 alloc' in l]
    v.check(not bad, 'no garbage call after the fight (%s)' % (bad[0].strip()[:80] if bad else 'none'))
    return v.ok, v.lines


def check_mp_rb_badpage(a, out):
    """The branch review: a resync takes page numbers from the other copy's packets and used them as table indexes unchecked. Two copies, FFA of three with one CPU; the host sends a
    garbage first page number (PSPRECOMP_ROLLBACK_TEST_BADPAGE). B must name it, ignore it and play on. PSPRECOMP_ROLLBACK_RS_PAGECHECK_OLD=1 (--env) fails it (B crashes)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--cpus', '1',
           '--secs', '30', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env), '--env-k', '0:PSPRECOMP_ROLLBACK_TEST_BADPAGE=1']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    open(os.path.join(out, 'mp_menus.out'), 'w').write(r.stdout + r.stderr)
    lines = log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('page number' in l and 'out of range' in l for l in lines), 'B names the garbage page number and ignores it')
    n = max([int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared (\d+)', l)] if m] or [0])
    v.check(n >= 600, 'B plays on (%d frames compared)' % n)
    v.check(not any(re.search(r'SIGSEGV|SIGABRT|SIGBUS|game process exited, code (?:134|135|136|139)', l) for l in lines), 'no crash')
    return v.ok, v.lines


def check_oob_stale(a, out):
    """21 Dec (6-fighter lag): the out-of-bounds guard queues one 150 m compass sweep per cell a fighter stands in and runs one per tick; a queued cell whose fighter has
    since walked off (no fighter within 2 m) is no longer worth a sweep and is dropped. A six-fighter Free-for-all (CPUs fighting, OOB_STATS) must drop such jobs
    ([OOBSTAT] "stale jobs dropped" > 0). PSPRECOMP_TAGTEAM_OOB_STALE_OLD=1 (--env) fails it (every queued sweep runs)."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '3v3', ['PSPRECOMP_TAGTEAM_FFA=6', 'PSPRECOMP_TAGTEAM_TEAMS=0,1,2,3,4,5', 'PSPRECOMP_TAGTEAM_OOB_STATS=1'] + a.env_extra, 45, fps=90, penv={'BT_NO_FREEZE': '1'})])[0])
    st = [re.search(r'sweeps/tick=([\d.]+) .* stale jobs dropped=(\d+)', l) for l in lines if '[OOBSTAT]' in l]
    st = [(float(m.group(1)), int(m.group(2))) for m in st if m]
    sw = sum(x[0] for x in st) / max(1, len(st)); dr = sum(x[1] for x in st)
    v.note('%d [OOBSTAT] windows, %.3f sweeps/tick, %d stale jobs dropped' % (len(st), sw, dr))
    v.check(len(st) >= 4, 'the guard ran through the fight (at least four [OOBSTAT] windows)')
    v.check(dr > 0, 'queued sweeps whose fighter walked off are dropped')
    return v.ok, v.lines

def check_floor_moved(a, out):
    """21 Dec (user, World of Darkness Ω: "players can be left outside or tag-in outside the map"): a stage that changes form mid-fight moves its floors; the tag code's learned
    spots (side start spots, ground samples) became air, a call-in went to the side's start spot, fell to the bottom plane (y -120) and the guard's rescue used another dead spot.
    FFA of four, TEST_FLOORMOVE=25 moves every learned spot 30 m up into the air at 25 s (what the form change leaves), KOLIST kills the CPU slot at 26 s: its call-in spot
    ([SAFESPOT]) must be on the floor (y < 15; the floor is y 0), not at a learned spot that is now air. PSPRECOMP_TAGTEAM_GROUNDLIVE_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FLOORMOVE=25', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:26']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 60, fps=60)])[0])
    moved = [l for l in lines if '[GROUND]' in l and 'TEST:' in l]
    if not v.check(bool(moved), 'the learned spots were moved ([GROUND] TEST)'):
        return v.ok, v.lines
    t0 = float(re.search(r't=([\d.]+)s', moved[0]).group(1))
    # [SAFESPOT] lines carry no time: take the ones after the move line
    k = lines.index(moved[0]); spots = [l.strip() for l in lines[k:] if '[SAFESPOT]' in l and ('->' in l or 'fallback' in l)]
    ys = [float(m.group(1)) for l in spots for m in [re.search(r'-> (?:[^(]*)\([-\d.]+,([-\d.]+),[-\d.]+\)', l) or re.search(r'fallback to \([-\d.]+,([-\d.]+),', l)] if m]
    v.note('moved at %.1f s; call-in spots after it: %s' % (t0, ' | '.join(x[:120] for x in spots[:3]) or 'none'))
    if not v.check(bool(ys), 'a call-in spot was picked after the move'):
        return v.ok, v.lines
    v.check(ys[0] < 15.0, 'the call-in spot is on the floor, not at a learned spot that is air now (y %.1f)' % ys[0])
    return v.ok, v.lines

def check_snd_prelink(a, out):
    """21 Dec (user, Deck FFA: Kain tagged out and back in, wrong sound effects and heavy lag; live registry read on the Deck: Kain's, Feral Chaos' and one more
    record's slots held 2 references): the once-a-second bank watch registered the queued call-ins' banks at 1 s, before their fighters linked them, and the
    links registered them again; the registry (FUN_088A0EEC) only adds a reference for a known name, so those slots outlived the character's release and handed
    his freed data to his return. Online free-for-all, three copies (the setup of mp_ffa_own_tagin): on every copy no character bank in a [SNDREG] dump holds 2
    references and the watch registers no record with use count 0. PSPRECOMP_TAGTEAM_SNDPRELINK_OLD=1 (--env) fails it."""
    v = Verdict(); os.makedirs(out, exist_ok=True)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:12', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=4', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--main-rights', '0,3,1', '--secs', '40', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)' % r.returncode)
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        dumps = [l for l in lines if re.match(r'\[SNDREG\] .* of \d+ used \|', l)]
        if not v.check(len(dumps) >= 2, 'copy %s: [SNDREG] dumps (%d)' % (side, len(dumps))):
            continue
        # (a slot shared by two records of one name, e.g. two extras' same assist, rightly holds a reference per record: more references than owners is the bug)
        dbl = sorted({m.group(1) for l in dumps for m in re.finditer(r'#\d+ ((p_\w+)\[\d\][^#]*?) refs (\d+)', l) if int(m.group(3)) > m.group(1).count('+') + 1})
        v.check(not dbl, 'copy %s: no character bank holds more references than records (%s)' % (side, ' | '.join(dbl) or 'none'))
        early = [l.strip()[:140] for l in lines if re.search(r'\[SNDREG\] .* watch: record .* without a registry slot \(registered 0; use count 0\)', l)]
        v.check(not early, 'copy %s: the watch leaves unlinked records to their link (%d registered early)' % (side, len(early)))
    return v.ok, v.lines


def check_tex_reuse(a, out):
    """21 Dec (#225: process memory rose in a fight while our allocations and the live texture count stayed flat; every texture-cache miss deleted a texture and made
    another): an evicted texture's storage is reused for the next one of the same size. FFA of four with two call-ins at 60 fps, a 160-slot cache (PSPRECOMP_TEXCACHE_TEST_SLOTS): the [TEXCACHE] lines must report
    reused storage. PSPRECOMP_TEX_REUSE_OLD=1 (--env) fails it. Screenshots (shots/) are kept to compare with an opt-out run by eye."""
    v = Verdict(); shots = os.path.join(out, 'shots'); os.makedirs(shots, exist_ok=True)
    env = ['PSPRECOMP_TAGTEAM_KOLIST=cpu:15,enemy2:25', 'PSPRECOMP_TAGTEAM_AGESHOTS=%s:20:40:10' % shots, 'PSPRECOMP_TEXCACHE_TEST_SLOTS=160']   # (a small cache: a 45 s fight evicts)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 45, fps=60)])[0])
    tc = [(int(m.group(1)), int(m.group(2)), int(m.group(3))) for l in lines for m in [re.search(r'\[TEXCACHE\] .*misses (\d+),.*storage reused (\d+) of (\d+)', l)] if m]
    if not v.check(len(tc) >= 3, '[TEXCACHE] lines with the reuse count (%d)' % len(tc)):
        return v.ok, v.lines
    miss = sum(x[0] for x in tc); hit, tries = tc[-1][1], tc[-1][2]   # (the reuse counts run on; the misses are per line)
    v.note('cache misses %d; new storage asked %d times, reused %d' % (miss, tries, hit))
    v.check(hit >= 5, 'new textures reuse old storage (%d of %d; a 15 min soak reuses ~70 %%, this short fight a few)' % (hit, tries))
    v.check(len(os.listdir(shots)) >= 2, 'screenshots in the fight (%d)' % len(os.listdir(shots)))
    return v.ok, v.lines


def check_ffa_assist_banks(a, out):
    """24 Dec (user, VR FFA: "assists have no audio?"): four fighters and four assists need 23-24 sound banks, the sound library has 20, and the assists lost theirs.
    FFA of four: no character bank is refused, no assist gives its banks up, and sounds are played from the banks past the 20th.
    PSPRECOMP_TAGTEAM_SNDBANKS_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_SNDREG_LOG=1'] + ['PSPRECOMP_TAGTEAM_GAUGESET=' + ','.join('%s:%d:-1:10000' % (r, t) for r in ('slotC', 'extraE', 'extraP') for t in range(8, 44, 9))]
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 45, fps=60)])[0])
    reg = [l for l in lines if re.match(r"\[SNDREG\] register 'p_", l)]
    v.check(len(reg) >= 16, 'four fighters\' and four assists\' banks registered (%d)' % len(reg))
    v.check(not [l for l in reg if '-> #-1' in l], 'no character bank refused')
    lost = [l.strip()[:120] for l in lines if 'the assist goes without sound' in l]
    v.check(not lost, 'no assist gave its banks up (%s)' % (' | '.join(lost) or 'none'))
    n = sum(1 for l in lines if l.startswith('[SNDX]') and 'voice -1' not in l)
    v.check(n > 0, 'sounds played from the banks past the 20th (%d)' % n)
    return v.ok, v.lines


def check_ffa_own_invincible(a, out):
    """24 Dec (user: "assist change doesnt seem to work for the cpus"): during an Assist Change the game keeps its caller invincible (+0x380 bit 0x20000000, held by a byte flag at
    +0x1268..); exko_scrub took that for a leftover finish mark and ended it after 0.75 s. FFA of four, no AI: the game's own flag and the bit are set on the human and on the CPU slot fighter;
    the scrub leaves them for 5 s. PSPRECOMP_TAGTEAM_INVSCRUB_OLD=1 (--env) fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    script = os.path.join(out, 'inv.txt')
    with open(script, 'w') as f:
        f.write(''.join('6000 poke %s 1268 1\n6000 poke %s 380 %d\n' % (w, w, 0x20000000) for w in ('player', 'cpu')) + '60000 quit\n')
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_DBG_NOAI=1'] + a.env_extra, 20, fps=60, script=script)])[0])
    for who, role in (('player', 'slotH'), ('cpu', 'slotC')):
        at = next((i for i, l in enumerate(lines) if 'poke %s +380' % who in l), None)
        if not v.check(at is not None, '%s: the invincible bit was set' % who):
            continue
        scrub = [l.strip()[:140] for l in lines[at:] if '[EXKOSCRUB]' in l and role in l]
        v.check(not [l for l in scrub if 'kept 0.75 s' in l], '%s: not taken off after 0.75 s (%s)' % (who, ' | '.join(scrub) or 'no scrub'))
        v.check(any('own invincibility kept 5 s' in l for l in scrub), '%s: one that never ends is taken off after 5 s' % who)
    return v.ok, v.lines


def check_sp_ring_wrap(a, out):
    """24 Dec (Quest 3, 3v3: every tenth display list took 22-30 ms instead of 10): a full vertex ring made the render thread wait for the whole GPU. It gets a new store
    instead (not with OpenGL ES, see ring_orphans). FFA of four with Vulkan and with OpenGL: the ring fills up, no wait, no Vulkan errors, the fight goes on.
    PSPRECOMP_GE_RINGWAIT_OLD=1 (--env) fails it. The PC build cannot show the phone's own choice (OpenGL ES waits)."""
    v = Verdict()
    runs = [(r, fast_run(a, os.path.join(out, r), 'ffa4', ['PSPRECOMP_RENDERER=' + r] + a.env_extra, 25, fps=60, penv={'BT_GPU': gpu})) for r, gpu in (('vulkan', '0'), ('gl', os.environ.get('BT_GPU', 'auto')))]   # (no window: OpenGL only)
    for (r, _), res in zip(runs, fast_wait([x for _, x in runs])):
        lines = log_lines(res)
        v.check(any('battle started' in l for l in lines), '%s: the battle started' % r)
        v.check(any('[RT] GL renderer: Vulkan' in l for l in lines) == (r == 'vulkan'), '%s: that renderer ran' % r)   # ([VK] device: is there with OpenGL too, for ray tracing)
        full = [l.strip() for l in lines if '[DRAW] vertex ring full' in l]
        v.check(full and 'new store, no wait' in full[0], '%s: a full ring does not wait for the GPU (%s)' % (r, full[0] if full else 'never full'))
        bad = [l.strip()[:120] for l in lines if re.search(r'\[VKGL\] .*failed', l.replace('(0 failed)', ''))]
        v.check(not bad, '%s: no failed Vulkan calls (%s)' % (r, bad[0] if bad else 'none'))
    return v.ok, v.lines


def check_sp_lock_ring(a, out):
    """25 Dec: in a tall window (a phone upright: the 3D fills the height) the target ring was drawn long and thin, far over the target. A 2v2 in a 544x800 window with the touch
    controls: the ring is round and stands where the lower band of the picture puts the target. PSPRECOMP_LOCK_RING_TALL_OLD=1 (--env) fails it."""
    v = Verdict()
    log = fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TOUCH=1', 'PSPRECOMP_LOCK_RING=1', 'PSPRECOMP_LOCK_RING_LOG=1'] + a.env_extra, 6, fps=60,
                              penv={'BT_WINDOW': '544x800', 'BT_WIDESCREEN': '1', 'BT_GPU': '0'})])[0]
    lines = log_lines(log)
    v.check(any('[DRAW] tall window: the picture centred' in l for l in lines), 'the tall layout is on')
    m = [re.search(r'\[LOCKRING\] picture \d+: shown .* at (\S+) (\S+) size (\S+) (\S+)', l) for l in lines]
    m = [[float(x) for x in q.groups()] for q in m if q]
    v.check(bool(m), 'the ring was drawn (%d lines)' % len(m))
    bad = [q for q in m if abs(q[3] * 800 / (q[2] * 544) - 1) > 0.03]
    v.check(bool(m) and not bad, 'it is round (%s)' % ('height / width %.2f' % (m[0][3] * 800 / (m[0][2] * 544)) if m else 'never drawn'))
    # 28 Dec (user: "back to the retail one"): the game's own crosshair is told by its texture, also where many textures share one slot of the table.
    # PSPRECOMP_TEXIDS_OLD=1 (--env) fails it
    log = fast_wait([fast_run(a, os.path.join(out, 'ids'), '2v2', ['PSPRECOMP_LOCK_RING=1', 'PSPRECOMP_LOCK_RING_LOG=1', 'PSPRECOMP_TEST_TEXIDS_ONE=1'] + a.env_extra, 6, fps=60)])[0]
    n = [int(m.group(1)) for l in log_lines(log) for m in [re.search(r'\[LOCKRING\] .* (\d+) pieces of the game', l)] if m]
    v.check(bool(n) and max(n) >= 480, "all 8 pieces of the game's own crosshair are left out (most pieces between two lines: %s)" % (max(n) if n else 'no line'))
    return v.ok, v.lines


def check_mp_match_end(a, out):
    """#260: online team battles ended on the machine's own time, some frames apart. Two copies, Teams 2v2, side 1's fighters down at 20 s: both decide the battle at the same
    lock-step frame, 300 ticks into the finish. PSPRECOMP_TAGTEAM_KODECIDE_OLD=1 (--env) fails it (about 0.8 s later)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '35',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_TAGTEAM_KOLIST=extra1:19,slot1:20', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))]
    subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    frames = []
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        t = [float(m.group(1)) for l in lines for m in [re.search(r't=([\d.]+)s side 1 has nobody left: the battle is decided', l)] if m]
        v.check(bool(t) and 24.8 <= t[0] <= 25.5, 'copy %s: decided at %s s (20 s + 300 ticks)' % (side, t[0] if t else 'never'))
        frames.append(next((int(m.group(1)) for l in lines for m in [re.search(r'\[TTLOCK\] frame (\d+): the battle is decided', l)] if m), None))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0 and not any(l.startswith('[NETSYNC] DESYNC') for l in lines), 'copy %s: in step (mismatched %s)' % (side, mm[-1] if mm else 'no count'))
    v.check(frames[0] is not None and frames[0] == frames[1], 'both decided at the same frame (%s, %s)' % tuple(frames))
    return v.ok, v.lines


def check_sp_vk_join(a, out):
    """25 Dec: with Vulkan the strips of one GE draw go to the driver as one indexed draw (vkgl_core.cpp join_segments; ~6 % of a picture in a 3v3). A paused FFA of four with
    PSPRECOMP_VK_JOIN=alt (on and off in turn, 40 pictures each): strips are joined, and the pictures of both kinds are the same, pixel for pixel. PSPRECOMP_VK_JOIN=0 (--env) fails it."""
    import fast_start as fs
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    env = dict(fs.build_env(argparse.Namespace(player='squall', cpu=None, partner=None, enemy2=None, boot='direct', stage=None, rules=None, judge=None, strength=None, stage_index=None,
                                               party_save=None, mode='ffa4', env=[])), PSPRECOMP_RENDERER='vulkan', PSPRECOMP_VK_JOIN='alt', PSPRECOMP_AIR='0', PSPRECOMP_WATER='0')   # (the dust in the air and the ripples at the feet move on in the pause)
    env.update(kv.split('=', 1) for kv in a.env_extra)
    script = os.path.join(out, 'pause.txt')
    with open(script, 'w') as fp:
        fp.write('4000 tap 0x8 150\n600000 quit\n')   # Start: the pause menu
    xp, disp = bt.start_xvfb()
    g = bt.Game(os.path.abspath(a.work), 60, os.path.abspath(out), disp, bt.free_port(), script=script, extra_env=dict(env, PSPRECOMP_TEST_DIRECT_BATTLE=bt.DIRECT_WALK))
    kinds = {}
    try:
        g.start()
        bt.walk_direct(g, ff_menus=4)
        time.sleep(10)
        for _ in range(40):
            before = [l for l in log_lines(g.log) if '[VKGL] join test:' in l]
            im = g.shot()
            after = [l for l in log_lines(g.log) if '[VKGL] join test:' in l]
            if before and len(before) == len(after):   # (no switch while it was taken)
                im.paste((0, 0, 0), (80, 74, 130, 108))   # the menu's hand cursor moves (both kinds)
                kinds.setdefault('joined' if before[-1].endswith('joined') else 'one by one', []).append(im)
            time.sleep(0.15)
        time.sleep(4)   # (a [VKGL] statistics line)
    finally:
        g.stop()
        xp.terminate()
    m = [re.search(r'strips joined (\d+)/frame into (\d+) draws', l) for l in log_lines(g.log)]
    top = max([(int(x.group(1)), int(x.group(2))) for x in m if x] or [(0, 0)])
    v.check(top[0] > top[1] > 0, 'strips are joined (%d a picture into %d draws)' % top)
    j, o = kinds.get('joined', []), kinds.get('one by one', [])
    v.check(len(j) >= 5 and len(o) >= 5, 'pictures of both kinds: %d joined, %d one by one' % (len(j), len(o)))
    if j and o:
        from PIL import ImageChops
        diff = [(k, i, ImageChops.difference(j[0], im).getbbox()) for k, ims in kinds.items() for i, im in enumerate(ims)]
        j[0].save(os.path.join(out, 'joined.png')); o[0].save(os.path.join(out, 'one_by_one.png'))
        other = [d for d in diff if d[2]]
        v.check(not other, 'all pictures are the same (%d of %d are not; kind, number, area: %s)' % (len(other), len(diff), other[:12]))
    return v.ok, v.lines


def check_mgrheap_room(a, out):
    """21 Dec (Deck, 6-fighter FFA: `heap 0x09944510 alloc(272/256) FAILED` at 464 s after ~14 loads, then the fighter's moves were invisible): retail's MODEL_MANAGER heap
    (0x39400 B, 0x30C00 of it nested heaps) left ~20 KB after a tag battle's setup and each load takes 0.4-5.5 KB. FFA of four with two call-ins (KOLIST): every [MEMSUM]
    MODEL_MANAGER line must leave 64 KB or more free and no alloc in it may fail. PSPRECOMP_TAGTEAM_MGRHEAP_OLD=1 (--env) fails it (retail size).
    The 16 KB manager heap made inside it must be enlarged as well (PSPRECOMP_TAGTEAM_SMALLMGR_MOVED_OLD=1 fails that)."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:15,enemy2:25']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 45, fps=60)])[0])
    sums = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[MEMSUM\] .*manager heaps.*used/size B: (\d+)/(\d+)', l)] if m]
    loads = sum(1 for l in lines if '[MEMSUM] after load_character' in l)
    if not v.check(bool(sums), 'MODEL_MANAGER [MEMSUM] lines (%d, %d after a load_character)' % (len(sums), loads)):
        return v.ok, v.lines
    least = min(sz - u for u, sz in sums)
    v.check(least >= 64 * 1024, 'MODEL_MANAGER free never under 64 KB (least %d B of %d B)' % (least, sums[0][1]))
    failed = [l.strip() for l in lines if 'alloc(' in l and 'FAILED' in l]
    v.check(not failed, 'no heap alloc FAILED (%s)' % (failed[0][:120] if failed else 'none'))
    v.check(any('[MODELS] tag team: the 16 KB manager heap' in l for l in lines), 'the 16 KB manager heap is enlarged')
    # every tag-in's files stay in the OBJDATA heap (~65 KB each) and textures in the overflow heap (~80 KB each): both
    # need room for 6 players x 5 fighters.
    od = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[MEMSUM\] .*OBJDATA \S+ used (\d+) of (\d+) B', l)] if m]
    v.check(bool(od) and od[0][1] - od[0][0] >= 26 * 70000, 'OBJDATA heap: room for 26 more characters after the setup (used %s B of %s B)' % (od[0] if od else ('?', '?')))
    ov = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'texture overflow used (\d+) of (\d+) KB', l)] if m]
    v.check(bool(ov) and (ov[-1][1] >= 26 * 85 or ov[-1] == (0, 0)), 'texture overflow heap: room for 26 characters, or never needed (%s KB of %s KB used)' % (ov[-1] if ov else ('?', '?')))   # (made at the first texture that does not fit)
    return v.ok, v.lines

def check_fxtable_room(a, out):
    """21 Dec (user, Deck: Terra's Tornado and Yuna's effects invisible after several tag-ins): the game's table of effect models holds 700, sized for two fighters; with it full a
    pack's further models are never drawn. FFA of four, pinned line-ups, four call-ins: the packs together need more than 700 models and none is lost.
    PSPRECOMP_TAGTEAM_FXTABLE_OLD=1 (--env) fails it (700/700, Terra's pack loses 78 of 128)."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_FXREC_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=15,11', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,30;3,7;26,25', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:8,extra0:12,extra1:16,slot0:32']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 60, fps=60)])[0])
    banks = [l for l in lines if '[FXREC] bank load' in l]
    used = [int(m.group(1)) for l in banks for m in [re.search(r' mdl (\d+)/\d+ ', l)] if m]
    if not v.check(bool(used), '%d effect packs bound' % len(used)):
        return v.ok, v.lines
    v.check(max(used) > 700, 'the fight needs more than the retail 700 effect models (%d)' % max(used))
    lost = [l.strip() for l in banks if re.search(r'lost [1-9]', l)]
    v.check(not lost, 'no pack lost a texture, animation or model (%d did%s)' % (len(lost), ': ' + lost[0][:200] if lost else ''))
    failed = [l.strip() for l in lines if 'ALLOC FAILED' in l]
    v.check(not failed, 'no effect allocation failed (%s)' % (failed[0][:120] if failed else 'none'))
    return v.ok, v.lines

def check_extra_orbs(a, out):
    """21 Dec (user, Deck: a tag-in can't pick up EX orbs): the game's pickup list held the two slot fighters only. FFA of four, both extras fall and their tag-ins stand up in the
    same bodies; the old stand-ins (XORBS, the own core pass) are off, so only orbs that flew to a fighter count: an extra and a tag-in in an extra's body must be credited.
    PSPRECOMP_TAGTEAM_ORBLIST_OLD=1 (--env) fails it (nobody but the slot fighters gets any)."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_XORBS=0', 'PSPRECOMP_TAGTEAM_NOEXTRACORE=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=15,11', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,30;3,7;26,25', 'PSPRECOMP_TAGTEAM_KOLIST=extra0:20,extra1:24']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 90, fps=60)])[0])
    stood, first, later = {}, 0, 0
    for l in lines:
        if (m := re.search(r't=[\d.]+s rebuild ([0-9A-F]{8}): char \d+ stands', l)):
            stood[m.group(1)] = True
        elif (m := re.search(r'\[ORBLIST\] t=[\d.]+s extra[PE] ([0-9A-F]{8}) char \d+ credited (\d+)', l)):
            if m.group(1) in stood: later += int(m.group(2))
            else: first += int(m.group(2))
    v.check(bool(stood), '%d fighters tagged in' % len(stood))
    v.check(first + later > 0, 'orbs flew to the extras (%d before a tag-in, %d after)' % (first, later))
    v.check(later > 0, "a tag-in in an extra's body picked up orbs (%d)" % later)
    return v.ok, v.lines

def check_parked_draw(a, out):
    """21 Dec (user, Deck: 45 fps at the end of an FFA with every enemy dead): a fallen fighter parked outside the stage was still skinned and drawn every frame. FFA of four without
    tag-ins, both extras KO'd at 20 s: with the two parked a frame sends far fewer vertex uploads (27 Dec, OpenGL: ~270, with the opt-out ~460; the count of draws moves with the stage and the camera, 480-710). PSPRECOMP_TAGTEAM_PARKDRAW_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_RENDERER=gl', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_GL_STATS=1', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=5,255;32,255;13,255', 'PSPRECOMP_TAGTEAM_KOLIST=extra0:20,extra1:20']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 40, fps=30, penv={'BT_FF': '0'})])[0])   # real speed: [GLSTATS] comes once a real second
    parked, draws = 0, []
    for l in lines:
        if re.search(r'\[STATE\] t=[\d.]+s', l): parked = l.count('downparked')
        elif parked == 2 and (m := re.search(r'\[GLSTATS\].* upload=(\d+)', l)): draws.append(int(m.group(1)))
    med = sorted(draws)[len(draws) // 2] if draws else 0
    v.check(len(draws) >= 5, 'uploads per frame measured with two fighters parked (%d samples)' % len(draws))
    v.check(0 < med < 370, 'vertex uploads per frame with two parked: %d (limit 370; drawn all the same: ~460)' % med)
    return v.ok, v.lines

def check_sp_victory_unlocked(a, out):
    """24 Dec (VR session: "the victory camera can stay stuck and not show the winner"): lock-on gone before the last hit: the free view held since then stayed at its place for the
    whole victory scene. Two 2 v 2 fights at once, the CPU side KO'd at 4 / 20 s, one of them with the lock reported lost 1 s in (PSPRECOMP_CAM_FORCE_UNLOCK): once the winner stands
    on the result spot, he is in the picture (within 45 degrees of the view's middle) in both. PSPRECOMP_CAM_HOLD_VICTORY_OLD=1 (--env) fails the unlocked one."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_VICTLOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:4,cpu:20', 'PSPRECOMP_TAGTEAM_TEST_FINQUIT=16']
    runs = {'locked': [], 'unlocked': ['PSPRECOMP_CAM_FORCE_UNLOCK=1']}
    logs = fast_wait([fast_run(a, os.path.join(out, k), '2v2', env + e + a.env_extra, 55, fps=60) for k, e in runs.items()])
    num = r'(-?[\d.]+)'
    for k, lg in zip(runs, logs):
        off = []
        for l in log_lines(lg):
            m = re.search(r'\[VICT\] t=[\d.]+s bs72 4 eye %s %s %s dir %s %s %s \|(.*)' % ((num,) * 6), l)
            if not m: continue
            e, d = [float(x) for x in m.groups()[:3]], [float(x) for x in m.groups()[3:6]]
            for x, y, z, hp in re.findall(r'pos %s %s %s yaw \S+ hp (-?\d+)' % ((num,) * 3), m.group(7)):
                w = [float(x), float(y), float(z)]
                if int(hp) <= 0 or abs(w[0]) > 0.5 or abs(w[2] - 10) > 0.5: continue
                to = [w[i] + (1.0 if i == 1 else 0.0) - e[i] for i in range(3)]; n = (sum(t * t for t in to) * sum(t * t for t in d)) ** 0.5 or 1.0
                off.append(math.degrees(math.acos(max(-1.0, min(1.0, sum(p * q for p, q in zip(to, d)) / n)))))
        off = off[4:]   # (the cut to the result spot)
        v.check(len(off) >= 4, '%s: the winner stood on the result spot (%d samples)' % (k, len(off)))
        v.check(bool(off) and max(off) < 45, "%s: the winner is in the picture (at most %.0f degrees off the view's middle)" % (k, max(off or [180])))
    return v.ok, v.lines


def check_pause_hitstop(a, out):
    """21 Dec (#230, ffa_worst: the fight stood still for good): a match pause (a tag-in's entrance) that starts while slot 0 gets no brain tick must end. The pause ran on the tag
    clock, which only slot 0's brain tick advanced, and a held fighter (+0x380 bit 0x80000) gets none. FFA of four with PSPRECOMP_TAGTEAM_TEST_PAUSEHITSTOP=1 (slot 0's hold
    bit is set in the fight after 15 s and a 1.5 s pause starts; the bit goes when the pause ends): a [STATE] line at least 9 s after the pause must follow. PSPRECOMP_TAGTEAM_PAUSECLOCK_OLD=1 (--env) fails it (the clock stops at the pause)."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_PAUSEHITSTOP=1']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 60, fps=60)])[0])
    p = [float(m.group(1)) for l in lines for m in [re.search(r'\[PAUSETEST\] t=([\d.]+)s', l)] if m]
    if not v.check(bool(p), "a match pause started in a frame without slot 0's brain tick (%s)" % (p[:1] or 'none')):
        return v.ok, v.lines
    last = max([float(m.group(1)) for l in lines for m in [re.search(r'\[STATE\] t=([\d.]+)s', l)] if m] or [0.0])
    v.check(last >= p[0] + 9, 'the battle clock went on after the pause (pause at %.2f s, last [STATE] at %.1f s)' % (p[0], last))
    return v.ok, v.lines

def check_gfx_freed(a, out):
    """21 Dec (seed 233, 10 copies: the tag-in came with no model entry on one copy only, a split, and an invisible fighter): graphics entries the game had freed stayed "held back"
    from the claims, more with every tag-in and by another number on each copy, until none of the 192 was left. FFA of four with two call-ins (KOLIST): the claims hold back no
    freed entry (one without a name). PSPRECOMP_TAGTEAM_GFXFREED_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:15,enemy2:25']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 45, fps=60)])[0])
    loads = sum(1 for l in lines if '[MEMSUM] after load_character' in l)
    if not v.check(loads >= 2, 'two call-ins loaded a character (%d loads)' % loads):
        return v.ok, v.lines
    bad = [l.strip() for l in lines if '[GFXCLAIM] entry' in l and re.search(r"owner [0-9A-F]{8} ''", l)]
    held = [int(m.group(1)) for l in lines for m in [re.search(r'\((\d+) (?:unfilled )?entries held back', l)] if m]
    v.check(not bad and not [h for h in held if h > 4], 'no freed graphics entry is held back (%d claims held one, most held at once %d)' % (len(bad), max(held or [0])))
    return v.ok, v.lines

def check_tagin_xcopies(a, out):
    """21 Dec (seed 233, ffa_rb_100: the projectiles differ between the copies): an extra's first tag-in freed his own damage module / handler and gauge machines while they stayed in use;
    the next allocations landed in them (FUN_08AE09C4 then called a function from garbage). FFA of four with two call-ins (KOLIST): both blocks are still allocated after each tag-in,
    and no handler has an impossible state ([BADHDL]). PSPRECOMP_TAGTEAM_XCOPYFREE_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=enemy2:15,partner:25']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env + a.env_extra, 45, fps=60)])[0])
    got = [m.groups() for l in lines for m in [re.search(r'\[XCOPY\] t=\S+ (\S+) \S+ after its tag-in: (\d) of (\d) own', l)] if m]
    if v.check(got, 'an extra tagged in (%d)' % len(got)):
        v.check(all(x == y for _, x, y in got), 'his own damage blocks are still allocated after it (%s)' % ', '.join('%s %s of %s' % g for g in got))
    bad = [l.strip()[:110] for l in lines if '[BADHDL]' in l]
    v.check(not bad, 'every damage handler keeps a valid state (%d bad%s)' % (len(bad), ': ' + bad[0] if bad else ''))
    return v.ok, v.lines

def check_entrcam_ease(a, out):
    """21 Dec (user video: the spectate camera "jumps between two views"): a called-in fighter's warp-in turned the camera to him with a hard cut (the look-at
    moved 27 m in one camera update), and at his pose the view snapped back to the game's camera for a frame before the close-up cut in. FFA of four, the human
    KO'd at 12 s (spectate; still in the intro lines: no kill cam, he waits at the park), CPU slots fall at 22 s and 34 s (KOLIST) so their tag-ins warp in; 30 fps;
    PSPRECOMP_CAM_EYELOG logs every camera update. From each "warp-in then pose" line to its "shot over", no look-at step between two updates may exceed 12 m.
    PSPRECOMP_ENTRCAM_WARPEASE_OLD=1 (--env) fails it.
    24 Dec: a next fighter came in with the camera that had waited at the park (5000, 5000) (270 m a step); PSPRECOMP_TAGTEAM_PARKCAM_OLD=1 (--env) fails it. Whether the
    camera waits there depends on the fighters drawn: four runs at once, one of them must have moved it back."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_CAM_EYELOG=1', 'PSPRECOMP_ENTRCAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=human:12,cpu:22,enemy2:34']
    worst, n_ent, n_park, where = 0.0, 0, 0, ''
    for k, log in enumerate(fast_wait([fast_run(a, os.path.join(out, 'run%d' % k), 'ffa4', env + a.env_extra, 50, fps=30) for k in range(4)])):
        on, prev = False, None
        for l in log_lines(log):
            if 'his camera waited at the park' in l: n_park += 1; continue
            if 'warp-in then pose' in l and '[TAGTEAM] entrance' in l: on = True; n_ent += 1; prev = None; continue
            if '[ENTRCAM] shot over' in l: on = False; continue
            m = re.match(r'\[EYE\] \d+ t=([\d.]+) .* at ([-\d.]+),([-\d.]+),([-\d.]+)', l)
            if not (on and m): continue
            p = tuple(float(x) for x in m.groups()[1:])
            if prev:
                d = sum((x - y) ** 2 for x, y in zip(p, prev)) ** .5
                if d > worst: worst, where = d, 'run%d t=%s' % (k, m.group(1))
            prev = p
    if not v.check(n_ent > 0, 'a warp-in entrance happened (%d)' % n_ent):
        return v.ok, v.lines
    v.check(n_park > 0, "a next fighter's camera was brought back from the park (%d)" % n_park)
    v.check(worst <= 12.0, 'the look-at never jumps more than 12 m between two camera updates during an entrance (worst %.1f m, %s)' % (worst, where))
    return v.ok, v.lines

CHASE_FULL = 5   # the attack and dodge prompt: as far as one chase gets on 290da947 before it ends (states 7, 8)
CHASE2_OLD = 'PSPRECOMP_TAGTEAM_CHASE2_OLD=1'
CHASE2_ENV = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_HEAL=1', 'PSPRECOMP_TAGTEAM_FORCECHASE=slot1', 'PSPRECOMP_TAGTEAM_FORCECHASE_FOE=slot0', 'PSPRECOMP_TAGTEAM_FORCECHASE_NOGATE=1',
              'PSPRECOMP_TAGTEAM_FORCECHASE_AT=16,22,28,34', 'PSPRECOMP_TAGTEAM_FORCECHAIN=16.2,22.2,28.2,34.2']

CHASE7_ENV = ['PSPRECOMP_TAGTEAM_FORCECHASE_AT=16,20,24,28,32,36,40', 'PSPRECOMP_TAGTEAM_FORCECHAIN=16.2,20.2,24.2,28.2,32.2,36.2,40.2']   # online: a pair runs side by side and in full only 6-8 times in 10 (29 Dec: all four pairs missed), so seven in the same time
CHASE3_ENV = ['PSPRECOMP_TAGTEAM_FORCECHASE_AT=24,30,36', 'PSPRECOMP_TAGTEAM_FORCECHAIN=24.2,24.4,30.2,30.4,36.2,36.4']   # three pairs (3v3; its entrance scenes end near 19 s)


def chase2_runs(lines):
    """The chases of a log ([CHASE2] start / state): [{k, t0, t1 (None = still running), top (furthest state), pair (attacker, opponent)}] in start order (a reversal stays in its chase)."""
    out, cur = [], {}
    for l in lines:
        m = re.search(r'\[CHASE2\] start k=(\d) t=([\d.]+)s ctl \S+ \S+ ([0-9A-F]{8}) -> \S+ ([0-9A-F]{8})', l)
        if m:
            k, pair = int(m[1]), (m[3], m[4])
            c = cur.get(k)
            if c and c['t1'] is None and set(c['pair']) == set(pair):
                continue
            if c and c['t1'] is None: c['t1'] = float(m[2])   # (ended and the controller taken again within one frame: no state line in between)
            cur[k] = {'k': k, 't0': float(m[2]), 't1': None, 'top': 0, 'pair': pair}
            out.append(cur[k])
        m = re.search(r'\[CHASE2\] pull k=(\d) t=([\d.]+)s', l)
        if m and int(m[1]) in cur and cur[int(m[1])]['t1'] is None:
            cur[int(m[1])]['t1'] = float(m[2])
        m = re.search(r'\[CHASE2\] state k=(\d) t=([\d.]+)s (\d+) -> (\d+)', l)
        if m and int(m[1]) in cur:
            c = cur[int(m[1])]
            c['top'] = max(c['top'], int(m[4]))
            if int(m[4]) == 0 and c['t1'] is None:
                c['t1'] = float(m[2])
    return out


def chase2_overlaps(runs):
    """[(a, b, seconds both ran)] for every two chases on different controllers that ran at once."""
    out = []
    for i, a in enumerate(runs):
        for b in runs[i + 1:]:
            over = min(a['t1'] or 1e9, b['t1'] or 1e9) - max(a['t0'], b['t0'])
            if a['k'] != b['k'] and over > 0:
                out.append((a, b, over))
    return out


def moves_after(lines, x, t):
    return sum(1 for l in lines if '[HOMING]' in l and x in l and float(re.search(r't=([\d.]+)s', l).group(1)) > t)


def chase2_fights(a, out, v, mode='2v2', env=(), n=3, seconds=40, fps=(120, 30, 120), each=(), **kw):
    """n CPU fights in parallel with forced chase pairs (CHASE2_ENV); checks what must hold in every one of them. Returns [(lines, runs, overlaps)]."""
    logs = fast_wait([fast_run(a, os.path.join(out, 'run%d' % i), mode, CHASE2_ENV + list(env) + list(each[i] if each else ()) + a.env_extra, seconds, fps=fps[i % len(fps)], penv={'BT_NO_FREEZE': '1'}, **kw) for i in range(n)])
    res = []
    for i, log in enumerate(logs):
        lines = log_lines(log)
        runs = chase2_runs(lines)
        ov = chase2_overlaps(runs)
        v.note('fight %d: %d chases, %s' % (i, len(runs), ', '.join('%.1f s: %.2f s at once, states %d / %d' % (max(x['t0'], y['t0']), o, x['top'], y['top']) for x, y, o in ov) or 'never two at once'))
        res.append((lines, runs, ov))
    v.check(all(r[2] for r in res), 'two chases run at once in every fight, each on its own controller')
    bad = [l.strip()[:160] for r in res for l in r[0] if '[CHASESTEAL]' in l or 'RECOVERY' in l or 'running too long' in l]
    v.check(not bad, 'no chase start refused, no fighter left behind in a chase (%s)' % bad[:2])
    last = [max([l for l in r[0] if '[HOMING]' in l], key=lambda l: float(re.search(r't=([\d.]+)s', l)[1]), default='') for r in res]
    open_ = [c for r, l in zip(res, last) for c in r[1] if c['t1'] is None and l and float(re.search(r't=([\d.]+)s', l)[1]) > c['t0'] + 8]
    v.check(not open_, 'every chase ends (%s)' % open_[:2])
    return res


def check_chase_two(a, out):
    """(issue #227) Two pairs chase at the same time in an offline 2v2: slotC on slotH and the two extras, four times per fight, in three CPU fights (120, 30, 120 fps). Each pair must get its own
    controller, at least one pair of chases must run side by side as far as a single chase does (state 5: the attack and dodge prompt), no start is refused, nobody is left behind in a chase, and
    all four fighters keep starting moves. (A hit from outside or a break may cut a single attempt short, as in retail.) PSPRECOMP_TAGTEAM_CHASE2_OLD=1 (--env) fails it."""
    v = Verdict()
    res = chase2_fights(a, out, v)
    full = [(x, y) for r in res for x, y, o in r[2] if o >= 0.5 and min(x['top'], y['top']) >= CHASE_FULL]
    v.check(full, 'two full chases side by side (%d times)' % len(full))
    still = {}
    for lines, runs, ov in res:
        for x, y, o in ov[:1]:
            still.update({f: moves_after(lines, f, max(x['t1'] or 0, y['t1'] or 0)) for f in x['pair'] + y['pair']})
    v.check(still and all(still.values()), 'all four start moves after their first two chases (%s)' % still)
    return v.ok, v.lines


def chase2_events(what, frames, extra=None, env=(), seconds=50, **kw):
    """A check: PSPRECOMP_TAGTEAM_CHASE2_EVENT=<what> to chase 0 and to chase 1, each `frames` after both run. extra(v, lines, event) adds the event's own assertions;
    event = {t, k, own (pair), other (pair), end (when the event's chase ended), oend (the other's)}."""
    def check(a, out):
        v = Verdict()
        each = [['PSPRECOMP_TAGTEAM_CHASE2_EVENT=%s:%d:%d' % (what, k, f)] for f in frames for k in (0, 1)]
        res = chase2_fights(a, out, v, env=['PSPRECOMP_TAGTEAM_CHASECHK=1'] + list(env), n=len(each), each=each, seconds=seconds, **kw)
        for i, (lines, runs, ov) in enumerate(res):
            m = next((m for m in (re.search(r'\[CHASE2EV\] t=([\d.]+)s %s k=(\d): \S+ (\S+) -> \S+ (\S+), the other chase \S+ (\S+) -> \S+ (\S+)' % what, l) for l in lines) if m), None)
            if not v.check(m, 'fight %d: the event happened (%s)' % (i, each[i][0].split('=')[1])):
                continue
            ev = {'t': float(m[1]), 'k': int(m[2]), 'own': (m[3], m[4]), 'other': (m[5], m[6]), 'fight': i, 'runs': runs}
            at = {c['k']: c for c in runs if c['t0'] <= ev['t'] and (c['t1'] is None or c['t1'] >= ev['t'])}
            ev['end'], ev['oend'] = [(at.get(k) or {}).get('t1') for k in (ev['k'], 1 - ev['k'])]
            v.note('fight %d: %s at %.2f s on chase %d: it ends at %s, the other at %s' % (i, what, ev['t'], ev['k'], ev['end'], ev['oend']))
            v.check(all(e is not None and e - ev['t'] <= 10 for e in (ev['end'], ev['oend'])), 'fight %d: both chases are over within 10 s' % i)
            down = {x for l in lines for x in re.findall(r'\[(?:TAGKO|KO)[^\]]*\].*?([0-9A-F]{8})', l)} | ({ev['own'][1]} if what == 'ko' else set())
            mv = {f: moves_after(lines, f, max(ev['end'] or 0, ev['oend'] or 0)) for f in ev['own'] + ev['other'] if f not in down}
            v.check(mv and all(mv.values()), 'fight %d: everyone still standing starts moves afterwards (%s)' % (i, mv))
            if extra: extra(v, lines, ev)
        return v.ok, v.lines
    check.__doc__ = "(issue #227) Two chases at once, then %s in one of them (chase 0 and chase 1 in turn)." % what
    return check


def ev_only_own(v, lines, ev, within=0.3):   # the event's chase ends, the other one goes on
    v.check(ev['end'] is not None and ev['end'] - ev['t'] < within, "fight %d: the event's chase ends within %.1f s" % (ev['fight'], within))
    v.check(ev['oend'] is not None and ev['oend'] - ev['t'] > 0.3, 'fight %d: the other chase goes on' % ev['fight'])


def ev_ko(v, lines, ev):   # (a KO does not cut a chase short in retail: its own hit, or the end of its wait, ends it)
    ev_only_own(v, lines, ev, 4)


def ev_both_end(v, lines, ev):
    v.check(all(e is not None and e - ev['t'] < 0.3 for e in (ev['end'], ev['oend'])), 'fight %d: both chases end (retail ends a chase at an EX Burst)' % ev['fight'])


def ev_both_go_on(v, lines, ev):
    v.check(all(e is not None and e - ev['t'] > 0.3 for e in (ev['end'], ev['oend'])), 'fight %d: neither chase is cut short' % ev['fight'])


def ev_pull(v, lines, ev):
    new = [c for c in ev['runs'] if ev['t'] - 0.02 <= c['t0'] <= ev['t'] + 0.1 and ev['own'][0] in c['pair']]
    v.check(new and set(new[0]['pair']) & set(ev['other']), 'fight %d: the puller starts a chase with a fighter of the other one (%s)' % (ev['fight'], new[:1]))
    v.check(sum(1 for l in lines if '[CHASE2] pull' in l) >= 2, 'fight %d: both old chases ended first' % ev['fight'])
    left = moves_after(lines, ev['own'][1], ev['t'])
    first = min([float(re.search(r't=([\d.]+)s', l)[1]) for l in lines if '[HOMING]' in l and ev['own'][1] in l and float(re.search(r't=([\d.]+)s', l)[1]) > ev['t']], default=1e9)
    v.check(left and first - ev['t'] < 4, 'fight %d: the partner left behind moves soon (%.1f s)' % (ev['fight'], first - ev['t']))


def check_chase_two_third(mode, extra_env=(), third=True):
    def check(a, out):
        v = Verdict()
        logs = fast_wait([fast_run(a, os.path.join(out, 'run%d' % i), mode, [e for e in CHASE2_ENV if 'FORCECHAIN' not in e] + ['PSPRECOMP_TAGTEAM_FORCECHAIN=16.2,16.4,22.2,22.4,28.2,28.4', 'PSPRECOMP_TAGTEAM_TEST_HEAL=3'] + list(extra_env) + a.env_extra, 45, fps=f, penv={'BT_NO_FREEZE': '1'}) for i, f in enumerate((120, 30))])
        for i, log in enumerate(logs):
            lines = log_lines(log); runs = chase2_runs(lines); ov = chase2_overlaps(runs)
            v.note('fight %d: %d chases, %d overlaps' % (i, len(runs), len(ov)))
            v.check(any(o >= 0.5 for _, _, o in ov), 'fight %d: two chases run at once' % i)
            tri = max([min(x['t1'] or 1e9, y['t1'] or 1e9, z['t1'] or 1e9) - max(x['t0'], y['t0'], z['t0']) for x in runs for y in runs for z in runs if (x['k'], y['k'], z['k']) == (0, 1, 2)] or [0])
            if third: v.check(tri >= 0.3, 'fight %d: all six fighters are in a chase, three at once (%.2f s)' % (i, tri))
            v.check(not [l for l in lines if '[CHASESTEAL]' in l], 'fight %d: no chase start is refused' % i)
            v.check(not [l for l in lines if 'RECOVERY' in l or 'running too long' in l], 'fight %d: nobody left behind in a chase' % i)
        return v.ok, v.lines
    check.__doc__ = "(issue #227) Two chases at once in %s%s." % (mode, ': all six fighters in three at once, no start refused' if third else '')
    return check


check_chase_two_ko = chase2_events('ko', (20,), ev_ko)
check_chase_two_hit = chase2_events('hit', (20,), ev_only_own)
check_chase_two_exburst = chase2_events('exburst', (20,), ev_both_end, seconds=75)
check_chase_two_assist = chase2_events('assist', (20,), ev_both_go_on)
check_chase_two_break = chase2_events('break', (10,))
check_chase_two_pull = chase2_events('pull', (20,), ev_pull)
check_chase_two_tagin = chase2_events('ko', (20,), ev_ko, env=['PSPRECOMP_TAGTEAM_TEST_TAGIN=5', 'PSPRECOMP_TAGTEAM_TEST_TAGIN_CPU=1'])


def mp_chase(mode='team2', env=(), env_a=(), env_b=(), want=None, secs=45):
    """A two-copy check with two forced chases (CHASE2_ENV on both copies; A 30 fps, B 120 fps, different saves). want(v, logs) adds assertions; without it no frame may differ."""
    def check(a, out):
        v = Verdict()
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        here = os.path.dirname(os.path.abspath(__file__))
        cmd = [sys.executable, os.path.join(here, 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--net', 'lan', '--slow', 'none', '--kolist', 'none', '--lpress', 'none', '--secs', str(secs), '--min-frames', '300',
               '--hands-off', '17']   # (28 Dec: a pad's hit KO'd a 935 HP team mate at 15.5 s, before the chases at 16 s: no second pair)
        if env_b: cmd += ['--env-b', ' '.join(env_b)]
        cmd += ['--slot', str(lock[0]), '--out', out, '--env', ' '.join(CHASE2_ENV + CHASE7_ENV + ['PSPRECOMP_TAGTEAM_TEST_HEAL=3'] + list(env) + list(a.env_extra))]   # (=3: a 935 HP fighter fell to one hit before the pairs, 29 Dec)
        if env_a: cmd += ['--env-a', ' '.join(env_a)]
        r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MPD_ALLOW_RESYNC='1') if want else None)
        lock[1].close()
        logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) for c in 'AB'}
        if not logs['A']: v.note('mp_diverge: ' + r.stderr.strip()[-300:])
        for c in 'AB':
            ns = [re.match(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in logs[c]]
            ns = [(int(m[1]), int(m[2])) for m in ns if m]
            v.check(ns and ns[-1][0] >= 300, 'copy %s compared frames (%s)' % (c, ns[-1:]))
            if not want:
                v.check(ns and ns[-1][1] == 0, 'copy %s: no frame differs' % c)
            runs = chase2_runs(logs[c]); ov = chase2_overlaps(runs)
            v.note('copy %s: %d chases; %s' % (c, len(runs), ', '.join('%.1f s: %.2f s at once, states %d / %d' % (max(x['t0'], y['t0']), o, x['top'], y['top']) for x, y, o in ov)))
            v.check(sum(o >= 0.3 for _, _, o in ov) >= 1 and any(max(x['top'], y['top']) >= CHASE_FULL for x, y, _ in ov), 'copy %s: chases run side by side, and one of them in full' % c)
            bad = [l.strip()[:160] for l in logs[c] if 'RECOVERY' in l or 'running too long' in l]
            v.check(not bad, 'copy %s: nobody left behind in a chase (%s)' % (c, bad[:1]))
        if mode == 'team3':
            v.check(all(any(x['k'] == 2 for x in chase2_runs(logs[c])) for c in 'AB'), 'three chases at once on both copies')
        blk = [next((re.search(r'(0x[0-9A-F]+)-\S+ .*TAGTEAM_CHASE2', l)[1] for l in logs[c] if re.search(r'0x[0-9A-F]+-\S+ .*TAGTEAM_CHASE2', l)), None) for c in 'AB']
        v.check(blk[0] and blk[0] == blk[1], 'the second controller has the same address on both copies (%s)' % blk)
        if want: want(v, logs)
        return v.ok, v.lines
    check.__doc__ = "(issue #227) Two chases at once online: %s %s." % (mode, ' '.join(list(env) + ['A:' + e for e in env_a] + ['B:' + e for e in env_b]))
    return check


def want_chase_sig(v, logs):
    v.check(any('CHASE2EV' in l and 'perturb' in l for l in logs['A']), 'copy A changed a word of its second controller')
    hit = [l.strip()[:200] for c in 'AB' for l in logs[c] if 'chase' in l and ('differ' in l or 'mismatch' in l)]
    v.check(hit, 'the desync check names the field "chase" (%s)' % hit[:1])


def want_chase_repair(v, logs):
    """One word of the second controller differs once: one repair, then the copies agree again (the last 'so far' lines add no mismatch)."""
    v.check(any('CHASE2EV' in l and 'perturb' in l for l in logs['B']), 'copy B changed a word of its second controller')
    done = [l.strip()[:160] for c in 'AB' for l in logs[c] if re.search(r'resync from the state after frame \d+: done', l)]
    v.check(done, 'the copies were repaired (%d; %s)' % (len(done), done[:1]))
    for c in 'AB':
        ns = [(int(m[1]), int(m[2])) for m in (re.match(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in logs[c]) if m]
        v.check(len(ns) >= 3 and ns[-1][1] == ns[-2][1] and ns[-1][0] > ns[-2][0], 'copy %s: no new mismatch at the end (%s)' % (c, ns[-3:]))


def check_1v1_chase_same(a, out):
    """(issue #227) 1v1 online stays as it was: rollback_suite.py's det_force7_30 (random pads, a chase started every 8 s, a forced rollback every 7 frames), copy B with PSPRECOMP_TAGTEAM_CHASE2_OLD=1, copy A without.
    The suite run passes (no frame differs) and chases ran."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_FORCECHASE_1V1=8'] + a.env_extra), RBQA_ENV_B=CHASE2_OLD)
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'det_force7_30', '--repeats', '1', '--jobs', '1', '--out', out], capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+det_force7_30 r0.*', txt)
    v.check(m and m[1] == 'PASS', 'the suite run passes (%s)' % (m[0][:200] if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
    for c in 'AB':
        n = sum('[CHASE2] start' in l for l in log_lines(os.path.join(out, 'det_force7_30_r0', 'run_%s.log' % c)))
        v.check(n >= 1, 'copy %s: chases ran (%d)' % (c, n))
    return v.ok, v.lines


def check_mp_chase_two_prompt(a, out):
    """(issue #227) Three people in a Free-for-all, copy C's person drives an extra (mp_extra_driver's set-up), two forced chases: the two attackers' copies (B, and C on
    the extra) show their own chase's prompt, no copy shows another chase's, and no frame differs. (A is chased by someone who presses nothing: nothing to dodge, no prompt.)"""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0'] + CHASE2_ENV + list(a.env_extra))
    try:
        subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--cpus', '1',
                        '--secs', '45', '--slot', str(lock[0]), '--out', out, '--env', env], capture_output=True, text=True, timeout=900)
    except subprocess.TimeoutExpired:
        v.note('mp_menus timed out')
    lock[1].close()
    for c in 'ABC':
        lines = log_lines(os.path.join(out, 'run_%s.log' % c))
        ns = [int(m[1]) for m in (re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l) for l in lines) if m]
        v.check(ns and ns[-1] == 0, 'copy %s: no frame differs (%s)' % (c, ns[-1:]))
        v.check(any(o >= 0.3 for _, _, o in chase2_overlaps(chase2_runs(lines))), 'copy %s: two chases ran at once' % c)
        on = [(int(m[1]), m[2], int(m[3])) for m in (re.search(r'\[CHASE2\] prompt k=(\d) t=\S+ on, viewer (\S+) \S+ in chase (-?\d)', l) for l in lines) if m]
        if c != 'A': v.check(on, 'copy %s: its person saw a prompt (%d, as %s)' % (c, len(on), sorted({r for _, r, _ in on})))
        v.check(all(k == mine for k, _, mine in on), 'copy %s: only its own chase shows one (%s)' % (c, [x for x in on if x[0] != x[2]][:2]))
        if c == 'C':
            v.check(all(r.startswith('extra') for _, r, _ in on), 'copy C\'s person is on an extra')
    return v.ok, v.lines


TTRB = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1']
check_mp_chase_two_lan = mp_chase()
check_mp_chase_two_ffa = mp_chase('ffa')
check_mp_chase_two_sig = mp_chase(env_a=['PSPRECOMP_TAGTEAM_CHASE2_EVENT=perturb:1:20'], want=want_chase_sig)
check_mp_rb_chase_two = mp_chase(env=TTRB + ['PSPRECOMP_ROLLBACK_FORCE=5'])
check_mp_rb_chase_two_repair = mp_chase(env=TTRB, env_b=['PSPRECOMP_TAGTEAM_CHASE2_EVENT=perturb:1:20'], want=want_chase_repair)
check_mp_rb_chase_three = mp_chase('team3', env=TTRB + ['PSPRECOMP_ROLLBACK_FORCE=5'] + CHASE3_ENV, secs=50)
check_mp_rb_chase_two_ffa = mp_chase('ffa', env=TTRB + ['PSPRECOMP_ROLLBACK_FORCE=5'])


def check_chase_two_slow(a, out, mode='2v2', env=()):
    """(issue #227) Slow motion with two chases at once (sp_chase_two's fights, at 30, 120 and 1000 fps; [CHSTEP] rows): every chaser's step is the one its own chase's
    retail code asked for ([CHASE2] rate; rows within 0.12 s of a change are left out), nobody outside a chase is slowed, one chase's end does not lift the other's slow motion, the effects' own step (2.0)
    stays until the last chase ends, and there is never more than one prompt. PSPRECOMP_TAGTEAM_CHASE2_OLD=1 (--env) fails it."""
    v = Verdict()
    fps = (30, 120, 1000)
    res = chase2_fights(a, out, v, mode, env=['PSPRECOMP_TAGTEAM_CHASESTEPLOG=1'] + list(env), fps=fps)
    rx = re.compile(r'\[CHSTEP\] t=([\d.]+)s (\w+) (\S+) chase \S+\s+step ([\d.]+) \(game ([\d.]+)\) clk ([\d.]+) ch1 ([\d.]+) state (\d+) .* k=(-?\d) G ([\d.]+) other ([\d.]+) fx (-?[\d.]+) prompts (\d)')
    tot = {'in': 0, 'two': 0, 'out': 0, 'kept': 0, 'last': 0}
    wrong, slowed, fxoff, prompts = [], [], [], 0
    for (lines, runs, ov), f in zip(res, fps):
        change, rate = {}, {0: 2.0, 1: 2.0, 2: 2.0}
        for l in lines:
            m = re.search(r'\[CHASE2\] (?:state|start) k=(\d) t=([\d.]+)s', l)
            if m:
                change[int(m[1])] = float(m[2])
            m = re.search(r'\[CHASE2\] rate k=(\d) t=([\d.]+)s \S+ -> ([\d.]+)', l)
            if m:
                change[int(m[1])], rate[int(m[1])] = float(m[2]), float(m[3])
            m = rx.search(l)
            if not m:
                continue
            t, step, clk, ch1, k, other, fx = float(m[1]), float(m[4]), float(m[6]), float(m[7]), int(m[9]), float(m[11]), float(m[12])
            prompts = max(prompts, int(m[13]))
            both = any(max(x['t0'], y['t0']) < t < min(x['t1'] or 1e9, y['t1'] or 1e9) for x, y, _ in ov)
            if fx != 2.0 and both:
                fxoff.append(l.strip()[:120])
            if any(abs(t - c) < 0.12 for c in change.values()) or clk == 0 or other < 1.99 or (ch1 > 1.99 and float(m[10]) < 1.99):   # (a hit pause: everybody's step)
                continue
            # what the step should be over the global step the row was made from (the global step carries the slower chase's rate)
            want = (rate[k] if k >= 0 else 2.0) / min(rate.values())
            G = float(m[10])
            ok_ = G > 0 and abs(step / (G * clk) / want - 1) < 0.02 and abs(G / min(rate.values()) - 1) < 0.02
            tot['in' if k >= 0 else 'out'] += 1
            tot['two'] += both and k >= 0
            tot['last'] += k == 2 and rate[2] < 1.0 and rate[0] > 1.99 and rate[1] > 1.99
            tot['kept'] += k >= 0 and ch1 < 1.0 and any(c['t1'] and c['k'] != k and c['t1'] < t < c['t1'] + 1 for c in runs)
            if not ok_:
                (wrong if k >= 0 else slowed).append('%d fps: %s' % (f, l.strip()[:200]))
    v.note('rows %s' % tot)
    v.check(tot['two'] >= 100 and tot['out'] >= 20, 'enough rows while two chases ran')
    v.check(len(wrong) <= tot['in'] * 0.002, "each chaser's step is its own chase's (%d of %d wrong; %s)" % (len(wrong), tot['in'], wrong[:2]))
    v.check(len(slowed) <= tot['out'] * 0.002, 'nobody outside is slowed (%d of %d; %s)' % (len(slowed), tot['out'], slowed[:2]))
    v.check(tot['kept'] > 0, 'the first end does not lift the second slow motion (%d slow rows within 1 s of the other end)' % tot['kept'])
    if mode == '3v3':
        v.check(tot['last'] >= 20, 'the third chase was slow on its own (%d rows)' % tot['last'])
    v.check(not fxoff, 'the effects keep their own step while a chase runs (%d rows; %s)' % (len(fxoff), fxoff[:1]))
    v.check(prompts <= 1, 'never two prompts at once (%d)' % prompts)
    return v.ok, v.lines


def check_chase_two_everyone(a, out):
    """(issue #227) "Chase slow: Everyone (retail)" (CHASESLOW=1) with two chases at once: every fighter, in a chase or not, steps at the slower of the two chases' speeds."""
    v = Verdict()
    res = chase2_fights(a, out, v, env=['PSPRECOMP_TAGTEAM_CHASESTEPLOG=1', 'PSPRECOMP_TAGTEAM_CHASESLOW=1'], n=2)
    n, slow, wrong = 0, 0, []
    for lines, runs, ov in res:
        change = {0: -9, 1: -9}
        for l in lines:
            m = re.search(r'\[CHASE2\] (?:state|start|rate) k=(\d) t=([\d.]+)s', l)
            if m: change[int(m[1])] = float(m[2])
            m = re.search(r'\[CHSTEP\] t=([\d.]+)s (\w+) (\S+) chase \S+\s+step ([\d.]+) \(game [\d.]+\) clk ([\d.]+) .* G ([\d.]+) ', l)
            if not m: continue
            t, step, clk, G = float(m[1]), float(m[4]), float(m[5]), float(m[6])
            if clk == 0 or G == 0 or any(abs(t - c) < 0.12 for c in change.values()) or not any(max(x['t0'], y['t0']) < t < min(x['t1'] or 1e9, y['t1'] or 1e9) for x, y, _ in ov): continue
            n += 1; slow += G < 1
            if abs(step / (G * clk) - 1) > 0.02: wrong.append(l.strip()[:200])
    v.check(n >= 100 and slow >= 20, 'enough rows while two chases ran (%d, %d of them in slow motion)' % (n, slow))
    v.check(len(wrong) <= n * 0.002, 'every fighter steps at the battle\'s one speed (%d of %d wrong; %s)' % (len(wrong), n, wrong[:2]))
    return v.ok, v.lines


def check_chase_two_cam(a, out):
    """(issue #227) The camera with two chases at once: the human in the first chase, in the second one, and (3v3) outside both ([CHASE2CAM] rows). The view is always the human's own fighter's camera
    controller; in a chase it is in that chase's shot (+281 on) and the camera's foe word never names a fighter of the other chase; outside both it stays the normal camera."""
    v = Verdict()
    base = [e for e in CHASE2_ENV if 'FORCECHASE=' not in e and 'FORCECHASE_FOE=' not in e]
    ex = ['PSPRECOMP_TAGTEAM_FORCECHASE=enemy2', 'PSPRECOMP_TAGTEAM_FORCECHASE_FOE=own2']
    late = [e.replace('AT=16,22,28,34', 'AT=24,30,36').replace('FORCECHAIN=16.2,22.2,28.2,34.2', 'FORCECHAIN=24.2,30.2,36.2') for e in base]   # (3v3: the entrance scenes last until ~19 s)
    cases = [('first', '2v2', CHASE2_ENV), ('second', '2v2', base + ex), ('outside', '3v3', late + ex + ['PSPRECOMP_TAGTEAM_FORCECHAIN_NOHUMAN=1'])]
    logs = fast_wait([fast_run(a, os.path.join(out, c), m, env + a.env_extra, 40, fps=30, penv={'BT_NO_FREEZE': '1'}) for c, m, env in cases])
    rx = re.compile(r'\[CHASE2CAM\] t=([\d.]+)s viewer (\w+) (\w+) k=(-?\d) partner (\w+) shown (\w+) foe (\w+) mode (\d+) flag (\d+) running (\d)')
    for (c, m, env), log in zip(cases, logs):
        lines = log_lines(log)
        ov = chase2_overlaps(chase2_runs(lines))
        rows = [r for r in map(rx.search, lines) if r and int(r[10]) == 3]
        want = {'first': '0', 'second': '1', 'outside': '-1'}[c]
        mine = [r for r in rows if r[4] == want]
        v.note('%s: %d overlaps, %d rows with both running, %d with the human there, modes %s' % (c, len(ov), len(rows), len(mine), sorted(set(r[8] for r in mine))))
        if not v.check(mine, 'the human is %s while two chases run' % {'first': 'in the first chase', 'second': 'in the second chase', 'outside': 'outside both'}[c]):
            continue
        v.check(all(r[6] == r[3] for r in rows), "%s: the view is always the human's own camera" % c)
        if want != '-1':
            v.check(any(r[9] == '1' for r in mine), '%s: it is in the chase shot' % c)
            v.check(all(r[7] in ('00000000', r[5]) for r in mine), "%s: the camera's foe is never a fighter of the other chase (%s)" % (c, [r[0][:150] for r in mine if r[7] not in ('00000000', r[5])][:1]))
        else:
            v.check(all(r[9] == '0' for r in mine), '%s: the normal camera (%s)' % (c, [r[0][:150] for r in mine if r[9] != '0'][:1]))
    return v.ok, v.lines


def check_chase_two_watch(a, out):
    """(issue #227) Six-player Free-for-all, the human out for good at 14 s: while the fighter he watches is in one of two chases, he sees that fighter's own chase shot (his camera slot), else the follow
    view ([SPECCHASE] rows). PSPRECOMP_TAGTEAM_SPECCHASE_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_HEAL=1', 'PSPRECOMP_TAGTEAM_FFA=6', 'PSPRECOMP_TAGTEAM_KOLIST=human:14', 'PSPRECOMP_TAGTEAM_FORCECHASE=cpu', 'PSPRECOMP_TAGTEAM_FORCECHASE_FOE=own2',
           'PSPRECOMP_TAGTEAM_FORCECHASE_NOGATE=1', 'PSPRECOMP_TAGTEAM_FORCECHASE_AT=24,29,34', 'PSPRECOMP_TAGTEAM_FORCECHAIN=24.2,29.2,34.2']
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '3v3', env + a.env_extra, 42, fps=30, penv={'BT_NO_FREEZE': '1'})])[0])
    rx = re.compile(r'\[SPECCHASE\] t=([\d.]+)s watching (\w+) \w+ in chase (-?\d), camera slot (-?\d): eye ([-\d.]+),([-\d.]+),([-\d.]+) at \S+ he is at ([-\d.]+),([-\d.]+),([-\d.]+)')
    rows = [r for r in map(rx.search, lines) if r]
    chase = [r for r in rows if r[3] != '-1']
    v.check(chase2_overlaps(chase2_runs(lines)), 'two chases ran at once')
    if not v.check(len(chase) >= 5, 'the watched fighter was in a chase (%d rows)' % len(chase)):
        return v.ok, v.lines
    v.check(all(r[4] != '-1' for r in chase if r[2] == 'slotC'), "in a chase: the view is his own camera slot (%s)" % sorted(set(r[4] for r in chase)))
    far = [r[0][:200] for r in chase if sum((float(r[5 + i]) - float(r[8 + i])) ** 2 for i in range(3)) > 15 ** 2]
    v.check(len(far) * 10 <= len(chase), 'the shot stays with him (%d of %d rows more than 15 m away: %s)' % (len(far), len(chase), far[:1]))
    v.check(all(r[4] == '-1' for r in rows if r[3] == '-1'), 'outside a chase: the follow view')
    return v.ok, v.lines


def check_swap_tracks(a, out):
    """(found by issue #227's KO check) A KO'd fighter and a team mate of the same character exchange their blocks. The model starts at a 64-byte boundary, so its offset can differ between the two
    blocks; the pointers to shared motion data then stayed behind while the rest moved: every motion played another motion's tracks, and a matrix number used as a pointer hung the game.
    3v3, the human knocked out at 15 s, four copies (the offsets depend on the heap). After every swap both fighters' motions must point at the same tracks, and the fight goes on.
    PSPRECOMP_TAGTEAM_SWAPSHIFT_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=human:15', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1']
    logs = fast_wait([fast_run(a, os.path.join(out, 'run%d' % i), '3v3', env + ['PSPRECOMP_TEST_PAD=' + 'x' * (200 * i)] + a.env_extra, 26, fps=30, penv={'BT_NO_FREEZE': '1'}) for i in range(4)])
    apart = 0
    for i, log in enumerate(logs):
        lines = log_lines(log)
        sw = [tuple(map(int, m.groups())) for m in (re.search(r'swap: model layouts (-?\d+) bytes apart, (\d+) of (\d+) motions', l) for l in lines) if m]
        if not v.check(sw, 'run %d: the knocked-out human was swapped with a team mate' % i):
            continue
        apart += sum(1 for d, _, _ in sw if d)
        v.check(all(n and not bad for _, bad, n in sw), 'run %d: both fighters keep the right motion tracks (layouts %s bytes apart, wrong: %s)' % (i, [d for d, _, _ in sw], ['%d/%d' % (b, n) for _, b, n in sw]))
        t = max([float(m[1]) for m in (re.search(r' t=([\d.]+)s', l) for l in lines) if m] or [0])
        v.check(t > 22, 'run %d: the fight goes on after the swap (last line at %.1f s)' % (i, t))
    v.check(apart, 'at least one swap had layouts apart (%d; none = not covered, run again)' % apart)
    return v.ok, v.lines


def check_chase_steal(a, out):
    """(14 Dec, desktop offline 2v2, user: "looks like chases are broken") retail has one chase controller; a second pair's chase start 0.3 s into the human's chase took it
    over and the human's chase was cut off. 2v2, CPUs fighting (BT_NO_FREEZE=1): FORCECHASE slotC on slotH at 10 s, FORCECHAIN = the two extras start a chase at 10.4 s.
    The second start must be refused ([CHASESTEAL]), the first pair must not be recovered out of its chase ("RECOVERY ... with another chase running"), its chase ends on
    its own, and both extras keep starting moves afterwards. Since issue #227 this is the PSPRECOMP_TAGTEAM_CHASE2_OLD=1 behaviour, which the check sets (sp_chase_two: the new one). PSPRECOMP_TAGTEAM_CHASESTEAL_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_FORCECHASE=slot1', 'PSPRECOMP_TAGTEAM_FORCECHASE_FOE=slot0', 'PSPRECOMP_TAGTEAM_FORCECHASE_NOGATE=1',
           'PSPRECOMP_TAGTEAM_FORCECHASE_AT=10', 'PSPRECOMP_TAGTEAM_FORCECHAIN=10.4', CHASE2_OLD]
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', env + a.env_extra, 30, fps=120, penv={'BT_NO_FREEZE': '1'})])[0])
    chain = [l for l in lines if '[FORCECHAIN]' in l]
    if not v.check(bool(chain), 'the second chase start was attempted while the first ran ([FORCECHAIN])'):
        return v.ok, v.lines
    m = re.search(r'chained chase (\S+) ([0-9A-F]{8}) -> (\S+) ([0-9A-F]{8})', chain[0]); xa, xb = m.group(2), m.group(4)
    steal = [l for l in lines if '[CHASESTEAL]' in l and 'refused' in l]
    rec = [l for l in lines if 'RECOVERY' in l and 'with another chase running' in l]
    v.note((steal[0].strip() if steal else 'no [CHASESTEAL]') + ' | ' + ('%d recoveries' % len(rec)))
    v.check(bool(steal), 'the second pair\'s chase start is refused')
    v.check(not rec, 'the first pair is not pulled out of its chase (%d "RECOVERY ... another chase running")' % len(rec))
    t_chain = float(re.search(r't=([\d.]+)s', chain[0]).group(1))
    over = [l for l in lines if '[CHASEDBG]' in l and 'chase over' in l and float(re.search(r't=([\d.]+)s', l).group(1)) > t_chain]
    v.check(bool(over), 'the first chase ends on its own after the refused start')
    mv = lambda x: sum(1 for l in lines if '[HOMING]' in l and x in l and float(re.search(r't=([\d.]+)s', l).group(1)) > t_chain + 1)
    v.note('moves after the refused start: %s %d, %s %d' % (xa, mv(xa), xb, mv(xb)))
    v.check(mv(xa) > 0 and mv(xb) > 0, 'both fighters of the refused start keep starting moves')
    return v.ok, v.lines


def check_chase_real(a, out):
    """(13 Dec, user: "the Chase slow: Chasers only option does not work. everyone is still slowed. this used to work awhile ago") FFA single player at 120 fps (the desktop):
    spectate.cpp's chase-start hook (4 Dec) was registered after tagteam.cpp's and replaced it, so tag team never saw a real chase start and nobody outside a chase kept the normal step.
    Every chase start ([CHASEDBG] START) must reach tag team ([CHASE] start), and fighters outside the chase keep a normal step while the slow motion runs ([CHSTEP] out rows with ch1 < 1, step >= 1).
    The chases start at fixed times through the game's own start function, so through both hooks (28 Dec: waiting for one the CPUs chose had none in 300 s; before, 2 in 120 s).
    PSPRECOMP_SPECTATE_CHASEHOOK_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_CHASESTEPLOG=1', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_FORCECHASE=slot1',
                      'PSPRECOMP_TAGTEAM_FORCECHASE_FOE=slot0', 'PSPRECOMP_TAGTEAM_FORCECHASE_HOOKED=1', 'PSPRECOMP_TAGTEAM_FORCECHASE_AT=8,18,28'] + a.env_extra, 40, fps=120, penv={'BT_NO_FREEZE': '1'})])[0])
    starts = [l for l in lines if re.search(r'\[CHASEDBG\] t=[\d.]+s START', l)]
    if not v.check(bool(starts), 'chases were started ([CHASEDBG] START, %d)' % len(starts)):
        return v.ok, v.lines
    tt = [l for l in lines if re.search(r'^\[CHASE\] t=[\d.]+s start:', l)]
    v.check(len(tt) >= len(starts), 'every chase start reaches tag team\'s hook (%d [CHASE] start lines for %d chases)' % (len(tt), len(starts)))
    rx = re.compile(r'\[CHSTEP\] t=[\d.]+s (\w+) \S+ chase (IN|out)\s+step ([\d.]+) \(game ([\d.]+)\) clk [\d.]+ ch1 ([\d.]+).* other ([\d.]+)')
    rows = [m for m in (rx.search(l) for l in lines) if m]
    out_slow = [m for m in rows if m[2] == 'out' and float(m[5]) < 1.0]
    bad = [m for m in out_slow if float(m[3]) < min(1.0, float(m[6])) - 0.001]   # (other: the step without any chase; a hit stop or a slow motion of the fighters' own is not the chase's)
    v.note('%d [CHSTEP] rows, %d of fighters outside the chase during its slow motion, %d of them slowed' % (len(rows), len(out_slow), len(bad)))
    v.check(len(out_slow) >= 20, 'fighters outside the chase were seen during its slow motion (%d rows, want >= 20)' % len(out_slow))
    # (a few rows at the chase's hit states 4 / 5 / 7 stay slow: another slow-motion channel (the hit stop of the chase's blow) is down too; 178 of 7444 rows in the first run)
    v.check(len(bad) <= 0.05 * max(1, len(out_slow)), 'fighters outside the chase keep the normal step (%d of %d rows slowed, at most 5 %%: the chase hit\'s own hit stop)' % (len(bad), len(out_slow)))
    return v.ok, v.lines


def check_ffa_burst_wait(a, out):
    """26 Dec (user, headset: "someone did a ex burst and I have the wrong camera"): FFA, the human is out and waits for his tag-in while two others are in an EX Burst that holds
    everyone. The camera that follows the watched fighter steps back for the burst's own camera and returns after it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_KOLIST=human:8', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_EXBAT=x0:18:x1', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_EXBCAMLOG=1'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 45)])[0])
    burst = next((i for i, l in enumerate(lines) if l.startswith('[EXBAT]') and 'running=1' in l), None)
    shown = [i for i, l in enumerate(lines) if l.startswith('[EXBCAM]')]
    if not v.check(burst is not None and shown and any('[SPECTATE]' in l and 'watching' in l for l in lines[:burst]), 'a burst of two others ran while the human was watching'):
        return v.ok, v.lines
    following, wrong = False, 0
    for i, l in enumerate(lines[:shown[-1] + 1]):
        if '[TTLOCK] view: chase camera' in l:
            following = 'camera on' in l
        elif i in shown[1:]:
            wrong += following
    v.check(wrong == 0, "the burst's camera is shown, not the watched fighter's (%d of %d samples wrong)" % (wrong, len(shown) - 1))
    return v.ok, v.lines


def check_ffa_stagebrv(a, out):
    """26 Dec (user, headset: "stage brv got stuck at 9999 at one point but when I broke someone it didnt give me 9999"): FFA of six. The number between the HP bars is the pool a break pays:
    a break kept off the big panels must not leave the old number standing under the refill. PSPRECOMP_TAGTEAM_STAGEBRV_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TAGTEAM_FFA=6', 'PSPRECOMP_TAGTEAM_LOG=1'] + a.env_extra, 150, fps=240)])[0])
    kept, run, worst, n = False, 0, 0, 0   # samples (one a second) in a row with the wrong number, after a break kept off a big panel
    for l in lines:
        kept = kept or ('[HUDBREAK]' in l and 'dropped' in l)
        m = re.search(r'\[STAGEBRV\] .* shown (-?\d+) pool (-?\d+)', l)
        if m and kept:
            n += 1; run = run + 1 if m.group(1) != m.group(2) else 0; worst = max(worst, run)
    if v.check(n > 5, 'a break was kept off a big panel, %d samples after it' % n):
        v.check(worst < 4, 'the number shown goes back to the pool (wrong for at most %d samples in a row)' % worst)
    return v.ok, v.lines


def check_ffa_ko_hud(a, out):
    """F15 (13 Dec): FFA single player, the human is KO'd by a real lethal hit (TEST_KILLHUMAN: 50 HP through the damage word, the others at 9000 BRV). Under the kill camera's slow motion
    the red damage ghost of his HP bar drains at the normal pace (it stood at the old HP for the whole kill camera: user "the hud not have the hp bar all the way down"), and the
    killer's BRV panel loses the lethal hit's spend at once instead of the [PANELFIX] reconcile 2.5 s later; a big panel switching fighter starts no red ghost. Reads the
    PSPRECOMP_TAGTEAM_KOHUDDBG trace. PSPRECOMP_TAGTEAM_KOHUD_OLD=1 or PSPRECOMP_TAGTEAM_PANELSWITCH_GHOST_OLD=1 (--env) makes it fail."""
    v = Verdict()
    secs = 44
    for attempt in (1, 2):
        d = os.path.join(out, 'run%d' % attempt)
        lines = log_lines(fast_wait([fast_run(a, d, 'ffa4', ['PSPRECOMP_TAGTEAM_TEST_KILLHUMAN=3', 'PSPRECOMP_TAGTEAM_KOHUDDBG=1'] + a.env_extra, secs)])[0])
        ko, kl = first_t(lines, r'\[KOEVT\] t=([\d.]+)s LETHAL HP hit: victim slotH ')
        if ko is not None:
            break
        v.note('attempt %d: no lethal hit on the human within %d s (the foes are CPUs: timing varies); %s' % (attempt, secs, 'retrying with more time' if attempt == 1 else 'giving up'))
        secs = int(secs * 1.6)
    if not v.check(ko is not None, 'the human was KO\'d by a lethal hit ([KOEVT] LETHAL HP hit: victim slotH)'):
        return v.ok, v.lines
    m = re.search(r' by (\S+) ([0-9A-F]{8}) ', kl)
    killer = '%s %s' % (m.group(1), m.group(2)) if m else '?'
    # the side 0 panel's ghost (w: +0x1C on, +0x24 HP shown, +0x28 timer) in the trace that follows this hit (+N = age units after it)
    i0 = lines.index(kl)
    ghost = []
    for l in lines[i0:]:
        if l.startswith('[KOEVT]') and l is not kl and 'LETHAL' in l:
            break
        mm = re.match(r'\[KOHUDBAR\] \+(\d+) \| side 0 hp (-?\d+).*? w:((?: [0-9A-F]{8}){13})', l)
        if mm:
            w = mm.group(3).split()
            ghost.append((int(mm.group(1)), w[7] == '00000001'))
    off = [n for n, on in ghost if not on and n > 0]
    slow = any(re.search(r'\[KOHUDDBG\] \+\d+ .*slow 0\.0[0-9]', l) for l in lines[i0:i0 + 4000])
    v.note('kill camera slow motion seen: %s; side 0 ghost samples %d, first off at +%s' % (slow, len(ghost), off[0] if off else '-'))
    v.check(len(ghost) >= 5 and any(on for _, on in ghost[:3]), 'the human\'s HP bar shows a damage ghost right after the hit (%d samples)' % len(ghost))
    v.check(bool(off) and off[0] <= 90, 'the ghost has drained within 90 age units of the hit, under the slow motion (first off at +%s; the old HUD kept it for the whole kill camera, ~300+)' % (off[0] if off else 'never'))
    late = [l for l in lines if re.search(r'\[PANELFIX\] t=([\d.]+)s side \d \(' + re.escape(killer) + r'\)', l) and ko <= float(re.search(r't=([\d.]+)s', l).group(1)) <= ko + 4.0]
    fixed = [l for l in lines if re.search(r'\[KOPANEL\] t=([\d.]+)s side \d \(' + re.escape(killer) + r'\)', l) and ko <= float(re.search(r't=([\d.]+)s', l).group(1)) <= ko + 1.0]
    v.note('killer %s: %d [KOPANEL] within 1 s, %d [PANELFIX] within 4 s' % (killer, len(fixed), len(late)))
    v.check(not late, 'the killer\'s BRV panel does not wait for the 2.5 s [PANELFIX] reconcile after his lethal hit (%d fixes)' % len(late))
    # A big panel changing fighter starts no damage ghost.
    hits = set()
    for l in lines:
        mh = re.match(r'\[HPDMG\] t=[\d.]+s .*\(HP (\d+) -> (\d+) of', l)
        if mh:
            hits.add((int(mh.group(1)), int(mh.group(2))))
    sw = []
    for l in lines:
        mg = re.match(r'\[GHOSTSTART\] t=[\d.]+s side \d from HP (\d+) to (-?\d+) after a switch', l)
        if mg and (int(mg.group(1)), max(0, int(mg.group(2)))) not in hits:   # (a real hit landing just after the switch is a real ghost)
            sw.append(l)
    v.note('%d panel switches reset ([PANELGHOST]), %d ghosts started right after a switch' % (len([l for l in lines if l.startswith('[PANELGHOST]')]), len(sw)))
    v.check(not sw, 'no red damage ghost starts when a big panel switches fighter (%s)' % (sw[0].strip() if sw else 'none'))
    return v.ok, v.lines


def check_ffa_tagin(a, out):
    """FFA single player, the human's own tag-in: sped up only when nobody else on the stage has anyone to fight (case A: the two other CPUs out for good), the normal 20 s delay while
    others fight each other (case B). KOLIST puts the human's HP at 0 (fall + tag-in booking at a known second)."""
    v = Verdict()
    pa = fast_run(a, os.path.join(out, 'A_nobody_left'), 'ffa4', ['PSPRECOMP_TAGTEAM_TEST_FFANOTAG=1', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:5,extra1:7,human:13'] + a.env_extra, 28)
    pb = fast_run(a, os.path.join(out, 'B_others_fight'), 'ffa4', ['PSPRECOMP_TAGTEAM_KOLIST=human:12'] + a.env_extra, 38)
    la, lb = fast_wait([pa, pb])
    for tag, log, want in (('A (the others are out for good: nobody left to fight the enemy)', la, 'fast'), ('B (three CPUs still fight each other)', lb, 'normal')):
        lines = log_lines(log)
        fell, _ = first_t(lines, r'\[FFA\] t=([\d.]+)s slot 0 \(P1\) fell')
        cin, _ = first_t(lines, r'\[TAGTEAM\] t=([\d.]+)s slot call-in: ', fell if fell else 0)
        gap = cin - fell if fell is not None and cin is not None else None
        sped = any('nobody left on the stage fights on' in l for l in lines)
        v.note('case %s: fell %s, call-in %s, gap %s, speed-up line %s' % (tag, fell, cin, '%.1f s' % gap if gap is not None else '-', sped))
        if want == 'fast':
            v.check(gap is not None and gap <= 8.0 and sped, 'A: the human\'s tag-in comes in fast (<= 8 s after the fall, [FFA] "nobody left on the stage fights on")')
        else:
            v.check(gap is not None and 18.0 <= gap <= 22.0 and not sped, 'B: the normal 20 s call-in delay while others fight (gap %s, no speed-up line)' % ('%.1f s' % gap if gap is not None else '-'))
        watch, _ = first_t(lines, r'\[SPECTATE\] t=([\d.]+)s watching', fell if fell else 0)
        v.check(fell is not None and watch is not None and watch - fell <= 4.5 and (cin is None or watch <= cin + 0.1), '%s: spectating while waiting for the tag-in' % tag[0])
    return v.ok, v.lines


def check_sp_brkstop_dead(a, out):
    """Three FFA single player fights at once, ~45 s (whether and when an extra is broken is the CPUs' play): from 8 s the extras' BRV is held at 1 and the first extra caught in its break hit stop is KO'd inside it (test aid TEST_BRKKO, like the RP6 13 Dec FFA where Kain's Jump broke and then KO'd Kuja).
    The break's state 1 switches the camera manager off (*0x08B3D6B8 +0x8BC = 0) and darkens the stage; its state 3 undoes it. Without the fix (PSPRECOMP_TAGTEAM_BRKSTOP_DEAD_OLD=1)
    a KO'd extra's damage handler was no longer stepped, so the manager stayed off: every camera frozen for the rest of the battle, the sky dark."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_TEST_BRKKO=1'] + a.env_extra
    logs = [log_lines(l) for l in fast_wait([fast_run(a, os.path.join(out, 'run%d' % k), 'ffa4', env, 45) for k in range(3)])]
    lines = next((ls for ls in logs if any('[BRKKO]' in l and 'camera manager on' in l for l in ls)), logs[0])
    ko, _ = first_t(lines, r'\[BRKKO\] t=([\d.]+)s test: extra')
    v.check(ko is not None, 'an extra was KO\'d inside its break hit stop (%s)' % ('at %.1f s' % ko if ko is not None else 'no break seen'))
    on = [l for l in lines if '[BRKKO]' in l and 'camera manager on' in l]
    v.note(on[0].strip() if on else 'no 2 s report')
    v.check(bool(on) and on[0].rstrip().endswith('camera manager on 1'), 'the camera manager is back on 2 s after the KO (+0x8BC == 1)')
    v.check(any('[BRKSTOP]' in l for l in lines), 'the KO\'d extra\'s break hit stop was ended ([BRKSTOP])')
    return v.ok, v.lines


def check_sp_brkword_ko(a, out):
    """27 Dec (user, online FFA on the desktop: "I broke firion and killed him and now break is stuck on my hud for enemy"): the broken fighter was KO'd while the BREAK burst was up on the
    lock-on panel; the panel moved to another fighter, and the word's end belongs to the KO'd one, who is on no panel. Three single player FFAs at once: the human is locked on his own-side
    extra (TESTLOCKSAME), the extras' BRV is 1 from 8 s, the broken one on the panel is KO'd with the word up (TEST_BRKKO=2). The word must go down within 3 s (the KO's own slow motion included).
    PSPRECOMP_TAGTEAM_PANELBREAK_STUCK_OLD=1 fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TESTLOCKOTHER=7', 'PSPRECOMP_TAGTEAM_TESTLOCKSAME=1', 'PSPRECOMP_TAGTEAM_TEST_BRKKO=2'] + a.env_extra
    logs = [log_lines(l) for l in fast_wait([fast_run(a, os.path.join(out, 'run%d' % k), 'ffa4', env, 60) for k in range(3)])]
    seen = 0
    for k, ls in enumerate(logs):
        i = next((i for i, l in enumerate(ls) if '[BRKKO]' in l and 'BREAK word up on panel' in l), None)
        if i is None: continue
        seen += 1
        t0 = float(re.search(r't=([\d.]+)s', ls[i]).group(1)); side = ls[i].rstrip()[-1]
        down = None; anim = None; last = t0
        for l in ls[i:]:
            m = re.search(r'\bt=([\d.]+)s', l)
            if m and float(m.group(1)) >= last: last = float(m.group(1))
            m = re.search(r'\[BRKWORD\] t=([\d.]+)s side (\d): element \w+ animation (-?\d+) -> (-?\d+)', l)
            if m and m.group(2) == side:
                anim = m.group(4)
                if anim in ('9', '10') and down is None: down = float(m.group(1)) - t0
        if down is None and last - t0 < 3: seen -= 1; v.note('run %d: ended %.1f s after the KO, not judged' % (k, last - t0)); continue
        v.check(down is not None and down < 3.0, 'run %d: the BREAK word of the KO\'d fighter went off panel %s (%s; last animation %s, watched %.0f s)' % (k, side, 'after %.1f s' % down if down is not None else 'never', anim, last - t0))
    v.check(seen > 0, 'a broken fighter was KO\'d with the word up (%d of 3 runs)' % seen)
    return v.ok, v.lines


EXBSINK_SCRIPT = ''.join('%d tap 0x8000 120\n' % t for t in range(500, 80000, 450)) + '80000 quit\n'   # (Square all the time: the human is in an attack when a burst begins)


def check_sp_exb_outsider_floor(a, out):
    """16 Dec (device test, RP6: Jecht "stuck in the floor" after Feral Chaos' burst on the human): a fighter outside the burst that was in an attack when
    it began is not parked; its move plays on, it lands on the burst space's floor (y -1.16 on the RP6's stage, under the stage's floor) and the end restore
    skipped it (not sunk, not held, not in the burst): it stood in the floor. 2v2 single player (Kain + CPU partner vs CPU + Feral Chaos as the 2nd enemy),
    Feral Chaos (x0) bursts the human's partner (x1) at 22, 42, 62 s (EXBAT) while the human attacks (Square every 0.45 s). The battlefield is cut
    short as it was then (PSPRECOMP_TAGTEAM_REGNUM_OLD=1, ~3.3 s): with the full 20 s battlefield the burst's park catches every outsider before the end. Passes when no fighter stands more than
    0.5 m under the stage's floor at its spot (or under the stage with no floor below it) at the end's +1 s / +3 s / +6 s reports ([EXBAFTER] ... floor).
    PSPRECOMP_TAGTEAM_EXBSINK_OLD=1 fails it."""
    v = Verdict()
    sc = os.path.join(out, 'exbsink_script.txt'); os.makedirs(out, exist_ok=True)
    with open(sc, 'w') as fh: fh.write(EXBSINK_SCRIPT)
    env = ['PSPRECOMP_TAGTEAM_EXBAT=x0:22:x1,x0:42:x1,x0:62:x1', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_REGNUM_OLD=1'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', env, 85, player='kain', script=sc, extra=('--enemy2', '32', '--stage', '12'))])[0])
    bad = []; n = 0
    for l in lines:
        m = re.search(r'\[EXBAFTER\] t=\S+ \+([136])s (\S+) ([0-9A-F]{8}) .* pos \((-?[\d.]+),(-?[\d.]+),(-?[\d.]+)\) pad \d floor (-?[\d.]+|nan)', l)
        if not m: continue
        n += 1; y, fl = float(m.group(5)), float(m.group(7))
        if (fl < -50 and y < -1.0) or (fl >= -50 and y < fl - 0.5): bad.append('%s +%ss y %.1f (floor %s)' % (m.group(2), m.group(1), y, '%.1f' % fl if fl >= -50 else 'none: under the stage'))
    bursts = sum(1 for l in lines if 'EX Burst START' in l)
    v.check(bursts >= 2, 'Feral Chaos burst the partner (%d bursts)' % bursts)
    v.check(n > 0 and not bad, 'no fighter stands under the stage floor after a burst (%d reports%s)' % (n, ': ' + '; '.join(bad[:4]) if bad else ''))
    return v.ok, v.lines


def check_sp_exb_field_view(a, out):
    """21 Dec evening (user, full FFA: a CPU Feral Chaos' EX Burst on a CPU, "everyone else's screen went crazy": white world, HUD only, ~30 s; then "the camera should only
    follow both fighters for the few secs of animation to start the timer, after that it should go back to their normal camera ... again for the Nexus Ultimus part"):
    in Regnum Dei's battlefield the fighters outside it stood parked under the stage and their screens showed their own (parked) camera. 2v2 single player, Feral Chaos
    (enemy2, x0) bursts the human's partner (x1) at 12 s (EXBAT); the human (slotH) is outside. Passes when, from 1 s into the battlefield (controller +0x278 = 0) until
    Nexus Ultimus starts, every [EXBCTL] line has slotH on the stage (y > -5) and every [CAMDBG] eye is within 12 m of the player, the stage is drawn for him ([EXBVIEW]),
    and Nexus Ultimus parks him again (y < -5 in it). PSPRECOMP_TAGTEAM_EXBFIELDCAM_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_EXBAT=x0:12:x1', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_EXBCTLLOG=1', 'PSPRECOMP_TAGTEAM_CAMDBG=1'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', env, 50, player='kain', extra=('--enemy2', '32', '--stage', '12'))])[0])
    t = lambda l: float(re.search(r't=([\d.]+)s', l).group(1))
    ctl = [l for l in lines if l.startswith('[EXBCTL]') and ' ctl ' in l]
    f0 = next((t(l) for l in ctl if ' +278 0 ' in l and '+1C8 00000000' not in l), None)
    if not v.check(f0 is not None, "Regnum Dei's battlefield began"):
        return v.ok, v.lines
    f1 = next((t(l) for l in ctl if t(l) > f0 and not re.search(r' \+278 0 ', l)), None)   # Nexus Ultimus: the controller runs again
    v.check(f1 is not None and f1 - f0 >= 10, 'the battlefield lasted and Nexus Ultimus followed (%.1f .. %s s)' % (f0, f1))
    end = f1 if f1 is not None else 1e9
    ys = [float(re.search(r'slotH\((-?[\d.]+),(-?[\d.]+),', l).group(2)) for l in ctl if f0 + 1 <= t(l) < end and re.search(r'slotH\(', l)]
    v.check(len(ys) >= 10 and min(ys) > -5, 'the human stands on the stage in the battlefield (%d lines, lowest y %s)' % (len(ys), '%.1f' % min(ys) if ys else '-'))
    far, ncam = [], 0
    for l in lines:
        m = re.search(r'\[CAMDBG\] t=([\d.]+)s player \S+ c\d+ \((\S+),(\S+),(\S+)\) .* eye \((\S+),(\S+),(\S+)\)', l)
        if m and f0 + 1 <= float(m.group(1)) < end:
            g = [float(x) for x in m.groups()[1:]]; ncam += 1
            if not all(math.isfinite(x) for x in g) or math.dist(g[:3], g[3:]) > 12: far.append(m.group(1))
    # the normal camera pulls up for a moment when a fighter passes close by: a tenth of the samples may be off
    v.check(ncam >= 5 and len(far) <= ncam // 10, 'his camera is his normal one (eye within 12 m of him; %d of %d seconds not%s)' % (len(far), ncam, ': ' + ', '.join(far[:4]) if far else ''))
    v.check(any('[EXBVIEW]' in l for l in lines), 'the stage is drawn for him, not the battlefield ([EXBVIEW])')
    if f1 is not None:
        ny = [float(re.search(r'slotH\((-?[\d.]+),(-?[\d.]+),', l).group(2)) for l in ctl if t(l) >= f1 + 1 and re.search(r'slotH\(', l)]
        v.check(bool(ny) and min(ny) < -5, 'Nexus Ultimus parks him again (lowest y %s)' % ('%.1f' % min(ny) if ny else '-'))
    return v.ok, v.lines


def check_sp_regnum_dei(a, out):
    """16 Dec (device test, RP6: "Feral Chaos' EX Burst is cut short"): Regnum Dei traps the victim in a battlefield (sub-stage 2) for 20 s, then
    Nexus Ultimus starts by itself. Ours ended ~3.3 s into the battlefield: the burst's end was taken from the burster's scripts, and the retail
    20 s check never fired (FUN_08A50154 lost its delay slot, see hooks_main.cpp). 2v2 single player, Feral Chaos (enemy2, x0) bursts the human
    at 20 s (EXBAT). Passes when the battlefield lasts >= 19 s, a second controller run (Nexus Ultimus) starts in it, it ends (sub-stage -1),
    the victim stands on its floor and Feral Chaos moves in it (the tag code loads org97.id / org97_route.bin for an extra burster). PSPRECOMP_TAGTEAM_REGNUM_OLD=1 fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_EXBAT=x0:20:s0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_EXBCTLLOG=1', 'PSPRECOMP_TAGTEAM_EXBCTLFAST=1'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', env, 60, player='kain', extra=('--enemy2', '32', '--stage', '12'))])[0])
    def at(pat):
        return next((float(m.group(1)) for m in (re.search(pat, l) for l in lines) if m), None)
    t2, tend = at(r'\[EVT\] t=([\d.]+)s EX Burst sub-stage word 0 -> 2'), at(r'\[EVT\] t=([\d.]+)s EX Burst sub-stage word 2 -> -1')
    nexus = t2 is not None and any(float(m.group(1)) > t2 + 15 for m in (re.search(r'\[EXBCTL\] t=([\d.]+)s ctl \S+ \+278 [1-9]', l) for l in lines) if m)
    v.check(t2 is not None, "Feral Chaos' battlefield began (t %s)" % t2)
    v.check(t2 is not None and tend is not None and tend - t2 >= 19.0, 'the battlefield lasted >= 19 s (%s s)' % ('%.1f' % (tend - t2) if t2 is not None and tend is not None else '?'))
    v.check(nexus, 'Nexus Ultimus (a second controller run) started in the battlefield')
    v.check(tend is not None, 'the battlefield ended (t %s)' % tend)
    # the battlefield's floor and the CPU's routes (org97.id / org97_route.bin, loaded for an extra burster): without them the victim stood at y 10 in the
    # air and Feral Chaos never left 0,0,0
    pos = {'slotH': [], 'extraE': []}
    for l in lines:
        m = re.search(r'\[EXBCTL\] t=([\d.]+)s ctl', l)
        if not m or t2 is None or not (t2 + 3 < float(m.group(1)) < (tend if tend is not None else 1e9)):
            continue
        for who in pos:
            mm = re.search(who + r'\((-?[\d.]+),(-?[\d.]+),(-?[\d.]+) ', l)
            if mm:
                pos[who].append(tuple(float(x) for x in mm.groups()))
    v.note('in the battlefield: victim y %s, Feral Chaos at %d spot(s)' % (sorted(set(p[1] for p in pos['slotH']))[:6], len(set(pos['extraE']))))
    v.check(any(abs(p[1]) < 1.0 for p in pos['slotH']), "the victim stood on the battlefield's floor (y ~0) in it")
    v.check(len(set(pos['extraE'])) >= 3, 'Feral Chaos moved in the battlefield')
    return v.ok, v.lines


def check_ffa_mirror_tagin(a, out):
    """FFA single player, the human's tag-in is a character a CPU also plays (Kain, tag-in Terra; P4 = Terra): the rebuilt slot fighter must have a model (the INVIS line's graphics object
    +0x394 is not 0). Without the fix (PSPRECOMP_TAGTEAM_MIRRORLOOK_OLD=1) the duplicate's outfit entry (P_SIX100_2P) had no files loaded: gfx 0, invisible, no moves (RP6, 5 Dec)."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_TEST_FFAP1=24,11,0,0', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,255;9,255;11,255', 'PSPRECOMP_TAGTEAM_KOLIST=human:12', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=4'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 36, player='kain')])[0])
    cin, _ = first_t(lines, r'\[TAGTEAM\] t=([\d.]+)s slot call-in: TERRA')
    v.check(cin is not None, 'the human\'s tag-in Terra came into the slot (call-in at %s)' % cin)
    inv = [l for l in lines if re.search(r'\[INVIS\] t=[\d.]+s \S+ char 11 slot: ', l)]
    v.check(len(inv) > 0, 'the slot\'s INVIS lines (%d) report char 11' % len(inv))
    bad = [l for l in inv if re.search(r'slot: gfx 0+ ', l)]
    v.note('slot Terra INVIS lines: %d, without a graphics object: %d' % (len(inv), len(bad)))
    v.check(inv and not bad, 'the rebuilt slot Terra has a graphics object (model drawn)')
    return v.ok, v.lines


LOCKHOLD_SCRIPT = '''600 set 0x100 128 128
1900 set 0x0 128 128
2500 set 0x100 128 128
2650 set 0x0 128 128
4000 set 0x100 128 128
4300 set 0x8100 128 128
5800 set 0x0 128 128
7500 quit
'''   # (a 1.3 s L alone = the hold; a tap to put the lock back on; L, then Square 0.3 s later (an assist call), held 1.5 s = a combo, never a hold)


def check_lockhold_combo(a, out):
    """Hold L = the enemy list; L + another button (the assist call) must not open it. FFA single player: a 1.3 s L alone, a tap, then L with Square 0.3 s later held 1.5 s. PSPRECOMP_LOCKHOLD_COMBO_OLD=1 (--env) fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    sc = os.path.join(out, 'script.txt')
    open(sc, 'w').write(LOCKHOLD_SCRIPT)
    lines = scripted_fight(a, out, 'ffa4', ['PSPRECOMP_LOCKHOLD_LOG=1', 'PSPRECOMP_TEST_NO_AI=1'] + a.env_extra, 10, sc)
    held = [l for l in lines if '[LOCKON] list closed' in l]
    combo = [l for l in lines if 'a combo, not a hold' in l]
    downs = [l for l in lines if re.search(r'\[LOCKHOLD\] t=[\d.]+ ctrl L DOWN', l)]
    v.check(len(downs) >= 3, 'the script\'s three L presses reached the game (%d [LOCKHOLD] ctrl L DOWN lines)' % len(downs))
    v.check(len(held) == 1, 'only the plain L hold opened the list (%d, want 1)' % len(held))
    v.check(len(combo) == 1, 'the L + Square press was recognised as a combo (%d "a combo, not a hold" lines)' % len(combo))
    return v.ok, v.lines


def check_chase_noslow(a, out):
    """Chase slow-down off (the default, CHASESLOW unset): while CPUs chase each other (FORCECHASE slot1 -> extra0, the human is not in it) the human and every other fighter outside the chase keeps
    its normal step while the slow motion channel runs ([CHSTEP] 'out' rows with ch1 < 1). Run at 1000 fps (the user's report: Android, Unlocked) and 30 fps."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_CHASESTEPLOG=1', 'PSPRECOMP_TAGTEAM_FORCECHASE=slot1', 'PSPRECOMP_TAGTEAM_FORCECHASE_FOE=extra0', 'PSPRECOMP_TAGTEAM_FORCECHASE_NOGATE=1', 'PSPRECOMP_TAGTEAM_FORCECHASE_AT=10,16'] + a.env_extra
    runs = [(fps, fast_run(a, os.path.join(out, 'fps%d' % fps), '2v2', env, 24, fps=fps)) for fps in (1000, 30)]
    logs = fast_wait([r for _, r in runs])
    rx = re.compile(r'\[CHSTEP\] t=[\d.]+s (\w+) \S+ chase (IN|out)\s+step ([\d.]+) \(game ([\d.]+)\) clk [\d.]+ ch1 ([\d.]+)')
    for (fps, _), log in zip(runs, logs):
        rows = [rx.search(l) for l in log_lines(log)]
        rows = [m for m in rows if m]
        full = {(m[0].split()[1], m[1]) for m in rows if float(m[3]) >= 1.0}   # (a second, small step in a battle tick that already had its full one slows nobody)
        slow_out = [m for m in rows if m[2] == 'out' and float(m[5]) < 1.0]
        hum = [m for m in slow_out if m[1] == 'slotH']
        bad = [m for m in slow_out if float(m[3]) < 1.0 and (m[0].split()[1], m[1]) not in full]
        v.note('%d fps: %d [CHSTEP] rows, %d of fighters outside the chase during the slow motion (%d the human), %d of them slowed' % (fps, len(rows), len(slow_out), len(hum), len(bad)))
        v.check(len(hum) >= 100, '%d fps: the chase ran with the human outside it (%d human rows during slow motion, want >= 100)' % (fps, len(hum)))
        v.check(not bad, '%d fps: no fighter outside the chase is slowed (%d rows with step < 1 while ch1 < 1%s)' % (fps, len(bad), '; first: ' + bad[0][0] if bad else ''))
    return v.ok, v.lines


def check_sp_hud_hold(a, out):
    """18 Dec (user: "hud still flashing on desktop", the desktop runs 180 fps): the reserve HUD is refreshed on battle ticks (30 Hz) and was taken off after 4 frame ends
    without a refresh, which at 180 fps is shorter than one tick, so it went off and on all battle long ([RESHUD] rows (none) / rows ... every 15-30 ms). At 180 fps the rows
    stay up: at most 2 hides during the fight (PSPRECOMP_TAGTEAM_HUDHOLD_OLD=1 fails it). Needs a machine that keeps 180 fps: run it with --remote 192.168.2.131 (this host's software
    GL runs ~20 fps there and flips with the fix too); not in --baseline for that reason."""
    v = Verdict()
    r = fast_run(a, os.path.join(out, 'fps180'), '2v2', ['PSPRECOMP_TAGTEAM_LOG=1'] + a.env_extra, 20, fps=180)
    log = fast_wait([r])[0]
    lines = log_lines(log)
    st = next((i for i, l in enumerate(lines) if 'battle started' in l), None)
    v.check(st is not None, 'the battle started')
    rows = [l for l in lines[st or 0:] if l.startswith('[RESHUD]')]
    shown = [l for l in lines if l.startswith('[RESHUD]') and 'rows: (none)' not in l and ' hide ' not in l]   # (the rows are logged on change: they may come up before the start)
    off = [l for l in rows if 'rows: (none)' in l]
    v.note('%d [RESHUD] lines after the start, %d (none); %d with rows in the whole run' % (len(rows), len(off), len(shown)))
    v.check(len(shown) >= 1, 'the reserve rows were shown (%d)' % len(shown))
    v.check(len(off) <= 2, 'the reserve rows stay up at 180 fps (%d (none) flips, want <= 2)' % len(off))
    return v.ok, v.lines


def check_sp_excore_light(a, out):
    """19 Dec (user: "when frame rate is 150 or higher, some lights flicker quickly ... a good example is the excore"): the EX core's pickup light (ray-traced lighting)
    counted a core as gone 4 frame ends after its last update. A core updates on gameplay frames only, 5 frame ends apart at 150 fps with 30 Hz logic, so the light was off
    on one frame in 5 (desktop screenshots: the blue glow on the crystal missing). Plain 1v1 at 150 fps until a core is out (~60 s): PSPRECOMP_EXCORE_LIGHT_LOG's
    [EXCORE] light lines must show no gaps (PSPRECOMP_EXCORE_LIGHT_OLD=1: ~1 gap per 4 frames on). Real GPU (BT_GPU=auto) to reach the core in time."""
    v = Verdict()
    r = fast_run(a, os.path.join(out, 'fps150'), 'plain', ['PSPRECOMP_EXCORE_LIGHT_LOG=1'] + a.env_extra, 100, fps=150, penv={'BT_GPU': os.environ.get('BT_GPU', 'auto')})
    lines = log_lines(fast_wait([r])[0])
    v.check(any('battle started' in l for l in lines), 'the battle started')
    rows = [re.search(r'light: (\d+) frames on, (\d+) gaps', l) for l in lines if l.startswith('[EXCORE] light:')]
    on = sum(int(m.group(1)) for m in rows if m); gaps = sum(int(m.group(2)) for m in rows if m)
    v.note('%d [EXCORE] light lines: %d frames on, %d gaps' % (len(rows), on, gaps))
    v.check(on >= 300, 'an EX core was out and lit (%d frames)' % on)
    v.check(gaps == 0, 'the EX core light never went off for a few frames (%d gaps)' % gaps)
    return v.ok, v.lines


def check_sp_excore_ring(a, out):
    """19 Dec (user: "the animation of the "stars" moving around the ex core are sped up at higher frame rates"): the renderer blends each 3D draw's texture offsets between
    the last two gameplay frames. The EX core's ring picks a flipbook cell every 30 Hz frame (offsets -0.11 / -0.44, then +0.23 / +0.94: a 3-cell cycle); blending those steps
    slid the texture through the frames between, so above 30 fps it seemed to spin several times faster. An offset change over 1/16 of the texture is now blended only when it
    repeats the change of the two gameplay frames before (a scroll); a step is shown as it jumps, as on the PSP (psp_ge_draw.cpp ip_apply). Plain 1v1 at 150 fps until a core
    is out: PSPRECOMP_INTERP_UVLOG's [IPUV] lines after the core appeared must hold steps and blend none (PSPRECOMP_INTERP_UVSTEP_OLD=1 blends them). Real GPU (BT_GPU=auto)."""
    v = Verdict()
    r = fast_run(a, os.path.join(out, 'fps150'), 'plain', ['PSPRECOMP_INTERP_UVLOG=1'] + a.env_extra, 100, fps=150, penv={'BT_GPU': os.environ.get('BT_GPU', 'auto')})
    lines = log_lines(fast_wait([r])[0])
    v.check(any('battle started' in l for l in lines), 'the battle started')
    at = next((i for i, l in enumerate(lines) if l.startswith('[EXCORE] actor')), None)
    v.check(at is not None, 'an EX core appeared')
    rows = [re.search(r'(\d+) scrolls blended, (\d+) steps blended, (\d+) steps held', l) for l in lines[(at or 0):] if l.startswith('[IPUV]')]
    rows = [m for m in rows if m]
    sc, bl, hd = (sum(int(m.group(k)) for m in rows) for k in (1, 2, 3))
    v.note('%d [IPUV] lines with a core out: %d scrolls blended, %d steps blended, %d steps held' % (len(rows), sc, bl, hd))
    v.check(len(rows) >= 2, 'texture offsets were counted while the core was out')
    v.check(hd > 0, 'stepped texture offsets (flipbook cells) were shown as they jump (%d held)' % hd)
    v.check(bl == 0, 'no stepped texture offset was blended (%d)' % bl)
    return v.ok, v.lines

def dlc_mods_dir():
    """A PSPRECOMP_MODS folder holding Dissidia 012's DLC (<dir>/dissidia-dlc/{mod.json,dlc/*.edat}), made once from the DLC set the machine has: TT_DLC_MODS (a ready folder) or
    TT_DLC_ZIP / ~/dissidia/ULES01505.zip (the ULES01505/*.edat folder of a PPSSPP card). None = no DLC on this machine (the host has none by default: without these files the game never
    even looks for a DLC look's model, so no outfit check is possible)."""
    ready = os.environ.get('TT_DLC_MODS') or os.path.expanduser('~/dissidia/dlclook_mods')
    if os.path.isdir(os.path.join(ready, 'dissidia-dlc', 'dlc')) and os.listdir(os.path.join(ready, 'dissidia-dlc', 'dlc')):
        return ready
    zp = os.environ.get('TT_DLC_ZIP') or os.path.expanduser('~/dissidia/ULES01505.zip')
    if not os.path.isfile(zp):
        return None
    import zipfile
    d = os.path.join(ready, 'dissidia-dlc', 'dlc')
    os.makedirs(d, exist_ok=True)
    with zipfile.ZipFile(zp) as z:
        for n in z.namelist():
            if n.lower().endswith('.edat'):
                with z.open(n) as src, open(os.path.join(d, os.path.basename(n).lower()), 'wb') as dst:
                    dst.write(src.read())
    open(os.path.join(ready, 'dissidia-dlc', 'mod.json'), 'w').write('{"kind": "dlc", "name": "dlc"}\n')
    return ready


def dlc_drawn(log):
    """What the game LOADED for the fighters of a fight (PSPRECOMP_TAGTEAM_LOADLOG=1 + the DLC folder on): ({file id: name} of the files whose body was read (FUN_08845230), the DLC files (.edat
    names) the game opened once the battle overlay was up, the human's side record model id from '[TAGTEAM] setup block')."""
    names, loaded, edats, model, up = {}, [], [], None, False
    for l in log_lines(log):
        m = re.match(r'\[LOAD\] age=\S+ id=(\d+) rec=\S+ (\S+) ra=', l)
        if m:
            names[int(m[1])] = m[2]
        m = re.match(r'\[LOAD2\] age=\S+ FUN_08845230 id=(\d+) ', l)
        if m and int(m[1]) not in loaded:
            loaded.append(int(m[1]))
        if l.startswith('[OVL] resident overlay id=1'):
            up = True
        m = re.search(r'sceIoOpen\w*\("ms0:/PSP/GAME/\w+/(\w+\.edat)"', l)
        if m and up and m[1] not in edats:
            edats.append(m[1])
        m = re.search(r'\[TAGTEAM\] setup block: side0 rec char (\d+) lvl \d+ model (\d+) look (\d+)', l)
        if m and model is None:
            model = (int(m[1]), int(m[2]), int(m[3]))
    return {i: names.get(i, '?') for i in loaded}, edats, model


def check_dlc_look(a, out):
    """The human's DLC outfit (look 4 = DLC 1) is DRAWN in 2v2, 3v3, FFA 4 and FFA 3 as in 1v1 (user report 4 Dec: Terra on DLC 1 wore her normal clothes in FFA, RP6; fine in 1v1).
    Ground truth is a real retail 1v1 of the same character and look (fast_start plain, PSPRECOMP_TEST_FB_LOOK): which model entry the game loads (P_SIX100_4P, the DLC look's own entry, NOT
    the 1P entry) and which DLC files (.edat) it opens at the battle load (the outfit's data; with the 1P model it opens none). Each tag mode has to load the same model entry, open at least
    those DLC files and give the human's side record that model id; the look byte (+0x774 = 4, [LOOKS]) alone proved nothing (it was 4 while the 1P model was drawn).
    Needs the DLC files on the machine (dlc_mods_dir(): the host has none by default, then the check FAILS with that message)."""
    v = Verdict()
    mods = dlc_mods_dir()
    if not mods:
        v.check(False, 'no DLC files: put the DLC folder (ULES01505.zip) in ~/dissidia or set TT_DLC_ZIP / TT_DLC_MODS; without them the game never looks for a DLC outfit')
        return v.ok, v.lines
    allk = ','.join('%d:4' % i for i in range(1, 33))
    base = ['PSPRECOMP_MODS=' + mods, 'PSPRECOMP_TAGTEAM_LOADLOG=1'] + a.env_extra
    env = base + ['PSPRECOMP_TAGTEAM_TEST_LOOKS=' + allk, 'PSPRECOMP_TAGTEAM_LOOKLOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=11,28']
    modes = ['2v2', '3v3', 'ffa4', 'ffa3']
    procs = [fast_run(a, os.path.join(out, 'ref1v1'), 'plain', base + ['PSPRECOMP_TEST_FB_LOOK=11:4'], 8, player='terra')]
    procs += [fast_run(a, os.path.join(out, m), m, env, 10, player='terra') for m in modes]
    logs = fast_wait(procs)
    gt_files, gt_edats, gt_model = dlc_drawn(logs[0])
    gt_ids = {i for i, n in gt_files.items() if re.search(r'_4P$', n)}
    v.check(bool(gt_ids) and len(gt_edats) >= 1, '1v1 ground truth (Terra, look 4): loads %s and opens the DLC files %s' % (sorted(gt_files[i] for i in gt_ids) or 'no _4P model', gt_edats or 'none'))
    rx = re.compile(r'\| slotH c(\d+) s\d rec\d look (\d+) fl (-?\d+)')
    for m, log in zip(modes, logs[1:]):
        files, edats, model = dlc_drawn(log)
        got = [rx.search(l) for l in log_lines(log) if l.startswith('[LOOKS]')]
        got = [g for g in got if g]
        v.check(len(got) >= 2 and all(g[2] == '4' and g[3] == '4' for g in got), '%s: the human (c%s) has the DLC look in his record and as his fighter look (%d [LOOKS] samples, looks %s)' % (m, got[0][1] if got else '?', len(got), sorted({g[2] + '/' + g[3] for g in got})))
        miss = sorted(gt_files[i] for i in gt_ids if i not in files)
        v.check(bool(gt_ids) and not miss, '%s: loads the DLC look\'s model entry like 1v1 (%s)%s' % (m, sorted(gt_files[i] for i in gt_ids), ': NOT loaded, the 1P model is drawn instead: loaded %s' % sorted(n for n in files.values() if n.startswith('P_SIX')) if miss else ''))
        lack = [e for e in gt_edats if e not in edats]
        v.check(bool(gt_edats) and not lack, '%s: opens the DLC files of the outfit like 1v1 (%d of %d; missing %s)' % (m, len(gt_edats) - len(lack), len(gt_edats), lack or 'none'))
        v.check(bool(gt_ids) and model is not None and model[1] in gt_ids, '%s: the human\'s battle record names the DLC model entry (char %s model %s, 1v1 loads %s)' % (m, model[0] if model else '?', model[1] if model else '?', sorted(gt_ids)))
    return v.ok, v.lines


def attack_stats(log):
    """{actor: (attacks, short)} from a PSPRECOMP_FIGHTER_LOG run: an attack is a script 10000..10999 that starts from another script, short = it ended within 150 game ms (an attack
    that really plays lasts ~1-2 s; one whose animation 'ended' at once goes back to 101 after one tick)."""
    per = {}
    for l in open(log, errors='replace'):
        m = re.match(r'\[FIGHTER\] gt=(\d+) t=\d+ (0[0-9A-F]{7}) scr=\S+ cur=(-?\d+)', l)
        if m:
            per.setdefault(m[2], []).append((int(m[1]), int(m[3])))
    res = {}
    for a, v in per.items():
        n = short = 0
        for i, (g, c) in enumerate(v):
            if 10000 <= c < 11000 and (i == 0 or v[i - 1][1] != c):
                j = i
                while j + 1 < len(v) and v[j + 1][1] == c:
                    j += 1
                n += 1
                short += (v[j + 1][0] if j + 1 < len(v) else g) - g < 150
        res[a] = (n, short)
    return res


def roster_pairs():
    """The enemy side's two partners of each sp_3v3_extras battle: Shantotto + Zidane (the 4 Dec user report) first, then a pair that rotates through the roster with the date
    (every character is some extra of a 3v3 within a few weeks of nightly runs). TT_3V3_CHARS="a,b;c,d" sets them."""
    env = os.environ.get('TT_3V3_CHARS')
    if env:
        return [tuple(int(x) for x in p.split(',')) for p in env.split(';') if p.strip()]
    ids = [c for c in range(1, 33) if c not in (11, 12, 23)]   # (11 / 12 = the two leads, 23 = the boss Chaos)
    d = time.localtime().tm_yday * 2
    return [(21, 17), (ids[d % len(ids)], ids[(d + 1) % len(ids)])]


def check_3v3_extras(a, out):
    """Single player 3v3 (tools/fast_start.py 3v3, the human Terra vs Kefka, partners 20 + 22 against the pair from roster_pairs()): every extra has to be able to attack.
    The 4 Dec user report (Zidane as the enemy's second partner: "spazzing out trying to attack, his banter had no animation"): the second extra of a side was made while the
    camera slot still held the first extra's lock block, its constructor destroyed that block, and every attack of the second extra ended after one tick. A fighter with
    >= 4 attacks of which more than half end within 150 ms fails."""
    lines, ok = [], True
    sc = mp_test.load_scale()
    secs = int(max(36, a.seconds * 1.6) * (sc if sc > 1.0 else 1.0))
    for k, (c1, c2) in enumerate(roster_pairs()):
        d = os.path.join(out, 'b%d_%d_%d' % (k, c1, c2))
        os.makedirs(d, exist_ok=True)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fast_start.py'), '3v3', '--work', os.path.abspath(a.work), '--out', d, '--player', '11', '--cpu', '12',
               '--stage', '12', '--seconds', str(secs), '--env', 'PSPRECOMP_TAGTEAM_TESTPART=20,22;%d,%d' % (c1, c2), '--env', 'PSPRECOMP_TAGTEAM_LOG=1', '--env', 'PSPRECOMP_FIGHTER_LOG=1']
        for kv in os.environ.get('TT_3V3_ENV', '').split():   # e.g.
            cmd += ['--env', kv]
        r = subprocess.run(cmd, capture_output=True, text=True)
        log = os.path.join(d, 'run_30.log')
        if r.returncode or not os.path.exists(log):
            lines.append('FAIL  enemy partners %d + %d: the battle did not run (rc %d): %s' % (c1, c2, r.returncode, (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
            ok = False
            continue
        st = attack_stats(log)
        broken = {x: v for x, v in st.items() if v[0] >= 4 and v[1] * 2 > v[0]}
        acted = sum(1 for v in st.values() if v[0] >= 4)
        lines.append('enemy partners %d + %d: attacks (total, ended at once) per fighter %s' % (c1, c2, sorted(st.values())))
        lines.append(('PASS  ' if not broken else 'FAIL  ') + 'no fighter\'s attacks end at once (%s)' % (', '.join('%s %d of %d' % (x, v[1], v[0]) for x, v in broken.items()) or 'none'))
        lines.append(('PASS  ' if acted >= 2 else 'FAIL  ') + '%d fighters made >= 4 attacks (the check saw them play)' % acted)
        ok = ok and not broken and acted >= 2
    return ok, lines


def check_sp(a, out, tag):
    """One single-player battle: (ok, lines)."""
    lines, ok = [], True

    def check(cond, msg):
        nonlocal ok
        lines.append(('PASS  ' if cond else 'FAIL  ') + msg)
        ok = ok and cond
    changes, cam, bad, spawn, started = analyse(run_battle(os.path.abspath(a.work), out, a.seconds, tag, partner=a.partner_char if tag else 0, enemy2=a.enemy2_char if tag else 0))
    if tag:
        lines.append('tag team on: fighters %d, script changes %s, camera lines %d (bad %d), spawned %d, started %d' % (len(changes), sorted(changes.values()), cam, bad, spawn, started))
        check(len(changes) == 4, 'four fighters were seen')
        check(spawn == 2 and started == 2, 'both extras were spawned and started')
        # the human has no scripted input: the three AI-driven fighters (the CPU and both extras) must act
        check(len(changes) == 4 and sorted(changes.values())[1] >= a.min_changes, 'the three AI-driven fighters acted (>= %d script changes each)' % a.min_changes)
        check(cam > 100 and bad <= a.max_bad_cam, 'the camera stayed sane (%d bad of %d logged updates, limit %d)' % (bad, cam, a.max_bad_cam))
    else:
        lines.append('tag team off: fighters %d, camera lines %d (bad %d)' % (len(changes), cam, bad))
        check(len(changes) == 2 and spawn == 0, 'without the tag team the battle is the plain 1v1')
        check(bad == 0, 'no camera garbage in the plain battle')
    return ok, lines


def retryable(lines):
    """The failure is only a walk timeout (a menu step that missed its timing on a loaded host). Every other difference (a NETSYNC mismatch of any size, line-up, banter,
    roster, result) fails at once: the one-frame call-in transient this used to forgive was the battle age counting from each machine's own start (fixed in batch eighty-two:
    online the age follows the lock-step frame)."""
    if any(l.startswith(('TTVS', 'BANTER', 'ROSTER', 'RESULT', 'CLOUD', 'NETSYNC', 'DESYNC')) for l in lines):
        return False
    return any(l.startswith('walk failed') for l in lines)


def bt_save_b():
    return os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_B', '~/dissidia/tt/s2/saves/deck/ms0'))


def check_mp_ffa_group_picks(a, out):
    """Online free-for-all, THREE copies (seats 0 and 2 share Party A's retail column), the two group mates swap fighters: A = main X + tag-in Y, C = main Y + tag-in X, B = its own main.
    9 Dec bugs: (a) a pick of one member of a party column was claimed by the other member as well (the owner was guessed from the cursor), so a fighter was forced on a player who never
    picked it and the machines built different line-ups / extras (v0.1.36 desync at frame 4314); (b) Player Select greyed out a character a group mate had, and the host refused it.
    Asserts: every copy's [TTVS] line-up has the same fighters (names stripped), every human-driven extra has the same side on every copy, no 'NO owner record', NETSYNC 0 mismatched,
    each of A / C owns two rows in the final [TTCPU] group line. PSPRECOMP_TAGTEAM_FFAGRP_OLD=1 (--env) makes it fail."""
    import fcntl
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in tt_remote.port_slots(20, 44):
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB); lock = (n, f); break
        except OSError:
            f.close()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--main-rights', '0,3,1', '--secs', '60', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all with swapped group picks reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    lineups, extras, xfiles = {}, {}, {}
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        lu = [l for l in lines if l.startswith('[TTVS] line-up')]
        if lu:   # the teams are numbered from this machine's point of view and the names differ ("You"): compare the SET of teams, owners as seat letters of the roster (A/B/C = the copies' nicks)
            teams = [t.strip() for t in re.split(r'\|', lu[0].split('line-up:', 1)[1].replace('(free-for-all)', ''))[1:]]
            lineups[side] = sorted(re.sub(r'#\d+/', '/', re.sub(r'^team \d+:', '', t)).replace('/You/', '/%s/' % side) for t in teams)
        else:
            lineups[side] = None
        extras[side] = sorted(re.findall(r'\[TTLOCK\] extra \d+ \(\w+, char (\d+), side (\d+)\) is human-driven', '\n'.join(lines)))
        xfiles[side] = re.findall(r'\[XAS\] t=[\d.]+s extra \w+ \(char (\d+), side \d\) got assist actor \w+: char (\d+) \(file id (\d+)', '\n'.join(lines))   # the extras' assist files
        grp = [l for l in lines if l.startswith('[TTCPU] group:')]
        v.note('copy %s: %s' % (side, grp[-1][:200] if grp else 'no group line'))
        v.check(not any('NO owner record' in l for l in lines), 'copy %s: every extra found its owner record' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
        v.check(not any('is this player\'s own' in l and 'owner byte' not in l for l in lines), 'copy %s: rows are owned by the retail owner byte (no cursor guess)' % side)
    v.check(all(lineups[s_] for s_ in 'ABC') and len(set(map(str, lineups.values()))) == 1, 'the same [TTVS] line-up on every copy: %s' % ' || '.join('%s: %s' % (k, str(x or 'none')[:200]) for k, x in lineups.items()))
    v.check(len(set(map(tuple, extras.values()))) == 1 and bool(extras['A']), 'the human-driven extras (char, side) are the same on every copy: %s' % extras)
    v.check(len(set(map(tuple, xfiles.values()))) == 1 and bool(xfiles['A']), 'the extras\' assist (char, file id) is the same on every copy (retail\'s per-slot costume file: PSPRECOMP_TAGTEAM_XASFILE_OLD=1 fails): %s' % xfiles)
    return v.ok, v.lines


def check_mp_newroom_fresh_host(a, out):
    """21 Dec (user, 3-player online FFA): match 1 fine, then the host left and was restarted fresh, the two guests (same processes) left to the menus and joined the
    new room: their own-session exchange (state 8) from match 1 was still "done", swallowed retail's first state 8, so they skipped the setup screen and sat at
    "[OWNSESSION] ready barrier 2 still waiting" while the fresh host stayed at "preparing for online battle". The exchange now records the group (psp_adhoc_group_key).
    Three copies, mp_menus ffa --newroom: after the battle started the host is stopped and started fresh, the guests rejoin its new room, picks, Enter Battle again.
    Passes when mp_menus finishes (round 2 reached the battle on every copy), every copy logs a [TTLOCK] start in round 2, the guests' round 2 shows their own
    setup exchange and ready barrier "done" and no ready barrier waits for ever. PSPRECOMP_TAGTEAM_OWNSESSION_GROUP_OLD=1
    (--env) fails it (the barrier waits, the battle never starts). 20 Dec: each guest's FFA players screen state from the room before is cleared on the new
    group, so its round 2 cursor starts on a player row, not on READY; PSPRECOMP_TAGTEAM_FFAO_GROUP_OLD=1 fails that. 24 Dec: the guests stayed on Party Select in
    the new room (the lobby was read from the dead host's entry); PSPRECOMP_TAGTEAM_SNAPDROP_OLD=1 fails that."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    here = os.path.dirname(os.path.abspath(__file__))
    cmd = [sys.executable, os.path.join(here, 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--newroom', '--secs', '15',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    open(os.path.join(out, 'mp_menus.out'), 'w').write(r.stdout + r.stderr)
    v.check(r.returncode == 0, 'round 2 (a fresh host, the guests in its new room) reached the battle on every copy (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-250:].replace('\n', ' | ')))
    try:
        offs = json.load(open(os.path.join(out, 'newroom_offsets.json')))
    except (OSError, ValueError):
        v.check(False, 'the host was never restarted (no newroom_offsets.json)')
        return v.ok, v.lines
    for s_ in 'ABC':   # round 2 of a guest = its log after the offset; the host's log is the fresh run
        raw = open(os.path.join(out, 'run_%s.log' % s_), 'rb').read()[offs[s_]:].decode(errors='replace')
        lines = raw.split('\n')
        v.check(any('[TTLOCK] start' in l for l in lines), 'copy %s: round 2 started the battle ([TTLOCK] start)' % s_)
        end = max([k for k, l in enumerate(lines) if re.search(r'ready barrier \d+ done', l)], default=-1)   # (the line comes every 300 frames, 0.6 s at the menus' test speed: only a wait that never ended counts)
        wait = [l for l in lines[end + 1:] if re.search(r'ready barrier \d+ still waiting', l)]
        v.check(not wait, 'copy %s: no ready barrier waits for ever (%d lines%s)' % (s_, len(wait), (': ' + wait[0][:100]) if wait else ''))
        if s_ != 'A':   # a guest's players screen starts fresh in the new room
            v.check(any('free-for-all: a new battle group' in l for l in lines), 'copy %s: round 2 cleared the players screen state of the room before' % s_)
            r1 = open(os.path.join(out, 'run_%s.log' % s_), 'rb').read()[:offs[s_]].decode(errors='replace')
            n1 = r1.count('free-for-all: a new battle group')
            v.check(n1 == 0, 'copy %s: round 1 (one room) cleared no players screen state (%d resets)' % (s_, n1))
            cur = [int(m.group(1)) for m in (re.search(r'\[ONLINEMS\] ffao cursor row id (\d+)', l) for l in lines) if m]
            v.check(bool(cur) and cur[0] < 100, 'copy %s: round 2 starts with the cursor on a player row, not READY from the room before (first cursor line %s)' % (s_, cur[0] if cur else 'none'))
        v.note('copy %s: %s' % (s_, ' | '.join(l[:90] for l in lines if '[OWNSESSION] setup exchange on our channel' in l or re.search(r'ready barrier \d+ (on our channel|done)', l))[:400]))
    return v.ok, v.lines


def check_mp_ffa_ownitem(a, out):
    """18 Dec (user, three-player FFA RP6 + Deck + desktop, "desync in FFA"): the RP6's Cecil wore a MADE item (equipment id 0xC003: a reference into the save's list of
    made items, not an item id) and each machine looked it up in its OWN save: max HP 9971 / 6671 / 6756, NETSYNC extras desync from frame 164. Three copies, mp_menus
    ffa --tag; copy C on the RP6's save (PSPRECOMP_TEST_SAVE_RP6B, default ~/dissidia/tt/s2/saves/rp6_1218/ms0) wears made item 3 in slot 3 of every character
    (PSPRECOMP_TAGTEAM_TEST_OWNITEM=C:3): every copy points it at the owner's copy ([OWNITEM]), C's fighter has the same max HP on every copy, no DESYNC.
    PSPRECOMP_TAGTEAM_OWNITEM_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    sc = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_RP6B', '~/dissidia/tt/s2/saves/rp6_1218/ms0'))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '25', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_OWNITEM=C:3'] + list(a.env_extra)),
           '--env-c', 'MP_SAVE=' + sc]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    L = {s: (log_lines(os.path.join(out, 'run_%s.log' % s)) if os.path.exists(os.path.join(out, 'run_%s.log' % s)) else []) for s in 'ABC'}
    v.check(any('[OWNITEM] TEST:' in l for l in L['C']), 'copy C wears its made item 3 ([OWNITEM] TEST)')
    for s in 'ABC':
        pt = [l for l in L[s] if '[OWNITEM] char' in l and '-> side' in l]
        v.check(bool(pt), 'copy %s: the made item points at the owner\'s copy (%s)' % (s, pt[0].split('] ', 1)[-1][:90] if pt else 'no [OWNITEM] line'))
    st = {s: sorted(set(m.group(1) + ':' + m.group(2) for m in (re.search(r'\[TAGTEAM\] stats (\w+): \+10A8 \d+ (\d+ \d+)', l) for l in L[s]) if m)) for s in 'ABC'}
    v.check(bool(st['A']) and st['A'] == st['B'] == st['C'], 'the extras have the same base BRV / max HP on every copy (A %s | B %s | C %s)' % (' '.join(st['A']), ' '.join(st['B']), ' '.join(st['C'])))
    for s in 'ABC':
        ds = [l for l in L[s] if '[NETSYNC] DESYNC' in l]
        v.check(not ds, 'copy %s: no desync (%d DESYNC lines%s)' % (s, len(ds), (': ' + ds[0].split('] ', 1)[-1][:80]) if ds else ''))
    return v.ok, v.lines


def check_mp_oppinfo_rules(a, out):
    """21 Dec (user, online FFA, rules Official (Skill): "some fighters still have equipment"): Opponent Info showed the owners' and the CPU fills' records as built (CPU Cloud 4 eq +
    2 accessories, e.g. eq[ 27 62 75 91 ] acc[ 17 152 ]) while the battle strips them: only the two slot fighters' records went through retail's rule filter. Two copies, mp_menus ffa with
    2 CPU fills, the host's lobby on rules 2 (PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=0,2), Square through the page: every "[OPPINFO] showing fighter" line must show no equipment and no accessory.
    PSPRECOMP_OPPINFO_RULES_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--cpus', '2', '--strength', '8',
           '--secs', '40', '--slot', str(lock[0]), '--out', out, '--oppinfo', '3',
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=0,2'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the two-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for s in 'AB':
        path = os.path.join(out, 'run_%s.log' % s)
        sh = [l for l in (log_lines(path) if os.path.exists(path) else []) if l.startswith('[OPPINFO] showing fighter')]
        bad = [l for l in sh if not re.search(r'eq\[ -1 -1 -1 -1 \] nacc \d+ acc\[( -1){10} \]', l)]
        v.check(len(sh) >= 3 and not bad, 'copy %s: the %d fighters on Opponent Info have no equipment under rules 2 (%d with some)%s' % (s, len(sh), len(bad), ': ' + bad[0].split(') ', 1)[-1][:120] if bad else ''))
    return v.ok, v.lines


def check_mp_save_loadout(a, out):
    """22 Dec (user: Terra's gear in the save became another player's Tifa's, "this kind of bug can never happen again"): retail's result booking copies the match record of the human's
    fighter over his save record and puts back the items the battle rules took, kept per SIDE for its first fighter; with a tag-in that was another character's set. Two copies, mp_menus ffa with
    tag-ins, rules 2 (no equipment): both mains fall, P1's tag-in wins, Cross through the result.
    Run 1: each copy's [SAVEREC] line shows the same gear before and after the booking. Run 2 (PSPRECOMP_LOADOUTGUARD_TEST=1 gives every record another character's gear and abilities after the
    booking): the save's loadouts and learned abilities are back as at the battle setup when the battle is left.
    PSPRECOMP_TAGTEAM_SAVEREC_OLD=1 (--env) fails run 1, PSPRECOMP_LOADOUTGUARD_OLD=1 fails run 2."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    for run, extra in (('booking', []), ('damage', ['PSPRECOMP_LOADOUTGUARD_TEST=1'])):
        o = os.path.join(out, run)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--tag',
               '--secs', '10', '--post-cross', '150', '--slot', str(lock[0]), '--out', o,
               '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_NO_SAVE=1', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=0,2', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=4',
                                  'PSPRECOMP_TAGTEAM_KOLIST=slot0:6,slot1:14,slot1:30'] + extra + list(a.env_extra))]
        r = subprocess.run(cmd, capture_output=True, text=True)
        v.check(r.returncode == 0, '%s: the two-copy free-for-all ran (rc %d)' % (run, r.returncode))
        for c in 'AB':
            path = os.path.join(o, 'run_%s.log' % c)
            lines = log_lines(path) if os.path.exists(path) else []
            if run == 'booking':
                m = [re.search(r'char (\d+) booked on side \d: gear in the save before(.*) \| after(.*)', l) for l in lines if l.startswith('[SAVEREC]')]
                m = [x for x in m if x]
                v.check(bool(m) and all(x.group(2) == x.group(3) for x in m), 'copy %s: the booking leaves the gear in the save (%s)' % (c, m[-1].group(0) if m else 'no booking'))
            else:
                b = [l.split()[-1] for l in lines if l.startswith('[SAVEGUARD] battle setup:')]
                e = [l.split()[-1] for l in lines if l.startswith('[SAVEGUARD] battle left:')]
                v.check(any('[SAVEGUARD] TEST: every record' in l for l in lines), 'copy %s: the test damaged every record' % c)
                v.check(bool(b) and bool(e) and b[0] == e[0], 'copy %s: loadouts and abilities at the setup %s, after the battle %s' % (c, b[:1], e[:1]))
    lock[1].close()
    return v.ok, v.lines


def check_sp_own_gear(a, out):
    """22 Dec (user: "dont allow equipment to be set that the player doesnt own"): PSPRECOMP_OWNGUARD_TEST=1 puts an accessory the save owns 0 of on all 31 characters once a save is
    loaded; the guard (saveguard.cpp owned_check) takes off exactly those 31 and, as in a second run without the test item, what the save itself wears without owning it; the 2v2 starts. PSPRECOMP_OWNGUARD_OLD=1 (--env) fails it (they stay on)."""
    v = Verdict()
    pm = fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_OWNGUARD_TEST=1'] + a.env_extra, 8)
    pc = fast_run(a, os.path.join(out, 'control'), '2v2', a.env_extra, 8)
    lines, ctl = [log_lines(x) for x in fast_wait([pm, pc])]
    t = [l for l in lines if l.startswith('[OWNGUARD] TEST:')]
    m = re.search(r'TEST: accessory (\d+) \(owned 0\)', t[0]) if t else None
    v.check(bool(m), 'the test put an accessory nobody owns on every character (%s)' % (t[0] if t else 'no save loaded'))
    def off(ls): return {x.groups() for x in (re.search(r'\[OWNGUARD\] !!! char (\d+) set (\w) wore (\w+) (\d+),.* taken off', l) for l in ls) if x}
    took, own = off(lines), off(ctl); item = ('accessory', m.group(1) if m else '')
    chars = {x[0] for x in took if x[2:] == item}
    v.check(len(chars) == 31, 'the guard took it off all 31 characters (%d)' % len(chars))
    more = {x for x in took - own if x[2:] != item}
    v.check(not more, "nothing else than what the control run takes off too (%d of the save's own unowned items; extra: %s)" % (len(own), sorted(more)[:4]))
    v.check(any('team 0' in l for l in lines), 'the 2v2 started')
    return v.ok, v.lines


def check_mp_pack3_corec(a, out):
    """20 Dec (user, desktop + Deck + RP6 FFA lobby: "cannot even get past the lobby, bartz-dff error"): only the RP6 had bartz-dff on; the Deck and the desktop
    both received it, and each refused the other ("this game still has bartz-dff from another player of the group": a received pack counted only for a player
    who USES it), then took it out when the RP6's link blinked out of the group list, and the lobby never settled. Three copies, mp_menus ffa: copy C has
    bartz-dff installed and shareable (--pack-mods as mp_diverge --pack), A and B empty mods folders. Passes when A and B both apply the pack, neither refuses
    the other with "still has", and the fight starts with no desync. PSPRECOMP_NETPACK_COREC_OLD=1 (--env) fails it."""
    v = Verdict()
    src = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_PACK_MODS', '~/dissidia/tt/s2/packmods_bartz'))
    if not os.path.isfile(os.path.join(src, 'bartz-dff', 'mod.json')):
        v.check(False, '%s has no bartz-dff/mod.json (set PSPRECOMP_TEST_PACK_MODS)' % src)
        return v.ok, v.lines
    os.makedirs(out, exist_ok=True)
    mods = {s: os.path.join(out, 'mods_' + s) for s in 'ABC'}
    for d in mods.values():
        shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(src, mods['C'], ignore=shutil.ignore_patterns('textures', '.net_cache', 'cloud*'))
    os.makedirs(mods['A']); os.makedirs(mods['B'])
    here = os.path.dirname(os.path.abspath(__file__))
    r = subprocess.run([sys.executable, '-I', os.path.join(here, 'netpack.py'), 'deltas', mods['C'], '--files', os.path.join(mods['C'], 'bartz-dff', 'install'),
                        '--disc', os.path.join(os.path.abspath(a.work), 'disc0')], capture_output=True, text=True)
    if 'shareable online' not in r.stdout:
        v.check(False, 'the pack cannot be made shareable: ' + (r.stdout + r.stderr)[-200:].replace('\n', ' | '))
        return v.ok, v.lines
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(here, 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--secs', '20', '--slot', str(lock[0]), '--out', out,
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_MODS=' + mods['A']] + list(a.env_extra)), '--env-b', 'PSPRECOMP_MODS=' + mods['B'], '--env-c', 'PSPRECOMP_MODS=' + mods['C']]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    open(os.path.join(out, 'mp_menus.out'), 'w').write(r.stdout + r.stderr)
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': see mp_menus.out'))
    L = {s: (log_lines(os.path.join(out, 'run_%s.log' % s)) if os.path.exists(os.path.join(out, 'run_%s.log' % s)) else []) for s in 'ABC'}
    for s in 'AB':
        v.check(any('[NETPACK] bartz-dff' in l and 'applied for this session' in l for l in L[s]), 'copy %s: received and applied bartz-dff' % s)
        # a refusal of the other receiver before it applied the pack is fine; it must be followed by "match allowed now" for that player (old: it stays refused)
        stuck = []
        for i, l in enumerate(L[s]):
            mm = re.search(r'no match with ([0-9a-f:]{17}): this game still has bartz-dff', l)
            if mm and not any(mm.group(1) + ': match allowed now' in x for x in L[s][i + 1:]): stuck.append(mm.group(1))
        v.check(not stuck, 'copy %s: no player stays refused with "still has" (%s)' % (s, ', '.join(sorted(set(stuck))) or 'none'))
    for s in 'ABC':
        ds = [l for l in L[s] if '[NETSYNC] DESYNC' in l]
        v.check(not ds, 'copy %s: no desync (%d DESYNC lines)' % (s, len(ds)))
    return v.ok, v.lines


def check_mp_ffa3_samechar(a, out):
    """20 Dec (device test, three-player free-for-all, everyone Kain + Terra, two players named "Schindler": "why is it showing one person missing terra?"): (1) the slot
    fighter took the driver of an on-field partner of the same character, so its card was named after that player and P3 had no tag-in; (2) the reserves were matched to
    a player by the name, and two players may share it. Three copies, mp_menus ffa --tag --same-main --same-tag, copies B and C with the same PSPRECOMP_ADHOC_NICK: every
    copy's [TTVS] ffa cards has each player at main+1. PSPRECOMP_TAGTEAM_VSSLOTDRV_OLD=1 with PSPRECOMP_TAGTEAM_VSOWNER_OLD=1 fails. (3) The members'
    host roster has no picks 3-5 with FIGHTERS 2 (their tag-in row's CPU settings were decoded as a 3rd pick, char 16): PSPRECOMP_TAGTEAM_XPLIMIT_OLD=1 fails.
    (4) Copy A's fighters at Lv 1 (TTREC_TESTLEVEL), the others Lv 100: each copy's line-up has A's cards at L1, the rest L100. PSPRECOMP_TAGTEAM_VSLVOWNER_OLD=1 fails."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--same-main', '--same-tag', '--secs', '25', '--slot', str(lock[0]), '--out', out, '--env-k', '1:PSPRECOMP_ADHOC_NICK=Twin', '--env-k', '2:PSPRECOMP_ADHOC_NICK=Twin',
           '--env-k', '0:PSPRECOMP_ADHOC_NICK=Low', '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTREC_TESTLEVEL=Low:31:1,Low:6:1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        cards = [l.split(':', 1)[1].split() for l in lines if '[TTVS] ffa cards' in l]
        last = cards[-1] if cards else []
        v.check(len(last) == 3 and all(c.endswith('+1') for c in last), 'copy %s: the VS cards show each player\'s main + 1 tag-in (%s)' % (side, ' '.join(last) or 'none'))
        lu = [l for l in lines if '[TTVS] line-up' in l]
        if lu: v.lines.append('  copy %s %s' % (side, lu[-1].strip()[:300]))
        # (4) copy A's fighters are Lv 1 (PSPRECOMP_TTREC_TESTLEVEL), the others' Lv 100; each card takes its owner's
        # block of the party data table, not the last block of that character.
        toks = re.findall(r'[SPR]\d+/([^#/|]+)#\d+/L(\d+)', lu[-1]) if lu else []
        mine = 'You' if side == 'A' else 'Low'
        bad = ['%s:L%s' % (nm, lv) for nm, lv in toks if (lv == '1') != (nm == mine)]
        v.check(bool(toks) and not bad, "copy %s: copy A's cards at Lv 1, the others at Lv 100 (%s)" % (side, ', '.join(bad) if bad else '%d cards' % len(toks)))
        if side != 'A':
            ro = [l.split('limit', 1)[1] for l in lines if "[FIGHTERS] host's roster" in l]
            v.check(bool(ro) and all(t.endswith('+0,0,0') for t in ro[-1].split(':', 1)[-1].split()), "copy %s: the host's roster has no picks 3-5 with FIGHTERS 2 (%s)" % (side, ro[-1].strip() if ro else 'no roster line'))
    return v.ok, v.lines



def check_mp_net_sidefill(a, out):
    """20 Dec (user, laptop host + Deck + RP6: "when I pressed X to start the fight from opponent info screen the game just disconnected", twice): the Deck's side
    queue held 4096 unread roster messages (channel 3, sent to it after its own roster exchange had finished), so every other message was dropped: the ready
    barrier's 'RY' / 'RA', so the Deck saw both peers "silent" until the group dropped. Each channel now keeps its newest 512 unread messages and cannot starve the
    others. Three copies, mp_menus ffa --battle; copy B starts with 4096 unread junk messages on channel 3 (test aid PSPRECOMP_ADHOC_TEST_SIDEFILL=3). Passes when
    the three reach the fight and B's ready barrier is done. PSPRECOMP_ADHOC_SIDEQ_OLD=1 (--env) fails it. The sender: the host's netcode choice at most
    15 times a second (it went out on every roster step call); PSPRECOMP_TTRB_AGREE_SPAM_OLD=1 fails that line."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '20', '--slot', str(lock[0]), '--out', out, '--env-k', '1:PSPRECOMP_ADHOC_TEST_SIDEFILL=3', '--env', ' '.join(['PSPRECOMP_CLOUD=0'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    lb = log_lines(os.path.join(out, 'run_B.log')) if os.path.exists(os.path.join(out, 'run_B.log')) else []
    v.check(any('SIDEFILL: 4096 unread' in l for l in lb), 'copy B: the test fill ran')
    v.check(any('[OWNSESSION] ready barrier' in l and ' done in ' in l for l in lb), 'copy B: its ready barrier is done')
    # the sender: the host's netcode choice ('TM') went out on every call of the roster step; now every 100 ms.
    rates = [float(m.group(1)) for side in 'ABC' if os.path.exists(os.path.join(out, 'run_%s.log' % side)) for l in log_lines(os.path.join(out, 'run_%s.log' % side))
             for m in [re.search(r'the netcode choice went out \d+ times in [\d.]+ s \(([\d.]+) a second\)', l)] if m]
    v.check(bool(rates) and max(rates) <= 15.0, "the host's netcode choice went out at most 15 times a second (%s)" % (', '.join('%.1f' % r for r in rates) or 'no line'))
    return v.ok, v.lines

def check_mp_extra_hud(a, out):
    """20 Dec (user, RP6 driving an extra: "the hud messing up for the extra issue ... almost like everything is shifted"; the Deck on 20 Dec too): on a machine whose
    fighter is an extra, the own big panel had no portrait star frame, assist gauge or EX gauge frame (they sat under the other panel). The widgets take their place
    every frame from retail's FUN_08A22CF0, which answered 0 for both sides once the extra was the local player; it now gives the panel-layout test's answer.
    Three copies, mp_menus ffa --battle --tag: the copy that drives an extra logs [HUDAGREE] agree (both tests the same for both sides, 15 s in).
    PSPRECOMP_TAGTEAM_HUDWIDGET_OLD=1 (--env) fails it. Also: no copy logs [ACOSLOG] (the 6 Dec acos diagnostic was on by default and filled the Android log buffer;
    PSPRECOMP_TT_ACOSLOG_OLD=1 fails that line)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '30', '--slot', str(lock[0]), '--out', out, '--press', 'A:22:0:100:hud;B:22:0:100:hud;C:22:0:100:hud', '--env', ' '.join(['PSPRECOMP_CLOUD=0'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    logs = {side: log_lines(os.path.join(out, 'run_%s.log' % side)) for side in 'ABC' if os.path.exists(os.path.join(out, 'run_%s.log' % side))}
    agree = [(side, l) for side, ls in logs.items() for l in ls if '[HUDAGREE]' in l]
    v.check(bool(agree), 'a copy that drives an extra checked its HUD (%s)' % (', '.join(side for side, _ in agree) or 'no [HUDAGREE] line'))
    bad = [side + ': ' + l.split('] ', 1)[-1].strip() for side, l in agree if ': agree:' not in l]
    v.check(bool(agree) and not bad, "the extra's own panel gets its frames and gauges: the layout and widget tests agree%s" % ('' if not bad else ' (' + '; '.join(bad) + ')'))
    ac = {side: sum('[ACOSLOG]' in l for l in ls) for side, ls in logs.items()}
    v.check(bool(ac) and not any(ac.values()), 'no [ACOSLOG] lines by default (%s)' % ', '.join('%s %d' % kv for kv in sorted(ac.items())))
    return v.ok, v.lines

def check_mp_rb_gewalk(a, out):
    """20 Dec (user: the Deck under 30 fps online and jerky when another player moves, a solid 90 offline): after a battle's first rollback the GE walked every
    CALL / JUMP target of every live display list (#236 part 2), +40-80 % render-thread time per frame for the rest of the battle (host rollback FFA list
    4.2-6.5 ms against 2.6-3.7 ms). Now only a list enqueued before the newest restore, or a target in a line an undo put back, is walked. Three copies,
    rollback tag FFA with fighting (mp_menus --fight, PSPRECOMP_TTROLLBACK=1): every copy's last [GE_WALK] line has at most 1 target walked in 10, and no list
    ran into data. PSPRECOMP_GE_LIVE_WALK_EVERY_OLD=1 (--env) fails the first line."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--fight', '--secs', '50', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TTROLLBACK=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy rollback free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    logs = {side: log_lines(os.path.join(out, 'run_%s.log' % side)) for side in 'ABC' if os.path.exists(os.path.join(out, 'run_%s.log' % side))}
    walk = {}
    for side, ls in logs.items():
        for l in ls:
            m = re.search(r'\[GE_WALK\] live-list CALL / JUMP targets after a restore: (\d+) walked .*?, (\d+) not walked', l)
            if m: walk[side] = (int(m.group(1)), int(m.group(2)))
    v.check(len(walk) == len(logs) and bool(logs), 'every copy rolled back and counted its live-list targets (%s)' % ', '.join('%s %d/%d' % (k, w, n) for k, (w, n) in sorted(walk.items())))
    v.check(bool(walk) and all(w * 10 <= w + n for w, n in walk.values()), 'at most 1 live-list target in 10 walked after a restore')
    gar = sum('[GE] a list ran into data' in l for ls in logs.values() for l in ls)
    v.check(gar == 0, 'no list ran into data (%d)' % gar)
    # the texture overflow heap's header: written before the battle, never by its first request (28 Dec: that one came in a guessed frame, the undo wiped the header, every later request failed). PSPRECOMP_TEXHEAP_LAZY_OLD=1 fails it.
    at = lambda ls, pat: next((i for i, l in enumerate(ls) if pat in l), 1 << 30)
    v.check(bool(logs) and all(at(ls, 'tag team texture overflow heap') < at(ls, 'battle setup done') for ls in logs.values()), 'the texture overflow heap is made before the battle')
    bad = sum('[MODELS] heap 0x04110000 alloc(' in l and 'FAILED' in l for ls in logs.values() for l in ls)
    v.check(bad == 0, 'no texture heap request failed (%d)' % bad)
    return v.ok, v.lines

def check_mp_rb_list_lead(a, out):
    """28 Dec (a phone at 30 fps: 6.5 ms of every rollback went into waiting for the drawing thread): the finished frame's list was handed over right before the check for
    late pads, so a rollback waited for the whole list. The frame end's wait now ends early by what the page flip and the list take. rollback_suite.py's net_100 (1v1, 30 fps
    both, random pads, SIMLAG 100,20,2) with every list 4 ms longer (PSPRECOMP_GE_SLOW=4:1:busy): on both copies a rollback waits under 3 ms for the GE, and no
    check between the copies differs. PSPRECOMP_ROLLBACK_LISTLEAD_OLD=1 (--env) fails it (~9 ms)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(['PSPRECOMP_GE_SLOW=4:1:busy'] + list(a.env_extra)))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'net_100', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'net_100_r0', 'run_%s.log' % side))
        w = [(int(m[1]), float(m[2])) for m in (re.search(r'\[ROLLBACK\] GE waits: (\d+) before restores \(([\d.]+) ms\)', l) for l in ls) if m]
        n, ms = w[-1] if w else (0, 0.0)
        v.check(n >= 50, 'copy %s: rollbacks ran (%d)%s' % (side, n, '' if n else ': ' + (r.stdout + r.stderr)[-200:].replace('\n', ' | ')))
        v.check(n > 0 and ms / n < 3.0, 'copy %s: a rollback waits %.2f ms for the GE (under 3)' % (side, ms / max(n, 1)))
        dif = [l for l in ls if re.search(r'\[ROLLBACK\] check at frame \d+ differs', l)]
        v.check(not dif, 'copy %s: no check differed%s' % (side, ': ' + dif[0][:160] if dif else ''))
        gar = sum('[GE] a list ran into data' in l or 'Hit command limit' in l for l in ls)
        v.check(gar == 0, 'copy %s: no list ran into data (%d)' % (side, gar))
    return v.ok, v.lines

def check_mp_ffa3_cards(a, out):
    """18 Dec (device test, three-player free-for-all, FIGHTERS 2): (1) "why does P3 have 2 tag-ins": the player whose main is a party member row (not the slot fighter) had
    that main among his reserve cards, so the VS card showed it again under TAG ([TTVS] ffa cards "8+2"); (2) "FFA is showing all enemies as one team, there should be a reserve
    for every enemy": the other players' reserves were one right row. Three copies, mp_menus ffa --tag: every copy's [TTVS] ffa cards has each player at main+1, and copy A's
    reserve HUD ([RESHUD]) has one right row per other player (2). PSPRECOMP_TAGTEAM_VSMAINRES_OLD=1 fails (1); PSPRECOMP_TAGTEAM_FFARES_OLD=1 with PSPRECOMP_TAGTEAM_FFATAG_OLD=1 fails (2) (with FFA tag-ins on, the KO-order rows are per player too).
    The host's players screen (18 Dec): the top row is not faded (ROWFADE_OLD), the seat chip is inside the plate (SEATCHIP_OLD), the face strips are cropped (FACECROP_OLD),
    and the host chimes when everybody is ready (READYCUE_OLD); each _OLD=1 fails its line. 18 Dec: the chime is not the back sound 2 (READYSE_OLD), the crop
    follows the strip's face (FACEX_OLD: Kain's from the middle), Cecil's strip is for100 (CECILFACE_OLD: Kain's for110)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '30', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        cards = [l.split(':', 1)[1].split() for l in lines if '[TTVS] ffa cards' in l]
        last = cards[-1] if cards else []
        v.check(len(last) == 3 and all(c.endswith('+1') for c in last), 'copy %s: the VS cards show each player\'s main + 1 tag-in (%s)' % (side, ' '.join(last) or 'none'))
        if side == 'A':
            look = [m for l in lines for m in [re.search(r'\[PSLOOK\] top row opacity ([\d.]+), seat chip from ([\d.]+) \(plate ([\d.]+)\), face (\d+) of 96', l)] if m]
            if v.check(bool(look), 'copy A: the players screen logged its top row ([PSLOOK])'):
                lk = look[-1]
                v.check(float(lk[1]) >= 0.99, 'copy A: the top row (the host) is not faded (opacity %s)' % lk[1])
                v.check(float(lk[2]) >= float(lk[3]) + 5.0, 'copy A: the seat chip starts after the plate\'s pointed end (%s, plate %s)' % (lk[2], lk[3]))
                v.check(int(lk[4]) < 96, 'copy A: the face strip is cropped to its box, not squeezed (%s of 96 px)' % lk[4])
            rd = [m.group(1) for m in (re.search(r'\[TTREADY\] everybody is ready.*\(sound (\d+)\)', l) for l in lines) if m]
            v.check(bool(rd) and rd[-1] != '2', "copy A (host): the chime when everybody was ready, not the back sound 2 ([TTREADY] sound %s)" % (rd[-1] if rd else 'none'))
            fc = [l for l in lines if '[FACECROP]' in l]
            fx = dict((int(m.group(1)), (m.group(2), int(m.group(3)))) for m in re.finditer(r' (\d+):(\w*):(\d+)', fc[-1].split(':', 1)[1])) if fc else {}
            mid = (96 - int(re.search(r'\] (\d+) of 96', fc[-1]).group(1))) // 2 if fc else 0
            v.check(24 in fx and fx[24][1] < mid, 'copy A: Kain\'s face crop starts left of the middle, where his face is (%s, middle %d)' % (fx.get(24), mid))
            yu = [x for x in fx.values() if x[0] == 'ten110']
            v.check(bool(yu) and yu[0][1] < mid, 'copy A: Yuna\'s face crop starts left of the middle, where her face is (%s, middle %d; 29 Dec: half a face)' % (yu[:1], mid))
            v.check(7 in fx and fx[7][0] == 'for100', 'copy A: Cecil\'s face strip is his own (for100), not Kain\'s for110 (%s)' % (fx.get(7),))
            rows = [l for l in lines if l.startswith('[RESHUD]') and 'rows:' in l and '(none)' not in l]
            nr = max((l.count(' R') for l in rows), default=0)
            v.check(nr >= 2, 'copy A: one reserve row per other player (most right rows %d, want 2; last: %s)' % (nr, rows[-1].strip() if rows else 'none'))
            bad = [x for l in rows for x in re.findall(r' [LR]-?\d+(#\d+/\d+)?:', l) if not x]
            v.check(rows and not bad, 'copy A: every reserve row has its player\'s badge, not his name (%s)' % (rows[-1].strip()[-90:] if rows else 'none'))   # PSPRECOMP_TAGTEAM_RESERVE_NAME_OLD=1 fails it
    return v.ok, v.lines


def check_mp_ctl_early(a, out, pro=False):
    """25 Dec (the host stuck on "Preparing for online battle..."): the host's thread is 200 ms late inside its group Create call. Another guest thread's pump must not run the
    "connected" handler before the game stored its waiting state (net+0x1658 = 10), or the host never listens. PSPRECOMP_ADHOC_CTLOWNER_OLD=1 (--env) fails it.
    pro: the same in PPSSPP compatible mode (psp_adhoc_pro.cpp), Extras on, to the fight: PSPRECOMP_PRO_PUMPHOOK_OLD=1 (--env) fails it (28 Dec: both waited for the skins for good)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_ADHOC_TEST_CREATE_STALL_MS=200:0123456789'] + list(a.env_extra))   # (battle groups: their names start with a digit)
    if pro:
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--net', 'pro', '--slot', str(lock[0]), '--secs', '10',
               '--out', out, '--env', env]
        r = subprocess.run(cmd, capture_output=True, text=True); lock[1].close()
        v.check(r.returncode == 0, 'PPSSPP mode: both copies reach the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + ((r.stdout + r.stderr).strip().splitlines() or [''])[-1]))
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2',
           '--stop-at', 'players', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'both copies reach the players screen (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stderr.strip().splitlines() or [''])[-1]))
    v.check(any('PtpListen(' in l for l in log_lines(os.path.join(out, 'run_A.log'))), 'the host listens for the guest')
    return v.ok, v.lines


def check_mp_ffa_tagmenu(a, out):
    """18 Dec (user: "FFA: why are tag-ins not allowed? put an option in battle lobby that has it on by default"): the plain online Free-for-all (no team assignment) has the
    tag-in menu by the lobby's TAG-IN rule (default Menu + KO). Two copies, mp_menus ffa --tag, TAGMENU_FREE: the host's lobby shows the TAG-IN row ([TTLOBBYROWS]), copy A's
    SELECT + Triangle at 9 s tags his reserve in (his toast says it went through) and both copies log the same [TAGMENU] tag-in line. PSPRECOMP_TAGTEAM_FFATAG_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TEST_LOBBYROWS=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--tag',
           '--secs', '30', '--tagmenu', '9:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    tagin = {}
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        if side == 'A':
            rows = [l for l in lines if '[TTLOBBYROWS]' in l and 'host 1' in l]
            v.check(any('TAG-IN' in l for l in rows), "copy A (host): the battle lobby offers the TAG-IN row (%s)" % (rows[-1].strip()[-90:] if rows else 'no rows line'))
            # the FFA rule for the tag rows (13-16) hid every row from 13 up, BANTER INTRO (18) too
            v.check(any('BANTER INTRO' in l for l in rows), "copy A (host): the battle lobby offers the BANTER INTRO row (%s)" % (rows[-1].strip()[-120:] if rows else 'no rows line'))
            toasts = [l for l in lines if '[TAGMENU]' in l and 'toast' in l]
            v.check(any(re.search(r'toast tagged in: ', l) for l in toasts), "copy A: the toast said his tag-in went through (%s)" % ('; '.join(t.strip()[-50:] for t in toasts) or 'no toast'))
        tagin[side] = [re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', l.strip()) for l in lines if '[TAGMENU]' in l and 'tags in' in l and 'toast' not in l]
        # no extras, the slot fighter is rebuilt: the big panel's portrait follows him
        rb = next(((i, m.group(1)) for i, l in enumerate(lines) for m in [re.search(r'\[TAGTEAM\] rebuild [0-9A-F]{8}: char \d+ -> (\d+)', l)] if m), None)
        v.check(rb is not None and any(re.search(r'side \d portrait -> char %s\b' % rb[1], l) for l in lines[rb[0]:]),
                'copy %s: the HUD portrait follows the tag-in (rebuilt as char %s)' % (side, rb[1] if rb else '?'))
    v.check(bool(tagin['A']) and tagin['A'] == tagin['B'], 'both copies logged the same tag-in (%s / %s)' % (tagin['A'][:1] or 'none', tagin['B'][:1] or 'none'))
    return v.ok, v.lines


def check_mp_ffa_bench_return(a, out):
    """21 Dec (user, Deck: "my kain tagged in and a cpu AI took it over then there was a desync"): online FFA with the tag-in menu: copy A tags his main out (SELECT + Triangle
    at 9 s, his own tag-in comes in, the main goes to the bench), the tag-in is KO'd at 18 s, and the slot's own tag-in is the main back from the bench. The slot call-in handed
    the slot to the side's next unfielded row's owner: nobody's (the main's row was fielded), so the AI drove it while A's pad stream went on: a desync. The main must come back
    on both copies ([TAGDUEL] ... comes back from the bench), the slot's handover after it goes to a player's pad, not the AI, and NETSYNC stays 0.
    PSPRECOMP_TAGTEAM_FFAHANDOVER_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_KOLIST=slot0:18', 'PSPRECOMP_TAGTEAM_FFA_TAGIN_FAST=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--tag',
           '--secs', '45', '--tagmenu', '9:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        out_l = [l for l in lines if '[TAGMENU]' in l and 'tags out' in l]
        v.check(bool(out_l), 'copy %s: the main tagged out by the menu (%s)' % (side, out_l[0].strip()[-80:] if out_l else 'none'))
        bi = next((i for i, l in enumerate(lines) if '[TAGDUEL]' in l and 'comes back from the bench' in l), None)
        v.check(bi is not None, 'copy %s: after the KO the main comes back from the bench' % side)
        ho = [l for l in lines[bi:] if '[TTLOCK]' in l and 'handover: slot' in l][:1] if bi is not None else []
        v.check(bool(ho) and "a player's pad" in ho[0], "copy %s: the slot goes to the player's pad, not the AI (%s)" % (side, ho[0].strip()[-60:] if ho else 'no handover'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (side, mm[-1] if mm else 'no NETSYNC line'))
    return v.ok, v.lines

def check_mp_tag_extra_back(a, out):
    """25 Dec (mp_tag_menu failed now and then: "gauges back (none)"): the mp_tag_menu layout; every fighter has 300 HP from 7 s, copy A tags out at 9 s, and his team's extra is KO'd at
    18 s, before the slot fighter: he comes back as an EXTRA. He must come back with the 300 HP and the gauges he left with, the same on every copy, NETSYNC 0 (he came back healed, with
    empty gauges). PSPRECOMP_TAGTEAM_BENCHEXTRA_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=7', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra0:18', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1',
                    'PSPRECOMP_TAGTEAM_CALLIN_DELAY=3', 'PSPRECOMP_TAGTEAM_SLOTCALLIN_DELAY=60'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1', '--secs', '45', '--on-stage', '4', '--tagmenu', '9:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tout = next((m for l in lines for m in [re.search(r"seat 0's (\S+) tags out \(hp (\d+) ", l)] if m), None)
        v.check(bool(tout) and any('CALLIN queued: %s ' % tout.group(1) in l for l in lines), 'copy %s: seat 0 tagged out and was called in as an extra (%s)' % (side, tout.group(0) if tout else 'no tag'))
        back = next((m for l in lines for m in [re.search(r'comes back from the bench as an extra with hp (\d+) of (\d+)', l)] if m), None)
        v.check(bool(back) and bool(tout) and back.group(1) == tout.group(2) and int(back.group(2)) > int(back.group(1)), 'copy %s: he came back with the HP he left with (%s)' % (side, back.group(0)[-20:] if back else 'healed'))
        gb = [re.sub(r't=[\d.]+s extra [0-9A-F]{8}: ', '', l.strip()) for l in lines if 'gauges from the bench:' in l and ' extra ' in l]
        v.check(bool(gb) and (first is None or gb == first), 'copy %s: his gauges came back, the same as on copy A (%s)' % (side, gb[0][-40:] if gb else 'none'))
        if first is None: first = gb
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_ffa_tagin_level(a, out, ko=False):
    """20 Dec (user, laptop at Lv 1 with Kain + Terra, everybody else the same two at Lv 100: "why does terra tag-in on laptop have so much hp? she should be lv 1 /
    tag-in menu shows the hp bar as low when they actually have full hp"): (1) the tag-in's rebuild took the owner record by character only (the side's last block
    of that character: another player's), (2) the bench bar's max HP was read after the rebuild had written the incoming fighter's. Three copies with the same main and
    tag-in (mirrors; copy C's members share A's side, as on the devices), copy A's tag-in at Lv 1 (TTREC_TESTLEVEL), its main at its save level, A tags in at 9 s through the menu: on every copy the tag-in's record is A's (level 1), and the fighter
    going out keeps his own max HP as the bench bar's max. PSPRECOMP_TAGTEAM_TAGINBLK_OLD=1 fails (1); PSPRECOMP_TAGTEAM_BENCHMAX_OLD=1 fails (2).
    ko=True (mp_ffa_tagin_level_ko): no menu; copy A's slot fighter is knocked out at 9 s (KOLIST slot0:9, FFA_TAGIN_FAST) and his own tag-in comes in by the KO call-in:
    the same record check (TAGINBLK_OLD fails it), no bench bar check."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TTREC_TESTLEVEL=Low:6:1'] + (['PSPRECOMP_TAGTEAM_KOLIST=slot0:9', 'PSPRECOMP_TAGTEAM_FFA_TAGIN_FAST=1'] if ko else []) + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--same-main', '--same-tag', '--secs', '30'] + ([] if ko else ['--tagmenu', '9:0:tri']) + ['--slot', str(lock[0]), '--out', out, '--env-k', '0:PSPRECOMP_ADHOC_NICK=Low', '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        if ko:
            k0 = next((i for i, l in enumerate(lines) if re.search(r'\[TAGTEAM\] t=[\d.]+s KO of slot', l)), None); k = None if k0 is None else k0 + 20000
            v.check(k0 is not None, 'copy %s: the slot fighter was knocked out' % side)
        else:
            k = next((i for i, l in enumerate(lines) if '[TAGMENU]' in l and 'tags in' in l and 'toast' not in l), None)
            v.check(k is not None, 'copy %s: the tag-in went through' % side)
            k0 = None if k is None else next((i for i in range(k, -1, -1) if 'SELECT released: tag-in' in lines[i]), k)   # the rebuild (and its record line) runs before the "tags in" line
        if k is None: continue
        recs = [l for l in lines[k0:k + 1] if re.search(r'\[TAGTEAM\] character record for char 6: ', l)]
        lv = [re.search(r'level (\d+)', l).group(1) for l in recs[:1] if re.search(r'level (\d+)', l)]
        v.check(lv == ['1'], "copy %s: the tag-in is built from copy A's own record, level 1 (%s)" % (side, recs[0].strip()[-90:] if recs else 'no record line'))
        if side == 'A' and not ko:
            b = [re.search(r'max HP (\d+), bench bar max (\d+)', l) for l in lines if 'goes to the bench: max HP' in l]
            b = [m for m in b if m]
            v.check(bool(b) and all(m.group(1) == m.group(2) for m in b), 'copy A: the fighter going out keeps his own max HP as the bench bar max (%s)' % ('; '.join('%s/%s' % m.groups() for m in b) or 'no line'))
    return v.ok, v.lines


def check_mp_ffa_tagin_mateside(a, out):
    """21 Dec (user, 3 humans + 3 CPUs FFA: "the game became unwinable because laptop never got their tag-in to spawn"): the laptop and the RP6 both played Kain + Terra, and
    with the CPUs the RP6's Kain extra stood on the laptop's game side. The laptop's slot fighter fell, and comms_next_entry credited the live Kain to the FIRST fielded Kain row (the
    laptop's), so the laptop's Terra row "waited for his fighter on the stage": no tag-in, and the slot went "out for good" with a reserve left (the battle could never end).
    Three mirror copies (same main, same tag-in) and 3 CPUs; copy A's slot fighter is knocked out at 9 s (KOLIST slot0:9). On every copy a same-character fighter
    stands alive on the fallen slot's side at the KO (the precondition), and the slot's own tag-in is booked ("his tag-in comes into the slot"), never "is out".
    PSPRECOMP_TAGTEAM_ONSTAGEOWNER_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=slot0:9', 'PSPRECOMP_TAGTEAM_FFA_TAGIN_FAST=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag', '--cpus', '3',
           '--same-main', '--same-tag', '--secs', '30', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        k = next((i for i, l in enumerate(lines) if re.search(r'\[TAGTEAM\] t=[\d.]+s KO of slot 0 fighter', l)), None)
        v.check(k is not None, 'copy %s: the slot fighter was knocked out' % side)
        if k is None: continue
        st = next((l for l in lines[k:k + 3000] if l.startswith('[STATE] ')), '')   # (the first state line after the KO: the fallen slot is down, the mate alive)
        m = re.search(r'\[slot\w (\w+) c(\d+) s(\d)', st)
        mate = bool(m) and any(int(hp) > 0 for (_, c, s, hp) in re.findall(r'\[(?:slot|extra)\w (\w+) c(\d+) s(\d) \([^)]*\) hp (-?\d+)', st) if c == m.group(2) and s == m.group(3) and _ != m.group(1))
        v.check(mate, 'copy %s: a fighter of the same character stood alive on the fallen slot\'s side (the precondition; %s)' % (side, st[:200]))
        tail = lines[k:k + 400]
        v.check(any('his tag-in comes into the slot' in l for l in tail) and not any(re.search(r'\[FFA\] t=[\d.]+s slot 0 \w+ is out', l) for l in tail), "copy %s: the fallen slot's own tag-in is booked (not 'out for good')" % side)
    return v.ok, v.lines


def check_mp_ffa_five(a, out):
    """21 Dec (user: "the lobby would not allow me to add 2 cpus, it was only 1 or 3" / "5 seats should be fine in FFA"): with 3 humans the host's ADD CPU TEAM went 1 -> 3 CPUs
    (a Free-for-all of five was skipped). Three copies, the host adds two CPU teams (--cpus 2, one ADD CPU TEAM press each): the players screen holds 2 CPU rows, the battle has
    five fighters on every copy (the [TTVS] ffa cards), NETSYNC 0. PSPRECOMP_TAGTEAM_FFA5_OLD=1 (--env) fails it (3 CPU rows, six fighters)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag', '--cpus', '2', '--ffa-teams', '6',
           '--secs', '30', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        if side == 'A':
            cp = [len(m.group(1).split()) for m in (re.search(r'\[CPUPLAN\] players screen CPU rows \(main/tag-in\): (.*)', l) for l in lines) if m]
            v.check(bool(cp) and cp[-1] == 2, 'copy A (host): the players screen holds 2 CPU rows (%s)' % cp[-3:])
        fm = [len(m.group(1).split()) for m in (re.search(r'\[TTVS\] ffa cards \(main\+reserves shown\): (.*)', l) for l in lines) if m]   # (one card per fighter)
        v.check(fm[-1:] == [5], 'copy %s: the battle has five fighters (%s)' % (side, fm[-1:]))
        mm = [int(m.group(1)) for m in (re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l) for l in lines) if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (side, mm[-1] if mm else 'no NETSYNC line'))
    return v.ok, v.lines


def check_mp_ffa_rowless(a, out):
    """27 Dec (user, five players online: "P5 cannot add its tag-in. it just shows up as none"): retail's party table has five rows a column; seats 1, 3 and 5 share one, so the
    sixth fighter (P5's tag-in) had no row: the players screen said None and he did not exist in the battle. Five copies, everybody picks a tag-in, copy E (its save's fighters at
    Lv 57) tags in at 12 s: every copy's screen has the rowless tag-in, all share the same record (level 57), the same order entry comes in on every copy from the owner's
    record, no 'NO owner record', NETSYNC 0. PSPRECOMP_TAGTEAM_ROWLESS_OLD=1 (--env) fails it. All five are on the stage (user: "I started a FFA with 5 devices, why is there
    only 4 fighters"): PSPRECOMP_TAGTEAM_STAGE5_OLD=1 fails that."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TAGMENU_CD=0', 'PSPRECOMP_TTREC_TESTLEVEL=' + ','.join('Xfive:%d:57' % c for c in range(1, 32))] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '5', '--tag', '--ffa-teams', '6',
           '--secs', '35', '--tagmenu', '12:4:tri', '--slot', str(lock[0]), '--out', out, '--env-k', '4:PSPRECOMP_ADHOC_NICK=Xfive', '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in 'ABCDE'}
    pk = [m.group(1) for m in (re.search(r'\[FFAROSTER\] my TAG-IN pick: char (\d+)', l) for l in L['E']) if m]
    tag = pk[-1] if pk else '0'
    ent = {}; hs = {}
    for c in 'ABCDE':
        fm = [m.group(1).split() for m in (re.search(r'\[TTVS\] ffa cards \(main\+reserves shown\): (.*)', l) for l in L[c]) if m]
        v.check(bool(fm) and len(fm[-1]) == 5 and all(x.endswith('+1') for x in fm[-1]), 'copy %s: five fighters, each with a tag-in (%s)' % (c, fm[-1:]))
        v.check(any(re.search(r"\[ROWLESS\] players screen: .* tag-in char %s has no row" % tag, l) for l in L[c]), "copy %s: the players screen has E's tag-in (char %s)" % (c, tag))
        sh = [l for l in L[c] if '[ROWLESS]' in l and 'records shared:' in l]
        v.check(bool(sh) and ('=char %s Lv57' % tag) in sh[-1], "copy %s: E's record is shared, level 57 (%s)" % (c, sh[-1].split('shared:')[-1].strip() if sh else 'none'))
        ent[c] = [re.sub(r'^.*?(char \d+ -> \d+) .*$', r'\1', l) for l in L[c] if re.search(r'\[TAGTEAM\] rebuild \w+: char \d+ -> \d+ ', l)]
        rc = [re.search(r"char %s: the owner's save record \(side \d, level (\d+), hash (\w+)" % tag, l) for l in L[c]]; rc = [m for m in rc if m]; hs[c] = rc[-1].groups() if rc else None
        no = [l for l in L[c] if 'NO owner record' in l]
        v.check(not no, 'copy %s: every fighter has its owner\'s record%s' % (c, '' if not no else ': ' + no[0][:120]))
        mm = [int(m.group(1)) for l in L[c] for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (c, mm[-1] if mm else 'no count'))
    v.check(any(e.endswith('-> %s' % tag) for e in ent['A']) and all(ent[c] == ent['A'] for c in 'BCDE'), "E's tag-in came into the fight, the same entries on every copy (%s)" % ent['A'])
    v.check(None not in hs.values() and len(set(hs.values())) == 1 and hs['A'][0] == '57', "every copy built him from the same record (level, hash): %s" % hs)
    return v.ok, v.lines


def check_mp_ffa_forfeit(a, out):
    """27 Dec (user: "I forfit the match on rp6 and everyone is still in, and for some reason they all control terra on their screen only"): retail's link check closed the match link
    of every copy as soon as one player had left the group; each went on offline and drove the first fighter. Four copies: D forfeits, then A (the room's host). B and C keep their
    link, their lock-step goes on together (NETSYNC 0) with their own fighters, and the match ends for both when one is out. PSPRECOMP_TTPAUSE_LINKCHECK_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    ff = lambda c, t: ';'.join('%s:%g:%s:120' % (c, t + 1.5 * i, k) for i, k in enumerate(('8', '40', '4000', '20', '4000')))
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '4', '--tag', '--ffa-teams', '6',
           '--secs', '60', '--press', ff('D', 10) + ';' + ff('A', 26), '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)' % r.returncode)
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in 'ABCD'}
    for c in 'AD':
        v.check(any('this player forfeits, the battle is left' in l for l in L[c]) and any('battle teardown' in l for l in L[c]), 'copy %s forfeited and left the battle' % c)
    for c, want in (('A', 1), ('B', 2), ('C', 2)):
        k = [i for i, l in enumerate(L[c]) if re.search(r"\[TTPAUSE\] frame \d+: \S+ forfeits: his fighters", l)]
        v.check(len(k) == want, 'copy %s saw %d forfeit(s) (%d wanted)' % (c, len(k), want))
        if c == 'A' or not k: continue
        late = L[c][k[0]:]
        bad = [l for l in late if 'left group' in l or 'the lock-step stops' in l or '[NETPAUSE]' in l]
        v.check(not bad, 'copy %s stays in the match%s' % (c, '' if not bad else ': ' + bad[0][:140]))
        ns = [int(m.group(1)) for l in L[c][k[-1]:] for m in [re.search(r'\[NETSYNC\] so far: frames compared (\d+), mismatched 0', l)] if m]
        v.check(len(ns) > 1 and ns[-1] > ns[0], 'copy %s: the lock-step goes on after both forfeits, no mismatch (%s)' % (c, ns[-3:]))
    return v.ok, v.lines


def check_mp_ffa_queue(a, out):
    """27 Dec (user: "there needs to be no limit"): a free-for-all of eight humans, everybody with a tag-in, low HP. Six fight at once; before, seats 7 and 8 never came in (rotation
    was for team modes only). Every copy: 8 seats of 8 teams, a waiting seat comes in once somebody has no fighter left, the same entries, no 'NO owner record', NETSYNC 0.
    PSPRECOMP_TAGTEAM_FFAQUEUE_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '8', '--tag', '--ffa-teams', '6', '--main-rights', '0,1,3,4,5,d0,d1,d3',
           '--secs', '150', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        subprocess.run(cmd, capture_output=True, text=True, timeout=1200)
    except subprocess.TimeoutExpired:
        v.check(False, 'mp_menus timed out')
    lock[1].close()
    S = 'ABCDEFGH'
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in S}
    rot = {}
    for c in S:
        v.check(any('[TEAMS] 8 players, 8 teams' in l for l in L[c]), 'copy %s: eight seats, every player for himself' % c)
        rot[c] = [int(m.group(1)) for m in (re.search(r'\[ROTATE\] t=[\d.]+s .*waiting seat (\d+) \(player', l) for l in L[c]) if m]
        no = [l for l in L[c] if 'NO owner record' in l]
        v.check(not no, 'copy %s: every fighter has its owner\'s record%s' % (c, '' if not no else ': ' + no[0][:120]))
        mm = [int(m.group(1)) for l in L[c] for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (c, mm[-1] if mm else 'no count'))
    stage = [int(m.group(1)) for l in L['A'] for m in [re.search(r'\[TEAMS\] fighter \w+ \(fid \d+, char \d+\) sits on seat (\d+)', l)] if m]; stage = set(stage[:6])   # (later lines: who came in)
    wait = set(range(8)) - stage   # (the join order decides who waits: the two slot players can have any seat)
    came = [int(m.group(1) or m.group(2)) for l in L['A'] for m in [re.search(r'\[ROTATE\] t=[\d.]+s seat (\d+) comes into slot|\[ROTATE\] t=[\d.]+s .*waiting seat (\d+) .* comes in$', l.rstrip())] if m]
    v.check(len(wait) == 2 and bool(rot['A']) and rot['A'][0] in wait, 'a waiting player is called in first (on stage at the start %s, called %s)' % (sorted(stage), rot['A']))
    v.check(bool(came), 'the called player is on the stage (seats %s)' % came)
    v.check(all(rot[c] == rot['A'] for c in S), 'the same on every copy (%s)' % rot)
    return v.ok, v.lines


def check_mp_extra_level(a, out):
    """20 Dec (user, tag-team FFA with 3+ players: the RP6's extra, Kain, had HP 1000 at a full bar on its big panel; the host played Prishe at Lv 57): the lobby's party table has no
    block for the extra's main (the table check read byte +0x3FB, the character of the first ability entry, which this block's list does not start with), so its record came from EACH machine's own
    save (another level, loadout and max HP on every copy). Now the block is taken (id byte +0x3DE).
    Three copies (mirrors), copy C (the extra's driver, main 29) at Lv 57 on its own save (TTREC_TESTLEVEL), A and B at their save level (1): on every copy the extra's max HP
    (actor +0x10B0, the [TAGTEAM] stats line) is the same and is not the Lv 1 value 1000, and every copy builds it from the owner's record (the same record hash, a loadout-derived value). PSPRECOMP_TAGTEAM_BLKID_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTREC_TESTLEVEL=Xtra:29:57'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--main-rights', '0,1,2', '--secs', '25', '--slot', str(lock[0]), '--out', out, '--env-k', '2:PSPRECOMP_ADHOC_NICK=Xtra', '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    mx = {}; hs = {}
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        st = [re.search(r'stats \w+: \+10A8 \d+ \d+ (\d+) ', l) for l in (log_lines(path) if os.path.exists(path) else []) if '[TAGTEAM] stats ' in l]
        st = [m for m in st if m]
        mx[side] = st[1].group(1) if len(st) > 1 else None   # (the second line of the pair: the extra's body)
        rc = [re.search(r"char 29: the owner's save record \(side \d, level (\d+), hash (\w+)", l) for l in (log_lines(path) if os.path.exists(path) else [])]
        rc = [m for m in rc if m]; hs[side] = rc[0].groups() if rc else None
    v.check(None not in mx.values() and len(set(mx.values())) == 1 and '1000' not in mx.values(), "the extra's max HP is the same on every copy and is not the Lv 1 value (%s)" % ', '.join('%s %s' % kv for kv in sorted(mx.items())))
    v.check(None not in hs.values() and len(set(hs.values())) == 1 and next(iter(hs.values()))[0] == '57', "every copy built the extra from the owner's record (level, hash): %s" % ', '.join('%s %s' % kv for kv in sorted(hs.items())))
    return v.ok, v.lines


def check_sp_tagin_camera(a, out):
    """28 Dec (user, RP6: "tag-ins still put the camera in the floor"), the offline tag menu through the real menus, 2 v 2: your CPU partner tags in at 15 s, as the fight starts
    (PSPRECOMP_TAGTEAM_TEST_CPUASK), then your SELECT + Triangle with the one going out counted as 12 m up (PSPRECOMP_TAGTEAM_TEST_TAGAIR), once the team's cooldown is over. While
    a newcomer loads, your camera is on screen: never at (0,0,0) and no [CAMNAN]. PSPRECOMP_TAGTEAM_REBUILD_VIEW_OLD=1 fails it (your own tag-in: the constructor's new lock
    block had no "on screen" mark; your partner's: his new block sat in your camera slot). And you arrive on the floor and do not drop through your pose with the camera after
    you (PSPRECOMP_TAGTEAM_ENTRFLOOR_OLD=1 fails it)."""
    v = Verdict()
    so, L = sp_solo_run(a, out, '2v2', ['--ev', 'tt.char main 15;tt.char tag 3', '--tag', '--fight', '30', '--tag-after', 'camera slot 0 holds another fighter'],   # (your own tag-in first starts the team's cooldown: no partner's then)
                        ['PSPRECOMP_TAGTEAM_TEST_TAGAIR=12', 'PSPRECOMP_TAGTEAM_TEST_CPUASK=15', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TEST_NO_AI=1'])   # (NO_AI: a foe hit the newcomer into the air)
    num = r'\(([-\d.]+),([-\d.]+),([-\d.]+)\)'
    rows = [(m.group(1), m.group(2), [float(x) for x in m.group(3, 4, 5)], [float(x) for x in m.group(6, 7, 8)]) for l in L
            for m in [re.search(r'\[REBCAM\] rebuild (\w+) (wait|after) \d+: fighter %s spot \S+ camera eye %s' % (num, num), l)] if m]
    own = next((m.group(1) for l in L for m in [re.search(r'\[REBCAM\] rebuild (\w+): on-screen mark: old block 1', l)] if m), None)
    mine = [r for r in rows if r[0] == own]; after = [r for r in mine if r[1] == 'after']
    mate = any(re.search(r'camera slot 0 holds another fighter', l) for l in L)
    if v.check(len(mine) - len(after) >= 3 and len(after) >= 30 and mate, 'your tag-in (%d wait frames, %d after) and one that shares your camera slot (%s) were logged%s'
               % (len(mine) - len(after), len(after), mate, ''.join(' | ' + x.strip() for x in so.splitlines() if 'NOT SEEN' in x))):
        dead = sum(max(map(abs, r[3])) < 0.5 for r in rows)
        v.check(dead == 0, 'the camera was never at the origin inside the floor (%d of %d frames)' % (dead, len(rows)))
        nan = sum('[CAMNAN] SetEye' in l for l in L)
        v.check(nan == 0, 'no NaN camera (%d [CAMNAN] lines)' % nan)
        marks = [int(m.group(1)) for l in L for m in [re.search(r'\[REBCAM\] rebuild \w+ wait .*, (\d+) on-screen cameras', l)] if m]
        v.check(marks and min(marks) >= 1, "you kept an on-screen camera while newcomers loaded (fewest %s)" % (min(marks) if marks else None))
        ys = [r[2][1] for r in after[:60]]   # (the drop came through the pose; later the fighter moves by his own moves)
        v.check(max(ys) - min(ys) <= 2.5, 'you arrived on the floor and stayed there (height %.1f to %.1f m)' % (min(ys), max(ys)))
    return v.ok, v.lines


def check_sp_tagin_lowfloor(a, out):
    """29 Dec: a tag-in over a lower part of the stage where nobody had stood yet (floor more than 2 m under every spot stood on so far) took that floor for a pit and put the
    newcomer at the nearest known spot, 49 m away. Lobby stage 5, the one going out counted as standing at -60.8,0,-16.7 (PSPRECOMP_TAGTEAM_TEST_TAGAT; the floor there is at
    about -15): the entrance is there, on that floor, and the newcomer is seen there. PSPRECOMP_TAGTEAM_ENTRPIT_OLD=1 fails it."""
    v = Verdict()
    so, L = sp_solo_run(a, out, '2v2', ['--ev', 'tt.char main 15;tt.char tag 3', '--tag', '--fight', '20'],
                        ['PSPRECOMP_TAGTEAM_TEST_TAGAT=-60.8,0,-16.7', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=5,0', 'PSPRECOMP_TEST_NO_AI=1'])
    num = r'\(([-\d.]+),([-\d.]+),([-\d.]+)\)'
    ent = [(m.group(1), [float(x) for x in m.group(2, 3, 4)], float(m.group(5))) for l in L
           for m in [re.search(r'\[REBCAM\] rebuild (\w+): entrance floor %s, .*floor query ([-\d.]+)' % num, l)] if m]
    if v.check(bool(ent), 'the tag-in and its entrance floor were logged%s' % ''.join(' | ' + x.strip() for x in so.splitlines() if 'NOT SEEN' in x)):
        who, p, q = ent[0]
        v.check(-20 < q < -10, 'the floor under the chosen spot is the lower one (%.1f)' % q)
        far = ((p[0] + 60.8) ** 2 + (p[2] + 16.7) ** 2) ** 0.5
        v.check(far <= 4 and abs(p[1] - q) <= 1, 'the entrance is on the floor under the one going out (%.1f m away, height %.1f, floor %.1f)' % (far, p[1], q))
        pos = [[float(x) for x in m.group(1, 2, 3)] for l in L for m in [re.search(r'\[REBCAM\] rebuild %s after \d+: fighter %s' % (who, num), l)] if m][:30]
        d = max((((r[0] + 60.8) ** 2 + (r[2] + 16.7) ** 2) ** 0.5 for r in pos), default=None)
        v.check(len(pos) >= 20 and d <= 6, 'the newcomer stands there (%d frames, at most %s m away)' % (len(pos), None if d is None else round(d, 1)))
    return v.ok, v.lines


def check_mp_tagin_camera(a, out):
    """20 Dec (user: "when I switch tag-ins the camera goes into the floor for a sec"): while a tag-in's rebuild waits for the new fighter (8+ lock-step frames), the fighter stood
    at the stage origin (the constructor zeroes the actor) and the camera chased it there, then snapped back. Two copies, mp_menus ffa --tag, copy A's SELECT + Triangle at 9 s:
    on A every [REBCAM] wait frame after the first has the fighter within 1.5 m of its spot, and the camera's look-at point stays within the first wait frame's distance
    (+2 m) of the spot through the wait and the 10 frames after the finish, and the eye stays 1 m or more above the fighter (the dive into the floor came at the finish). PSPRECOMP_TAGTEAM_REBUILD_HOLDPOS_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--tag',
           '--secs', '25', '--tagmenu', '9:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    path = os.path.join(out, 'run_A.log')
    lines = log_lines(path) if os.path.exists(path) else []
    num = r'\(([-\d.]+),([-\d.]+),([-\d.]+)\)'
    rows = []
    for l in lines:
        m = re.search(r'\[REBCAM\] rebuild \w+ (?:wait|after) (\d+): fighter %s spot %s camera eye %s at %s' % (num, num, num, num), l)
        if m:
            g = [float(x) for x in m.groups()]
            rows.append((int(g[0]), g[1:4], g[4:7], g[10:13], g[7:10]))   # (frame, fighter, spot, look-at, eye)
    v.check(len(rows) >= 3, 'copy A logged the rebuild wait (%d [REBCAM] frames)' % len(rows))
    if len(rows) >= 3:
        d = lambda p, q: math.dist(p, q)
        far = max(d(f, s) for _, f, s, _, _ in rows[1:])
        v.check(far <= 1.5, 'the tag-in stood on its spot while it loaded (farthest %.1f m, spot %s)' % (far, rows[0][2]))
        a0 = d(rows[0][3], rows[0][2]); a1 = max(d(r[3], r[2]) for r in rows)
        v.check(a1 <= a0 + 2.0, "the camera's look-at stayed by the spot (%.1f m at the first wait frame, farthest %.1f m through the wait and the finish)" % (a0, a1))
        low = min(r[4][1] - r[1][1] for r in rows)   # eye height above the fighter (the opt-out: 8 m BELOW him right after the finish)
        v.check(low >= 1.0, "the camera's eye stayed above the fighter (lowest %.1f m over him)" % low)
    return v.ok, v.lines


def check_mp_rb_start_stall(a, out):
    """20 Dec (Deck t4: ~5 s of 65-80 ms logic frames right after "rollback ready" in every tag rollback fight; host 42 ms): the non-sim write tasks (nsw, 0885C348 /
    088D15BC) copied and diffed all 56 MB of user RAM around each of their first 120 calls, for words only the page-scan engine replays (the journal re-simulates the flips).
    Two copies, rollback FFA --tag, 20 s: on both copies the two [PERF] windows after "rollback ready" have logic avg <= 8 ms (fix 2.7-3.8, opt-out 12-15 on the host). PSPRECOMP_ROLLBACK_NSW_JM_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--tag',
           '--secs', '20', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_BATTLE_FF='1'))   # real time: a sped-up fight is over before the second 5 s window
    lock[1].close()
    v.check(r.returncode == 0, 'the rollback free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        at = next((i for i, l in enumerate(lines) if 'rollback ready' in l), None)
        v.check(at is not None, 'copy %s: rollback started' % side)
        if at is None:
            continue
        avg = [float(m.group(1)) for m in (re.search(r'\[PERF\].*\| logic avg ([\d.]+)', l) for l in lines[at:]) if m][:2]
        v.check(len(avg) == 2 and max(avg) <= 8.0, 'copy %s: the logic frames after the rollback start stayed short (logic avg %s ms, max 8)' % (side, avg))
    return v.ok, v.lines


def _mp_soak(a, out, args, what):
    """(20 Dec) run mp_soak3.py (copies played like people: turning-stick walks, attacks, guards, L switches, tag-ins; the "phone" copies on a lagged link) and judge its exit."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_soak3.py'), '--work', os.path.abspath(a.work), '--out', out, '--slot', str(lock[0])] + args + ['--env', ' '.join(a.env_extra)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    for l in r.stdout.splitlines(): v.lines.append('  ' + l[:220])
    v.check(r.returncode != 2, '%s: every copy reached the fight and fought 600+ frames' % what)
    v.check(r.returncode != 3, '%s: every copy ended the battle and none stalled for a whole 5 s window 3+ times' % what)
    v.check(r.returncode in (0, 3), '%s: no copy logged a NETSYNC DESYNC or a mismatched frame' % what)
    for c in 'ABCDEFGHIJKLMNOP':
        p_ = os.path.join(out, 'run_%s.log' % c)
        if not os.path.exists(p_): break
        w = [l for l in log_lines(p_) if 'WARNING: rebuild of' in l and 'guessed words' in l]
        v.check(not w, 'copy %s: no rebuild ran in a pass with guessed words%s' % (c, (': ' + w[0][:160]) if w else ''))
        # a list built before a rollback and drawn after it called into a body's rebuilt model blocks (PSPRECOMP_ROLLBACK_LISTLATE_OLD=1 fails it)
        gar = sum('[GE] a list ran into data' in l and 'live list' in l for l in log_lines(p_))
        v.check(gar == 0, 'copy %s: no drawn list ran into data (%d)' % (c, gar))
    return v.ok, v.lines


def check_mp_soak_ffa3(a, out):
    """20 Dec (user: "im just playing the game normally and finding all these issues you should be able to automatically find"): three copies, rollback FFA with tag-ins,
    every copy plays a seeded random script for 180 s (mp_soak3.py), copy C lagged 120 ms +-60, 8 % loss, A / B lag only C's packets. NETSYNC 0 on every copy; no rebuild
    in a guessed pass. Before the TAGIN_HOLD fix 4 of 5 runs split at a tag-in (the rebuild ran in a re-simulated pass on guesses, the next rollback crossed it);
    PSPRECOMP_TAGTEAM_TAGIN_HOLD_OLD=1 fails it (seeds 100-103)."""
    return _mp_soak(a, out, ['--n', '3', '--mode', 'ffa', '--secs', '180', '--seed', '100'], '3-copy FFA soak')


def check_mp_fxpool_fifo(a, out):
    """20 Dec (s18, class 2 of the soaks): the effect-handle pool is LIFO, so an effect that only one copy plays (the local human's Target Indicator) took a handle a
    projectile still polled, and that projectile lived on one copy only. netplay.cpp fxpool: a freed handle goes to the bottom of the free stack in online battles.
    Three copies, rollback FFA soak for 90 s with PSPRECOMP_FXPOOL_LOG=1: copy A logs 20+ frees and no free leaves the freed handle on top (next to be handed out).
    PSPRECOMP_FXPOOL_FIFO_OLD=1 fails it (every free leaves it on top)."""
    a2 = argparse.Namespace(**vars(a)); a2.env_extra = list(a.env_extra) + ['PSPRECOMP_FXPOOL_LOG=1']
    ok_, lines = _mp_soak(a2, out, ['--n', '3', '--mode', 'ffa', '--secs', '90', '--seed', '118'], '3-copy FFA soak (effect pool)')
    v = Verdict(); v.ok, v.lines = ok_, lines
    p_ = os.path.join(out, 'run_A.log')
    fr = [m for m in (re.search(r'\[FXPOOL\] f\d+ free ([0-9A-F]{8}) count (\d+) next ([0-9A-F]{8})', l) for l in (log_lines(p_) if os.path.exists(p_) else [])) if m]
    top = [m.group(0) for m in fr if int(m.group(2)) > 1 and m.group(1) == m.group(3)]
    v.check(len(fr) >= 20, 'copy A: %d effect-handle frees logged (20+)' % len(fr))
    v.check(not top, 'copy A: no free left the freed handle next in line%s' % ((' (%d did: %s)' % (len(top), top[0])) if top else ''))
    return v.ok, v.lines


def check_mp_fxpool_room(a, out):
    """28 Dec (mp_soak_teams10: emitters split at 2350, one copy of ten): retail's 64 effect handles ran out with six fighters. An effect without a handle is dropped, how
    many are in use depends on the viewer, so a projectile lost its effect on one copy only and lived on there. netplay.cpp fxpool: team battles have 256 handles and 256
    play records. Three copies, rollback FFA soak for 90 s, copy B's viewer holds 60 of each (PSPRECOMP_FXPOOL_TEST_TAKE). Passes when the soak is clean and no copy
    dropped an effect. PSPRECOMP_FXPOOL_64_OLD=1 (--env) makes it fail."""
    a2 = argparse.Namespace(**vars(a)); a2.env_extra = list(a.env_extra) + ['PSPRECOMP_FXPOOL_LOG=1']
    ok_, lines = _mp_soak(a2, out, ['--n', '3', '--mode', 'ffa', '--secs', '90', '--seed', '118', '--env-k', '1:PSPRECOMP_FXPOOL_TEST_TAKE=60'], '3-copy FFA soak (effect pool room)')
    v = Verdict(); v.ok, v.lines = ok_, lines
    for c in 'ABC':
        p_ = os.path.join(out, 'run_%s.log' % c); ls = log_lines(p_) if os.path.exists(p_) else []
        fr = [m for m in (re.search(r'\[FXPOOL\] .*fewest free (handles|play records) so far: (\d+) of (\d+)', l) for l in ls) if m]
        low = {k: min([int(m.group(2)) for m in fr if m.group(1) == k] or [-1]) for k in ('handles', 'play records')}
        drop = [l for l in ls if l.startswith('[FXPOOL]') and 'an effect is dropped' in l]
        v.check(low['handles'] >= 0 and low['play records'] >= 0, 'copy %s: fewest free: %d handles, %d play records' % (c, low['handles'], low['play records']))
        v.check(not drop, 'copy %s: no effect was dropped%s' % (c, (' (%s)' % drop[0][:120]) if drop else ''))
    return v.ok, v.lines


def check_mp_rb_sndowner(a, out):
    """28 Dec (one copy froze for good, 1 fight in ~40, open since 20 Dec): a sound keeps a pointer to its owner's volume record; when a rollback undid the owner, the sound
    task wrote into whatever lay there next, and in a thrown object's list link that hung the game when the object was destroyed. rollback.cpp drop_dead_owners: such a
    sound lets go. Three copies, rollback FFA soak for 45 s, PSPRECOMP_ROLLBACK_TEST_SNDOWNER=1 (after a rollback every playing sound's owner is a thrown object's link):
    the task never writes there. PSPRECOMP_ROLLBACK_SNDOWNER_OLD=1 fails it."""
    a2 = argparse.Namespace(**vars(a)); a2.env_extra = list(a.env_extra) + ['PSPRECOMP_ROLLBACK_TEST_SNDOWNER=1']
    ok_, lines = _mp_soak(a2, out, ['--n', '3', '--mode', 'ffa', '--secs', '45', '--seed', '118'], '3-copy FFA soak (sound owners)')
    v = Verdict(); v.ok, v.lines = ok_, lines
    for c in 'ABC':
        p_ = os.path.join(out, 'run_%s.log' % c); ls = log_lines(p_) if os.path.exists(p_) else []
        n = sum('[SNDOWNER] test:' in l and 'sounds given the link' in l for l in ls); bad = [l for l in ls if '[SNDOWNER] test:' in l and 'the sound task wrote' in l]
        v.check(n >= 3, 'copy %s: %d rollbacks with a thrown object and a playing sound (3+)' % (c, n))
        v.check(not bad, 'copy %s: the sound task left the object alone%s' % (c, (' (%d writes: %s)' % (len(bad), bad[0][:140])) if bad else ''))
    return v.ok, v.lines


def check_mp_heaphdr(a, out):
    """20 Dec (soak8 seed 117, class 2b of the soaks: emitters split ~1375): the handle heaps' header words (sound heap 0x09B4CF80, effect pool 0x09B4D420: list
    head, next id) sit in a live sound line, so they were never undone and LiveKeep put them back after a re-simulation: a tag-in rebuild re-simulated after a held
    tag-in kept its blocks while the next id went back, the next character load got an effect package id another live block had, overwrote that package, and its
    projectiles were never made on one copy. rollback.cpp hhw: the ten header words follow the journal. Three copies, rollback FFA soak for 75 s, seed 117: the soak
    is clean, no copy logs a duplicated heap id ([SNDHEAP] / [FXHEAP] DUP) and the sound heap never runs dry (Open C: "sound heap free 0 KB" after a tag-in load, alloc
    FAILED). PSPRECOMP_ROLLBACK_HEAPHDR_OLD=1 fails it (20 Dec: emitters DESYNC at 1260, 3-5 DUPs a copy, sound heap 0 KB after load_character(14), 6 allocs FAILED)."""
    ok_, lines = _mp_soak(a, out, ['--n', '3', '--mode', 'ffa', '--secs', '75', '--seed', '117'], '3-copy FFA soak (heap headers)')
    v = Verdict(); v.ok, v.lines = ok_, lines
    dup, dry = [], []
    for c in 'ABC':
        p_ = os.path.join(out, 'run_%s.log' % c)
        ll = log_lines(p_) if os.path.exists(p_) else []
        dup += [c + ': ' + l.strip() for l in ll if re.search(r'\[(SND|FX)HEAP\] DUP', l)]
        dry += [c + ': ' + l.strip() for l in ll if 'sound heap alloc(' in l and 'FAILED' in l or 'sound heap free 0 KB' in l]
    v.check(not dup, 'no duplicated heap id%s' % ((' (%d: %s)' % (len(dup), dup[0][:160])) if dup else ''))
    v.check(not dry, 'the sound heap never ran dry (Open C)%s' % ((' (%d: %s)' % (len(dry), dry[0][:160])) if dry else ''))
    return v.ok, v.lines


def _no_vram_for_10():
    """The SKIPPED verdict when this GPU cannot hold ten copies, else None."""
    try: vram = max(int(x) for x in subprocess.run(['nvidia-smi', '--query-gpu=memory.total', '--format=csv,noheader,nounits'], capture_output=True, text=True).stdout.split())
    except (OSError, ValueError): return None   # (no NVIDIA GPU to ask: run it)
    if vram >= 8000:
        return None
    v = Verdict(); v.note('SKIPPED: 10 copies need about 7.5 GB of GPU memory, this GPU has %.1f GB (run it on the desktop)' % (vram / 1024))
    return v.ok, v.lines


def check_mp_group5v5(a, out, rb=False):
    """28 Dec (user: "is there a regression that runs a full retail 5v5 group battle with 10 players?"): ten copies, all human, the plain retail Group Battle (tools/mp_group5v5.py):
    five a party, every fight ended by a knockout with the losing slot alternating (9 fights, everybody fights), every copy names the same loser and pair, the retail tally screen at the
    end with the right rows, left with Cross, no desync. Rollback variant: mp_group5v5_rb. --env PSPRECOMP_NETLINK_TEST_KO_SKIP=3 (fight 3's KO not applied) fails it. TT_GROUP_N=4 = the
    same walk as 2v2 (development: no 10 copies needed)."""
    n = int(os.environ.get('TT_GROUP_N', '10'))
    skip = _no_vram_for_10() if n > 4 else None
    if skip:
        return skip
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=%d' % rb] + list(a.env_extra)
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_group5v5.py'), '--work', os.path.abspath(a.work), '--out', out, '--n', str(n),
                        '--slot', str(lock[0]), '--env', ' '.join(env)], capture_output=True, text=True)
    lock[1].close()
    lines = r.stdout.splitlines()
    v.lines = lines if r.returncode in (0, 1) and lines else lines + r.stderr[-1500:].splitlines()
    v.check(r.returncode == 0, 'the %dv%d Group Battle was played to its tally screen (rc %d)' % (n // 2, n // 2, r.returncode))
    on = [c for c in 'ABCDEFGHIJ'[:n] if any('(rollback)' in l for l in log_lines(os.path.join(out, 'run_%s.log' % c)))]   # (a fighter's battle start says it)
    v.check(len(on) == (n if rb else 0), 'rollback %s: copies that fought with it: %s' % ('on' if rb else 'off', ''.join(on) or 'none'))
    return v.ok, v.lines


def check_mp_soak_teams10(a, out):
    """20 Dec (user: "rollback suite should have a 10 player custom team test as well, that is the real stress test"): ten copies, Custom Teams (5 v 5, copies alternate
    team 0 / 1, 12 seats: the stage holds its fighters, the rest wait and come in by rotation / tag-in), rollback on, every copy plays a seeded random script for 180 s,
    copies E and J on a lagged link. NETSYNC 0 on every copy; no rebuild in a guessed pass. Needs a GPU that holds 10 copies (~750 MB VRAM each): run it on the
    desktop with MP_VIDEODRIVER=wayland (20 Dec t10: CLEAN, 10 copies, 3 tag-ins each); on the host's 6 GB card the battle stays in the intro and the soak says NOFIGHT."""
    skip = _no_vram_for_10()
    if skip:
        return skip
    return _mp_soak(a, out, ['--n', '10', '--mode', 'teams', '--lagged', '4,9', '--secs', '180', '--seed', '200'], '10-copy Custom Teams soak')


def check_mp_rb_tagin_guessed(a, out):
    """20 Dec (user, RP6 on mobile data through the relay: "desync on tag-in AGAIN. rp6 still thinks kain is in"): the tag-in ran in the pass that asked for it, and that
    pass could be a guessed one; its rebuild is not undone by a rollback, so the re-simulated asking frame was refused ("busy (his own rebuild ...)"), the memory went back
    to the old fighter and the copies split. Two copies, rollback FFA, copy A tags in at 20 s (past the rollback warm-up) and copy B guesses his SELECT let go one frame early (TTRB_MISPREDICT_TAGIN), so B asks the tag-in in a guessed pass that the real word rolls back:
    both copies log the same tag-in, no copy refuses it as busy with its own rebuild, NETSYNC 0 mismatched. PSPRECOMP_TAGTEAM_TAGIN_DEFER_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1',
                    'PSPRECOMP_TTRB_MISPREDICT_TAGIN=1', 'PSPRECOMP_TTRB_MISPREDICT_DEPTH=2'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--tag',
           '--secs', '50', '--tagmenu', '20:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the rollback free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    tagin = {}
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tagin[side] = [re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', l.strip()) for l in lines if '[TAGMENU]' in l and 'tags in' in l and 'toast' not in l]
        if side == 'B':
            aid = [l for l in lines if 'SELECT guessed let go one frame early' in l]
            v.check(bool(aid), "copy B: the tag-in was asked in a guessed pass (MISPREDICT_TAGIN: %s)" % (aid[0].strip()[-90:] if aid else 'never fired'))
        busy = [l for l in lines if 'refused: busy (his own rebuild' in l]
        v.check(not busy, 'copy %s: no tag-in refused as busy with its own rebuild (%s)' % (side, busy[0].strip()[-110:] if busy else 'none'))
        lm = [float(m.group(1)) for l in lines for m in [re.search(r'\[ROLLBACK\] task [0-9A-F]+ learning: max ([0-9.]+) ms per call', l)] if m]
        v.check(not lm or max(lm) < 4.0, 'copy %s: the rollback page learning costs at most %s ms per call after the warm-up (under 4)' % (side, max(lm) if lm else 'none: not run'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    v.check(bool(tagin['A']) and tagin['A'] == tagin['B'], 'both copies logged the same tag-in (%s / %s)' % (tagin['A'][:1] or 'none', tagin['B'][:1] or 'none'))
    return v.ok, v.lines


def check_mp_rb_rebuild_guessed(a, out):
    """20 Dec (10-copy Custom Teams z228_41, copy B a motion step ahead at 1338): an extra's rebuild finish (PLACE, START_ACTION, the job dropped: host-side) ran in a
    guessed pass and the late word rolled back across it. Two copies, rollback FFA, copy A tags in at 20 s; copy B guesses A's word wrong in the frames the rebuild's
    finish is due (TTRB_MISPREDICT_REBUILD, depth 2), so the finish comes in a guessed pass: it must be held ([TTLOCK] ... held until they are real), no copy logs
    "finishes in a pass with guessed words", both log the same tag-in, NETSYNC 0 mismatched. PSPRECOMP_TTLOCK_REBUILD_CONFIRM_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1',
                    'PSPRECOMP_TTRB_MISPREDICT_REBUILD=1', 'PSPRECOMP_TTRB_MISPREDICT_DEPTH=2', 'PSPRECOMP_NETSYNC_RING=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--tag',
           '--secs', '50', '--tagmenu', '20:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the rollback free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    tagin = {}
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tagin[side] = [re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', l.strip()) for l in lines if '[TAGMENU]' in l and 'tags in' in l and 'toast' not in l]
        if side == 'B':
            aid = [l for l in lines if 'MISPREDICT_REBUILD' in l]
            v.check(bool(aid), "copy B: a guessed word where the rebuild's finish is due (MISPREDICT_REBUILD: %s)" % (aid[0].strip()[-90:] if aid else 'never fired'))
        bad = [l for l in lines if 'WARNING: rebuild of' in l and 'finishes in a pass with guessed words' in l]
        v.check(not bad, 'copy %s: no rebuild finishes in a pass with guessed words (%s)' % (side, bad[0].strip()[-110:] if bad else 'none'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    v.check(bool(tagin['A']) and tagin['A'] == tagin['B'], 'both copies logged the same tag-in (%s / %s)' % (tagin['A'][:1] or 'none', tagin['B'][:1] or 'none'))
    return v.ok, v.lines

def check_mp_rb_bshot_rec(a, out):
    """20 Dec (mp_rb_tt_hostexact ffa: g_xbreak_show differed at the start of a re-simulated frame): breakshot_poll's last-seen damage-handler states were a static
    outside the rollback record and it ran in the drawn-only passes too, so a re-simulation saw the first pass's state, the slot-flash break edge did not fire again
    and the recorded flash time came out different. Teams 2v2 via tools/mp_fast.py with tag rollback, forced rollbacks on the host (FORCE=7 + FORCE_HOSTONLY),
    PSPRECOMP_ROLLBACK_STARTDIFF=1 and PSPRECOMP_TAGTEAM_TEST_SLOTFLASH=1 (every slot fighter's break takes that branch): passes when the fight ran, a break
    flashed and no re-simulated frame started with another host record. PSPRECOMP_TAGTEAM_BSHOT_REC_OLD=1 fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1',
           'PSPRECOMP_ROLLBACK_STARTDIFF=1', 'PSPRECOMP_TAGTEAM_TEST_SLOTFLASH=1', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '120',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(os.path.exists(os.path.join(out, 'run_A.log')), 'team2: the fight ran (rc %d)' % r.returncode)
    ls = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    fl = [l for l in ls if 'broke off its big panel: flash on its small panel' in l]
    v.check(bool(fl), 'copy A: a slot fighter break flashed its small panel (%d)' % len(fl))
    bad = [l for l in ls if 'host-side bytes at the start of re-simulated frame' in l]
    v.check(not bad, 'copy A: every re-simulated frame started with its first pass\'s host record (%d differ%s)' % (len(bad), ': ' + bad[0].strip()[:160] if bad else ''))
    return v.ok, v.lines

def check_mp_rb_brkdrop_view(a, out):
    """20 Dec (mp_rb_tt_hostexact team2: a re-simulated frame started with a slot fighter in g_brkdrop_slot that its first pass did not have): the set of slot fighters
    whose BREAK word was kept off the big panel is the panel's mirror; the HUD update (break_word_reconcile, live passes only) erases from it, so it is view state and not in
    the rollback record. Teams 2v2 via tools/mp_fast.py with tag rollback, forced host rollbacks (FORCE=7 + FORCE_HOSTONLY), PSPRECOMP_ROLLBACK_STARTDIFF=1 and the test aid
    PSPRECOMP_TAGTEAM_TEST_BRKDROP=1 (every 20th HUD reconcile toggles a key no actor has in the set): passes when the fight ran, rollbacks ran and no re-simulated frame
    started with another host record. PSPRECOMP_TTRB_BRKDROP_OLD=1 fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1', 'PSPRECOMP_ROLLBACK_STARTDIFF=1',
           'PSPRECOMP_TAGTEAM_TEST_BRKDROP=1'] + list(a.env_extra)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '90',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(os.path.exists(os.path.join(out, 'run_A.log')), 'team2: the fight ran (rc %d)' % r.returncode)
    ls = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    redo = [l for l in ls if '[ROLLBACK] REDO frames' in l]
    v.check(len(redo) >= 20, 'copy A: forced rollbacks ran (%d)' % len(redo))
    bad = [l for l in ls if 'host-side bytes at the start of re-simulated frame' in l]
    v.check(not bad, 'copy A: every re-simulated frame started with its first pass\'s host record (%d differ%s)' % (len(bad), ': ' + bad[0].strip()[:160] if bad else ''))
    return v.ok, v.lines

def check_mp_rb_force_strict(a, out):
    """20 Dec (ffa_rb_0 r1: the host's lock-step stopped at a mid-battle KO and B left after 30 s): the plain forced-rollback test aid (PSPRECOMP_ROLLBACK_FORCE)
    rolled back over the start of a KO finish, frames the tag lock-step delivers with every word real, so no late word can ever reach them. Re-running them was
    not exact (VERIFY) and the frame counter went back 7 frames. In a tag battle the test now rolls back only over guessable frames (rollback.cpp
    force_strict_ok). Teams 2v2 via tools/mp_fast.py, FORCE=7 + FORCE_HOSTONLY, 120 s: passes when the fight ran, the host logged forced rollbacks it did not
    take, and no forced rollback crossed a strict frame. PSPRECOMP_ROLLBACK_FORCE_STRICT_OLD=1 fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1'] + list(a.env_extra)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '120',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    p = os.path.join(out, 'run_A.log')
    ls = log_lines(p) if os.path.exists(p) else []
    v.check(any('[TTLOCK] frame' in l and 'rollback ready' in l for l in ls), 'host: the fight ran with rollback (rc %d)' % r.returncode)
    sk = [int(m.group(1)) for m in (re.search(r'\[ROLLBACK\] forced rollbacks: (\d+) not taken', l) for l in ls) if m]
    v.check(bool(sk) and sk[-1] > 0, 'host: forced rollbacks over strict frames were not taken (%s)' % (sk[-1] if sk else 'no line'))
    x = [l for l in ls if l.startswith('[ROLLBACK] test: forced over frames')]
    v.check(not x, 'host: no forced rollback re-ran a strict frame (%d%s)' % (len(x), ': ' + x[0].strip()[:120] if x else ''))
    return v.ok, v.lines


def check_mp_rb_fxcull(a, out):
    """20 Dec (team2 forced-rollback soaks: `emitters` split in about half the 120 s fights): the effect cull test FUN_088A6DA0 hid and paused an effect the LOCAL
    camera could not see (hidden: the per-instance step returns early; paused: dt 0) and resumed it when seen. Each copy has its own camera, so an effect ran
    longer on one copy, and a projectile that lives while its effect plays outlived the other copies' (emitter freed 1-30 frames later). Online, the cull test
    now counts every effect as in view (netplay.cpp fxcull). Teams 2v2 via tools/mp_fast.py with tag rollback and forced rollbacks on the host (FORCE=7 + FORCE_HOSTONLY): passes when the
    fight ran, both copies counted every effect as in view ([FXCULL]) and NETSYNC never saw a split. PSPRECOMP_FXCULL_OLD=1 fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1',
           'PSPRECOMP_NETSYNC_RING=1'] + list(a.env_extra)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '120',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    for c in 'AB':
        p = os.path.join(out, 'run_%s.log' % c)
        ls = log_lines(p) if os.path.exists(p) else []
        v.check(any('[NETSYNC] so far: frames compared' in l for l in ls), 'copy %s: the fight ran and was compared (rc %d)' % (c, r.returncode))
        v.check(any(l.startswith('[FXCULL] online battle') for l in ls), 'copy %s: effects were culled by the local camera (no [FXCULL] line)' % c)
        d = [l for l in ls if '[NETSYNC] DESYNC' in l]
        v.check(not d, 'copy %s: no split (%d DESYNC lines%s)' % (c, len(d), ': ' + d[0].strip()[:150] if d else ''))
    return v.ok, v.lines

def check_mp_rb_fxlist(a, out, aid='PSPRECOMP_ROLLBACK_TEST_SNDSHARE=1'):
    """22 Dec (forced ffa_rb_0: `emitters` split, 1 fight in 12): a voice that ends has the sound thread clear the sound slot in its owner. An effect handle's last slot
    shares its 64-byte line with the effect list's next pointer, and a line another thread had also written was never undone: after a rollback the list ended early, the
    effects behind the gap never ended, the 64 handles ran out and later attacks had no effects. Teams 2v2 with forced rollbacks and PSPRECOMP_ROLLBACK_TEST_SNDSHARE=1 (that
    line counts as written by the sound thread in every frame): passes when no effect list breaks ([FXLIST]) and NETSYNC sees no split. PSPRECOMP_ROLLBACK_SNDSHARE_OLD=1 fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_NETSYNC_RING=1',
           'PSPRECOMP_FXLIST_CHECK=1', aid] + list(a.env_extra)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '90',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    for c in 'AB':
        p = os.path.join(out, 'run_%s.log' % c)
        ls = log_lines(p) if os.path.exists(p) else []
        v.check(any('[NETSYNC] so far: frames compared' in l for l in ls), 'copy %s: the fight ran and was compared (rc %d)' % (c, r.returncode))
        v.check(any('[FXLIST] effect list check on' in l for l in ls), 'copy %s: the effect list check ran' % c)
        n = max([int(m.group(1)) for l in ls if l.startswith('[ROLLBACK]') for m in [re.search(r'(\d+) rollbacks, \d+ frames re-simulated', l)] if m] or [0])
        v.check(n >= 40, 'copy %s: rollbacks happened (%d, need 40)' % (c, n))
        b = [l for l in ls if '[FXLIST]' in l and ' broken: ' in l]
        v.check(not b, 'copy %s: no effect list broke (%d%s)' % (c, len(b), ': ' + b[0].strip()[:200] if b else ''))
        d = [l for l in ls if '[NETSYNC] DESYNC' in l]
        v.check(not d, 'copy %s: no split (%d DESYNC lines%s)' % (c, len(d), ': ' + d[0].strip()[:150] if d else ''))
    return v.ok, v.lines

def check_mp_rb_fxlist_task(a, out):
    """22 Dec (forced ffa_rb_0 again, 1 fight in 12): as mp_rb_fxlist, but the sound TASK cleared the ended voice's slot. Every line that task wrote was made foreign for the
    rest of the match, the effect list's next pointer with it. PSPRECOMP_ROLLBACK_SNDTASK_OLD=1 fails it."""
    return check_mp_rb_fxlist(a, out, 'PSPRECOMP_ROLLBACK_TEST_SNDTASK=1')

def check_mp_ffa_concurrent_picks(a, out):
    """Online free-for-all, THREE copies (seats 0 and 2 share Party A's retail column), every copy picks at the same moment (mp_menus.py --concurrent). 14 Dec (#231
    FFAROSTER, docs/ffa-roster-picks.md): the picks are our own (beacon), retail's row claim is not used and every machine writes the same party columns, so no pick is
    refused and asked again. Asserts: the fight starts, every copy asked for its MAIN and its TAG-IN exactly once, every copy logs the same final [FFAROSTER] column
    per party, the two party mates hold four rows (mains first), NETSYNC 0 mismatched. PSPRECOMP_TAGTEAM_FFAROSTER_OLD=1 (--env) makes it fail (no roster columns;
    before: two tag-in asks at the same moment collided and the refused one asked again)."""
    import fcntl
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in tt_remote.port_slots(20, 44):
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB); lock = (n, f); break
        except OSError:
            f.close()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--concurrent', '--secs', '30', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all with concurrent picks reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first, party, cols = {}, {}, {}
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        # (d2019b19: mp_menus picks by event, not through the game's Player Select, so a pick is counted by its FFAROSTER result; a refused race pick
        # would show as a second result or a [PICKRACE] take-back)
        asks = [int(m.group(1)) for l in lines for m in [re.search(r"\[FFAROSTER\] my MAIN pick: char ([1-9]\d*)", l)] if m]
        first[side] = asks[0] if asks else None
        tags = [l for l in lines if re.search(r"\[FFAROSTER\] my TAG-IN pick: char [1-9]", l)]
        races = [l for l in lines if l.startswith('[PICKRACE]')]
        v.check(len(asks) == 1 and len(tags) == 1 and not races, 'copy %s asked for its MAIN / TAG-IN once each (%d / %d, %d race take-backs)' % (side, len(asks), len(tags), len(races)))
        for l in lines:
            m = re.match(r'\[FFAROSTER\] party (\d) \((\d) member\(s\)\): (\d) row\(s\)(.*)', l)
            if m: cols.setdefault(side, {})[int(m.group(1))] = (int(m.group(3)), m.group(4).strip())
        grp = [l for l in lines if l.startswith('[TTCPU] group:')]
        m = re.search(r'\[me (?:host )?party (\d)', grp[-1]) if grp else None
        party[side] = int(m.group(1)) if m else None
        v.note('copy %s: party %s, MAIN asks %s; %s' % (side, party[side], asks, grp[-1][:200] if grp else 'no group line'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    mates = [s_ for s_ in 'ABC' if party[s_] is not None and list(party.values()).count(party[s_]) == 2]
    v.check(len(mates) == 2, 'two copies share a party column: %s' % party)
    v.check(len(cols) == 3 and all(cols[x] == cols['A'] for x in 'ABC'), 'every copy logs the same final [FFAROSTER] columns (%s)' % cols)
    if len(mates) == 2 and cols.get('A'):
        mc = cols['A'].get(party[mates[0]], (0, ''))
        roles = re.findall(r'\((main|tag-in)\)', mc[1])
        v.check(mc[0] == 4 and roles == ['main', 'main', 'tag-in', 'tag-in'], 'the party mates %s / %s hold four rows, mains first (%s; PSPRECOMP_TAGTEAM_FFAROSTER_OLD=1 fails)' % (mates[0], mates[1], mc))
    return v.ok, v.lines


def check_mp_ffa_own_tagin(a, out):
    """Online free-for-all, THREE copies (members 0 and 2 share one retail party column). 11 Dec bug: the column's 4 rows were ONE side's reserve, so a human-driven extra that fell
    got no tag-in of its own player's rows (the other member's fighters came in, or none) and the copies could disagree on who is on the field. Fixed: each player's rows are HIS reserve,
    his start fighter is fielded at the start and a fallen human-driven extra gets his own player's next row ([FFAOWN] ... his own tag-in NAME comes in, then [TTLOCK] extra K ... is
    human-driven). KOLIST extra1:12 knocks an extra out so the tag-in shows in a 60 s fight.
    Asserts: rc 0; every copy logs the own tag-in line; the human-driven extras (char, side) are the same on every copy and there are 2; NETSYNC 0 mismatched on every copy; no 'NO owner record'.
    PSPRECOMP_TAGTEAM_FFAOWN_OLD=1 (--env) makes it fail (no own tag-in comes in). Not covered: the "You"-row verdict (FFAYOU) needs the result screen, which this short fight does not reach."""
    import fcntl
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in tt_remote.port_slots(20, 44):
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB); lock = (n, f); break
        except OSError:
            f.close()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:12', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=4', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--main-rights', '0,3,1', '--secs', '60', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all with a knocked-out extra reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    extras = {}
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        txt = '\n'.join(lines)
        own = [l for l in lines if '[FFAOWN]' in l and 'his own tag-in' in l and 'comes in' in l]
        v.note('copy %s: %s' % (side, own[0][:160] if own else 'no own tag-in line'))
        v.check(bool(own), 'copy %s: the fallen extra\'s own tag-in came in ([FFAOWN] ... his own tag-in ... comes in)' % side)
        extras[side] = sorted(re.findall(r'\[TTLOCK\] extra \d+ \(\w+, char (\d+), side (\d+)\) is human-driven', txt))
        v.check(not any('NO owner record' in l for l in lines), 'copy %s: every extra found its owner record' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    v.check(len(set(map(tuple, extras.values()))) == 1 and all(len(e) == 2 for e in extras.values()), 'two human-driven extras, the same (char, side) on every copy: %s' % extras)
    return v.ok, v.lines


def check_mp_ffa_own_session(a, out):
    """#232 phase 1 (docs/own-session.md, own_session.cpp): the online Free-for-all's setup exchange (net state 8) and ready barrier (net state 9) run on
    our side channel instead of retail's PTP: each guest sends its own party rows, the host merges them and sends its whole party table back, then
    retail's end of state 8 (owner "setup received", state 6); the barrier is 'RY' / 'RA' between all peers. Two matches in one room (the plan's
    "two matches"): 3 humans + 1 CPU team, every human at 1 HP 30 s in (PSPRECOMP_TTNET_LOWHP) so the CPU ends the fight, Cross through the result,
    READY / DONE / lobby again (mp_menus --rematch 1). Asserts: rc 0; per copy two "[OWNSESSION] setup exchange done" lines, each round the same party
    table crc on all three; barriers done, none timed out; two [TTLOCK] starts; NETSYNC 0.
    Opt-outs (--env) that must FAIL: PSPRECOMP_TAGTEAM_OWNSESSION_OLD=1 (retail's exchange: no [OWNSESSION] line);
    PSPRECOMP_TAGTEAM_OWNSESSION_RESET_OLD=1 (15 Dec bug: the second match found the first one's exchange done, state 8 never ended, white screen)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TTNET_LOWHP=0:900,1:900,2:900', 'PSPRECOMP_TTNET_LOWHP_HP=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--cpus', '1',
           '--rematch', '1', '--secs', '15', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'two matches of the three-copy free-for-all (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    crcs = []
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        done = [m.group(2) for l in lines for m in [re.search(r'\[OWNSESSION\] setup exchange done in (\d+) frame\(s\): party table crc ([0-9A-F]{8})', l)] if m]
        v.note('copy %s: exchanges %s' % (side, done))
        v.check(len(done) >= 2, 'copy %s: both setup exchanges ran on our channel (%d)' % (side, len(done)))
        crcs.append(done)
        v.check(any(re.search(r'\[OWNSESSION\] ready barrier \d+ done', l) for l in lines), 'copy %s: the ready barrier ran on our channel' % side)
        v.check(not any('ready barrier' in l and 'timed out' in l for l in lines), 'copy %s: no barrier timeout' % side)
        v.check(sum('[TTLOCK] start' in l for l in lines) >= 2, 'copy %s: two [TTLOCK] starts' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    for k in range(2):
        rk = [c[k] for c in crcs if len(c) > k]
        v.check(len(rk) == 3 and len(set(rk)) == 1, 'match %d: the same party table on every copy (%s)' % (k + 1, ', '.join(rk)))
    return v.ok, v.lines


def check_mp_ffa_leftnew(a, out):
    """22 Dec (user: "FFA: desync on second match", Deck + laptop + RP6): the clean-up of the last match's files ran 20 frames after the menu was gone and freed the file a
    slot fighter of the NEW match had just loaded (only on the machine with the fastest disk): his slot was built as Cloud (table entry 0), every address behind it differed
    and no resync could mend it. Three copies, two matches (mp_menus --rematch 1); copy B alone counts slot 1's fighter as a leftover and cleans up only once the new match has loaded his file
    (PSPRECOMP_TEST_LEFTOVER_SLOT). Asserts: the aid ran; match 2 has the same slot fighters on every copy; NETSYNC 0. PSPRECOMP_TAGTEAM_LEFTNEW_OLD=1 (--env) must FAIL."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TTNET_LOWHP=0:900,1:900,2:900', 'PSPRECOMP_TTNET_LOWHP_HP=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--cpus', '1',
           '--rematch', '1', '--secs', '15', '--slot', str(lock[0]), '--out', out, '--env', env, '--env-b', 'PSPRECOMP_TEST_LEFTOVER_SLOT=1']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'two matches of the three-copy free-for-all (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    second = []
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        su = [m.group(1) for l in lines for m in [re.search(r'\[TAGTEAM\] setup bs=.*\(chars (-?\d+ -?\d+);', l)] if m]
        v.check(len(su) >= 2, 'copy %s: two battle setups (%s)' % (side, su))
        second.append(su[1] if len(su) > 1 else None)
        if side == 'B':
            v.check(any('TEST_LEFTOVER_SLOT: slot 1' in l for l in lines), 'copy B: the test aid ran')
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    v.check(None not in second and len(set(second)) == 1, 'match 2: the same slot fighters on every copy (%s)' % second)
    return v.ok, v.lines


def check_mp_ffa_tallyback(a, out):
    """22 Dec (user: "cannot leave from FFA player picker menu after match, it brings you to the tally screen" / "tally screen takes a long time after everyone selected next already"): two copies,
    a free-for-all played to its end, ONE Cross per copy on our result screen (mp_menus --one-cross), then a second match. Asserts per copy: retail's hidden result scene took that Cross (its ready
    barrier started, PSPRECOMP_TAGTEAM_RESPRESS_OLD=1 fails it when the scene was still counting); our screen is closed when the players screen is back and does not run again later
    (PSPRECOMP_TAGTEAM_RESBACK_OLD=1 must FAIL: it stayed in its leaving stage and drew the tally when the players screen was left)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TTNET_LOWHP=0:900,1:900', 'PSPRECOMP_TTNET_LOWHP_HP=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--cpus', '1',
           '--rematch', '1', '--one-cross', '--secs', '10', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'both copies came back with one Cross and started the second match (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        took = [int(m.group(1)) for l in lines for m in [re.search(r'\[FFARES\] the retail result scene took the Cross after (\d+) ms', l)] if m]
        v.check(bool(took) and took[0] < 10000, 'copy %s: the retail scene took the one Cross (after %s ms)' % (side, took[0] if took else 'never'))
        bk = next((i for i, l in enumerate(lines) if 'back from the battle: the players screen is editable' in l), None)
        v.check(bk is not None, 'copy %s: back on the players screen' % side)
        late = [l.strip() for l in lines[bk:] if '[FFARES] the retail result scene is gone' in l or '[FFARES] result screen closed after' in l] if bk is not None else ['?']
        v.check(not late, 'copy %s: the tally does not run again after the players screen is back (%s)' % (side, late[:1]))
    return v.ok, v.lines


def check_mp_ready_used(a, out):
    """28 Dec (found by the fast regression): the host is back from a match first and presses DONE while a member is still on his way: that member's READY of the last match must not count.
    Copy B keeps its READY after the match (PSPRECOMP_TAGTEAM_TEST_READYKEEP=1, a member who is not back yet); A's DONE is refused until B pressed READY again.
    PSPRECOMP_TAGTEAM_READYUSED_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TTNET_LOWHP=0:900,1:900', 'PSPRECOMP_TTNET_LOWHP_HP=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--cpus', '1',
           '--rematch', '1', '--secs', '10', '--slot', str(lock[0]), '--out', out, '--env', env, '--env-b', 'PSPRECOMP_TAGTEAM_TEST_READYKEEP=1']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    A = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    bk = next((i for i, l in enumerate(A) if 'back from the battle: the players screen is editable' in l), None)
    v.check(bk is not None, 'the host is back on the players screen')
    done = [l.strip() for l in A[bk:] if 'DONE refused' in l or 'DONE, the host' in l] if bk is not None else []
    v.check(bool(done) and 'is not ready yet' in done[0], "his first DONE is refused, the member's READY is the last match's (%s)" % (done[:1] or 'no DONE'))
    v.check(r.returncode == 0, 'after a new READY the second match starts (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    return v.ok, v.lines


def check_mp_ffa6_teams(a, out):
    """15 Dec (#232 phase 2, own teams): the online Free-for-all of SIX: 2 humans + 4 CPU teams (the players screen holds six teams: ADD CPU TEAM goes 2 -> 3 -> 4 -> 5 -> 6; 21 Dec: five is offered in the Free-for-all),
    host layout PSPRECOMP_TAGTEAM_LOBBY_TEAMS=0,1,0,1,2,2 (each human with a CPU partner, two CPUs as the third team: 2 v 2 v 2). The member gets the wide layout in the roster
    ('W' tail), both copies build "6 players, 3 teams: 0,1,0,1,2,2 (assigned)", the six bodies get fids 0..5 (the second extra of a side 4 + side: the 15 Dec bug gave both extras
    of a side fid 2), hits only between teams, NETSYNC 0. PSPRECOMP_TAGTEAM_OWNTEAMS_OLD=1 (--env) fails it (four teams at most)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOBBY_TEAMS=0,1,0,1,2,2', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--cpus', '4',
           '--ffa-teams', '6', '--secs', '60', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the online free-for-all of six started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tm = [l for l in lines if '[TEAMS]' in l and 'players,' in l]
        v.check(bool(tm) and '6 players, 3 teams: 0,1,0,1,2,2 (assigned)' in tm[-1], 'copy %s: the model knows six players in three teams (%s)' % (side, tm[-1].strip() if tm else 'no model line'))
        if side == 'B':
            v.check(any("host's team layout (6 seats): 0,1,0,1,2,2" in l for l in lines), 'copy B: the wide layout came in the roster')
        fids = set(int(m.group(1)) for m in (re.search(r'\[TEAMS\] fighter \w+ .* is fid (\d+)', l) for l in lines) if m)
        v.check(set(range(6)) <= fids, 'copy %s: the six fighters got the fids 0..5 (%s)' % (side, sorted(fids)))
        hits = [(int(m.group(1)), int(m.group(2))) for m in (re.search(r'\[teams (-?\d+)>(-?\d+)\]', l) for l in lines if '[HPDMG]' in l) if m]
        same = [h for h in hits if h[0] == h[1]]
        v.note('copy %s: %d hit(s) between teams, %d inside a team' % (side, len(hits) - len(same), len(same)))
        v.check(len(hits) - len(same) >= 1 and not same, 'copy %s: hits only between teams' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rotate_teams(a, out):
    """15 Dec (#232 phase 3 step 1, rotation): a Teams battle of 3 humans + 3 CPU rows (teams A B A | B A B) on a stage of 4 (the host's Battle Lobby row
    ON STAGE, mp_menus --on-stage 4): four fighters start (one extra a side), seats 4 and 5 wait; when a fighter of a team falls, its team's waiting
    seat comes in ("[ROTATE] ... waiting seat 4/5 ... comes in"), the same on every copy; the last team standing wins, every copy goes back to the
    players screen, NETSYNC 0; the host has every player's own team (PSPRECOMP_TAGTEAM_TEAMSEEN_OLD=1 fails that: the pick row and the team are gone from
    the beacon at the battle's start, so the seats fell back to the default). PSPRECOMP_TAGTEAM_ROTATE_OLD=1 (--env) fails it (six fighters start, nobody rotates); PSPRECOMP_TAGTEAM_TEAMSPANEL_OLD=1
    fails the panel lines (the lobby's panel grouped the seats by the old Free-for-all layout); PSPRECOMP_TAGTEAM_ROTRES_OLD=1 fails the result rows
    (only the fighters who started had rows); PSPRECOMP_TAGTEAM_ROTTAGROW_OLD=1 fails 'came back with his second fighter' (24 Dec: seat 3's
    first fighter is KO'd at 15 s and slot 1's at 45 s, so seat 3 comes back from the line with its second one, who had no place on the seat's row); PSPRECOMP_TAGTEAM_ROTLVL_OLD=1 fails the level line when a CPU seat rotates into a slot (no CPU record: Lv1)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1',
                    'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:15,slot1:45'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1', '--secs', '150', '--rematch', '1', '--round-secs', '900', '--on-stage', '4', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ended and every copy came back to the players screen (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        rot = [m.group(1) for m in (re.search(r'\[ROTATE\] t=[\d.]+s .*waiting seat (\d+) ', l) for l in lines) if m]
        b1 = []
        for sd in rot:
            if sd in b1: break
            b1.append(sd)
        one = lines[:next((i for i, l in enumerate(lines) if '[FFARES] result of the battle' in l), len(lines))]   # the first battle
        left = [m.groups() for m in (re.search(r'\[ROTATE\] .*seat (\d+) \(\w+, team \d+\) goes to the end of its team.s line with (.+) left', l) for l in one) if m]
        v.check('4' in b1 and set(b1) <= {'4', '5'} | {sd for sd, _ in left}, 'copy %s: waiting seats rotated in (%s; seat 5 only when its team still fights, a starting seat only back from the line)' % (side, ','.join(b1) or 'none'))
        if side == 'A':
            v.check(any("4 fighters on the stage (the lobby's ON STAGE)" in l for l in lines), "the host's lobby row ON STAGE puts 4 fighters on the stage")
        if side == 'A':
            st = [l for l in lines if re.search(r'\[TEAMS\] Teams mode: seat \d+ \((me|player)\)', l)]
            dflt = [l.strip() for l in st if l.rstrip().endswith('(default)')]
            v.check(len(st) >= 3 and not dflt, "the host has every player's own team (%d seat line(s), %d default%s)" % (len(st), len(dflt), (': ' + dflt[0][-60:]) if dflt else ''))
        if first is None: first = b1
        else: v.check(b1 == first, 'copy %s: the same rotation order as copy A' % side)
        if side == 'A':
            hst = [l.strip().rsplit(' ', 1)[-1] for l in lines if "[TEAMS] Teams mode: the seats' teams" in l]
        pnl = [l.strip().rsplit(' ', 1)[-1] for l in lines if '[TTLOBBY] Teams panel: the seats\' teams' in l]
        if any('LOBBYFIRST_OLD' in x for x in a.env_extra):
            v.check(bool(pnl) and bool(hst) and pnl[-1] == hst[0], "copy %s: the Battle Lobby's panel groups the seats as the host's layout (panel %s, host %s)" % (side, pnl[-1] if pnl else 'none', hst[0] if hst else 'none'))
        elif side == 'A':
            hp = pnl[-1].split(',') if pnl else []
            v.check(bool(hp) and bool(hst) and sorted(hst[0].split(',')[:len(hp)]) == sorted(hp), "copy A: the host's Battle Lobby panel groups the players' seats as the host's layout (panel %s, host %s)" % (pnl[-1] if pnl else 'none', hst[0] if hst else 'none'))
        rch = [m.group(1) for m in (re.search(r'\[ROTATE\] t=[\d.]+s .*waiting seat \d+ \((?:player|CPU), ([^)]+)\) comes', l) for l in lines) if m]
        res = [l for l in lines if '[FFARES] result of the battle' in l]
        miss = [c for c in dict.fromkeys(rch[:len(b1)]) if not res or not re.search(r'\| \d+\. P\d+ (?:[^|+]+\+)?%s[ +]' % re.escape(c), res[0])]
        lv1 = [c for c in dict.fromkeys(rch[:len(b1)]) if res and re.search(r'\| \d+\. P\d+ %s\S* CPU Lv1 ' % re.escape(c), res[0])]
        v.check(bool(res) and not lv1, 'copy %s: CPU seats that rotated in fight at the CPUs\' level, not Lv1 (%s)' % (side, ','.join(lv1) or 'ok'))
        v.check(bool(res) and bool(rch) and not miss, 'copy %s: the result has a row for every seat that rotated in (%s%s)' % (side, ','.join(rch[:len(b1)]) or 'none', '; missing ' + ','.join(miss) if miss else ''))
        back = [(sd, c) for sd, c in left if any(re.search(r'waiting seat %s \(\w+, %s\) comes' % (sd, re.escape(c)), l) for l in one)]
        bad = [c for sd, c in back if not res or not re.search(r'\| \d+\. P%d [^|+]+\+%s ' % (int(sd) + 1, re.escape(c)), res[0])]
        v.check(bool(back) and not bad, 'copy %s: a seat that came back with his second fighter has both on its result row (%s%s)' % (side, ', '.join('seat %s %s' % x for x in back) or 'nobody came back', '; missing ' + ','.join(bad) if bad else ''))
        drop = [l for l in lines if 'a second partner was queued' in l]
        v.check(len(drop) >= 2, 'copy %s: one extra a side at the start (%d second partners dropped)' % (side, len(drop)))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rotate_humans(a, out):
    """15 Dec (#232 rotation, more humans than the stage): a Teams battle of 4 humans with a tag-in each (teams A B A B), ON STAGE 3, every fighter
    AI-driven (PSPRECOMP_TAGTEAM_TEST_HUMANAI=1: the copies have no pads). The team with one fighter on the stage has the waiting seat: that fighter is KO'd at 14 s and the next
    at 32 s, nobody else falls before 45 s (29 Dec: left to chance, that team won without a fall). The waiting player seat rotates in when a fighter of its team falls; a fallen
    player who still has a fighter goes to the END of his team's line and comes back with it later ("[ROTATE] ... goes to the end of its team's line
    with X left", then that seat comes in again); the same order on every copy, NETSYNC 0; the result has one row per player, with the fighter he came
    back with as his tag ("+X"). (PSPRECOMP_TAGTEAM_ROTKEEP_OLD=1 fails mp_rotate_pending: here the fallen player still has a tag-in, which kept his team in.)
    PSPRECOMP_TAGTEAM_ROTBACK_OLD=1 (--env) fails it (a fallen seat had played: nobody went back in the line);
    PSPRECOMP_TAGTEAM_ROTSELF_OLD=1 fails it (24 Dec: a seat came back with the same fighter after every KO, the battle never ended);
    PSPRECOMP_TAGTEAM_ROTPLAYERBIT_OLD=1 fails the 'is the player' line (the slot kept the old body's +0x5B0 bit 2 on the old owner's side: one run split A+C / B+D)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_HEAL=2', 'PSPRECOMP_TAGTEAM_KOLIST=lone:14,lone:32', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1',
                    'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=45', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1', 'PSPRECOMP_TAGTEAM_TEST_HUMANAI=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--secs', '150', '--rematch', '1', '--round-secs', '900', '--on-stage', '3', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ended and every copy came back to the players screen (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None
    for side in 'ABCD':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        b1 = []
        for l in lines:   # the first battle's rotation lines (seat numbers, characters), without times / addresses
            if '[FFARES] result of the battle' in l: break
            if re.search(r'\[ROTATE\] t=', l): b1.append(re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', re.sub(r't=[\d.]+s', '', l.strip())))
        came = [m.group(1) for m in (re.search(r'waiting seat (\d+) \(player', l) for l in b1) if m]
        back = [(m.group(1), m.group(2)) for m in (re.search(r'seat (\d+) \(team \d+\) goes to the end of its team\'s line with (.+) left', l) for l in b1) if m]
        v.check(bool(came), 'copy %s: a waiting player seat rotated in (%s)' % (side, ','.join(came) or 'none'))
        again = []   # (seat, character) of the seats that came back from the line's end
        for i, l in enumerate(b1):
            m = re.search(r'waiting seat (\d+) \(player, ([^)]+)\) comes', l)
            if m and any(re.search(r'seat %s \(team \d+\) goes to the end' % m.group(1), x) for x in b1[:i]): again.append((m.group(1), m.group(2)))
        # (a seat back in the line comes in at its team's next fall; when the team had none after it, the battle ended first: that is no fault)
        due = []
        for sd, _ in back:
            i0 = next(i for i, l in enumerate(b1) if re.search(r'seat %s \(team \d+\) goes to the end' % sd, l)); tm = re.search(r'seat %s \(team (\d+)\)' % sd, b1[i0]).group(1)
            if any(re.search(r'\(team %s\) fell' % tm, l) for l in b1[i0 + 2:]): due.append(sd)   # (i0 + 1: the fall that sent it back)
        v.check(bool(back) and (bool(again) or not due), 'copy %s: a fallen player with a fighter left went to the end of the line%s (%s)' % (side, ' and came back' if again else ' (his team had no fall after it)' if back and not due else ' and came back', '; '.join('seat %s with %s' % x for x in back) or 'nobody went back'))
        if first is None: first = b1
        else: v.check(b1 == first, 'copy %s: the same rotation order as copy A (%d / %d lines)' % (side, len(b1), len(first)))
        res = [l for l in lines if '[FFARES] result of the battle' in l]
        rows = re.findall(r'\| \d+\. (P\d+) (\S+?)(?:\+(\S+))? ', res[0]) if res else []
        pn = [x[0] for x in rows]
        v.check(len(rows) == 4 and len(set(pn)) == 4, 'copy %s: one result row per player (%s)' % (side, ' '.join('%s %s%s' % (p, c, '+' + t if t else '') for p, c, t in rows) or 'no result'))
        bad = [c for _, c in again if not any(t and c.startswith(t) for _, _, t in rows)]
        v.check(bool(rows) and not bad, 'copy %s: the fighter a player came back with is his row\'s tag (%s)' % (side, ','.join(bad) or 'ok'))
        pb = [m.group(1) for m in (re.search(r"'is the player' bit \d -> (\d) on this machine", l) for l in lines) if m]   # (TEST_HUMANAI: the AI drives every rotated slot)
        v.check(bool(pb) and set(pb) == {'0'}, "copy %s: a slot a seat rotated into is not 'the player' on a machine whose pad does not drive it (%s)" % (side, ','.join(pb) or 'no line'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rotate_pending(a, out):
    """27 Dec: four players, teams A B A B, three on the stage, no tag-ins. The slot fighter of the team with two on the stage is out for good, then the
    other team's only fighter falls while its second player waits: he comes in and the match goes on until the first team's last fighter falls, so his team wins. PSPRECOMP_TAGTEAM_ROTPEND_OLD=1 (--env) fails it
    (the player on his way into the slot was not counted: his team lost at its first fall)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=paired:18,lone:22,xany:50', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--secs', '80', '--on-stage', '3', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABCD':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        at = lambda pat: next((i for i, l in enumerate(lines) if re.search(pat, l)), None)
        gone, due, came = at(r'\[FFA\] t=.* is out; the others fight on'), at(r'\[ROTATE\] t=.*waiting seat \d+ \(player'), at(r'\[ROTATE\] t=.*seat \d+ comes into slot')
        team = re.search(r'\(team (\d)\) fell', lines[due]).group(1) if due is not None else '?'
        end = at(r'\[TEAMS\] decided: ')
        v.check(gone is not None and due is not None and gone < due, 'copy %s: a slot fighter was out for good before the waiting player was called in' % side)
        v.check(came is not None and (end is None or came < end), 'copy %s: the match went on until the waiting player came in' % side)
        v.check(end is not None and 'winner team ' + team in lines[end], "copy %s: his team won after the other team's last fighter fell (%s)" % (side, lines[end].strip()[:90] if end is not None else 'not decided'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_teams_finorder(a, out):
    """27 Dec: 1 vs 3, four players (so one winner always sits on the loser's game side). The first slot fighter falls to a real hit (HP 1, AI-driven: PSPRECOMP_TAGTEAM_TEST_HUMANAI): retail starts the finish before the match
    is decided, and the other slot fighter still stands. (Only when an extra lands the hit; the other slot fighter's own hit decides the match first. So he stands still: TEST_HUMANAI=2.) A copy whose player's result is not his slot fighter's must not go on to a round 2. PSPRECOMP_TAGTEAM_FINFLIP_OLD=1 (--env) fails it.
    PSPRECOMP_TTRB_KOFRAME_OLD=1: the finish starts in the KO's own frame. Online it now waits a frame (mp_rb_finish_frame), so the match is decided first and this order no longer comes up."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_HUMANAI=2', 'PSPRECOMP_TAGTEAM_KOLIST=slot0:20', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_KOLIST_HP1=1', 'PSPRECOMP_TAGTEAM_TEST_HEAL=2', 'PSPRECOMP_TTRB_KOFRAME_OLD=1'] + list(a.env_extra))   # (20: TEST_HEAL=2 keeps 30000 HP until battle second 18, which can come after frame 540)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:1,D:1', '--secs', '150', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    hit = 0
    for side in 'ABCD':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        at = lambda pat: next((i for i, l in enumerate(lines) if pat in l), None)
        dec, fin = at('[TEAMS] decided'), at('battle phase 3 -> 4')
        hit += own_team_result(v, side, lines) > 0 and fin is not None and dec is not None and fin < dec
    v.check(hit > 0, 'the case was reached: the finish started before the match was decided, on a copy whose result is not his slot fighter\'s (%d copies)' % hit)
    return v.ok, v.lines


def check_mp_ai_slot_target(a, out):
    """27 Dec: a player's slot fighter that was handed to the AI kept a fallen target for the rest of the battle (found in mp_rotate_humans: both sides stood until the time limit). Free-for-all with four players, the slot fighters
    AI-driven (PSPRECOMP_TAGTEAM_TEST_HUMANAI); at 20 s the fighter that slot 0's is after falls: he must turn to one who stands, on every copy. PSPRECOMP_TAGTEAM_AIMHAND_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_HUMANAI=1', 'PSPRECOMP_TAGTEAM_KOLIST=foe0:20', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '4', '--ffa-teams', '4',
           '--secs', '40', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABCD':
        p = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(p) if os.path.exists(p) else []
        slot = next((m.group(1) for l in lines for m in [re.search(r'handover: slot 0 \(([0-9A-F]{8})\) -> the AI', l)] if m), None)
        ko = next(((i, m.group(1)) for i, l in enumerate(lines) for m in [re.search(r'\[KOLIST\] t=[\d.]+s foe0 -> \S+ ([0-9A-F]{8})', l)] if m), None)
        v.check(bool(slot and ko), 'copy %s: the AI drives slot 0 (%s) and its target fell (%s)' % (side, slot, ko and ko[1]))
        if not (slot and ko):
            continue
        late = lines[ko[0]:]
        v.check(any('aim fix: %s' % slot in l and 'foe %s' % ko[1] in l for l in late), 'copy %s: he turned to another fighter' % side)
        stuck = [l for l in late if '[TGTAUDIT]' in l and ' %s c' % slot in l and ko[1] in l and 'for 150 ticks' in l]
        v.check(not stuck, 'copy %s: he does not stay on the fallen one%s' % (side, '' if not stuck else ': ' + stuck[0].strip()[:130]))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_sp_pause_music(a, out):
    """25 Dec (the user: the music stops while the settings menu is open): a fight's streamed music plays on, over its loop point, while the menu holds the
    game. PSPRECOMP_PAUSE_MUSIC_OLD=1 (--env) fails it (the 98 KB buffer runs dry after about 6 s)."""
    v = Verdict()
    env = ['PSPRECOMP_TEST_OPEN_PAGE=gfx:12', 'PSPRECOMP_ATRAC_TEST_TAIL=25'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fast_start.py'), '1v1', '--work', os.path.abspath(a.work), '--out', out, '--seconds', '90']
    for kv in env: cmd += ['--env', kv]
    p = subprocess.Popen(cmd, env=dict(os.environ, SDL_AUDIODRIVER='dummy'), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    log = os.path.join(out, 'run_30.log'); music = []
    t_end = time.time() + 90
    while time.time() < t_end and p.poll() is None and len(music) < 4:   # (one line per 10 s of music)
        time.sleep(1)
        text = '\n'.join(log_lines(log)) if os.path.exists(log) else ''
        music = re.findall(r'\[ATRAC\] music: (\d+) decodes in 10 s, (\d+) silent', text.split('[SETTINGS] menu open', 1)[1]) if '[SETTINGS] menu open' in text else []
    p.terminate(); p.wait()
    v.check(len(music) >= 4, 'the settings menu was open over a fight with streamed music (%d lines of 10 s)' % len(music))
    v.check(bool(music[1:]) and all(int(s) == 0 for _, s in music[1:]), 'the music plays on while the menu is open (silent of decoded: %s)' % ', '.join('%s/%s' % (s, n) for n, s in music))
    v.check('[ATRAC] test: WRAP' in text, 'the track went over its loop point with the menu open')
    return v.ok, v.lines


def check_mp_tag_menu(a, out):
    """15 Dec (#232 phase 4, the tag-in menu): the mp_rotate_teams layout (3 humans + 3 CPU rows, A B A | B A B, ON STAGE 4; TAGMENU_FREE: no assist bar
    needed). Copy A (seat 0, slot 0): a SELECT tap at 6 s does nothing; SELECT + Triangle at 9 s tags Lightning out to the end of the line and waiting seat 4
    (a CPU of team A) in, on every copy the same frame; copy B's SELECT + Circle (bench place 2: nobody) is refused. When team A's fighter in that slot falls
    later, seat 0 comes back from the line with his bench HP. The CPU that tagged in fights at the CPUs' level (its result row is not Lv1); NETSYNC 0.
    PSPRECOMP_TAGTEAM_TAGMENU_OLD=1 (--env) fails it (no menu); PSPRECOMP_TAGTEAM_TAGMENU_LVL_OLD=1 fails the level line (the CPU record was asked for after
    the rebuild began: Lv1). The strip (the menu drawn on screen) is drawn on copy A with place 1 lit and not on copy C;
    PSPRECOMP_TAGTEAM_TAGMENU_STRIP_OLD=1 fails that line (no strip). The one who tagged in plays the call-in's entrance (banter; TAGMENU_BANTER_OLD=1
    fails it), copy A's toast says his tag went through and copy B's says why his was refused (the toasts came with the 16 Dec look), and copy A's reserve
    list shows the KO order (TAGTEAM_KOORDER_OLD=1 fails it). Every copy shows the tagging team's cooldown ring (TAGTEAM_CDRING_OFF=1 fails it). The fighter tagged out comes back (KO call-in) with his EX / assist gauges, the same on every copy (TAGTEAM_BENCHGAUGE_OLD=1 fails it). The one who tagged in stands where the one going out stood (TAGTEAM_TAGPOS_OLD=1 fails it)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=25', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1', '--secs', '150', '--rematch', '1', '--round-secs', '900', '--on-stage', '4',
           '--tagmenu', '6:0:tap;9:0:tri;9.5:1:circle', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ended and every copy came back to the players screen (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None; gb_a = []
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        b1 = []
        for l in lines:
            if '[FFARES] result of the battle' in l: break
            if '[TAGMENU]' in l or re.search(r'\[ROTATE\] t=', l) or re.search(r'\[TAGTEAM\] entrance of [0-9A-F]{8}: (pose|warp-in)', l): b1.append(re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', l.strip()))
        local = lambda l: '[TAGMENU] strip:' in l or 'toast' in l or 'KO order shown' in l or 'cooldown ring' in l or "host's tag-in rules" in l   # (members only: the roster's rules) (per machine: the strip, the toasts and the KO order are this copy's own)
        strip = [l for l in b1 if '[TAGMENU] strip:' in l]
        tm = [l for l in b1 if '[TAGMENU]' in l and not local(l)]
        toasts = [l for l in b1 if 'toast' in l]
        if side == 'A':
            v.check(any(re.search(r'toast tagged in: .+ \(\S+\) tags in', l) for l in toasts), "copy A: the toast said his tag-in went through (%s)" % ('; '.join(t[-50:] for t in toasts) or 'no toast'))
            ko = [l for l in b1 if 'KO order shown:' in l]
            v.check(any(re.search(r"IF KO'D: \S", l) for l in ko), "copy A: the reserve list shows who comes in if he is KO'd (%s)" % (ko[0][-60:] if ko else 'no KO order line'))
            v.check(any(re.search(r'\| TEAM [A-F]: \S', l) for l in ko), "copy A: the enemy team's reserve row is shown on the other side (%s)" % (ko[0][-60:] if ko else 'no KO order line'))
        rings = [l for l in lines if 'cooldown ring shown on this HUD' in l]
        v.check(bool(rings), "copy %s: the tagging team's cooldown ring was shown on this copy's HUD (%s)" % (side, rings[0][-40:].strip() if rings else 'no ring line'))
        if side == 'B': v.check(any('toast refused: nobody at that place' in l for l in toasts), "copy B: the toast said why his tag-in was refused (%s)" % ('; '.join(t[-50:] for t in toasts) or 'no toast'))
        if side == 'A': v.check(any(re.search(r'strip: [1-9]\d* on the bench, place 1 lit', l) for l in strip), 'copy A: the strip was drawn with bench place 1 lit (%s)' % (strip[-1][-60:] if strip else 'no strip line'))
        if side == 'C': v.check(not strip, 'copy C (held nothing): no strip drawn (%d lines)' % len(strip))
        v.check(any('SELECT released with nothing chosen: nothing' in l for l in tm), 'copy %s: a SELECT tap does nothing' % side)
        tin = [l for l in tm if re.search(r"seat 0's \S+ tags out .* to the end of the line; waiting seat 4 \(CPU, ", l)]
        v.check(bool(tin), "copy %s: SELECT + Triangle tagged seat 0 out to the end of the line and waiting seat 4 in (%s)" % (side, tin[0][-80:] if tin else 'no tag'))
        v.check(any('refused: nobody at that bench place' in l for l in tm), 'copy %s: bench place 2 (nobody) is refused' % side)
        r0 = next((i for i, l in enumerate(lines) if re.search(r"seat 0's \S+ tags out .* to the end of the line; waiting seat 4", l)), None)   # the tag-in must not stand at (0,0,0); TAGTEAM_TAGPOS_OLD=1 fails it
        rb = next((m for l in reversed(lines[max(0, (r0 or 0) - 400):r0 or 0]) for m in [re.search(r'\[TAGMENU\] t=\S+ ([0-9A-F]{8}) going out stands at (-?[\d.]+),(-?[\d.]+),(-?[\d.]+) ', l)] if m), None)   # the outgoing fighter's live place, not the rebuild's logged spawn spot
        tp = next((m for l in lines[r0 or 0:(r0 or 0) + 400] for m in [rb and re.search(r'\[TELEPORT\] t=\S+ %s \(char \d+\) rebuild finish: .* -> \((-?[\d.]+),(-?[\d.]+),(-?[\d.]+)\)' % rb.group(1), l)] if m), None) if r0 is not None else None
        dd = math.hypot(float(tp.group(1)) - float(rb.group(2)), float(tp.group(3)) - float(rb.group(4))) if rb and tp else None
        v.check(dd is not None and dd <= 4.0, 'copy %s: the one who tagged in stands where the one going out stood (%s)' % (side, 'off by %.1f' % dd if dd is not None else 'no rebuild / finish line'))
        i0 = next((i for i, l in enumerate(b1) if tin and l == tin[0]), None)
        v.check(i0 is not None and any('[TAGTEAM] entrance of' in l for l in b1[i0 + 1:i0 + 40]), 'copy %s: the fighter who tagged in played his entrance (call line, pose, intro line)' % side)
        later = [l for l in b1[i0 + 1:]] if i0 is not None else []
        if any(re.search(r'\(team 0\) fell', l) for l in later):
            v.check(any(re.search(r'waiting seat 0 \(player, ', l) for l in later), 'copy %s: seat 0 came back from the line when his team\'s fighter fell' % side)
        if first is None: first = tm
        else: v.check([re.sub(r't=[\d.]+s', '', l) for l in tm] == [re.sub(r't=[\d.]+s', '', l) for l in first], 'copy %s: the same menu lines as copy A (%d / %d)' % (side, len(tm), len(first)))
        res = [l for l in lines if '[FFARES] result of the battle' in l]
        gil = re.search(r"waiting seat 4 \(CPU, ([^)]+)\)", tin[0]).group(1) if tin else None
        v.check(bool(res) and bool(gil) and re.search(r'\| \d+\. P\d+ %s\S* CPU Lv(\d+) ' % re.escape(gil), res[0]) is not None and not re.search(r'\| \d+\. P\d+ %s\S* CPU Lv1 ' % re.escape(gil), res[0]),
                'copy %s: the CPU that tagged in has its row at the CPUs\' level, not Lv1 (%s)' % (side, gil or 'none'))
        gb = [re.sub(r't=[\d.]+s (rebuild|extra) [0-9A-F]{8}: ', '', l.strip()) for l in lines if 'gauges from the bench:' in l]
        v.check(bool(gb), 'copy %s: a fighter back from the bench got his gauges back (%s)' % (side, gb[0][-40:] if gb else 'none'))
        if side == 'A': gb_a = gb
        else: v.check(gb == gb_a, 'copy %s: the same bench gauges as copy A' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_tag_menu_all(a, out):
    """17 Dec (#232 device test: "I have 3 tag-ins but the tag-in menu (select) only shows 1. I should be able to pick any"): Teams, 4 humans, the host's FIGHTERS at 3
    (PSPRECOMP_TAGTEAM_TEST_FPP=3, the plain field walk: PARTYPANEL_OLD): every copy picks a main, a tag-in and a 3RD. Copy A holds SELECT + Circle (bench place 2): his own 3RD tags in.
    PSPRECOMP_TAGTEAM_TAGALL_OLD=1 (--env) fails it (only his next fighter is on the bench: "nobody at that bench place")."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TAGMENU_CD=0', 'PSPRECOMP_TAGTEAM_TEST_FPP=3', 'PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1'] + list(a.env_extra))   # (the plain field walk picks the tag-in: no party panel, as mp_fighters_pp)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--tag-ev', '--extra', '1', '--secs', '150', '--post-cross', '45', '--tagmenu', '9:0:circle', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    m3 = [m for m in (re.search(r'\[FIGHTERS\] my 3RD pick: char (\d+)', l) for l in L) if m]
    v.check(bool(m3), 'copy A picked a 3RD fighter (%s)' % (m3[-1].group(1) if m3 else 'none'))
    st = [l for l in L if '[TAGMENU] strip:' in l]
    v.check(any(re.search(r'strip: ([2-9]) on the bench', l) for l in st), 'copy A\'s strip lists his tag-in and his 3RD (%s)' % (st[-1].split('strip: ')[1][:40] if st else 'no strip'))
    tin = [l for l in L if re.search(r'\[TAGMENU\] t=.*his own .* tags in', l)]
    ref = [l for l in L if '[TAGMENU]' in l and 'refused' in l]
    v.check(bool(tin), 'copy A: a tag-in to bench place 2 happened (%s)' % (tin[0].split('] ', 1)[1][:120] if tin else (ref[0].split('] ', 1)[1][:140] if ref else 'nothing')))
    return v.ok, v.lines


def check_mp_tag_keeplock(a, out):
    """17 Dec (device test: "changing tag-ins changes my lockon, it should be the same"): Teams, 4 humans, copy A presses L (the lock goes to his other enemy) and
    then tags in his own tag-in: the one coming in keeps the foe the one going out had ([TGTSYNC] foe word +300 before == the new foe).
    PSPRECOMP_TAGTEAM_KEEPLOCK_OLD=1 (--env) fails it (the new foe is the slot enemy)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TAGMENU_CD=0'] + list(a.env_extra))
    # one switching press (a tap: 0.4 s of L opens the enemy list), at 14.5 s: input is on from 13.5 s; a second one would switch back to the slot enemy, whom the opt-out picks too
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--secs', '90', '--post-cross', '45', '--tagmenu', '14.5:0:0x100:200;17:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    tin = [i for i, l in enumerate(L) if re.search(r'\[TAGMENU\] t=.*his own .* tags in', l)]
    sw = [l for l in L[:tin[0] if tin else len(L)] if (mm := re.search(r'\[LOCKCHG\] t=([\d.]+)s .*local human\): lock (\w+)->(\w+) \(foe\)', l)) and float(mm.group(1)) >= 13.0 and mm.group(2) != mm.group(3) and mm.group(2) != '00000000']
    v.check(bool(sw), 'copy A switched his lock to his other foe with L before the tag-in (%d lock changes from 13 s)' % len(sw))
    v.check(bool(tin), 'copy A tagged in his own tag-in')
    ts = [m for m in (re.search(r'\[TGTSYNC\] t=([\d.]+)s \w+ \(c\d+\) before: 2FC \w+ 300 (\w+) .* -> new foe (\w+)', l) for l in (L[tin[0]:tin[0] + 400] if tin else [])) if m][:1]
    v.check(bool(ts) and ts[-1].group(2) not in ('00000000',) and ts[-1].group(2) == ts[-1].group(3) and (not sw or re.search(r'->(\w+) \(foe\)', sw[-1]).group(1) == ts[-1].group(3)), 'the one coming in keeps the foe L picked (%s)' % (('+300 %s -> new foe %s' % (ts[-1].group(2), ts[-1].group(3))) if ts else 'no TGTSYNC line'))
    return v.ok, v.lines


def check_mp_team1v1(a, out):
    """17 Dec (user: "another premade tag team mode, 1v1. have it at the top of the menu and have the cursor on it by default"): the host's Mode Select opens
    on Team 1 vs 1 (its first row); two humans with a tag-in each, copy A tags in his tag-in with SELECT + Triangle at 9 s: the tag-in comes in; a KO at 30 s brings
    the benched main back, a KO at 50 s decides the battle; no CPU partner, no desync (a battle with nobody beside the two slot fighters had no tag flow: tag_live). PSPRECOMP_TAGTEAM_LONETAG_OLD=1 (--env) fails the tag-in, PSPRECOMP_TAGTEAM_ONEVONE_OLD=1 the row."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TAGMENU_CD=0', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST=slot0:30,slot0:50'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team1', '--battle', '--n', '2', '--cpus', '0',
           '--tag', '--secs', '150', '--post-cross', '110', '--tagmenu', '9:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    sel = [m.group(1) for m in (re.search(r'\[ONLINEMS\] sel \d+ \(([^)]*)\)', l) for l in L) if m]
    v.check(bool(sel) and sel[0] == 'Team 1 vs 1', 'the Mode Select opened on Team 1 vs 1 (first row: %s)' % (sel[0] if sel else 'none'))
    v.check(any('Team 1 vs 1: the Teams mode with two teams of 1' in l for l in L), 'Team 1 vs 1 chosen: the Teams mode with two teams of 1')
    tin = [l for l in L if re.search(r'\[TAGMENU\] t=.*his own .* tags in', l)]
    v.check(bool(tin), 'copy A tagged in his tag-in (%s)' % (tin[0].split('] ', 1)[-1][:90] if tin else 'none'))
    LB = log_lines(os.path.join(out, 'run_B.log')) if os.path.exists(os.path.join(out, 'run_B.log')) else []
    rl = [l.strip().rsplit('first room type ', 1)[-1] for l in LB if '[ONLINEMS] room list:' in l]
    v.check('1 v 1' in rl, "copy B's room search names the room's game type 1 v 1 (%s)" % rl)
    ds = [l for l in L if '[NETSYNC] DESYNC' in l]
    sp = [l for l in L if '[TAGTEAM] spawn side' in l]
    ci = [l for l in L if '[TAGTEAM] t=' in l and 'slot call-in:' in l]
    v.check(bool(ci), 'the KO at 30 s brings his benched fighter in (%s)' % (ci[0].split('slot call-in: ', 1)[-1][:60] if ci else 'no slot call-in'))
    v.check(any('[TEAMS] decided:' in l for l in L) and any('the battle is decided, the lock-step stands down' in l for l in L), 'the KO at 50 s decides the battle (nobody left), the lock-step stands down')
    v.check(not ds and not sp, 'no extra on the stage and no desync (%d spawns, %d DESYNC lines%s)' % (len(sp), len(ds), (': ' + ds[0].split('] ', 1)[-1][:80]) if ds else ''))
    v.check(any('[TAGHUD]' in l and 'the tag team HUD runs' in l for l in L), 'the tag team HUD runs with no extra on the stage (PSPRECOMP_TAGTEAM_HUDLONE_OLD fails it)')
    return v.ok, v.lines


def check_mp_team1v1_xrec_saves(a, out):
    """17 Dec (user, Team 1 vs 1 RP6 + desktop, second desync: Cecil, the RP6's 4th pick, tagged in fresh with base BRV 997 / HP 6756 on the desktop and 1036 / 9971
    on the RP6, his owner): the made record had the owner's 0x778 bytes on both machines, but the fighter's stats still came out of each machine's own save. As
    mp_team1v1_xrec with copy B on the desktop's save (PSPRECOMP_TEST_SAVE_DESK, default ~/dissidia/tt/s2/saves/desk131/ms0, the save of the device run), FIGHTERS 4 and
    KOs on both sides (every 2nd-4th pick of both players comes in once): no DESYNC at the call-ins."""
    sv = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_DESK', '~/dissidia/tt/s2/saves/desk131/ms0'))
    return check_mp_team1v1_xrec(a, out, 'MP_SAVE=' + sv, fpp=4, kolist='slot0:30,slot1:40,slot0:50,slot1:60,slot0:70,slot1:80')


def check_mp_team1v1_readylag(a, out):
    """18 Dec (user, Team 1 vs 1 RP6 + desktop: desync when Cecil tagged in fresh; the desktop finished the rebuild at lock-step frame 2855, the RP6 a frame later): the rebuild
    of a tag-in finishes on the same lock-step frame on every copy, also when one copy's files come later. As mp_team1v1_xrec with both devices' saves and copy B's files 3 frames late
    (PSPRECOMP_TAGTEAM_TEST_READY_LAG=3): no DESYNC. PSPRECOMP_TTLOCK_REBUILD_MIN_OLD=1 (--env) fails it (the minimum was rollback-only)."""
    sa = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_DESK', '~/dissidia/tt/s2/saves/desk131/ms0'))
    sb = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_RP6', '~/dissidia/tt/s2/saves/rp6_slot05/ms0'))
    return check_mp_team1v1_xrec(a, out, 'MP_SAVE=' + sb + ' PSPRECOMP_TAGTEAM_TEST_READY_LAG=3', fpp=4, kolist='slot0:30,slot1:40,slot0:50,slot1:60,slot0:70,slot1:80', save_a=sa)


def check_mp_team1v1_xrec_tagmenu(a, out):
    """17 Dec (user: desync when Cecil, the RP6's 4th pick, was TAGGED in by hand, fresh: base BRV 997 / HP 6756 on the desktop, 1036 / 9971 on the RP6; the desktop played save
    slot GameData00, the RP6 GameData05): mp_team1v1_xrec with both devices' saves and the tag-in menu instead of KOs: both players tag every reserve in fresh (SELECT + face), no DESYNC."""
    sa = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_DESK', '~/dissidia/tt/s2/saves/desk131/ms0'))
    sb = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_RP6', '~/dissidia/tt/s2/saves/rp6_slot05/ms0'))
    return check_mp_team1v1_xrec(a, out, 'MP_SAVE=' + sb, fpp=4, kolist='', save_a=sa, tagmenu='25:1:tri;32:0:tri;40:1:circle;47:0:circle;55:1:cross;62:0:cross')


def check_mp_team1v1_xrec(a, out, env_b='', fpp=3, kolist='slot0:30,slot0:50', save_a='', tagmenu=''):
    """17 Dec (user, Team 1 vs 1 RP6 + desktop: "I tagged in and out a few times and got a desync"): a fighter picked 3rd-5th (FIGHTERS) had no row in the party
    columns, so no owner record in the lobby's party data table: each machine built him from its OWN save (desktop hp 7286 vs RP6 9309 for Jecht) and the battle
    desynced at his first call-in. Team 1 vs 1, two humans, FIGHTERS 3 (main, tag-in, 3rd each), KOs at 30 / 50 s bring the 2nd then the 3rd fighter in:
    every record comes from the owner's data, no DESYNC. PSPRECOMP_TAGTEAM_XREC_OLD=1 (--env) fails it (NO owner record for the 3rd)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=%d' % fpp] + (['PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST=' + kolist] if kolist else ['PSPRECOMP_TAGTEAM_TAGMENU_FREE=1']) + (['MP_SAVE=' + save_a] if save_a else []) + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team1', '--battle', '--n', '2', '--cpus', '0',
           '--tag', '--tag-ev', '--extra', str(fpp - 2), '--secs', '150', '--post-cross', '110', '--slot', str(lock[0]), '--out', out, '--env', env] + (['--env-b', env_b] if env_b else []) + (['--tagmenu', tagmenu] if tagmenu else [])
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    m3 = [m.group(1) for m in (re.search(r'\[FIGHTERS\] my 3RD pick: char (\d+)', l) for l in L) if m]
    v.check(bool(m3), 'copy A picked a 3rd fighter (%s)' % (m3[0] if m3 else 'none'))
    tb = [l for l in L if "[TTREC] the lobby's party data table" in l]
    v.check(bool(tb) and ' 4 member' not in tb[-1] and ' 2 member' not in tb[-1], 'the party data table has the 3rd picks too (%s)' % (tb[-1].split(': ', 1)[-1][:90] if tb else 'none'))
    no = [l for l in L if 'NO owner record' in l]
    v.check(not no, 'every fighter called in has his owner\'s record (%d without: %s)' % (len(no), no[0].split('] ', 1)[-1][:70] if no else ''))
    ci = [l for l in L if '[TAGTEAM] t=' in l and 'slot call-in:' in l]
    if tagmenu:
        tg = [l for l in L if '[TAGMENU] t=' in l and ' tags in (fresh)' in l]
        v.check(len(tg) >= 4, 'the tag-in menu brought reserves in fresh (%d fresh tag-ins)' % len(tg))
    else:
        v.check(len(ci) >= 2, 'the KOs at 30 / 50 s bring the 2nd and the 3rd fighter in (%d slot call-ins)' % len(ci))
    ds = [l for l in L if '[NETSYNC] DESYNC' in l]
    v.check(not ds, 'no desync (%d DESYNC lines%s)' % (len(ds), (': ' + ds[0].split('] ', 1)[-1][:80]) if ds else ''))
    # The VS cards show every reserve and the opponent info page lists every opponent fighter
    vc = [l for l in L if '[TTVS] ffa cards' in l]
    v.check(bool(vc) and all(t.endswith('+%d' % (fpp - 1)) for t in vc[-1].split(':', 1)[-1].split()), 'the VS page shows each player\'s %d fighters (%s)' % (fpp, vc[-1].split(': ', 1)[-1] if vc else 'no [TTVS] ffa cards line'))
    op = [int(m.group(1)) for m in (re.search(r'\[OPPINFO\] page \w+: (\d+) opponent', l) for l in L) if m]
    v.check(bool(op) and op[-1] >= fpp, 'the opponent info page lists the %d opponent fighters (%s)' % (fpp, op[-1] if op else 'no [OPPINFO] page line'))
    inv = [l for l in L if '[INVIS]' in l and ' slot: ' in l and ' model 00000000 ' in l]
    v.check(not inv, 'every slot fighter has a model (%d lines without: %s)' % (len(inv), inv[0].split('] ', 1)[-1][:80] if inv else ''))
    return v.ok, v.lines


def check_mp_team1v1_teamlock(a, out):
    """17 Dec (user: "1v1 tag team: do not allow players to change teams, dont even show the teams button or allow it to be selected"): Team 1 vs 1, two humans on the
    players screen; copy B walks to where the TEAM field was (Left from MAIN) and presses Cross to join team A: his team stays B (no TEAM field to land on).
    PSPRECOMP_TAGTEAM_TEAMLOCK1_OLD=1 (--env) fails it (B joins team A)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team1', '--battle', '--n', '2', '--cpus', '0',
           '--my-team', 'B:0', '--secs', '20', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    LB = log_lines(os.path.join(out, 'run_B.log')) if os.path.exists(os.path.join(out, 'run_B.log')) else []
    v.check(any('ffao cursor row id' in l for l in LB), "copy B reached the players screen")
    ch = [l for l in LB if 'Teams: my team -> A' in l]
    v.check(not ch, 'copy B could not join team A (%d team changes: %s)' % (len(ch), ch[0].split('] ', 1)[-1][:60] if ch else ''))
    return v.ok, v.lines


def check_sp_team1v1(a, out):
    """17 Dec (user: "offline you should be able to fight a cpu in quick battle > tag team"): single player, the lobby's Team 1 vs 1 (mode 1 size 1, test aid
    PSPRECOMP_TAGTEAM_TEST_LOBBYMODE=1,1) with the save's party: one fighter a side (no extra spawned), the human is KO'd at 14 s and his next party member comes
    into the slot in the same battle. PSPRECOMP_TAGTEAM_ONEVONE_OLD=1 (--env) fails it (mode 1 size 1 was a 2 vs 2: extras on the stage)."""
    v = Verdict()
    p = fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TAGTEAM_TEST_LOBBYMODE=1,1', 'PSPRECOMP_TAGTEAM_KOLIST=human:14', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'] + a.env_extra, 40, extra=['--party-save'])
    L = log_lines(fast_wait([p])[0])
    v.check(any('[LOBBY] single player: Team 1 vs 1 on' in l for l in L), 'the lobby\'s Team 1 vs 1 is on')
    sp = [l for l in L if '[TAGTEAM] spawn side' in l]
    v.check(not sp, 'one fighter a side: no extra spawned (%d)' % len(sp))
    ci = [l for l in L if '[TAGTEAM] t=' in l and 'slot call-in:' in l]
    v.check(bool(ci), 'the KO brings his next party member into the slot (%s)' % (ci[0].split('slot call-in: ', 1)[-1][:50] if ci else 'no slot call-in'))
    v.check(any('[PTRFX]' in l and 'Target Indicator' in l and 'stopped' in l for l in L), "the old body's Target Indicator (cyan crystal) is stopped at the rebuild (PSPRECOMP_TAGTEAM_PTRFX_OLD fails it)")
    return v.ok, v.lines


def check_sp_sas_keyon(a, out):
    """#18 (a loud sound at battle start): the battle's files load over the sample of the menu sound that still plays. The voice plays on from the bytes it had at its key-on
    ([SASSTALE], runtime psp_hle_sas.cpp). PSPRECOMP_SAS_LIVE_OLD=1 (--env) fails it (the new bytes play)."""
    v = Verdict()
    L = [l for l in log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'plain', list(a.env_extra), 5)])[0]) if '[SASSTALE]' in l]
    v.check(bool(L), 'the menu sound\'s sample is overwritten while it plays (the case is exercised: %d)' % len(L))
    v.check(bool(L) and all('the sample from the key-on plays on' in l for l in L), 'the voice keeps its own sample')
    return v.ok, v.lines


def check_sas_volume(a, out):
    """28 Dec (user, RP6: static noise at tag-ins): the camera is NaN for a few frames of a tag-in's rebuild, the game's 3D sound then asks for volume INT_MAX, and the
    mix overflowed into full-scale noise. The console refuses such a volume (runtime/tests/test_sas_keyon.cpp). PSPRECOMP_SAS_VOL_OLD=1 (--env) fails it."""
    v = Verdict(); os.makedirs(out, exist_ok=True)
    rt = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../runtime'); exe = os.path.join(out, 'test_sas_keyon')
    b = subprocess.run(['c++', '-std=c++20', '-O1', '-I', rt + '/include', '-I', rt + '/src', '-I', os.path.abspath(a.work) + '/output/include',
                        rt + '/tests/test_sas_keyon.cpp', rt + '/tests/stub_wmap.cpp', '-o', exe], capture_output=True, text=True)
    if not v.check(b.returncode == 0, 'the test builds (%s)' % (b.stderr.strip()[-300:] or 'ok')):
        return v.ok, v.lines
    r = subprocess.run([exe], capture_output=True, text=True, env=dict(os.environ, **dict(kv.split('=', 1) for kv in a.env_extra)))
    v.check(r.returncode == 0, 'an out-of-range volume is refused (%s)' % ' | '.join(l for l in r.stdout.splitlines() if 'volume' in l or 'range' in l))
    return v.ok, v.lines


SPS_CASES = {   # sp_shared_<case>: sps_menus.py arguments; fighters 15 / 3 are picked for you, in the Free-for-all 20 for the first CPU, the other CPUs are drawn
    '1v1': (['--mode', '1v1', '--fight', '30', '--env', 'PSPRECOMP_TAGTEAM_KOLIST=human:14', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'], 2, 2),
    # two local players: the two-team plan (one player: the seat rules, sp_2v2_solo / sp_3v3_solo)
    '2v2': (['--mode', '2v2', '--fight', '10', '--forfeit', '--env', 'PSPRECOMP_TAGTEAM_SPLIT=2', 'PSPRECOMP_TEST_VPADS=2'], 4, 4),
    '3v3': (['--mode', '3v3', '--fight', '10', '--env', 'PSPRECOMP_TAGTEAM_SPLIT=2', 'PSPRECOMP_TEST_VPADS=2'], 5, 5),
    'split': (['--mode', 'ffa', '--fight', '10', '--env', 'PSPRECOMP_TAGTEAM_SPLIT=2', 'PSPRECOMP_TEST_VPADS=2'], 0, 0),
    # the join screen (LOCAL PLAYERS): three controllers press Cross, the third changes to team B, the first presses START
    'join': (['--mode', '2v2', '--fight', '10', '--shots', '--lobby', 'cross,J 1 1 0 0 200,J 2 1 0 0 200,J 3 1 0 0 200,J 3 2000 0 0 200,shot join,J 1 40 0 0 200,down',
              '--env', 'PSPRECOMP_SPLIT_LOBBY=1', 'PSPRECOMP_TEST_VPADS=3', 'PSPRECOMP_PAD_BACKGROUND=1'], 4, 4),
    'ffa': (['--mode', 'ffa', '--fight', '10', '--forfeit'], 2, 2),
    'pick': (['--mode', '2v2', '--pick', 'tag'], 0, 0),
    'circle': (['--mode', '2v2', '--circle'], 0, 0)}


def check_sp_shared(a, out, case):
    """Offline Tag Team uses the online players screen (tools/sps_menus.py: the real menus from the title). 1v1 / 2v2 / 3v3 / ffa: the picks 15 and 3 lead your team, every
    fighter of the battle's records is there once and nobody is missing; 1v1: a KO brings the tag-in; 2v2 / ffa: a forfeit comes back to the screen with the picks kept.
    pick: the game's Player Select fills the field it was opened for. circle: back to the Mode Select, no leave dialog. PSPRECOMP_TAGTEAM_SPSHARED_OLD=1 (--env) fails all."""
    v = Verdict()
    args, mine, foes = SPS_CASES[case]
    ev = 'tt.char main 15' + (';tt.char tag 3' if case != 'pick' else '') + (''.join(';tt.cpu set 0 0 %d -1' % c for c in (20, 21, 22, 23)) if case == 'ffa' else '')   # (one the random draw shows already is refused: the last accepted one counts)
    args = list(args); env = args[args.index('--env') + 1:] if '--env' in args else []; args = args[:args.index('--env')] if '--env' in args else args
    o = os.path.join(out, 'run')
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sps_menus.py'), o, '--work', os.path.abspath(a.work), '--ev', ev] + args + ['--env'] + env + list(a.env_extra),
                       capture_output=True, text=True, timeout=600)
    L = log_lines(os.path.join(o, 'run_30.log'))
    v.check(any('[SPSHARED] players screen up' in l for l in L), 'the shared players screen opens (rc %d%s)' % (r.returncode, ''.join(' | ' + x.strip() for x in r.stdout.splitlines() if 'NOT SEEN' in x)))
    v.check(not any('[LEAVEDLG] open' in l for l in L), 'no online leave dialog')
    if mine:
        sb = next((l for l in L if '[TAGTEAM] setup block:' in l), '')
        teams = [[int(x) for x in m.split()][:n] for m, n in zip(re.findall(r'team\d:n\d+ ([\d ]+)', sb), (mine, foes))]
        ns = [int(x) for x in re.findall(r'team\d:n(\d+)', sb)]
        v.check(ns == [mine, foes] and teams and teams[0][:2] == [15, 3], 'the battle has your picks and %d v %d fighters (%s)' % (mine, foes, sb.split('team0', 1)[-1][:60]))
        fl = [c for t in teams for c in t]
        v.check(bool(fl) and 0 not in fl and len(set(fl)) == len(fl), 'no fighter twice, none missing (%s)' % fl)
        v.check(any('[FIGHTER] gt=' in l for l in L), 'the fight runs')
    if case == 'ffa':
        cf = [tuple(int(x) for x in m) for m in (re.findall(r'P[234][^\n]*?main (\d+), tag-in (\d+)', '\n'.join(l for l in L if '[FFA]' in l)))][-3:]
        got = [int(m) for l in L for m in re.findall(r'tt\.cpu set 0 0 (\d+) -1 -> OK', l)]
        v.check(len(cf) == 3 and bool(got) and cf[0][0] == got[-1] and all(m and 0 < t < 64 for m, t in cf), 'the CPU you picked fights and every CPU has a fighter and a tag-in (picked %s: %s)' % (got[-1:], cf))
    if case in ('2v2', '3v3', 'split'):   # 26 Dec: the seat rules had switched the split screen of the Free-for-all off
        v.check(any('[SPLIT1] views on: 2' in l for l in L) and any('[SPLIT1] view 2: fighter' in l for l in L), 'two local players: two views')
    if case == 'join':
        j = [re.search(r'\[JOIN\] player (\d): .* team (\d)', l) for l in L]; j = [m[1] for m in j if m]
        v.check(j == ['1', '2', '3'], 'three controllers join as players 1, 2, 3 (%s)' % j)
        v.check(any('[SPLIT1] lobby: 3 local players' in l for l in L) and any('[LOCALPAD] 3 players (joined)' in l for l in L), 'the lobby takes them, each with the own controller (%s)' % ([l.split('lobby: ')[1].strip() for l in L if '[SPLIT1] lobby:' in l][-1:]))
        v.check(any('[SPLIT1] views on: 3' in l for l in L), 'three views')
    if case == '1v1':
        v.check(any('slot call-in:' in l for l in L), 'the KO brings the tag-in into the slot')
    if '--forfeit' in args:
        v.check(any('[SPSHARED] back from the battle: picks main 15 tag 3' in l for l in L), 'back from the battle with the picks kept')
    if case == 'pick':
        v.check(any(re.search(r'back from Player Select: field 3 = [1-9]\d*$', l.rstrip()) for l in L), 'Player Select fills the TAG-IN it was opened for')
    if case == 'circle':
        i = next((k for k, l in enumerate(L) if '[SPSHARED] Circle: back to the Mode Select' in l), None)
        v.check(any('[ONLINEMS] Teams: my team -> -' in l for l in L) and any('the offline flow is over' in l for l in L), 'the offline team, CPU picks and plan are cleared (else an online 1 vs 1 joined later cannot start)')
        v.check(i is not None and any('[MODESEL] open: cursor on Team 2 vs 2' in l for l in L[i:]), 'Circle opens the Mode Select on the mode it came from')
    return v.ok, v.lines


def sp_solo_run(a, out, mode, extra, env):
    """one offline Free-for-all / Custom battle through the real menus (tools/sps_menus.py): (its lines, the log)"""
    o = os.path.join(out, 'run')
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sps_menus.py'), o, '--work', os.path.abspath(a.work), '--mode', mode, '--shots', '--fight', '2'] + extra +
                       ['--env', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TEST_LOBBYROWS=1'] + env + list(a.env_extra), capture_output=True, text=True, timeout=900)
    err = ('NOT SEEN: the harness stopped: ' + (r.stderr.strip().splitlines() or ['no message'])[-1] + '\n') if r.returncode else ''
    with open(os.path.join(out, 'steps.txt'), 'w') as f: f.write(r.stdout + r.stderr)
    return r.stdout + err, log_lines(os.path.join(o, 'run_30.log'))


def check_sp_ffa_solo(a, out, mode):
    """25 Dec (user: port the online Free-for-all offline, six fighters, Custom teams, no networking): the real menus from the title, offline. ffa: you + 5 CPUs, Custom: two
    teams. Six fighters stand on the stage on seats 0-5, SELECT + Triangle tags your own reserve in (TAGMENU_FREE), no network socket is opened after the Mode Select and no
    lock-step, roster wait or room ran. PSPRECOMP_TAGTEAM_FFASOLO_OLD=1 (--env) fails it (four fighters, no menu, no Custom row).
    26 Dec (user: "all offline modes should have tag-in options like online"): 1v1 / 2v2 / 3v3 the same with 2 / 4 / 6 seats in two teams, the first CPU an enemy.
    PSPRECOMP_TAGTEAM_PRESETSOLO_OLD=1 (--env) fails those (no tag-in rows, no menu)."""
    seats_n = {'1v1': 2, '2v2': 4}.get(mode, 6)
    v = Verdict(); so, L = sp_solo_run(a, out, mode, ['--ev', 'tt.char main 15;tt.char tag 3', '--tag'], [])
    v.check(any(re.search(r'\[FFASOLO\] offline .* on the seat rules: \d fighters on the stage, %d seats' % seats_n, l) for l in L), 'the battle runs on the seat rules with %d seats%s' % (seats_n, ''.join(' | ' + x.strip() for x in so.splitlines() if 'NOT SEEN' in x)))
    seats = {int(m.group(2)): m.group(1) for l in L for m in [re.search(r'\[TEAMS\] fighter (\w+) .*sits on seat (\d+)', l)] if m}
    v.check(set(range(seats_n)) == set(seats) and len(set(seats.values())) >= seats_n, '%d bodies on seats 0-%d (%s)' % (seats_n, seats_n - 1, sorted(seats)))
    teams = next((l for l in L if re.search(r'\[TEAMS\] [46] players', l)), '')
    st = [l.split("seats' teams ")[1].strip().split(',')[:seats_n] for l in L if "[TEAMS] Teams mode: the seats' teams" in l][-1:]
    if mode != 'ffa':
        v.check(bool(st) and st[0].count(st[0][0]) * 2 == seats_n and st[0][0] != st[0][1], 'two even teams, the first CPU an enemy (%s)' % st)
    rows = [l.split(': ', 1)[-1] for l in L if '[TTLOBBYROWS]' in l][-1:]
    v.check(bool(rows) and all(k in rows[0] for k in ('TAG-IN', 'TAG COOLDOWN', 'TAG COST', 'TAG TIMING', 'BANTER INTRO')), 'the Battle Lobby has the tag-in rows (%s)' % rows)
    v.check(('6 teams' if mode == 'ffa' else '2 teams') in teams, 'the team model (%s)' % teams.strip()[:120])
    jobs = [[l.split('row): ')[1] for l in L if '[CPUJOB] ' + k in l][-1:] for k in ('players screen', 'battle')]
    v.check(jobs[0] and jobs[1] and jobs[1][0].startswith(jobs[0][0]), 'the CPUs fight with the jobs the players screen showed (%s)' % jobs)
    v.check(any(re.search(r'\[TAGMENU\] t=[\d.]+s stream 0 .*his own .* tags in', l) for l in L), 'SELECT + Triangle tags your reserve in')
    maps = [m for l in L for m in [re.search(r'\[MINIMAP\] on the (\w+), down to (-?\d+), the panels start at (-?\d+)', l)] if m]   # 26 Dec (user: "Move mini map"): it lay on two panels (PSPRECOMP_TAGTEAM_MINIMAP_SIDE_OLD=1)
    v.check(bool(maps) and int(maps[-1][2]) <= int(maps[-1][3]), 'the mini map ends above the fighter panels (%s)' % (maps[-1][0] if maps else 'no line'))
    v.check('NEW SOCKETS 0 (debug socket seen: True' in so, 'no network socket was opened (%s)' % ''.join(x for x in so.splitlines() if 'SOCKETS' in x)[:160])
    bad = [l for l in L if re.search(r'\[ROSTERWAIT\]|\[ONLINEMS\] room|\[LEAVEDLG\] open|\[TTLOCK\] stream \d+ driven by', l)]
    v.check(not bad, 'no lock-step, roster wait or room (%s)' % (bad[0].strip()[:120] if bad else 'none'))
    return v.ok, v.lines


def check_sp_ffa_cputag(a, out):
    """25 Dec: offline the CPUs tag in by choice, under the tag-in rules of the lobby. Everybody has 300 HP at battle second 14: a CPU slot fighter or extra that can act tags its
    own reserve in; none tags within the cooldown of its team. PSPRECOMP_TAGTEAM_CPUTAGIN_OLD=1 (--env) fails it."""
    v = Verdict(); so, L = sp_solo_run(a, out, 'ffa', ['--ev', 'tt.char main 15;tt.char tag 3', '--until', '45'], ['PSPRECOMP_TAGTEAM_DEBUG_LOWHP=14'])
    tin = [(float(m.group(1)), int(m.group(2)), int(m.group(3))) for l in L for m in [re.search(r'\[TAGMENU\] t=([\d.]+)s stream (\d+) \(team (\d+)\): .*his own .* tags in', l)] if m]
    cpu = [t for t in tin if t[1] != 0]
    v.check(len({t[1] for t in cpu}) >= 2, 'CPUs tag their reserve in (%s)' % ['%.0f s stream %d' % t[:2] for t in cpu])
    v.check(all(y[0] - x[0] >= 9.9 for x, y in zip(cpu, cpu[1:]) if x[2] == y[2]), 'the cooldown of 10 s holds')
    bad = [l for l in L if re.search(r'rebuild refused|\[timeout\]|SIGSEGV|\[CRASH\]', l)]
    v.check(not bad, 'no refused rebuild, no crash (%s)' % (bad[0].strip()[:120] if bad else 'none'))
    return v.ok, v.lines


def check_sp_ffa_earlytag(a, out):
    """26 Dec (user: nobody tags in or out during the banter): everybody has 300 HP from battle second 7 (at 4 a slow machine was still setting the fighters up: one was KO'd by it), while the opening lines still run: no CPU tags in before the fight starts, and
    they do afterwards. PSPRECOMP_TAGTEAM_EARLYTAG_OLD=1 (--env) fails it."""
    v = Verdict(); so, L = sp_solo_run(a, out, 'ffa', ['--ev', 'tt.char main 15;tt.char tag 3', '--until', '45'], ['PSPRECOMP_TAGTEAM_DEBUG_LOWHP=7'])
    go = next((float(m.group(1)) for l in L for m in [re.search(r'\[TAGMENU\] t=([\d.]+)s the fight starts', l)] if m), None)
    tin = [float(m.group(1)) for l in L for m in [re.search(r'\[TAGMENU\] t=([\d.]+)s stream .* tags in', l)] if m]
    v.check(go is not None and go > 5, 'the fight starts after the low HP (%s s)' % go)
    v.check(go is not None and not [t for t in tin if t < go], 'nobody tags in before it (tag-ins at %s)' % tin[:6])
    v.check(go is not None and any(t >= go for t in tin), 'CPUs tag in afterwards')
    return v.ok, v.lines


def check_sp_custom_line(a, out):
    """25 Dec: Custom offline with the lobby's ON STAGE at 4 of 6 and FIGHTERS at 5 a team: two CPU seats wait and come in when a team mate falls; your seat keeps the slot while you have a
    fighter left, and comes back with it. Nobody has more than 300 HP from battle second 12. PSPRECOMP_TAGTEAM_FFASOLO_OLD=1 (--env) fails it."""
    v = Verdict(); so, L = sp_solo_run(a, out, 'custom', ['--ev', 'tt.char main 15;tt.char tag 3', '--lobby', 'down,down,down,down,left,left,down,down,down,down,down,right,right,right', '--until', '200'],
                                       ['PSPRECOMP_TAGTEAM_DEBUG_LOWHP=12', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'])
    v.check(any('[FFASOLO] offline Free-for-all on the seat rules: 4 fighters on the stage, 6 seats' in l for l in L), 'four of six on the stage%s' % ''.join(' | ' + x.strip() for x in so.splitlines() if 'NOT SEEN' in x))
    came = sorted({int(m.group(1)) for l in L for m in [re.search(r'\[ROTATE\].*waiting seat (\d+) \(CPU', l)] if m})
    v.check(len(came) >= 1, 'waiting CPU seats come in (%s)' % came)
    rows = next((l for l in L if "[CPUPLAN] battle CPU rows' " in l), '')
    v.check(bool(rows), 'the team shares FIGHTERS, as online (%s)' % rows.strip()[:140])
    v.check(not any(re.search(r'\[ROTATE\].* seat 0 .*goes to the end', l) for l in L), 'your seat never goes into the line')
    bad = [l for l in L if re.search(r'SIGSEGV|\[CRASH\]', l)]
    v.check(not bad, 'no crash (%s)' % (bad[0].strip()[:120] if bad else 'none'))
    return v.ok, v.lines


def check_sp_modesel_last(a, out):
    """17 Dec (user: "only have the cursor on it by default the first time you go to the menu, otherwise it's the last played mode"): Battle Mode > Tag Team Battle
    (tools/menu_shots.py, row 4), the Mode Select opens on Team 1 vs 1; Down, Cross (Team 2 vs 2, the Battle Lobby), Circle (the players screen), Circle: it opens on Team 2 vs 2.
    PSPRECOMP_TAGTEAM_MSLAST_OLD=1 (--env) fails it (Team 1 vs 1 every time)."""
    v = Verdict()
    env = dict(os.environ, MENU_WORK=os.path.abspath(a.work), PSPRECOMP_CLOUD='0')
    for kv in a.env_extra:
        k, _, val = kv.partition('='); env[k] = val
    subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'menu_shots.py'), 'start', os.path.join(out, 'ms'), '--nav', 'down,down,down,down,cross,down,cross,circle,circle'],   # (menu_shots empties its out dir)
                   capture_output=True, text=True, timeout=400, env=env)
    op = [l.split('cursor on ', 1)[-1].strip() for l in log_lines(os.path.join(out, 'ms', 'run_30.log')) if '[MODESEL] open:' in l]
    v.check(len(op) >= 2 and op[0].startswith('Team 1 vs 1') and op[1].startswith('Team 2 vs 2'), 'first open on Team 1 vs 1, the second on the last chosen Team 2 vs 2 (%s)' % op)
    return v.ok, v.lines


def check_mp_tag_back(a, out):
    """17 Dec (desktop device test: "I tagged from kain to terra then back to kain and now im invisible"): Teams, 4 humans, copy A tags in his tag-in, then tags his main
    back in. His new graphics object had no model ([INVIS] model 00000000): the claim guard held back the body in between's freed entries (the rebuild runs the destructor
    with call(), past dtor_hook). Now a destroyed body's claimed entries are forgotten: after the tag back every [INVIS] line of A's slot fighter has a model.
    PSPRECOMP_TAGTEAM_GFXFORGET_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TAGMENU_CD=0'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--secs', '120', '--post-cross', '60', '--tagmenu', '9:0:tri;22:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    tin = [(i, m) for i, l in enumerate(L) for m in [re.search(r'\[TAGMENU\] t=[\d.]+s stream (\d+) .*: (.+) tags out .*his own (.+) tags in', l)] if m]
    v.check(len(tin) >= 2 and tin[1][1].group(3) == tin[0][1].group(2), 'copy A tagged out and back in (%s)' % ['%s -> %s' % (m.group(2), m.group(3)) for _, m in tin])
    if len(tin) >= 2:
        back = tin[1][0]
        inv = [m for m in (re.search(r'\[INVIS\] t=[\d.]+s \w+ char \d+ slot: gfx (\w+) model (\w+)', l) for l in L[back:]) if m]
        v.check(bool(inv) and all(m.group(2) != '00000000' for m in inv), 'after the tag back the slot fighter has a model (%s)' % sorted({m.group(2) for m in inv}))
    return v.ok, v.lines


def check_mp_tag_menu_players(a, out):
    """16 Dec (#232 phase 4, the tag-in menu with players only): 4 humans with a tag-in each (A B A B), ON STAGE 3: two slots, one player's extra, one
    waiting player. Every copy presses SELECT + Triangle at 9 s (bench place 1: his own next fighter) and SELECT + Circle at 22 s (place 2: his team's waiting
    player, where there is one). The extra's own tag-in comes in (two tags asked on one frame: the second waits for the first's rebuild), a waiting player
    tags in for a team mate and his machine drives that body; the same lines on every copy, NETSYNC 0. PSPRECOMP_TAGTEAM_TAGMENU_EXTRA_OLD=1 (--env) fails
    the extra line (slot fighters only). Two fixes keep a second tag on the same frame from being refused as busy: a menu tag has no entrance, and a tag
    blocked by another fighter's entrance waits (up to 240 ticks): since the menu tags play the call-in's entrance again (16 Dec, the user's banter rule),
    --env PSPRECOMP_TAGTEAM_TAGMENU_WAIT_OLD=1 fails it (the second tag is refused as busy; tmp4_both had shown it with the entrances on);
    TAGMENU_BANTER_OLD=1 with WAIT_OLD=1 passes (no entrances: nothing to wait for)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TAGMENU_CD=0'] + list(a.env_extra))   # (no team cooldown: which copy is on which team follows the MACs)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--secs', '150', '--on-stage', '3', '--post-cross', '45',
           '--tagmenu', ';'.join('9:%d:tri;22:%d:circle' % (i, i) for i in range(4)), '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran its 45 s on every copy (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None
    for side in 'ABCD':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tm = [re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', re.sub(r't=[\d.]+s', '', l.strip())) for l in lines if re.search(r'\[TAGMENU\] t=[\d.]+s stream \d+ ', l)]
        xo = [l for l in tm if re.search(r'stream [2-9] \(team \d+\): \S+ tags out .* his own \S+ tags in', l)]
        v.check(bool(xo), "copy %s: a player's extra tagged his own next fighter in (%s)" % (side, xo[0][-70:] if xo else '; '.join(l[-60:] for l in tm if 'stream 2' in l or 'stream 3' in l) or 'no extra line'))
        wp = [l for l in tm if re.search(r'to the end of the line; waiting seat \d+ \(player, ', l)]
        v.check(bool(wp), 'copy %s: a waiting player tagged in for a team mate (%s)' % (side, wp[0][-70:] if wp else 'none'))
        if first is None: first = tm
        else: v.check(tm == first, 'copy %s: the same menu lines as copy A (%d / %d)' % (side, len(tm), len(first)))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_tag_cpu_extra(a, out):
    """16 Dec (#232, the tag-in menu): a CPU seat takes a player's extra. 3 humans (A B A) + 2 CPU rows on team A, ON STAGE 3: the host and copy C
    (team A) are on the stage, C's fighter is the extra. Copy C presses SELECT + Triangle at 9 s (bench place 1: team A's next waiting seat, a
    CPU): the extra's stream stops, the AI drives the rebuilt body ("is now AI-driven"), the same menu lines on every copy, NETSYNC 0.
    PSPRECOMP_TAGTEAM_TAGMENU_CPUXTRA_OLD=1 (--env: refused "a CPU can't take your place yet") fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '2',
           '--ffa-teams', '5', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '0,0', '--on-stage', '3', '--post-cross', '25',
           '--tagmenu', '9:2:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran on every copy (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tm = [re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', re.sub(r't=[\d.]+s', '', l.strip())) for l in lines if re.search(r'\[TAGMENU\] t=[\d.]+s stream \d+[ :]', l) and 'toast' not in l]
        xo = [l for l in tm if re.search(r'stream [2-9] \(team \d+\): seat \d+\'s \S+ tags out .* waiting seat \d+ \(CPU, ', l)]
        v.check(bool(xo), "copy %s: a CPU seat tagged in for the player's extra (%s)" % (side, xo[0][-70:] if xo else '; '.join(l[-60:] for l in tm if 'refused' in l) or 'no line'))
        v.check(any('a CPU seat takes the extra: no pad drives it now' in l for l in tm), 'copy %s: the extra went to the AI' % side)
        ch = re.search(r'\(CPU, ([^)]+)\) tags in', xo[0]).group(1) if xo else None
        v.check(bool(ch) and any(re.search(r'\[TTLOCK\] t=[\d.]+s [0-9A-F]{8} \(char \d+\) is now AI-driven', l) for l in lines), 'copy %s: the rebuilt body is AI-driven' % side)
        if first is None: first = tm
        else: v.check(tm == first, 'copy %s: the same menu lines as copy A (%d / %d)' % (side, len(tm), len(first)))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_tag_rules(a, out):
    """16 Dec (#232, the host's tag-in rules): the mp_tag_menu layout with the host's lobby set to "TAG-IN: KO only" (test aid
    PSPRECOMP_TAGTEAM_TAGRULE_LOBBY=1, host only: the other copies get it in the host's beacon). Every copy takes "KO only" for the battle, copy A's
    SELECT + Triangle is refused for it and his toast says so, and the host's battle lobby shows the four rule rows (TAG-IN, TAG COOLDOWN, TAG COST,
    TAG TIMING). PSPRECOMP_TAGTEAM_TAGRULEROWS_OLD=1 (--env) fails the rows line; PSPRECOMP_TAGTEAM_TAGRULESYNC_OLD=1 (the rules not in the host's roster: members took "menu + KO" and the battle desynced, 16 Dec) fails B and C."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TEST_LOBBYROWS=1', 'PSPRECOMP_TAGTEAM_TAGRULE_LOBBY=1', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1', '--on-stage', '4', '--post-cross', '20',
           '--tagmenu', '9:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran on every copy (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        ru = [l for l in lines if '[TAGMENU] rules this battle:' in l]
        v.check(bool(ru) and 'KO only' in ru[-1], 'copy %s: the battle takes the host\'s "KO only" (%s)' % (side, ru[-1].strip()[-70:] if ru else 'no rules line'))
        if side == 'A':
            v.check(any(re.search(r'tag-in to place 1 refused: the host set tag-ins to KO only', l) for l in lines), "copy A: his tag-in was refused for the host's KO-only rule")
            v.check(any('toast refused: tag-ins on KO only (host rule)' in l for l in lines), 'copy A: the toast said why')
        rows = [l for l in lines if '[TTLOBBYROWS]' in l and 'mode 3' in l]
        if any('host 1' in l for l in rows):
            v.check(any(all(k in l for k in ('TAG-IN', 'TAG COOLDOWN', 'TAG COST', 'TAG TIMING')) for l in rows), 'copy %s (host): the battle lobby shows the four tag-in rule rows' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_tag_neutral(a, out):
    """16 Dec (#232, the TAG TIMING rule "Neutral only", the default): the mp_tag_menu layout, copy A asks a tag-in while his fighter counts as busy
    (test aid PSPRECOMP_TAGTEAM_TEST_NOTNEUTRAL=300: busy for the first 300 ticks of the wait, on every copy). The tag-in waits (log + "waits" toast),
    then after 240 ticks it is refused "not while attacking or being hit" (log + toast), nobody tags in, and the copies stay in sync.
    PSPRECOMP_TAGTEAM_TAGMENU_NEUTRAL_OLD=1 (--env: no neutral rule) fails it (the tag-in goes through at once). 16 Dec: the tag-in first waits 60 frames for an
    entrance (TEST_TAGENTR); PSPRECOMP_TAGTEAM_TAGWAIT2_OLD=1 (the shared wait count) fails it: no neutral-wait line."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_NOTNEUTRAL=300', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TEST_TAGENTR=60'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1', '--on-stage', '4', '--post-cross', '25',
           '--tagmenu', '9:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran on every copy (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        v.check(any('the tag-in waits until the fighter can act (neutral only)' in l for l in lines), 'copy %s: the tag-in waited for neutral' % side)
        v.check(any(re.search(r'refused: not in neutral', l) for l in lines), "copy %s: then it was refused (the TAG TIMING rule)" % side)
        v.check(not any(re.search(r'\[TAGMENU\] t=[\d.]+s stream \d+ \(team \d+\): .* tags out', l) for l in lines), 'copy %s: nobody tagged in' % side)
        if side == 'A':
            v.check(any('toast waits: when your fighter can act' in l for l in lines), 'copy A: the "waits" toast')
            v.check(any('toast refused: not while attacking or being hit' in l for l in lines), 'copy A: the refusal toast said why')
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_room_start_loss(a, out):
    """27 Dec (10-copy soak): the host's "the room starts" message reaches the members one after the other, and each leaves the room's matching as soon as it has it. With one
    message repeated (400 ms) the first ones were gone before the last one was told; the game took that for members who quit: "Room has been deleted due to a connection
    error" for everyone. Three copies, free-for-all: the host's second message gets lost three times (PSPRECOMP_ADHOC_TEST_DATADROP=3) and no member's acknowledgement
    arrives (PSPRECOMP_ADHOC_TEST_ACKDROP=1). All three must reach the fight. PSPRECOMP_ADHOC_LEAVEHOLD_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_ADHOC_TEST_DATADROP=3', 'PSPRECOMP_ADHOC_TEST_ACKDROP=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--secs', '10',
           '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=400)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    log = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else [] for c in 'ABC'}
    v.check(any('data 2 to' in l and 'retransmit 3' in l for l in log['A']), "copy A (host): the second start message was repeated three times (the test's own loss)")
    v.check(any('counts as acknowledged by' in l for l in log['A']), 'copy A (host): a member that left without its acknowledgement counts as told')
    v.check(any('held: data messages under way' in l for l in log['A']), 'copy A (host): a member that left during the start is not taken for one who quit')
    for c in 'ABC':
        v.check(any('[TTLOCK] start' in l for l in log[c]), 'copy %s: in the battle' % c)
    return v.ok, v.lines


def check_mp_room_overflow(a, out):
    """16 Dec (#232 own room, steps 5.1-5.2): a join past the room's size is kept as an overflow member (in the ad-hoc group, not in the game's room).
    The room is made 3 big (PSPRECOMP_ADHOC_MAXPEERS_TEST=3), 4 copies join a Team 3 vs 3: the host keeps D as an overflow member, D takes the mirrored
    member's card at the start, all four copies reach the battle with the same six seats, each its own fighter, NETSYNC 0.
    PSPRECOMP_TAGTEAM_OWNROOM_OLD=1 fails it (a full room refuses the join as retail does).
    16 Dec (user: "retail screens sized for 10 never see more than 10: can we modify them so the host can see all players including overflow"): the room screen's page 2
    lists D on the host and on a member (B); R on the host shows it; both count 4 players in the room (user: "a count of total connected players on that screen"). PSPRECOMP_TAGTEAM_ROOMPAGE_OLD=1 fails those checks (no page 2)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_ADHOC_MAXPEERS_TEST=3'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team3', '--battle', '--n', '4', '--my-team', 'A:0,B:1,C:0,D:1',
           '--secs', '30', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=600)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    la = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    ld = log_lines(os.path.join(out, 'run_D.log')) if os.path.exists(os.path.join(out, 'run_D.log')) else []
    v.check(any('kept as an overflow member' in l for l in la), 'copy A (host): the 4th join is kept as an overflow member')
    v.check(not any('room full' in l and 'refused' in l for l in la), 'copy A (host): no join refused')
    v.check(any('[OWNROOM] this copy is an overflow member' in l for l in ld), 'copy D: knows it is an overflow member')
    v.check(any('[OWNROOM] room data: card' in l for l in ld), 'copy D: takes the mirrored member\'s card in the room data')
    lb = log_lines(os.path.join(out, 'run_B.log')) if os.path.exists(os.path.join(out, 'run_B.log')) else []
    v.check(any("[ROOMPAGE] room screen: 1 member(s) past the game's ten: D" in l for l in la), 'copy A (host): the room screen lists D past the ten (page 2)')
    v.check(any("[ROOMPAGE] room screen: 1 member(s) past the game's ten: D" in l for l in lb), 'copy B (member): the room screen lists D past the ten (page 2)')
    v.check(any('[ROOMPAGE] page 2' in l for l in la), 'copy A (host): R shows page 2')
    v.check(any('[ROOMPAGE] players in the room: 4' in l for l in la), 'copy A (host): the room screen counts 4 players')
    v.check(any('[ROOMPAGE] players in the room: 4' in l for l in lb), 'copy B (member): the room screen counts 4 players (from the host\'s beacon)')
    lay = {}
    for side in 'ABCD':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        v.check(any('[TTLOCK] start' in l for l in lines), 'copy %s: in the battle' % side)
        v.check(not any('NO owner record' in l for l in lines), "copy %s: every player's fighter comes from its owner's record (PSPRECOMP_TAGTEAM_OVFREC_OLD=1 fails it)" % side)
        t = [re.search(r'\[TEAMS\] (\d+) players, 2 teams: ([\d,]+)', l) for l in lines]; t = [m for m in t if m]
        lay[side] = t[-1].group(2) if t else None
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in lines]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0 and int(nm[-1].group(1)) > 300, 'copy %s: NETSYNC mismatched %s' % (side, nm[-1].group(2) if nm else 'no count'))
        own = [l for l in lines if "is this player's own" in l]
        lay[side + 'own'] = re.search(r'\(char (\d+)\)', own[-1]).group(1) if own else None
    v.check(lay['A'] is not None and len(lay['A'].split(',')) == 6 and all(lay[s] == lay['A'] for s in 'BCD'), 'every copy builds the same six seats (%s)' % lay['A'])
    v.check(len({lay[s + 'own'] for s in 'ABCD'} - {None}) == 4, 'every copy has its own fighter (%s)' % ','.join(str(lay[s + 'own']) for s in 'ABCD'))
    return v.ok, v.lines


def check_mp_room_12(a, out):
    """16 Dec (#232, user: "10+ players by rotation"): 12 humans, 8 copies here + 4 on the desktop (.131, needs it awake), 2 of them overflow members (K, L), Teams 6 vs 6
    with low HP: every copy picks (the overflow members on their game's own row, their pick in the beacon), READY, DONE, the lock-step battle; all copies build the
    same 12 seats, NETSYNC 0, and fighters waiting in the KO order come in (a team's queue gets shorter). PSPRECOMP_TAGTEAM_SEATSBEACON_OLD=1 fails it (the overflow
    members claim the mirrored member's rows: K never registers its pick); PSPRECOMP_TAGTEAM_STAGE6_OLD=1 fails it too (four on the stage, not six)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    sides = 'ABCDEFGHIJKL'
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '12', '--remote', '4',
           '--my-team', ','.join('%s:%d' % (c, i & 1) for i, c in enumerate(sides)), '--main-rights', '0,1,2,3,4,5,d0,d1,d2,d3,d4,d5', '--secs', '150', '--fight',
           '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in sides}
    for c in 'KL':
        v.check(any('[OWNROOM] this copy is an overflow member' in l for l in L[c]), 'copy %s: an overflow member' % c)
        v.check(any(re.search(r'\[FFAROSTER\] my MAIN pick: char [1-9]', l) for l in L[c]), 'copy %s: its pick is in its beacon' % c)
    lay = {}
    for c in sides:
        v.check(any('[TTLOCK] start' in l for l in L[c]), 'copy %s: in the battle' % c)
        t = [re.search(r'\[TEAMS\] (\d+) players, 2 teams: ([\d,]+)', l) for l in L[c]]; t = [m for m in t if m]
        lay[c] = t[-1].group(2) if t else None
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L[c]]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0 and int(nm[-1].group(1)) > 300, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    v.check(lay['A'] is not None and len(lay['A'].split(',')) == 12 and all(lay[c] == lay['A'] for c in sides), 'every copy builds the same 12 seats (%s)' % lay['A'])
    v.check(any(re.search(r'\[FFA\] 12 player\(s\) in the room: free-for-all of up to 6\b', l) for l in L['A']), 'host: six fighters on the stage with 12 players (ON STAGE every seat; PSPRECOMP_TAGTEAM_STAGE6_OLD=1 = four)')
    q = [len(m.group(1).split()) for m in (re.search(r'TEAM B: ([A-Z ]+)$', l.rstrip()) for l in L['A'] if 'KO order shown' in l) if m]
    v.check(len(q) >= 2 and min(q) < max(q), 'copy A: a waiting fighter came in (team B\'s KO-order queue %s)' % q)
    return v.ok, v.lines


def check_mp_room_16(a, out):
    """16 Dec (#232, seats past 12): 16 humans, 8 copies here + 8 on the desktop (.131), 6 overflow members (K-P), Teams 8 vs 8 with low HP: every copy picks,
    READY, DONE, the lock-step battle; all copies build the same 16 seats, NETSYNC 0, six on the stage. PSPRECOMP_TAGTEAM_SEATS16_OLD=1 fails it (12 seats:
    the last four humans have no seat)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    sides = 'ABCDEFGHIJKLMNOP'
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '16', '--remote', os.environ.get('TT_ROOM16_REMOTE', '8'),
           '--my-team', ','.join('%s:%d' % (c, i & 1) for i, c in enumerate(sides)), '--main-rights', '0,1,2,3,4,5,d0,d1,d2,d3,d4,d5,dd0,dd1,dd2,dd3', '--secs', '150', '--fight',
           '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=2400)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in sides}
    for c in 'KLMNOP':
        v.check(any('[OWNROOM] this copy is an overflow member' in l for l in L[c]), 'copy %s: an overflow member' % c)
    lay = {}
    for c in sides:
        v.check(any('[TTLOCK] start' in l for l in L[c]), 'copy %s: in the battle' % c)
        t = [re.search(r'\[TEAMS\] (\d+) players, 2 teams: ([\d,]+)', l) for l in L[c]]; t = [m for m in t if m]
        lay[c] = t[-1].group(2) if t else None
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L[c]]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0 and int(nm[-1].group(1)) > 300, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    v.check(lay['A'] is not None and len(lay['A'].split(',')) == 16 and all(lay[c] == lay['A'] for c in sides), 'every copy builds the same 16 seats (%s)' % lay['A'])
    v.check(any(re.search(r'\[FFA\] 16 player\(s\) in the room: free-for-all of up to 6\b', l) for l in L['A']), 'host: six fighters on the stage with 16 players')
    return v.ok, v.lines


def check_mp_fighters_pp(a, out):
    """16 Dec (#232, user: "in preset game modes other than FFA, each player can have more then 2 fighters. the host should be able to set the limit"): Team 2 vs 2 with
    the host's FIGHTERS at 3 (test aid PSPRECOMP_TAGTEAM_TEST_FPP=3), players 3 and 4 fall twice (28 Dec: a fight at low HP brought the shared character in by chance only): every copy picks a main, a tag-in and a 3RD (event pick 3), the members get the host's
    limit and every player's picks in the roster, a 3rd pick comes in on a KO (an order entry past the record's rows), the same entries on every copy, NETSYNC 0.
    PSPRECOMP_TAGTEAM_FIGHTERS_OLD=1 fails it (no 3RD field: the pick is refused)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=3', 'PSPRECOMP_TAGTEAM_XRACE_OLD=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra0:18,extra1:24,extra0:46,extra1:52', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--battle', '--n', '4',
           '--my-team', 'A:0,B:1,C:0,D:1', '--teams-first', '--tag', '--extra', '1', '--job', '--secs', '85', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in 'ABCD'}
    third = {}
    for c in 'ABCD':
        m3 = [re.search(r'\[FIGHTERS\] my 3RD pick: char (\d+)', l) for l in L[c]]; m3 = [m for m in m3 if m]
        third[c] = int(m3[-1].group(1)) if m3 else 0
        v.check(third[c] > 0, 'copy %s: picked a 3RD fighter (%s)' % (c, third[c] or 'none'))
    for c in 'BCD':
        v.check(any('[FIGHTERS] host\'s roster: picks per player (main+tag-in+3rd,4th,5th): limit 3:' in l for l in L[c]), 'copy %s: the host\'s roster carries the limit 3 and the picks' % c)
    ent = {c: [re.sub(r'^.*?(side \d+: order entry \d+ \(char \d+, player \d+\)).*$', r'\1', l) for l in L[c] if 'comes in; fielded mask' in l and 'order entry' in l] for c in 'ABCD'}
    v.check(bool(ent['A']) and all(ent[c] == ent['A'] for c in 'BCD'), 'every copy brings in the same order entries (%d on A)' % len(ent['A']))
    came = [int(m.group(1)) for m in (re.search(r'order entry \d+ \(char (\d+)', l) for l in ent['A']) if m]
    v.check(any(ch in came for ch in third.values() if ch), 'a 3rd pick came in on a KO (entries %s, 3rd picks %s)' % (came, sorted(third.values())))
    # every 3rd pick fights with the job ITS OWN player gave it (two players may bring the same character). A copy's player number = the seat of its main pick.
    seat = {int(m.group(1)): int(m.group(2)) for m in (re.search(r'\[TEAMS\] fighter \w+ \(fid \d+, char (\d+)\) sits on seat (\d+)', l) for l in reversed(L['A'])) if m}
    want = {}
    for c in 'ABCD':
        main = [m for m in (re.search(r'\[FIGHTERS\] my 3RD pick: char \d+ \(picks (\d+) ', l) for l in L[c]) if m]
        job = [m for m in (re.search(r"\[FIGHTERS\] my pick 3's job: (\d+) \(char (\d+)\)", l) for l in L[c]) if m]
        if main and job and int(main[-1].group(1)) in seat: want[(seat[int(main[-1].group(1))], int(job[-1].group(2)))] = int(job[-1].group(1))
    # (XRACE_OLD above: C's 3RD pick stays the same character as D's tag-in, so the rule for two players with one character is really used)
    v.check(any('own job' in l and "another player's with this character" in l for l in L['A']) or (any('DUPJOB_OLD' in e for e in a.env_extra) and third.get('C') in came), 'a character of two players came in and was asked for by its player (else the match never reached the case)')
    v.check(len(want) == 4, "every copy's 3rd pick has a job of its own (player, char -> job: %s)" % want)
    for c in 'ABCD':
        got, order = [], None   # an extra's order entry comes before its init line, a slot fighter's after it
        inits = [(n, int(m.group(1)), int(m.group(2))) for n, m in ((n, re.search(r'\[JOBFX\] init actor \w+ char (\d+) .* job (-?\d+) advanced', l)) for n, l in enumerate(L[c])) if m]
        for n, l in enumerate(L[c]):
            m = re.search(r'order entry \d+ \(char (\d+), player (\d+)\) comes in; fielded', l)
            if not m or (int(m.group(2)), int(m.group(1))) not in want: continue
            near = [i for i in inits if i[1] == int(m.group(1))]
            if near: got.append((int(m.group(2)), int(m.group(1)), min(near, key=lambda i: abs(i[0] - n))[2]))
        v.check(bool(got) and all(want[(p, ch)] == jb for p, ch, jb in got), "copy %s: the 3rd picks fight with their own player's job (player, char, job: %s; PSPRECOMP_TAGTEAM_DUPJOB_OLD=1 = the first player's with that character)" % (c, got))
    for c in 'ABCD':
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L[c]]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0 and int(nm[-1].group(1)) > 300, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    return v.ok, v.lines


def check_mp_party_panel(a, out):
    """16 Dec (#232 FIGHTERS, user: "fighter 3 is way too small and shows the wrong icon ... I cannot add 3rd fighter for cpu" / "if the rule is 3 total fighters then player A can have 2 and
    player B can have 1"): Teams with the host's FIGHTERS at 4 (test aid PSPRECOMP_TAGTEAM_TEST_FPP=4) as a TEAM total, 2 humans (A B) + 2 CPU rows (CPU 0 with B, CPU 1 with A), low HP.
    A picks a main only, B a main, a tag-in and a 3RD through the party panel, so the shares are unequal (1 and 3). B's fourth fighter is refused (team full). The CPU rows take what is
    left of their team: CPU 1 gets 3 fighters (main + tag-in + 3RD: its chain brings two tag-ins in battle), CPU 0 only its main. Same counts and picks on every copy. The host's FIGHTERS
    floor: with three members in a team Left stops at 3 (the second step down is refused). NETSYNC 0.
    PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1 fails it (face chips, no team budget, no CPU picks 3..)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=4', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '2',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1', '--cpu-teams', '1,0', '--tag', '--tag-copies', '1', '--extra', '1', '--extra-copies', '1', '--party-test', '--floor-test', '--cpu-edit-test',
           '--secs', '420', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env]
    mm = []
    try:
        _r = subprocess.run(cmd, capture_output=True, text=True, timeout=1800); mm = (_r.stdout + _r.stderr).splitlines()   # (mp_fast's log lines go to stderr)
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in 'AB'}
    for c in 'AB':
        v.check(any('[PARTYPANEL] opened' in l for l in L[c]), 'copy %s: the party panel opened' % c)
    m3 = [re.search(r'\[FIGHTERS\] my 3RD pick: char (\d+)', l) for l in L['B']]; m3 = [m for m in m3 if m]
    v.check(bool(m3), 'copy B: picked a 3RD fighter through the panel (%s)' % (m3[-1].group(1) if m3 else 'none'))
    v.check(not any('[FIGHTERS] my 3RD pick: char' in l and 'char 0' not in l for l in L['A']), 'copy A: no extra picks (an unequal share: A 1, B 3)')
    v.check(any('tt.pick 4 -> ERR team full' in l for l in L['B']), "copy B: the fourth fighter was refused ('team full')")
    for c in 'AB':
        cl = [re.search(r"\[FIGHTERS\] CPU rows' fighters \(team budget 4\): ([\d ]+)", l) for l in L[c]]; cl = [m.group(1).split() for m in cl if m]
        v.check(['1', '3'] in cl, 'copy %s: the CPU rows take what their teams leave (CPU 0 with B: 1, CPU 1 with A: 3; seen %s)' % (c, cl[:3]))
        v.check(bool(cl) and cl[-1] == ['2', '1'], 'copy %s: after the CPU edits (B removed its CPU and added one, the host removed the 3rd of the other) the CPU rows have 2 and 1 fighters (last %s)' % (c, cl[-1] if cl else 'none'))
    rows = {}; be_all = {}
    for c in 'AB':
        ms = [re.search(r'\[CPUPLAN\] players screen CPU rows \(main/tag-in\): ([\d/ ]+)', l) for l in L[c]]; ms = [m for m in ms if m]
        rows[c] = [x.split('/') for x in ms[-1].group(1).split()] if ms else []
    v.check(len(rows['A']) >= 2 and rows['A'] == rows['B'], 'the same CPU party on the host and the member (%s / %s)' % (rows['A'][:2], rows['B'][:2]))
    for c in 'AB':
        bl = [re.search(r"\[CPUPLAN\] battle CPU rows' fighters .*: ([\d ]+)$", l) for l in L[c]]; bl = [m.group(1).split() for m in bl if m]
        v.check(bool(bl) and bl[-1][:2] == ['2', '1'], 'copy %s: the battle lists the edited CPU rows with 2 and 1 fighters (%s)' % (c, bl[-1][:2] if bl else 'none'))
        be = [re.search(r"\[CPUEDIT\] battle CPU rows with the players' edits \(main/tag-in/3rd/4th/5th\): ([\d/ ]+)", l) for l in L[c]]; be = [x.group(1).split() for x in be if x]
        bec = [r.split('/')[:4] for r in be[-1]] if be else []
        v.check(len(bec) >= 2 and len(rows['A']) >= 2 and bec[:2] == [r[:4] for r in rows['A'][:2]], 'copy %s: the battle\'s CPU fighters are the ones the screen showed (%s vs %s)' % (c, bec[:2], [r[:4] for r in rows['A'][:2]]))
        be_all[c] = bec
        v.check(not any('[CPUTAG] CPU fighter' in l and 'tag-in 3 ' in l for l in L[c]), 'copy %s: no CPU fighter past its count' % c)
        v.note('copy %s: %d "[CPUTAG] ... tag-in 2" line(s) (the chain reaches the 3rd only when the CPU fighter and its first tag-in both fall)' % (c, len([l for l in L[c] if '[CPUTAG] CPU fighter' in l and 'tag-in 2 ' in l])))
    num = lambda pat: ([int(x.group(1)) for x in (re.search(pat, l) for l in mm) if x] or [0])[-1]
    ch1, ch2 = num(r'cpuedit: B cpu set 0 0 (\d+) 7'), num(r'cpuedit: B cpu set 1 0 (\d+) 7')
    v.note('CPU edits: B gave its CPU char %d (Black Mage), then its new CPU char %d (Black Mage)' % (ch1, ch2))
    v.check(any('[CPUEDIT] member: the host\'s CPU edits table' in l for l in L['B']), 'copy B: the host\'s CPU edits table reached the member (side channel 8)')
    v.check(ch1 > 0 and any(re.search(r'\[CPUEDIT\] host: request from \w+ op 1 CPU row 0 slot 0 -> done', l) for l in L['A']), 'copy A (host): applied B\'s edit of its team\'s CPU')
    for c in 'AB':
        ms = [re.search(r'\[CPUPLAN\] players screen CPU rows \(main/tag-in\): (\d+)/', l) for l in L[c]]
        v.check(ch1 > 0 and any(x and int(x.group(1)) == ch1 for x in ms), 'copy %s: the players screen showed B\'s pick (char %d) as CPU 0\'s fighter' % (c, ch1))
    v.check(any('refused: TEAM B is full: 4 / 4 fighters' in l for l in L['B']), 'copy B: a CPU past the team budget was refused (TEAM B is full: 4 / 4)')
    v.check(any(re.search(r"tt\.cpu set 1 0 .* -> ERR not your team's CPU", l) for l in L['B']), 'copy B: the CPU of the other team cannot be edited')
    v.check(any('remove CPU row 0? (confirm)' in l for l in L['B']) and any('remove CPU row 0: confirmed' in l for l in L['B']), 'copy B: removing its CPU asks first (confirm), then goes')
    v.check(any('[CPUEDIT] CPU row 0 removed, 1 CPU row(s) left (a member asked)' in l for l in L['A']), 'copy A (host): B\'s CPU row removed')
    v.check(any('[CPUEDIT] CPU row 1 added on TEAM B (a member asked)' in l for l in L['A']), 'copy A (host): B added a CPU to its own team')
    v.check(any('[CPUEDIT] CPU row 0: fighter 2 removed, 2 left (the host)' in l for l in L['A']), 'copy A (host): removed the 3rd fighter of the other CPU')
    # A Random add gets a fighter.
    ra = [l for l in mm if 'cpuedit: A CPU 0 after the Random add' in l]; rx = re.search(r'"x": \[(\d+)', ra[-1]) if ra else None
    v.check(bool(rx) and int(rx.group(1)) > 0, 'copy A (host): a Random add of CPU 0\'s 3rd gets a fighter (char %s)' % (rx.group(1) if rx else 'none'))
    v.check(be_all.get('A') and be_all.get('A') == be_all.get('B') and ch2 > 0 and len(be_all['A']) > 1 and be_all['A'][1][0] == str(ch2), 'both copies: the battle uses the edited CPU line-up (new CPU 1 = char %d; %s / %s)' % (ch2, be_all.get('A'), be_all.get('B')))
    for c in 'AB':
        v.check(any(re.search(r'\[CPUEDIT\] battle: CPU fighter char %d .* fights with job 7' % ch2, l) or re.search(r'\[JOBFX\] init actor \S+ char %d .* job 7 ' % ch2, l) for l in L[c]), 'copy %s: the battle gives the edited CPU fighter (char %d) the job a player set (Black Mage)' % (c, ch2))
    v.check(any('the Circle that closes one of our panels is ours' in l for l in L['B']), 'copy B: the Circle that closes the party panel never reaches the retail screen')
    st = [l for l in mm if 'cpuedit: B state after the Circle' in l]
    v.check(bool(st) and '"screen":true' in st[-1] and '"panel":[0,' in st[-1], 'copy B: after a real Circle the panel is closed and the players screen still has the screen (no retail disconnect dialog; %s)' % (st[-1][-120:] if st else 'no state'))
    fl = [l for l in L['A'] if '[EVENT] tt.fpp' in l]
    v.check(len(fl) >= 3 and 'OK FIGHTERS 3' in fl[0] and 'OK FIGHTERS 2' in fl[1] and 'OK FIGHTERS 3' in fl[2], 'the host\'s FIGHTERS goes 3 per team, 2 per player and back with a team of three (%s)' % [l.rsplit('-> ', 1)[-1] for l in fl[:3]])
    for c in 'AB':
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L[c]]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0 and int(nm[-1].group(1)) > 300, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    return v.ok, v.lines


def check_mp_proper_menu(a, out):
    """16 Dec (user: "I can see the retail group battle screen flash sometimes, dont let it do that. our menus should not "hide" retail menus behind it, this needs to be a proper menu"):
    the online Teams flow with the host's Battle Lobby first (closed), the players screen, the party panel open / closed, picks and the battle start, 2 copies + 1 CPU row, FIGHTERS 3.
    Every frame in which the retail setup screen's list ran under the flow with none of our pictures over it logs [PROPERMENU] ... was on screen (setup_tick checks the last frame's
    layer: our players screen / cover published within its life, not cleared, not the old empty layer). None may show on either copy, and our cover must have been used (the Battle
    Lobby over our background). PSPRECOMP_TAGTEAM_PROPERMENU_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=3'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '2',
           '--my-team', 'A:0,B:1', '--cpu-teams', '0,1', '--tag', '--party-test', '--secs', '15', '--slot', str(lock[0]), '--out', out, '--env', env]   # (FIGHTERS 3: each team 2 + its CPU = full, the panel's over-budget pick is refused)
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
        with open(os.path.join(out, 'mp_menus.log'), 'w') as fo: fo.write(r.stdout + r.stderr)
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in 'AB'}
    for c in 'AB':
        v.check(any('[PARTYPANEL] opened' in l for l in L[c]) and any('[TTLOCK] start' in l for l in L[c]), 'copy %s: the flow ran (party panel opened, the battle started)' % c)
        bad = [l for l in L[c] if '[PROPERMENU] the retail setup screen was on screen' in l]
        v.check(not bad, 'copy %s: the retail setup screen was never on screen under the online flow (%s)' % (c, re.sub(r'.*\((\d+) frame.*', r'\1 frame(s)', bad[-1]) if bad else 'no frame'))
    v.check(any('[PROPERMENU] the retail setup screen is covered by ours (the Battle Lobby)' in l for l in L['A']), 'copy A (host): the Battle Lobby is drawn over our background')
    return v.ok, v.lines


def check_mp_ptp_reopen(a, out):
    """16 Dec (#232, 11 copies over a relay: the room host stuck on "Preparing for online battle..."): a non-blocking PTP connect still in its handshake tells the
    game "would block"; the game opens a NEW socket to the same port without closing the old one, and both handshakes used to complete: the host accepted two
    links from one member on one port and never went on. The runtime's new socket now takes over the abandoned one. Forced here with the test aid
    PSPRECOMP_ADHOC_PTPCONNECT_WOULDBLOCK_TEST=1 (the first non-blocking connect to each port would-blocks): Teams 1 v 1 of two copies must reach the battle, B's reopen is taken over,
    and the host accepts exactly 3 links from B. PSPRECOMP_ADHOC_PTP_ADOPT_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_ADHOC_PTPCONNECT_WOULDBLOCK_TEST=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--my-team', 'A:0,B:1',
           '--secs', '20', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=500)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    la = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    lb = log_lines(os.path.join(out, 'run_B.log')) if os.path.exists(os.path.join(out, 'run_B.log')) else []
    v.check(any('PtpConnect' in l and '0x80410709' in l for l in lb), 'copy B: a connect would-blocked (the test aid works)')
    v.check(any('takes over ptp' in l for l in lb), 'copy B: the reopened socket takes over the abandoned one')
    inc = [l for l in la if 'incoming connection from' in l]
    v.note('copy A: %d incoming link(s)' % len(inc))
    v.check(len(inc) == 3, 'copy A (host): exactly 3 links accepted from B (%d)' % len(inc))
    for side, lines in (('A', la), ('B', lb)):
        v.check(any('[TTLOCK] start' in l for l in lines), 'copy %s: in the battle' % side)
    return v.ok, v.lines


def check_mp_team_preset(a, out):
    """16 Dec (#232, 2v2 / 3v3 onto Teams): online Team 3 vs 3 runs on the Teams mode with a preset: 4 humans (A B A B) on the players screen, the host adds two CPU rows and
    puts one on each team, DONE goes through with teams of three, the battle builds a 6-seat layout of two teams of three on every copy (everybody on the stage), NETSYNC 0.
    PSPRECOMP_TAGTEAM_TEAMSPRESET_OLD=1 fails it (retail's party flow, no preset). Every copy places the members itself (#231);
    PSPRECOMP_TAGTEAM_OWNPARTY_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team3', '--battle', '--n', '4',
           '--my-team', 'A:0,B:1,C:0,D:1', '--secs', '40', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None
    for side in 'ABCD':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        v.check(any('[OWNPARTY] 4 members placed' in l for l in lines), 'copy %s: places the members itself (no Party Select)' % side)
        if side == 'A':
            v.check(any('Team 3 vs 3: the Teams mode with two teams of 3' in l for l in lines), 'copy A (host): Team 3 vs 3 is the Teams mode with a preset')
            v.check(any('Team 3 vs 3: 2 CPU row(s) for 4 player(s)' in l for l in lines), 'copy A (host): two CPU rows fill the teams')
            v.check(not any('DONE refused' in l and 'is not ready yet' not in l for l in lines), 'copy A (host): DONE was refused only while a member was not ready (mp_menus presses it once too early)')
        lay = [m.group(1) for l in lines for m in [re.search(r'\[TEAMS\] 6 players, 2 teams: ([\d,]+)', l)] if m]
        v.check(bool(lay) and lay[0].split(',').count('0') == 3 and lay[0].split(',').count('1') == 3, 'copy %s: the battle builds two teams of three (%s)' % (side, lay[0] if lay else 'none'))
        if lay:
            if first is None: first = lay[0]
            else: v.check(lay[0] == first, 'copy %s: the same layout as copy A' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def own_team_result(v, side, lines):
    """27 Dec: a copy whose player won or lost against his game side's slot fighter went on to a "Round 2" screen alone while the others waited (PSPRECOMP_TAGTEAM_FINFLIP_OLD=1); and with two
    extras on one side a row had the other's seat, team and knock-outs (PSPRECOMP_TAGTEAM_FFARES_FID_OLD=1)."""
    more = [l.strip().rsplit(' ', 1)[-1] for l in lines if '[FINWIN] another round after the decided match:' in l]
    v.check(bool(more) and 'yes' not in more, 'copy %s: the decided match ends, no other round (%s)' % (side, more or 'the finish was not reached'))
    me = next((int(m.group(1)) for l in lines if '[TTVS] line-up' in l for m in [re.search(r'/You#(\d+)/', l)] if m), None)
    row = next((int(m.group(1)) for l in lines if '[FFARES] result of the battle' in l for m in [re.search(r'\. P(\d+) [^|]*? You ', l)] if m), None)
    if me is not None and row is not None: v.check(row == me + 1, "copy %s: its player's result row is its own seat's (P%d, seat %d)" % (side, row, me))
    flips = sum('[FFA] the retail verdict follows the FFA outcome' in l for l in lines)
    v.note('copy %s: %d result(s) against the slot fighter\'s' % (side, flips))
    return flips


HUMAN_STICK = {'A': (166, 26), 'B': (229, 146), 'C': (191, 206), 'D': (48, 191), 'E': (28, 97)}   # one direction per copy, none of the 8 ways


def human_swap(a, out, n, args, env, phases, in_re, out_re=''):
    """Who really drives whom around a swap of two human players: every copy pushes its own stick direction in each phase (<phases>: battle seconds), the walk log of every copy says which body
    took which direction. The one who came in moves the body the other one had, the one who left moves nothing, everybody else keeps his body, the same on every copy, NETSYNC 0."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    names = 'ABCDE'[:n]
    st = ';'.join('%s:%g:%d:%d:2500' % ((c, t) + HUMAN_STICK[c]) for c in names for t in phases)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--battle', '--n', str(n), '--slot', str(lock[0]), '--out', out,
           '--lstick', st, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_ANALOG_WALK_LOG=20000'] + env + list(a.env_extra))] + args
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    L = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else [] for c in names}
    seat = {}
    for c in names:
        m = next((m for l in L[c] if '[TTVS] line-up' in l for m in [re.search(r'/You#(\d+)/', l)] if m), None)
        if m: seat[int(m.group(1))] = c
    v.check(len(seat) == n, 'every copy knows its seat (%s)' % seat)
    ang = {c: math.degrees(math.atan2(x - 128, 128 - y)) for c, (x, y) in HUMAN_STICK.items()}
    first = None
    for c in names:
        cur, seen, swaps, gone = {}, [], [], None
        for l in L[c]:
            if out_re and (m := re.search(out_re, l)): gone = int(m.group(1))
            m = re.search(in_re, l)
            if m: seen.append(cur); cur = {}; g = m.groups(); swaps.append((seat.get(gone if out_re else int(g[0])), seat.get(int(g[-1])))); continue
            m = re.search(r'\[WALK\] walker=(\w+) .* stick angle (-?[\d.]+)', l)
            if m:
                who = [k for k in names if abs((float(m.group(2)) - ang[k] + 180) % 360 - 180) < 3]
                if who: cur.setdefault(who[0], set()).add(m.group(1))
        seen.append(cur)
        txt = [{k: sorted(b) for k, b in sorted(x.items())} for x in seen]
        v.note('copy %s: swaps (out, in) %s, who moved which body in each phase: %s' % (c, swaps, txt))
        v.check(len(swaps) == len(phases) - 1 and all(o and i for o, i in swaps), 'copy %s: %d swap(s) of two human players (%d)' % (c, len(phases) - 1, len(swaps)))
        for k, (o, i) in enumerate(swaps[:len(phases) - 1]):
            b, f = seen[k], seen[k + 1]
            v.check(bool(b.get(o)) and i not in b, 'copy %s, swap %d: before it %s drives, %s waits' % (c, k + 1, o, i))
            v.check(bool(f.get(i)) and f.get(i) == b.get(o), "copy %s, swap %d: %s drives the fighter now (%s, %s had %s)" % (c, k + 1, i, f.get(i), o, b.get(o)))
            v.check(o not in f, 'copy %s, swap %d: %s moves nothing any more (%s)' % (c, k + 1, o, f.get(o)))
            rest = [q for q in names if q not in (o, i)]
            v.check(all(b.get(q) and b.get(q) == f.get(q) for q in rest), 'copy %s, swap %d: the others keep their own fighter (%s)' % (c, k + 1, rest))
        first = first or txt; v.check(txt == first, 'copy %s: the same as copy A' % c)
        mm = [int(m.group(1)) for l in L[c] for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (c, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_human_tag(a, out):
    """27 Dec (user: "Test tagging in one human player for another"): 4 humans (A B A B), three on the stage. The waiting player's team mate tags him in from the tag menu at 24 s, he tags the first
    one back in at 42 s; see human_swap."""
    return human_swap(a, out, 4, ['--mode', 'teams', '--cpus', '0', '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--on-stage', '3', '--secs', '66',
                                  '--tagmenu', ';'.join('24:%d:tri;42:%d:tri' % (i, i) for i in range(4))],
                      ['PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TAGMENU_CD=0'], (18, 34, 54), r"\[TAGMENU\] t=.*seat (\d+)'s .* tags out .* waiting seat (\d+) \(player")


def check_mp_human_ko_in(a, out):
    """27 Dec (same request): Team 2 vs 2 with five humans. Slot 0's player is knocked out at 24 s, the waiting human of his team comes into his place at 44 s; see human_swap."""
    return human_swap(a, out, 5, ['--mode', 'team2', '--my-team', 'A:0,B:0,C:0,D:1,E:1', '--secs', '66'],
                      ['PSPRECOMP_TAGTEAM_KOLIST=slot0:24', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'], (18, 54), r'\[ROTATE\] t=[\d.]+s seat (\d+) comes into slot', r'\[ROTATE\] t=[\d.]+s seat (\d+) \(\w+, team \d+\) has played')


def check_mp_team2_bench(a, out):
    """27 Dec (user: "Team 2 vs 2: DONE refused, the teams are 3 and 2 ... it should put the overflow players into bench"): Team 2 vs 2 with five players, A A A | B B. DONE starts the battle, four
    fighters are on the stage, two of each team, and team A's third player waits until one of his team falls (PSPRECOMP_TAGTEAM_PRESETBENCH_OLD=1 fails it: DONE does nothing;
    PSPRECOMP_TAGTEAM_STAGESHARE_OLD=1: three of team A start). A single saved FIGHTERS (3, any mode's) is not this mode's: 2 per player (PSPRECOMP_TAGTEAM_FPPMODE_OLD=1: 3). NETSYNC 0."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1', 'PSPRECOMP_TAGTEAM_KOLIST=slot0:15,extra0:17,extra1:19,slot0:41,extra0:43,extra1:45', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'MP_INI=tagteam_fpp=3'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--battle', '--n', '5',
           '--my-team', 'A:0,B:0,C:0,D:1,E:1', '--secs', '90', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    fills = sum('CPU row(s) for' in l for l in log_lines(os.path.join(out, 'run_A.log')))
    v.check(fills < 12, 'copy A: the CPU fill settles (%d changes; it was set again every frame)' % fills)
    v.check(any(re.search(r"Teams panel: the seats' teams \d,\d,\d,\d,\d$", l.rstrip()) for l in log_lines(os.path.join(out, 'run_A.log'))), 'copy A: the Battle Lobby lists all five players')
    first = None; flips = 0
    for side in 'ABCDE':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        lay = [m.group(1).split(',') for l in lines for m in [re.search(r'\[TEAMS\] 5 players, 2 teams: ([\d,]+)', l)] if m]
        rot = [m.group(1) for l in lines for m in [re.search(r'\[ROTATE\] t=[\d.]+s .*waiting seat (\d+) ', l)] if m]
        cut = next((i for i, l in enumerate(lines) if '[ROTATE] t=' in l), len(lines))
        sat = [q for _, q in sorted({int(m.group(1)): int(m.group(2)) for l in lines[:cut] for m in [re.search(r'\(fid (\d+), char \d+\) sits on seat (\d+)', l)] if m}.items())]   # by fighter: the copies load them in any order
        teams = sorted(lay[0][k] for k in sat if k < len(lay[0])) if lay else []
        v.check(teams == ['0', '0', '1', '1'], 'copy %s: two fighters of each team start (seats %s, teams %s)' % (side, sat, teams))
        v.check(bool(rot) and int(rot[0]) not in sat, 'copy %s: the waiting player comes in when a team mate falls (seat %s)' % (side, rot[0] if rot else 'none'))
        first = first or (sat, rot[:1]); v.check((sat, rot[:1]) == first, 'copy %s: the same places as the first copy' % side)
        fp = {m.group(1) for l in lines for m in [re.search(r'\[FFAROSTER\] party .*\(FIGHTERS (\d)\)', l)] if m}
        v.check(fp == {'2'}, 'copy %s: FIGHTERS is this mode\'s own, 2 (%s)' % (side, sorted(fp)))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
        flips += own_team_result(v, side, lines)
    v.check(flips > 0, 'the case was reached: a player whose result is not his slot fighter\'s (%d)' % flips)
    return v.ok, v.lines


def check_mp_no_partyselect(a, out):
    """22 Dec (#231): online free-for-all, three copies, to the fight. Nobody joins a retail party: every copy derives the same member lists from the room's member table ([OWNPARTY]) and
    leaves retail's Party Select at once. No join (type 1), lock (type 3) or battle format (type 10) message, no countdown, NETSYNC 0. PSPRECOMP_TAGTEAM_OWNPARTY_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--n', '3', '--battle', '--secs', '20',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTMENUS_POSTLOG=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stdout[-300:].replace('\n', ' | ')))
    first = None
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        got = [m.group(1) for l in lines for m in [re.search(r'\[OWNPARTY\] (\d+ members placed from the member table \(.*?\))', l)] if m]
        v.check(len(got) == 1, 'copy %s: placed the members itself, once (%s)' % (side, got[:2]))
        first = first or (got[0] if got else None)
        v.check(bool(got) and got[0] == first, 'copy %s: the same lists as the first copy' % side)
        bad = [l.strip()[:110] for l in lines if re.search(r'\[POST\] owner \w+ code (1|3|10) |\[FASTPS\]|\[TTFMT\] battle format|Party Select countdown running', l)]
        v.check(not bad, 'copy %s: no join, lock, format or countdown (%s)' % (side, bad[:2]))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_member_table_late(a, out, lost=False):
    """27 Dec (10-player soak: everybody on a black screen after Enter Battle): the host sends the room's member table once per member, and on a slow link a guest placed the members of the first
    one only; the others had no party and the start never came. Online free-for-all, three copies; copies B and C get the third member 2.5 s late (PSPRECOMP_TEST_OWNPARTY_PARTIAL). Passes when both
    wait for him, all three place 3 members and the fight runs in sync. PSPRECOMP_TAGTEAM_OWNPARTY_PARTIAL_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    late = 'PSPRECOMP_TEST_OWNPARTY_%s=2' % ('LOST' if lost else 'PARTIAL')
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--n', '3', '--battle', '--secs', '20',
           '--slot', str(lock[0]), '--out', out, '--env-b', late, '--env-c', late, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stdout[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        got = [int(m.group(1)) for l in lines for m in [re.search(r'\[OWNPARTY\] (\d+) members placed', l)] if m]
        v.check(got == [3], 'copy %s: placed all 3 members, once (%s)' % (side, got[:2]))
        if side != 'A' and lost:
            v.check(any('[OWNTABLE] member table from the host on our channel: 3 members, retail delivered 2' in l for l in lines), 'copy %s: took the third member from our channel' % side)
        elif side != 'A':
            v.check(any('has 2 of 3 members: waiting' in l for l in lines), 'copy %s: waited for the third member' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_member_table_lost(a, out):
    """27 Dec (same black screen, second cause): the host's 16 KB send queue was full and the member tables behind it were dropped for good. Copies B and C never get the third member from retail
    (PSPRECOMP_TEST_OWNPARTY_LOST); they take the host's table from our channel. PSPRECOMP_TAGTEAM_OWNTABLE_OLD=1 (--env) fails it."""
    return check_mp_member_table_late(a, out, lost=True)


def check_mp_own_confirm(a, out):
    """22 Dec (#232): the start's confirm steps run on our channel. Online free-for-all, three copies; copy B's status records leave 4 s late (PSPRECOMP_TEST_OWNSTART_LAG): the
    others wait for it, then all start. Every copy logs that all 3 members confirmed, nobody posts a status record (type 18) on retail's session, NETSYNC 0.
    PSPRECOMP_TAGTEAM_OWNSTART_OLD=1 fails it, so does PSPRECOMP_NT_SCENES_QUIET_OLD=1 (the host waits 30 s for NT scenes; with PSPRECOMP_TAGTEAM_OWNREC_RESEND_OLD=1 too the match never starts)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--n', '3', '--battle', '--secs', '20',
           '--slot', str(lock[0]), '--out', out, '--env-b', 'PSPRECOMP_TEST_OWNSTART_LAG=4000',
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTMENUS_POSTLOG=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stdout[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        n = sum('[OWNSTART] all 3 members confirmed the start' in l for l in lines)
        v.check(n == 1, 'copy %s: all three confirmed, once (%d)' % (side, n))
        n = sum('Waiting for the other players to receive the NT animations' in l for l in lines)   # (29 Dec: the host came 4 s after B, which had given up on him)
        v.check(n <= 1, 'copy %s: no long wait for NT scenes (%d notices; B, 4 s early, may show one)' % (side, n))
        bad = [l.strip()[:110] for l in lines if re.search(r'\[POST\] owner \w+ code 18 ', l)]
        v.check(not bad, "copy %s: no status record on retail's session (%s)" % (side, bad[:1]))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_cpu_lineup(a, out):
    """16 Dec (#232, the menu redesign; user: "The random CPUs should show who they are" / "The random CPUs should use the games rng, it was not random before" / J2 job drawer / mock-up B):
    a Teams match of 3 humans (A B A) + 3 CPU rows (B A B), every human sets a job in the job drawer (the host first tries Knight, an advanced job: refused), played to its end at
    low HP and one rematch. The host draws the CPU line-up with the game's rand() each round; every copy's players screen shows the same CPU fighters / tag-ins; in battle each CPU
    seat brings exactly the fighter the screen showed (and the tag-in); the second round's line-up is another one; the rows slide when a team changes (roster B); NETSYNC 0.
    PSPRECOMP_TAGTEAM_CPUPLAN_OLD=1 fails it (no draw, the CPUs are hash picks), so do PSPRECOMP_TAGTEAM_JOBMENU_OLD=1 (no drawer) and PSPRECOMP_TAGTEAM_ROSTERB_OLD=1 (no slide)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1', '--job', '--job-adv', '--secs', '400', '--rematch', '1', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the match ran to its result and the next one started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    logs = {}
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side); logs[side] = log_lines(path) if os.path.exists(path) else []
    A = logs['A']
    draws = [l for l in A if "with the game's rand()" in l]
    v.check(len(draws) >= 2, "copy A (host): drew the CPU line-up with the game's rand() each round (%d draws)" % len(draws))
    v.check(any('[JOBMENU] Knight is an advanced job' in l for l in A), 'copy A: the job drawer refused Knight (an advanced job)')
    for side in 'ABC':
        L = logs[side]
        v.check(any(re.search(r'\[JOBMENU\] set (Warrior|Monk|Thief|Dark Knight)', l) for l in L), 'copy %s: set a job in the job drawer' % side)
    # the line-up of round 1: the last players screen line before the first battle, the same on every copy
    def rounds(L):
        out_, cur = [], None
        for l in L:
            m = re.search(r'\[CPUPLAN\] players screen CPU rows \(main/tag-in\): ([\d/ ]+)', l)
            if m: cur = m.group(1).split()
            m2 = re.search(r'\[CPUPLAN\] battle line-up \(seed ([0-9A-F]+)\): mains ([\d ]+), tag-ins ([\d ]+)', l)
            if m2: out_.append((cur, m2.group(2).split(), m2.group(3).split()))
        return out_
    rs = {s_: rounds(logs[s_]) for s_ in 'ABC'}
    for side in 'ABC':
        R = rs[side]
        v.check(len(R) >= 1 and R[0][0] is not None, 'copy %s: the players screen showed the CPU rows (%s)' % (side, R[0][0] if R else 'none'))
        if R and R[0][0]:
            menu = [x.split('/') for x in R[0][0]]
            v.check(all(menu[k][0] == R[0][1][k] and menu[k][1] == R[0][2][k] for k in range(len(menu))), 'copy %s: the battle line-up is the one the screen showed (screen %s, battle mains %s tag-ins %s)' % (side, R[0][0], R[0][1][:3], R[0][2][:3]))
        if side != 'A' and R and rs['A']: v.check(R[0][0] == rs['A'][0][0], 'copy %s: the same CPU rows as the host' % side)
    RA = rs['A']
    v.check(len(RA) >= 2 and RA[0][1][:3] != RA[1][1][:3], 'copy A: the second round has another line-up (%s -> %s)' % (RA[0][1][:3] if RA else '-', RA[1][1][:3] if len(RA) > 1 else '-'))
    # in battle: each CPU seat (3, 4, 5) brought the screen's fighter
    for side in 'ABC':
        L = logs[side]; R = rs[side]
        seats = {}
        for l in L:
            m = re.search(r'\[TEAMS\] fighter [0-9A-F]+ \(fid \d+, char (\d+)\) sits on seat (\d+) \(CPU\)', l)
            if m and int(m.group(2)) not in seats: seats[int(m.group(2))] = m.group(1)
        if R and R[0][0]:
            menu = [x.split('/')[0] for x in R[0][0]]
            got = [seats.get(3 + k) for k in range(len(menu))]
            v.check(got == menu, 'copy %s: CPU seats 3-5 brought %s, the screen showed %s' % (side, got, menu))
    v.check(any('[ROSTERB] row' in l and 'slides' in l for l in A + logs['B']), 'the roster rows slid to their new team place (roster B)')
    for side in 'ABC':
        mm = [int(m.group(1)) for l in logs[side] for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
        own_team_result(v, side, logs[side])
    return v.ok, v.lines


def check_mp_teams12(a, out):
    """16 Dec (#232, 10+ by rotation): the Teams mode with 12 seats - 3 humans (A B A) + 9 CPU rows (B A B A B A B A B), ON STAGE everyone (six at once, six waiting), everybody at low HP
    (DEBUG_LOWHP) so the waiting seats rotate in until a team has nobody left; then the result. The players screen scrolls (rows 7-12), CPU rows 5-12's
    teams reach the members (beacon bytes 25-26), every copy builds the same 12-seat layout, seats past the sixth come in, the result lists more than six
    rows and pages them, NETSYNC 0. PSPRECOMP_TAGTEAM_TEAMS12_OLD=1 (--env: six seats) fails it (no CPU rows past the sixth seat)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '9',
           '--ffa-teams', '12', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1,0,1,0,1,0,1', '--secs', '30', '--rematch', '1', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the match ran to its result and the next one started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    first = None   # (the seats follow the MAC order: the layout is checked for 12 seats, six per team, the same on every copy)
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tp = [l for l in lines if "Teams panel: the seats' teams" in l]
        lay = [m.group(1) for l in lines for m in [re.search(r'\[TEAMS\] 12 players, 2 teams: ([\d,]+)', l)] if m]
        v.check(bool(lay) and lay[0].split(',').count('0') == 6 and lay[0].split(',').count('1') == 6, 'copy %s: the battle builds a 12-seat layout, six per team (%s)' % (side, lay[0] if lay else 'none'))
        if lay:
            if first is None: first = lay[0]
            else: v.check(lay[0] == first, 'copy %s: the same layout as copy A' % side)
        if any('LOBBYFIRST_OLD' in x for x in a.env_extra):
            v.check(bool(lay) and any(l.strip().endswith(lay[0]) for l in tp), "copy %s: the lobby panel showed the same 12 seats' teams" % side)
        elif side == 'A':
            hp = tp[-1].strip().rsplit(' ', 1)[-1].split(',') if tp else []
            v.check(bool(lay) and bool(hp) and sorted(lay[0].split(',')[:len(hp)]) == sorted(hp), "copy A: the host's lobby panel grouped the players' seats as the 12-seat layout's players (panel %s; the layout's seats are in MAC order)" % (','.join(hp) or 'none'))
        rot = [int(m.group(1)) for l in lines for m in [re.search(r'\[ROTATE\] t=[\d.]+s .* waiting seat (\d+) \(CPU', l)] if m]
        v.check(bool(rot) and max(rot) >= 7, 'copy %s: seats past the sixth came in (waiting seats %s)' % (side, sorted(set(rot))))
        res = [l for l in lines if '[FFARES] result of the battle' in l]
        nrows = len(re.findall(r' \| \d+\. P\d+ ', res[0])) if res else 0
        v.check(nrows > 6, 'copy %s: the result lists %d rows (more than six)' % (side, nrows))
        v.check(any(re.search(r'\[FFARES\] result rows 1-6 of \d+ shown \(page 1 of 2\)', l) for l in lines), 'copy %s: the result screen pages its rows (page 1 of 2)' % side)
        if side == 'A': v.check(any(re.search(r'players screen: rows ([7-9]|1[01])-12 of 12 shown', l) for l in lines), 'copy A (host): the players screen scrolled to the last rows (7-12; roster B fits five or six, by the team ribbons)')
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(bool(mm) and mm[-1] == 0 and ds == 0, 'copy %s: NETSYNC desyncs %d in every battle (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
        own_team_result(v, side, lines)
    return v.ok, v.lines


def check_mp_teams_result(a, out):
    """15 Dec (#232, the Teams result): a Teams battle of 2 humans + 4 CPU rows (A, B | CPU A, B, C, C) played to its end (DEBUG_LOWHP), then the result screen. The rows of one
    team share a place (two rows at place 1: the winning team has two members) and the heading names the team ("Team X ... wins"), on both copies.
    PSPRECOMP_TAGTEAM_TEAMRES_OLD=1 (--env) fails it (seats 5-6 were a team of their own: one row at place 1, the heading names a fighter)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1', '--cpu-teams', '0,1,2,2', '--secs', '330', '--rematch', '1', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.note('mp_menus rc %d' % r.returncode)
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        res = [l for l in lines if '[FFARES] result of the battle' in l]
        v.check(bool(res), 'copy %s: a result of the battle' % side)
        if not res:
            continue
        firsts = len(re.findall(r'\| 1\. P\d', res[0]))
        v.check(firsts >= 2, 'copy %s: the winning team shares place 1 (%d row(s) at place 1)' % (side, firsts))
        # 22 Dec (user): Cross on our tally showed retail's Tournament screen until the others were ready. It closes when that scene is gone, or later, under the players screen
        cl = [l for l in lines if '[FFARES] result screen closed after' in l or '[FFARES] the players screen is back: the result screen is closed' in l]
        v.check(bool(cl) and not any('still up' in l for l in cl), 'copy %s: the tally covers the retail result scene until it is gone (%s; PSPRECOMP_TAGTEAM_RESCOVER_OLD=1 fails it)' % (side, cl[0].strip()[-60:] if cl else 'not closed'))
        up = [l for l in lines if '[FFARES] the result screen is up' in l]
        v.check(bool(up) and "heading 'Team " in up[0], 'copy %s: the heading names the team (%s)' % (side, up[0].strip()[-60:] if up else 'no result screen'))
    return v.ok, v.lines


def check_mp_teams_mode(a, out):
    """15 Dec (#232 phase 2, user: a new "Teams" mode): the Mode Select's Teams row, 2 humans + 4 CPU teams; on the players screen A picks team A, B picks team B (the TEAM field:
    Left from MAIN, Cross), the host sets the CPU rows to A, B, C, C (Cross on the row): 2 v 2 v 2. The host's seats' teams become the layout ("[TEAMS] Teams mode: the seats' teams
    0,1,0,1,2,2"), both copies build that model (assigned), hits only between teams, NETSYNC 0. PSPRECOMP_TAGTEAM_OWNTEAMS_OLD=1 (--env) fails it (no Teams row)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '3',
           '--ffa-teams', '6', '--my-team', 'A:0,B:1', '--cpu-teams', '0,1,2,2', '--secs', '60', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the Teams mode battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        if side == 'A':
            st = [l for l in lines if "Teams mode: the seats' teams" in l]
            v.check(bool(st) and st[-1].strip().endswith('0,1,0,1,2,2'), "the host's seats' teams from the players' picks (%s)" % (st[-1].strip() if st else 'none'))
        tm = [l for l in lines if '[TEAMS]' in l and 'players,' in l]
        v.check(bool(tm) and '6 players, 3 teams: 0,1,0,1,2,2 (assigned)' in tm[-1], 'copy %s: the model (%s)' % (side, tm[-1].strip() if tm else 'no model line'))
        hits = [(int(m.group(1)), int(m.group(2))) for m in (re.search(r'\[teams (-?\d+)>(-?\d+)\]', l) for l in lines if '[HPDMG]' in l) if m]
        same = [h for h in hits if h[0] == h[1]]
        v.note('copy %s: %d hit(s) between teams, %d inside a team' % (side, len(hits) - len(same), len(same)))
        v.check(len(hits) - len(same) >= 1 and not same, 'copy %s: hits only between teams' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
        if side == 'B':
            rl = [l.strip().rsplit('first room type ', 1)[-1] for l in lines if '[ONLINEMS] room list:' in l]
            v.check('Custom' in rl, "copy B's room search names the room's game type Custom (%s)" % rl)
    return v.ok, v.lines


def check_mp_ffa_own_pick(a, out):
    """#232 phase 1 (docs/own-session.md spike 0.1, now the default): the online Free-for-all's Player Select runs as retail's LOCAL one. During the trip
    the Communications bits of the app flags (P + 0x81B4 & 0x201) are clear and retail's group row arbiter FUN_08A9C984 is skipped, so the panel sends
    nothing and claims no group row; the YES char is read from P + 0x804C and goes into our beacon (dissidia_tagteam_ffa_pick). 3 copies, main + tag-in
    each (mp_menus ffa --n 3 --tag). Asserts per copy: at least 2 "[OWNPICK] Player Select YES"; no [POST] and no retail reserve / claim
    (FUN_08AB4A70) inside any trip; every trip ends back on the setup screen; [TTLOCK] start; NETSYNC 0.
    PSPRECOMP_TAGTEAM_OWNPICK_OLD=1 (--env): retail's online Player Select, no [OWNPICK] trip, the check fails."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TTMENUS_POSTLOG=1'] + list(a.env_extra))   # (the [POST] lines: every message post of the screens)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--pick-walk', '--secs', '10', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        yes = sum('[OWNPICK] Player Select YES' in l for l in lines)
        trips = back = posts = claims = 0; inside = False
        for l in lines:
            if '[OWNPICK] Player Select trip' in l: inside = True; trips += 1
            elif '[OWNPICK] back on the setup screen' in l: inside = False; back += 1
            elif inside and l.startswith('[POST]'): posts += 1
            elif inside and '[OWNPICK] retail reserve / claim' in l: claims += 1
        v.note('copy %s: %d trips, %d YES, %d back, %d posts and %d claims inside' % (side, trips, yes, back, posts, claims))
        v.check(yes >= 2, 'copy %s: main and tag-in picked on the local Player Select (%d YES)' % (side, yes))
        v.check(trips >= 2 and back == trips, 'copy %s: every trip ended on the setup screen (%d / %d)' % (side, back, trips))
        v.check(posts == 0 and claims == 0, 'copy %s: nothing sent from inside a trip (%d posts, %d claims)' % (side, posts, claims))
        v.check(any('[TTLOCK] start' in l for l in lines), 'copy %s: [TTLOCK] start' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


XVIEW_RE = re.compile(r'\[XVIEW\] f(\d+) drives (\w+) \((\w+) (-?\d+)\) pos ([-\d.]+),([-\d.]+),([-\d.]+) .*\| shown slot (\d+) follow (\w+) eye ([-\d.]+),([-\d.]+),([-\d.]+) at ([-\d.]+),([-\d.]+),([-\d.]+) dist ([-\d.]+)')


def xview_walk(lines):
    """[XVIEW] samples (every 10 ticks) -> [(frame, role, cos)]: each step of the driven fighter longer than 0.3 m against the forward direction of the
    camera this machine shows (xz plane); 1.0 = it walks straight into the screen."""
    import math
    out, prev = [], None
    for l in lines:
        m = XVIEW_RE.search(l)
        if not m: continue
        g = m.groups(); p = (float(g[4]), float(g[6])); e = (float(g[9]), float(g[11])); t = (float(g[12]), float(g[14]))
        if prev:
            dx, dz = p[0] - prev[0], p[1] - prev[1]; vx, vz = t[0] - e[0], t[1] - e[1]
            n1, n2 = math.hypot(dx, dz), math.hypot(vx, vz)
            if n1 > 0.3 and n2 > 1e-3: out.append((int(g[0]), g[2], (dx * vx + dz * vz) / (n1 * n2)))
        prev = p
    return out


def check_mp_extra_driver(a, out):
    """18 Dec (#232 fighter role): the 3rd player of an online Free-for-all drives an extra (stream 2) and must play it like a slot fighter.
    Measured ([XVIEW]): its walk follows the extra's own camera controller, but it saw the spectators' chase camera (7 m out, eased; walk vs view
    cos 0.76-0.92), no lock-on ring and the slot fighter's HUD marks.
    3 copies (mp_menus ffa --n 3 --tag --battle --drive-test A,C, Order's Sanctuary): A and C each hold the stick up 1.5 s, then press L twice.
    Asserts on A (slot fighter) and C (extra): every walk step during the hold goes into the shown screen (cos > 0.9).
    Cause: retail's local player (+0x5B0 bit 2 + the camera controller's +0x125, set once on bs+0x54's slot fighter) was the
    clamped slot fighter on C. Asserts: C moves the mark to its extra ([LOCALPL]) and the game shows the extra's camera slot (mgr +0x8B8);
    NETSYNC 0 on all three. --env PSPRECOMP_TAGTEAM_LOCALPL_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_XVIEWLOG=1', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TAGTEAM_LOCKIND_AUDIT=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--drive-test', 'A,C', '--secs', '45', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        subprocess.run(cmd, capture_output=True, text=True, timeout=900)
    except subprocess.TimeoutExpired:
        v.note('mp_menus timed out')
    lock[1].close()
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (side, mm[-1] if mm else 'no NETSYNC line'))
        if side == 'A':   # (a slot machine already holds the mark: nothing moves, retail's own intro shots (+0x125 on the other slot at 2.8 s) stay)
            v.check(not any('[LOCALPL]' in l for l in lines), 'copy A: retail\'s mark left alone on a slot machine (%d [LOCALPL] lines)' % sum('[LOCALPL]' in l for l in lines))
        if side == 'B': continue
        walk = xview_walk(lines)
        role = 'slot' if side == 'A' else 'extra'
        steps = [c for _, r, c in walk if r == role]
        v.note('copy %s: %d walk steps, cos %s' % (side, len(steps), ' '.join('%.2f' % c for c in steps)))
        v.check(len(steps) >= 3 and min(steps) > 0.9, 'copy %s (%s): the walk goes into the shown screen (min cos %s)' % (side, role, '%.2f' % min(steps) if steps else '-'))
        if side == 'C':
            v.check(any(re.search(r'\[LOCALPL\] .*\(extra, char \d+\): this machine\'s local player now', l) for l in lines), 'copy C: retail\'s local-player mark moved to its extra')
            v.check(any(re.search(r'\[LOCALPL\] .*\(slot fighter, char \d+\): this machine\'s local player no longer', l) for l in lines), 'copy C: and off the slot fighter retail gave it')
            v.check(not any('[TTLOCK] view: chase camera on the extra this machine drives' in l for l in lines), 'copy C: no spectator chase camera on its extra')
            v.check(any('[HUDLOCAL]' in l for l in lines), 'copy C: the HUD puts its extra\'s panel on the left ([HUDLOCAL]; else both panels draw on the right)')
            fr = [l for l in lines if '[HUDSIDE]' in l and "the HUD's own side is 1" in l]
            v.check(bool(fr), 'copy C: the HUD\'s own side is its extra\'s side 1, so Lightning\'s paradigm widget (COM) stays on her own panel ([HUDSIDE])')
            sh = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[XVIEW\] .*\(extra \d+\) .* camslot (-?\d+) .*\| shown slot (\d+) ', l)] if m]
            v.check(bool(sh) and sh[-1][0] >= 4 and sh[-1][1] == sh[-1][0], 'copy C: the game itself shows its extra\'s camera slot (camslot / shown: %s)' % (sh[-1] if sh else '-',))
            # The "you are targeted" marker of C's HUD is about its extra: the fighter it counts as "me" and as the
            # player's own ("hum") is the extra, and an enemy whose target word names the extra lights it.
            xa = [m.group(1) for l in lines for m in [re.search(r'\[LOCALPL\] .* ([0-9A-F]{8}) \(extra, char \d+\): this machine\'s local player now', l)] if m]
            au = [m for l in lines for m in [re.search(r'\[LOCKIND\] audit \S+ ([0-9A-F]{8}) c\d+: \+2FC ([0-9A-F]{8}) \+300 ([0-9A-F]{8}) .* me ([0-9A-F]{8}) hum ([0-9A-F]{8}) -> (ON|off)', l)] if m]
            mine = [m for m in au if xa and m.group(4) == xa[0]]
            v.note('copy C: %d marker audit lines, %d about its extra, %d ON' % (len(au), len(mine), sum(m.group(6) == 'ON' for m in mine)))
            v.check(bool(mine) and all(m.group(5) == m.group(4) for m in mine), 'copy C: the marker\'s own fighter is its extra (me == hum; %s)' % (sorted(set((m.group(4), m.group(5)) for m in mine))[:3] if mine else 'no audit line about the extra'))
            v.check(all((m.group(6) == 'ON') == (xa[0] in (m.group(2), m.group(3))) for m in mine), 'copy C: the marker lights exactly when an enemy\'s target names its extra')
    return v.ok, v.lines


def check_mp_extra_late_camslot(a, out):
    """21 Dec (user, RP6: the screen white / black / inside a crystal once his fighter came in late in a full FFA): the camera manager has slots 4-7 for the human-driven
    extras and an extra took 4 + its index, so from the fifth extra of a battle on (the fallen keep their index) it got none. mp_extra_driver with
    PSPRECOMP_TAGTEAM_TEST_CAMSLOT_SKIP=4 (C's extra counts as a late one): the same asserts (its camera slot shown, the walk goes into the screen) and no NaN camera.
    --env PSPRECOMP_TAGTEAM_CAMSLOT_IDX_OLD=1 fails it."""
    import argparse
    b = argparse.Namespace(**vars(a)); b.env_extra = ['PSPRECOMP_TAGTEAM_TEST_CAMSLOT_SKIP=4'] + list(a.env_extra)
    ok, lines = check_mp_extra_driver(b, out)
    v = Verdict(); v.ok = ok; v.lines = list(lines)
    p = os.path.join(out, 'run_C.log')
    nan = [l for l in (log_lines(p) if os.path.exists(p) else []) if '[CAMNAN] SetEye' in l]
    v.check(not nan, 'copy C: no NaN camera (%d)' % len(nan))
    return v.ok, v.lines


def check_mp_extra_assist(a, out):
    """19 Dec (#232, "extras need to be fully feature complete"): a human-driven extra's own assist. Free-for-all of 3 humans, tag on (mp_menus ffa --n 3 --tag): C drives
    side 1's extra. Its assist is its DRIVER's pick from his record in the lobby's party data table (set + 0xB8 / + 0xB9), not this machine's character data (which
    gave every extra the slot's retail assist), and C's L, then L + Circle at 14 s (gauge 10000 by PSPRECOMP_TAGTEAM_GAUGESET) calls it in. Asserts on every copy: the
    [XAS] "its driver's own assist pick" line and the same assist actor char, built [own] (not the retail file); on C a booked assist hit ([XASDMG]) after the press, the same
    hits on every copy; NETSYNC 0. PSPRECOMP_TAGTEAM_XASPICK_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TAGTEAM_GAUGESET=extra1:8:-1:10000'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '28', '--press', 'C:14:100,2100:250:assist', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1200)
        v.check(r.returncode == 0, 'the battle ran (rc %d)' % r.returncode)
    except subprocess.TimeoutExpired:
        v.check(False, 'mp_menus timed out')
    lock[1].close()
    logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else [] for c in 'ABC'}
    got, hits = {}, {}
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
        pk = [m.group(1) for l in lines for m in [re.search(r"\[XAS\] extra \S+ \(char \d+\): its driver's own assist pick char (\d+)", l)] if m]
        v.check(bool(pk), "copy %s: the extra's assist is its driver's own pick (%s)" % (c, 'char ' + pk[0] if pk else 'no pick line'))
        ga = [m.group(1) for l in lines for m in [re.search(r'\[XAS\] t=[\d.]+s extra \S+ \(char \d+, side \d\) got assist actor \S+: char (\d+) .*\[own', l)] if m]
        v.check(bool(ga) and (not pk or ga[0] == pk[0]), 'copy %s: the assist actor is built from that pick (%s)' % (c, 'char ' + ga[0] if ga else 'no [own] assist actor'))
        got[c] = ga[0] if ga else None
        hits[c] = [m.group(1) for l in lines for m in [re.search(r'\[XASDMG\] t=([\d.]+)s assist \S+ of extra \S+ booked a hit', l)] if m]
    v.check(len(set(got.values())) == 1 and None not in got.values(), 'the same assist char on every copy (%s)' % got)
    v.check(any(float(t) >= 14.0 for t in hits['C']), "copy C: the human-driven extra's call booked assist hits after the press (%d)" % len(hits['C']))
    v.check(hits['A'] == hits['B'] == hits['C'], 'the same assist hits on every copy (%s)' % {c: len(h) for c, h in hits.items()})
    return v.ok, v.lines


def check_mp_extra_summon(a, out):
    """19 Dec (#232, "extras need to be fully feature complete"): a human-driven extra summons. Free-for-all of 3 humans, tag on: C drives side 1's extra, whose
    stone is 18 (manual) by PSPRECOMP_TAGTEAM_TESTSTONE=15,18 (side 1's slot fighter 15). C holds R, then R + Circle at 14 s. Retail's summon step sets the
    "may summon" byte +0x12A9 for the slot fighters only, so the extra's press asked for nothing; now the extras get it from their own stone and uses ([XSUMFLAG]).
    Asserts on every copy: the extra may summon, the side's entry is rebuilt for him (stone 28 with the Ender save, else 18), his use is spent and his summon starts, the same lines on every copy;
    NETSYNC 0. PSPRECOMP_TAGTEAM_XSUMFLAG_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    # The user's Ender save (docs/testing.md), when present: C picks Vaan (char 30, stone 28), who has a manual summon;
    # else the test aid writes stone 18. TT_ENDER_SAVE = its ms0 folder.
    ender = os.environ.get('TT_ENDER_SAVE', os.path.expanduser('~/dissidia/saves/ender/ms0'))
    real = os.path.isdir(os.path.join(ender, 'PSP', 'SAVEDATA', 'ULUS10566GameData00'))
    stone = 28 if real else 18
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0'] + (['MP_SAVE=' + ender] if real else ['PSPRECOMP_TAGTEAM_TESTSTONE=15,18']) + list(a.env_extra))
    v.check(True, 'save: %s' % (ender + ' (Vaan, stone 28)' if real else 'the work folder\'s, TESTSTONE=15,18'))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '28', '--press', 'C:14:200,2200,200:300:summon', '--slot', str(lock[0]), '--out', out, '--env', env] + (['--main-rights', '0,2,1'] if real else [])
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1200)
        v.check(r.returncode == 0, 'the battle ran (rc %d)' % r.returncode)
    except subprocess.TimeoutExpired:
        v.check(False, 'mp_menus timed out')
    lock[1].close()
    logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else [] for c in 'ABC'}
    seq = {}
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
        fl = [m.group(1) for l in lines for m in [re.search(r'\[XSUMFLAG\] t=[\d.]+s extra (\S+) \(char \d+, side 1\): may summon 0 -> 1 \(stone %d' % stone, l)] if m]
        v.check(bool(fl), 'copy %s: side 1\'s extra may summon (stone %d) (%s)' % (c, stone, fl[0] if fl else 'no [XSUMFLAG] line'))
        X = fl[0] if fl else 'none'
        rb = [l for l in lines if re.search(r'\[SUMSTONE\] t=[\d.]+s side 1: entry rebuilt for partner %s .*stone -?\d+ -> %d' % (X, stone), l)]
        sp = [l for l in lines if re.search(r'\[SUMUSED\] t=[\d.]+s %s \(char \d+\): summon use spent' % X, l)]
        st = [l for l in lines if re.search(r'\[SUMSTONE\] t=[\d.]+s side 1: partner %s summon started' % X, l)]
        v.check(bool(rb), 'copy %s: the side\'s entry is rebuilt for the extra (%s)' % (c, rb[0].split('] ', 1)[-1][:60] if rb else 'none'))
        v.check(bool(sp) and bool(st), 'copy %s: his use is spent and his summon starts (%s)' % (c, st[0].split('] ', 1)[-1][:60] if st else 'none'))
        seq[c] = [re.sub(r'^.*?\] ', '', l) for l in rb + sp + st]
    v.check(seq['A'] == seq['B'] == seq['C'], 'the same summon lines on every copy')
    return v.ok, v.lines


def check_mp_extra_exburst(a, out):
    """19 Dec (#232, "extras need to be fully feature complete"): a human-driven extra's EX Mode and EX Burst (no fix needed: this pins it). Free-for-all of 3
    humans, tag on: C drives side 1's extra, EX gauge 10000 at 8 s (PSPRECOMP_TAGTEAM_GAUGESET). C holds R, then R + Square at 14 s (EX Mode), then Square every
    1.5 s (an HP attack that lands in EX Mode starts the burst; --main-rights: C plays Prishe, whose Square reaches the idle foe, Yuna's does not). Asserts on every copy: [EXMODE] "EX Mode on" for C's extra (its address from C's [LOCALPL] "now" line),
    an EX Burst with that extra as the attacker, at the same battle time on every copy; NETSYNC 0."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TAGTEAM_GAUGESET=extra1:8:10000:-1'] + list(a.env_extra))
    press = ';'.join(['C:14:200,8200,200:300:exmode'] + ['C:%.1f:8000:150' % (15.5 + 1.5 * k) for k in range(9)] + ['C:26.5:0:10:burst'])
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '36', '--main-rights', '0,1,2', '--press', press, '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1200)
        v.check(r.returncode == 0, 'the battle ran (rc %d)' % r.returncode)
    except subprocess.TimeoutExpired:
        v.check(False, 'mp_menus timed out')
    lock[1].close()
    logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else [] for c in 'ABC'}
    me = [m.group(1) for l in logs['C'] for m in [re.search(r'\[LOCALPL\] t=[\d.]+s (\S+) \(extra, char \d+\): this machine\'s local player now', l)] if m]
    v.check(bool(me), "copy C: its machine drives an extra (%s)" % (me[0] if me else 'no [LOCALPL] extra line'))
    X = me[0] if me else 'none'
    bt = {}
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
        on = [l for l in lines if re.search(r'\[EXMODE\] t=[\d.]+s \S+ %s \(char \d+\): EX Mode on' % X, l)]
        v.check(bool(on), "copy %s: C's extra goes into EX Mode" % c)
        b = [m.group(1) for l in lines for m in [re.search(r'\[EXMODE\] t=([\d.]+)s EX Burst: \S+ %s ' % X, l)] if m]
        v.check(bool(b), "copy %s: C's extra starts an EX Burst (%s)" % (c, 't=' + b[0] if b else 'none'))
        bt[c] = b[0] if b else None
    v.check(len(set(bt.values())) == 1 and None not in bt.values(), 'the same burst start on every copy (%s)' % bt)
    return v.ok, v.lines


def check_mp_rotate_callin(a, out):
    """19 Dec (#232 fighter role): a waiting player called in mid-battle as an EXTRA. Teams of six humans (A C E | B D F) on a stage of 4 (mp_menus teams --n 6
    --on-stage 4): E and F wait. D's extra (side 1) is KO'd at 14 s (PSPRECOMP_TAGTEAM_KOLIST=extra1:14), so F's player comes in as side 1's extra (~34 s)
    while F's bs+84 is the clamped 0 and its HUD was built at time 0 with no extra planned. Asserts on F: the mark moves to the called-in extra ([LOCALPL]
    "(extra ...) now" after the [ROTATE] "comes in" line), the HUD's own panel is side 1's ([HUDLOCAL]); NETSYNC 0 on every copy.
    PSPRECOMP_TAGTEAM_LOCALPL_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:14', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1'] + list(a.env_extra))
    rc = None
    for attempt in range(3):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, 'run%d' % attempt)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '6', '--ffa-teams', '6',
               '--my-team', 'A:0,B:1,C:0,D:1,E:0,F:1', '--on-stage', '4', '--secs', '75', '--round-secs', '900', '--drive-test', 'F', '--drive-delay', '30', '--slot', str(lock[0]), '--out', o, '--env', env]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500); rc = r.returncode
            open(os.path.join(o, 'mp_menus.out'), 'w').write(r.stdout + r.stderr)
        except subprocess.TimeoutExpired:
            rc = 'timeout'
        lock[1].close()
        logs = {c: log_lines(os.path.join(o, 'run_%s.log' % c)) if os.path.exists(os.path.join(o, 'run_%s.log' % c)) else [] for c in 'ABCDEF'}
        if not any('no waiting seat of its team' in l for l in logs['F']):
            break
        v.lines.append("note  run %d: the KO'd extra's team had no waiting seat (seat order), run again" % attempt)
    v.check(rc == 0, 'the battle ran (rc %s)' % rc)
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
    F = logs['F']
    ci = [i for i, l in enumerate(F) if re.search(r'\[ROTATE\] .*waiting seat \d+ \(player, [^)]+\) comes in$', l)]
    v.check(bool(ci), 'copy F: a waiting player is called in as an extra (%s)' % (F[ci[0]].split('] ', 1)[-1][:80] if ci else 'no [ROTATE] comes in'))
    hd = [re.search(r'\[TTLOCK\] extra \d+ \(([0-9A-F]{8}), char \d+, side \d\) is human-driven', l) for l in F[ci[0]:]] if ci else []
    new_a = next((m.group(1) for m in hd if m), None)
    v.check(bool(new_a), 'copy F: the called-in extra is human-driven (%s)' % new_a)
    movers = [c for c, lines in logs.items() if new_a and any(re.search(r"\[LOCALPL\] .*%s \(extra, char \d+\): this machine's local player now" % new_a, l) for l in lines)]
    v.check(len(movers) == 1, 'exactly one copy moves its mark to the called-in extra %s (%s)' % (new_a, movers or 'none'))
    if len(movers) == 1:
        v.check(any("[HUDLOCAL]" in l and "side 1's" in l for l in logs[movers[0]]), "copy %s: the HUD's own panel is side 1's ([HUDLOCAL])" % movers[0])
    return v.ok, v.lines


def check_mp_teams_lockcycle(a, out):
    """19 Dec (#232, user in a Teams match of 3 humans + a CPU: "desktop and deck cannot change targets", "when onion knight tagged in, it got stuck again"). Teams mode
    (mp_menus teams --n 3 --cpus 1, seats' teams 0,1,0,1 as in the user's match): the copies in seats 0 and 2 drive the two slot fighters (team mates), seat 1's extra and
    the CPU are their foes. Which copy sits in seat 1 varies, so the run is repeated (at most 3 times) until the model is 0,1,0,1; every copy presses L every 2 s from 12 s.
    Asserts on the two slot-fighter copies: the presses move the lock answer between both foes, after each press the lock, the target word and the foe word agree
    (the local human's last [LOCKCHG] line within 1.5 s has "agree 1"), the lock block's override +252 is 0 after 10 s; NETSYNC 0 on every copy.
    PSPRECOMP_TAGTEAM_AIMSLOT_OLD=1 (the aim fix LOCK_SETs the slot fighters at 5.5 s: the override holds the lock) or PSPRECOMP_TAGTEAM_CYCBASE_OLD=1 (retail's button
    step and the cycle's step on the same press cancel: lock and target end on different foes) fails it (--env). 19 Dec (user: "deck does not have target indicator over
    their head"): both slot-fighter copies draw the overhead HP bars ([OVERHEAD], the target's among them); PSPRECOMP_TAGTEAM_OHMEMBER_OLD=1 (only the host turned them on) fails it."""
    v = Verdict()
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    times = list(range(12, 32, 2))
    presses = ';'.join('%s:%d:100:120' % (c, t) for c in 'ABC' for t in times)
    logs = {}
    for attempt in range(3):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, 'run%d' % attempt)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '1',
               '--my-team', ('A:0,B:1,C:0' if attempt % 2 else 'A:0,B:0,C:1'), '--cpu-teams', '1', '--secs', '40', '--press', presses, '--slot', str(lock[0]), '--out', o, '--env', env]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=1200)
            rc = r.returncode
        except subprocess.TimeoutExpired:
            rc = -1
        lock[1].close()
        logs = {c: log_lines(os.path.join(o, 'run_%s.log' % c)) if os.path.exists(os.path.join(o, 'run_%s.log' % c)) else [] for c in 'ABC'}
        tm = [l for l in logs['A'] if '[TEAMS]' in l and 'players,' in l]
        if rc == 0 and tm and '4 players, 2 teams: 0,1,0,1' in tm[-1]:
            break
        v.note('run %d: rc %d, model %s: again' % (attempt, rc, tm[-1].strip() if tm else 'none'))
    tm = [l for l in logs['A'] if '[TEAMS]' in l and 'players,' in l]
    v.check(bool(tm) and '4 players, 2 teams: 0,1,0,1' in tm[-1], "the seats' teams 0,1,0,1 (%s)" % (tm[-1].strip() if tm else 'no model line'))
    fighters = 0
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
        if not any('own lock-step' in l and ': fighter, local player' in l for l in lines):
            continue
        fighters += 1
        ch = [(float(m.group(1)), m.group(2), m.group(3), m.group(4), m.group(5), m.group(6)) for l in lines for m in [re.search(r'\[LOCKCHG\] t=([\d.]+)s \S+ \S+ \(local human\): lock \S+->(\S+) \(([\w-]+)\).*override \S+->(\S+) .*agree (\d) .*reason (.*)$', l)] if m]
        picks = {x[1] for x in ch if x[0] >= 12.0 and x[2] == 'foe'}
        v.check(len(picks) >= 2, 'copy %s: L presses move the lock between both foes (%s)' % (c, sorted(picks)))
        bad = [t for t in times if [x for x in ch if t <= x[0] <= t + 1.5] and [x for x in ch if t <= x[0] <= t + 1.5][-1][4] != '1']
        v.check(not bad, 'copy %s: lock, target and foe agree after every press (disagree after the presses at %s s)' % (c, bad))
        oh = [int(m.group(1)) for l in lines for m in [re.search(r'\[OVERHEAD\] t=[\d.]+s style \d+: \d+ bar\(s\) over the foes, (\d+) of them', l)] if m]
        v.check(bool(oh) and oh[-1] >= 1, "copy %s: the overhead bars over the foes, the lock target's among them (%s)" % (c, oh[-1] if oh else 'no [OVERHEAD] line'))
        late = [x for x in ch if x[0] >= 10.0]
        v.check(bool(late) and all(x[3] == '00000000' for x in late), 'copy %s: no lock override +252 after 10 s (%s)' % (c, sorted({x[3] for x in late})))
    v.check(fighters == 2, 'two slot-fighter copies (%d)' % fighters)
    return v.ok, v.lines


def check_mp_teams_rstick_hit(a, out):
    """19 Dec (#232, user's Teams match: the desktop's fighter hit the RP6's idle human-driven extra with the mouse camera captured; the hit landed on the two peers
    but not on the attacker's own machine, the match split). Teams as in mp_teams_lockcycle (3 copies + a CPU, teams 0,1,0,1, retried until that model): copy A
    (a slot fighter) attacks from 12 to 92 s (forward + Square, every 2nd a Triangle) and turns its view with the right stick (debug socket A2, the input the
    mouse camera gives) for 0.7 s every 3 s; the other copies do nothing. Asserts: A's fighter deals HP damage ([HPDMG] slotH > extra on copy A), NETSYNC 0
    mismatched on every copy, no resync patch that did not hold. Found by it (19 Dec): the split at frame 164 (the extras' start) of the user's matches; the host's
    CPU line-up differed (the members' battle snapshot had no picks: the roster sent them only with a limit above 2). PSPRECOMP_TAGTEAM_ROSTERPICKS_OLD=1 fails it (--env)."""
    v = Verdict()
    # the user's case: the victim is C's NEXT member, tagged in after C's first extra was KO'd (KOLIST extra1 on the lock-step frame: the same KO on every copy)
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_NETSYNC_RING=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:16', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1',
                    'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=4'] + list(a.env_extra))
    presses = ';'.join('A:%.1f:%s:400' % (12 + 0.8 * k, '1010' if k % 2 else '8010') for k in range(100))   # (blind presses: every 4th an HP attack in 40 s left the hit to luck, 24 Dec)
    rsticks = ';'.join('A:%d:255:128:700' % t for t in range(12, 92, 3))
    logs = {}
    for attempt in range(3):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, 'run%d' % attempt)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '1',
               '--my-team', ('A:0,B:1,C:0' if attempt % 2 else 'A:0,B:0,C:1'),   # who of B and C gets seat 1 varies: a retry swaps their teams
               '--cpu-teams', '1', '--tag', '--secs', '105', '--press', presses, '--rstick', rsticks, '--slot', str(lock[0]), '--out', o, '--env', env]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
            rc = r.returncode
        except subprocess.TimeoutExpired:
            rc = -1
        lock[1].close()
        try: open(os.path.join(out, 'mp_menus_%d.txt' % attempt), 'w').write((r.stdout + r.stderr) if rc != -1 else 'timeout')
        except (OSError, NameError): pass
        logs = {c: log_lines(os.path.join(o, 'run_%s.log' % c)) if os.path.exists(os.path.join(o, 'run_%s.log' % c)) else [] for c in 'ABC'}
        tm = [l for l in logs['A'] if '[TEAMS]' in l and 'players,' in l]
        if rc == 0 and tm and '4 players, 2 teams: 0,1,0,1' in tm[-1] and any('own lock-step' in l and ': fighter, local player' in l for l in logs['A']):
            break
        v.note('run %d: rc %d, model %s, A a slot fighter %s: again' % (attempt, rc, tm[-1].strip() if tm else 'none', any(': fighter, local player' in l for l in logs['A'])))
    tm = [l for l in logs['A'] if '[TEAMS]' in l and 'players,' in l]
    v.check(bool(tm) and '4 players, 2 teams: 0,1,0,1' in tm[-1], "the seats' teams 0,1,0,1 (%s)" % (tm[-1].strip() if tm else 'no model line'))
    v.check(any('own lock-step' in l and ': fighter, local player' in l for l in logs['A']), 'copy A drives a slot fighter')
    ko = [l for l in logs['C'] if '[KOLIST]' in l]
    tin = [l for l in logs['C'] for m in [re.search(r'\[TELEPORT\] t=([\d.]+)s .*call-in start', l)] if m and float(m.group(1)) > 16.0]
    v.note('copy C: %d [KOLIST] lines, tag-in: %s' % (len(ko), tin[0].strip()[:160] if tin else 'none'))
    hits = [l for l in logs['A'] for m in [re.search(r'\[HPDMG\] t=([\d.]+)s slotH \S+ > extra', l)] if m and float(m.group(1)) > 20.0]
    v.check(bool(hits), "copy A's fighter dealt HP damage to an extra after C's tag-in (%d [HPDMG] lines after 20 s)" % len(hits))
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
        bad = [l for l in lines if 'did NOT hold' in l]
        v.check(not bad, 'copy %s: no resync patch that did not hold (%d)' % (c, len(bad)))
    return v.ok, v.lines


def check_sp_paradigm_label(a, out):
    """19 Dec (user, a panel showing a lock target: "Only lightning should have this"): Lightning's paradigm label (COM / RAV / MED) under a HUD portrait stayed on the
    panel of any fighter shown there after her (retail's panel step FUN_089E4EE0 sets the label only while the panel's fighter is Lightning and never hides it). Offline
    2v2 (fast_start, Lightning the CPU slot fighter, char 30 its partner); at 6 s the player's lock goes to the partner (PSPRECOMP_TAGTEAM_TESTLOCKOTHER=6), so the right
    panel shows char 30. Passes when the label is hidden then (`[PARADIGM] ... (char 30), not Lightning: ... hidden`). PSPRECOMP_TAGTEAM_PARADIGM_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TAGTEAM_TESTLOCKOTHER=6'] + list(a.env_extra), 30, extra=['--cpu', 'lightning', '--enemy2', '30'])])[0])
    lk = [l for l in lines if '[TESTLOCK]' in l]
    v.check(bool(lk), 'the player\'s lock went to the other enemy (%s)' % (lk[0].split('] ', 1)[-1][:70] if lk else 'no [TESTLOCK]'))
    hid = [l for l in lines if re.search(r'\[PARADIGM\] .*\(char (?!31\))\d+\), not Lightning: her paradigm label [0-9A-F]+ hidden', l)]
    v.check(bool(hid), 'the paradigm label is hidden while the panel shows another fighter (%s)' % (hid[0].split('] ', 1)[-1][:80] if hid else 'no [PARADIGM] line'))
    return v.ok, v.lines


def check_mp_extra_ko(a, out, rb=False):
    """19 Dec (#232 fighter role, review): an extra's machine whose extra is KO'd. 3 copies (mp_menus ffa --n 3 --tag --battle, Order's Sanctuary), C drives
    the extra on side 1, which is KO'd at 16 s (PSPRECOMP_TAGTEAM_KOLIST=extra1:16, lock-step frame). C must hand retail's local-player mark back to its
    bs+0x54 slot fighter ([LOCALPL] "(slot fighter ...) now" after the [KOLIST] line), so it spectates as before (the mark stayed on the parked body and the
    game showed that body's camera). NETSYNC 0 on every copy. PSPRECOMP_TAGTEAM_LOCALPL_KO_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    # With rb (mp_extra_ko_rb: a mispredicted word every 3rd frame from frame 321 on) the KO frame 480 is re-simulated:
    # the undo puts the mark back and the re-simulated frame must move it again. The last mark line after it is the slot
    # fighter's.
    rbenv = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_TTRB_MISPREDICT=3', 'PSPRECOMP_TTRB_MISPREDICT_DEPTH=4'] if rb else []
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:16', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'] + rbenv + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '32', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
        v.check(r.returncode == 0, 'the battle ran (rc %d)' % r.returncode)
    except subprocess.TimeoutExpired:
        v.check(False, 'mp_menus timed out')
    lock[1].close()
    logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else [] for c in 'ABC'}
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
    C = logs['C']
    v.note('copy C: %s' % ' | '.join(l.split('] ', 1)[-1][:80] for l in C if '[LOCALPL]' in l))
    ko = [i for i, l in enumerate(C) if '[KOLIST]' in l and 'extra1 ->' in l]
    v.check(bool(ko), 'copy C: its extra was KO\'d ([KOLIST] extra1)')
    back = [l for l in C[ko[0]:] if re.search(r'\[LOCALPL\] .*\(slot fighter, char \d+\): this machine\'s local player now', l)] if ko else []
    v.check(bool(back), 'copy C: after its extra\'s KO the mark goes back to its slot fighter (%s)' % (back[0].split('] ', 1)[-1][:60] if back else 'stayed on the body'))
    if rb:
        rs = [i for i, l in enumerate(C) if '[KOLIST]' in l and 'extra1 ->' in l and 're-simulated' in l]
        v.check(bool(rs), 'copy C: the KO frame was re-simulated (%d re-simulated [KOLIST] lines)' % len(rs))
        last = [l for l in C[rs[-1]:] if '[LOCALPL]' in l and ' now ' in l][:1] if rs else []
        v.check(bool(last) and '(slot fighter' in last[0], 'copy C: after the re-simulated KO the mark is moved again, to its slot fighter (%s)' % (last[0].split('] ', 1)[-1][:70] if last else 'no mark line'))
    return v.ok, v.lines


def check_mp_extra_ko_rb(a, out): return check_mp_extra_ko(a, out, rb=True)


def check_mp_six_fighters(a, out):
    """18 Dec (#232 fighter role): an online free-for-all of SIX humans (mp_menus ffa --n 6 --tag --battle, Order's Sanctuary); copies A and B drive the slot
    fighters, C..F drive extras (retail made them spectators). Each copy holds the stick up 1.5 s and presses L twice (--drive-test, 22 s into
    the battle: the six intro lines end at about 19 s). Asserts on every copy:
    NETSYNC 0, its walk goes into the shown screen (min cos > 0.9, [XVIEW]), the game shows the camera slot of the fighter it drives (an extra's camslot);
    on C..F: retail's local-player mark moved to its extra ([LOCALPL]) and the HUD's own panel is its extra ([HUDLOCAL]).
    PSPRECOMP_TAGTEAM_LOCALPL_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_XVIEWLOG=1', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '6', '--tag',
           '--drive-test', 'A,B,C,D,E,F', '--drive-delay', '22', '--secs', '34', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        v.check(r.returncode == 0, 'the six-player battle ran (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        v.check(False, 'mp_menus timed out')
    lock[1].close()
    for side in 'ABCDEF':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (side, mm[-1] if mm else 'no NETSYNC line'))
        role = 'slot' if side in 'AB' else 'extra'
        steps = [c for _, r_, c in xview_walk(lines) if r_ == role]
        # (lock-on, the walk curves round the target as the fighter closes in: later steps read 0.5-0.8 on the fighter's OWN camera too (s10 [XVIEW]); the start of the hold shows the view. One step can go sideways: all six walk at once, over a ledge or round each other)
        v.check(len(steps) >= 3 and steps[0] > 0.9 and sorted(steps)[len(steps) // 2] > 0.9, 'copy %s (%s): the walk starts into the shown screen (the first and the middle one of %d steps cos > 0.9: %s)' % (side, role, len(steps), ' '.join('%.2f' % c for c in steps)))
        if role == 'extra':
            v.check(any(re.search(r"\[LOCALPL\] .*\(extra, char \d+\): this machine's local player now", l) for l in lines), "copy %s: retail's local-player mark moved to its extra" % side)
            v.check(any('[HUDLOCAL]' in l for l in lines), "copy %s: the HUD's own panel is its extra ([HUDLOCAL])" % side)
            sh = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[XVIEW\] .*\(extra \d+\) .* camslot (-?\d+) .*\| shown slot (\d+) ', l)] if m]
            v.check(bool(sh) and sh[-1][0] >= 4 and sh[-1][1] == sh[-1][0], "copy %s: the game shows its extra's camera slot (camslot / shown: %s)" % (side, (sh[-1] if sh else '-',)))
    return v.ok, v.lines


def check_mp_order32(a, out):
    """16 Dec (#232): order entries past 9. A side's order list holds every player's main, tag-in and FIGHTERS picks (Team 3 vs 3 with the host's limit 5:
    15 entries a side), but order_mark marked entries 0-9 only, so entry 10+ never counted as fielded and could come in again. 6 copies, low HP, a long fight:
    asserts an entry past 9 was marked ([ORDER32]), no entry of a side comes in twice, the same entries on every copy, NETSYNC 0.
    PSPRECOMP_TAGTEAM_ORDER32_OLD=1 (--env) fails it (no [ORDER32] line; entries past 9 repeat). 29 Dec: more than ten extras in one battle, the later tag-ins take a fallen body
    (PSPRECOMP_TAGTEAM_FULLREUSE_OLD=1 fails it), and a knocked-out slot fighter is no forfeit (PSPRECOMP_TAGTEAM_FORFEITKO_OLD=1). Copy D has no tag-in and F picks only after the others
    are READY: D stays READY (PSPRECOMP_TAGTEAM_XASTAG_OLD=1 clears it, its 3RD pick was shown as its tag-in while the party had a free row)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=5', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    sides = 'ABCDEF'
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team3', '--battle', '--n', '6',
           '--my-team', ','.join('%s:%d' % (c, i & 1) for i, c in enumerate(sides)), '--teams-first', '--tag', '--tag-copies', '0,1,2,4,5', '--extra', '3', '--extra-ev', '--pick-order', '0,1,2,3,4', '--extra-copies', '0,1,2,3,4', '--late-pick', '5', '--secs', '420', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=2400)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in sides}
    ent = {c: [m.group(1, 2) for m in (re.search(r'side (\d+): order entry (\d+) \(char \d+, player \d+\) comes in; fielded mask', l) for l in L[c]) if m] for c in sides}
    v.note('copy A: entries in %s' % ent['A'])
    v.check(any('[ORDER32]' in l for l in L['A']), 'copy A: an order entry past 9 was marked fielded ([ORDER32])')
    v.check(len(ent['A']) == len(set(ent['A'])), 'copy A: no order entry comes in twice (%s)' % ent['A'])
    v.check(bool(ent['A']) and all(ent[c] == ent['A'] for c in sides), 'every copy brings in the same order entries (%d on A)' % len(ent['A']))
    lost = [l.strip()[:120] for l in L['A'] if 'no loadable reserve member' in l]   # (29 Dec: the table of ten extras was full, the tag-in never came)
    v.check(not lost, 'copy A: every tag-in came in (%s; %d took a fallen body)' % (lost[:2], sum('the extras table is full' in l for l in L['A'])))
    late = [c for c in sides if any('my row changed: READY cleared' in l for l in L[c])]
    v.check(not late, "nobody lost READY to a team mate's late pick (%s)" % late)
    forf = [l.strip()[:120] for l in L['A'] if '[FFAFORFEIT]' in l]
    v.check(not forf, 'copy A: nobody knocked out was taken for a forfeit (%s)' % forf[:1])
    for c in sides:
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L[c]]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0 and int(nm[-1].group(1)) > 300, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    return v.ok, v.lines


def check_mp_xpick_race(a, out):
    """16 Dec (#232 FIGHTERS): the pick race for picks 3-5. Team 2 vs 2 with the host's FIGHTERS at 3 (PSPRECOMP_TAGTEAM_TEST_FPP=3): every copy picks
    its own main and tag-in, then all four pick the SAME 3RD fighter at the same moment (mp_menus --extra 1 --same-extra). Rule as for main and tag-in
    (dissidia_tagteam_ffa_pick_conflicts): the lower member id keeps it, the others take their 3RD back. Asserts: the host keeps its 3RD with no race
    line, C and D give it up ([PICKRACE] ... my 3RD pick goes back), and no two team mates (A+C, B+D) end with the same 3RD; B, the first of the other team, keeps it (both teams
    may have the same fighter since 17 Dec).
    PSPRECOMP_TAGTEAM_XRACE_OLD=1 (--env): main and tag-in only, every copy keeps the shared 3RD, the check fails."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=3'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--battle', '--n', '4',
           '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--extra', '1', '--same-extra', '--secs', '5', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
        if r.returncode: v.note('rc %d: %s' % (r.returncode, r.stderr.strip()[-300:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    last = {}
    raced = []
    for side in 'ABCD':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        x = [int(m.group(1)) for l in lines for m in [re.search(r'\[FIGHTERS\] my 3RD pick: char (-?\d+)', l)] if m]
        race = [l for l in lines if re.search(r'\[PICKRACE\].*my 3RD pick goes back', l)]
        last[side] = x[-1] if x else None
        if race: raced.append(side)
        v.note('copy %s: 3RD picks %s, %d race line(s)' % (side, x, len(race)))
    v.check(bool(last['A']) and last['A'] > 0 and 'A' not in raced, 'copy A (host): keeps its 3RD (%s), no race line' % last['A'])
    v.check(bool(raced), 'a member gave the shared 3RD up ([PICKRACE]: %s)' % (raced or 'none'))
    v.check(all(not (last[x] and last[x] > 0 and last[x] == last[y]) for x, y in ('AC', 'BD')), 'no two team mates hold the same 3RD (%s)' % last)
    v.check(last['A'] == last['B'], 'the other team may have the same fighter: B keeps his')
    return v.ok, v.lines


def rowrace_tables(lines):
    """The last `[TTCPU] group:` line of a log as [(local, host, party, own mask, [chars])]."""
    g = [l for l in lines if '[TTCPU] group:' in l]
    if not g:
        return []
    return [(m.group(1) == 'me', bool(m.group(2)), int(m.group(3)), int(m.group(4), 16), [int(c) for c in re.findall(r'(\d+)c?(?:\(S\d+ L\d+ T\d+\))?', m.group(5))])
            for m in re.finditer(r'\[(me|peer)( host)? party (-?\d+) mode \w+ #\d+ own ([0-9A-F]{2}):([^\]]*)\]', g[-1])]


def check_mp_teams_pick_race(a, out):
    """19 Dec (xdev2, Team 3 vs 3, 4 humans A C | B D): B and D (two members of party B, neither the host) confirmed their fighters at the same moment; both copies' tables
    held B's Vaan and D's Yuna, then D's copy released its own row and the host cleared it: every lobby showed D as Vaan. Cause: the host answers a member's reserve + claim
    as two row-table updates (the reserve with char -1) with other members' messages between them, and retail's row sync FUN_08AAFA0C releases a row of this machine whose
    char is -1 (tagteam_menu.cpp ROWHOLD). Here: mp_fast.py --mode team3 --n 4 (every copy picks at once, pick_fighters) with PSPRECOMP_TAGTEAM_TEST_ROWSYNC_NOW=1 (the
    sync's 30-frame wait ends inside that window, as it did on xdev2; without it the race is rare here), run MP_ROWRACE_TRIES times (default 2). Asserts
    on every copy's last `[TTCPU] group:` line, every try: every player owns a row, and each party's members list the same rows, one per member.
    PSPRECOMP_TAGTEAM_ROWHOLD_OLD=1 (--env) makes it fail."""
    v = Verdict()
    tries = int(os.environ.get('MP_ROWRACE_TRIES', '2'))
    for t in range(tries):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, 'try%d' % t)
        env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_ROWSYNC_NOW=1'] + list(a.env_extra))
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team3', '--n', '4', '--secs', '5',
               '--slot', str(lock[0]), '--out', o, '--env', env]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
            rc = r.returncode
        except subprocess.TimeoutExpired:
            rc = -1
        lock[1].close()
        v.note('try %d: mp_fast rc %d (%s)' % (t, rc, o))
        v.check(rc == 0, 'try %d: the battle started (mp_fast rc %d)' % (t, rc))
        for side in 'ABCD':
            tab = rowrace_tables(log_lines(os.path.join(o, 'run_%s.log' % side)))
            v.check(len(tab) == 4, 'try %d copy %s: sees 4 players (%d)' % (t, side, len(tab)))
            v.check(all(e[3] for e in tab), 'try %d copy %s: every player owns a row (%s)' % (t, side, ' | '.join('%s party %d own %02X: %s' % ('me' if e[0] else 'peer', e[2], e[3], e[4]) for e in tab)))
            for p in (0, 1):
                mem = [e for e in tab if e[2] == p]
                rows = set(tuple(e[4]) for e in mem)
                v.check(len(rows) == 1 and len(next(iter(rows))) == len(mem), 'try %d copy %s: party %d: %d member(s), the same %d row(s) on each (%s)' % (t, side, p, len(mem), len(mem), sorted(rows)))
    return v.ok, v.lines


def check_mp_ffa_cpu_damage(a, out):
    """Online free-for-all, two copies, two CPU fills (mp_menus.py --mode ffa --cpus 2, the real players screen flow): each CPU fill's extra must deal HP damage
    ([HPDMG] on both copies; whom it attacks is its own choice, often the two idle humans), no [HPWHIFF] on an extra ("HP damage step with no registered hit") and NETSYNC 0 mismatches. 7 Dec bug: the hit table (8 entries, one per
    attacker actor, never freed) was full of the attackers of earlier battles of the app run, so a new attacker's hits were never recorded and its damage steps were whiffs.
    PSPRECOMP_TAGTEAM_TEST_HITTAB=8 puts 8 stale attackers in the table before the first hit, so this one fight shows it; with PSPRECOMP_TAGTEAM_HITTAB_OLD=1 (--env) the check fails.
    The same run also checks the host's Battle Lobby of the online Free-for-all (see the end): FFAASSISTROW_OLD=1 / FFAASSIST_OLD=1 / LOBBYCPUROWS_OLD=1 / FFAMENU_OLD=1 make it fail."""
    import fcntl
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in tt_remote.port_slots(20, 44):   # a port slot of tools/mp_menus.py / mp_fast.py (debug ports 9760 + 8N), claimed by a flock so parallel checks do not share one
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB); lock = (n, f); break
        except OSError:
            f.close()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_TAGTEAM_TEST_HITTAB=8', 'PSPRECOMP_TAGTEAM_HITREGLOG=1', 'PSPRECOMP_TEST_LOBBYROWS=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--cpus', '2',
           '--secs', '150', '--slot', str(lock[0]), '--out', out, '--env', env, '--oppinfo', '2']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    for side in 'AB':   # Opponent Info of the online Free-for-all lists the CPU fighters too (they had "no record yet"); PSPRECOMP_OPPINFO_CPUREC_OFF=1 fails it
        L = log_lines(os.path.join(out, 'run_%s.log' % side)) if os.path.exists(os.path.join(out, 'run_%s.log' % side)) else []
        pg = [int(m.group(1)) for l in L for m in [re.search(r'\[OPPINFO\] page \w+: (\d+) opponent', l)] if m]
        nr = [l for l in L if l.startswith('[OPPINFO]') and 'no record yet' in l]
        v.check(pg and pg[-1] >= 3 and not nr, 'copy %s: Opponent Info lists every opponent incl. the CPU teams (%s opponents, %d without a record)' % (side, pg[-1] if pg else 'no page', len(nr)))
    v.check(r.returncode == 0, 'the two-copy free-for-all with 2 CPU fills reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        dmg = [l for l in lines if l.startswith('[HPDMG]')]
        ee = sorted({m.group(1) for l in dmg for m in [re.search(r'\] t=[\d.]+s (extra[PE]) .* > ', l)] if m})
        wh = [l for l in lines if l.startswith('[HPWHIFF]') and ' extra' in l[:40]]
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.note('copy %s: %d HPDMG lines, by the extras %s, %d extra HPWHIFF' % (side, len(dmg), ee, len(wh)))
        v.check(len(ee) == 2, 'copy %s: the extras of both CPU fills deal HP damage (%s)' % (side, ', '.join(ee) or 'none'))
        v.check(not wh, 'copy %s: no [HPWHIFF] on an extra (%d)%s' % (side, len(wh), ': ' + wh[0][:160] if wh else ''))
        v.check(mm and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    # the same run, the host's Battle Lobby of the online Free-for-all: no ASSIST row, assist always on, no CPU FILL /
    # CPU STRENGTH rows (the players screen has the CPU teams)
    A = log_lines(os.path.join(out, 'run_A.log'))
    rows = [l for l in A if l.startswith('[TTLOBBYROWS]') and ' sp 0 ' in l and ' mode 3 ' in l]
    last = rows[-1].split(': ', 1)[1] if rows else ''
    v.note('FFA lobby rows: ' + (last or 'none'))
    v.check(bool(rows) and 'ASSIST' not in last.split(','), 'the online Free-for-all lobby has no Assist row')
    v.check(bool(rows) and 'CPU FILL' not in last and 'CPU STRENGTH' not in last, 'the online Free-for-all lobby has no CPU FILL / CPU STRENGTH rows')
    hl = [l for l in A if l.startswith('[LOBBY] host: mode 3')]
    v.check(bool(hl) and ' assist on' in hl[-1], 'the online Free-for-all lobby\'s assist is always on (%s)' % (hl[-1][:120] if hl else 'no [LOBBY] host line'))
    return v.ok, v.lines


# The retail Group Battle tally showed "Lv" with no icon / name when the generated code lacked these functions, while
# the runtime still built with PSPRECOMP_ALLOW_STALE. (overlay dir name, function)
REQUIRED_GENERATED = [('menu', '08A18958'), ('menu', '08A6E740'), ('menu', '08A6E870'), ('menu', '08A79780'), ('menu', '08B01DA0'), ('battle', '08A3CA48'), ('battle', '08A43B30'), ('main', '088F2978')]


def check_mp_room_stuck(a, out):
    """9 Dec: the online room host must never stay stuck on "Creating room" (room_stuck_test.py, two copies, the real Group Battle app). Scenario accept_lost: the host starts the room
    while the joiner receives nothing; the matching layer must abandon the accept (`accept timeout`, retransmits before it) and the host must be able to create a second room
    (`matching N created: mode=1` twice; the room watchdog `[ROOMWATCH]` closes the lobby if the app is still waiting). Scenario loss25: 25% packet loss on both copies, the room still starts.
    PSPRECOMP_ADHOC_MATCHREL_OLD=1 / PSPRECOMP_ROOM_WATCHDOG_OLD=1 (--env, or room_stuck_test.py --old) make it fail."""
    import fcntl
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in tt_remote.port_slots(44, 60):
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB); lock = (n, f); break
        except OSError:
            f.close()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    for sc in ('accept_lost', 'loss25'):
        d = os.path.join(out, sc)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'room_stuck_test.py'), '--work', os.path.abspath(a.work), '--scenario', sc, '--slot', str(lock[0]), '--out', d]
        r = subprocess.run(cmd, capture_output=True, text=True)
        v.check(r.returncode == 0, 'room_stuck_test %s: %s (rc %d)%s' % (sc, 'host never stuck' if r.returncode == 0 else 'FAILED', r.returncode, '' if r.returncode == 0 else ': ' + r.stdout[-300:].replace('\n', ' | ')))
    lock[1].close()
    return v.ok, v.lines


def check_build_gen_fp(a, out):
    """19 Dec (the user: "this mismatched fingerprint cannot happen again, this is like the 3rd time"): every build kind of one work folder gets the same generated-code
    fingerprint (the "+g" of the online build id; a mismatch shows "Fights may desync" and the room splits). runtime/cmake/psp_gen_fp.cmake hashes the work folder's
    output + overlays (cmake -P) in the full build's order (the work build's CMakeCache.txt), in android/build_game_and.sh's order (supacc first) and reversed: all
    equal. Then the SDK path (Android, the release installers: runtime/sdk/CMakeLists.txt with a prebuilt core) is configured in a scratch folder with
    build_game_and.sh's overlay list: its PSPRECOMP_GEN_FP must be the same, and so must the work build's own (its compile flags). Was: the overlays hashed in list
    order (cb538f vs 03b77d), then the APK's prebuilt core hashed the main output only (442ebf vs 7c2c09). PSPRECOMP_GEN_FP_ORDER_OLD=1 or PSPRECOMP_GEN_FP_SDK_OLD=1
    (--env) fails it."""
    v = Verdict()
    rt = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'runtime')
    envs = dict(kv.partition('=')[::2] for kv in a.env_extra)
    old = 'ON' if envs.get('PSPRECOMP_GEN_FP_ORDER_OLD') else 'OFF'
    build = os.path.join(os.path.abspath(a.work), 'build')
    out_dir, ovl = None, []
    try:
        for l in open(os.path.join(build, 'CMakeCache.txt'), errors='replace'):
            if l.startswith('PSPRECOMP_OUTPUT_DIR:'):
                out_dir = l.split('=', 1)[1].strip()
            elif l.startswith('PSPRECOMP_OVERLAY_DIRS:'):
                ovl = [x for x in l.split('=', 1)[1].strip().split(';') if x]
    except OSError:
        pass
    if not v.check(bool(out_dir) and bool(ovl), 'the work build\'s output and overlay folders were found (%s)' % build):
        return v.ok, v.lines
    m = re.search(r'for o in ([a-z ]+); do', open(os.path.join(rt, '..', 'android', 'build_game_and.sh')).read())
    aord = m.group(1).split() if m else []
    par = os.path.dirname(ovl[0].rstrip('/'))
    and_ovl = [os.path.join(par, o) for o in aord if os.path.isdir(os.path.join(par, o))]
    v.check(sorted(os.path.basename(x.rstrip('/')) for x in and_ovl) == sorted(os.path.basename(x.rstrip('/')) for x in ovl),
            'build_game_and.sh lists the same overlay folders as the work build (%s vs %s)' % (','.join(aord), ','.join(os.path.basename(x.rstrip('/')) for x in ovl)))

    def fp_p(lst):
        r = subprocess.run(['cmake', '-DOUT=' + out_dir, '-DOVL=' + ';'.join(lst), '-DOLD=' + old, '-P', os.path.join(rt, 'cmake', 'psp_gen_fp.cmake')], capture_output=True, text=True)
        mm = re.search(r'GEN_FP=([0-9a-f]{6}) (\d+)', r.stdout + r.stderr)
        return (mm.group(1), int(mm.group(2))) if mm else (None, 0)
    full, rev, andr = fp_p(ovl), fp_p(list(reversed(ovl))), fp_p(and_ovl)
    v.note('cmake -P: work build order %s (%d files), reversed %s, build_game_and.sh order %s' % (full[0], full[1], rev[0], andr[0]))
    v.check(full[0] and full[1] > 100, 'the fingerprint covers the generated code (%s files)' % full[1])
    v.check(full[0] == rev[0] == andr[0], 'the overlay order does not change the fingerprint (%s / %s / %s)' % (full[0], rev[0], andr[0]))
    # overlay folders under parents whose path order is not their name order
    links = []
    for i, x in enumerate(sorted(ovl, key=lambda x: os.path.basename(x.rstrip('/')))):
        d = os.path.join(out, 'par', '%02d' % (99 - i))
        os.makedirs(d, exist_ok=True)
        links.append(os.path.join(d, os.path.basename(x.rstrip('/'))))
        if not os.path.islink(links[-1]):
            os.symlink(os.path.abspath(x), links[-1])
    v.check(fp_p(links)[0] == full[0], 'the folders the overlays sit in do not change the fingerprint (%s)' % fp_p(links)[0])
    # the SDK path: stage the installed SDK layout (runtime/CMakeLists.txt install(... COMPONENT sdk)) with an empty core library and configure it
    stage = os.path.join(out, 'sdk')
    shutil.rmtree(stage, ignore_errors=True)
    os.makedirs(os.path.join(stage, 'src')); os.makedirs(os.path.join(stage, 'lib'))
    for f in ('sdk/CMakeLists.txt', 'cmake/psp_mbedtls.cmake', 'cmake/psp_gen_fp.cmake'):
        shutil.copy(os.path.join(rt, f), stage)
    shutil.copy(os.path.join(rt, 'src', 'main.cpp'), os.path.join(stage, 'src'))
    open(os.path.join(stage, 'lib', 'libpsprecomp_core.a'), 'wb').close()
    sb = os.path.join(out, 'sdk_build')
    shutil.rmtree(sb, ignore_errors=True)
    r = subprocess.run(['cmake', '-S', stage, '-B', sb, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DPSPRECOMP_OUTPUT_DIR=' + out_dir, '-DPSPRECOMP_OVERLAY_DIRS=' + ';'.join(and_ovl)]
                       + (['-DPSPRECOMP_GEN_FP_SDK_OLD=ON'] if envs.get('PSPRECOMP_GEN_FP_SDK_OLD') else []), capture_output=True, text=True)
    try:
        sdk = sorted(set(re.findall(r'PSPRECOMP_GEN_FP=\\?"([0-9a-f]*)', open(os.path.join(sb, 'build.ninja'), errors='replace').read())))
    except OSError:
        sdk = []
        v.note('SDK configure: ' + (r.stdout + r.stderr)[-600:])
    v.check(sdk == [full[0]], 'the SDK build (Android / release) gets the same fingerprint (%s vs %s)' % (','.join(sdk) or 'none', full[0]))
    try:
        dep = open(os.path.join(sb, 'build.ninja'), errors='replace').read()
    except OSError:
        dep = ''
    v.check(os.path.join(out_dir, 'fingerprint.json') in dep, 'regenerated code makes the SDK build configure again (fingerprint.json is a dependency)')
    mine = set()
    for f in ('build.ninja', 'CMakeFiles/psprecomp_runtime.dir/flags.make'):
        try:
            mine |= set(re.findall(r'PSPRECOMP_GEN_FP=\\?"([0-9a-f]*)', open(os.path.join(build, f), errors='replace').read()))
        except OSError:
            pass
    v.check(sorted(mine) == [full[0]] or (old == 'ON' and mine), 'the work build itself has that fingerprint (%s)' % (','.join(sorted(mine)) or 'none'))
    return v.ok, v.lines


def check_sp_field_fps(a, out):
    """The Story mode world map runs in slow motion above 30 fps, so it is held at 30 there (framerate.cpp on_world_map): the same 1.5 s walk goes as far at 120 fps as at 30.
    A fight at 120 fps is not held. PSPRECOMP_FIELD_FPS_OLD=1 (--env) fails it."""
    v = Verdict()
    tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'field_cam_test.py')
    ps = {}
    for fps in (30, 120):
        d = os.path.join(out, 'map_%d' % fps)
        os.makedirs(d, exist_ok=True)
        ps[fps] = subprocess.Popen([sys.executable, tool, '--work', os.path.abspath(a.work), '--out', d, '--fps', str(fps), '--walk'] + [x for kv in a.env_extra for x in ('--env', kv)],
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    fight = fast_run(a, os.path.join(out, 'fight'), 'plain', a.env_extra, 20, fps=120)
    walk = {}
    for fps, p in ps.items():
        o = p.communicate()[0]
        m = re.search(r'WALK ([\d.]+)', o)
        walk[fps] = float(m.group(1)) if m else 0.0
        if not m:
            v.note('%d fps: %s' % (fps, o[-300:]))
    L = log_lines(os.path.join(out, 'map_120', 'run_120.log'))
    held = [i for i, l in enumerate(L) if '[FPS] world map: held at 30 fps' in l]
    v.check(bool(held), 'the world map is held at 30 fps')
    rate = [l for l in L if '[FPS] game logic now' in l]
    v.check(bool(rate) and 'now 30 Hz' in rate[-1], 'the last rate on the map is 30 Hz (%s)' % (rate[-1].split('] ', 1)[-1] if rate else 'none'))
    r = walk[120] / walk[30] if walk[30] else 0.0
    v.check(0.8 < r < 1.25, 'the same walk goes as far at 120 fps as at 30 (%.2f m vs %.2f m, x%.2f)' % (walk[120], walk[30], r))
    F = log_lines(fast_wait([fight])[0])
    v.check(any('[FPS] game logic now 120 Hz' in l and 'overlay 1' in l for l in F), 'a fight at 120 fps runs at 120 Hz')
    v.check(not any('[FPS] world map' in l for l in F), 'a fight is never taken for the world map')
    return v.ok, v.lines


def check_sp_overhead_choice(a, out):
    """Overhead HP bars switched off in Settings stay off: a 3 vs 3 turned them on again at every battle (off looked the same as never chosen).
    PSPRECOMP_TEST_OVERHEAD_CHOICE=0 presses the switch. PSPRECOMP_TAGTEAM_OHCHOICE_OLD=1 (--env) fails it.
    25 Dec (user: "the health bar above fighters heads is too low"): [OHBAR] once a second per bar: its bottom edge is over the head, and over the lock ring of the target, unless the
    head is at the top of the picture. PSPRECOMP_TAGTEAM_OHBAR_LOW_OLD=1 fails it.
    27 Dec (user: "team mates have no hud over them / leguna's is super high above his head"): the player's two partners have bars (PSPRECOMP_TAGTEAM_OHALLY_OLD=1 fails it), and Laguna's raised
    gun does not count as his head (PSPRECOMP_TAGTEAM_TOPWEAPON_OLD=1: 4.71 m)."""
    v = Verdict()
    ps = [fast_run(a, os.path.join(out, n), '3v3', e + a.env_extra, 25, player=27, extra=['--partner', '10']) for n, e in (('off', ['PSPRECOMP_TEST_OVERHEAD_CHOICE=0']), ('default', []))]
    off, dflt = [[l for l in log_lines(lg) if '[OVERHEAD] t=' in l] for lg in fast_wait(ps)]
    v.check(bool(dflt), 'not chosen: a 3 vs 3 turns the bars on (%d lines)' % len(dflt))
    v.check(not off, 'chosen off: the bars stay off (%d lines)' % len(off))
    pl = [(m.group(1),) + tuple(float(x) for x in m.groups()[1:]) for l in log_lines(ps[1][1]) for m in [re.search(r'\[OHBAR\] \w+ (target|other): head (\S+) body (\S+) bar bottom (\S+)', l)] if m]
    bad = [p for p in pl if p[3] > max(41.0, min(p[1] - 3.9, p[2] - 17.9 if p[0] == 'target' else 999)) + 0.1]
    v.check({p[0] for p in pl} == {'target', 'other'} and not bad, "the bars stand over the heads and the target's lock ring (%d places, wrong: %s)" % (len(pl), bad[:2] or 'none'))
    v.check(any('2 over team mates' in l for l in dflt), "the player's two team mates have bars (%s)" % (dflt[-1].split(': ', 1)[-1] if dflt else 'none'))
    tops = {int(m.group(1)): float(m.group(2)) for l in log_lines(ps[1][1]) for m in [re.search(r'\[LOCKIND\] top of \w+ \(char (\d+)\): ([\d.]+) m', l)] if m}
    v.check(27 in tops and all(1.3 < t < 2.6 for t in tops.values()), 'the bars stand over the heads, not over a weapon (metres: %s)' % tops)
    v.check(any('[TAGTEAM] spawn side' in l for l in log_lines(ps[0][1])), 'the 3 vs 3 with the bars off did run')
    return v.ok, v.lines


def check_build_fresh(a, out):
    """The work folder's build uses generated code that holds every function in REQUIRED_GENERATED (funcs.h of the main output dir / the named overlay dir, read from the build's
    CMakeCache.txt). Fails with the missing ones: a stale generator output builds fine and only shows as blank tally icons / names on the device. PSPRECOMP_TEST_GENDIR_MAIN /
    PSPRECOMP_TEST_GENDIR_MENU / _BATTLE override the directories (--env, to see the check fail against ~/dissidia/work_tsgen4)."""
    v = Verdict()
    cache = os.path.join(os.path.abspath(a.work), 'build', 'CMakeCache.txt')
    out_dir, ovl = None, []
    try:
        for l in open(cache, errors='replace'):
            if l.startswith('PSPRECOMP_OUTPUT_DIR:'):
                out_dir = l.split('=', 1)[1].strip()
            elif l.startswith('PSPRECOMP_OVERLAY_DIRS:'):
                ovl = [x for x in l.split('=', 1)[1].strip().split(';') if x]
    except OSError:
        pass
    v.check(bool(out_dir) and bool(ovl), 'the build\'s generated code directories were found (%s)' % cache)
    dirs = {'main': out_dir}
    for o in ovl:
        dirs[os.path.basename(o.rstrip('/'))] = o
    for kv in a.env_extra:   # e.g. PSPRECOMP_TEST_GENDIR_MENU=/path/overlays/menu
        k, _, val = kv.partition('=')
        if k.startswith('PSPRECOMP_TEST_GENDIR_'):
            dirs[k[len('PSPRECOMP_TEST_GENDIR_'):].lower()] = val
    missing = []
    for d, fn in REQUIRED_GENERATED:
        path = os.path.join(dirs.get(d) or '/nonexistent', 'funcs.h')
        try:
            txt = open(path, errors='replace').read()
        except OSError:
            txt = ''
        if not re.search(r'FUN_%s\b' % fn, txt):
            missing.append('%s FUN_%s' % (d, fn))
    v.note('generated code: ' + ', '.join('%s=%s' % kv for kv in sorted(dirs.items()) if kv[0] in ('main', 'menu', 'battle')))
    v.check(not missing, 'every required generated function is present (%d checked)%s' % (len(REQUIRED_GENERATED), '; MISSING: ' + ', '.join(missing) if missing else ''))
    return v.ok, v.lines


def mp_slot():
    """A free port slot (tools/mp_menus.py / mp_fast.py: debug ports 9760 + 8N), claimed by a flock so parallel checks do not share one; (n, lockfile) or None."""
    import fcntl
    for n in tt_remote.port_slots(20, 44):
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            f.close(); continue
        if slot_ports_free(n) and diverge_slot_free(n): return n, f
        print('slot %d: its ports are in use by copies outside this run (another session?): skipped' % n, flush=True)
        f.close()
    return None


def diverge_slot_free(n):
    """29 Dec: tools/mp_diverge.py has ports and a lock of its own for the slot it is given (a relay left on 47924 ended every such check on slot 24 after 2 s)."""
    import mp_diverge
    try: mp_diverge.claim_slot(n, quiet=True)[1].close()
    except SystemExit: return False
    return True


def slot_ports_free(n):
    """16 Dec: the flock only keeps out runs that share this /tmp; another session's copies on the same slot's ports joined our rooms (reg232d). True when the
    slot's UDP ports (mp_menus / mp_fast: 49600 + 64n + 8k, span 4) and debug ports (9760 + 8n + k) can all be bound,
    and rollback_suite.py's (UDP 49000 + 32n, debug 9500 + 2n and 9501 + 2n). 28 Dec: a service of the server listens on 9543, so every suite run on slot 21 lost its copy B."""
    import socket
    for kind, ports in ((socket.SOCK_DGRAM, [49600 + 64 * n + q for q in range(64)] + [49000 + 32 * n + q for q in range(16)]), (socket.SOCK_STREAM, [9760 + 8 * n + k for k in range(8)] + [9500 + 2 * n, 9501 + 2 * n])):
        for p in ports:
            so = socket.socket(socket.AF_INET, kind)
            try: so.bind(('0.0.0.0', p))
            except OSError: return False
            finally: so.close()
    return True


def check_mp_team_lobby(a, out):
    """Online Team 2v2, two copies (tools/mp_fast.py --mode team2, the host's lobby record has stage 5 / rules 3), the host's Battle Lobby is an inline step of the flow. 5-7 Dec fixes:
      * TEAMROUND_OFF=1 (old): the host's stage / rules never reach the retail round blocks: both copies must write the lobby's stage into the round blocks ([LOBBY] single player rounds ...: stage 5) and load stage id 5 ([STAGESEL]; old: not written, the loaded id is retail's own, random) and the
        host's lobby must open by itself ([ONLINEMS] team lobby: the host's Battle Lobby opens by itself; the old flow has no inline step),
      * LOBBYSWALLOW_OFF=1 (old): the press that closes the lobby (a long Circle, MP_LOBBY_CLOSE_MS) must not reach the retail screen below, where a Circle asks to disconnect (rematch: the host
        left the group): [TTLOBBY] the press that closed the lobby is swallowed,
      * LOBBYCPUROWS_OLD=1 (old): the online team lobby has no CPU FILL / CPU STRENGTH rows (test aid PSPRECOMP_TEST_LOBBYROWS=1 logs the rows: [TTLOBBYROWS]).
    (The tally of a group battle is not covered here: this flow's parties hold one member each, so retail's Group Battle tally is not built; see sp_group_tally.)"""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_TEST_LOBBYROWS=1', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '6', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_LOBBY_STAGE='5', MP_LOBBY_RULES='3', MP_LOBBY_CLOSE_MS='700'))
    lock[1].close()
    v.check(r.returncode == 0, 'the two-copy Team 2v2 reached the fight and stayed in sync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    logs = {s: log_lines(os.path.join(out, 'run_%s.log' % s)) for s in 'AB'}
    A = logs['A']
    v.check(any("team lobby: the host's Battle Lobby opens by itself" in l for l in A), "the host's Battle Lobby opens by itself (inline step of the flow)")
    for side in 'AB':
        st = [m.group(1) for l in logs[side] for m in [re.search(r'\[STAGESEL\] chosen \(lobby\) \S+, .*loaded stage id (\d+)', l)] if m]
        v.check(st and st[-1] == '5', 'copy %s loads the host\'s lobby stage (id %s, wanted 5)' % (side, st[-1] if st else 'none'))
        v.check(any(re.search(r'\[LOBBY\] single player rounds \(\d+ changed\): stage 5 ', l) for l in logs[side]), 'copy %s wrote the host\'s stage / rules into the setup screen\'s round blocks (dissidia_tagteam_sp_write_round_online; old: "round 1 record not at ..." only)' % side)
    v.check(any('the press that closed the lobby is swallowed' in l for l in A), 'the Circle that closes the lobby is swallowed (it never reaches the retail screen below)')
    rows = [l for l in A if l.startswith('[TTLOBBYROWS]') and ' sp 0 ' in l and ' mode 1 ' in l]
    last = rows[-1].split(': ', 1)[1] if rows else ''
    v.note('team lobby rows: ' + (last or 'none'))
    v.check(bool(rows) and 'STAGE' in last and 'ASSIST' in last and 'CPU FILL' not in last and 'CPU STRENGTH' not in last, 'the online team lobby shows no CPU FILL / CPU STRENGTH rows')
    return v.ok, v.lines


def check_mp_short_intro(a, out):
    """20 Dec (user: banters after the "VS <player>"; the RP6 extra's HUD still shifted; the host's save has Movie at Battle Start: Short). A short intro is only retail's
    vs shot (camera 0x7EE from 0.1 s, phase 3 at 2.5 s), on every machine (the host's setting). (1) the banter hold waited for the human's script 1100 -> 1110, which a
    short intro never makes: now the vs shot holds it. (2) the HUD placed both panels' widgets at the battle setup, before a member had the host's roster (no plan:
    side 0 local), and a short intro places only the own panel's again: the plan is made at the HUD build now. Three copies (ffa --tag), copy A (host) on the user's
    laptop save (TT_SHORT_SAVE, default ~/dissidia/saves/laptop/ms0), rollback. Asserts on every copy: the vs shot begins before 1 s, the hold and "banters over" come
    before phase 3; copy C (drives an extra): [HUDAGREE] agree. PSPRECOMP_TAGTEAM_BANTER_VSSHOT_OLD=1 fails (1), PSPRECOMP_TAGTEAM_HUDPLAN_EARLY_OLD=1 fails (2)."""
    v = Verdict()
    save = os.environ.get('TT_SHORT_SAVE', os.path.expanduser('~/dissidia/saves/laptop/ms0'))
    if not os.path.isdir(os.path.join(save, 'PSP', 'SAVEDATA')):
        v.check(False, 'the Short-intro save is here (%s)' % save)
        return v.ok, v.lines
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '30', '--slot', str(lock[0]), '--out', out, '--env-k', '0:MP_SAVE=' + save, '--env-k', '0:MP_INI=tagteam_banter=0', '--press', 'A:22:0:100:hud;B:22:0:100:hud;C:22:0:100:hud',
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTROLLBACK=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)' % r.returncode)
    def idx(lines, pat):
        return next((i for i, l in enumerate(lines) if re.search(pat, l)), None)
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        vs = next((float(m.group(1)) for l in lines for m in [re.search(r"t=([\d.]+)s the intro's vs shot \(camera", l)] if m), None)
        v.check(vs is not None and vs < 1.0, 'copy %s: a short intro (the vs shot begins at %s s)' % (side, vs))
        ph3, hold, over = idx(lines, r'battle phase 2 -> 3'), idx(lines, r'the retail flow is held'), idx(lines, r'banters over')
        v.check(ph3 is not None and hold is not None and over is not None and hold < over < ph3, 'copy %s: the banters are held and over before the fight (hold %s, over %s, phase 3 %s)' % (side, hold, over, ph3))
        v.check(any('a short intro (the vs shot without the first pose)' in l for l in lines) and not any('banter caption:' in l for l in lines),
                'copy %s: a short intro has no banters, the partners\' too (PSPRECOMP_TAGTEAM_SHORTBANTER_OLD=1 fails it)' % side)
        if side == 'C':
            ag = [l for l in lines if '[HUDAGREE]' in l]
            v.check(bool(ag) and ' agree:' in ag[0], 'copy C (drives an extra): its HUD panels agree (%s)' % (ag[0].strip()[-80:] if ag else 'no line'))
    return v.ok, v.lines


def check_mp_extra_analog(a, out):
    """20 Dec (user: "why is laptop and deck getting analog movement but rp6 isnt?"; the RP6 drove an extra in the 3-player matches): an extra's driver plays
    through his own stream pad, whose words carry the analog heading like the slot pads', but only raw[0] / raw[1] had a heading slot, so the extra walked the
    8 ways on every machine. Three copies (ffa --tag), copies A and C hold the left stick at angles that are none of the 8 ways: on host A two walkers (A's own
    fighter and C's extra) walk at such angles, and no copy logs a desync. PSPRECOMP_TTLOCK_HEADING_EXTRA_OLD=1 fails it (only A's own)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    st = 'A:12:230:40:2500;A:15:60:20:2500;C:12:30:200:2500;C:15:215:235:2500;C:18:200:60:2500'
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '28', '--slot', str(lock[0]), '--out', out, '--lstick', st,
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_ANALOG_WALK_LOG=2000'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)' % r.returncode)
    def off8(l):
        m = re.search(r'stick angle (-?[0-9.]+)', l)
        return bool(m) and abs(float(m.group(1)) / 45.0 - round(float(m.group(1)) / 45.0)) > 0.05
    walkers = {}
    for side in 'ABC':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side)) if os.path.exists(os.path.join(out, 'run_%s.log' % side)) else []
        walkers[side] = sorted({m.group(1) for l in lines if l.startswith('[WALK]') and off8(l) for m in [re.search(r'walker=(\S+)', l)] if m})
        bad = [l for l in lines if 'DESYNC' in l or 'the battles differ' in l]
        v.check(not bad, 'copy %s: no desync%s' % (side, (' (' + bad[0].strip()[:90] + ')') if bad else ''))
    v.check(len(walkers['A']) >= 2, 'host A: two walkers at angles that are none of the 8 ways (its own and C\'s extra): %s' % (walkers['A'] or 'none'))
    return v.ok, v.lines


def check_mp_hud_sprites(a, out):
    """20 Dec (user: the Deck drops under 30 fps only with 3+ players, a 2-player FFA has no lag; the Deck log: ~480 new menu-layer textures a second, up to
    ~3000 when the fps drops). Every new HUD sprite is a GPU texture: the netcode badge's pulsing halo made one every frame, the overhead bars, the lock-on eye and
    the chevron one every frame they moved or pulsed. Three copies (ffa --tag), the fighters moving: the battle HUD's last [MENUSPR] window makes at most 2.5
    new sprites a frame on the copies A and B (8 before). PSPRECOMP_MENU_ANCHOR_OLD=1 PSPRECOMP_NETBADGE_PULSE_OLD=1 PSPRECOMP_LOCKIND_STEPS_OLD=1 fail it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    press = 'A:12:20:3000;A:15:80:3000;A:18:10:3000;C:12:80:3000;C:15:20:3000;C:18:40:3000;B:12:40:3000;B:15:10:3000'
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '30', '--slot', str(lock[0]), '--out', out, '--press', press,
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTROLLBACK=1'] + list(a.env_extra)),
           '--env-b', 'PSPRECOMP_TAGTEAM_CARDICON=57', '--env-c', 'PSPRECOMP_TAGTEAM_CARDICON=245']   # each player another icon
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)' % r.returncode)
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        rates = [float(m.group(1)) for l in lines for m in [re.search(r'\[MENUSPR\] hud:battle 600 frames: \d+ new sprites \(([\d.]+) a frame', l)] if m]
        oh = [m for l in lines for m in [re.search(r"\[OHBAR\] \w+ badge \d+ icon (\d+) name '(.*)' char (.+)", l)] if m]; nm = {m.group(3): m.group(2) for m in oh}
        ic = {m.group(2): int(m.group(1)) for m in oh}; want = {'B': 57, 'C': 245}
        v.check(bool(ic) and all(n > 0 and n == want.get(w, n) for w, n in ic.items()), "copy %s: each badge shows its player's friend card icon (%s)" % (side, ic or 'none'))   # (25 Dec, user: "put the players icon from friend card")
        v.check(bool(nm) and all(n and n.upper() != c.upper() for c, n in nm.items()), "copy %s: the bars over the players' fighters show the players' names (%s)" % (side, nm or 'no [OHBAR] name line'))   # (25 Dec, user: "use player names online")
        blink = [m.group(2) for m in oh if re.fullmatch(r'PLAYER \d+', m.group(2))]
        v.check(not blink, 'copy %s: no name blinks to its seat number (%d times)' % (side, len(blink)))
        v.check(bool(rates) and rates[-1] <= 2.5, 'copy %s: the battle HUD makes few new GPU sprites a frame (%s)' % (side, rates[-3:] or 'no [MENUSPR] line'))
    return v.ok, v.lines


def check_mp_room_host_leave(a, out):
    """20 Dec (user: two players shown as HOST; the RP6 made a room by mistake, left it and joined another): a room closed after its Mode Select was done kept
    this machine's room-host flag, so it said "host" in its beacon as a member of the next room. (1) Copy A makes a room, picks Free-for-all, closes the room
    and searches for one: it logs "room host off" once it searches. PSPRECOMP_TAGTEAM_ROOMHOSTLEAVE_OLD=1 fails it. (2) 21 Dec (user: the FFA showed retail's
    Party Select): a room that starts stops its matching too, and the host must keep the flag: three copies, A hosts an FFA to the fight; A never logs
    "room host off" and places the members without Party Select ([OWNPARTY]). PSPRECOMP_TAGTEAM_ROOMHOSTSTART_OLD=1 fails (2)."""
    v = Verdict()
    for case, extra in (('leave', ['--n', '2', '--leave-room']), ('start', ['--n', '3', '--battle', '--secs', '15'])):   # (start: 3 copies, as the user's room; with 2 the host's party flag came early enough)
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, case)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa',
               '--slot', str(lock[0]), '--out', o, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))] + extra
        r = subprocess.run(cmd, capture_output=True, text=True)
        lock[1].close()
        lines = log_lines(os.path.join(o, 'run_A.log')) if os.path.exists(os.path.join(o, 'run_A.log')) else []
        if case == 'leave':
            v.check(r.returncode == 0, 'A made, then closed its room and searched (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stdout[-300:].replace('\n', ' | ')))
            st = next((i for i, l in enumerate(lines) if re.search(r'matching \d+ stopped', l)), None)
            v.check(st is not None and any('room host off' in l for l in lines[st:]), 'copy A: the room-host flag goes once it searches for another room')
        else:
            v.check(r.returncode == 0, 'A hosted an FFA to the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stdout[-300:].replace('\n', ' | ')))
            v.check(any('free-for-all: setup screen ready' in l for l in lines), 'copy A: the FFA setup screen came up')
            v.check(not any('room host off' in l for l in lines), 'copy A: kept the room-host flag through the start')
            v.check(any('[OWNPARTY] 3 members placed' in l for l in lines), 'copy A: placed the members without Party Select (no manual picks)')
    return v.ok, v.lines


def check_mp_link_lost_dialog(a, out):
    """20 Dec (user, RP6 + desktop): three copies in a room, the host on the Battle Lobby, member C drops: A and B showed retail's "A member has disconnected. Cancelling Tag Team Battle
    and closing room..." forever. The net layer had closed everything; the dialog (the menu overlay's dialog widget) waits for an OK press and draws no button. The port confirms it after
    2.5 s of the closed link ("[LINKDLG] ... confirmed"), and the app (state 37 = the setup screen) goes on to state 38+ (session stop, back to the start menu) on A and B.
    PSPRECOMP_TAGTEAM_LINKDLG_OLD=1 (--env) fails it (the dialog stays)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '20', '--slot', str(lock[0]), '--out', out, '--kill', r'C:covered by ours \(the Battle Lobby\)',
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TEST_APPTRACE=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)   # (it ends in "the battle never started": C is gone)
    lock[1].close()
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        dlg = next((i for i, l in enumerate(lines) if 'closing room' in l), None)
        v.check(dlg is not None, 'copy %s: retail shows its "A member has disconnected" dialog' % side)
        if dlg is None:
            continue
        v.check(any('[LINKDLG]' in l for l in lines[dlg:]), 'copy %s: the dialog is confirmed for the player' % side)
        v.check(any(re.search(r'\[APPST\] poll \d+ app \w+ P \w+ state (3[89]|4\d) ', l) for l in lines[dlg:]), 'copy %s: the app goes on (state 38+) instead of staying on the dialog' % side)
    return v.ok, v.lines


def check_mp_ffa_cpu_pick(a, out):
    """The host gives the CPUs their fighters and jobs in an online Free-for-all, in Teams with 2 fighters each and in Team 2 vs 2 (28 Dec, user: "the host cannot edit the cpu
    fighters or jobs of cpus": Team N vs N refused every edit, the others had no way to a job below FIGHTERS 3): Triangle on a CPU row opens its panel. Both copies show the picks
    and jobs and bring them to the battle, NETSYNC 0. PSPRECOMP_TAGTEAM_CPUPANEL_OLD=1 (--env) fails it. The three modes run at the same time."""
    v = Verdict()
    here = os.path.dirname(os.path.abspath(__file__)); runs = []
    for mode, extra in (('ffa', ['--cpus', '1']), ('teams', ['--cpus', '1', '--my-team', 'A:0,B:1', '--cpu-teams', '1']), ('team2', ['--my-team', 'A:0,B:1'])):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot'); break
        o = os.path.join(out, mode); os.makedirs(o, exist_ok=True); so = open(os.path.join(o, 'driver.log'), 'w+')
        cmd = [sys.executable, os.path.join(here, 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--battle', '--n', '2', '--tag',
               '--cpu-pick', '--secs', '30', '--slot', str(lock[0]), '--out', o, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))] + extra
        runs.append((mode, o, lock, so, subprocess.Popen(cmd, stdout=so, stderr=subprocess.STDOUT, text=True)))
    for mode, o, lock, so, p in runs:
        rc = p.wait(); lock[1].close(); so.seek(0); txt = so.read(); so.close()
        L = {c: log_lines(os.path.join(o, 'run_%s.log' % c)) for c in 'AB'}
        v.check(rc == 0, '%s: the match started (rc %d)%s' % (mode, rc, '' if rc == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
        for q in (0, 1):
            mine = [l for l in L['A'] if '[CPUEDIT] CPU row 0 slot %d: ' % q in l and '(the host)' in l]
            v.check(any('job kept' in l for l in mine), '%s: the host picked the CPU\'s %s' % (mode, 'TAG-IN' if q else 'MAIN'))
            v.check(any("line-up's, job " in l and 'job kept' not in l for l in mine), '%s: the host set the job of the CPU\'s %s' % (mode, 'TAG-IN' if q else 'MAIN'))
        want = wjob = None
        for c in 'AB':
            plan = [m.groups() for m in (re.search(r'\[CPUPLAN\] players screen CPU rows \(main/tag-in\): (\d+)/(\d+)', l) for l in L[c]) if m]
            want = want or (plan[-1] if plan else None)
            v.check(bool(plan) and plan[-1] == want and (c != 'A' or plan[0] != plan[-1]), '%s copy %s: the players screen shows the picks (%s)' % (mode, c, plan[-1:] or 'none'))
            bat = [m.groups() for m in (re.search(r'\[CPUPLAN\] battle line-up \(seed [0-9A-F]+\): mains (\d+) .*tag-ins (\d+)', l) for l in L[c]) if m]
            v.check(bool(bat) and bat[-1] == want, '%s copy %s: the battle has the picks (%s)' % (mode, c, bat[-1:] or 'none'))
            job = {w: [m.group(1).split('|')[0].split() for m in (re.search(r"\[CPUJOB\] %s CPU fighters' jobs \([^)]*\):(.*)" % w, l) for l in L[c]) if m] for w in ('players screen', 'battle')}
            wjob = wjob or (job['players screen'][-1] if job['players screen'] else None)
            v.check(bool(wjob) and len(wjob) == 2 and all(j and j[-1] == wjob for j in job.values()), '%s copy %s: the screen and the battle have the jobs (char:job, screen %s, battle %s)' % (mode, c, job['players screen'][-1:], job['battle'][-1:]))
            nm = [m for m in (re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L[c]) if m]
            v.check(bool(nm) and int(nm[-1].group(2)) == 0, '%s copy %s: NETSYNC mismatched %s' % (mode, c, nm[-1].group(2) if nm else 'no count'))
    return v.ok, v.lines


def check_sp_eyestuck_detect(a, out):
    """A fighter's eyes that stop blinking log one [EYESTUCK] line naming the layer that failed (framerate.cpp). PSPRECOMP_TEST_EYESTUCK breaks one layer at 20 s of play; a clean fight logs nothing."""
    v = Verdict()
    layers = ('state', 'pattern', 'transfer')
    runs = [fast_run(a, os.path.join(out, k), 'plain', list(a.env_extra) + (['PSPRECOMP_TEST_EYESTUCK=' + k] if k != 'clean' else []), 45, fps=60) for k in layers + ('clean',)]
    for k, lg in zip(layers + ('clean',), fast_wait(runs)):
        L = log_lines(lg)
        got = sorted({m.group(1) for m in (re.search(r'\[EYESTUCK\] .*layer=(\w+)', l) for l in L) if m})
        v.check(bool(L) and got == ([k] if k != 'clean' else []), '%s: layers named: %s' % (k, ', '.join(got) or 'none'))
    return v.ok, v.lines


def check_mp_room_title(a, out):
    """The online room screens (create / search / room) carried retail's "Group Battle" title picture in the tag team menus: ours is drawn over it, "Tag Team Battle" and, once the host
    has picked one, the mode. The plain Group Battle keeps its title. PSPRECOMP_TAGTEAM_ROOMTITLE_OLD=1 (--env) fails it."""
    v = Verdict()
    here = os.path.dirname(os.path.abspath(__file__))
    for case, tool, extra in (('tag', 'mp_menus.py', ['--mode', 'team2', '--stop-at', 'list']), ('plain', 'mp_fast.py', ['--mode', 'plain'])):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, case)
        r = subprocess.run([sys.executable, os.path.join(here, tool), '--work', os.path.abspath(a.work), '--slot', str(lock[0]), '--out', o,
                            '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))] + extra, capture_output=True, text=True)
        lock[1].close()
        logs = {s_: log_lines(p) for s_ in 'AB' for p in [os.path.join(o, 'run_%s.log' % s_)] if os.path.exists(p)}
        got = {s_: [l.split('] ', 1)[1].strip() for l in ls if '[ROOMTITLE] ' in l] for s_, ls in logs.items()}
        v.check(r.returncode == 0 and len(logs) == 2, '%s: the run got there (rc %d)%s' % (case, r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
        if case == 'plain':
            v.check(not any(got.values()), 'plain Group Battle: the title is left alone (%s)' % got)
        else:
            v.check(got.get('A') == ['Tag Team Battle', 'Team 2 vs 2'], 'host: Tag Team Battle, then the mode (%s)' % got.get('A'))
            v.check(got.get('B') == ['Tag Team Battle'], 'joiner: Tag Team Battle (%s)' % got.get('B'))
    return v.ok, v.lines


def check_mp_leave_dialog(a, out):
    """Circle on the online players screen opens our own "Leave the room?" (retail's dialog opened over its Group Battle screen): Circle = stay and the screen still takes input,
    LEAVE stops the session and the setup screen leaves, for the host and for a member. (kill) another player drops while it is open: it closes and the link-lost way out runs.
    PSPRECOMP_TAGTEAM_LEAVEDLG_OLD=1 (--env) fails it."""
    v = Verdict()
    for case, extra in (('host', ['--leave-dlg', 'A']), ('member', ['--leave-dlg', 'B']), ('kill', ['--leave-dlg', 'A', '--kill', r'C:\[LEAVEDLG\] open'])):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, case)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3' if case == 'kill' else '2',
               '--slot', str(lock[0]), '--out', o, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TEST_APPTRACE=1'] + list(a.env_extra))] + extra
        r = subprocess.run(cmd, capture_output=True, text=True)
        lock[1].close()
        side = extra[1]
        lines = log_lines(os.path.join(o, 'run_%s.log' % side))
        at = next((i for i, l in enumerate(lines) if '[LEAVEDLG] open' in l), None)
        v.check(at is not None, '%s: Circle opens our leave dialog (rc %d)%s' % (case, r.returncode, '' if r.returncode == 0 else ': ' + r.stdout[-300:].replace('\n', ' | ')))
        if at is None:
            continue
        if case == 'kill':
            v.check(any('[LEAVEDLG] closed' in l for l in lines[at:]), 'kill: the dialog closes when the room is lost')
        else:
            v.check(any('[LEAVEDLG] stay' in l for l in lines[at:]) and 'input after stay: yes' in r.stderr, '%s: Circle stays, the players screen still takes input' % case)
            v.check(any('[LEAVEDLG] the session is stopped' in l for l in lines[at:]), '%s: LEAVE stops the session' % case)
        v.check(any(re.search(r'\[APPST\] poll \d+ app \w+ P \w+ state (3[89]|4\d) ', l) for l in lines[at:]), '%s: the setup screen leaves (state 38+)' % case)
        v.check(not any('the old Group Battle menu ran' in l for l in lines[at:]), '%s: no frame of the old Group Battle menu' % case)
    return v.ok, v.lines


def check_mp_ffa_rematch_lone(a, out):
    """An online FFA rematch where a player who is alone in his (hidden) retail party loses last: retail booked a win on his copy only, so it went on to a "Round 2" page and the others
    waited for it in the setup for ever. Three humans + a CPU, the host at 1 HP long before the others: every copy comes back to the players screen without a Party Select and plays again. PSPRECOMP_TAGTEAM_FINBOOK_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TTNET_LOWHP=0:300,1:2400,2:2400', 'PSPRECOMP_TTNET_LOWHP_HP=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--cpus', '1',
           '--rematch', '1', '--secs', '10', '--round-secs', '420', '--strength', '9', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'every copy came back and the second match started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-200:].replace('\n', ' | ')))
    logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) for c in 'ABC'}
    v.check(any('[FINWIN]' in l and 'winner record' in l for L in logs.values() for l in L), 'the case was met (a copy booked the round for the wrong side)')
    for c, L in logs.items():
        back = next((i for i, l in enumerate(L) if 'back from the battle' in l), None)
        v.check(back is not None and not any('[PARTYSEL] up' in l for l in L[back:]), 'copy %s: back on the players screen, no Party Select' % c)
    t = {c: re.findall(r'setup exchange done in \d+ frame\(s\): party table crc (\w+)', '\n'.join(L)) for c, L in logs.items()}
    v.check(len(t['A']) == 2 and t['A'] == t['B'] == t['C'], 'both matches: the same party table on every copy (%s)' % t)
    return v.ok, v.lines


def check_mp_banter_host(a, out):
    """20 Dec (user: "add a host setting in the battle lobby ... banter intros on/off with default to on. so if the host sets off its short for everyone and if on its long
    for everyone"; a short intro on one save skipped the start fighters' banters while the 3rd player's still played). Every machine sets the save's Movie at Battle Start
    (0x08BCCB46) is read from the HOST before the setup, so the host holds it at its BANTER INTRO for the whole session (a save write gets its own value). Three copies
    (ffa --tag), the host on the user's laptop save (Short), BANTER INTRO left at its default (On): every copy plays the LONG intro (the vs shot after 1 s), the host logs the hold.
    PSPRECOMP_TAGTEAM_BANTERHOST_OLD=1 (--env) fails it (the host's copy plays its own Short)."""
    v = Verdict()
    save = os.environ.get('TT_SHORT_SAVE', os.path.expanduser('~/dissidia/saves/laptop/ms0'))
    if not os.path.isdir(os.path.join(save, 'PSP', 'SAVEDATA')):
        v.check(False, 'the Short-intro save is here (%s)' % save)
        return v.ok, v.lines
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '35', '--slot', str(lock[0]), '--out', out, '--env-k', '0:MP_SAVE=' + save,
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TTROLLBACK=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the free-for-all reached the fight (rc %d)' % r.returncode)
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        vs = next((float(m.group(1)) for l in lines for m in [re.search(r"t=([\d.]+)s the intro's vs shot \(camera", l)] if m), None)
        v.check(vs is not None and vs > 1.0, 'copy %s: the long intro (the vs shot begins at %s s)' % (side, vs))
        v.check(not any('a short intro (the vs shot' in l for l in lines), 'copy %s: not taken for a short intro (the partners keep their banters)' % side)
        if side == 'A':
            v.check(any('[INTROOPT] host:' in l and 'held at Long' in l for l in lines), 'host: Movie at Battle Start held at Long (its BANTER INTRO) for the session')
    return v.ok, v.lines


def check_mp_rb_analog_wobble(a, out):
    """20 Dec (user, Deck: "if I use the keyboard on laptop to move it uses 8-way movement and doesnt lag the deck. but when I use the analog stick ... under 30fps"):
    the stream word's analog heading moved in ~2 degree steps, so a held stick (thumb wobble, the view turn) changed the word nearly every frame and every change on a
    remote player was a misprediction and a re-simulation. The sender keeps the heading until the stick turned PSPRECOMP_TTLOCK_HEADING_HYST (8) degrees.
    Two copies (mp_fast team2, MP_ANGLE_MOVES), rollback, NET_LAG_MS=40, TTLOCK_TEST_WOBBLE=4 (the held stick turns by a different angle in [-4, 4] degrees each frame), 100 s:
    on each copy rollbacks / predicted frames at the 3000-frame stats line < 0.2 (measured 0.07 / 0.11; 0.37 / 0.46 with PSPRECOMP_TTLOCK_HEADING_HYST_OLD=1, which fails it),
    and the analog walk is still applied ([WALK] lines)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    os.makedirs(out, exist_ok=True)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '100', '--slot', str(lock[0]), '--out', out,
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_ANALOG_WALK_LOG=60', 'PSPRECOMP_TTLOCK_TEST_WOBBLE=4', 'PSPRECOMP_NET_LAG_MS=40'] + list(a.env_extra))]   # (the lag: the remote words are predicted, as on Wi-Fi; on loopback they come in time)
    pr = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, MP_ANGLE_MOVES='1'))
    lock[1].close()
    v.check(pr.returncode == 0, 'the two copies reached the fight and stayed in sync (rc %d)' % pr.returncode)
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        v.check(any('[WALK]' in l for l in lines), 'copy %s: the analog walk is applied' % side)
        st = [re.search(r'(\d+) predicted frames, (\d+) rollbacks', l) for l in lines if '[ROLLBACK] running:' in l]
        st = [m for m in st if m]
        if not st:
            v.check(False, 'copy %s: a rollback stats line' % side); continue
        pf, rb = int(st[-1].group(1)), int(st[-1].group(2))
        v.check(pf > 300 and rb < 0.2 * pf, 'copy %s: rollbacks %d of %d predicted frames (< 20 %%)' % (side, rb, pf))
    return v.ok, v.lines


def check_mp_analog_walk(a, out):
    """Online tag-team walking follows the stick's real angle (9 Dec, branch qol-online): two copies (tools/mp_fast.py, team2, MP_ANGLE_MOVES walks at angles that are none of the 8 ways).
    The lock-step carries a quantised analog heading with every input word (tagteam_net.cpp, input.cpp dissidia_input_sync_heading). Asserts: both copies log `[WALK]` lines with a stick
    angle that is not a multiple of 45 degrees (analog walk applied online), the two copies' `[WALK]` lines are identical (same direction on every machine), NETSYNC 0 mismatches.
    PSPRECOMP_TTLOCK_HEADING_OLD=1 (--env): 8-way walking online as before, no analog line: the check fails.
    11 Dec: run in lock-step (PSPRECOMP_TTROLLBACK=0). With rollback (on by default since #222) a frame played on a guessed remote input logs the guess and its
    correction is re-simulated, so the two copies' played-frame [WALK] lines can differ by a mispredicted frame with the game in sync; the line-for-line compare is a
    lock-step property. Analog walking under rollback stays covered by the no-desync asserts here and by the rollback checks."""
    v = Verdict()
    d = os.path.join(out, 'analog')
    os.makedirs(d, exist_ok=True)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--secs', '40', '--slot', str(lock[0]), '--out', d,
           '--env', ' '.join(['PSPRECOMP_ANALOG_WALK_LOG=60', 'PSPRECOMP_TTROLLBACK=0'] + list(a.env_extra))]
    pr = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, MP_ANGLE_MOVES='1'))
    lock[1].close()
    v.check(pr.returncode == 0, 'the two copies reached the fight and stayed in sync (rc %d)' % pr.returncode)
    walks = {}
    for side in 'AB':
        lines = log_lines(os.path.join(d, 'run_%s.log' % side))
        walks[side] = [re.sub(r'walker=\S+ ', '', l) for l in lines if l.startswith('[WALK]')]
        ang = []
        for l in walks[side]:
            m = re.search(r'stick angle (-?[0-9.]+)', l)
            if m and abs(float(m.group(1)) / 45.0 - round(float(m.group(1)) / 45.0)) > 0.05:
                ang.append(float(m.group(1)))
        v.check(len(ang) >= 3, 'copy %s: walking at angles that are none of the 8 ways (%d lines)' % (side, len(ang)))
        bad = [l for l in lines if 'DESYNC' in l or 'the battles differ' in l]
        v.check(not bad, 'copy %s: no desync' % side)
    v.check(walks['A'] == walks['B'], 'both copies walk in the same directions (%d / %d lines)' % (len(walks['A']), len(walks['B'])))
    return v.ok, v.lines


def check_mp_view_settings(a, out):
    """Two copies (tools/mp_fast.py) where only the HOST has "Free camera" and "Full-angle analog movement" off (free camera off: the player behind the v0.1.35 desync
    reports of 6 / 7 Dec). Neither setting may change the simulation. Two fights, side by side:
      * Team 2v2 with CPU partners: no desync, and the host still runs the tag team's per-frame step (both copies spawn the partners).
        PSPRECOMP_CAM_FREE_HOOK_OLD=1 (--env): no camera hooks on the host, so no tag team step there: out of sync at frame 164 (as in the reports), the check fails.
      * the plain 1v1 (our pad link, which sends the whole stick), walking at angles: no desync past lock-step frame 900.
        PSPRECOMP_ONLINE_INPUT_OLD=1 (--env): the host processes the exchanged sticks the PSP way: out of sync within seconds, the check fails."""
    v = Verdict()
    runs = []
    for mode, secs, extra in (('team2', 30, 'PSPRECOMP_TAGTEAM_LOG=1'), ('plain', 45, 'PSPRECOMP_NET_LINK_LOG=1')):
        d = os.path.join(out, mode)
        os.makedirs(d, exist_ok=True)
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--secs', str(secs), '--slot', str(lock[0]), '--out', d,
               '--env', ' '.join([extra] + list(a.env_extra)), '--env-a', 'PSPRECOMP_CAM_FREE=0 PSPRECOMP_ANALOG_FULL=0']
        pr = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, MP_ANGLE_MOVES='1'))
        runs.append((mode, d, lock, pr))
        time.sleep(5)
    for mode, d, lock, pr in runs:
        txt = pr.communicate()[0]
        lock[1].close()
        v.check(pr.returncode == 0, '%s: the two copies reached the fight and stayed in sync (rc %d)%s' % (mode, pr.returncode, '' if pr.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
        logs = {s: log_lines(os.path.join(d, 'run_%s.log' % s)) for s in 'AB'}
        v.check(any('analogue camera disabled' in l for l in logs['A']) and any('original 8-way processing' in l for l in logs['A']), '%s: the host runs with the free camera and full-angle movement off' % mode)
        for side in 'AB':
            bad = [l for l in logs[side] if 'DESYNC' in l or 'the battles differ' in l]
            v.check(not bad, '%s copy %s: no desync%s' % (mode, side, ': ' + bad[0][:200] if bad else ''))
        if mode == 'team2':
            spawns = {s: sum(1 for l in logs[s] if l.startswith('[TAGTEAM] spawn side ')) for s in 'AB'}
            v.check(spawns['A'] > 0 and spawns['A'] == spawns['B'], 'team2: both copies spawn the CPU partners (A %d, B %d)' % (spawns['A'], spawns['B']))
        else:
            for side in 'AB':
                ag = [l for l in logs[side] if re.match(r'\[NETLINK\] frame \d+: \d+ checks agreed', l)]
                v.check(bool(ag), 'plain copy %s: the pad link reached frame 900 in agreement%s' % (side, ': ' + ag[-1][:100] if ag else ''))
    return v.ok, v.lines


def check_mp_ko_decided(a, out):
    """Two copies (tools/mp_fast.py), the first fighter knocked out at 20 s (KOLIST): both must call the battle decided and stand the lock-step down at the knockout, so the finish /
    victory scene (each machine's own) is not compared. Two fights, side by side:
      * 1 vs 1 Duel with both players' "Free camera" off (the v0.1.35 report of 6 Dec, split at frame 923).
        PSPRECOMP_CAM_FREE_HOOK_OLD=1 (--env): no tag team step, the Duel is never decided: out of sync after the knockout, the check fails.
      * Team 2v2 with no partners (the host's CPU fill off): PSPRECOMP_TAGTEAM_LONEKO_OLD=1 (--env): never decided, out of sync after the knockout, the check fails."""
    v = Verdict()
    runs = []
    for name, mode, enva in (('duel', 'duel', ''), ('lone', 'team2', 'MP_FILL=')):
        d = os.path.join(out, name)
        os.makedirs(d, exist_ok=True)
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=slot0:20'] + (['PSPRECOMP_CAM_FREE=0'] if name == 'duel' else []) + list(a.env_extra)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--secs', '40', '--slot', str(lock[0]), '--out', d,
               '--env', ' '.join(env)] + (['--env-a', enva] if enva else [])
        pr = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        runs.append((name, d, lock, pr))
        time.sleep(5)
    for name, d, lock, pr in runs:
        txt = pr.communicate()[0]
        lock[1].close()
        v.check(pr.returncode == 0, '%s: the two copies reached the fight and stayed in sync (rc %d)%s' % (name, pr.returncode, '' if pr.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
        for side in 'AB':
            lines = log_lines(os.path.join(d, 'run_%s.log' % side))
            bad = [l for l in lines if 'DESYNC' in l]
            v.check(not bad, '%s copy %s: no desync%s' % (name, side, ': ' + bad[0][:200] if bad else ''))
            v.check(any('the battle is decided, the lock-step stands down' in l for l in lines), '%s copy %s: the knockout decides the battle, the lock-step stands down' % (name, side))
            if name == 'lone':
                v.check(not any(l.startswith('[TAGTEAM] spawn side ') for l in lines), 'lone copy %s: no partner on the stage (the case under test)' % side)
    return v.ok, v.lines


def check_mp_watch_ko_rollback(a, out):
    """10 Dec: Group Battle with 3 copies (two fighters + one watcher), rollback netcode on, the fighters' fight ended by a knockout at frame 300 while the watcher is slowed
    (tools/mp_fast.py --mode plain --n 3 --forfeit-stall, the issue #194 repro with PSPRECOMP_ROLLBACK=1). The rollback leader used to stream only confirmed frames and send its LEAVE
    at the fight's end at once, so the watcher ran out of frames before the finish and left the whole Group Battle (`[NETLINK] battle ends at frame N: the fighters left the battle`;
    a fighter quitting at the finish was a second bug). Passes when mp_fast exits 0 (the watcher played the fight out), neither fighter log has `battle ends at frame`, and the
    leader logged `[NETLINK] fight over:` with every watcher having the last frames. PSPRECOMP_ROLLBACK_FLUSH_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_NETLINK_TEST_KO=300', 'PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS=60'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--n', '3', '--secs', '5',
           '--forfeit-stall', '40', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='90'))
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast: the watcher played the fight out (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    v.check('no early quit (it played the fight out)' in txt, 'watcher C: no early quit')
    for side in 'AB':
        q = [l for l in log_lines(os.path.join(out, 'run_%s.log' % side)) if 'battle ends at frame' in l]
        v.check(not q, 'fighter %s did not quit at the finish%s' % (side, ': ' + q[0][:200] if q else ''))
    fo = [l for l in log_lines(os.path.join(out, 'run_A.log')) if '[NETLINK] fight over:' in l]
    v.check(any('every watcher has the last frames' in l for l in fo), 'leader A: every watcher got the last frames%s' % (': ' + fo[-1][:200] if fo else ' (no [NETLINK] fight over line)'))
    return v.ok, v.lines


def check_mp_watch_ko_lockstep(a, out):
    """10 Dec: the Group Battle watcher-at-KO fix (leader streams the last frames before its LEAVE) also holds WITHOUT rollback: same repro as mp_watch_ko_rollback (3 copies, KO at
    frame 300, slowed watcher, tools/mp_fast.py --mode plain --n 3 --forfeit-stall) but plain lockstep
    (PSPRECOMP_ROLLBACK=0: rollback is the default for Group Battle, so until 28 Dec this check ran it). Passes when mp_fast exits 0 (`no early quit (it played the fight out)`), neither
    fighter log has `battle ends at frame`, and the leader logged `[NETLINK] fight over:` with every watcher having the last frames. PSPRECOMP_ROLLBACK_FLUSH_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=0', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_NETLINK_TEST_KO=300', 'PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS=60'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--n', '3', '--secs', '5',
           '--forfeit-stall', '40', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='90'))
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast: the watcher played the fight out (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    v.check('no early quit (it played the fight out)' in txt, 'watcher C: no early quit')
    v.check(not any('(rollback)' in l for l in log_lines(os.path.join(out, 'run_A.log'))), 'leader A ran lock step')
    for side in 'AB':
        q = [l for l in log_lines(os.path.join(out, 'run_%s.log' % side)) if 'battle ends at frame' in l]
        v.check(not q, 'fighter %s did not quit at the finish%s' % (side, ': ' + q[0][:200] if q else ''))
    fo = [l for l in log_lines(os.path.join(out, 'run_A.log')) if '[NETLINK] fight over:' in l]
    v.check(any('every watcher has the last frames' in l for l in fo), 'leader A: every watcher got the last frames%s' % (': ' + fo[-1][:200] if fo else ' (no [NETLINK] fight over line)'))
    return v.ok, v.lines


def check_mp_ls_peer_left_ko(a, out):
    """28 Dec (mp_group5v5 2v2: `fight 2/3 stuck in phase KO: QUIT`): lock step, the copy that reached the match-ending KO first sent its LEAVE after its finish and the leader, still
    on the KO frame with the other's pads already here, quit with "the other player left the battle" (its watchers after it). Two copies (tools/mp_fast.py --mode plain, rollback off).
    Run 1: PSPRECOMP_NETLINK_TEST_KO=300, PSPRECOMP_NETLINK_TEST_FIGHTER_LAG=0:100 (the leader 100 ms slower per frame): neither copy logs `battle ends at frame`, the leader logs
    the other's LEAVE with its pads for the frame here, both start the finish. PSPRECOMP_NETLINK_LSLEFT_OLD=1 (--env) makes it fail. Run 2 (a real leave in mid-fight still ends the
    battle): PSPRECOMP_NETLINK_TEST_LEAVE=1:300: the leader's battle ends within 10 frames."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    base = ['PSPRECOMP_ROLLBACK=0', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_CLOUD=0']
    def run(name, env, secs=25):
        o = os.path.join(out, name)
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--n', '2',
                            '--secs', str(secs), '--slot', str(lock[0]), '--out', o, '--env', ' '.join(base + env + list(a.env_extra))], capture_output=True, text=True)
        return r.returncode, {s: log_lines(os.path.join(o, 'run_%s.log' % s)) for s in 'AB'}
    rc, logs = run('ko', ['PSPRECOMP_NETLINK_TEST_KO=300', 'PSPRECOMP_NETLINK_TEST_FIGHTER_LAG=0:100'], secs=60)
    v.check(rc == 0, 'KO run: mp_fast rc %d' % rc)
    for side in 'AB':
        q = [l for l in logs[side] if 'battle ends at frame' in l]
        v.check(not q, 'copy %s did not quit at the other copy\'s finish%s' % (side, ': ' + q[0][:160] if q else ''))
        v.check(any('retail finish start' in l for l in logs[side]), 'copy %s played the match-ending finish' % side)
        v.check(not any('(rollback)' in l for l in logs[side]), 'copy %s ran lock step' % side)
    lv = [l for l in logs['A'] if "the other copy's LEAVE is in" in l]
    v.check(bool(lv) and 'are here' in lv[0], 'slow leader A: the other copy left first, its pads for the frame here (the case under test)%s' % (': ' + lv[0][:160] if lv else ''))
    _, logs = run('leave', ['PSPRECOMP_NETLINK_TEST_LEAVE=1:300'], secs=45)
    v.check(any('test: this copy leaves' in l for l in logs['B']), 'mid-fight leave: B reached frame 300 and left')
    q = [(int(m.group(1)), m.group(2)) for l in logs['A'] for m in [re.search(r'battle ends at frame (\d+): (.*)', l)] if m]
    v.check(bool(q) and 300 <= q[0][0] <= 310 and 'the other player left' in q[0][1], 'mid-fight leave at frame 300: the leader\'s battle ended at once (%s)' % (q[0],) if q else 'mid-fight leave: the leader never ended the battle')
    lock[1].close()
    return v.ok, v.lines


def check_ge_garbage(a, out):
    """12 Dec (FFA rollback splits, docs/rollback-qa.md): a display list slice that ran into data must not write guest memory. The runtime's self-test
    (PSPRECOMP_GE_GARBAGE_SELFTEST=1, runtime/src/psp_ge.cpp) runs a synthetic garbage slice on a private copy of memory: both block TRANSFERs are dropped and
    the list ends at its 3rd unknown command. PSPRECOMP_GE_GARBAGE_DROP_OLD=1 (--env) makes it fail (both transfers written, the list runs on)."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_GE_GARBAGE_SELFTEST=1'] + a.env_extra, 4)])[0])
    st = [l for l in lines if '[GE_GARBAGE_SELFTEST]' in l]
    if not v.check(bool(st), 'the GE garbage self-test ran ([GE_GARBAGE_SELFTEST] line)'):
        return v.ok, v.lines
    l = st[0]
    v.note(l.strip())
    v.check('transfer after 1 unknown command dropped' in l, 'a block transfer after an unknown command is dropped (garbage does not write guest memory)')
    v.check('transfer after 3 dropped' in l, 'the second garbage transfer is dropped')
    v.check('ended at the 3rd unknown command' in l, 'the list ends at its 3rd unknown command')
    v.check(any('[GE_ZEROS_SELFTEST]' in x and 'empty memory no list and a padded sub-list a list' in x for x in lines), 'the walk before a CALL refuses empty memory and accepts a sub-list with some NOPs')
    v.check(any('[GE_ZEROS_SELFTEST]' in x and 'was dropped' in x for x in lines), 'a list that jumped into empty memory is dropped after 16 KB (PSPRECOMP_GE_ZEROS_OLD=1: runs to the command limit)')
    return v.ok, v.lines


def check_ge_stale(a, out):
    """13 Dec (FFA F5, docs/rollback-qa.md): after an undo the display-list buffers hold an older frame's list where no pass rewrote them; a CALL in such a
    line could point into a block a model swap re-laid out ('a list ran into data' after rollbacks in every forced FFA run). rollback.cpp marks those lines
    (g_gstale); psp_ge.cpp runs them (valid older commands) but skips a CALL from one whose target is not a list. The self-test
    (PSPRECOMP_GE_STALE_SELFTEST=1) runs a synthetic list on a private copy of memory, its second line (CALL sub-list, CALL into data) marked: the
    sub-list must run and the data CALL (commands, then a JUMP into data) be skipped; once the line is written again both are called; a list that JUMPs
    onto a stale line holding data must end there. PSPRECOMP_ROLLBACK_GESTALE_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_GE_STALE_SELFTEST=1'] + a.env_extra, 4)])[0])
    st = [l for l in lines if '[GE_STALE_SELFTEST]' in l]
    if not v.check(bool(st), 'the GE stale-line self-test ran ([GE_STALE_SELFTEST] line)'):
        return v.ok, v.lines
    l = st[0]
    v.note(l.strip())
    v.check('stale line 1: sub-list CALL run' in l, 'a stale line still runs (its CALL into a real sub-list is followed, no frame dropped)')
    v.check('garbage CALL skipped' in l, 'a CALL from a stale line into data is skipped')
    v.check('written again: garbage CALL run' in l, 'once the line is written again its CALLs run as before')
    v.check('JUMP onto a stale data line: list ended' in l, 'a list that enters a stale line holding data ends there (its TRANSFER does not run)')
    v.check('re-simulated list, garbage CALL: skipped' in l, 'a state-only re-simulated list skips a CALL into data from an unmarked line (#236; PSPRECOMP_GE_RESIM_WALK_OLD=1 fails it)')
    v.check('live list after a rollback, garbage CALL: skipped' in l, 'a live list after a rollback skips a CALL into data from an unmarked line (#236 part 2; PSPRECOMP_GE_LIVE_WALK_OLD=1 fails it)')
    v.check('CALL into FINISH then data: skipped' in l, 'a CALL into FINISH followed by data is skipped (#229; PSPRECOMP_GE_WALK_FINISH_OLD=1 fails it)')
    return v.ok, v.lines


def check_malloc_threshold(a, out):
    """13 Dec (rollback suite no_memory_growth, docs/rollback-qa.md "Memory steps"): freed big blocks must go back to the system. The NVIDIA driver
    mallocs a fresh 8.5 MB block each time the GE vertex ring is orphaned; with glibc's dynamic mmap threshold those came from a heap arena after the
    first free and were held there (26-33 MB steps, ~14 MB/min). The runtime fixes the threshold at 4 MB (runtime/src/main.cpp). Its self-test
    (PSPRECOMP_MALLOC_SELFTEST=1) frees one 8704 KB block, then two more, and logs what the arenas hold. PSPRECOMP_MALLOC_THRESHOLD_OLD=1 (--env)
    makes it fail (17 MB held)."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_MALLOC_SELFTEST=1'] + a.env_extra, 4)])[0])
    st = [l for l in lines if '[MALLOC_SELFTEST]' in l]
    if not v.check(bool(st), 'the malloc self-test ran ([MALLOC_SELFTEST] line; glibc builds only)'):
        return v.ok, v.lines
    v.note(st[0].strip())
    v.check('given back' in st[0], 'two freed 8.5 MB blocks are given back, not held in a heap arena (fixed mmap threshold)')
    return v.ok, v.lines


def check_debug_threads(a, out):
    """21 Dec (#225 no_memory_growth): every finished debug-socket client kept its thread, so its 8 MB stack, until the game closed; the harness connects per
    command, so test runs grew by ~2 GB of address space and a few MB of memory a minute. 300 connections to a running fight: the address space grows by
    less than 500 MB (300 kept stacks = 2400 MB). PSPRECOMP_DEBUG_THREADS_OLD=1 (--env) makes it fail. Then 200 clients that ask a lot and hang up without reading (29 Dec: a send
    to a closed connection ended the game, exit code 141; the online server's connection too): the game lives. PSPRECOMP_SIGPIPE_OLD=1 makes that part fail."""
    v = Verdict()
    p, log = fast_run(a, os.path.join(out, 'run'), '2v2', a.env_extra, 20)
    port = pid = None; t0 = time.time()
    while time.time() - t0 < 60 and p.poll() is None and not pid:
        time.sleep(1)
        m = re.search(r'\[DEBUG\] Debug socket listening on port (\d+)', '\n'.join(log_lines(log)))
        if not m or not any('[MEMSUM]' in l or '[TAGTEAM]' in l for l in log_lines(log)): continue
        port = int(m.group(1)); mine = {}
        for d in os.listdir('/proc'):
            try:
                if d.isdigit() and ('PSPRECOMP_DEBUG_PORT=%d\0' % port) in open('/proc/%s/environ' % d, errors='replace').read(): mine[int(re.search(r'VmRSS:\s+(\d+)', open('/proc/%s/status' % d).read()).group(1))] = d
            except (OSError, AttributeError): pass
        if mine and max(mine) > 100000: pid = mine[max(mine)]   # (the biggest: the game, not the scripts that started it; on the other machine its program is the dynamic loader, not psprecomp_runtime)
    if v.check(pid, 'the game runs and its debug socket listens (port %s)' % port):
        vm = lambda: int(re.search(r'VmSize:\s+(\d+)', open('/proc/%s/status' % pid).read()).group(1)) // 1024
        a0, n = vm(), 0
        for _ in range(300):
            try:
                with socket.create_connection(('127.0.0.1', port), 5) as s: s.sendall(b'I\n'); n += bool(s.recv(64))
            except OSError: pass
        time.sleep(0.5); a1 = vm()
        v.check(n >= 290, '%d of 300 connections were answered' % n)
        v.check(a1 - a0 < 500, 'the address space did not grow with them (%d -> %d MB)' % (a0, a1))
        for _ in range(200):
            try:
                with socket.create_connection(('127.0.0.1', port), 5) as s: s.sendall(b'I\n' * 2000)
            except OSError: pass
        time.sleep(0.5)
        try:
            with socket.create_connection(('127.0.0.1', port), 5) as s: s.sendall(b'I\n'); alive = bool(s.recv(64))
        except OSError: alive = False
        v.check(alive, '200 clients hung up in the middle of their answers: the game still runs')
    p.wait()
    return v.ok, v.lines


def check_mp_rb_textpool(a, out):
    """11 Dec (Group Battle rollback freeze): the sound windows kept whole pages live, so the text system's objects allocated next to the BGM streamer
    (refcount +2, glyph-node list +488) were not undone while their nodes' pool (free ring 0x08BFCC0C) was: a rollback across an unref (FUN_0887D68C) left a
    node in the list and in the ring, the next free put it in twice, the ring overflowed and FUN_0887DA08 spun for ever. 2 copies via tools/mp_fast.py
    --mode plain with forced rollbacks (PSPRECOMP_ROLLBACK_FORCE=5, FORCE_LIGHT) and PSPRECOMP_TASKPOOL_LOG=1. Passes when mp_fast exits 0, the unrefs ran
    inside re-simulated frames (`[TASKPOOL] unref ... RESIM`), no `[TASKPOOL] DOUBLE free` and no text-object line is foreign (`lines: count ... f/`).
    PSPRECOMP_ROLLBACK_SKEEP_PAGES=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=5', 'PSPRECOMP_ROLLBACK_FORCE_LIGHT=1', 'PSPRECOMP_ROLLBACK_WATCHDOG=1', 'PSPRECOMP_TASKPOOL_LOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--secs', '90',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='90'))
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    resim = 0
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        un = [l for l in ls if '[TASKPOOL] unref obj' in l and ' tracked' in l]
        resim += sum(1 for l in un if ' RESIM' in l)
        dbl = [l for l in ls if '[TASKPOOL] DOUBLE free' in l]
        v.check(not dbl, 'copy %s: no node freed twice%s' % (side, ': ' + dbl[0][:220] if dbl else ''))
        fg = [l for l in un if re.search(r'lines: count \S+ f/', l)]
        v.check(not fg, 'copy %s: the text objects are undone like state (%d of %d tracked unrefs on foreign lines)%s' % (side, len(fg), len(un), ': ' + fg[0][:220] if fg else ''))
    v.check(resim > 0, 'unrefs ran in re-simulated frames (%d): the window was exercised (the first unrefs come at frame ~250-350; 90 s of fight: under\n'
            '--jobs 4 load 45 s tracked only 65 frames)' % resim)
    return v.ok, v.lines

def check_mp_rb_cutin(a, out):
    """10 Dec: with rollback on, a summon-like cut-in (no fighter stepped for a few seconds; PSPRECOMP_TEST_STALL=12:4) must not end the rollback engine's fight
    (`[ROLLBACK] battle over:` mid-fight, tracking restarted). 2 copies via tools/mp_fast.py --mode plain. Passes when mp_fast exits 0, both logs have `no fighter stepped for a while
    (a cut-in?), the fight goes on`, exactly one `[ROLLBACK] the battle proper runs (phase 3) at frame` line per log (the old behaviour restarts tracking: 2-3), and no `battle ends at
    frame`. PSPRECOMP_ROLLBACK_FIGHTON_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_TEST_STALL=12:4'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--secs', '45',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='90'))
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        v.check(any('no fighter stepped for a while (a cut-in?), the fight goes on' in l for l in ls), 'copy %s: the cut-in was recognised (the fight goes on)' % side)
        ph = [l for l in ls if '[ROLLBACK] the battle proper runs (phase 3) at frame' in l]
        v.check(len(ph) == 1, 'copy %s: tracking started once (%d `phase 3` lines)%s' % (side, len(ph), '' if len(ph) == 1 else ': the cut-in restarted it'))
        q = [l for l in ls if 'battle ends at frame' in l]
        v.check(not q, 'copy %s did not quit%s' % (side, ': ' + q[0][:200] if q else ''))
    return v.ok, v.lines


def check_mp_rb_tt_hostexact(a, out):
    """19 Dec (rollback audit, issues #224 / #228 / #233): a tag re-simulation with unchanged pads must start every frame with the host state its first pass had. The
    rollback restores guest RAM exactly but the tag hooks' C++ state only through ttser::all / the schedule journal / lockhold, so a global left out came back with the
    newest pass's value. Two runs (Teams 2v2 and a 3-copy free-for-all) via tools/mp_fast.py with tag rollback on, forced rollbacks on the host with unchanged pads
    (PSPRECOMP_ROLLBACK_FORCE=7 + FORCE_HOSTONLY) and PSPRECOMP_ROLLBACK_STARTDIFF=1 (compares each re-simulated frame's host record with the first pass's): passes when
    both reach the fight, rollbacks ran, no host record differed and no check differed. PSPRECOMP_TTRB_AUDIT19_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1',
           'PSPRECOMP_ROLLBACK_STARTDIFF=1'] + list(a.env_extra)
    for mode, extra in (('team2', []), ('ffa', ['--n', '3'])):
        lock = mp_slot()
        if not lock:
            v.check(False, '%s: no free port slot' % mode)
            continue
        o = os.path.join(out, mode)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--secs', '120',
               '--slot', str(lock[0]), '--out', o, '--env', ' '.join(env)] + extra
        r = subprocess.run(cmd, capture_output=True, text=True)
        lock[1].close()
        txt = r.stdout + r.stderr
        v.check(r.returncode == 0, '%s: mp_fast exit 0 (rc %d)%s' % (mode, r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
        logs = sorted(f for f in os.listdir(o) if re.match(r'run_[A-Z]\.log$', f)) if os.path.isdir(o) else []
        for f in logs:
            ls = log_lines(os.path.join(o, f))
            side = f[4]
            rbs = [int(m.group(1)) for l in ls for m in [re.search(r'(\d+) rollbacks, \d+ frames re-simulated', l)] if m]
            rb = max(rbs) if rbs else 0   # (the stats restart with each rollback session: "first 120 frames" after a KO)
            bad = [l for l in ls if 'host-side bytes at the start of re-simulated frame' in l]
            dif = [l for l in ls if re.search(r'\[ROLLBACK\] check at frame \d+ differs', l)]
            if side == 'A':
                v.check(rb >= 20, '%s copy A: forced rollbacks ran (%d)' % (mode, rb))
            v.check(not bad, '%s copy %s: every re-simulated frame started with its first pass\'s host record%s' % (mode, side, ' (%d differ: %s)' % (len(bad), bad[0][:170]) if bad else ''))
            v.check(not dif, '%s copy %s: no check differed%s' % (mode, side, ': ' + dif[0][:160] if dif else ''))
    return v.ok, v.lines


def check_mp_rb_age_resim(a, out):
    """19 Dec (rollback audit): the battle age (framerate.cpp, the clock lockhold's L hold and the camera arming are timed on) is host state. A 1v1 re-simulated pass runs
    no frame end, so it stayed at the newest live value through a re-simulation: after the record put lockhold's g_hold back, the hold saw one big step and then none.
    Now the rollback's host record carries the age and every re-simulated 1v1 pass advances it. 2 copies via tools/mp_fast.py --mode plain, forced rollbacks with
    unchanged pads (PSPRECOMP_ROLLBACK_FORCE=7) and PSPRECOMP_ROLLBACK_STARTDIFF=1 (compares every re-simulated frame's host record with the first pass's): passes
    when mp_fast exits 0, rollbacks ran and no host record differed on either copy. PSPRECOMP_ROLLBACK_AGE_OLD=1 (--env) makes it fail.
    28 Dec: the clock also restarted at 0 in a cut-in, on another frame on each copy, while re-simulated frames counted on (it failed only when a CPU happened to
    cause a cut-in). PSPRECOMP_TEST_STALL=12:4 makes one in every run; PSPRECOMP_ROLLBACK_AGEHOLD_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ROLLBACK_STARTDIFF=1', 'PSPRECOMP_TEST_STALL=12:4'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--secs', '60',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        rb = [int(m.group(1)) for l in ls for m in [re.search(r'(\d+) rollbacks, \d+ frames re-simulated', l)] if m]
        v.check(bool(rb) and max(rb) >= 20, 'copy %s: forced rollbacks ran (%s)' % (side, max(rb) if rb else 'none'))
        v.check(any('no fighter stepped for a while (a cut-in?)' in l for l in ls), 'copy %s: the cut-in was reached' % side)
        bad = [l for l in ls if 'host-side bytes at the start of re-simulated frame' in l]
        v.check(not bad, 'copy %s: every re-simulated frame started with the host record of its first pass%s' % (side, ' (%d differ: %s)' % (len(bad), bad[0][:160]) if bad else ''))
    return v.ok, v.lines


def check_mp_rb_hold_guess(a, out):
    """12 Dec (1v1 rollback, 30 v 240 fps: the checks differed right after a cut-in, docs/rollback-qa.md): a pass of a held fight (a cut-in, no fighter steps) is a marker
    record and a barrier, never re-simulated, but its frame was delivered like a gameplay frame: on a guessed pad, and with a late word still pending (taken only at the next
    gameplay pass, behind the barrier: "late word for frame 3168 not re-simulated"). Now every played frame is confirmed and a wrong guess re-simulated before such a pass, and
    its frame waits for the real pad. 2 copies via tools/mp_fast.py --mode plain at 90 fps (30 Hz logic: only its gameplay passes deliver), a stall PSPRECOMP_TEST_STALL=12:4
    (the fighters keep stepping, the engine sees a hold, so a wrong pad there splits the copies for sure) and PSPRECOMP_ROLLBACK_MISPREDICT_HOLD=10 (every 10th frame of such
    a pass played on a wrong guess where the pass may guess). Passes when mp_fast exits 0, both logs saw the hold and played its frames on the real pad, no frame was played on a
    wrong guess there, no check differed and checks agreed after the stall. PSPRECOMP_ROLLBACK_HOLD_GUESS_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_TEST_STALL=12:4', 'PSPRECOMP_ROLLBACK_MISPREDICT_HOLD=10', 'PSPRECOMP_ROLLBACK_HOLD_LOGIC_OLD=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--secs', '45',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='90'))
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        hold = [i for i, l in enumerate(ls) if 'no fighter stepped for a while (a cut-in?), the fight goes on' in l]
        v.check(bool(hold), 'copy %s: the hold was recognised' % side)
        real = sum('a pass of a held fight (cut-in) plays this frame on the real pad' in l for l in ls)
        v.check(real > 0, 'copy %s: the hold\'s frames were played on the real pad (%d log lines)' % (side, real))
        bad = [l for l in ls if 'played on a wrong guess (MISPREDICT_HOLD)' in l]
        v.check(not bad, 'copy %s: no frame of the hold played on a guess%s' % (side, ': ' + bad[0][:160] if bad else ''))
        dif = [l for l in ls if re.search(r'\[ROLLBACK\] check at frame \d+ differs', l)]
        v.check(not dif, 'copy %s: no check differed%s' % (side, ': ' + dif[0][:160] if dif else ''))
        after = ls[hold[0]:] if hold else []   # (the last hold can be a wait for a partner that is slower or gone at the end)
        agr = sum(bool(re.search(r'\[NETLINK\] check at frame \d+ agrees', l)) for l in after)
        v.check(agr >= 10, 'copy %s: checks agreed after the hold (%d)' % (side, agr))
    return v.ok, v.lines



def check_mp_rb_summon_mixed(a, out):
    """12 Dec (1v1 rollback at 30 v 240 fps: every summon cut-in split the copies right after it, the 240 fps copy's fighters stepped again one frame sooner, docs/rollback-qa.md
    known failure 00): while the game holds the fight it runs the scene list with its pause filter (2, 2), and 30 Hz logic's drawn-only frames ran those pause-time tasks in full
    (the cut-in root FUN_08A22978) once per displayed frame, so the cut-in ended early. Now a drawn-only frame of a paused battle runs (6, 6) minus the skip list. 2 copies via
    tools/mp_fast.py --mode plain, A at 30 fps, B at 240, test aid PSPRECOMP_NETLINK_TEST_SUMMON=0:600:28 (slot 0 asks for a summon at frame 600 with Asura put in its entry, so
    no save setup is needed) and forced rollbacks (PSPRECOMP_ROLLBACK_FORCE=7: without them the old code split in 1 of 2 suite runs and not in
    this one). Passes when mp_fast exits 0, both copies spent the use and held the fight, both ended the hold at the same frame, no check differed and checks
    agreed after the hold. PSPRECOMP_L30_PAUSEDRAW_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_NETLINK_TEST_SUMMON=0:600:28', 'PSPRECOMP_ROLLBACK_FORCE=7'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--secs', '36',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env), '--env-a', 'MP_FPS=30']
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='240'))
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    ends = {}
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        spent = [l for l in ls if re.search(r'test: summon request of slot 0, frame \d+: bit 0, uses left 0', l)]
        v.check(bool(spent), 'copy %s: the summon was taken (use spent)' % side)
        hold = [i for i, l in enumerate(ls) if 'no fighter stepped for a while (a cut-in?), the fight goes on' in l]
        v.check(bool(hold), 'copy %s: the cut-in held the fight' % side)
        over = [re.search(r'\[ROLLBACK\] frame (\d+): the fighters step again', l) for l in ls]
        over = [int(m.group(1)) for m in over if m]
        ends[side] = over[0] if over else None
        dif = [l for l in ls if re.search(r'\[ROLLBACK\] check at frame \d+ differs', l)]
        v.check(not dif, 'copy %s: no check differed%s' % (side, ': ' + dif[0][:160] if dif else ''))
        use = next((i for i, l in enumerate(ls) if spent and l == spent[0]), 0)
        after = ls[next((i for i in hold if i > use), len(ls)):]   # (from the cut-in's hold: at the end a copy whose partner is slower or gone holds for a few passes again and again)
        agr = sum(bool(re.search(r'\[NETLINK\] check at frame \d+ agrees', l)) for l in after)
        v.check(agr >= 10, 'copy %s: checks agreed after the cut-in (%d)' % (side, agr))
    v.check(ends['A'] is not None and ends['A'] == ends['B'], 'both copies ended the cut-in at the same frame (A %s, B %s)' % (ends['A'], ends['B']))
    return v.ok, v.lines

def check_mp_rb_crystal_stop(a, out):
    """12 Dec (1v1 rollback, 30 v 240 EX Mode fights split, docs/rollback-qa.md known failure 00): rollback.cpp's LiveKeep forced the word 0x09AE9D34 back to the live
    frame's value before every replayed pass, as a per-frame parity word; it is the EX Force sphere manager's +0xD8..+0xDB, and only +0xDB toggles per frame: +0xDA is
    the stop switch the game sets at an EX Burst / KO. So a rollback over a stop or a resume replayed the frames before it with the wrong switch (the sphere motion,
    intake scan and EX Cores skipped or run), the copy's spheres left its first pass, and a sphere was taken a frame apart later. Now only +0xDB is kept.
    2 copies via tools/mp_fast.py --mode plain at 30 fps, forced rollbacks with unchanged pads (PSPRECOMP_ROLLBACK_FORCE=7: 4 frames back every 7), the stop switch
    set / cleared on cue (PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP, 7 ranges at every frame residue mod 7) and PSPRECOMP_ORBDIG=1 ([ORBFIRST]: the spheres, pool
    header, EX Core manager and switches after the live first pass; [ORBSTOOD]: the same after the frame's last pass). Passes when mp_fast exits 0, both copies
    stopped and resumed the spheres 7 times, compared >= 800 frames and every frame's stood state equals its first pass (same pads: a replay must give it
    back), and no check differed. PSPRECOMP_ROLLBACK_PARITY_D8_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    rng = '399-419,450-470,501-521,552-572,603-623,654-674,705-725'
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP=' + rng, 'PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ORBDIG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--secs', '36',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='30'))
    lock[1].close()
    txt = r.stdout + r.stderr
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + txt[-300:].replace('\n', ' | ')))
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        stops = sum('test: sphere manager stopped' in l for l in ls); goes = sum('test: sphere manager running again' in l for l in ls)
        v.check(stops >= 7 and goes >= 7, 'copy %s: the spheres stopped and ran again on cue (%d / %d)' % (side, stops, goes))
        fi, sd = {}, {}
        for l in ls:
            m = re.search(r'\[ORBFIRST\] f(\d+) all (\w+) pos (\w+)', l)
            if m: fi[int(m.group(1))] = (m.group(2), m.group(3))
            m = re.search(r'\[ORBSTOOD\] f(\d+) all (\w+) pos (\w+)', l)
            if m: sd[int(m.group(1))] = (m.group(2), m.group(3))
        # A frame re-simulated with changed pads (a real late word from the peer, not a forced rollback) may differ from
        # its first pass: the input was different. Only frames whose re-simulation had the same pads are compared.
        chg = set()
        for l in ls:
            m = re.search(r'\[ROLLBACK\] REDO frames (\d+)\.\.(\d+) \(pads changed\)', l)
            if m: chg.update(range(int(m.group(1)), int(m.group(2)) + 1))
        c = sorted((set(fi) & set(sd)) - chg); bad = [f for f in c if fi[f] != sd[f]]
        v.check(len(c) >= 800, 'copy %s: frames compared first pass / stood (%d)' % (side, len(c)))
        v.check(not bad, 'copy %s: every stood sphere state equals its first pass%s' % (side, ' (differ at frames %s)' % bad[:8] if bad else ''))
        dif = [l for l in ls if re.search(r'\[ROLLBACK\] check at frame \d+ differs', l)]
        v.check(not dif, 'copy %s: no check differed%s' % (side, ': ' + dif[0][:160] if dif else ''))
    return v.ok, v.lines

def orbx_stood(path):
    """frame -> the [ORBX] words (PSPRECOMP_ORBDIG=2) at the end of the frame's last pass on that copy"""
    st, out = {}, {}
    for l in log_lines(path):
        m = re.match(r'\[ORBX\] f(\d+) (\w)([se])( FULL)?(.*)', l)
        if not m:
            continue
        if m.group(4):
            st = dict(re.findall(r' (\S+?)=([0-9A-F]+)', m.group(5)))
        else:
            for k, _o, n in re.findall(r' (\S+?):([0-9A-F]+)>([0-9A-F]+)', m.group(5)):
                st[k] = n
        if m.group(3) == 'e':
            out[int(m.group(1))] = dict(st)
    return out


def check_mp_rb_orb_resync(a, out):
    """12 Dec (1v1 rollback, fault_corrupt_learn / ex15s: the copies split again 60-300 frames after every 'repaired' resync, on a fighter's EX gauge 30 apart =
    one 3-EX sphere, and once the patched copy hung): the EX Force spheres (CRYSTAL_MANAGER *(0x08ABBDF8): pool header with its free list, bucket lists and scan
    cursors, the sphere array, fighter entries, EX Cores) link each other by pointer, so a resync left their lines whole ('their pointer words differ') and patched
    the rest, and the by-design learning had learned the free slots' leftover words: the copies' spheres stayed apart (or mixed). They are checked structures now
    (rollback.cpp sim_ranges), patched word by word with their pointers into each other, and never learned as by-design (orb_line).
    Runs rollback_suite.py's det_orb_resync (random pads, 30 fps both; B alone stops its spheres over frames 900-1000; a resync asked for at 1100; PSPRECOMP_ORBDIG=2).
    Passes when the suite run passes (copies alive, repaired in time, agree at the end), the copies' sphere lists parted after B's stop (pool header list words:
    live spheres, the case this is about), and from 60 frames after the last resync on both copies agree on the pool header, sphere counts, EX Core manager, the
    sphere RNG and the spheres' positions on every frame both confirmed (>= 300; the fighter entries hold per-copy leftovers and are not compared).
    PSPRECOMP_ROLLBACK_RS_ORBS_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'det_orb_resync', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    run = os.path.join(out, 'det_orb_resync_r0')
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+det_orb_resync r0 (\[.*?\])', txt)
    suite_verdict(v, m, txt)
    last_rs, pos, ox = 0, {}, {}
    shared = re.compile(r'(h[0-9A-F]{2}|st\d|c[0-9A-F]{2}|rng3)$')
    lists = re.compile(r'h(1C|20|4[4-9A-F]|5[0-9A-F]|6[0-9A-F])$')   # the free list and the bucket lists: pointers into the sphere array (live spheres)
    for side in 'AB':
        path = os.path.join(run, 'run_%s.log' % side)
        ls = log_lines(path)
        pos[side] = {}
        for l in ls:
            mm = re.search(r'\[ORBSTOOD\] f(\d+) all \w+ pos (\w+)', l)
            if mm: pos[side][int(mm.group(1))] = mm.group(2)
            mm = re.search(r'resync from the state after frame (\d+): done', l)
            if mm: last_rs = max(last_rs, int(mm.group(1)))
        ox[side] = orbx_stood(path)
        if side == 'B':
            v.check(any('test: sphere manager stopped' in l for l in ls), 'copy B stopped its spheres on cue')
    def differs(f):
        A, B = ox['A'][f], ox['B'][f]
        return [k for k in A if shared.match(k) and A.get(k) != B.get(k)] + (['pos'] if pos['A'].get(f) != pos['B'].get(f) else [])
    both = sorted(f for f in set(ox['A']) & set(ox['B']) if f in pos['A'] and f in pos['B'])
    v.check(any(k for f in both if 900 <= f < 1100 for k in differs(f) if lists.match(k)), "the copies' sphere lists parted after copy B's stop (live spheres)")
    v.check(last_rs >= 1000, 'a resync was done after the stop (last from frame %d)' % last_rs)
    c = [f for f in both if f >= last_rs + 60]
    bad = [f for f in c if differs(f)]
    v.check(len(c) >= 300, 'frames compared after the last resync + 60 (%d)' % len(c))
    v.check(not bad, "the copies' spheres agree after the resync%s" % (' (differ at %d frames, first %d: %s)' % (len(bad), bad[0], differs(bad[0])[:8]) if bad else ''))
    return v.ok, v.lines

def check_mp_rb_hold_lag(a, out):
    """12 Dec (issue #223, 1v1 rollback): a pass of a held fight (a summon / EX Mode cut-in: no fighter steps) was a marker record + barrier delivered on the real
    pad, so the whole cut-in ran in lock step: one frame per one-way trip, ~8 fps at 100 ms one way. Such passes are recorded, predicted and re-simulated like
    gameplay passes now (rollback.cpp hold_as_logic). Runs rollback_suite.py's net_summon_100 (SIMLAG 100,20,0, 30 fps both, random pads, a summon by each side at
    frames 840 / 1590 via PSPRECOMP_NETLINK_TEST_SUMMON). Passes when the suite run passes: both copies held the fight twice (holds_happened) and the fps stayed
    >= 93 % of 30 through the cut-ins, no split, no stall. PSPRECOMP_ROLLBACK_HOLD_LOGIC_OLD=1 (--env) makes it fail (fps min ~8)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'net_summon_100', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+net_summon_100 r0 (\[.*?\])', txt)
    v.check(bool(m) and m.group(1) == 'PASS', 'the suite run passes (%s)' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
    try:
        res = json.load(open(os.path.join(out, 'net_summon_100_r0', 'result.json')))
        ck = {c['name']: c for c in res.get('checks', [])}
        v.check(ck.get('holds_happened', {}).get('ok', False), 'both copies held the fight twice (%s)' % ck.get('holds_happened', {}).get('value'))
        v.check(ck.get('fps', {}).get('ok', False), 'fps through the cut-ins (%s)' % ck.get('fps', {}).get('value'))
    except (OSError, ValueError) as e:
        v.check(False, 'result.json: %s' % e)
    return v.ok, v.lines

def check_mp_rb_orb_billboard(a, out):
    """12 Dec (fault_corrupt_300: 4 of 8 runs hung or drew GE garbage right after a resync; none with RS_ORBS_OLD): the EX sphere manager's billboard vertex
    buffer (+0xB4..+0xD3: index +0xC0, the two vertex counts, the two buffers) shares lines with the checked sphere words, and rs_apply patched a checked line's
    differing words whether or not they sat in a range: the index / counts came from the other copy, the vertices stayed this copy's, and the next draw submitted
    a count that did not match its buffer. Those words are kept now (rollback.cpp orb_bb_word). Runs rollback_suite.py's det_orb_resync with
    PSPRECOMP_ROLLBACK_TEST_BBSERVE=1 (the serving copy's snapshot has the billboard index changed (bit 1: 2 / 3 against the player's 0 / 1), so the player always gets a differing billboard word).
    Passes when the suite run passes, the aid ran and the player kept the billboard words. PSPRECOMP_ROLLBACK_RS_ORBBB_OLD=1 (--env) makes it fail
    (patched: RSINV, resync_invariants)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(['PSPRECOMP_ROLLBACK_TEST_BBSERVE=1'] + list(a.env_extra)))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'det_orb_resync', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+det_orb_resync r0 (\[.*?\])', txt)
    suite_verdict(v, m, txt)
    logs = ''
    for s in ('A', 'B'):
        try:
            logs += open(os.path.join(out, 'det_orb_resync_r0', 'run_%s.log' % s), errors='replace').read()
        except OSError:
            pass
    served = len(re.findall(r'\[ROLLBACK\] test: serving frame \d+ with the EX sphere billboard index', logs))
    kept = [int(x) for x in re.findall(r'resync from frame \d+: (\d+) EX sphere billboard buffer words kept', logs)]
    patched = [int(x) for x in re.findall(r'RSINV resync from frame \d+: (\d+) EX sphere billboard buffer words patched', logs)]
    v.check(served >= 1, 'the serving copy changed the billboard index (%d resyncs)' % served)
    v.check(len(kept) >= 1 and not patched, 'the player kept its billboard words (kept %s, patched %s)' % (kept, patched))
    return v.ok, v.lines

def check_mp_rb_ts_start(a, out):
    """12 Dec (RP6 at 60 fps against the host at 30, ping 5 ms: DELAY for most of the fight). The intro plays with 8 frames of input delay, so the faster copy entered
    the fight ~7.9 frames ahead: time sync took the lateness at the depth bound for a long link and never slowed down (comm_battle.cpp pinned: now needs a long trip),
    and the RP6 picked 2 frames of input delay for its own frames arriving 8 late (rb_auto_delay: now leaves out the part that is this copy running behind).
    Runs rollback_suite.py's net_ts_start (no lag, B hitches 330 ms at frame 150, in the intro). Passes when the suite run passes, A starts slowing down by
    frame 270 and is even by 700, and B picks no input delay at the battle proper and adds none. PSPRECOMP_ROLLBACK_TS_PINTRIP_OLD=1 or
    PSPRECOMP_ROLLBACK_DELAY_LEAD_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(list(a.env_extra)))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'net_ts_start', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+net_ts_start r0 (\[.*?\])', txt)
    suite_verdict(v, m, txt)
    try:
        la = open(os.path.join(out, 'net_ts_start_r0', 'run_A.log'), errors='replace').read()
        lb = open(os.path.join(out, 'net_ts_start_r0', 'run_B.log'), errors='replace').read()
    except OSError:
        la = lb = ''
    v.check('test: a 330 ms hitch at frame 150' in lb, 'B hitched at frame 150')
    slow = [int(f) for f in re.findall(r'\[NETLINK\] frame (\d+): time sync: this copy runs [\d.]+ frames ahead', la)]
    even = [int(f) for f in re.findall(r'\[NETLINK\] frame (\d+): time sync: even', la)]
    s0 = slow[0] if slow else None
    e0 = next((f for f in even if s0 is not None and f >= s0), None)
    v.check(s0 is not None and s0 <= 270, 'A slows down at the battle proper (first at %s)' % s0)
    v.check(e0 is not None and e0 <= 700, 'A is even by frame 700 (at %s)' % e0)
    mp = re.search(r'battle proper at frame \d+: intro input delay \d+ -> (\d+)', lb)
    v.check(bool(mp) and mp.group(1) == '0', 'B picks no input delay at the battle proper (%s)' % (mp.group(1) if mp else 'no line'))
    ups = [(int(f), int(d)) for f, d in re.findall(r'\[NETLINK\] frame (\d+): input delay \d+ -> (\d+)', lb) if int(d) > 0]
    v.check(not ups, 'B adds no input delay afterwards (%s)' % ups[:3])
    return v.ok, v.lines

def check_mp_rb_ts_lead(a, out):
    """12 Dec (RP6 at 60 fps against the host at 30 on Wi-Fi, ping 5 ms: the RP6 showed the DELAY icon for most of the fight). The host started the fight ~7.5 frames
    ahead; the RP6's frames arrived at the depth bound there (7.3-7.6 late), which time sync took for a long link (11 Dec net_mobile pin) and so never slowed down,
    while the RP6 held 2 frames of input delay until a drift put the lateness under the bound ~860 frames later. Pinned now needs a trip that explains the lateness
    (half the ping plus its jitter >= 3 frames; comm_battle.cpp). Runs rollback_suite.py's net_ts_lead (no lag, B hitches 240 ms at frame 300: ~7 frames behind).
    Passes when the suite run passes, A starts slowing down within 90 frames of the hitch and is even again within 400, and B adds no input delay for the lead
    (the delay pick leaves out the part of the lateness that is B running behind on a short link: the time sync takes it off). PSPRECOMP_ROLLBACK_TS_PEAK_OLD=1 (--env)
    makes it fail (the intro lead of the RP6 case, TS_PINTRIP_OLD / DELAY_LEAD_OLD: mp_rb_ts_start). 24 Dec: the slow-down was given up at the end of its budget
    while the lead was still coming down (a few ms short, by the run); PSPRECOMP_ROLLBACK_TS_RENEW_OLD=1: as before (fails by the run: four runs, every one has to pass)."""
    v = Verdict()
    locks = [l for l in (mp_slot() for _ in range(4)) if l]
    if not v.check(len(locks) == 4, 'four free port slots (%d)' % len(locks)):
        return v.ok, v.lines
    ps, txts = [], []
    def start(k):
        env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(locks[k][0]), RBQA_ENV=';'.join(list(a.env_extra)))
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'net_ts_lead', '--repeats', '1', '--jobs', '1', '--out', os.path.join(out, 'run%d' % k)]
        return subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env)
    def too_slow(k):   # the copy ahead gives 3 ms a frame: a PC that draws under 85 % of the 30 fps cannot be caught up with (28 Dec: 18 fps next to two other runs)
        try:
            j = json.load(open(os.path.join(out, 'run%d' % k, 'net_ts_lead_r0', 'result.json')))
            return min((j.get('metrics') or j.get('M') or j)['fps_median'].values()) < 25.5
        except (OSError, ValueError, KeyError, AttributeError):
            return False
    for k in range(4):
        ps.append(start(k))
        if len(ps) == 2:   # two matches at a time: eight game copies next to other checks overfill a 6 GB card (DrawSync timeouts)
            txts += [p.communicate()[0] for p in ps]; ps = []
    for k in range(4):
        if too_slow(k):
            v.note('run %d: the PC was too slow for this match (under 25.5 of 30 fps): played again, alone' % k)
            txts[k] = start(k).communicate()[0]
    for lock in locks: lock[1].close()
    for k, txt in enumerate(txts):
        m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+net_ts_lead r0 (\[.*?\])', txt)
        suite_verdict(v, m, txt)
        try:
            la = open(os.path.join(out, 'run%d' % k, 'net_ts_lead_r0', 'run_A.log'), errors='replace').read()
            lb = open(os.path.join(out, 'run%d' % k, 'net_ts_lead_r0', 'run_B.log'), errors='replace').read()
        except OSError:
            la = lb = ''
        v.check('test: a 240 ms hitch at frame 300' in lb, 'run %d: B hitched at frame 300' % k)
        slow = [int(f) for f in re.findall(r'\[NETLINK\] frame (\d+): time sync: this copy runs [\d.]+ frames ahead', la)]
        even = [int(f) for f in re.findall(r'\[NETLINK\] frame (\d+): time sync: even', la)]
        before = [f for f in slow if f < 300]   # already slowing down when the hitch came: no second line then
        s0 = 300 if before and not any(before[-1] <= f < 300 for f in even) else next((f for f in slow if f >= 300), None)
        e0 = next((f for f in even if s0 is not None and f >= s0), None)
        v.check(s0 is not None and s0 <= 390, 'run %d: A slows down within 90 frames of the hitch (first at %s)' % (k, s0))
        v.check(e0 is not None and e0 <= 700, 'run %d: A is even again within 400 frames (at %s)' % (k, e0))
        ups = [(int(f), int(d)) for f, d in re.findall(r'\[NETLINK\] frame (\d+): input delay \d+ -> (\d+)', lb) if int(f) >= 300 and int(d) > 0]
        v.check(not ups, 'run %d: B adds no input delay for running behind (%s)' % (k, ups[:3]))
    return v.ok, v.lines


def check_mp_rb_hpb_frame(a, out):
    """12 Dec (FFA forced rollback ffa2 r0: split at frame 4590, fighter0.assist_bar 7000 / 8500): the phantom-step guard (tagteam.cpp hpstep, 26 Nov) skips a slot
    fighter's HP step that comes within 20 frames of another attacker's HP hit on the same victim. Its victim / attacker came back with the frame but its frame stamp
    (g_hpb_frame) did not: in the re-simulation the stamp was the first pass's own later hit, the guard read '0 frames after extraE's hit' and skipped the real HP step
    (the first pass had booked it: 349 damage, the assist gauge drain). Runs rollback_suite.py's ffa_rb_0 with PSPRECOMP_ROLLBACK_FORCE=7 (host only) and
    PSPRECOMP_TTRB_TEST_STAMPS=1 (after each restore, the stamp against the frame counter). Passes when >= 100 restores were logged and no stamp was newer
    than the counter. PSPRECOMP_TTRB_HPBFRAME_OLD=1 (--env) makes it fail.
    13 Dec (forced FFA ffa4 r0: Cloud broken on one copy 25 s after a replay): the break rules' end-of-frame step (an extra's BRV loss in its break given back, its
    last-frame BRV) ran at the game's frame end only, which a re-simulated pass never reaches; the replayed hit kept its loss and the guard's last value went stale.
    The same run also sets PSPRECOMP_TTRB_TEST_BRVLAST=1 (at the end of each rollback, every extra's last-frame BRV against its BRV now) and passes only with >= 1
    rollback checked and none stale. PSPRECOMP_TTRB_RESIM_BREAK_OLD=1 (--env) makes it fail.
    13 Dec (forced FFA ffa12 r4 / ffa13 r3: an EX Force sphere spun 11 frames longer on the copy that rolled back, its anchor came out 1 ulp apart, fighter0
    parted later): [PAUSEALL]'s per-actor clocks (framerate.cpp g_pauseall_seen, which decide what a call-in's pause holds) were not in the rollback save, so a
    rollback left them at the undone frames' times. The same run sets PSPRECOMP_TTRB_TEST_PAUSEALL=1 (after each restore, every actor clock against the restored
    tag clock) and passes only with >= 100 restores checked and no clock newer. PSPRECOMP_ROLLBACK_PAUSEALL_SAVE_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(['PSPRECOMP_ROLLBACK_FORCE=7', 'PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1', 'PSPRECOMP_TTRB_TEST_STAMPS=1', 'PSPRECOMP_TTRB_TEST_BRVLAST=1', 'PSPRECOMP_TTRB_TEST_PAUSEALL=1'] + list(a.env_extra)))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'ffa_rb_0', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+ffa_rb_0 r0 (\[.*?\])', txt)
    v.check(bool(m) and m.group(1) != 'ERROR', 'the suite run ran (%s; no_noop_rollbacks fails under FORCE by design)' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
    logs = ''
    for sd in ('A', 'B'):
        try:
            logs += open(os.path.join(out, 'ffa_rb_0_r0', 'run_%s.log' % sd), errors='replace').read()
        except OSError:
            pass
    n = max([int(x) for x in re.findall(r'\[TTRB\] test: restore (\d+):', logs)] or [0])
    newer = len(re.findall(r'\[TTRB\] test: restore \d+: HP step stamp .*: NEWER', logs))
    v.check(n >= 100, 'restores logged (%d)' % n)
    v.check(newer == 0, 'no restored HP step stamp newer than the frame counter (%d)' % newer)
    rbn = max([int(x) for x in re.findall(r"\[TTRB\] test: rollback (\d+): \d+ extras' last-frame BRV checked", logs)] or [0])
    stale = sum(int(x) for x in re.findall(r"\[TTRB\] test: rollback \d+: \d+ extras' last-frame BRV checked, (\d+) stale", logs))
    v.check(rbn >= 1, "rollbacks with the extras' last-frame BRV checked (%d)" % rbn)
    v.check(stale == 0, "no extra's last-frame BRV stale after a rollback (%d)" % stale)
    pn = max([int(x) for x in re.findall(r'\[TTRB\] test: restore (\d+): \d+ actor clocks', logs)] or [0])
    pbad = len(re.findall(r'\[TTRB\] test: restore \d+: \d+ actor clocks, \d+ newer than the tag clock: NEWER', logs))
    v.check(pn >= 100, 'restores with the [PAUSEALL] actor clocks checked (%d)' % pn)
    v.check(pbad == 0, 'no [PAUSEALL] actor clock newer than the restored tag clock (%d restores with one)' % pbad)
    return v.ok, v.lines

def suite_verdict(v, m, txt):
    """A rollback_suite.py run inside a check of behaviour (m: its result line): only its frame rate limit missed (a loaded PC) is a note, not a failure; the rollback
    suite itself judges that. A stall counts, unless the PC had more work than processors at the end of the run: a game that hangs in a repair is what these checks look for."""
    missed = set(re.findall(r"'(\w+)'", m.group(2))) if m else set()
    slow = bool(m) and m.group(1) == 'FAIL' and bool(missed) and missed <= ({'fps', 'no_stall'} if os.getloadavg()[0] > (os.cpu_count() or 1) else {'fps'})
    v.check(bool(m) and (m.group(1) == 'PASS' or slow), 'the suite run passes (%s)%s' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | '), ': too slow only, the PC was busy' if slow else ''))


def check_mp_rb_fx_block(a, out):
    """12 Dec (det_orb_resync / mp_rb_orb_resync, ~1 run in 6-8: the patched copy hung in the re-simulation in the model layer walk, a particle emitter whose
    pool had been patched with the host's other object at that address): each copy sub-allocates its effects in its own order, and a resync patched effect
    pool lines without pointer words word by word. Handle-heap blocks (effect pool / sound heap) allocated before the fight stay each copy's now, a block
    allocated in the fight is patched only when its header (id, size, flags) is the same on both copies (rollback.cpp rs_apply fx_block). Runs rollback_suite.py's det_orb_resync with PSPRECOMP_ROLLBACK_TEST_FXSERVE=1 (the serving copy's
    snapshot, not its memory, has one word of a line of an effect pool block allocated before the fight changed: the other copy's object in that arena; the
    pool at 0BCFB180 of the hang sat in one such block, id 2, ~390 KB). Passes when the suite run passes, the aid ran and the player left the line its own. PSPRECOMP_ROLLBACK_RS_FXBLOCK_OLD=1 (--env) makes it fail (patched: RSINV,
    resync_invariants)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(['PSPRECOMP_ROLLBACK_TEST_FXSERVE=1'] + list(a.env_extra)))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'det_orb_resync', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+det_orb_resync r0 (\[.*?\])', txt)
    suite_verdict(v, m, txt)
    logs = ''
    for s in ('A', 'B'):
        try:
            logs += open(os.path.join(out, 'det_orb_resync_r0', 'run_%s.log' % s), errors='replace').read()
        except OSError:
            pass
    served = len(re.findall(r"\[ROLLBACK\] test: serving frame \d+ with a word of the setup's effect pool block changed", logs))
    other = [int(x) for x in re.findall(r'handle-heap blocks left whole \(\d+ header lines; blocks: (\d+) allocated before the fight', logs)]
    patched = [int(x) for x in re.findall(r'RSINV resync from frame \d+: (\d+) lines of handle-heap blocks patched', logs)]
    v.check(served >= 1, 'the serving copy changed a word of an effect arena (%d resyncs)' % served)
    sparks = len(re.findall(r'\[ROLLBACK\] test: serving frame \d+ with the live count of the type 6 sparks', logs))
    v.check(sparks >= 1, 'the serving copy changed a live count of the hit sparks (%d resyncs)' % sparks)   # PSPRECOMP_ROLLBACK_RS_SPARK_OLD=1: resync_invariants fails
    trail = [len(re.findall(r'\[ROLLBACK\] test: serving frame \d+ with the motion trail word at \w+ changed to \d+ \(%s\)' % k, logs)) for k in ('resync', 'learning')]
    v.check(all(trail), 'the serving copy changed a motion trail word (%d resyncs, %d learning passes)' % tuple(trail))   # PSPRECOMP_ROLLBACK_RS_TRAIL_OLD=1 / PSPRECOMP_ROLLBACK_LEARN_CHECKED_OLD=1: resync_invariants fails
    v.check(any(x >= 1 for x in other) and not patched, 'the player kept its arena lines (setup blocks %s, patched lines %s)' % (other, patched))
    return v.ok, v.lines

RB_FFA_ENV = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_ROLLBACK_WATCHDOG=1']


def netsync_last(ls):
    """(frames compared, mismatched) of the last `[NETSYNC] so far` line, or (0, 0)."""
    for l in reversed(ls):
        m = re.search(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l)
        if m:
            return int(m.group(1)), int(m.group(2))
    return 0, 0


def check_mp_rb_late_start(a, out):
    """11 Dec (xdev FFA, RP6 as the third human): a slow loader entered the lock-step seconds after the others; it is a spectator until it takes stream 2 at
    frame 165, so nobody waited for it and the others stalled in the fight at frame 165 (`still waiting for ...'s input`). Now every copy waits at frame 0
    until every group member has heard it (the start barrier). Three copies via tools/mp_menus.py --mode ffa --battle --n 3 with tag rollback on; the third
    copy enters 8 s late (PSPRECOMP_TEST_TTLOCK_LATE_MS=8000, --env-c). Passes when mp_menus exits 0, copies A and B log `start: every member runs the battle
    after`, no copy logs `still waiting for` at frames 160-200, every copy compared >= 400 frames with 0 mismatched. PSPRECOMP_TTLOCK_STARTBAR_OLD=1 (--env)
    makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3',
           '--secs', '40', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(RB_FFA_ENV + list(a.env_extra)), '--env-c', 'PSPRECOMP_TEST_TTLOCK_LATE_MS=8000']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        if side != 'C':
            v.check(any('[TTLOCK] start: every member runs the battle after' in l for l in ls), 'copy %s waited for the late copy at frame 0 (start barrier)' % side)
        st = [l for l in ls if re.search(r'\[TTLOCK\] frame (1[6-9]\d|200): still waiting for', l)]
        v.check(not st, 'copy %s: no stall in the fight when the late copy takes over stream 2%s' % (side, ': ' + st[0][:160] if st else ''))
        n, mm = netsync_last(ls)
        v.check(n >= 400 and mm == 0, 'copy %s: %d frames compared (>= 400), %d mismatched' % (side, n, mm))
    return v.ok, v.lines


def check_mp_rb_resync_over_load(a, out):
    """11 Dec (xdev 2v2, RP6): a resync asked at frame 4388 was answered after the RP6 had loaded a tag-in (frame 4423); applying it rewound across the load, the new
    fighter came back as an empty slot and the game stopped (libc "something wrong"). A load is not undoable: neither a rollback nor a resync goes back across one
    now. Three copies via tools/mp_menus.py --mode ffa --battle --n 3 with tag rollback on; at frame 800 every member marks a loading barrier and asks for a resync
    from frame 794 (PSPRECOMP_TEST_RB_RESYNC_OVER_LOAD=800). Passes when mp_menus exits 0, each member logs the test line and `resync from the state after frame 794:
    dropped (a file load ran after its frame`, and every copy compared >= 900 frames with 0 mismatched. PSPRECOMP_ROLLBACK_LOADCROSS=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3',
           '--secs', '50', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(RB_FFA_ENV + ['PSPRECOMP_TEST_RB_RESYNC_OVER_LOAD=800'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    members = 0
    for side in 'ABC':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        if any('[ROLLBACK] test: a loading barrier at frame 800' in l for l in ls):
            members += 1
            rs = [l for l in ls if '[ROLLBACK] resync from the state after frame 794:' in l]
            v.check(rs and 'dropped (a file load ran after its frame' in rs[0], 'copy %s: the resync from before the load was dropped%s' % (side, ': ' + rs[0][:200] if rs else ' (no answer logged)'))
        n, mm = netsync_last(ls)
        v.check(n >= 900 and mm == 0, 'copy %s: %d frames compared (>= 900), %d mismatched' % (side, n, mm))
    v.check(members >= 1, 'a member asked for the resync over the load (%d)' % members)
    return v.ok, v.lines


def check_mp_fx_timer(a, out):
    """27 Dec (mp_teams12, `fighter1.blockD00` split 6 times in one match, only while Tidus stood in the slot): the fighter update's effect timer at actor +0xD3C is
    reloaded from the effect LCG, which camera-dependent code draws from too, so it ran out on another frame on a copy with another camera. Two copies (tools/mp_diverge.py
    team2 lan, no scripted KOs, 40 s), a CPU Tidus (charId 19) on side 0; the joiner makes one extra effect draw before each of these calls (PSPRECOMP_TEST_FXLCG_DRAW=1).
    Passes when mp_diverge exits 0 and both copies log the same timer reloads, at least 5. PSPRECOMP_FXTIMER_RNG_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_FILLCHAR=19,0', 'PSPRECOMP_FXTIMER_LOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'lan',
           '--slow', 'a', '--kolist', 'none', '--secs', '40', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_TEST_FXLCG_DRAW=1']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge: no desync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    fx = {}
    for side in 'AB':
        fx[side] = dict((int(m.group(1)), m.group(2)) for m in (re.search(r'\[FXTIMER\] frame (\d+) (\w+ reload \d+)', l) for l in log_lines(os.path.join(out, 'run_%s.log' % side))) if m)
    end = min(max(fx['A'], default=0), max(fx['B'], default=0))   # a copy may be stopped a little earlier than the other
    ra, rb = ({f: t for f, t in fx[s].items() if f <= end} for s in 'AB')
    diff = sorted(f for f in set(ra) | set(rb) if ra.get(f) != rb.get(f))
    v.check(len(ra) >= 5, 'the effect timer was reloaded (%d times on A, %d on B, up to frame %d; >= 5)' % (len(ra), len(rb), end))
    v.check(not diff, 'both copies reloaded it on the same frames with the same values%s' % ('' if not diff else ' (%d differ, first at frame %d: A %s, B %s)' % (len(diff), diff[0], ra.get(diff[0]), rb.get(diff[0]))))
    return v.ok, v.lines


def check_mp_fx_heap(a, out):
    """27 Dec (3v3 across four devices, `emitters` alone split at frame 5205): the effect engine's heap (every playing effect's instance and elements) had 256 KB and was full
    within a minute of a 3v3, on other frames on each copy (local effects differ); the refused effect ended its projectile there only. Two copies (tools/mp_diverge.py team3 lan,
    lock step, Kuja / Yuna magic, 70 s); 160 KB of copy B's heap are taken from the start (PSPRECOMP_TEST_FXHEAP_FILL), as if its local effects were that much bigger. Passes when
    mp_diverge exits 0, projectiles were made and no copy refused an effect. PSPRECOMP_FXHEAP_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_FILLCHAR=27,26', 'PSPRECOMP_MAGI_SPAWNLOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team3', '--net', 'lan',
           '--slow', 'a', '--fps-a', '60', '--fps-b', '30', '--rs-b', '1', '--kolist', 'none', '--secs', '70', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_TEST_FXHEAP_FILL=0x28000']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge: no desync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) for c in 'AB'}
    v.check(any('[FXHEAP] test:' in l for l in logs['B']), "copy B's heap was filled for the test")
    n = sum(1 for l in logs['A'] if re.search(r'MAGISPAWN\] f\d+ id', l))
    v.check(n >= 5, 'projectiles were made (%d, at least 5)' % n)
    for c in 'AB':
        full = [l for l in logs[c] if '[FXHEAP] full' in l]
        v.check(not full, 'copy %s refused no effect (%d%s)' % (c, len(full), ': ' + full[0].strip() if full else ''))
    return v.ok, v.lines


def check_mp_rb_ground_guess(a, out):
    """11 Dec (xdev 2v2, RP6): the side's start spot (where a called-in member appears) is the slot fighter's first steady grounded spot, kept by the tag machinery's
    ground tracker in host variables. On the RP6 that frame was a guessed one a rollback undid; the tracker kept the guessed spot (0.3 m off), so the third member appeared
    elsewhere on that copy and the extras check split at frame 1380. Two copies (tools/mp_diverge.py team2 lan, no scripted KOs, 40 s): the host plays every frame with a
    wrong guess (PSPRECOMP_TTRB_MISPREDICT=1 _ONE=1), no ground sample is taken before lock-step frame 450 and a frame played with such a guess sees the fighter 0.5 m off
    (PSPRECOMP_TEST_TTRB_GROUND_GUESSED=450). Passes when mp_diverge exits 0 and both copies end with the same start spot per side. PSPRECOMP_TTRB_GROUND_OLD=1 (--env)
    makes it fail (the host keeps the shifted spot)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TTRB_MISPREDICT=1', 'PSPRECOMP_TTRB_MISPREDICT_ONE=1', 'PSPRECOMP_TEST_TTRB_GROUND_GUESSED=450'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'lan',
           '--slow', 'a', '--kolist', 'none', '--secs', '40', '--walk', a.walk, '--hands-off', '18',   # (28 Dec: with the pads playing, a fighter was once never still on the ground: no spot on either copy)
           '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge: no desync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    spots = {}
    for side in 'AB':
        last = {}
        for l in log_lines(os.path.join(out, 'run_%s.log' % side)):
            m = re.search(r'\[SPAWNTAB\] side (\d) start spot \(first grounded spot of its slot fighter \w+\): (\(.*\))', l)
            if m:
                last[m.group(1)] = m.group(2)
        spots[side] = last
    ga = [l for l in log_lines(os.path.join(out, 'run_A.log')) if '[TTRB] test: frame' in l]
    v.check(len(ga) > 0, 'host A played frames with a wrong guess (%d logged)' % len(ga))
    for sd in '01':
        sa, sb = spots['A'].get(sd), spots['B'].get(sd)
        v.check(sa is not None and sa == sb, 'side %s start spot the same on both copies: A %s, B %s' % (sd, sa, sb))
    return v.ok, v.lines


def check_mp_ffa_pending_tagin(a, out):
    """11 Dec (rollback QA, mp_diverge ffa lan): online free-for-all ended while a fallen CPU's tag-in was still to come. Two bugs: (1) ffa_keep's online branch counted the
    stage only, so a fallen extra waiting for its CPU / own tag-in did not keep the match going ("decided: 3 team(s) still in"); (2) once that tag-in was queued
    ([TAGTEAM] CALLIN queued: NAME) it was neither a down record nor an extra while its files loaded, so 0.1 s later "one fighter is left standing" ended the match and
    the tag-in never stood. Two copies (tools/mp_diverge.py ffa lan, 2 players + 2 CPUs with tag-ins, rollback on, 110 s), KOLIST extra0:22,extra1:34,slot1:40,extra0:46:
    both CPUs fall, B's slot fighter falls, the first CPU's tag-in falls, while the second CPU's tag-in is still due. That one (in at 54 s) falls at 75 s: one team is left (28 Dec: left to the
    pads the match was only decided when one of them happened to land an HP attack).
    Passes when mp_diverge exits 0 and on both copies every CALLIN queued line is followed by its spawn ([TAGTEAM] spawn side) before [TEAMS] decided, NETSYNC 0 mismatched.
    PSPRECOMP_TAGTEAM_FFA_LATEPEND_OLD=1 (--env) makes it fail (bug 2); PSPRECOMP_TAGTEAM_FFAKEEP_PEND_OLD=1 too (bug 1)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--kolist', 'extra0:22,extra1:34,slot1:40,extra0:46,extra1:75', '--secs', '110', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge: no desync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        queued = None; nq = 0; decided = None
        for l in lines:
            if '[TAGTEAM]' in l and 'CALLIN queued:' in l:
                queued = l; nq += 1
            elif l.startswith('[TAGTEAM] spawn side'):
                queued = None
            elif '[TEAMS] decided:' in l and decided is None:
                decided = l
                break
        v.note('copy %s: %d tag-in(s) queued; %s' % (side, nq, (decided or 'no [TEAMS] decided line')[:120]))
        v.check(nq >= 2, 'copy %s: both CPU tag-ins were queued (%d)' % (side, nq))
        v.check(decided is not None, 'copy %s: the match was decided' % side)
        v.check(queued is None, 'copy %s: no tag-in was still loading when the match was decided%s' % (side, '' if queued is None else ' (' + queued[:100] + ')'))
        v.check(not any(re.search(r'\[TEAMS\] decided: [2-9] team', l) for l in lines), 'copy %s: not decided with 2+ teams still in' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_ffa_out_predicts(a, out):
    """11 Dec (release regression ffa_rb_100: 10/10 FAIL, copy A ~2.8x slower than lock step): in the online free-for-all with rollback, a fighter who falls with no
    tag-in to come is out for good (g_ffa_down) but keeps his KO mark until the match is decided; dissidia_tagteam_rb_unsettled read any KO mark as a tag event in
    flight, so from that KO on no frame was predicted and every frame waited one network trip (~140 ms of logic per frame at SIMLAG 100,20,1, input delay 0).
    Two copies (tools/mp_diverge.py ffa lan, rollback on, SIMLAG 60,10,0), KOLIST slot1:20 (B's fighter falls, no reserve: out for good), 70 s.
    Passes when, on both copies, the [FFA] '... is out; the others fight on' line comes and the rollback engine's predicted-frame count rises by >= 150 after it
    ([ROLLBACK] running: ... N predicted frames), and NETSYNC has 0 mismatches. PSPRECOMP_TTRB_KOMARK_OLD=1 (--env) makes it fail (the count stops at the KO)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=60,10,0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--kolist', 'slot1:20', '--secs', '70', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d (a result is not required: the match may still run at the end)' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        out_at = next((i for i, l in enumerate(lines) if l.startswith('[FFA]') and 'is out; the others fight on' in l), None)
        v.check(out_at is not None, 'copy %s: a fighter went out for good' % side)
        pred = [(i, int(m.group(1))) for i, l in enumerate(lines) for m in [re.search(r'\[ROLLBACK\] running: .*?; (\d+) predicted frames', l)] if m]
        if out_at is not None:
            before = max([p for i, p in pred if i < out_at] + [0]); after = max([p for i, p in pred if i > out_at] + [0])
            v.check(after - before >= 150, 'copy %s: %d frames predicted after the out-for-good KO (%d before, %d at the end; >= 150)' % (side, after - before, before, after))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_ffaout_predicts(a, out):
    """21 Dec (user, Deck: logic 12.8 -> 37 ms through a full FFA; all 3 machines stopped predicting at 95 s for the rest of the match): a slot fighter who is out for good
    stays in his slot at HP 0, and dissidia_tagteam_rb_finish_near read that as "the finish may start" (reason finish-near). mp_ffa_out_predicts misses it when the fallen
    has a reserve. Two copies (mp_diverge ffa lan, SIMLAG 60,10,0), KOLIST slot1:12,slot1:50 with KOLIST_HP1=2 (the next real hit KOs him, HP 0 or less; KOLIST's own KO leaves HP 1 and does not show the bug), 170 s (two counts after the fall, on a busy machine too). Passes when both copies predict >= 300
    more frames from the first count after his body left the stage, no finish starts on a guess, NETSYNC 0. PSPRECOMP_TTRB_FINISH_FFAOUT_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=60,10,0', 'PSPRECOMP_TAGTEAM_KOLIST_HP1=2'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--kolist', 'slot1:12,slot1:50', '--secs', '170', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d (a result is not required: the match may still run at the end)' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        gone = next((i for i, l in enumerate(lines) if l.startswith('[FFA]') and 'is out; the others fight on' in l), None)
        if v.check(gone is not None, 'copy %s: a slot fighter is out for good' % side):
            pred = [int(m.group(1)) for l in lines[gone:] for m in [re.search(r'\[ROLLBACK\] running: .*?; (\d+) predicted frames', l)] if m]
            v.check(len(pred) >= 2 and pred[-1] - pred[0] >= 300, 'copy %s: still predicts after it (counts %s)' % (side, pred))
        bad = [l for l in lines if 'the match-ending finish starts in a pass with guessed words' in l]
        v.check(not bad, 'copy %s: no finish on a guessed frame (%d)' % (side, len(bad)))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_out_lastwords(a, out):
    """21 Dec (ffa_worst split at frame 1502): a fallen player's last pad words (from the frames before his body left the stage) that arrive after he is out must still roll
    back: the "changes no stream the game reads" rule asked whether he is out now, not in the word's frame, so the attack he started on his own copy never happened here.
    Two copies (mp_diverge ffa lan, rollback on, SIMLAG 180,0,0), KOLIST slot1:20 (B's fighter falls, no reserve) while B taps Square all the time, 45 s. Passes when copy A rolled at least one such word back
    ([TTRB] ... from before he went out: rolled back), dropped none, and NETSYNC has 0 mismatches on both. PSPRECOMP_TTRB_OUTNOW_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=180,0,0'] + list(a.env_extra)
    os.makedirs(out, exist_ok=True); scr = os.path.join(os.path.abspath(out), 'mash.txt')   # B taps Square for 50 ms every 150 ms: the guess is mostly "nothing", the real word a press, in the few frames before his body leaves
    with open(scr, 'w') as fh:
        fh.writelines('%d set SQUARE\n%d set -\n' % (t, t + 50) for t in range(10000, 60000, 150))
    for k in range(3):   # (the word must arrive just after he left: up to 3 fights until one does)
        run = os.path.join(out, 'try%d' % k)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', run, '--mode', 'ffa', '--net', 'lan',
               '--slow', 'none', '--fps-b', '60', '--kolist', 'slot1:20', '--secs', '45', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_TEST_SCRIPT=' + scr]
        r = subprocess.run(cmd, capture_output=True, text=True)
        v.note('mp_diverge rc %d (a result is not required: the match may still run at the end)' % r.returncode)
        n = {'rolled back': 0, 'dropped': 0}
        for side in 'AB':
            lines = log_lines(os.path.join(run, 'run_%s.log' % side))
            for k in n:
                n[k] += sum('from before he went out: ' + k in l for l in lines)
            mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
            v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
        if n['rolled back'] or n['dropped']: break
    v.check(n['rolled back'] > 0 and n['dropped'] == 0, "the fallen player's last words were rolled back (%d), none dropped (%d)" % (n['rolled back'], n['dropped']))
    return v.ok, v.lines


def check_mp_rb_lockhold_journal(a, out):
    """13 Dec (ffa16 r3, F4): lockhold.cpp's guest writes (the hold-L core lock writes the lock-cycle selector, handler +28) were a raw memcpy, unseen by the
    rollback write journal: a rollback restored the hold state and the lock cycle but kept the guessed selector, so the copy that guessed "L still down" locked on
    the EX core alone and the fight split. Two copies (tools/mp_fast.py --mode plain, rollback on), PSPRECOMP_LOCKHOLD_TEST_WMARK=1: on each gameplay step lockhold
    rewrites the selector with its own value through its wr() when the journal has not marked that line yet, and counts the writes that left it unmarked. Passes when
    each copy checked 100+ writes and none left its line unmarked. PSPRECOMP_LOCKHOLD_GW_OLD=1 (--env) makes it fail (every write unmarked)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_LOCKHOLD_TEST_WMARK=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--n', '2', '--secs', '25',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'mp_fast rc %d' % r.returncode)
    for side in 'AB':
        ms = [re.search(r'journal: (\d+) writes checked, (\d+) left unmarked', l) for l in log_lines(os.path.join(out, 'run_%s.log' % side))]
        ms = [m for m in ms if m]
        n, bad = (int(ms[-1].group(1)), int(ms[-1].group(2))) if ms else (0, 0)
        v.check(n >= 100, 'copy %s: %d selector writes checked (100+)' % (side, n))
        v.check(bad == 0, 'copy %s: %d of them left the line unmarked by the journal' % (side, bad))
    return v.ok, v.lines


def check_mp_rb_peer_left_ko(a, out):
    """13 Dec (desksoak2 on the desktop: soak_rematch FAIL battle_not_ended_early): in a rollback 1v1 the faster copy reaches the match-ending KO first, plays its
    finish and sends its LEAVE; the slower copy was a few frames short of the KO and quit with "the other player left the battle", so no rematch followed. Two copies
    (tools/mp_fast.py --mode plain, rollback on), PSPRECOMP_NETLINK_TEST_KO=300 ends the fight, PSPRECOMP_NETLINK_TEST_FIGHTER_LAG=0:40 makes copy A (player 0) 40 ms
    slower per frame, so B is ahead at the KO. Passes when neither copy logs `battle ends at frame`, A logged that it plays the other copy's pads up to its own
    finish, and both copies started the retail finish. PSPRECOMP_ROLLBACK_PEERLEFT_PLAY_OLD=1 (--env) makes it fail (A quits at the leave)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NETLINK_TEST_KO=300', 'PSPRECOMP_NETLINK_TEST_FIGHTER_LAG=0:40'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'plain', '--n', '2', '--secs', '25',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'mp_fast rc %d' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        q = [l for l in lines if 'battle ends at frame' in l]
        v.check(not q, 'copy %s did not quit at the other copy\'s finish%s' % (side, ': ' + q[0][:160] if q else ''))
        v.check(any('retail finish start' in l for l in lines), 'copy %s played the match-ending finish' % side)
    v.check(any('this copy plays them up to its own finish' in l for l in log_lines(os.path.join(out, 'run_A.log'))), 'slow copy A: the other copy left first and A played its pads to the KO (the case under test)')
    return v.ok, v.lines


def check_mp_rb_finish_ph4(a, out):
    """11 Dec (ffa_rb_100 r1: NETSYNC split at frame 4885, fighter0 +0x107C): the KO that ends a match puts the battle in phase 4 (finish) in the same pass, and the
    pass after it ends the rollback engine (the net object goes off). The HP-0 lock step ('a slot fighter is at HP 0: lock step with every earlier word real')
    looked at phase 3 only, so the frame(s) between were still guessed and a wrong guess there could never be rolled back. Two copies (mp_diverge.py team2 lan,
    rollback on, SIMLAG 60,10,0), KOLIST slot0:20,slot0:32 with KOLIST_HP1 (the second leaves HP 1; TEST_HEAL keeps the CPU partner alive who lands the last hit, 29 Dec: he fell early, no hit for 240 s:
    the next real hit ends the match, through the retail chain), PSPRECOMP_TTRB_MISPREDICT=1 + MISPREDICT_KO=1 + MISPREDICT_DEPTH=4:
    every guessable frame with a slot fighter at HP 0 is played with a wrong word and re-simulated 4 frames later. Passes when mp_diverge passes (results
    agree), NETSYNC has 0 mismatches and no frame was guessed between the KO and the end of the rollback engine, on both copies. PSPRECOMP_TTRB_FINISH_PH4_OLD=1 (--env) fails it only when a frame
    happens to fall between phase 4 and the engine's end (docs/rollback-qa.md): it guards the path, not the race."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=60,10,0', 'PSPRECOMP_TTRB_MISPREDICT=1',
           'PSPRECOMP_TTRB_MISPREDICT_KO=1', 'PSPRECOMP_TTRB_MISPREDICT_DEPTH=4', 'PSPRECOMP_TAGTEAM_KOLIST_HP1=1', 'PSPRECOMP_TAGTEAM_TEST_HEAL=2'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'lan',
           '--slow', 'a', '--kolist', 'slot0:20,slot0:32', '--secs', '90', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (results agree, NETSYNC clean)' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        p4 = next((i for i, l in enumerate(lines) if 'battle phase 3 -> 4' in l), None)
        v.check(p4 is not None, 'copy %s: the match-ending KO reached the finish (phase 4)' % side)
        if p4 is not None:   # frames played on a (deliberately wrong) guess from the KO until the rollback engine ends: none may be
            end = next((i for i in range(p4, len(lines)) if 'moved the frame counter from' in lines[i]), len(lines))
            g = [l for l in lines[p4:end] if '[TTRB] test: frame' in l and 'instead of the real word' in l]
            v.check(not g, 'copy %s: %d frames guessed between the KO and the end of the rollback engine (%s)' % (side, len(g), g[0][:90] if g else 'none'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_finish_frame(a, out):
    """28 Dec (mp_rb_finish_ph4: DESYNC on the first frame of the finish, fighter1's position; "the match-ending finish starts in a pass with guessed words"): a KO by a
    fighter whose turn comes before the battle-over test (86 of 165 real last hits) started the match-ending finish in the KO's own frame. The guard against guesses waits
    from the next frame on, so a wrong guess in the KO's frame was never corrected. Two copies (mp_diverge.py team2 lan, rollback on, SIMLAG 60,10,0), KOLIST
    slot0:20,slot0:32 with KOLIST_HP1, TEST_HEAL (the next real hit ends the match), every guess from frame 960 on wrong (PSPRECOMP_TTRB_TEST_GUESS). Passes when the finish was moved
    to the next frame on both copies, none starts in a guessed pass, mp_diverge passes and NETSYNC has 0 mismatches. PSPRECOMP_TTRB_KOFRAME_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=60,10,0', 'PSPRECOMP_TAGTEAM_KOLIST_HP1=1', 'PSPRECOMP_TAGTEAM_TEST_HEAL=2', 'PSPRECOMP_TTRB_TEST_GUESS=960:3000'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'lan',
           '--slow', 'none', '--kolist', 'slot0:20,slot0:32', '--secs', '90', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (results agree, NETSYNC clean)' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        v.check(any('battle phase 3 -> 4' in l for l in lines), 'copy %s: the match-ending KO reached the finish (phase 4)' % side)
        v.check(any('the match-ending KO is in this frame, the finish starts in the next' in l for l in lines), 'copy %s: the finish moved to the frame after the KO (the case under test)' % side)
        v.check(not any('the match-ending finish starts in a pass with guessed words' in l for l in lines), 'copy %s: the finish started with real words only' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_decided_finish(a, out):
    """28 Dec (mp_rotate_teams / mp_rotate_humans: the match never ended, the KO'd fighter went on fighting): "the finish starts in the frame after the KO" (mp_rb_finish_frame)
    looked at a per-frame value that the stood-down lock-step no longer refreshed, so once the match was decided in the KO's own tick, every later frame was "the KO frame".
    A Teams battle of 2 humans (both team A) + 2 CPU rows (B, A): the only fighter of team B is an extra, knocked out at 20 s (KOLIST), so the tick decides the match and
    puts a slot fighter at HP 0 for retail's finish. Passes when both copies start the finish and come back to the players screen. PSPRECOMP_TAGTEAM_DECIDEDHP0_OLD=1
    (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra0:20', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '2',
           '--ffa-teams', '4', '--my-team', 'A:0,B:0', '--cpu-teams', '1,0', '--secs', '5', '--rematch', '1', '--round-secs', '180', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ended and every copy came back to the players screen (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        v.check(any('is left in: retail finish on slot fighter' in l for l in lines), 'copy %s: the last fighter of a team fell and the match was decided (the case under test)' % side)
        v.check(any('battle phase 3 -> 4' in l for l in lines), 'copy %s: the finish started (phase 4)' % side)
        v.check(not any(l.startswith('[NETSYNC] DESYNC') for l in lines), 'copy %s: no desync' % side)
    return v.ok, v.lines


def check_mp_rb_loadresim_tt(a, out):
    """13 Dec (ffa17 r3: battle_clock split at frame 11167, one copy 5 clock steps behind): a rollback taken in the game's loading loop (a mask-2 pass after a
    'not delivered' answer) re-simulated with the loop's pause filter and 'frames flow' byte still in place, so the re-simulated passes stepped nothing. The 1v1
    pad link had the fix (rollback.cpp net_go_flag / scene_filter_play); the tag / FFA provider was left out. Two copies (mp_diverge.py ffa lan, rollback on,
    no KO list, 70 s), copy B stalls 4 s at lock-step frame 600 (test aid PSPRECOMP_TTRB_TEST_STALL, B only) and A's first two guesses from frame 600 on are wrong (PSPRECOMP_TTRB_TEST_GUESS=600:2): A runs out of guesses, waits in its loading loop
    and takes the correction there. Passes when A logged a delivery outside a root pass and the fix's restore line, no re-simulation stepped nothing, mp_diverge
    passes and NETSYNC has 0 mismatches on both copies. PSPRECOMP_ROLLBACK_LOADRESIM_TT_OLD=1 (--env) makes it fail (A's re-simulation steps nothing:
    RESIM STEPPED NOTHING, battle_clock apart)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '70', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TTRB_TEST_GUESS=600:2', '--env-b', 'PSPRECOMP_TTRB_TEST_STALL=600:4000']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('[TTRB] test: stall of' in l for l in lb), 'copy B: the test stall ran')
    v.check(any('outside a root pass' in l for l in la), 'copy A: waited in its loading loop (a net update outside a root pass)')
    fix = [l for l in la if 'the network task\'s \'frames flow\' byte was' in l or 'the scene\'s task filter was' in l]
    v.check(bool(fix), 'copy A: a loading-loop re-simulation ran with the playing filter (%s)' % (fix[0][:100] if fix else 'none'))
    for side, lines in (('A', la), ('B', lb)):
        ns = [l for l in lines if 'RESIM STEPPED NOTHING' in l]
        v.check(not ns, 'copy %s: %d re-simulations stepped nothing (%s)' % (side, len(ns), ns[0][:100] if ns else 'none'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_firstwait(a, out):
    """19 Dec (xdev team2 host + Deck + RP6, rollback on: "DESYNC at frame 2497, battle_clock 2 ticks apart" right after a mid-battle KO finish, the fight itself
    the same on every copy): the first pass after tracking (re)started waited for a word and delivered nothing; with no record yet it became the record of that frame,
    holding the state from before it ran, and the check sent it as the confirmed state. Two copies (mp_diverge.py ffa lan, rollback on, no KO list, 50 s): A restarts
    tracking at frame 600 with a barrier there (test aid PSPRECOMP_ROLLBACK_TEST_RESTART, A only), B stalls 3.5 s at frame 600 (past the 2 s long wait), so A's
    first pass after the restart delivers nothing. Passes when A logged the restart and the fix's "no record" line, and NETSYNC has 0 mismatches on both copies.
    PSPRECOMP_ROLLBACK_FIRSTWAIT_OLD=1 (--env) makes it fail ("a pass moved the frame counter from 600 to 600", DESYNC at frame 601)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0',
           'PSPRECOMP_ROLLBACK_DELAY_AUTO=0'] + list(a.env_extra)   # (28 Dec: on a busy PC the automatic delay had sent B's words for frame 600 before its stall: nothing to wait for)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '50', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_ROLLBACK_TEST_RESTART=600', '--env-b', 'PSPRECOMP_TTRB_TEST_STALL=600:3500']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('[ROLLBACK] test: tracking restarts at frame 600' in l for l in la), 'copy A: tracking restarted at frame 600')
    v.check(any('[TTRB] test: stall of' in l for l in lb), 'copy B: the test stall ran')
    v.check(any('after tracking started delivered no frame: no record' in l for l in la), 'copy A: the first pass after the restart delivered nothing and made no record')
    for side, lines in (('A', la), ('B', lb)):
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def summon_taken(lines):
    """The lock-step frame the TEST_SUMMON request was taken in (the last word: a re-simulation may move it), None = never."""
    return next((int(m.group(1)) for l in reversed(lines) for m in [re.search(r'test: summon of slot \d taken in frame (\d+)', l)] if m), None)


def check_mp_rb_summon_tt(a, out):
    """19 Dec (xdev team3 host 60 + Deck 30 + RP6 60 fps, shared save: DESYNC at frame 3853, battle_clock; the host logged "re-simulation from frame 3763: the
    scene's task filter was 2 / 2 (the game's wait state), run with 1 / 1"): a rollback taken while the fight was held for a summon cut-in re-simulated with the
    playing filter 1 / 1 in place of the hold's own 2 / 2 (the loading-loop fix of mp_rb_loadresim_tt replaced any filter but 1 / 1; only the loop's 0x10 / 0x10 is
    the network task's), so the re-simulated passes stepped the fighters and that copy's clock ran ahead. Two copies (mp_diverge.py ffa lan, rollback on, no KO
    list, 70 s), slot 1 asks for a summon from lock-step frame 560 on, until the game takes it (test aid PSPRECOMP_NETLINK_TEST_SUMMON, both copies), B stalls 4 s 40 frames
    later and A's first two guesses from there on are wrong (PSPRECOMP_TTRB_TEST_GUESS=summon+40:2; the recorded pads need not change there), so A takes the correction in its loading loop, inside the cut-in. Passes when A kept the hold's filter, mp_diverge passes and NETSYNC has 0 mismatches on both copies.
    PSPRECOMP_ROLLBACK_LOADRESIM_HOLD_OLD=1 (--env) makes it fail (battle_clock apart after the cut-in)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NETLINK_TEST_SUMMON=1:560', 'PSPRECOMP_TAGTEAM_TESTSTONE=18,18'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '70', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TTRB_TEST_GUESS=summon+40:2', '--env-b', 'PSPRECOMP_TTRB_TEST_STALL=summon+40:4000']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
    took = [summon_taken(ls) for ls in (la, lb)]
    v.check(took[0] is not None and took[0] == took[1], 'both copies: the summon of slot 1 was taken in the same frame (%s / %s)' % tuple(took))
    v.check(any('[TTRB] test: stall of' in l for l in lb), 'copy B: the test stall ran')
    v.check(any('is the game\'s own (a held fight): kept' in l for l in la), 'copy A: a re-simulation in the cut-in kept the hold\'s filter (the case under test)')
    for side, lines in (('A', la), ('B', lb)):
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_scenewait(a, out):
    """19 Dec (xdev team3 shared save on f09da8d6: DESYNC at frame 3479, battle_clock one step apart; the host re-simulated from 3385 in a summon cut-in and found the
    loading loop's wait value 0x10 / 0x10 in the scene filter, then ran 1 / 1): the wait value is live (the loading loop's), so no fixed replacement is right. A
    re-simulated pass now runs the battle scene list with 0x10 / 0x10 exactly when its original pass did, else with its original pass's filter. Two copies
    (mp_diverge.py ffa lan, rollback on, no KO list, 50 s): in the live pass of lock-step frame 600 the scene list runs with the wait value on both copies (test aid
    PSPRECOMP_ROLLBACK_TEST_SCENEWAIT=600, as the loop leaves it for a frame delivered right after it), and A takes forced rollbacks every 601 frames (from 597:
    across 600, unchanged pads). Passes when both copies logged the aid, A replayed the original filter, mp_diverge passes and NETSYNC has 0 mismatches.
    PSPRECOMP_ROLLBACK_SCENEREC_OLD=1 (--env) makes it fail (A's re-simulated frame 600 steps the fighters: DESYNC)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_ROLLBACK_TEST_SCENEWAIT=600'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '50', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_ROLLBACK_FORCE=601']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
    for side, lines in (('A', la), ('B', lb)):
        v.check(any('loading loop\'s wait value at frame 600' in l for l in lines), 'copy %s: the frame-600 pass ran the scene with the wait value' % side)
    rp = [l for l in la if 'its original pass\'s; the loading loop\'s wait value is live' in l]
    v.check(bool(rp), 'copy A: a re-simulated pass took its original pass\'s filter (%s)' % (rp[0][:110] if rp else 'none'))
    for side, lines in (('A', la), ('B', lb)):
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_loadstep(a, out, fps_a=None):
    """19 Dec (worst set over the relay tag2_relay_bad / ffa_relay_worst and xdev7 3v3: battle_clock 1.85 apart, each split 2-3 frames after "frame N delivered in lock
    step outside a root pass"): a frame the lock-step delivers in the game's loading loop (the root list with mask 2) is simulated there, but the global step /
    slow-motion task FUN_08864DD8 normally runs in that loading pass too, but not after a rollback taken in the loading loop (measured with PSPRECOMP_STEP_LOG): in a
    hit stop that copy missed one advance of the slow-motion time, so its hit stop lasted a frame longer (2.0 - 0.15 apart). Two copies (mp_diverge.py ffa lan,
    rollback on, no KO list, 50 s), a slow motion (step 0.15, time 40) at lock-step frame 590 on both (test aid PSPRECOMP_TTRB_TEST_SLOWMO), B stalls 4 s at frame
    600, A's first two guesses from frame 600 on are wrong (PSPRECOMP_TTRB_TEST_GUESS=600:2: B's late word makes A roll back in its loading loop, which A enters at another
    frame in each run: 602 to 614; one fixed wrong frame often missed it), then A delivers the next frame in its
    loading loop inside the slow motion. Passes when A ran the step task after that pass, mp_diverge passes and NETSYNC has 0
    mismatches. PSPRECOMP_TTRB_LOADSTEP_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_TTRB_TEST_SLOWMO=590:40:0.15'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '50', '--min-frames', '700', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TTRB_TEST_GUESS=600:%d' % (1 if fps_a else 2) + (' PSPRECOMP_STEP_LOG=600:616 PSPRECOMP_TTRB_TEST_STEPDRAWN=1' if fps_a else ''), '--env-b', 'PSPRECOMP_TTRB_TEST_STALL=600:4000'] + (['--fps-a', str(fps_a)] if fps_a else [])
    for attempt in range(3):   # a KO of the CPUs' own just then: its camera's slow motion replaces the test's, the case is not set up
        r = subprocess.run(cmd, capture_output=True, text=True)
        la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
        s0 = next((i for i, l in enumerate(la) if '[TTRB] test: slow motion' in l), None); s1 = next((i for i, l in enumerate(la) if 'delivered in lock step outside a root pass' in l), len(la))
        s1 = min(s1, next((i for i, l in enumerate(la) if '[NETSYNC] so far: frames compared 7' in l), len(la)))   # never delivered there: not the KOs of the rest of the fight
        ko = s0 is not None and any('kill camera' in l or 'finish camera' in l for l in la[s0:s1])   # started, or over: one from just before releases the slow motion
        there = all(any(t in l for l in la) for t in ('delivered in lock step outside a root pass', "the network task's 'frames flow' byte was 0"))   # (how many passes A's loading loop has is up to the drive: one more than its rollbacks is needed)
        if s0 is None or r.returncode or (there and not ko): break
        v.note('run %d: %s%s' % (attempt + 1, 'a KO inside the test slow motion' if ko else 'copy A did not take a rollback and then deliver a frame in its loading loop', ': again' if attempt < 2 else ''))
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    if fps_a:
        v.check(any('[FPS] 30 Hz logic on' in l for l in la), 'copy A: 30 Hz logic on at %d fps' % fps_a)
        st = [(int(m.group(1)), int(m.group(2)), float(m.group(3))) for l in la for m in [re.match(r'\[STEP\] frame (\d+): step task \(root pass (\d), resim 0, gap 0\) slow-motion time ([-\d.]+)', l)] if m]
        rn = [i for i, (f, rp, t) in enumerate(st) if rp == 0]
        adv = rn and rn[0] + 1 < len(st) and st[rn[0] + 1][2] < st[rn[0]][2] - 0.01
        v.check(bool(adv), 'copy A: the slow-motion time advanced across the run-now step call (%s)' % (' -> '.join('%d:%.3f' % (st[i][0], st[i][2]) for i in rn[:1] + [rn[0] + 1] if i < len(st)) if rn else 'no run-now STEP line'))
    for side, lines in (('A', la), ('B', lb)):
        v.check(any('[TTRB] test: slow motion' in l for l in lines), 'copy %s: the test slow motion started' % side)
    v.check(any('[TTRB] test: stall of' in l for l in lb), 'copy B: the test stall ran')
    v.check(any('delivered in lock step outside a root pass' in l for l in la), 'copy A: delivered a frame in its loading loop')
    v.check(any("the network task's 'frames flow' byte was 0" in l for l in la), 'copy A: took a rollback in its loading loop first (the case under test)')
    v.check(any('without its step task call: run now' in l for l in la), 'copy A: the step task ran for that frame')
    for side, lines in (('A', la), ('B', lb)):
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines



def check_mp_rb_loadui(a, out):
    """22 Dec (ffa_worst splits: a summon cut-in over one frame later on one copy, a CPU Kain's EX Burst stage 8103 one frame later): a frame delivered in the game's loading
    loop got no UI update (FUN_088D1598 runs in normal passes only), and some HUD animations decide gameplay (Kain's burst waits for its button icon, a cut-in for its
    banner). mp_rb_loadstep's two copies with PSPRECOMP_ROLLBACK_UILOG=1, which lists every pass whose UI updates are not one per delivered frame: passes when A ran the
    UI update for its loading-loop frame and neither copy lists a pass. PSPRECOMP_TTRB_LOADUI_OLD=1 (--env) makes it fail."""
    b = argparse.Namespace(**vars(a)); b.env_extra = ['PSPRECOMP_ROLLBACK_UILOG=1'] + list(a.env_extra)
    ok, lines = check_mp_rb_loadstep(b, out)
    v = Verdict(); v.ok, v.lines = ok, lines
    la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('without its UI update: run now' in l for l in la), 'copy A: the UI update ran for the frame of its loading loop')
    for side, ls in (('A', la), ('B', lb)):
        odd = [l for l in ls if l.startswith('[UILOG]')]
        v.check(not odd, 'copy %s: one UI update per delivered frame (%s)' % (side, odd[0] if odd else 'no odd pass'))
    return v.ok, v.lines


def check_mp_rb_loadui_order(a, out):
    """26 Dec (3v3 with a phone-like stall: both copies leave a summon cut-in one frame apart, battle_clock one step apart): the UI update that a frame delivered in the
    game's loading loop gets (mp_rb_loadui) ran after the battle scene, a normal pass runs it before. A cut-in that looks at its banner in exactly that frame saw it end
    one frame late. Two copies (mp_diverge.py ffa lan, rollback on, no KO list, 35 s): slot 1 asks for a summon from frame 560 on until the game takes it, B stalls 4 s 3 frames later, so A
    delivers the 11th frame (8 frames ahead at most) in its loading loop: the banner's frame. Up to 4 runs until A did so inside the cut-in. Passes when the UI update ran before the
    scene and NETSYNC has 0 mismatches. PSPRECOMP_TTRB_LOADUI_LATE_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NETLINK_TEST_SUMMON=1:560', 'PSPRECOMP_TAGTEAM_TESTSTONE=18,18',
           'PSPRECOMP_ROLLBACK_DELAY_AUTO=0'] + list(a.env_extra)   # (a busy PC's input delay of 3 frames sends B's words 3 frames further: A got to the 14th frame, not the 11th)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '35', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TTRB_MISPREDICT=summon+6', '--env-b', 'PSPRECOMP_TTRB_TEST_STALL=summon+3:4000']
    for attempt in range(4):
        r = subprocess.run(cmd, capture_output=True, text=True)
        la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
        took = summon_taken(la)
        hit = took is not None and any('frame %d delivered in lock step outside a root pass' % (took + 11) in l for l in la) and any('cut-in over' in l for l in la)
        if hit: break
        v.note('run %d: the 11th frame of the summon (taken in %s) was not delivered in the loading loop of a cut-in%s' % (attempt + 1, took, ': again' if attempt < 3 else ''))
    v.check(hit, 'copy A: delivered the 11th frame of the summon in its loading loop, in the cut-in (the case under test)')
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    v.check(any('without its UI update: run now (before the scene)' in l for l in la), 'copy A: the UI update of that frame ran before the scene')
    end = [next((re.search(r'frame (\d+): the fighters step again', l).group(1) for l in ls if 'the fighters step again' in l), None) for ls in (la, lb)]
    v.check(end[0] is not None and end[0] == end[1], 'both copies left the cut-in at the same frame (%s / %s)' % tuple(end))
    for side, lines in (('A', la), ('B', lb)):
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0, 'copy %s: NETSYNC desyncs %d' % (side, ds))
    return v.ok, v.lines


def check_getenv_hot(a, out):
    """21 Dec (Deck profile, user: dips to 32 fps): debug / test flags read with std::getenv in per-frame code made ~100k getenv calls a second on the game
    thread (PSPRECOMP_XMOD_INTERP_ALL 11.6 M in a 2 minute online fight; getenv walks the whole environment each time). Those sites read once now
    (runtime/env_hot.h ENV_HOT). Two copies (mp_diverge.py ffa lan, rollback forced, 45 s), copy A with tools/getenv_count.c preloaded: passes when no
    getenv call site was called more than 20000 times. PSPRECOMP_ENVONCE_OLD=1 (--env) makes it fail."""
    v = Verdict()
    tools = os.path.dirname(os.path.abspath(__file__))
    so = os.path.join(out, 'getenv_count.so'); os.makedirs(out, exist_ok=True)
    b = subprocess.run(['gcc', '-O2', '-shared', '-fPIC', '-o', so, os.path.join(tools, 'getenv_count.c'), '-ldl'], capture_output=True, text=True)
    v.check(b.returncode == 0, 'tools/getenv_count.c builds (%s)' % (b.stderr.strip()[-200:] or 'ok'))
    if b.returncode != 0:
        return v.ok, v.lines
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_ROLLBACK_FORCE=7'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(tools, 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '45', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'LD_PRELOAD=%s GENV_OUT=%s' % (so, os.path.join(out, 'genv'))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    dumps = [os.path.join(out, f) for f in os.listdir(out) if f.startswith('genv.')]
    top = []
    if dumps:
        best = max(dumps, key=os.path.getsize)
        for l in open(best):
            p = l.split()
            if len(p) >= 2 and p[0].isdigit():
                top.append((int(p[0]), p[1]))
    v.check(bool(top), 'copy A: the getenv counts were written (%d dump files)' % len(dumps))
    hot = [(n, k) for n, k in top if n > 20000]
    v.check(not hot, 'copy A: no getenv call site over 20000 calls (%s)' % (', '.join('%s %d' % (k, n) for n, k in hot[:5]) or 'top: ' + ', '.join('%s %d' % (k, n) for n, k in top[:3])))
    return v.ok, v.lines


def check_mp_rb_loadstep90(a, out):
    """20 Dec (user, Deck at 90 Hz, the laptop tagged in: DESYNC, the Deck's battle_clock one step of 2.0 behind after "frame 5788 delivered in a loading pass
    without its step task call: run now"): mp_rb_loadstep with copy A at 90 fps, so 30 Hz logic is on (every harness copy ran 30 fps before, where it never is).
    The run-now step call took the pacing decision meant for the root pass's own call (drawn: step 0, no slow-motion advance) and the next gameplay pass, in the
    same displayed frame, ran with step 0. Passes as mp_rb_loadstep and when A's slow-motion time (PSPRECOMP_STEP_LOG) advanced across the run-now call. That
    decision is made to be "drawn" for the run-now call (test aid PSPRECOMP_TTRB_TEST_STEPDRAWN; by the clock it was in 2 of 3 runs). One wrong guess only: each takes
    a pass of the loading loop, and A must have one left to deliver in. PSPRECOMP_TTRB_LOADSTEP30_OLD=1 (--env) makes it fail (DESYNC 2-4 frames later)."""
    return check_mp_rb_loadstep(a, out, fps_a=90)


def check_mp_net_slowhost(a, out, rb=True):
    """20 Dec (user: a host under 30 fps should be handled gracefully, the game slowing down as on the PSP, with an icon as for LAG and DELAY). Two copies
    (mp_diverge.py ffa lan, rollback on, 60 s); the host A draws at most 20 frames a second in the battle (test aid PSPRECOMP_TEST_FRAME_FPS=20). Passes when
    NETSYNC is clean, the fast copy B ran its logic at the host's speed (the median [FPS] logic rate of the second half of the battle under 25 Hz, time sync slowing it down instead of
    running ahead into rollbacks) and both copies turned the SLOW icon on. PSPRECOMP_NETSPEED_ICON_OLD=1 (--env) fails it (no icon). 21 Dec (user: a name under the icons):
    the slow host A names itself ("SLOW blame: YOU"), B names another player; PSPRECOMP_NETICON_BLAME_OLD=1 (--env) fails that part (no names).
    mp_net_slowhost_ls: the same in lock step (rollback off), host 24 fps and B 30 fps, the speed read from the SLOW line only ([FPS] logic counts drawn passes there)."""
    v = Verdict()
    env = (['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1'] if rb else ['PSPRECOMP_ROLLBACK=0', 'PSPRECOMP_TTROLLBACK=0', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=0']) + [ 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_FPS_LOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TEST_FRAME_FPS=%d' % (20 if rb else 24)] + ([] if rb else ['--env-b', 'PSPRECOMP_TEST_FRAME_FPS=30'])
    r = subprocess.run(cmd, capture_output=True, text=True)
    la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
    if rb: v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    else:   # (at 24 fps the fight need not end inside mp_diverge's limit, which gives rc 1: only the comparison counts)
        sf = [[int(m.group(1)) for l in ls for m in [re.search(r'\[NETSYNC\] so far: frames compared (\d+), mismatched 0\b', l)] if m] for ls in (la, lb)]
        v.check(all(x and x[-1] > 300 for x in sf) and not any(l.startswith('[NETSYNC] DESYNC') for l in la + lb), 'NETSYNC clean on both copies (frames compared %s)' % [x[-1] if x else 0 for x in sf])
    for side, lines in (('A', la), ('B', lb)):
        on = [l for l in lines if l.startswith('[NETSPEED]') and 'SLOW icon on' in l]
        v.check(bool(on), 'copy %s: SLOW icon on (%s)' % (side, on[0].split(': ', 1)[1] if on else 'never'))
        bl = [l.split('SLOW blame: ', 1)[1].split(' ')[0] for l in lines if l.startswith('[NETSPEED] SLOW blame: ')]
        want_you = side == 'A'
        v.check(bool(bl) and (bl[0] == 'YOU') == want_you,   # (the first name: the battle's; the last 2 s window can be the results screen, the host gone)
                'copy %s: SLOW names %s (%s)' % (side, 'itself' if want_you else 'the host', ' -> '.join(bl) or 'nobody'))
    hz, battle = [], False
    for l in lb:   # with 30 Hz logic the "logic" rate counts drawn passes too: the gameplay rate is on the line after it
        m = re.match(r'\[FPS\] logic ([\d.]+) Hz, .* overlay (\d+);', l); g = re.match(r'\[FPS\] 30 Hz logic: ([\d.]+) gameplay frames', l)
        if m:
            battle = m.group(2) == '1'
            if battle: hz.append(float(m.group(1)))
        elif g and battle and hz: hz[-1] = float(g.group(1))
    hz = hz[len(hz) // 2:]   # (the first windows are the battle intro, before the host's cap: battle_running needs the fighters' updates)
    if rb: v.check(bool(hz) and sorted(hz)[len(hz) // 2] < 25.0, 'copy B: logic at the host speed in the battle (median of %s Hz)' % ', '.join('%.1f' % h for h in hz))   # (median: the last window can be the results screen)
    if rb: v.check(any('time sync' in l and 'slowing down' in l for l in lb), 'copy B: time sync slowed it down')
    return v.ok, v.lines

def check_mp_net_farping(a, out):
    """28 Dec (user, Pixel: "slow" almost all the time): a copy sent at most 16 of its frames before the other player had confirmed the first, half a second, so at a ping of 700 ms the fight
    ran at 21 frames a second on any machine. Two copies (mp_diverge.py ffa lan, rollback on, SIMLAG 350,0,0 from frame 300 on, as the menus give up at such a ping, no KOs, 60 s). Passes when both copies' median speed over the 5 s windows from
    frame 500 on is at least 25 frames a second (fixed 25.6-28.4 over four runs; the opt-outs 18-23), no such window waited over a second for its own input and NETSYNC has 0 mismatches.
    Fail with (--env): PSPRECOMP_TTLOCK_WINDOW16_OLD=1, PSPRECOMP_TTRB_DEPTHWAIT_OLD=1, PSPRECOMP_TTRB_DELAY_PING_OLD=1."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=350,0,0', 'PSPRECOMP_NET_SIMLAG_GATE=' + os.path.abspath(os.path.join(out, 'lag.on'))] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env)]
    with open(os.path.join(out, 'diverge.txt'), 'w') as f:
        r = subprocess.Popen(cmd, stdout=f, stderr=subprocess.STDOUT)
        while r.poll() is None:
            if not os.path.exists(os.path.join(out, 'lag.on')) and any('[NETSYNC] so far' in l for l in log_lines(os.path.join(out, 'run_A.log'))): open(os.path.join(out, 'lag.on'), 'w').close()
            time.sleep(0.5)
    v.note('mp_diverge rc %d' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        w = [(int(m.group(1)), l) for l in lines for m in [re.match(r'\[TTWAIT\] frame (\d+) \(', l)] if m]
        fps = sorted((b[0] - c[0]) / 5.0 for c, b in zip(w, w[1:]) if c[0] >= 500 and b[0] > c[0])
        own = [int(m.group(1)) for f, l in w if f >= 500 for m in [re.search(r'own-input \d+/\d+/(\d+)ms', l)] if m]
        v.check(len(fps) >= 4 and fps[len(fps) // 2] >= 25.0, 'copy %s: median speed of %d windows %.1f frames a second (>= 25)' % (side, len(fps), fps[len(fps) // 2] if fps else 0))
        v.check(max(own or [0]) <= 1000, 'copy %s: at most %d ms of 5 s waiting for its own input (<= 1000)' % (side, max(own or [0])))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_direct_lantell(a, out):
    """28 Dec (mp_direct_lanpref failed on a fast machine): the path came up before one copy had sent its LAN address, which then never went out, and the other copy ignored one that came
    later: that player's path stayed on the router's address. mp_direct_lanpref with that order forced (test aid PSPRECOMP_ADHOC_TEST_TELL_LATE). PSPRECOMP_ADHOC_LANTELL_OLD=1 (--env) fails it."""
    return check_mp_direct_lanpref(a, out, ['--env-a', 'PSPRECOMP_ADHOC_TEST_TELL_LATE=1'])


def check_mp_direct_lanpref(a, out, more=()):
    """21 Dec (plan, Task 13: report the LAN address, not the router's, for players on the same LAN): two players behind one router get introduced with both
    addresses; the first punch to arrive set the direct path, often the one through the router's public address, and it stayed there (notice "Internet").
    Two copies through a local relay (mp_diverge.py --net internet, --same, no KOs, 40 s); each reports this machine's LAN IP as its LAN address (test aid
    PSPRECOMP_ADHOC_TEST_LANIP) while the relay sees 127.0.0.1 (the "router"). Passes when each copy's direct path ends on the LAN IP.
    PSPRECOMP_ADHOC_LANPREF_OLD=1 (--env) fails it (the path stays on the first punch's address)."""
    v = Verdict()
    import socket
    sk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try: sk.connect(('192.0.2.1', 9)); lanip = sk.getsockname()[0]
    finally: sk.close()
    if not v.check(not lanip.startswith('127.'), 'a LAN IP on this machine (%s)' % lanip):
        return v.ok, v.lines
    env = ['PSPRECOMP_CLOUD=0', 'PSPRECOMP_ADHOC_TEST_LANIP=' + lanip] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'internet',
           '--same', '--kolist', 'none', '--secs', '40', '--walk', a.walk, '--env', ' '.join(env), *more]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        path = [m.group(1) for l in lines for m in [re.search(r'direct: path to \S+ (?:is up|moved to its LAN address) \(([\d.]+):\d+\)', l)] if m]
        v.check(bool(path) and path[-1] == lanip, 'copy %s: the direct path ends on the LAN address %s (%s)' % (side, lanip, ' -> '.join(path) or 'no direct path'))
    return v.ok, v.lines

def check_mp_rb_agree(a, out):
    """20 Dec (user, desktop + Deck + RP6 FFA: lag without the delay icon, then a desync at a tag switch): the desktop had rollback for every mode, the Deck and RP6
    1-on-1 only, so one copy ran tag rollback and two ran lock-step (31 frames guessed in 6000) and the copies split at the tag switch. The host now picks the
    battle's netcode and every copy runs it. Two copies (mp_diverge.py ffa lan, 45 s): A has tag rollback on, B has it off (PSPRECOMP_TTROLLBACK=0). Passes when
    both log the same "netcode for this battle" and NETSYNC is clean. PSPRECOMP_TTRB_AGREE_OLD=1 (--env) fails it (no agreement line)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '45', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TTROLLBACK=1', '--env-b', 'PSPRECOMP_TTROLLBACK=0']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    ch = {}
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        c = [re.search(r'netcode for this battle \(the host\'s choice\): ([a-z ]+) \(', l) for l in lines]
        c = [m.group(1) for m in c if m]
        ch[side] = c[-1] if c else None
        v.check(bool(c), 'copy %s: runs the host\'s netcode choice (%s)' % (side, ch[side] or 'no agreement line'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    v.check(ch['A'] is not None and ch['A'] == ch['B'], 'both copies run the same netcode (A %s, B %s)' % (ch['A'], ch['B']))
    return v.ok, v.lines


def check_mp_rb_agree_slow(a, out):
    """20 Dec (10-copy Custom Teams soak t202: "[TTLOCK] host: lock step for this battle (..., a member sent no rollback flag in 6 s)"): the host gave its members 6 s
    to say whether they can roll back, and one copy that loaded slowly turned rollback off for all ten (a phone on mobile data loads as slowly). The host now waits
    for every member (an older build's flagless build id: lock step at once; nothing for 60 s: lock step). Two copies (mp_diverge.py ffa lan, 45 s), rollback on
    on both, B sends its build id 10 s late (PSPRECOMP_TTNET_TEST_TV_DELAY=10): both run rollback and NETSYNC is clean. PSPRECOMP_TTRB_AGREE_WAIT_OLD=1 fails it."""
    # (--ff 0: fast-forward runs until the fight, and 10 real seconds of it are over the 30 s of game time after which retail gives up on the link)
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--ff', '0', '--secs', '45', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_TTNET_TEST_TV_DELAY=10']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        c = [m.group(1) for l in lines for m in [re.search(r"netcode for this battle \(the host's choice\): ([a-z ]+) \(", l)] if m]
        v.check(bool(c) and c[-1] == 'rollback', "copy %s: runs rollback, the host's choice (%s)" % (side, c[-1] if c else 'no agreement line'))
    v.check(any('TV_DELAY' in l for l in log_lines(os.path.join(out, 'run_B.log'))), 'copy B: the test aid held its build id back')
    return v.ok, v.lines


def check_mp_rb_rebuild_slow(a, out):
    """20 Dec (10-copy Custom Teams w212 / t212, desktop: a rebuilt fighter "ready after 9 frames" on one copy and 11 on the others; every later allocation on that copy landed
    0x76B0 lower and the copies split on 'extras' / a fighter's +0x6F0 a few rebuilds later): a rebuild finished at max(REBUILD_MIN, the frame this copy's files came in).
    Now the frame it is due waits on a copy whose files are not in. Two copies (mp_diverge.py team2 lan, rollback on, the default KO list: the mates come in through
    rebuilds), B's files come 20 frames' time late (PSPRECOMP_TAGTEAM_TEST_READY_LAG=20, B only): B logs the wait and NETSYNC is clean on both.
    PSPRECOMP_TTLOCK_REBUILD_HOLD_OLD=1 (--env) fails it (B finishes its rebuilds 12 frames after A)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'lan',
           '--slow', 'none', '--secs', '80', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_TAGTEAM_TEST_READY_LAG=20']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (results agree, NETSYNC clean)' % r.returncode)
    B = log_lines(os.path.join(out, 'run_B.log'))
    holds = [l for l in B if "a rebuilt fighter's files are not in on this copy" in l]
    v.check(bool(holds), 'copy B: a due rebuild waited for its late files (%d frames held)' % len(holds))
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(ds == 0 and bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_xas_hold(a, out):
    """20 Dec (10-copy Custom Teams e223_41: an extra's new assist read garbage on three copies, their heaps had 28 blocks fewer at the next rebuild and the copies split
    on fighter1 +0x6F0): the assist spawn (host-side g_xas entry, file load, allocations) ran in a re-simulated pass whose words were still guessed (frames guessed before
    the xas-due lead began); the late word rolled back across it, the RAM lost the assist while g_xas kept it. Now an assist change runs only in a pass whose words are
    all real (XAS_HOLD, as TAGIN_HOLD). Three copies (mp_soak3.py FFA with tag-ins, copy C lagged), the xas-due lead off (PSPRECOMP_TTRB_XAS_LEAD=0: every assist change
    can fall in a guessed pass, as those frames did). Passes when the soak is clean, a copy held an assist change and no assist was spawned in a pass with guessed words.
    PSPRECOMP_TAGTEAM_XAS_HOLD_OLD=1 (--env) fails it."""
    a2 = argparse.Namespace(**vars(a)); a2.env_extra = list(a.env_extra) + ['PSPRECOMP_TTRB_XAS_LEAD=0']
    ok_, lines = _mp_soak(a2, out, ['--n', '3', '--mode', 'ffa', '--secs', '120', '--seed', '130'], '3-copy FFA soak (assist changes on guesses)')
    v = Verdict(); v.ok, v.lines = ok_, lines
    held = 0
    for side in 'ABC':
        p_ = os.path.join(out, 'run_%s.log' % side); ls = log_lines(p_) if os.path.exists(p_) else []
        held += sum(1 for l in ls if l.startswith('[XAS_HOLD]'))
        bad = [l for l in ls if ('got assist actor' in l and 'in a pass with guessed words' in l) or 'an assist change runs in frame' in l]
        v.check(not bad, 'copy %s: no assist change in a pass with guessed words (%s)' % (side, bad[0].strip()[:110] if bad else 'none'))
    v.check(held > 0 or any('XAS_HOLD_OLD' in e for e in a.env_extra), 'an assist change was held for real words (%d)' % held)
    return v.ok, v.lines


def check_mp_rb_midfin(a, out):
    """20 Dec (forced FFA ffa_rb_0: fffa1 r3 split at 5702, fffa2 r0 at 6361; kof3): a mid-battle KO in a tag battle runs retail's finish (battle phase 4) for its camera
    and slow motion, and the tag KO flow puts the phase back to 3. The rollback engine took phase 4 for the end of the fight ("a pass moved the frame counter from N to
    4294967295", "battle over"), so a guessed word of the KO frame was never re-simulated (fffa2 B: "cannot re-simulate from frame 6359: no undo record") and tracking
    began again from scratch. Two copies (mp_diverge.py ffa lan, rollback on), slot 0 and slot 1 at HP 1 from 15 s (PSPRECOMP_TAGTEAM_KOLIST_HP1=2: the next real hit
    is a natural mid-battle KO). Passes when a copy logged the mid-battle KO, no copy's engine ended before the fight's last finish, and NETSYNC is clean.
    PSPRECOMP_TTRB_MIDFIN_OLD=1 (--env) fails it (the engine ends at the mid-battle finish)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_KOLIST_HP1=2', 'PSPRECOMP_ROLLBACK_LOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'slot0:15,slot1:15', '--secs', '90', '--walk', a.walk, '--env', ' '.join(env)]
    subprocess.run(cmd, capture_output=True, text=True)
    mid_seen = False
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        mid = [i for i, l in enumerate(lines) if '[KOCAM]' in l and 'mid-battle KO of slot' in l]
        back = [i for i, l in enumerate(lines) if 'KO flow done: battle phase 4 (finish) put back to 3' in l]
        mid_seen = mid_seen or bool(mid)
        if mid and back:
            ends = [l for l in lines[mid[0]:back[0] + 1] if re.search(r'a pass moved the frame counter from \d+ to 4294967295', l)]
            v.check(not ends, 'copy %s: the rollback engine runs on through the mid-battle finish (%s)' % (side, ends[0][:90] if ends else 'no end'))
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(ds == 0 and bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    v.check(mid_seen, 'a natural mid-battle KO happened ([KOCAM] mid-battle KO of a slot fighter)')
    return v.ok, v.lines


def check_mp_rb_loadresim_l30(a, out):
    """13 Dec (RP6 vs Pixel FFA F9: the Pixel, 30 Hz logic at 240 fps, "RESIM STEPPED NOTHING: frames 505..512", then 40+ resyncs and heavy lag): a rollback taken
    in the loading loop on a drawn-only displayed frame re-simulated every pass as drawn-only (the scene-list hook turned the playing filter (1, 1) into (4, 4); its
    30 Hz gate had no re-simulation exemption, unlike the global step / slow-motion / UI gates). mp_rb_loadresim_tt stalls B, so the 30 fps copy A waits, where
    30 Hz logic is off. Here A (120 fps) stalls 4 s at lock-step frame 600 (PSPRECOMP_TTRB_TEST_STALL, A only), B runs at 240 fps (30 Hz logic; when written, a tag battle with
    a 30 fps player ran everyone at 30, so A is above 30 too) and takes its loading-loop
    rollbacks on drawn-only frames only (test aid PSPRECOMP_ROLLBACK_TEST_M2_DRAWN=1, B only); its guess for frame 601 is wrong (PSPRECOMP_TTRB_MISPREDICT=601), so
    there is one to take. Passes when B took such a rollback, no re-simulation stepped
    nothing and NETSYNC has 0 mismatches on both copies. PSPRECOMP_L30_RESIM_DRAWN_OLD=1 (--env) makes it fail (RESIM STEPPED NOTHING on B)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '70', '--walk', a.walk, '--fps-a', '120', '--fps-b', '240', '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TTRB_TEST_STALL=600:4000',
           '--env-b', 'PSPRECOMP_ROLLBACK_TEST_M2_DRAWN=1 PSPRECOMP_TTRB_MISPREDICT=601']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    la, lb = log_lines(os.path.join(out, 'run_A.log')), log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('[TTRB] test: stall of' in l for l in la), 'copy A: the test stall ran')
    tk = [l for l in lb if 'test: M2_DRAWN: loading-loop rollback' in l]
    v.check(bool(tk), 'copy B: a loading-loop rollback was taken on a drawn-only frame (%s)' % (tk[0][:100] if tk else 'none'))
    v.check(any(re.search(r'pass bits (2|3)\b', l) for l in tk), 'copy B: 30 Hz logic was on at that take (pass bits 2 or 3)')
    for side, lines in (('A', la), ('B', lb)):
        ns = [l for l in lines if 'RESIM STEPPED NOTHING' in l]
        v.check(not ns, 'copy %s: %d re-simulations stepped nothing (%s)' % (side, len(ns), ns[0][:100] if ns else 'none'))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))
        v.check(ds == 0 and (not mm or mm[-1] == 0), 'copy %s: NETSYNC desyncs %d (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_adjtbl_ignored(a, out):
    """13 Dec (desktop vs RP6 FFA: the user's level-100 Kain / Terra shown as Lv 1 in the FFA lobby, every CPU at base level 1): adj_local also read a byte table at
    0x08BCE343 + id as Adjust Level when the character record's own byte (+0xD5) was 0. That table is not Adjust Level: the user's save has Kain / Terra / id 8 at 1 there
    while their records say level 100, +0xD5 0. Two copies (mp_diverge.py ffa lan, the same save, 25 s, no KOs), test aid PSPRECOMP_TAGTEAM_TEST_ADJTBL=1 on both (the
    table as in the user's save). Passes when neither copy reports an adjusted level ("[ADJLV] char N fights at the adjusted level") and every "[ADJLV] sending rows"
    line sends level 0. PSPRECOMP_TAGTEAM_ADJTBL_OLD=1 (--env) makes it fail (level 1 sent, the fighters at the adjusted level 1)."""
    v = Verdict()
    env = ['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_ADJTBL=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--same-save', '--kolist', 'none', '--secs', '25', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        sent = [l for l in lines if l.startswith('[ADJLV] sending rows')]
        v.check(bool(sent), 'copy %s: %d "[ADJLV] sending rows" lines' % (side, len(sent)))
        bad = [l for l in sent if not re.search(r'levels 0 0 0 0 0', l)]
        v.check(not bad, 'copy %s: rows sent with a level: %s' % (side, bad[0][:90] if bad else 'none'))
        adj = [l for l in lines if 'fights at the adjusted level' in l]
        v.check(not adj, 'copy %s: adjusted-level lines: %s' % (side, adj[0][:90] if adj else 'none'))
    return v.ok, v.lines


def check_mp_rb_stale_barrier(a, out):
    """13 Dec (desktop vs RP6 FFA, the session's second battle: under 30 fps for its first ~40 s): rollback.cpp's barrier frame was never reset between battles,
    so in the next battle (frame numbers from 0 again) nothing was predicted until its frames passed the last barrier of the battle before: [TTWAIT] "barrier"
    4 s of every 5 s. Two copies (mp_diverge.py ffa lan, rollback on, SIMLAG 60,20,1, 50 s); test aid PSPRECOMP_ROLLBACK_TEST_STALE_BARRIER=1500 on both plants
    the barrier a battle before would leave. Passes when each copy logs the barrier reset and its [TTWAIT] barrier waits total < 2000 ms, NETSYNC 0 mismatches.
    PSPRECOMP_ROLLBACK_BARRIER_KEEP_OLD=1 (--env) makes it fail (lock step up to frame 1500)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=60,20,1',
           'PSPRECOMP_ROLLBACK_TEST_STALE_BARRIER=1500'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--secs', '50', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        v.check(any('left from the battle before: reset' in l for l in lines), 'copy %s: the stale barrier was reset at the battle start' % side)
        bw = sum(float(m.group(1)) for l in lines if l.startswith('[TTWAIT]') for m in [re.search(r' barrier \d+/\d+/(\d+)ms', l)] if m)
        v.check(bw < 2000, 'copy %s: %.0f ms held behind a barrier (< 2000)' % (side, bw))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_slow_link(a, out):
    """28 Dec (Pixel on mobile data, ping 400-800 ms: "the game freezes every few secs and the HUD disappears"): a copy whose words run WINDOW_MAX ahead of what a member
    has may not sample a new one. It answered 'wait' at once, and the game fell into its loading loop (no HUD, picture frozen, further frames held there). It now waits in
    the pass, as for a late word. Two copies (mp_diverge.py ffa lan, rollback on, SIMLAG 250,150,5, 45 s): passes when each copy held <= 10 frames for its own input (once rollback runs) and
    the checks agree. With the small window of then (WINDOW16_OLD), which such a link fills at once. PSPRECOMP_TTLOCK_OWNWAIT_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=250,150,5', 'PSPRECOMP_TTLOCK_WINDOW16_OLD=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--secs', '45', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        own = [tuple(map(int, m.groups())) for l in lines if l.startswith('[TTWAIT]') and ' lockstep ' not in l for m in [re.search(r'own-input (\d+)/(\d+)/(\d+)ms', l)] if m]
        v.check(any(l.startswith('[TTWAIT]') for l in lines), 'copy %s: the slow link held frames (%d [TTWAIT] lines)' % (side, sum(l.startswith('[TTWAIT]') for l in lines)))
        v.check(sum(o[0] for o in own) <= 10, 'copy %s: %d frames answered "wait" for its own input (<= 10), %d waited in the pass, %d ms' % (side, sum(o[0] for o in own), sum(o[1] for o in own), sum(o[2] for o in own)))
        v.note('copy %s: %d frames delivered in the loading loop' % (side, sum('delivered in lock step outside a root pass' in l for l in lines)))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_glide(a, out):
    """28 Dec (user: "jittering, like its going back in forth every few frames of movement"): a corrected guess put another player's fighter where it really is in one
    drawn frame. The drawn fighter glides there now (rollback.cpp glide, the renderer moves the draws at its place). Two copies (mp_diverge.py ffa lan, rollback on, SIMLAG
    40,15,0, 35 s): passes when at the frames with a correction over 0.1 m the change of step of what is shown is at most 0.75 of the raw one, draws were moved, no fighter is
    shown over 3.5 m from its place and the checks agree. PSPRECOMP_ROLLBACK_GLIDE_MS=0 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=40,15,0', 'PSPRECOMP_ROLLBACK_GLIDE_LOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--secs', '35', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d' % r.returncode)
    fade, raw, shown, moved, far = math.exp(-1000 / 30 / 70), [], [], 0, 0.0
    for side in 'AB':
        lines, path = log_lines(os.path.join(out, 'run_%s.log' % side)), {}
        for l in lines:
            m = re.match(r'\[RBGLIDE\] \d+ (\w+) \d+ (.+) (\d+)$', l)
            if m:
                f = [float(x) for x in m.group(2).split()]
                path.setdefault(m.group(1), []).append((f[:3], f[3:]))
                moved = max(moved, int(m.group(3)))
        for p in path.values():
            far = max([far] + [math.hypot(*off) for _, off in p])
            for x, y, z in zip(p, p[1:], p[2:]):
                if math.dist([o / fade for o in z[1]], y[1]) > 0.1:   # corrected by the rollback before this frame
                    for out_, at in ((raw, lambda e: e[0]), (shown, lambda e: [q + o for q, o in zip(*e)])):
                        out_.append(math.hypot(*[c - 2 * b + q for q, b, c in zip(at(x), at(y), at(z))]))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    r0, r1 = sum(raw) / max(1, len(raw)), sum(shown) / max(1, len(shown))
    v.check(len(raw) >= 5 and r1 <= 0.75 * r0, '%d corrections over 0.1 m: jolt %.3f m where the fighters are, %.3f m as shown (<= 0.75 of it)' % (len(raw), r0, r1))
    v.check(moved > 0 and far <= 3.5, '%d draws moved, at most %.2f m from the true place (<= 3.5)' % (moved, far))
    return v.ok, v.lines


def check_mp_rb_event_delay(a, out):
    """13 Dec (RP6 on a mobile network, FFA vs the desktop at 14-24 fps): the frames of a tag event (call-in loads, entrance, KO swap, HP-0 finish, intro line) are
    not guessed, and at input delay 0 each of them waited a one-way trip for the other copy's word (SIMLAG 100,80,1: 7.6-8.5 s of 60 s held for tag events).
    The input delay now rises for the window to exactly how late this copy's words arrive (tagteam_net.cpp rbt_event_delay_step) and falls back after it.
    Two copies (mp_diverge.py ffa lan, rollback on, SIMLAG 100,80,1, 60 s). Passes when each copy's [TTWAIT] tag-event wait totals < 4000 ms (fix ~1.5 s)
    and NETSYNC has 0 mismatches. PSPRECOMP_TTRB_EVDELAY_OLD=1 (--env) makes it fail (~8 s)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=100,80,1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--secs', '60', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        ev = sum(float(m.group(1)) for l in lines if l.startswith('[TTWAIT]') for m in [re.search(r'tag-event \d+/\d+/(\d+)ms', l)] if m)
        ev -= sum(float(ms) for l in lines if l.startswith('[TTWAIT]') for ms in re.findall(r'(?:entrance-io|late-load) \d+/(\d+)ms', l))   # (the other copy's files still loading: the disk's time, not the link's)
        n = sum(1 for l in lines if l.startswith('[TTWAIT]'))
        v.check(n > 0, 'copy %s: %d [TTWAIT] lines' % (side, n))
        v.check(ev < 4000, 'copy %s: %.0f ms held for tag events (< 4000)' % (side, ev))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def _mp_ffa_pair(a, out, env, secs='60', env_b='', mode='ffa'):
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=100,20,1'] + env + list(a.env_extra)
    subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', mode, '--net', 'lan',
                    '--secs', secs, '--walk', a.walk, '--env', ' '.join(env), '--env-b=' + env_b], capture_output=True, text=True)
    return {side: log_lines(os.path.join(out, 'run_%s.log' % side)) for side in 'AB'}


def _netsync0(v, side, lines):
    mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
    v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))


def check_mp_rb_xas_nofile(a, out):
    """22 Dec (user, Deck slow through a full FFA): a CPU fighter without an assist, in a match whose slot fighters have none either, tried again every 2 s ("no assist file to use", 80 times),
    each time with 8 frames nobody predicts. Two copies (mp_diverge ffa lan, SIMLAG 100,20,1, 60 s) with TEST_NOSLOTFILE=1 and CPUASSIST_OLD=1. Passes when each copy asks at most 6 times
    (once per fighter), and NETSYNC is 0. PSPRECOMP_TAGTEAM_XASNONE_OLD=1 (--env) fails it."""
    v = Verdict()
    for side, lines in _mp_ffa_pair(a, out, ['PSPRECOMP_TAGTEAM_TEST_NOSLOTFILE=1', 'PSPRECOMP_TAGTEAM_CPUASSIST_OLD=1']).items():
        n = sum('no assist file to use' in l for l in lines)
        v.check(1 <= n <= 6, 'copy %s: asked for an assist file %d times (1..6)' % (side, n))
        ws = [l for l in lines if l.startswith('[TTWAIT]') and 'by cause' in l]
        v.note('copy %s: frames held for an assist change: %d' % (side, sum(int(m.group(1)) for l in ws for m in [re.search(r'xas-due (\d+)/', l)] if m)))
        _netsync0(v, side, lines)
    return v.ok, v.lines


def check_mp_rb_xas_ahead(a, out):
    """30 Dec (2v2 with rollback at 120 ms ping: the picture stopped for about 130 ms every 2 s, all match long, on every copy). With Assist Off an extra gets the assist file of his own
    character; one without a file (char 32) was asked for again every 2 s, each time with 8 frames nobody predicts, and the input delay rose only when that window was open, so its first frame
    waited a one-way trip. Two copies (mp_diverge team2 lan, SIMLAG 100,20,1, 60 s) with TEST_NOOWNFILE=1. Passes when each copy asks at most 6 times (once per fighter) and holds less than
    500 ms in all for assist changes, and NETSYNC is 0. PSPRECOMP_TAGTEAM_XASNONE_FORCED_OLD=1 (--env) fails it."""
    v = Verdict()
    for side, lines in _mp_ffa_pair(a, out, ['PSPRECOMP_TAGTEAM_TEST_NOOWNFILE=1'], mode='team2').items():
        n = sum('its own assist file -1 is not available' in l for l in lines)
        v.check(1 <= n <= 6, 'copy %s: asked for an own assist file %d times (1..6)' % (side, n))
        ms = sum(int(x) for l in lines if l.startswith('[TTWAIT]') for x in re.findall(r'xas-due \d+/(\d+)ms', l))
        v.check(ms < 500, 'copy %s: %d ms held for assist changes (< 500)' % (side, ms))
        _netsync0(v, side, lines)
    return v.ok, v.lines


def _keeps_assist(v, who, lines):
    d = {}
    for l in lines:
        m = re.search(r'\(char (\d+)\): CPU fighter, random assist char (\d+)', l)
        if m:
            d.setdefault(m.group(1), []).append(m.group(2))
    v.check(all(len(set(x)) == 1 for x in d.values()), '%severy CPU keeps his assist: %s' % (who, d))


def check_mp_rb_cpu_assist(a, out):
    """22 Dec (user: "give cpu fighters a random assist"): two copies (mp_diverge ffa lan, SIMLAG 100,20,1, 60 s). Passes when 2 or more CPU extras get a random assist of their own, both copies
    give the same fighters the same assists at the same battle time, and NETSYNC is 0. PSPRECOMP_TAGTEAM_CPUASSIST_OLD=1 (--env) fails it.
    23 Dec (user, RP6 on mobile: the Deck split at frame 15018): a CPU tag-in that comes late (KOLIST extra0:12,extra1:20) must draw from the match's seed, one and the same word for every draw on
    both copies; the rand() word had parted long before. PSPRECOMP_TAGTEAM_CPUASSIST_RAND_OLD=1 (--env) fails it. One copy draws once more at frame 400 (TEST_TT_RNGDRAW), and the word
    must be the same on both again at every logged frame after it: PSPRECOMP_TTLOCK_SIMRNG_OLD=1 (--env) fails it."""
    v = Verdict(); got = {}; seeds = {}; rng = {}
    for side, lines in _mp_ffa_pair(a, out, ['PSPRECOMP_TAGTEAM_KOLIST=extra0:12,extra1:20'], env_b='PSPRECOMP_TEST_TT_RNGDRAW=400').items():
        rng[side] = {int(m.group(1)): m.group(2) for l in lines for m in [re.search(r'\[TTRNG\] frame (\d+) starts with the random word (\w+)', l)] if m}
        n = sum('CPU fighter, random assist char' in l for l in lines)
        seeds[side] = [m.group(1) for l in lines for m in [re.search(r'random assist char \d+ \(seed (\w+)\)', l)] if m]
        got[side] = [m.groups() for l in lines for m in [re.search(r'\[XAS\] t=([\d.]+)s extra \w+ \(char (\d+), side \d\) got assist actor \w+: char (\d+) .*\[(own|retail)', l)] if m]
        own = [g for g in got[side] if g[3] == 'own']
        v.check(n >= 2 and len(own) >= 2, 'copy %s: %d random picks, own assists %s' % (side, n, own))
        _netsync0(v, side, lines)
        _keeps_assist(v, 'copy %s: ' % side, lines)
    v.check(len(seeds['A']) >= 3 and len(set(seeds['A'] + seeds['B'])) == 1, 'every draw used the one match seed, a late tag-in too (A %s, B %s)' % (seeds['A'], seeds['B']))
    both = sorted(f for f in set(rng['A']) & set(rng['B']) if f > 400)
    v.check(len(both) >= 3 and all(rng['A'][f] == rng['B'][f] for f in both), 'the random word is the same on both copies after one drew once more at 400 (logged %s, differing %s)' % (both, [f for f in both if rng['A'][f] != rng['B'][f]]))
    v.check(got['A'] == got['B'], 'both copies: the same assists at the same times (%s / %s)' % (got['A'], got['B']))
    return v.ok, v.lines


def check_mp_rb_relearn(a, out):
    """23 Dec (user, RP6 on mobile: the Deck split and 14 repairs in a row gave up after 10 s): what differs between the copies by design was learned at the start of the fight only, and a fighter that
    tags in later loads its model, maybe at another address: up to 23,000 line groups asked for. Two copies (_mp_ffa_pair), tag-ins at 30 s and 36 s, a repair from frame 2100 with nothing wrong
    (RESYNC_AT; the tag-ins' file loads reach frame 1693, and a repair never rewinds over one). Passes when B learns once more after the tag-ins, the repair is done and NETSYNC is 0. PSPRECOMP_ROLLBACK_RELEARN_OLD=1 (--env) fails it."""
    v = Verdict(); got = _mp_ffa_pair(a, out, ['PSPRECOMP_TAGTEAM_KOLIST=slot1:30,extra0:36', 'PSPRECOMP_ROLLBACK_RESYNC_AT=2100'], secs='80')
    lf = [int(m.group(1)) for l in got['B'] for m in [re.search(r'by-design differences learned from the state after frame (\d+): done', l)] if m]
    v.check(any(1000 < f < 2100 for f in lf), 'B learns again after the tag-ins (learned at %s)' % lf)
    rs = [l for l in got['B'] if re.search(r'resync from the state after frame 2[01]\d\d: done', l)]
    v.check(len(rs) == 1, 'the repair is done (%s)' % (rs[0].strip()[-190:] if rs else [l.strip()[:160] for l in got['B'] if 'resync from the state' in l][:3]))
    for side in 'AB':
        _netsync0(v, side, got[side])
    return v.ok, v.lines


def check_sp_readahead(a, out):
    """22 Dec (Deck, SD card: a tag-in's character load froze up to 504 ms in file reads): the data archive is read once in the background. Drops PACKAGE.BIN from the page cache, runs a 60 s fight.
    Passes when 95 % or more of it was read. PSPRECOMP_READAHEAD_OFF=1 (--env) fails it."""
    v = Verdict()
    pk = os.path.join(os.path.abspath(a.work), 'disc0/PSP_GAME/USRDIR/DATA/PACKAGE.BIN')
    fd = os.open(pk, os.O_RDONLY); size = os.fstat(fd).st_size
    def cached():
        return int(subprocess.run(['fincore', '-bno', 'RES', pk], capture_output=True, text=True).stdout.split()[0]) * 100.0 / size
    os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED); os.close(fd)
    v.check(cached() < 50, 'before: %.0f %% in memory (another running copy keeps it there)' % cached())
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', list(a.env_extra), 60)])[0])
    m = next((m for l in lines for m in [re.search(r'\[IO\] read ahead: (\d+) MB of .*PACKAGE\.BIN', l)] if m), None)
    v.check(bool(m) and int(m.group(1)) >= size * 0.95 / (1 << 20), 'the whole archive was read in the background (%s of %d MB)' % (m.group(1) if m else 'none', size >> 20))
    v.note('after: %.0f %% in memory' % cached())   # (not judged since 28 Dec: this server drops file pages early, a plain read of the file by hand left 73 % too)
    return v.ok, v.lines


def check_sp_boot_menu(a, out):
    """27 Dec (user: "stuck on loading splash screen, I can hear the game under it"): the first check of every run, the others do not start when it fails. The game must be SEEN: title, save loaded, main
    menu, Battle Mode list, Mode Select, Battle Lobby and back (tools/menu_shots.py), and a fight; pictures that are not black and not flat, menu pictures that differ from each other, no drawing list that ran
    into empty memory. PSPRECOMP_TEST_NODRAW_LISTS=1 (--env) fails it."""
    from PIL import Image, ImageChops, ImageStat
    v = Verdict(); shots = os.path.join(out, 'shots'); os.makedirs(shots, exist_ok=True)
    env = dict(os.environ, MENU_WORK=os.path.abspath(a.work), PSPRECOMP_CLOUD='0', **dict(kv.split('=', 1) for kv in a.env_extra))
    fight = fast_run(a, os.path.join(out, 'fight'), '2v2', ['PSPRECOMP_TAGTEAM_AGESHOTS=%s:3:6:3' % shots] + list(a.env_extra), 8)
    try:
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'menu_shots.py'), 'start', os.path.join(out, 'menu'), '--nav', 'down,down,down,down,cross,cross,circle'],
                           capture_output=True, text=True, timeout=240, env=env)
        v.check(r.returncode == 0, 'title, save load and menus were walked%s' % ('' if r.returncode == 0 else ': ' + r.stderr[-200:].replace('\n', ' | ')))
    except subprocess.TimeoutExpired:
        v.check(False, 'the menus were not reached in 240 s')
    log = fast_wait([fight])[0]
    pics = {}
    for d in ('menu', 'shots'):
        p = os.path.join(out, d)
        for f in sorted(os.listdir(p)) if os.path.isdir(p) else []:
            if f.endswith('.png') or (d == 'shots' and f.endswith('.tga')):
                pics[d + '/' + f] = Image.open(os.path.join(p, f)).convert('L').resize((480, 272))
    flat = [n for n, im in pics.items() if ImageStat.Stat(im).stddev[0] < 8]
    v.check(not flat, 'no picture is black or flat (%s)' % flat[:4])
    v.check(sum(n.startswith('shots/') for n in pics) >= 2, 'pictures of the fight (%d)' % sum(n.startswith('shots/') for n in pics))
    want = ['menu/top.png', 'menu/battle_list.png', 'menu/nav_04_cross.png', 'menu/nav_05_cross.png']   # main menu, Battle Mode list, Mode Select, the next screen
    if v.check(all(n in pics for n in want), 'pictures of the main menu, the Battle Mode list, the Mode Select and the screen after it (%s)' % [n for n in want if n not in pics]):
        same = [(x, y) for x, y in zip(want, want[1:]) if ImageStat.Stat(ImageChops.difference(pics[x], pics[y])).mean[0] < 3]
        v.check(not same, 'each of them shows another screen (%s)' % same)
    empty = sum('ran into empty memory' in l for lg in (log, os.path.join(out, 'menu', 'run_30.log')) for l in log_lines(lg))
    v.check(empty == 0, 'no drawing list ran into empty memory (%d)' % empty)
    v.check(any('[FIGHTER]' in l for l in log_lines(log)), 'the fight ran')
    return v.ok, v.lines


def check_sp_gelist_room(a, out):
    """27 Dec (10-player soak: seven copies froze 23 s at a tag-in): a picture's drawing list ran past its buffer, over the head of the next list and over the data archive's file object behind that.
    A free-for-all whose every list is made 320 KB longer from list 300 on (PSPRECOMP_TEST_GELIST_PAD). Passes when a list was longer than the retail buffer, none was longer than its own
    ([GELIST]), the GE met no data in a list, the pictures show the fight and it ran to the end. PSPRECOMP_GELIST_OLD=1 (--env) fails it."""
    from PIL import Image, ImageStat
    v = Verdict(); shots = os.path.join(out, 'shots'); os.makedirs(shots, exist_ok=True)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_TEST_GELIST_PAD=327680:300', 'PSPRECOMP_TAGTEAM_AGESHOTS=%s:6:16:2' % shots] + list(a.env_extra), 20)])[0])
    n = [int(m.group(1)) for l in lines for m in [re.search(r'\[GELIST\] longest drawing list so far: (\d+) B', l)] if m]
    v.check(bool(n) and max(n) > 0x58400, 'longest drawing list %s B (the retail buffer has %d)' % (max(n) if n else 'not logged', 0x58400))
    bad = [l.strip() for l in lines if '[GELIST] OVERRUN' in l or '[GE_GARBAGE_END]' in l]
    v.check(not bad, 'no list ran past its buffer or into data (%d lines%s)' % (len(bad), ': ' + bad[0][:150] if bad else ''))
    t = [int(m.group(1)) for l in lines for m in [re.search(r'^\[FIGHTER\] gt=\d+ t=(\d+)', l)] if m]
    v.check(bool(t) and max(t) >= 500, 'the fight ran on to frame %s (500 or more)' % (max(t) if t else 'none'))
    dev = [round(ImageStat.Stat(Image.open(os.path.join(shots, n)).convert('L')).stddev[0], 1) for n in sorted(os.listdir(shots))]
    v.check(len(dev) >= 4 and min(dev) > 5.0, 'the fight is on the screen (detail of %d pictures: %s)' % (len(dev), dev))
    return v.ok, v.lines


def check_sp_cam_jump(a, out):
    """22 Dec (Deck online: 5 -> 33 ms of game thread for the rest of the match once a player was out): the camera of the body parked off the stage swept the stage 1.4 km, 1 m a step, and one caught on a wall did it
    every frame. An FFA, the player KO'd at 12 s and spectating, 30 s. Passes when the player is out ([SPECTATE] watching) and no camera sweep is over 100 m ([SWEEPLOG]). PSPRECOMP_TAGTEAM_CAMJUMP_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_SWEEPLOG=1', 'PSPRECOMP_TAGTEAM_TEST_FFANOTAG=1', 'PSPRECOMP_TAGTEAM_KOLIST=slot0:12', 'PSPRECOMP_TEST_FB_STAGE=12'] + list(a.env_extra)   # (stage 12: the camera stays caught on a wall)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 30)])[0])
    v.check(any('[SPECTATE]' in l and 'watching' in l for l in lines), 'the player is out and watches another fighter')
    n = [float(m.group(1)) for l in lines for m in [re.search(r'\[SWEEPLOG\] .* ra 08B3D984: .* longest ([0-9.]+) ', l)] if m]
    v.check(bool(n) and max(n) <= 100, 'longest camera sweep %s m (<= 100)' % (max(n) if n else 'none logged'))
    return v.ok, v.lines


def check_sp_wall_fade(a, out):
    """25 Dec (found by the VR session): a wall between our own turned camera and the fighter never faded to see-through: its entry was dropped in the call that made it, so the fade never began.
    An FFA on stage 8 with the view held turned and the camera collision off: passes when walls reach their see-through level ([VBFADE]). PSPRECOMP_CAM_BLOCKER_FADE_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TEST_FB_STAGE=8', 'PSPRECOMP_CAM_FORCE_YAW=1.57', 'PSPRECOMP_CAM_COLLIDE=0', 'PSPRECOMP_CAM_BLOCKER_LOG=1'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 90)])[0])   # (15 s until 28 Dec: once no wall came between)
    n = sum('[VBFADE]' in l for l in lines)
    v.check(any('[TAGHUD] t=' in l for l in lines), 'the battle ran')
    v.check(n > 0, 'walls that block the turned view fade to see-through (%d times)' % n)
    return v.ok, v.lines


def check_sp_panel_numbers(a, out):
    """25 Dec: the numbers on the side panels (Dissidia NT look) are a fighter's for the whole battle: a 3 vs 3 with everybody at 300 HP from second 8, so fighters fall. Your side has 2 and 3, the foes 4 to 6, none changes."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=8'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '3v3', env, 35)])[0])
    p = [(m.group(1), int(m.group(2)), int(m.group(3)), bool(m.group(4))) for l in lines for m in [re.search(r'\[TAGHUD\] panel (\w+) .* side (\d) number (\d+)( CHANGED)?', l)] if m]
    v.check(len(p) >= 4, 'the panels have numbers (%s)' % [(x[1], x[2]) for x in p])
    v.check(any('IS DOWN' in l or 'is down' in l or 'KO' in l for l in lines), 'a fighter fell')
    v.check(not any(x[3] for x in p), 'no number changed')
    v.check(bool(p) and all((x[2] <= 3) == (x[1] == 0) for x in p), 'your side has 1 to 3, the foes 4 to 6')
    return v.ok, v.lines


def check_sp_target_lines(a, out):
    """25 Dec (user: Dissidia NT's target lines and mini map): a 3 vs 3 on a stage with walls. The lines are drawn; one is red only while its fighter runs a move of his own (script 10000+), and turns
    blue again; the map shows six fighters and walls; and the HUD makes few new GPU sprites a frame although panels shake. PSPRECOMP_TAGTEAM_LOCKLINES_OLD=1, PSPRECOMP_TAGTEAM_MINIMAP_OFF=1,
    PSPRECOMP_WALLCACHE_OLD=1 and PSPRECOMP_TAGTEAM_PANEL_SHAKE_OLD=1 (--env) fail it, each its own line."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_STAGE_OUTLINE_LOG=1'] + list(a.env_extra)
    runs = [fast_run(a, os.path.join(out, k), '3v3', ['PSPRECOMP_TEST_FB_STAGE=%d' % stage] + env, s) for k, stage, s in (('run', 3, 45), ('core', 19, 100))]   # (the first EX core comes out after 50 to 70 s; stage 19: scenery that moves)
    lines, core = [log_lines(r) for r in fast_wait(runs)]
    t = [(m.group(1), m.group(2), int(m.group(3)), m.group(4)) for l in lines for m in [re.search(r'\[TARGETLINE\] t=\S+ (\S+) -> \S+ (red|blue) script (-?\d+)(.*)', l)] if m]
    red, blue = [x for x in t if x[1] == 'red'], [x for x in t if x[1] == 'blue']
    v.check(len({x[0] for x in t}) >= 4 and any('on you' in x[3] for x in t), 'targets are known for the fighters, and one is locked on to you (%d red, %d blue)' % (len(red), len(blue)))
    v.check(bool(red) and all(10000 <= x[2] < 20000 for x in red), 'red only in an attack')
    v.check(any(x[2] < 10000 for x in blue), 'and blue again after it')
    at = next((i for i, l in enumerate(core) if l.startswith('[EXCORE] actor')), None)
    v.check(at is not None and any(re.search(r'\[MINIMAP\] [1-9] EX cores', l) for l in core[at:]), 'an EX core that is out is on the map (%s)' % ('no core came out' if at is None else core[at].strip()))
    n = [int(m.group(1)) for l in lines for m in [re.search(r'\[LINES\] (\d+) target lines', l)] if m]
    v.check(bool(n) and max(n) >= 2, 'the lines are drawn (%s)' % (n or 'none'))
    mm = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[MINIMAP\] .* (\d+) fighters, \d+ wall pieces, (\d+) on the map', l)] if m]
    v.check(bool(mm) and max(x[0] for x in mm) >= 6 and max(x[1] for x in mm) > 0, 'the map shows the fighters and walls (%s)' % (mm or 'no map'))
    c = [int(m.group(1)) for l in core for m in [re.search(r'\[OUTLINE\] y .* pieces from (\d+) meshes', l)] if m]
    v.check(len(c) >= 10 and min(c[-10:]) < 8000, 'moving scenery does not pile up in the wall cache (%s, the lowest of the last ten < 8000)' % (c[-10:] or 'no map'))   # 3,000 to 4,800; 23,000 with the opt-out
    r = [float(m.group(1)) for l in lines for m in [re.search(r'\[MENUSPR\] hud:battle 600 frames: \d+ new sprites \(([\d.]+) a frame', l)] if m]
    v.check(len(r) >= 2 and max(r[1:]) <= 8.0, 'few new GPU sprites a frame (%s)' % (r or 'no [MENUSPR] line'))
    return v.ok, v.lines


def check_sp_spawn_scan(a, out):
    """22 Dec (Deck: a 0.2 s freeze as a six-fighter FFA's extras spawn): the start-spot search walk-tested all 192 candidates in one frame; now the best-scored first, so the first walkable one is the same answer.
    Passes when a six-fighter FFA has a search and none needs 40 or more walk tests (3 or fewer seen; ~180 before). PSPRECOMP_TAGTEAM_SPAWNSCAN_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_FFA=6', 'PSPRECOMP_TAGTEAM_3V3=1', 'PSPRECOMP_TAGTEAM_TEAMS=0,1,2,3,4,5', 'PSPRECOMP_TEST_FB_STAGE=11'] + list(a.env_extra)
    n = [int(m.group(1)) for l in log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 10)])[0]) for m in [re.search(r'\[SPAWNFIX\] .* (\d+) walk tests', l)] if m]
    v.check(bool(n) and max(n) < 40, 'walk tests per search: %s (< 40)' % n)
    return v.ok, v.lines


def check_sp_capture_wake(a, out):
    """22 Dec (Deck, six fighters: 60 fps, 84 with 2 workers instead of 6): every fighter draw woke every shadow-capture worker for a job of a few microseconds. A 4-fighter FFA with contact shadows, 40 s.
    Passes with fewer than 1 worker wake-up per 8 jobs ([CAPMT] lines) and, in a second run, with worker captures equal to the inline ones. PSPRECOMP_CAPTURE_WAKE_OLD=1 (--env) fails it.
    (The slots of the job ring are in use all round while a scene's triangles stay in them: PSPRECOMP_CAPTURE_RING_OLD=1 is measured by memory only.)"""
    v = Verdict()
    env = ['PSPRECOMP_CONTACT_SHADOWS=3'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 40)])[0])
    n = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[CAPMT\] (\d+) worker wake-ups for the last (\d+) jobs', l)] if m]
    v.check(bool(n) and sum(w for w, _ in n) * 8 < sum(j for _, j in n), '%d worker wake-ups for %d jobs (< 1 in 8)' % (sum(w for w, _ in n), sum(j for _, j in n)))
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'verify'), 'ffa4', env + ['PSPRECOMP_CAPTURE_MT_VERIFY=1'], 25)])[0])
    n = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[CAPMT\] verify: (\d+) .* inline ones, (\d+) differ', l)] if m]
    v.check(bool(n) and n[-1][0] >= 300 and n[-1][1] == 0, 'scenes equal to the inline captures / different: %s' % (n[-1] if n else 'no line',))
    return v.ok, v.lines


def check_sp_replay_fx(a, out):
    """26 Dec: the frame replay did not run with screen effects or ray tracing on. A 4-fighter FFA with ambient occlusion, contact shadows and reflections (Vulkan), every 6th list drawn the usual way and replayed:
    passes when lists are compared and under 2 % of all pixels differ (0.3 to 1 seen; 0.1 to 0.7 without effects). PSPRECOMP_TAKE_FX_OLD=1 (--env) fails it. Ray tracing on a GPU with ray query: --env PSPRECOMP_VK_RT=3 --env PSPRECOMP_VK_RT_REFL=3."""
    v = Verdict()
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_SSAO=3', 'PSPRECOMP_CONTACT_SHADOWS=3', 'PSPRECOMP_SSR=3', 'PSPRECOMP_TAKE_CHECK=6', 'PSPRECOMP_TAKE_CHECK_PLAYS=2', 'PSPRECOMP_TAKE_LOG=60'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 30, fps=60)])[0])
    n = [(int(m.group(1)), float(m.group(2))) for l in lines for m in [re.search(r'\[TAKECHK\].* so far (\d+) lists, .*?% / ([\d.]+)% /', l)] if m]
    v.check(bool(n) and n[-1][0] >= 50, 'lists drawn both ways: %d (>= 50)' % (n[-1][0] if n else 0))
    v.check(bool(n) and n[-1][1] < 2, 'pixels that differ: %s %% (< 2)' % (n[-1][1] if n else '-'))
    v.check(not any('[TAKE]' in l and ('not blended' in l or 'ended early' in l) for l in lines), 'every value was blended and no recording ended early')
    if not any(e.startswith(('PSPRECOMP_MODS=', 'PSPRECOMP_VK_RT=')) for e in a.env_extra):   # each vertex of a fighter once (12,650 seen), not once per triangle corner (25,476: PSPRECOMP_TAKE_FLATTEN_OLD=1)
        nv = max([int(m.group(1)) for l in lines for m in [re.search(r'(\d+) vertices blended', l)] if m] or [0])
        v.check(0 < nv < 18000, 'most vertices blended in a list: %d (< 18000)' % nv)
    return v.ok, v.lines


def check_sp_replay_fxshader(a, out):
    """26 Dec: the frame replay did not run with an fx_shaders pack installed (the character mods bring one). A 4-fighter FFA whose stage and Lightning are drawn by an override that shades by the direction to the
    camera and the clock (Vulkan), every 6th list drawn the usual way and replayed: passes when the override matched, lists are compared and under 2 % of all pixels differ. PSPRECOMP_TAKE_FXSHADER_OLD=1 (--env) fails it."""
    v = Verdict()
    d = os.path.join(out, 'fx'); os.makedirs(d, exist_ok=True)
    ids = """36972e219e205dd4 23c2b2f9265ab6bc 56725c9133341b4d b9ab7a10bf692b88 77b0962499269ae6 e9415e578c454048 3965c607d5227d62 f18715b69a3a088f 30d3a0d03f83f104 a07e3224c4e130e7 b4232ea849aaaf07 94ba7c47e8010208
             e0207ca09f798df6 33e024893ff515c1""".split()   # Lightning and stage 12
    with open(os.path.join(d, 'view.frag'), 'w') as f:
        f.write('vec4 fx_shade() {\n    vec4 b = fx_ge_color();\n    if (u_fx_has_world == 0) return b;\n    b.rgb *= 0.5 + 0.5 * abs(mat3(u_fx_view) * fx_view_dir());\n    b.rgb *= 0.9 + 0.1 * sin(u_fx_time);\n    return b;\n}\n')
    with open(os.path.join(d, 'manifest.json'), 'w') as f:
        json.dump({'version': 1, 'draws': [{'name': 'view', 'hash': ids, 'frag': 'view.frag'}]}, f)
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_FX_SHADERS_DIR=' + d, 'PSPRECOMP_TAKE_CHECK=6', 'PSPRECOMP_TAKE_CHECK_PLAYS=2'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 30, fps=60)])[0])
    m = sum(1 for l in lines if '[FXSHADER] first match' in l and 'gpu-transform' in l)
    v.check(m >= 5, 'textures drawn by the override: %d (>= 5)' % m)
    n = [(int(m.group(1)), float(m.group(2))) for l in lines for m in [re.search(r'\[TAKECHK\].* so far (\d+) lists, .*?% / ([\d.]+)% /', l)] if m]
    v.check(bool(n) and n[-1][0] >= 50, 'lists drawn both ways: %d (>= 50)' % (n[-1][0] if n else 0))
    v.check(bool(n) and n[-1][1] < 2, 'pixels that differ: %s %% (< 2)' % (n[-1][1] if n else '-'))
    v.check(not any('[TAKE]' in l and ('not blended' in l or 'ended early' in l) for l in lines), 'every value was blended and no recording ended early')
    return v.ok, v.lines


def check_sp_replay_hdr(a, out):
    """26 Dec: the frame replay did not run with HDR highlights on. Two 4-fighter FFAs side by side (Vulkan, HDR path on an SDR window): one with every 6th list drawn the usual way and replayed, one played with
    the replay. Passes when under 2 % of all pixels differ, of the picture and of the highlight layer, no recording ended early, and the replay runs with light above white in the layer it shows.
    PSPRECOMP_TAKE_HDR_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_HDR=1', 'PSPRECOMP_VK_TEST_HDR=1', 'PSPRECOMP_HDR_BOOST=2'] + list(a.env_extra)
    logs = fast_wait([fast_run(a, os.path.join(out, 'cmp'), 'ffa4', env + ['PSPRECOMP_TAKE_CHECK=6', 'PSPRECOMP_TAKE_CHECK_PLAYS=2'], 30, fps=60),
                      fast_run(a, os.path.join(out, 'play'), 'ffa4', env + ['PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_HDR_STATS=1'], 30, fps=120)])
    c, p = log_lines(logs[0]), log_lines(logs[1])
    n = [(int(m.group(1)), float(m.group(2))) for l in c for m in [re.search(r'\[TAKECHK\] list .* so far (\d+) lists, .*?% / ([\d.]+)% /', l)] if m]
    v.check(bool(n) and n[-1][0] >= 50, 'lists drawn both ways: %d (>= 50)' % (n[-1][0] if n else 0))
    v.check(bool(n) and n[-1][1] < 2, 'pixels that differ: %s %% (< 2)' % (n[-1][1] if n else '-'))
    g = [[float(x) for x in m.groups()] for l in c for m in [re.search(r'highlight layer: (\d+) lists, (\d+) lit one way only, ([\d.]+)% of the pixels lit, ([\d.]+)% differ', l)] if m]
    v.check(bool(g) and g[-1][0] >= 25 and g[-1][1] == 0 and g[-1][2] > 0 and g[-1][3] < 2, 'highlight layer: lists, lit one way only, %% lit, %% that differ (< 2): %s' % (g[-1] if g else '-'))
    v.check(not any('[TAKE]' in l and ('not blended' in l or 'ended early' in l) for l in c + p), 'every value was blended and no recording ended early')
    on = next((i for i, l in enumerate(p) if l.startswith('[REPLAY] on')), None)
    mx = [float(m.group(1)) for l in p[on or 0:] for m in [re.search(r'\[HDRSTATS\] max=([\d.]+)', l)] if m]
    v.check(on is not None and bool(mx) and max(mx) > 1, 'the replay runs, brightest light in the layer shown: %s (> 1)' % (max(mx) if on is not None and mx else '-'))
    return v.ok, v.lines


def check_sp_sharp_hud(a, out):
    """28 Dec: text and numbers of the fight's HUD were as blurry as the 3D at a low render scale. Two 1v1 fights at render scale 1 in a bigger window, side by side: one on OpenGL with a full-size picture of it, one on Vulkan
    with HDR highlights and frame generation's layers, every 6th list drawn the usual way and replayed. Passes when the HUD is drawn bigger than the scene, the picture has that size and holds detail in the HUD that a
    480x272 picture cannot, and the replay shows the same. PSPRECOMP_HUD_SCALE=0 (--env: the setting's "Same as 3D") fails it."""
    v = Verdict()
    out = os.path.abspath(out)
    os.makedirs(out, exist_ok=True)
    script = os.path.join(out, 's.txt'); pic = os.path.join(out, 'hud.tga')
    with open(script, 'w') as f:
        f.write('14000 shot %s\n17000 quit\n' % pic)
    env, big = list(a.env_extra), {'BT_WINDOW': '1920x1088', 'BT_RENDER_SCALE': '1'}
    logs = fast_wait([fast_run(a, os.path.join(out, 'gl'), 'plain', ['PSPRECOMP_RENDERER=gl', 'PSPRECOMP_SHOT_FULL=1', 'PSPRECOMP_TEST_NO_AI=1'] + env, script=script, penv=big),
                      fast_run(a, os.path.join(out, 'vk'), 'plain', ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_HDR=1', 'PSPRECOMP_VK_TEST_HDR=1', 'PSPRECOMP_FG_SPLIT=1', 'PSPRECOMP_TAKE_CHECK=6', 'PSPRECOMP_TAKE_CHECK_PLAYS=2'] + env, 25, fps=60, penv=big)])
    gl, vk = log_lines(logs[0]), log_lines(logs[1])
    size = None
    for name, lines in (('OpenGL', gl), ('Vulkan', vk)):
        m = next((m for l in lines for m in [re.search(r"sharp HUD: .* HUD at (\d+)x(\d+) over a scene of (\d+)x(\d+)", l)] if m), None)
        v.check(m is not None and int(m.group(1)) >= 1.5 * int(m.group(3)), '%s: HUD and scene %s' % (name, m.groups() if m else 'the same picture'))
        if name == 'OpenGL' and m:
            size = (int(m.group(1)), int(m.group(2)))
    if os.path.exists(pic):
        from PIL import Image
        import numpy as np
        im = Image.open(pic).convert('L')
        v.check(size is not None and im.size == size, 'the picture: %s' % (im.size,))
        w, h = im.size
        low = np.asarray(im.resize((480, 272), Image.BOX).resize((w, h), Image.BILINEAR), float)
        d = np.abs(np.asarray(im, float) - low)
        band, sky = d[int(h * .9):, :int(w * .45)].mean(), d[int(h * .2):int(h * .6)].mean()
        v.check(band > 2 and band > 2 * sky, 'detail finer than the scene: %.2f in the gauges, %.2f in the 3D' % (band, sky))
    else:
        v.check(False, 'no picture')
    n = [(int(m.group(1)), float(m.group(2))) for l in vk for m in [re.search(r'\[TAKECHK\] list .* so far (\d+) lists, .*?% / ([\d.]+)% /', l)] if m]
    v.check(bool(n) and n[-1][0] >= 50 and n[-1][1] < 2, 'replayed lists, %% of the pixels that differ (< 2): %s' % (n[-1] if n else '-',))
    g = [[float(x) for x in m.groups()] for l in vk for m in [re.search(r'highlight layer: (\d+) lists, (\d+) lit one way only, ([\d.]+)% of the pixels lit, ([\d.]+)% differ', l)] if m]
    v.check(bool(g) and g[-1][1] == 0 and g[-1][3] < 2, 'highlight layer: lists, lit one way only, %% lit, %% that differ (< 2): %s' % (g[-1] if g else '-'))
    return v.ok, v.lines


def check_sp_replay_heavy(a, out):
    """26 Dec, desktop: the picture jumped several times in a fight with NT models: just over the replay's triangle limit, every fighter that left the view for 2 s switched the replay on and off again. A 4-fighter
    FFA (Vulkan) with the limit between its near and its far views: passes when the replay stops for a heavy scene and does not come back in that fight. PSPRECOMP_TAKE_HEAVY_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_SSAO=3', 'PSPRECOMP_SSR=3', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_REPLAY_GATE=0', 'PSPRECOMP_TAKE_HEAVY_TRIS=12000'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 40, fps=120)])[0])
    heavy = next((i for i, l in enumerate(lines) if l.startswith('[TAKE] no frame replay')), None)
    v.check(heavy is not None and any(l.startswith('[REPLAY] off') for l in lines[heavy:]), 'a heavy scene stopped the replay')
    n = sum(l.startswith('[REPLAY] on') for l in lines[heavy or 0:])
    v.check(n == 0, 'times it came back in the same fight: %d (0)' % n)
    return v.ok, v.lines


def check_sp_refl_mask(a, out):
    """26 Dec, Deck: relief and reflections together cost 2.4 ms a picture, the reflection mask's stage meshes worked out on the CPU. A 4-fighter FFA with both (Vulkan): passes when the mask draws stage meshes
    from their own buffers and none is worked out corner by corner. PSPRECOMP_RML_MESH_OLD=1 (--env) fails it. (That the replay draws the same: sp_replay_fx --env PSPRECOMP_RELIEF=3.)"""
    v = Verdict()
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_SSR=3', 'PSPRECOMP_RELIEF=3'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 25, fps=60)])[0])
    n = [tuple(int(x) for x in m.groups()) for l in lines for m in [re.search(r'\[RML\] reflection mask: (\d+) stage meshes in (\d+) draws, (\d+) corners', l)] if m]
    v.check(bool(n) and max(x[0] for x in n) >= 50, 'stage meshes drawn from their buffers: %d (>= 50)' % max([x[0] for x in n] or [0]))
    v.check(bool(n) and all(x[2] == 0 for x in n), 'corners worked out on the CPU: %d (0)' % max([x[2] for x in n] or [-1]))
    return v.ok, v.lines


def check_sp_rt_low_size(a, out):
    """26 Dec, Deck and RP6: ray tracing at Low kept neither below its frame time. At Low the effects and rays are drawn at a third of the picture instead of half. A plain fight with ray-traced shadows at Low
    (Vulkan with ray query; on this host the software driver: --env VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json), 15 s. PSPRECOMP_RT_LOW_SIZE_OLD=1 (--env) fails it; so does Medium (--env PSPRECOMP_VK_RT=2)."""
    v = Verdict()
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_VK_RT=1', 'PSPRECOMP_VK_RT_REFL=0'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'plain', env, 15, fps=60)])[0])
    n = [int(m.group(1)) for l in lines for m in [re.search(r'\[SCREENFX\] effects drawn at .*\(1/(\d+)\)', l)] if m]
    v.check(any('[ray query]' in l for l in lines), 'the graphics driver has ray query')
    v.check(bool(n) and n[-1] == 3, 'effects drawn at 1/%s of the picture (3)' % (n[-1] if n else '-'))
    return v.ok, v.lines


def check_sp_replay_rt_free(a, out):
    """26 Dec, Deck: with ray tracing the frame replay is tried and switched off, and from then on nothing freed on the graphics card was given back (2.5 MB a picture): 8 GB full after a minute, the game hung.
    A plain fight, the replay on for 8 s and off for 8 s in turn, one (empty) free in every frame (PSPRECOMP_TEST_FREE_EACH_FRAME; ray tracing does that by itself only on a slow graphics chip): passes when
    the recordings never hold many frees. PSPRECOMP_TAKE_HOLD_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_REPLAY_GATE=0', 'PSPRECOMP_TEST_REPLAY_FLIP=8000', 'PSPRECOMP_TEST_FREE_EACH_FRAME=1', 'PSPRECOMP_TEST_FREEZE_CPU=1', 'PSPRECOMP_TEST_NO_AI=1'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'plain', env, 30, fps=120, penv={'BT_FF': '0'})])[0])   # real speed: the replay goes on and off by the real clock
    v.check(any(l.startswith('[REPLAY] on') for l in lines) and any(l.startswith('[REPLAY] off') for l in lines), 'the replay went on and off')
    n = [int(m.group(1)) for l in lines for m in [re.search(r'\[VKMEM\].* \+ (\d+) held by recordings', l)] if m]
    v.check(len(n) >= 2 and max(n) < 200, 'frees held by recordings: %s (< 200)' % n)
    return v.ok, v.lines


def check_mp_rb_tag_replay(a, out):
    """26 Dec: a tag battle with tag rollback keeps the frame replay (until 23 Dec it could not). Two copies at 120 fps in real windows (Vulkan, Xvfb), 60 ms link, 30 s. Passes when mp_diverge exits 0, and each
    copy replays, guessed a pad word wrong at least once and has 0 NETSYNC mismatches. PSPRECOMP_NET_MIXED30_TAG=0 (--env, the rule until 23 Dec) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_L30_PACE=clock', 'PSPRECOMP_REPLAY_LOG=1', 'PSPRECOMP_NET_SIMLAG=60,10,1'] + list(a.env_extra)
    cmd = ['xvfb-run', '-a', '-s', '-screen 0 1280x720x24', sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2',
           '--net', 'lan', '--slow', 'none', '--fps-a', '120', '--fps-b', '120', '--kolist', 'none', '--secs', '30', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_VIDEODRIVER='x11'))
    v.check(r.returncode == 0, 'mp_diverge: no desync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        rep = [float(m.group(1)) for l in lines for m in [re.search(r'\[REPLAY\] ([\d.]+) pictures/s', l)] if m]
        v.check(len(rep) >= 3, 'copy %s: the replay ran: %s pictures/s' % (side, rep))
        late = sum(1 for l in lines if '[TTLOCK] late word' in l)
        v.check(late > 0, 'copy %s: pad words that came late and were guessed wrong: %d' % (side, late))
        cm = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l)] if m]
        v.check(bool(cm) and cm[-1][0] > 600 and cm[-1][1] == 0, 'copy %s: NETSYNC compared, mismatched: %s' % (side, cm[-1] if cm else '-'))
    return v.ok, v.lines


def check_sp_rt_memo(a, out):
    """#255 (Deck, six fighters, ray tracing on): the stage's fixed draws were worked out again every frame. A 4-fighter FFA with ray-traced shadows and reflections (Vulkan, a GPU with ray query), 40 s, each
    remembered result compared with a fresh one. Passes when most stage draws, stage effects and mask draws are remembered and none is wrong ([RTMEMO] lines). PSPRECOMP_RT_MEMO_OLD=1 (--env) fails it."""
    v = Verdict()   # (REFL=2: the stage's effects are in the scene from reflection level Medium on)
    env = ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_VK_RT=1', 'PSPRECOMP_VK_RT_REFL=2', 'PSPRECOMP_RT_MEMO_VERIFY=1'] + list(a.env_extra)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 40)])[0])
    n = [[int(x) for x in m.groups()] for l in lines for m in [re.search(r'\[RTMEMO\].*stage (\d+) / (\d+), effects (\d+) / (\d+) / (\d+), mask (\d+) / (\d+) / (\d+)', l)] if m]
    t = [sum(c) for c in zip(*n)] or [0] * 8
    v.check(any(re.search(r'\[RT\] scene \d+ triangles', l) for l in lines), 'the ray-traced scene is built (ray query GPU)')
    v.check(t[0] > 9 * t[1], 'stage draws remembered / looked up: %d / %d' % (t[0], t[1]))
    v.check(t[2] > t[3], 'effect draws remembered / worked out: %d / %d' % (t[2], t[3]))
    v.check(bool(n) and n[-1][6] <= 600, 'mask draws decoded in the last 600 scenes: %s (at most one a scene; the stage goes through stage_mesh() once it has settled)' % (n[-1][6] if n else None))
    v.check(t[4] == 0 and t[7] == 0 and t[2] > 0, 'wrong results: effects %d, mask %d' % (t[4], t[7]))
    return v.ok, v.lines


def check_sp_tex_blocks(a, out):
    """22 Dec (laptop, AMD on Windows): white textures; the driver wants a memory block of its own per texture and the limit is 4096 ("[VKGL] image ... failed"). A 4-fighter FFA, 25 s, with TEST_OWNBLOCK=1
    (this driver acts like it). Passes when the [VKMEM] lines show 100 or more textures in fewer than 60 blocks and no image failed. PSPRECOMP_VK_OWNBLOCK_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', ['PSPRECOMP_RENDERER=vulkan', 'PSPRECOMP_VK_TEST_OWNBLOCK=1'] + list(a.env_extra), 25)])[0])
    mem = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[VKMEM\] VMA .*\((\d+) blocks.*textures (\d+) ', l)] if m]
    v.check(any(t >= 100 for _, t in mem), 'textures: %s' % max([t for _, t in mem] or [0]))
    v.check(bool(mem) and max(b for b, _ in mem) < 60, 'memory blocks: %s (< 60)' % max([b for b, _ in mem] or [0]))
    v.check(not any(re.search(r'\[VKGL\] image .* failed', l) for l in lines), 'no image failed')
    return v.ok, v.lines


def check_sp_cpu_assist(a, out):
    """The offline half of mp_rb_cpu_assist: a 4-fighter FFA, 20 s. The CPU in the main slot has an assist (the game's own pick), both CPU extras get a random one, their files load, and a fighter whose assist is made again gets the same one. CPUASSIST_OLD=1 (--env) fails it."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', list(a.env_extra), 20)])[0])
    v.check(any(re.search(r"slot1's assist \w+ \(char [1-9]", l) for l in lines), 'the CPU in the main slot has an assist')
    ex = [l for l in lines if 'got assist actor' in l and '[own' in l]
    v.check(len(ex) >= 2, '%d CPU extras have their own assist' % len(ex))
    _keeps_assist(v, '', lines)
    return v.ok, v.lines


def check_mp_rb_lockon(a, out):
    """The lock-on commands online: two copies (mp_diverge.py ffa lan, rollback on, SIMLAG 100,20,1, 60 s) that each send right / left / nearest in turn every 90 frames (TTLOCK_TEST_LOCKCMD=1).
    Passes when both copies make the same switches, 8 or more by two fighters (the last line per command and fighter: a guessed frame may print one that its re-simulation replaces), and NETSYNC has 0
    mismatches. PSPRECOMP_LOCKON_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=100,20,1', 'PSPRECOMP_TTLOCK_TEST_LOCKCMD=1', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--secs', '60', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d' % r.returncode)
    picks = []
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        p, when = {}, {}
        for l in lines:
            m = re.search(r'\[LOCKON\] t=([\d.]+) owner (\w+) command (\d+)', l)
            if m:
                when[m.group(2)] = (round(float(m.group(1))), m.group(3))   # a command every 3 s; a re-simulated one may print a few frames later
                p.pop(when[m.group(2)] + (m.group(2),), None)   # (the re-simulation may change no lock at all)
            m = re.search(r'\[LOCKON\] (\w+) locks on (\w+)', l)
            if m and m.group(1) in when:
                p[when[m.group(1)] + (m.group(1),)] = m.group(2)
        picks.append(p)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    end = min((max((k[0] for k in p), default=0) for p in picks), default=0)
    A, B = ({k: x for k, x in p.items() if k[0] < end} for p in picks)
    v.check(len(A) >= 8 and len({k[2] for k in A}) >= 2, '%d switches by %d fighters' % (len(A), len({k[2] for k in A})))
    v.check(A == B, 'both copies chose the same (%d differ)' % len(set(A.items()) ^ set(B.items())))
    return v.ok, v.lines


def check_mp_rb_resync_ffa(a, out):
    """27 Dec (mp_rb_resync_camshown gave up after 5.9 s): two faults of a repair. (1) It asks the host for the hashes of the pages only this copy has written (message kind
    10). In tag, team and FFA battles the host's receive filter dropped that kind, so every repair and learning pass waited 3 s, left those pages as they were, and often
    gave up. (2) It put the frame timer's step (*(0x089D69E0) +0x18) back as read after the undo, on a copy above 30 fps often a drawn-only frame's 0: in the next frame every
    timer that reads it stood still, and the copies parted again (first a CPU brain's +0x10). Two copies (mp_diverge.py ffa lan, rollback on, 60 s, B at 120 fps, the wide
    check without lock blocks), copy B asks for a resync at frame 700. Passes when B's resync ends as done, no page request stayed without an answer, the step was put
    back as it was and NETSYNC has 0 mismatches. PSPRECOMP_TTRB_OWNPAGES_DROP_OLD=1 (--env) makes it fail, PSPRECOMP_ROLLBACK_RS_LIVEDT_OLD=1 in 5 of 6 runs."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NETSYNC_WIDE=1', 'PSPRECOMP_NETSYNC_WIDE_NOLOCK=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_ROLLBACK_RESYNC_AT=700']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge rc %d (NETSYNC clean)' % r.returncode)
    lb = log_lines(os.path.join(out, 'run_B.log'))
    rs = [l for l in lb if '[ROLLBACK] resync from the state after frame' in l]
    v.check(any(': done' in l for l in rs), 'copy B: the resync was done (%s)' % (rs[0][:330] if rs else 'none'))
    na = [l for l in lb if 'pages only this copy has written: no answer' in l]
    v.check(not na, 'copy B: every request for pages only it has written was answered (%s)' % (na[0][:140] if na else 'no open one'))
    st = [l for l in lb if "the frame timer's step put back as" in l]
    v.check(not st, "copy B: the frame timer's step is the live frame's after the repair (%s)" % (st[0][:140] if st else 'yes'))
    return v.ok, v.lines


def check_mp_rb_resync_camshown(a, out):
    """13 Dec (RP6 vs Pixel FFA: "the camera on pixel has disconnected from the player"): every fighter's camera controller holds a per-viewer byte, +0x125 "this is
    the on-screen camera". The first resync the Pixel applied patched its own controller's line with the host's copy (where that fighter is not on screen): 1 -> 0, and
    the Pixel's camera stopped following its fighter for the rest of the battle. Two copies (mp_diverge.py ffa lan, rollback on, 60 s), copy B's fighter drifts for 40
    B asks for a resync at frame 700 (PSPRECOMP_ROLLBACK_RESYNC_AT=700) and learns no by-design lines (test aid PSPRECOMP_ROLLBACK_TEST_NOLEARN=1), both B only, as on the Pixel where every learning was postponed while split; the on-screen byte differs between the copies by design, so that resync
    patches it. ROLLBACK_CORRUPT moves nothing in a tag battle: its fighter pointer is empty there). Passes when B applied a resync whose camera bytes line ends
    with the bytes it had before (final == before). PSPRECOMP_ROLLBACK_RS_CAMSHOWN_OLD=1 (--env) makes it fail (final == the host's)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_ROLLBACK_RESYNC_AT=700 PSPRECOMP_ROLLBACK_TEST_NOLEARN=1 PSPRECOMP_ROLLBACK_TEST_CAMPATCH=1']   # (CAMPATCH, 28 Dec: in some runs no resync ever brought that line)
    subprocess.run(cmd, capture_output=True, text=True)
    lb = log_lines(os.path.join(out, 'run_B.log'))
    done = [l for l in lb if re.search(r'\[ROLLBACK\] resync from the state after frame \d+: done', l)]
    v.check(bool(done), 'copy B applied a resync (%s)' % (done[0][:110] if done else 'none'))
    cam = [re.search(r'before \[([\d ]*)\] patched \[([\d ]*)\] final \[([\d ]*)\]', l) for l in lb if 'on-screen camera bytes (+0x125)' in l]
    cam = [m for m in cam if m]
    v.note('camera byte lines: %s' % '; '.join('before %s patched %s final %s' % m.groups() for m in cam[:4]))
    v.check(bool(cam), 'the resync logged the camera controllers\' on-screen bytes')
    v.check(cam and any(m.group(1) != m.group(2) for m in cam), 'the patch would change at least one on-screen byte (the case the fix is for)')
    v.check(cam and all(m.group(1) == m.group(3) for m in cam), 'after every resync each on-screen byte is as this copy had it (final == before)')
    return v.ok, v.lines


def check_mp_rb_resync_fxheap(a, out):
    """28 Dec (mp_rb_resync_camshown, once in the regression: bad calls and a freeze seconds after a resync): the effect engine heap (every playing effect's instance and
    particles, 1 MB host block) was not in the resync's list of per-copy heaps, so the host's words went into this copy's other effects; a particle drew a step its animation
    does not have and that draw's list ran over all memory. Two copies (mp_diverge.py ffa lan, rollback on, 60 s), B asks for a resync every 100 frames
    (PSPRECOMP_ROLLBACK_TEST_RS_EVERY) and stops at such a draw (PSPRECOMP_TEST_ANMTRAP). Passes when B applied resyncs, some met differing lines of that heap and left them,
    and no draw was stopped. PSPRECOMP_ROLLBACK_RS_FXBLOCK_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_TEST_ANMTRAP=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_ROLLBACK_TEST_RS_EVERY=100 PSPRECOMP_ROLLBACK_TEST_NOLEARN=1']
    subprocess.run(cmd, capture_output=True, text=True)
    logs = {s: log_lines(os.path.join(out, 'run_%s.log' % s)) for s in 'AB'}
    done = [l for l in logs['B'] if re.search(r'\[ROLLBACK\] resync from the state after frame \d+: done', l)]
    v.check(len(done) >= 3, 'copy B applied at least 3 resyncs (%d)' % len(done))
    heap = [re.search(r'\[FXHEAP\] effect engine heap 0x[0-9A-F]+: \d+ B at 0x([0-9A-F]+)', l) for l in logs['B']]
    heap = next((m.group(1) for m in heap if m), '')
    left = [l for l in logs['B'] if heap and 'handle-heap block %s..' % heap in l]
    v.check(bool(left), 'a resync met other effects of the host in the effect engine heap at %s and left this copy its own (%d)' % (heap or '?', len(left)))
    mixed = [l for l in logs['B'] if 'RSINV' in l and 'handle-heap blocks patched' in l]
    v.check(not mixed, 'no resync put the host\'s effects into this copy\'s heap (%s)' % (mixed[0][:120] if mixed else 'none'))
    recs = [l for l in logs['B'] if 'RSINV' in l and 'effect play records' in l]
    v.check(not recs, 'no resync took the host\'s count of free effect play records over this copy\'s list (%s)' % (recs[0][:150] if recs else 'none'))   # (PSPRECOMP_ROLLBACK_RS_FXREC_OLD=1 makes it fail)
    bad = [l for s in 'AB' for l in logs[s] if '[ANMTRAP] obj' in l or (l.startswith('[LOOKUP_MISS] addr') and '0xDEADBEEF' not in l)]
    v.check(not bad, 'no broken draw and no bad call (%s)' % (bad[0][:120] if bad else 'none'))
    return v.ok, v.lines


def check_mp_rb_resync_models(a, out):
    """29 Dec (mp_rb_resync_fxheap froze once in the regression, then in 3 of 19 runs): with the fighters' models at other addresses on the host (loads that finish in another order), a
    resync wrote the host's words of another model into this copy's: 257 motions, playing number 1026, and the next draw walked motions that do not exist for ever. Two copies
    (mp_diverge.py ffa lan, rollback on, 60 s), B's model blocks are 64 KB bigger (PSPRECOMP_TEST_MODEL_PAD), so all of them lie elsewhere, and B asks for a resync every 100 frames.
    Passes when B applied resyncs, left such blocks alone in each and played on. PSPRECOMP_ROLLBACK_RS_MODELBLK_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_ROLLBACK_WATCHDOG=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env), '--env-b',
           'PSPRECOMP_ROLLBACK_TEST_RS_EVERY=100 PSPRECOMP_ROLLBACK_TEST_NOLEARN=1 PSPRECOMP_TEST_MODEL_PAD=65536']
    subprocess.run(cmd, capture_output=True, text=True)
    lb = log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('test: a model block of' in l for l in lb), 'test: copy B has its models at other addresses')
    done = [l for l in lb if re.search(r'\[ROLLBACK\] resync from the state after frame \d+: done', l)]
    v.check(len(done) >= 3, 'copy B applied at least 3 resyncs (%d)' % len(done))
    kept = [l for l in lb if 'model blocks left whole' in l]
    v.check(len(kept) >= 3, 'the resyncs left the model blocks alone that are others on the host (%d)' % len(kept))
    mixed = [l for l in lb if 'RSINV' in l and 'model blocks patched' in l]
    v.check(not mixed, 'no resync put the host\'s words into another model (%s)' % (mixed[0][:120] if mixed else 'none'))
    stuck = [l for l in lb if '[WATCHDOG] no root pass' in l]
    v.check(not stuck, 'copy B never stood still (%s)' % (stuck[0][:80] if stuck else 'ok'))
    return v.ok, v.lines


def check_mp_rb_resync_bones(a, out):
    """29 Dec (four devices, NT models on three of them: "desync on frame 1", then broken models on the phone): a fighter's upper body bone list (+0xA00) comes from this copy's own
    model file. It was compared (different from frame 0 on) and a resync wrote the host's longer list over a model without those bones. Two copies (mp_diverge.py ffa lan, rollback on,
    40 s), A's lists are one bone shorter (PSPRECOMP_TEST_BONE_LIST), B asks for a resync every 100 frames. Passes when no frame differs and every resync kept B's lists.
    PSPRECOMP_ROLLBACK_RS_BONES_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '40', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TEST_BONE_LIST=1', '--env-b',
           'PSPRECOMP_ROLLBACK_TEST_RS_EVERY=100 PSPRECOMP_ROLLBACK_TEST_NOLEARN=1']
    subprocess.run(cmd, capture_output=True, text=True)
    la, lb = (log_lines(os.path.join(out, 'run_%s.log' % s)) for s in 'AB')
    v.check(any('upper body bones instead of' in l for l in la), 'test: copy A has shorter bone lists')
    so = [m for m in (re.search(r'so far: frames compared (\d+), mismatched (\d+)', l) for l in lb) if m]
    v.check(bool(so) and int(so[-1].group(1)) > 300 and so[-1].group(2) == '0', 'copy B: no frame differs (%s)' % (so[-1].group(0) if so else 'nothing compared'))
    done = [l for l in lb if re.search(r'\[ROLLBACK\] resync from the state after frame \d+: done', l)]
    kept = [l for l in lb if 'upper body bone lists kept' in l]
    v.check(len(done) >= 2 and len(kept) == len(done), 'copy B: every resync kept its own bone lists (%d of %d)' % (len(kept), len(done)))
    return v.ok, v.lines


def check_mp_rb_out_catchup(a, out):
    """30 Dec (tag battles with a repair every 150 frames: up to 12 of 20 refused after the second knock-out): nobody waits for the copy of a player who is out of the match, so its hitches
    added up and it watched seconds late, past the host's undo records. Two copies at real speed (mp_diverge.py team2 lan, rollback on); B's fighter falls at 20 s, B stalls 6 s at frame 760.
    Passes when B is level again 7 s later and no frame differs. PSPRECOMP_TTLOCK_CATCHUP_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_HEAL=3'] + list(a.env_extra)   # (30000 HP: the match must not end before the frames read below)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'lan',
           '--slow', 'none', '--secs', '45', '--kolist', 'slot0:10,slot1:20', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_TTRB_TEST_STALL=760:6000 PSPRECOMP_TEST_TS_LOG=20']
    # real speed: fast-forward drives only the copy at 30 fps, which then runs away from the other
    subprocess.run(cmd, capture_output=True, text=True, env={**os.environ, 'MP_BATTLE_FF': '1'})
    lb = log_lines(os.path.join(out, 'run_B.log'))
    v.check(any('test: stall of 6000 ms' in l for l in lb), 'test: copy B stalled')
    lead = {int(m[1]): float(m[2]) for m in (re.search(r'frame (\d+): time sync: lead (-?[\d.]+) frames', l) for l in lb) if m}
    v.check(min(lead.values(), default=0) < -30, 'test: copy B fell behind (%.0f frames)' % min(lead.values(), default=0))
    late = [x for f, x in lead.items() if 1160 <= f <= 1200]
    v.check(bool(late) and min(late) > -8, 'copy B is level again at frame 1160 to 1200 (%s)' % ' '.join('%.0f' % x for x in late))
    so = [m for m in (re.search(r'so far: frames compared (\d+), mismatched (\d+)', l) for l in lb) if m]
    v.check(bool(so) and int(so[-1].group(1)) > 800 and so[-1].group(2) == '0', 'copy B: no frame differs (%s)' % (so[-1].group(0) if so else 'nothing compared'))
    return v.ok, v.lines


def check_mp_rb_resync_xas(a, out):
    """29 Dec (repairs every 100 frames, 5 of 8 free-for-alls split at 1050..1273 on five different fields): a sync repair went back over the release of a knocked-out fighter's assist. The
    memory held the assist again, the tag code's own list did not, so a second one was made and the first stayed on the stage for good. Two copies (mp_diverge.py ffa lan, rollback on, 80 s);
    copy B asks for one repair at frame 1030 and applies it 60 frames later (TEST_RS_HOLD), so the release (frame 1050) lies in between. Passes when the repair put the list back and no frame differs.
    PSPRECOMP_ROLLBACK_XAS_SET_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NETSYNC_WIDE=1', 'PSPRECOMP_NETSYNC_WIDE_NOLOCK=1'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--secs', '80', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_ROLLBACK_RESYNC_AT=1030 PSPRECOMP_ROLLBACK_TEST_RS_HOLD=60']
    subprocess.run(cmd, capture_output=True, text=True)
    lb = log_lines(os.path.join(out, 'run_B.log'))
    v.check(any(re.search(r'\[ROLLBACK\] resync from the state after frame \d+: done', l) for l in lb), 'test: copy B repaired itself')
    v.check(sum('released (its master is down)' in l for l in lb) >= 2, 'test: assists were released')
    if not any('PSPRECOMP_ROLLBACK_XAS_SET_OLD' in e for e in a.env_extra): v.check(any('a restore put the assists back as they were' in l for l in lb), 'the repair went back over a release and put the list back')
    so = [m for m in (re.search(r'so far: frames compared (\d+), mismatched (\d+)', l) for l in lb) if m]
    split = next((l for l in lb if 'DESYNC at frame' in l), '')   # (mp_diverge.py ends the run at a split, before the next "so far" line)
    v.check(not split, 'the copies stayed equal (%s)' % (split[:110] or 'no split'))
    v.check(bool(split) or (bool(so) and int(so[-1].group(1)) > 1300), 'test: the fight went on past the next fighter\'s entrance (%s)' % (so[-1].group(0) if so else 'nothing compared'))
    return v.ok, v.lines


def check_mp_rb_intro_replay(a, out):
    """11 Dec (ffa_rb_100 after the KO-mark fix, split at frame 1343: fighter0 +0x10D8 0 vs 2.0f): a called-in fighter's intro line (intro_load / intro_play /
    intro_free, host-side work on the sound objects at timers the rollback host state keeps) was replayed by a re-simulation that crossed its frame ("intro line
    length 0.00 s", played twice) and the copies came out apart. The frames around those timers are now delivered strictly (every earlier word real, no
    re-simulation pending). Two copies (tools/mp_diverge.py ffa lan, rollback on), KOLIST extra0:22 (a CPU tag-in comes with its intro line), 60 s,
    PSPRECOMP_TTRB_MISPREDICT=1 + PSPRECOMP_TTRB_MISPREDICT_INTRO=1: every frame in the intro window that is not delivered strictly is played with a wrong word
    and re-simulated. Passes when on both copies an intro line played, none played in a re-simulated pass, the strict window was logged ([TTLOCK] ... an intro
    line is due), and NETSYNC has 0 mismatches. PSPRECOMP_TTRB_INTRO_STRICT_OLD=1 (--env) makes it fail: with the rollback taken 4 frames late (MISPREDICT_DEPTH=4) a call-in's
    line plays again in the re-simulation ('intro line length 0.00 s', 'playing (in a re-simulated pass)'), as in the 11 Dec frame-1343 split.
    29 Dec: the timer's own frame was still guessed when the other player's word was late, so the test holds that word back for 50 ms (and a frame guessed then gets a
    wrong word). PSPRECOMP_TTRB_STRICT_GUESS_OLD=1 makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_TTRB_MISPREDICT=1', 'PSPRECOMP_TTRB_MISPREDICT_INTRO=1', 'PSPRECOMP_TTRB_MISPREDICT_DEPTH=4'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--kolist', 'extra0:22', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.note('mp_diverge rc %d (a result is not required)' % r.returncode)
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        plays = [l for l in lines if l.startswith('[TAGTEAM] intro line playing')]
        replays = [l for l in plays if 're-simulated' in l]
        v.check(len(plays) >= 1, 'copy %s: an intro line played (%d)' % (side, len(plays)))
        v.check(not replays, 'copy %s: no intro line played in a re-simulated pass (%d)' % (side, len(replays)))
        v.check(any("an intro timer's own" in l for l in lines), 'copy %s: the late word in the line\'s own frame was tried' % side)
        v.check(any('an intro line is due' in l for l in lines), 'copy %s: the intro window was delivered strictly ([TTLOCK] ... an intro line is due)' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_floorq_miss(a, out, mode='team2', junk='CF1F00CC', more=()):
    """11 Dec (rollback QA, 2v2 internet, split fighter0.block300 at frames 751-755 while slot 0 was rebuilt): a fighter's ground step FUN_0883B470 asks the floor
    query FUN_088976E4 with a fresh 0x30-byte struct on its stack and copies its floor attributes to actor +0x3C4..+0x3C7. On a miss (no floor: the rebuilt
    fighter stands at (0,0,0) until the rebuild finishes) the query leaves the struct untouched, so each machine stored its own stack leftovers. Now the
    struct is cleared before those calls (framerate.cpp floorq_hook). Two copies (tools/mp_diverge.py team2 lan, rollback, no KOs, 30 s): every ground-step
    query of lock-step frames 600..603 misses on both copies (PSPRECOMP_TEST_FLOORQ_MISS=600) and copy A has other stack leftovers there
    (PSPRECOMP_TEST_FLOORQ_JUNK=CF1F00CC, --env-a). Passes when mp_diverge exits 0 and both copies checked past frame 610 with 0 NETSYNC mismatches.
    PSPRECOMP_FLOORQ_CLEAR_OLD=1 (--env) makes it fail (fighter0.block300 differs from frame 601: +0x3C4 CC1F00CC vs B's leftovers)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_TEST_FLOORQ_MISS=600', *more] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', mode, '--net', 'lan',
           '--slow', 'a', '--kolist', 'none', '--secs', '30', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TEST_FLOORQ_JUNK=' + junk]
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge: no desync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        cm = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l)] if m]
        v.check(bool(cm) and cm[-1][0] > 610 and cm[-1][1] == 0, 'copy %s: NETSYNC compared %s, mismatched %s (past the forced misses at 600..603)' % (side, cm[-1][0] if cm else '-', cm[-1][1] if cm else '-'))
    return v.ok, v.lines


def check_mp_rb_floorq_brain(a, out):
    """29 Dec (free-for-all, split extra1.brain +0x73D over a gap): the CPU brain's place record (FUN_08A95CC4) takes a flag from bit 21 of the floor query's result, also when the
    query hit nothing and left its struct as it was. As mp_rb_floorq_miss, in a free-for-all with CPU fighters and the brains compared (WIDE).
    PSPRECOMP_FLOORQ_CLEAR_OLD=1 (--env) makes it fail (extra0.brain / extra1.brain differ from frame 600 on)."""
    return check_mp_rb_floorq_miss(a, out, 'ffa', 'FFFFFFFF', ('PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_NETSYNC_WIDE=1', 'PSPRECOMP_NETSYNC_WIDE_NOLOCK=1'))


def check_mp_ttdrv_roster(a, out):
    """14 Dec (desktop / RP6 / Pixel FFA; plan step 1, issues #231 / #232 for the later steps): the lock-step's slot drivers come from the host's roster (the owner of
    each side's stage row), not from the order of retail's session (the first human of each retail party). 2 copies, mode team2, test aid
    PSPRECOMP_TTLOCK_TEST_SWAPDRV=1 swaps the session's drivers on every copy (a session order that is not the roster's). Passes when mp_fast exits 0, both
    copies log the same roster owners, and every copy's final slot drivers (`[TTDRV] ... slot drivers`) are those owners. PSPRECOMP_TTLOCK_ROSTERDRV_OLD=1
    (--env) makes it fail (the swapped drivers stay)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--n', '2', '--secs', '12',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_TTLOCK_TEST_SWAPDRV=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    owners = {}
    for side in 'AB':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        ro = [re.search(r"roster's stage-row owners (\S+) (\S+)", l) for l in ls]; ro = [m.groups() for m in ro if m]
        fd = [re.search(r'\] battle \d+: slot drivers (\S+) (\S+)', l) for l in ls]; fd = [m.groups() for m in fd if m]
        v.check(bool(ro) and '-' not in ro[0], "copy %s logged the roster's owners of both slots (%s)" % (side, ro[0] if ro else 'none'))
        v.check(bool(fd), 'copy %s logged its slot drivers' % side)
        if ro and fd:
            owners[side] = ro[0]
            v.check(fd[0] == ro[0], 'copy %s: the slots are driven by their roster owners (drivers %s, owners %s)' % (side, ' '.join(fd[0]), ' '.join(ro[0])))
    v.check(len(set(owners.values())) == 1, 'both copies agree on the owners (%s)' % owners)
    return v.ok, v.lines


def check_mp_ffa_nav(a, out):
    """16 Dec (device test, RP6: "I have to press down from add cpu team to reach done when it should be to the right"; "the Teams menu has a blank
    selection between fighters"): 2 copies, mp_menus ffa --nav-probe. After the picks (a main, no tag-in) the host walks his own row with Left x4,
    Right x4, Left x3: the cursor never stops on the tag-in's JOB field (4: no pill drawn without a tag-in) but does reach TAG-IN (3)
    (PSPRECOMP_TAGTEAM_JOBSKIP_OLD=1 fails it); then on ADD CPU TEAM (row id 100) Right goes to DONE (101) and Left back (TAGTEAM_BTNLR_OLD=1 fails it)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--n', '2',
           '--nav-probe', '--battle', '--secs', '5', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    la = log_lines(os.path.join(out, 'run_A.log'))
    mk = [i for i, l in enumerate(la) if '[EVENT] tt.state -> OK' in l]
    v.check(len(mk) >= 2, 'the probe ran (two state markers in run_A.log: %d; rc %d%s)' % (len(mk), r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-200:].replace('\n', ' | ')))
    win = la[mk[0]:mk[1] + 1] if len(mk) >= 2 else []
    fl = [(int(m.group(1)), int(m.group(2))) for l in win for m in [re.search(r'\[ONLINEMS\] ffao field (\d+) \(row id (-?\d+)\)', l)] if m]
    own = [f_ for f_, rid in fl if rid == 0]
    v.check(3 in own and 4 not in own, 'own row: Left / Right reach TAG-IN (3) and skip the empty tag-in JOB field (4) (fields %s)' % own)
    cur = [int(m.group(1)) for l in win for m in [re.search(r'ffao cursor row id (-?\d+) ', l)] if m]
    i100 = cur.index(100) if 100 in cur else None
    v.check(i100 is not None and cur[i100 + 1:i100 + 3] == [101, 100], 'ADD CPU TEAM: Right went to DONE and Left came back (cursor %s)' % cur)
    return v.ok, v.lines


def check_mp_teams_nav(a, out):
    """17 Dec (user: "in the teams menu: if im hovering over the team (like team A or B) and press left, it does nothing. it should move to the selection on the left"):
    2 copies, mp_menus teams --nav-probe (the same walk as mp_ffa_nav: a main, no tag-in; Left x4, Right x4, Left x3 on the host's own row). Roster B draws the
    TEAM pill (field 6) at the right end: Left from it goes to the field on its left (TAG-IN, 3: the empty tag-in's JOB is skipped). PSPRECOMP_TAGTEAM_TEAMLEFT_OLD=1 fails it.
    17 Dec ("have the pointer move to the selected field"): the hand stands at a different x on each field of the own row ([HAND], PSPRECOMP_TAGTEAM_HANDLOG=1);
    PSPRECOMP_TAGTEAM_FIELDHAND_OLD=1 fails that (one x: the row's left end)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2', '--my-team', 'A:0,B:1',
           '--nav-probe', '--battle', '--secs', '5', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_HANDLOG=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    la = log_lines(os.path.join(out, 'run_A.log'))
    hx = {}
    for m in (re.search(r'\[HAND\] row id 0 field (\d+): hand at (-?\d+),', l) for l in la):
        if m: hx.setdefault(int(m.group(1)), set()).add(int(m.group(2)))
    v.check(len({min(v_) for v_ in hx.values()}) >= 3, 'the hand points at each field (field -> x: %s)' % {k: sorted(v_) for k, v_ in sorted(hx.items())})
    mk = [i for i, l in enumerate(la) if '[EVENT] tt.state -> OK' in l]
    v.check(len(mk) >= 2, 'the probe ran (two state markers in run_A.log: %d; rc %d%s)' % (len(mk), r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-200:].replace('\n', ' | ')))
    win = la[mk[0]:mk[1] + 1] if len(mk) >= 2 else []
    own = [int(m.group(1)) for l in win for m in [re.search(r'\[ONLINEMS\] ffao field (\d+) \(row id 0\)', l)] if m]
    v.check(6 in own, 'own row: the cursor reached TEAM (6) (fields %s)' % own)
    v.check(any(own[i] == 6 and own[i + 1] == 3 for i in range(len(own) - 1)), 'own row: Left from TEAM went to TAG-IN (6 -> 3) (fields %s)' % own)
    return v.ok, v.lines


def check_mp_teams_nav_member(a, out):
    """17 Dec (device test: "cannot move selection from ADD CPU to READY by moving to the right"): 2 copies, Teams, the host's FIGHTERS at 3 (PSPRECOMP_TAGTEAM_TEST_FPP=3:
    a member gets ADD CPU (row id 103) beside READY (102)). mp_menus --nav-probe walks copy B to ADD CPU, Right, Left. PSPRECOMP_TAGTEAM_BTNLR2_OLD=1 fails it.
    Also (17 Dec: "teams and jobs menu has no sound effect when moving selection like retail"): every move plays the cursor sound ([MENUSE] sound 1, PSPRECOMP_TAGTEAM_MENUSE_LOG=1);
    PSPRECOMP_TAGTEAM_MENUSE_OLD=1 fails that (the pad poll's sounds were dropped)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2', '--my-team', 'A:0,B:1',
           '--nav-probe', '--battle', '--secs', '5', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_FPP=3', 'PSPRECOMP_TAGTEAM_MENUSE_LOG=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    ml = [l for l in r.stdout.splitlines() + r.stderr.splitlines() if 'member nav:' in l]
    lb = log_lines(os.path.join(out, 'run_B.log')) if os.path.exists(os.path.join(out, 'run_B.log')) else []
    ids = [int(m.group(1)) for l in lb for m in [re.search(r'\[ONLINEMS\] ffao cursor row id (-?\d+)', l)] if m]
    v.check(103 in ids, 'copy B reached ADD CPU (row id 103) (%s; probe %s)' % (ids[-8:], [l.split('member nav: ')[1] for l in ml]))
    v.check(any(ids[i] == 103 and ids[i + 1] == 102 for i in range(len(ids) - 1)), 'Right from ADD CPU went to READY (103 -> 102)')
    v.check(any(ids[i] == 102 and ids[i + 1] == 103 for i in range(len(ids) - 1)), 'Left from READY went back to ADD CPU (102 -> 103)')
    i0 = next((i for i, l in enumerate(lb) if 'ffao cursor row id 103' in l), None)
    se = [l for l in (lb[i0:] if i0 is not None else []) if '[MENUSE] sound 1' in l]
    v.check(len(se) >= 2, 'the moves on copy B played the cursor sound (%d [MENUSE] lines after ADD CPU)' % len(se))
    return v.ok, v.lines


def check_mp_ffa_mirror(a, out):
    """18 Dec (user: "FFA: why cant players pick the same fighters as other players? they should only not be able to pick the same fighter twice"): 3 copies, free-for-all,
    all pick the SAME main (--same-main; copy C on the RP6's save, PSPRECOMP_TEST_SAVE_RP6B): every copy keeps it (no [PICKRACE]), the battle has that character on three
    seats, the fighters have the same stats on every copy, no DESYNC. PSPRECOMP_TAGTEAM_FFASHARE_OLD=1 (--env) fails it (B and C give the fighter up)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    sc = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_RP6B', '~/dissidia/tt/s2/saves/rp6_1218/ms0'))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--n', '3', '--tag',
           '--same-main', '--battle', '--secs', '25', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_LOOKLOG=1'] + list(a.env_extra)), '--env-c', 'MP_SAVE=' + sc]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900); rc = r.returncode
    except subprocess.TimeoutExpired:
        rc = 'timeout'
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in 'ABC'}
    picks = {}
    for c in 'ABC':
        mm = [int(m.group(1)) for m in (re.search(r'\[FFAROSTER\] my MAIN pick: char (-?\d+)', l) for l in L[c]) if m]
        picks[c] = mm[-1] if mm else 0
        v.check(not any('[PICKRACE]' in l for l in L[c]), 'copy %s: kept the shared fighter (no [PICKRACE])' % c)
    v.check(picks['A'] > 0 and picks['A'] == picks['B'] == picks['C'], 'all three picked the same main (A %s, B %s, C %s; rc %s)' % (picks['A'], picks['B'], picks['C'], rc))
    seats = {int(m.group(2)) for m in (re.search(r'\[TEAMS\] fighter \w+ \(fid \d+, char (\d+)\) sits on seat (\d+)', l) for l in L['A']) if m and int(m.group(1)) == picks['A']}
    v.check(len(seats) >= 3, 'the battle has that character on three seats (%s)' % sorted(seats))
    for c in 'ABC':
        ob = [l for l in L[c] if "[OWNBLK] char" in l and "driver's own block" in l]
        v.check(bool(ob), "copy %s: a fighter whose side record is another player's block of the character fights with his driver's own block ([OWNBLK]; PSPRECOMP_TAGTEAM_OWNBLK_OLD fails)" % c)
    lv = [l for l in L['A'] if '[FFALV]' in l]
    v.check(bool(lv), "copy A: the other players' rows of that character do not show copy A's own save level ([FFALV]; PSPRECOMP_TAGTEAM_LVOWN_OLD fails)")
    # each copy shows another player's row at HIS level (his save, his beacon bytes 48..52), the level that player's own
    # copy shows for its own row.
    own, seen = {}, {}
    for c in 'ABC':
        for l in L[c]:
            m = re.search(r'\[FFALV\] row (\w{6}) char (\d+): Lv (\d+) \((mine|another)', l)
            if not m or int(m.group(2)) != picks['A']:
                continue
            if m.group(4) == 'mine':
                own[c] = int(m.group(3))
            else:
                seen.setdefault(c, {})[m.group(1)] = int(m.group(3))
    for c in 'ABC':
        others = sorted(own[o] for o in 'ABC' if o != c and o in own)
        got = sorted(seen.get(c, {}).values())
        v.check(len(others) == 2 and got == others and all(x > 0 for x in got), "copy %s: the other players' rows show their owners' levels (shown %s, the owners' own %s)" % (c, got, others))
    st = {c: sorted(set(m.group(1) + ':' + m.group(2) for m in (re.search(r'\[TAGTEAM\] stats (\w+): \+10A8 \d+ (\d+ \d+)', l) for l in L[c]) if m)) for c in 'ABC'}
    v.check(bool(st['A']) and st['A'] == st['B'] == st['C'], 'the extras have the same base BRV / max HP on every copy (A %s | B %s | C %s)' % (' '.join(st['A']), ' '.join(st['B']), ' '.join(st['C'])))
    # every seat's copy of the shared fighter wears its own outfit, the same on every machine ([LOOKS],
    # PSPRECOMP_TAGTEAM_LOOKLOG=1).
    looks = {}
    for c in 'ABC':
        ll = [l for l in L[c] if '[LOOKS]' in l and len(re.findall(r' c%d s\d rec\d look \d+ fl (\d+) seat (-?\d+)' % picks['A'], l)) >= 3]
        looks[c] = sorted(set('%s:%s' % (m[1], m[0]) for m in re.findall(r' c%d s\d rec\d look \d+ fl (\d+) seat (-?\d+)' % picks['A'], ll[-1]))) if ll else []
    fl = [x.split(':')[1] for x in looks['A']]
    v.check(len(fl) >= 3 and len(set(fl)) == len(fl), 'copy A: the 3 copies of char %s wear different outfits (seat:outfit %s)' % (picks['A'], ' '.join(looks['A'])))
    v.check(bool(looks['A']) and looks['A'] == looks['B'] == looks['C'], 'the outfits are the same on every copy (A %s | B %s | C %s)' % (' '.join(looks['A']), ' '.join(looks['B']), ' '.join(looks['C'])))
    for c in 'ABC':
        ds = [l for l in L[c] if '[NETSYNC] DESYNC' in l]
        v.check(not ds, 'copy %s: no desync (%d DESYNC lines%s)' % (c, len(ds), (': ' + ds[0].split('] ', 1)[-1][:80]) if ds else ''))
    return v.ok, v.lines


def check_mp_teams_mirror(a, out):
    """17 Dec (device test: "team B cannot pick fighters that are on team A"): 2 copies, Teams, A on team A, B on team B, both pick the SAME main (--same-main).
    The other team's picks are not greyed out: both register the pick, the battle has two fighters of that character (one per seat). PSPRECOMP_TAGTEAM_XTEAMDUP_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2', '--my-team', 'A:0,B:1',
           '--same-main', '--battle', '--secs', '20', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900); rc = r.returncode
    except subprocess.TimeoutExpired:
        rc = 'timeout'
    lock[1].close()
    picks = {}
    for c in 'AB':
        L = log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []
        mm = [int(m.group(1)) for m in (re.search(r'\[FFAROSTER\] my MAIN pick: char (\d+)', l) for l in L) if m and int(m.group(1)) > 0]
        picks[c] = mm[-1] if mm else 0
    v.check(picks['A'] > 0 and picks['A'] == picks['B'], 'both copies picked the same main (A %s, B %s; rc %s)' % (picks['A'], picks['B'], rc))
    LA = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    seats = {int(m.group(2)) for m in (re.search(r'\[TEAMS\] fighter \w+ \(fid \d+, char (\d+)\) sits on seat (\d+)', l) for l in LA) if m and int(m.group(1)) == picks['A']}
    v.check(len(seats) >= 2, 'the battle has that character on two seats (%s)' % sorted(seats))
    return v.ok, v.lines


def check_mp_job_drawer(a, out):
    """17 Dec (device test: "jobs menu has stuff drawn on top"): 2 copies, Teams, copy A opens a job drawer on the players screen (mp_menus --job-shot). The rows' breathing
    halo (drawn late, after everything) was drawn over the drawer: no halo-cyan pixels in the drawer's top rows (x 305-470, y 45-90 of j_A_jobdrawer*: 0 now, 581 / 956 before).
    PSPRECOMP_TAGTEAM_JOBGLOW_OLD=1 fails it. (The ADVANCED JOBS heading's own gap, JOBHDR_OLD, is in the same shot: j_A_jobdrawer_mime.)"""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2', '--my-team', 'A:0,B:1', '--tag',
           '--job-shot', '--battle', '--secs', '5', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    from PIL import Image
    for n in ('j_A_jobdrawer_A.png', 'j_A_jobdrawer_mime_A.png'):
        p = os.path.join(out, n)
        if not os.path.exists(p):
            v.check(False, '%s was taken (rc %d)' % (n, r.returncode)); continue
        im = Image.open(p).convert('RGB').resize((480, 272)); c = 0
        for y in range(45, 90):
            for x in range(305, 470):
                rr, g, b = im.getpixel((x, y))
                if b > 235 and rr < 215 and g - rr > 12: c += 1
        v.check(c < 40, '%s: no halo over the job drawer (%d cyan pixels)' % (n, c))
    return v.ok, v.lines


def check_mp_lobby_first(a, out):
    """16 Dec (device test, RP6 host, Teams: "the host was never asked how many fighters per team before the teams menu ... maybe the battle menu should
    come first while the clients are picking fighters"): 2 copies, mp_menus teams (A on team A, B on team B) to the battle. The host's Battle Lobby
    opens when his players screen is first ready, before his own pick; it closes back to the players screen, and DONE then goes straight to the battle (no second lobby).
    PSPRECOMP_TAGTEAM_LOBBYFIRST_OLD=1 / LOBBYONCE_OLD=1 fail it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2',
           '--my-team', 'A:0,B:1', '--battle', '--secs', '5', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    la = log_lines(os.path.join(out, 'run_A.log'))
    def at(pat):
        return next((i for i, l in enumerate(la) if re.search(pat, l)), None)
    op, cl, pk, dn = at(r'Teams: the Battle Lobby first'), at(r'the first Battle Lobby is closed'), at(r"is this player's own|my MAIN pick: char [1-9]"), at(r"free-for-all: DONE, the host's Battle Lobby")
    v.check(op is not None, 'host: the Battle Lobby opened first (line %s)' % op)
    v.check(op is not None and cl is not None and pk is not None and op < cl < pk, 'host: it closed before his own pick (open %s, closed %s, pick %s)' % (op, cl, pk))
    st = at(r'DONE, the Battle Lobby was set first: straight to the battle')
    v.check(dn is None and st is not None and cl is not None and st > cl, 'host: DONE went straight to the battle, no second Battle Lobby (straight %s, lobby again %s; LOBBYONCE)' % (st, dn))
    # The first Battle Lobby's rows have their text drawn (dark pixels in the rows area of the shot); two titles a frame
    # would restart the entry fade every frame and leave it blank.
    shot = os.path.join(out, 'e2_A_lobby_first_A.png'); dark = -1
    if os.path.exists(shot):
        from PIL import Image
        im = Image.open(shot).convert('RGB').crop((40, 40, 270, 220)); dark = sum(1 for p in im.getdata() if sum(p) < 300)
    v.check(dark > 1000, "host: the first Battle Lobby's rows are drawn (%d dark pixels in the rows area)" % dark)
    return v.ok, v.lines


def check_mp_oppinfo_pages(a, out):
    """16 Dec (device test, RP6: "see log for Opponent Info page, after the first page, everything was blank"): Square steps the Opponent Info page through every
    fighter; each switch frees the page's texts and builds them again on the next tick, but the freed texts' cache objects / line nodes / glyph nodes only go back to the
    text system's rings in the next two frames of its maintenance, so page 2 found the rings nearly empty (page 3 and the way back to page 1 empty) and its texts were not
    made. 2 copies, mp_menus teams with 2 CPUs, 3 Square presses on the page: the log line "[OPPINFO] built" (free nodes left in the three rings after each build) must
    show every later page leaving at least half of what page 1 left. PSPRECOMP_OPPINFO_REBUILD_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2',
           '--my-team', 'A:0,B:1', '--cpus', '2', '--cpu-teams', '0,1', '--battle', '--secs', '12', '--oppinfo', '3', '--slot', str(lock[0]), '--out', out,
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    b = [tuple(int(x) for x in m.groups()) for l in log_lines(os.path.join(out, 'run_A.log')) for m in [re.search(r'\[OPPINFO\] built: page \d+ objs \d+ tabs \d+ free cache (\d+) line (\d+) glyph (\d+)', l)] if m]
    v.check(len(b) >= 4, 'the page was built %d times (page 1 and 3 switches)' % len(b))
    if b:
        for i, t in enumerate(b[1:], 2):
            v.check(all(t[k] * 2 >= b[0][k] for k in range(3)), 'build %d left the rings (cache/line/glyph free %s) at least half of page 1 (%s)' % (i, t, b[0]))
    return v.ok, v.lines


def check_mp_oppinfo_late(a, out):
    """18 Dec (device test, 2v2: "only the host could not see all opponent info"): the host opened Opponent Info before the battle's early plan ran (no lineup yet), and the page
    kept only retail's target ("1 fighter(s) to show"). PSPRECOMP_OPPINFO_TEST_NOLINEUP=1 makes the first build find no lineup; the page must be built again with every opponent
    ("[OPPINFO] page ...: N opponent(s)" with N >= 2 after it). PSPRECOMP_OPPINFO_RETRY_OLD=1 fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2',
           '--my-team', 'A:0,B:1', '--cpus', '2', '--cpu-teams', '0,1', '--battle', '--secs', '12', '--oppinfo', '1', '--slot', str(lock[0]), '--out', out,
           '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_OPPINFO_TEST_NOLINEUP=1'] + list(a.env_extra))]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle started (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    lines = log_lines(os.path.join(out, 'run_A.log'))
    first = [l for l in lines if 'fighter(s) to show' in l]
    opp = [int(m.group(1)) for l in lines for m in [re.search(r'\[OPPINFO\] page \w+: (\d+) opponent\(s\)', l)] if m]
    v.check(bool(first), 'the first build had no lineup (the test aid: %d line(s))' % len(first))
    v.check(bool(opp) and max(opp) >= 2, 'the page was built again with the opponents (%s)' % (opp or 'none'))
    return v.ok, v.lines


def check_mp_menu_cache(a, out):
    """16 Dec (device test, RP6 / Pixel: "all menus run at 10fps and inputs are very laggy"): the players screen's layer is drawn at the output's scale
    (4x on a 1080p device); its 16-pose glow did not fit the frame cache's 64 MB (7 pictures at 4x) and a slow device saw each pose only once (cached
    only when seen twice in a row), so every frame was rasterised again (80 ms a frame on the RP6). 2 copies, mp_menus ffa --ps-idle 12 at
    PSPRECOMP_RENDER_SCALE=4 with PSPRECOMP_MENUFPS_LOG=1: after a 4 s warm-up the idle players screen rasterises at most 2 frames a second (the rest from
    the cache). PSPRECOMP_MENUCACHE_OLD=1 fails it (with PSPRECOMP_MENULATE_OLD=1 too since 16 Dec: the late-drawn hand / glow redraw only their boxes, whatever the cache does)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_RENDER_SCALE=4', 'PSPRECOMP_MENUFPS_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--n', '2',
           '--battle', '--ps-idle', '12', '--secs', '3', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    la = log_lines(os.path.join(out, 'run_A.log'))
    mk = [i for i, l in enumerate(la) if '[EVENT] tt.state -> OK' in l]
    v.check(len(mk) >= 2, 'the idle window ran (two state markers: %d; rc %d%s)' % (len(mk), r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-200:].replace('\n', ' | ')))
    st = [(float(m.group(1)), int(m.group(2)), int(m.group(3) or 100)) for l in (la[mk[0]:mk[1]] if len(mk) >= 2 else []) for m in [re.search(r'\[MENUFPS\] menu:ffao\s+ticks/s\s+([\d.]+)\s+raster\s+(\d+)(?:.*?drawn area (\d+)%)?', l)] if m]
    late = st[4:]
    v.note('menu:ffao per second (ticks, raster, drawn area %%): %s' % st)
    v.check(len(late) >= 4 and all(rr <= 2 or ar <= 25 for _, rr, ar in late), 'the idle players screen at 4x comes from the frame cache, or redraws only its animated parts, after the warm-up (raster, area per second %s)' % [(rr, ar) for _, rr, ar in late])
    lock = mp_slot()   # (a second run with MENUFPS_VERIFY=1: every frame rasterised and compared with the picture of an unchanged hash)
    if lock:
        o2 = os.path.join(out, 'verify'); c2 = list(cmd); c2[c2.index('--out') + 1] = o2; c2[c2.index('--slot') + 1] = str(lock[0]); c2[c2.index('--env') + 1] = env + ' PSPRECOMP_MENUFPS_VERIFY=1'
        subprocess.run(c2, capture_output=True, text=True); lock[1].close()
        lv = log_lines(os.path.join(o2, 'run_A.log')) if os.path.exists(os.path.join(o2, 'run_A.log')) else []
        vm = [l for l in lv if 'VERIFY MISMATCH' in l]
        v.check(bool(lv) and not vm, 'VERIFY run: no picture differs from what its unchanged hash drew (%d mismatch lines%s)' % (len(vm), ': ' + vm[0][-80:] if vm else '' if lv else ', no log'))
    return v.ok, v.lines


def menu_idle_run(a, out, v, extra=()):
    """mp_menus teams at 4x with the MENUFPS log, the Battle Lobby and the players screen idle 10 s each: (copy A's log lines, [lobby open, lobby closed,
    players screen start, end] line indexes or [] when the walk did not reach them)."""
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return [], []
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_RENDER_SCALE=4', 'PSPRECOMP_MENUFPS_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2', '--battle',
           '--lobby-idle', '10', '--ps-idle', '10', '--secs', '3', '--slot', str(lock[0]), '--out', out, '--env', env] + list(extra)
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    la = log_lines(os.path.join(out, 'run_A.log'))
    sm = [i for i, l in enumerate(la) if '[EVENT] tt.state -> OK' in l]
    lo_ = next((i for i, l in enumerate(la) if 'Teams: the Battle Lobby first' in l), None); lc_ = next((i for i, l in enumerate(la) if 'the first Battle Lobby is closed' in l), None)
    mk = [lo_, lc_] + sm[:2] if lo_ is not None and lc_ is not None and len(sm) >= 2 else []
    v.check(len(mk) >= 4, 'both idle windows ran (lobby open %s closed %s, %d state markers; rc %d%s)' % (lo_, lc_, len(sm), r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-200:].replace('\n', ' | ')))
    return la, mk


def check_mp_menu_gpu(a, out):
    """16 Dec (RP6 / Pixel: menus at 10 fps; simpleperf on the RP6's players screen: 95% of the game thread in the CPU painter, 100 ms frames; user: "all our
    menus should be on gpu"): every MenuLayer publishes a list of sprites, one per primitive, painted once and composited on the GPU (MENUGPU). The
    mp_menu_late walk (4x, MENUFPS log) plus 5 cursor moves down and back up in the Battle Lobby after its idle time: after a 4 s warm-up the idle Battle
    Lobby and players screen cost at most 2 ms of the game thread per frame, and no frame of the lobby while the cursor moves costs over 8 ms (the CPU image
    rasterised the whole lobby after every move: 25-30 ms on this host, 88 ms on the RP6). PSPRECOMP_MENUGPU_OLD=1 fails it."""
    v = Verdict()
    la, mk = menu_idle_run(a, out, v, ['--lobby-moves', '5'])
    rx = r'\[MENUFPS\] menu:%s\s.*?layer cost avg ([\d.]+) max ([\d.]+) ms'
    for nm, lo, hi in (('lobby', 0, 1), ('ffao', 2, 3)):
        st = [(float(m.group(1)), float(m.group(2))) for l in (la[mk[lo]:mk[hi]] if len(mk) > hi else []) for m in [re.search(rx % nm, l)] if m][4:]
        what = 'Battle Lobby' if nm == 'lobby' else 'players screen'
        v.note('menu:%s layer cost per second after the warm-up (avg, max ms): %s' % (nm, st))
        if nm == 'lobby':   # (one line a second: the 10 s idle first (the harness waits 1.5 s before it), then the moves (10 x 0.7 s) until the lobby closes)
            moves = st[8:]; st = st[:6]
            v.note('menu:lobby while the cursor moves (avg, max ms): %s' % moves)
            v.check(len(moves) >= 4 and max(y for _, y in moves) <= 8.0, 'no Battle Lobby frame costs over 8 ms while the cursor moves (max ms per second %s)' % [y for _, y in moves])
        v.check(len(st) >= 3 and max(x for x, _ in st) <= 2.0, 'the idle %s costs at most 2 ms a frame (sprites on the GPU; avg ms per second %s)' % (what, [x for x, _ in st]))
    return v.ok, v.lines


def check_mp_net_menu_fps(a, out):
    """16 Dec (RP6, user: "limited to 30 fps (this might be from the menu frame limiter limiting fps to 30 in network modes ...) remove it"): the menus followed
    Display > Menu Frame Cap only while nobody was connected; in a room they ran at 30. Now connected menus follow it too (not while the tag team's lock-step
    runs). 2 copies at PSPRECOMP_MENU_FPS=120, mp_menus teams --battle: on both copies the players screen runs the game logic at 120 Hz (overlay 2) and the
    battle starts on both. PSPRECOMP_NET_MENU30_OLD=1 fails it (30 Hz)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_MENU_FPS=120'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--n', '2', '--battle',
           '--ps-idle', '4', '--secs', '6', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the walk reached the battle (rc %d%s)' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-200:].replace('\n', ' | ')))
    for c in 'AB':
        la = log_lines(os.path.join(out, 'run_%s.log' % c))
        ps = next((i for i, l in enumerate(la) if 'free-for-all players screen up' in l), None)
        bt = next((i for i, l in enumerate(la) if ps is not None and i > ps and '[OVL] resident overlay id=1 (battle)' in l), None)
        rates = [l for l in (la[:ps] if ps is not None else []) if '[FPS] game logic now' in l][-1:] + [l for l in (la[ps:bt] if ps is not None else []) if '[FPS] game logic now' in l]
        last = rates[-1] if rates else ''
        v.note('copy %s: logic rate lines up to the battle: %s' % (c, [x.strip()[-45:] for x in rates]))
        v.check('now 120 Hz' in last and 'overlay 2' in last, 'copy %s: the connected players screen runs at the Menu Frame Cap (120 Hz): %s' % (c, last.strip()[-50:]))
        v.check(bt is not None, 'copy %s: the battle started (the battle overlay is loaded)' % c)
    return v.ok, v.lines


def check_sp_menu_glow(a, out):
    """28 Dec (RP6, 120 Hz: the Free-for-all screen at 94-112 fps; "the CPU FIGHTER menu shows the glow from the Done button on top of it"): the breathing row
    and Done glows were CPU bands with a new alpha every frame (a new sprite each, about 24 a frame) drawn by late(), over everything. Now GPU triangles
    under the windows. One copy (sps_menus.py, 1920x1080): idle, at most 4 new sprites a frame; with the CPU FIGHTER window open no yellow glow where Done lies
    under it. PSPRECOMP_MENUGLOW_OLD=1 (--env) fails both."""
    from PIL import Image
    v = Verdict()
    o = os.path.join(out, 'run')
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sps_menus.py'), o, '--work', os.path.abspath(a.work), '--mode', 'ffa', '--shots',
                        '--ev', 'sleep 6;tt.cpu pick 1 0;sleep 1;shot pick', '--env', 'PSPRECOMP_MENUFPS_LOG=1'] + list(a.env_extra),
                       capture_output=True, text=True, timeout=600, env={**os.environ, 'BT_WINDOW': '1920x1080', 'BT_RENDER_SCALE': '4'})
    L = log_lines(os.path.join(o, 'run_30.log'))
    end = next((i for i, l in enumerate(L) if 'tt.cpu pick' in l), 0)
    new = [int(m[1]) - int(m[2]) for l in L[:end] for m in [re.search(r'\[MENUFPS\] menu:ffao .*prims (\d+), skipped (\d+)', l)] if m][2:]
    v.check(len(new) >= 3 and max(new) <= 4, 'the idle players screen makes no sprites for its glows (new a frame, each second: %s; rc %d)' % (new, r.returncode))
    pick = os.path.join(o, 'pick.png')
    yellow = sum(1 for p in Image.open(pick).convert('RGB').crop((700, 820, 1220, 912)).getdata() if p[0] - p[2] > 30) if os.path.exists(pick) else -1
    v.check(0 <= yellow < 200, 'no Done glow over the CPU FIGHTER window (%d yellow pixels where Done lies under it)' % yellow)
    return v.ok, v.lines


def check_mp_menu_late(a, out):
    """16 Dec (device test, RP6 / Pixel: "menus still 10fps"; RP6 Battle Lobby at 4x: 8 rasters a second, 88 ms each, drawn area 100%): the hand's bob, the
    row light sweep and the players screen's breathing glow were drawn in the middle of the frame, so everything after them changed and the incremental frame
    redrew nearly the whole screen. Now MenuLayer::late() draws them last (MENULATE). 2 copies, mp_menus teams --lobby-idle 10 --ps-idle 10 at
    PSPRECOMP_RENDER_SCALE=4 with PSPRECOMP_MENUFPS_LOG=1: after a 4 s warm-up the idle Battle Lobby and players screen show at least 30 pictures a second (the hand
    and glow animate every frame, not in 8 steps) and redraw at most 25% of the layer per rasterised frame (the hand / glow boxes). PSPRECOMP_MENULATE_OLD=1 fails it."""
    v = Verdict()
    la, mk = menu_idle_run(a, out, v)
    rx = r'\[MENUFPS\] menu:%s\s+ticks/s\s+([\d.]+)\s+raster\s+(\d+) \(avg ([\d.]+).*?cached\s+(\d+)(?:.*?drawn area (\d+)%%)?'
    for nm, lo, hi in (('lobby', 0, 1), ('ffao', 2, 3)):
        st = [(float(m.group(1)), int(m.group(2)), float(m.group(3)), int(m.group(4)), int(m.group(5) or 0)) for l in (la[mk[lo]:mk[hi]] if len(mk) > hi else []) for m in [re.search(rx % nm, l)] if m][4:]
        what = 'Battle Lobby' if nm == 'lobby' else 'players screen'
        v.note('menu:%s per second after the warm-up (ticks, raster, avg ms, cached, drawn area %%): %s' % (nm, st))
        # what the user saw: the hand / glow animate in 8 steps a second ("10 fps"); now a new picture every frame, each one redrawing only the moving parts
        pics = [n + c for _, n, _, c, _ in st]; ar = [d for _, n, _, _, d in st if n > 0]
        v.check(len(st) >= 3 and min(pics) >= 30, 'the idle %s animates at the frame rate, not in 8 steps (pictures per second %s)' % (what, pics))
        v.check(len(st) >= 3 and (not ar or max(ar) <= 25), 'the idle %s at 4x redraws only its animated parts (drawn area %% per second %s)' % (what, ar))
    return v.ok, v.lines


def check_mp_ffa_dup_pick(a, out):
    """14 Dec (user: "FFA let me pick 4 of the same fighters"; "it should not allow a player to select the same fighter twice"): the 9 Dec group-picks change
    (FFAGRP) greyed out nothing on the online FFA Player Select, so one player could take the same character as main and tag-in. Now his own other row
    stays greyed out (group mates may still share). 3 copies via mp_menus ffa --tag, copy A's tag-in cursor on its own main (--main-rights 0,3,1
    --tag-rights 0,2,0). The harness itself may stop there (the greyed character cannot be taken), so its exit code is not checked. Passes when copy A
    owns two rows and their characters differ (`[TTCPU] row N (char C) is this player's own`). PSPRECOMP_TAGTEAM_FFADUP_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--pick-walk', '--main-rights', '0,3,1', '--tag-rights', '0,2,0', '--secs', '10', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)]
    subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    own = {}; la = log_lines(os.path.join(out, 'run_A.log'))
    for l in la:
        m = re.search(r"\[TTCPU\] row (\d+) \(char (\d+)\) is this player's own", l)
        if m: own[int(m.group(1))] = int(m.group(2))
    # The own Player Select opens on the row's previous fighter (A's main), which is greyed, so the tag-in may stay
    # unpicked: the rule is the grey-out itself
    mains = [int(m.group(1)) for l in la for m in [re.search(r'\[FFAROSTER\] my MAIN pick: char (\d+)', l)] if m]
    grey = [l for l in la if 'Player Select (TAG-IN) opened: greyed out' in l]
    v.check(bool(mains) and bool(grey) and str(mains[-1]) in grey[-1].split('(taken):')[-1].split(), "copy A's own main (%s) is greyed out on its tag-in Player Select (%s)" % (mains[-1] if mains else None, grey[-1].split('opened: ')[-1] if grey else 'no TAG-IN panel line'))
    v.check(len(set(own.values())) == len(own) and len(own) >= 1, "copy A's rows hold different characters (%s)" % own)
    return v.ok, v.lines


def _mp_extra_lock(a, out, mode):
    """14 Dec [EXTRAL] (user, online FFA and 2v2: the human who drives an extra "cannot lock on" / "is treated as a spectator"): the extra's lock block kept the
    override look target of its CPU set-up (+252); retail's character handler calls the L toggle only while +252 is 0, so the extra's L did nothing. Then the
    cycle's wrap put the last slot fighter back as its foe (FFA: stuck on one opponent). 3 copies via mp_menus --mode ffa --n 3 --tag / mp_fast --mode team2 --n 3, L pressed 5
    times on the copy that drives an extra (`[TTLOCK] view: chase camera on the extra this machine drives X`). Passes when every copy sees that extra's lock
    change on at least 4 presses (`[LOCKCHG] ... X: lock A->B`, A != B, one per press) and no copy logs a mismatch. PSPRECOMP_TAGTEAM_EXTRAL_OLD=1 (--env) makes the
    FFA variant fail; the 2v2 variant passes with it too (the partner's override was cleared by other code first): a guard only."""
    import socket
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    extra = ['--main-rights', '0,3,1', '--tag-rights', '4,2,1', '--pick-order', '2,0,1'] if mode == 'ffa' else []
    if mode == 'ffa':
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--battle', '--n', '3', '--tag',
               '--secs', '55', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)] + extra
    else:   # (mp_menus' team2 seats 2 copies only)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--n', '3',
               '--secs', '55', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)]
    os.makedirs(out, exist_ok=True)
    p = subprocess.Popen(cmd, stdout=open(os.path.join(out, 'mp_menus.out'), 'w'), stderr=subprocess.STDOUT, env=dict(os.environ, MP_BATTLE_FF='3'))   # (the presses below are in real time)
    logs = {c: os.path.join(out, 'run_%s.log' % c) for c in 'ABC'}
    def text(c):
        try: return open(logs[c], errors='replace').read()
        except OSError: return ''
    t0 = time.time(); drv = None; actor = None
    while time.time() - t0 < 420 and p.poll() is None and drv is None:
        for k, c in enumerate('ABC'):
            m = re.search(r'\[TTLOCK\] view: chase camera on the extra this machine drives, ([0-9A-F]{8})', text(c)) or \
                re.search(r'\[LOCALPL\] t=[\d.]+s ([0-9A-F]{8}) \(extra, char \d+\): this machine\'s local player now', text(c))
            if m: drv, actor = k, m.group(1); break
        time.sleep(1)
    v.check(drv is not None, 'a copy drives an extra (%s, %s)' % ('ABC'[drv] if drv is not None else None, actor))
    if drv is not None:
        time.sleep(6)   # the intro
        for i in range(5):
            try:
                sk = socket.create_connection(('127.0.0.1', 9760 + 8 * lock[0] + drv), 3); sk.sendall(b'B 100 120\n'); sk.recv(64); sk.close()
            except OSError as e: v.check(False, 'L press %d: %s' % (i, e))
            time.sleep(1.25)
    p.wait(); lock[1].close()
    if actor:
        own = [l for l in log_lines(logs['ABC'[drv]]) if re.search(r'\[TAGTEAM\] camera foe [0-9A-F]{8} -> %s' % actor, l)]
        v.check(not own, "copy %s: its camera never aims at the extra it drives (%d times)" % ('ABC'[drv], len(own)))
        fixes = sum('[TAGTEAM] camera foe ' in l for l in log_lines(logs['ABC'[drv]]))   # 7 with the fix, 494 with the opt-out (the slot human's foe and the extra's lock block took turns)
        v.check(fixes <= 60, "copy %s: the camera's foe is not rewritten every frame (%d times)" % ('ABC'[drv], fixes))
        for c in 'ABC':
            ls = log_lines(logs[c])
            ch = set()
            for l in ls:
                m = re.search(r'\[LOCKCHG\] t=([0-9.]+)s \S+ %s: lock ([0-9A-F]{8})->([0-9A-F]{8})' % actor, l)
                if m and m.group(2) != m.group(3): ch.add(round(float(m.group(1)) / 2.5))   # one per press (rollback re-runs log a change again)
            bad = [l for l in ls if re.search(r'\[NETSYNC\].*mismatched [1-9]', l)]
            v.check(len(ch) >= 4, 'copy %s: the extra %s changed its lock on %d press(es)' % (c, actor, len(ch)))
            wasted = [l for l in ls if re.search(r'\[EXTRAL\] .*extra %s: L pressed: lock block [0-9A-F]{8} override target [0-9A-F]{8} cleared' % actor, l)]
            v.check(not wasted, "copy %s: no L press of the extra was spent on clearing a start override (%s)" % (c, wasted[0].strip()[-90:] if wasted else 'none'))
            v.check(not bad, 'copy %s: no mismatch%s' % (c, '' if not bad else ' (' + bad[0].strip()[:120] + ')'))
    return v.ok, v.lines


def check_mp_extra_lock_ffa(a, out): return _mp_extra_lock(a, out, 'ffa')
def check_mp_extra_lock_2v2(a, out): return _mp_extra_lock(a, out, 'team2')


def check_sp_rumble(a, out):
    """14 Dec (user: "im not sure if brv attacks are making vibration but I cant feel anything"; "my assist gauge draining should not cause a vibration";
    "add sliders in settings for vibration str of each event in a submenu"). A 1v1 fast_start fight, the player taps Circle next to the CPU (place 2) every
    0.9 s with PSPRECOMP_RUMBLE_LOG=1: every "Bravery hit landed" plays both motors at 0.3+ (the old tap: the high motor alone at 0.12..0.32,
    PSPRECOMP_RUMBLE_BRV_OLD=1 fails); no "assist call" without a call (the gauge's own drain, PSPRECOMP_RUMBLE_ASSIST_OLD=1 fails). A second run with
    PSPRECOMP_RUMBLE_EVENTS=brv_landed=0 (the slider at 0%): every landed hit logs strength 0% and plays nothing."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    sc = os.path.join(out, 'script.txt')
    with open(sc, 'w') as f:
        for t in range(3000, 30000, 900):
            f.write('%d place 2\n%d tap CIRCLE 100\n' % (t, t + 100))
        f.write('31000 quit\n')
    ev = ['PSPRECOMP_RUMBLE_LOG=1', 'PSPRECOMP_RUMBLE=2'] + a.env_extra
    pm = fast_run(a, os.path.join(out, 'main'), '1v1', ev, script=sc, extra=['--strength', '1'])
    pz = fast_run(a, os.path.join(out, 'zero'), '1v1', ev + ['PSPRECOMP_RUMBLE_EVENTS=brv_landed=0'], script=sc, extra=['--strength', '1'])
    lm, lz = [log_lines(x) for x in fast_wait([pm, pz])]
    def pairs(lines):   # (event name, strength %, the played step's max motor or None) per event: the next play line within 60 ms
        evs, plays = [], []
        for l in lines:
            m = re.search(r'\[RUMBLE\] t=(\d+) ms event (.+?) \(priority [^,]*, \d+ steps, strength (\d+)%\)', l)
            if m: evs.append((int(m[1]), m[2], int(m[3])))
            m = re.search(r'\[RUMBLE\] t=(\d+) ms low ([\d.]+) high ([\d.]+)', l)
            if m: plays.append((int(m[1]), max(float(m[2]), float(m[3]))))
        res = []
        for t, name, pct in evs:
            nxt = [p for tp, p in plays if t <= tp <= t + 60]
            res.append((name, pct, nxt[0] if nxt else None))
        return res
    pm_, pz_ = pairs(lm), pairs(lz)
    land = [x for x in pm_ if x[0] == 'Bravery hit landed']
    played = [x for x in land if x[2] is not None]   # (one can be dropped while a stronger pattern plays: a hit taken at the same moment)
    weak = [x for x in played if x[2] < 0.3]
    v.check(len(played) >= 3 and not weak, 'Bravery hits landed vibrate at 0.3+ on a motor (%d landed, %d played, %d weak: %s)' % (len(land), len(played), len(weak), [x[2] for x in weak[:4]]))
    asc = [x for x in pm_ + pz_ if x[0] == 'assist call']
    v.check(not asc, 'no assist call vibration without an assist call (the gauge\'s own drain): %d' % len(asc))
    zl = [x for x in pz_ if x[0] == 'Bravery hit landed']
    v.check(len(zl) >= 3 and all(x[1] == 0 for x in zl), 'with the Bravery attack landed slider at 0%%, its events log strength 0%% (%d events)' % len(zl))
    zp = [x for x in zl if x[2] is not None and x[2] >= 0.3]
    v.check(len(zl) >= 3 and not zp, 'and play nothing (%d played)' % len(zp))
    return v.ok, v.lines


def check_sp_rumble_detect(a, out):
    """28 Dec (user: "vibration still has issues, its going off when it should not be"): the decision itself (runtime/rumble_detect.h, tests/test_rumble_detect.cpp) on
    made-up fights: refills and resets after an HP attack, fighters rebuilt in place, the assist gauge emptied without a call, EX Bursts between others, watching, and
    the rollback queue (no repeats, nothing mispredicted). --env PSPRECOMP_RUMBLE_MATCH_OLD=1 / _GAUGE_OLD / _ASSIST_OLD / _BURST_OLD / _PAID_OLD fails it."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    olds = [m.group(1) for e in a.env_extra for m in [re.match(r'PSPRECOMP_RUMBLE_(MATCH|GAUGE|ASSIST|BURST|PAID)_OLD=1', e)] if m]
    r = subprocess.run(['sh', os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tests', 'run_rumble_detect_test.sh')] + olds, capture_output=True, text=True)
    v.check(r.returncode == 0, 'test_rumble_detect %s: %s' % (' '.join(olds), ' | '.join((r.stdout + r.stderr).strip().splitlines()[-6:])))
    return v.ok, v.lines


def rumble_frames(lines):
    """[RTRACE] / [APPLY] / [RUMBLE] of a PSPRECOMP_RUMBLE_TRACE=1 run, by gameplay frame: (me per frame, {frame: [(fighter, me?, hp0, hp, brv0, brv, react, out0, out)]},
    {frame: [(attacker, amount)]}, [(frame, event)])."""
    me, cur, ch, ap, ev, pend, n = {}, None, {}, {}, [], [], 0
    for l in lines:
        m = re.match(r'\[RTRACE\] f=(\d+) (?:me (\w+)|end|(\w+)(?: ME)? hp (-?\d+)->(-?\d+) brv (\d+)->(\d+) base \d+ react \d->(\d) out (\d+)->(\d+))', l)
        if m:
            n = int(m[1])
            if m[2]:
                cur = m[2]
            elif m[3]:
                ch.setdefault(n, []).append((m[3], m[3] == cur, int(m[4]), int(m[5]), int(m[6]), int(m[7]), m[8] == '1', int(m[9]), int(m[10])))
            else:
                me[n], ap[n], pend = cur, pend, []
            continue
        m = re.match(r'\[APPLY\] actor \S+ (\w+) foe .* amount (-?\d+) .*?foe brv (\d+) -> (\d+)', l)
        if m:
            pend.append((m[1], int(m[2]), int(m[3]) - int(m[4])))
        m = re.search(r'\[RUMBLE\] t=\d+ ms event (.+?) \(priority .* f=(\d+) ', l)
        if m:
            ev.append((int(m[2]), m[1]))
    return me, ch, ap, ev


def rumble_match(v, lines, what):
    """Every [RUMBLE] event has something that happened to the followed fighter behind it, and every hit on him has an event."""
    me, ch, ap, ev = rumble_frames(lines)
    mine = {f: c for f, cs in ch.items() for c in cs if c[1]}
    reel = {}   # frame of a change: is another fighter in a hit reaction from then on (the trace shows changes only)
    for f in sorted(ch):
        for c in ch[f]:
            if not c[1]: reel.setdefault(c[0], []).append((f, c[6]))
    def reeling(f):
        return any(next((r for g, r in reversed(rs) if g <= f), False) for rs in reel.values())
    def applies(f, back, byme):
        return any((x == me.get(k)) == byme for k in range(f - back, f + 1) if me.get(k) for x, _, _ in ap.get(k, []))
    def others(f, back=2):
        return [c for k in range(f - back, f + 1) for c in ch.get(k, []) if not c[1]]
    bad = []
    for f, e in ev:
        c = mine.get(f)
        ok = True
        if e == 'Bravery hit landed':
            ok = applies(f, 1, True)
        elif e in ('Bravery hit taken', 'broken'):
            # hit while broken (nothing to lose): the game adds a bonus to the attacker without an [APPLY]; 900 and up is the break bonus, no hit
            # (a hit that pays nobody, seen 28 Dec: he reels and loses 66 each time)
            ok = applies(f, 1, False) or (bool(c) and c[6] and c[4] - c[5] >= 8) or (e != 'broken' and any(8 <= o[5] - o[4] < 900 for o in others(f, 0)) and (not c or c[6]))
        elif e in ('HP hit taken', 'KO'):
            ok = bool(c) and c[3] < c[2]
        elif e == 'HP attack landed':
            ok = bool(c) and c[4] > 0 and c[5] == 0 and (any(o[3] < o[2] or o[5] < o[4] or o[6] for o in others(f)) or reeling(f))
        elif e == 'big Bravery gain (break bonus)':
            ok = any(o[5] == 0 for o in others(f, 150))
        elif e == 'assist call':
            ok = bool(c) and c[8] & ~c[7] != 0
        if not ok:
            bad.append((f, e, c[2:] if c else None))
    v.check(bool(me) and bool(ev) and not bad, '%s: every vibration has its cause (%d events, %d without: %s)' % (what, len(ev), len(bad), bad[:3]))
    def felt(f, names):
        return any(f - 6 <= g <= f + 6 and e in names for g, e in ev)
    hits, missed = 0, []
    for f in sorted(ch):
        c = mine.get(f)
        if not c or f - 1 not in me or me[f - 1] != me[f]:
            continue
        if c[3] < c[2] and (c[6] or any(o[4] > 0 and o[5] == 0 for o in others(f, 0))):
            hits += 1
            if not felt(f, ('HP hit taken', 'KO')):
                missed.append((f, 'HP', c[2], c[3]))
        elif c[3] > 0 and c[4] - c[5] >= 8 and c[6]:
            hits += 1
            if not felt(f, ('Bravery hit taken', 'broken', 'HP hit taken', 'KO')):
                missed.append((f, 'BRV', c[4], c[5]))
    for f in sorted(ap):
        if any(x == me.get(f) and n >= 8 and lost > 0 for x, n, lost in ap[f]):   # (a foe who loses nothing: docs/vibration.md, the known gap)
            c = mine.get(f)
            if not c or c[5] - c[4] <= 8 or c[6]:
                continue   # (the gain did not show on him: capped, or he was hit in the same frame)
            hits += 1
            if not felt(f, ('Bravery hit landed', 'big Bravery gain (break bonus)')):
                missed.append((f, 'landed', c[4], c[5]))
    v.check(hits >= 3 and not missed, '%s: every hit on or by the player is felt (%d hits, %d missed: %s)' % (what, hits, len(missed), missed[:3]))


def check_sp_rumble_match(a, out):
    """28 Dec (vibration that should not be there): a 1v1 where the player attacks the CPU, with what happened to every fighter logged (PSPRECOMP_RUMBLE_TRACE=1) and
    the game's own Bravery transfers (PSPRECOMP_TAGTEAM_DMGLOG=1). Every event has its cause, every hit on or by the player has an event. The script also does what made
    false ones: the assist gauge emptied without a call (PSPRECOMP_RUMBLE_GAUGE_OLD=1 fails), Bravery refilled after an HP attack or break (PSPRECOMP_RUMBLE_MATCH_OLD=1
    fails), and a real assist call (felt)."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    sc = os.path.join(out, 'script.txt')
    full = struct.unpack('<I', struct.pack('<f', 10000.0))[0]
    with open(sc, 'w') as f:
        for t in range(3000, 26000, 900):
            f.write('%d place 2\n%d tap %s 100\n' % (t, t + 100, 'SQUARE' if t % 1800 == 1200 else 'CIRCLE') + ''.join('%d poke %s 52C>8 0\n%d poke %s 52C>C 9999\n' % (t + 500, w, t + 500, w) for w in ('player', 'cpu')))   # healed (pending damage too): nobody may end it before the assist call
        # the gauge full, then empty with nobody calling; the gauge full and a real call
        f.write('27000 home 20\n27000 poke player 52C>8 0\n27000 poke player 52C>C 9999\n28000 poke player 52C>1C %d\n29000 poke player 52C>1C 0\n' % full)
        f.write('34000 poke player 52C>1C %d\n' % struct.unpack('<I', struct.pack('<f', 7000.0))[0])   # enough for one call (5000; the gauge drains by itself): pressed until it goes through (the player may be in a hit or an EX Burst)
        f.write(''.join('%d tap L+CIRCLE 200\n' % t for t in range(35000, 46000, 1200)) + '48000 quit\n')   # (no pause here: the script clock stops with the fight)
    env = ['PSPRECOMP_RUMBLE_LOG=1', 'PSPRECOMP_RUMBLE_TRACE=1', 'PSPRECOMP_RUMBLE=2', 'PSPRECOMP_TAGTEAM_DMGLOG=1'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, out, '1v1', env, script=sc, extra=['--strength', '7'])])[0])
    rumble_match(v, lines, '1v1')
    ev = rumble_frames(lines)[3]
    calls = [f for f, e in ev if e == 'assist call']
    v.check(len(calls) == 1, 'one assist call, one vibration (the emptied gauge gives none): %d' % len(calls))
    return v.ok, v.lines


def check_mp_ffa_onlook(a, out):
    """14 Dec [ONLOOK] (user, online FFA: "kain's skin is not the one I picked"): online every fighter other than retail's two slot fighters (the extras, the tag-ins)
    wore the default outfit; the pick lives in the player's own save, which the other copies cannot see. Each player now sends his own rows' outfits (beacon
    byte 39, roster byte 54) and an extra wears its driver's. 3 copies via mp_menus ffa --tag, every copy's save wears outfit 3 (PSPRECOMP_TAGTEAM_TEST_SAVELOOK=3).
    Passes when every copy decides outfit 3 for the extra (`[LOOKPLAN] ... (asked 3)`) and no copy logs a mismatch. PSPRECOMP_TAGTEAM_ONLOOK_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--main-rights', '0,3,2', '--secs', '15', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_TAGTEAM_TEST_SAVELOOK=3'] + a.env_extra)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'mp_menus exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    for c in 'ABC':
        ls = log_lines(os.path.join(out, 'run_%s.log' % c))
        asked = re.findall(r'\[LOOKPLAN\].*\(asked (\d+)', '\n'.join(ls))
        bad = [l for l in ls if re.search(r'\[NETSYNC\].*mismatched [1-9]', l)]
        v.check(bool(asked) and all(x == '3' for x in asked), 'copy %s: the extra asks for outfit 3 (%s)' % (c, asked))
        v.check(not bad, 'copy %s: no mismatch' % c)
    return v.ok, v.lines


def check_mp_adjlv_owner(a, out):
    """11 Dec (xdev 2v2: laptop / RP6 / local): Customization > Adjust Level on the VS page. A named player's card took the lowest adjusted level of EVERY other
    machine's rows for that character; a team mate's save that had the character adjusted (the team's rows are shared) leaked into the card, so the machines
    showed different levels for one player. Now a named card uses only its owner's own rows. 3 copies via tools/mp_fast.py --mode team2 --n 3, copy A's
    save with every character adjusted to 10 (PSPRECOMP_TAGTEAM_TEST_ADJLV=10, --env-a). Passes when mp_fast exits 0 and every human card has the same
    level on every copy (`[TTVS] line-up:`, "You" read as the copy's own name). PSPRECOMP_TAGTEAM_ADJLV_OWNER_OLD=1 (--env) makes it fail (copy B: C's card L10)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--n', '3', '--secs', '15',
           '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra), '--env-a', 'PSPRECOMP_TAGTEAM_TEST_ADJLV=10']
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, MP_FPS='90'))
    lock[1].close()
    v.check(r.returncode == 0, 'mp_fast exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    seen = {}
    for side in 'ABC':
        lu = [l for l in log_lines(os.path.join(out, 'run_%s.log' % side)) if '[TTVS] line-up:' in l]
        v.check(bool(lu), 'copy %s logged its VS line-up' % side)
        if not lu:
            continue
        for m in re.finditer(r'S?P?R?\d+/([^/#|\s]+)(?:#\d+)?/L(\d+)/j\d+/pl', lu[-1]):
            who = side if m.group(1) == 'You' else m.group(1)
            seen.setdefault(who, {})[side] = int(m.group(2))
    v.check(len(seen) >= 3, 'three human cards found (%s)' % ', '.join(sorted(seen)))
    for who, lv in sorted(seen.items()):
        v.check(len(set(lv.values())) == 1, "%s's card shows one level on every copy (%s)" % (who, ', '.join('%s: L%d' % kv for kv in sorted(lv.items()))))
    return v.ok, v.lines


def check_mp_adjlv_ownrow(a, out):
    """19 Dec (user, online FFA of three: the host's Kain read "Lv60" on the players screen and every VS card; only the RP6 team mate's save had Kain at 60). Two players
    of one party both list the party's rows and each reports its OWN save's Adjust Level for every row, so a team mate's save lent its level to the other player's fighters
    on the unnamed reads (players screen, FFA VS levels, CPU base). Now every read takes only the rows the sender owns (own_mask). Three copies, mp_menus ffa --tag (C shares
    a party with A), copy C's save with every character adjusted to 10 (PSPRECOMP_TAGTEAM_TEST_ADJLV=10, --env-c). Passes when copy C listed a row it does not own with
    level 10 (the case is set up) and on every copy's VS line-up A's and B's cards are not L10 and C's are L10. PSPRECOMP_TAGTEAM_ADJLV_OWNROW_OLD=1 (--env) fails it."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '20', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra)), '--env-c', 'PSPRECOMP_TAGTEAM_TEST_ADJLV=10']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    lc = log_lines(os.path.join(out, 'run_C.log')) if os.path.exists(os.path.join(out, 'run_C.log')) else []
    sent = [m for l in lc for m in [re.search(r'\[ADJLV\] sending rows \(chars ([\d ]+)\) levels ([\d ]+)', l)] if m]
    v.check(any(len([c for c in m.group(1).split() if c != '0']) > 2 and ' 10' in ' ' + m.group(2) for m in sent), 'copy C sent the party\'s rows (more than its own two) at level 10 (%s)' % (sent[-1].group(0) if sent else 'none'))
    for side in 'ABC':
        lu = [l for l in log_lines(os.path.join(out, 'run_%s.log' % side)) if '[TTVS] line-up:' in l] if os.path.exists(os.path.join(out, 'run_%s.log' % side)) else []
        if not v.check(bool(lu), 'copy %s logged its VS line-up' % side):
            continue
        cards = [(side if m.group(1) == 'You' else m.group(1), int(m.group(2))) for m in re.finditer(r'\d+/([^/#|\s]+)(?:#\d+)?/L(\d+)/j\d+/pl', lu[-1])]
        v.check({w for w, _ in cards} >= {'A', 'B', 'C'}, 'copy %s: cards of A, B and C (%s)' % (side, cards))
        bad = [(w, lv) for w, lv in cards if (lv == 10) != (w == 'C')]
        v.check(not bad, "copy %s: only C's cards at C's adjusted level 10 (wrong: %s)" % (side, bad or 'none'))
    return v.ok, v.lines


def check_mp_link_cycle(a, out):
    """9 Dec (branch link-queue): after an online match the Group Battle app must come back (ready barrier done), the host can Disconnect and make a room again, and a
    rematch starts, with NO rescue (tools/link_cycle_test.py: 2 cycles of --kind rematch, then 2 of --kind leave; fails on `[LINKQUEUE] BAD`, the old `[POSTBATTLE]` /
    `[LEAVEWATCH]` / `[REMATCHLINK]` rescue lines, a NETSYNC mismatch or a stuck app). The case: a match with a mid-battle KO runs retail's finish twice, the second net-owner
    pop wrote 0 into the net object. PSPRECOMP_LINKQUEUE_OLD=1 (--env): no fix and the rescues back, so the BAD line / rescue lines fail the check."""
    v = Verdict()
    for kind in ('rematch', 'leave'):
        d = os.path.join(out, kind)
        os.makedirs(d, exist_ok=True)
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'link_cycle_test.py'), '--work', os.path.abspath(a.work), '--kind', kind, '--cycles', '2',
               '--slot', str(lock[0]), '--out', d] + (['--env', ' '.join(a.env_extra)] if a.env_extra else [])
        pr = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        lock[1].close()
        v.check(pr.returncode == 0, '%s x2: every cycle came back / started again without a rescue (rc %d)%s' % (kind, pr.returncode, '' if pr.returncode == 0 else ': ' + pr.stdout[-300:].replace('\n', ' | ')))
    return v.ok, v.lines


def check_ffa_dupteam(a, out):
    """Free-for-all single player: the human's main and tag-in picked as the SAME character (test aid TEST_FFAP1=24,24) -> the tag-in is dropped ([FFA] player P1 (you): main 24, tag-in 0),
    retail's Group Battle blocks the same character twice on a team too (7 Dec). PSPRECOMP_TAGTEAM_DUPTEAM_OFF=1 (--env): old, the tag-in stays 24. The test aid goes through the real
    setter dissidia_tagteam_ffa_p1_set (the menus' pickers have their own guard: tagteam_menu.cpp dupteam_off(), not headless)."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_TEST_FFAP1=24,24,0,0'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 10, player='kain')])[0])
    p1 = [l for l in lines if l.startswith('[FFA] player P1 (you)')]
    v.note(p1[-1] if p1 else 'no [FFA] player P1 line')
    v.check(bool(p1) and p1[-1].endswith('main 24, tag-in 0'), 'main and tag-in picked as the same character: the tag-in is dropped (one team never has a character twice)')
    return v.ok, v.lines


def check_sp_group_regress(a, out):
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'tt_sp_regress.py'), '--work', os.path.abspath(a.work), '--out', out] + [x for kv in a.env_extra for x in ('--env', kv)], capture_output=True, text=True)
    return r.returncode == 0, (r.stdout + r.stderr[-1500:]).splitlines()


def check_ffa_park_callin(a, out):
    """Issue #206 (9 Dec, FFA single player: "all fighters defeated but the game did not end", then "another enemy tagged in but invisible"): the pending 4 s park of a fallen CPU slot fighter
    was held back (the human's lock named the body) past the tag-in's call-in, then fired on the NEWCOMER: alive at 5000,5000 = an invisible enemy, the match never ended. Test aids:
    KOLIST_NAT cpu:6 (the CPU slot's KO), CALLIN_DELAY 6, TEST_PARKHOLD 12 (the park waits 12 s more). Run at 1000 fps and 30 fps; the newcomer must stay on the stage (no 'fallen extra <body> leaves
    the stage' after the slot call-in into it, [PARKCANCEL] line). PSPRECOMP_TAGTEAM_PARKCANCEL_OLD=1 (--env) makes it fail."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_KOLIST=cpu:6', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=6', 'PSPRECOMP_TAGTEAM_TEST_PARKHOLD=12'] + a.env_extra
    ps = [fast_run(a, os.path.join(out, 'fps%d' % f), 'ffa4', env, 36, fps=f) for f in (1000, 30)]
    for f, lg in zip((1000, 30), fast_wait(ps)):
        lines = log_lines(lg)
        cin = [(float(m.group(1)), m.group(2)) for l in lines for m in [re.search(r'\[TAGTEAM\] t=([\d.]+)s slot call-in: \S.* into ([0-9A-F]{8})', l)] if m]
        v.check(bool(cin), '%d fps: the CPU slot fighter\'s tag-in came into the slot (%s)' % (f, cin[:1]))
        if not cin:
            continue
        t0, body = cin[0]
        late = [l for l in lines if re.search(r'fallen extra %s leaves the stage' % body, l) and float(re.search(r't=([\d.]+)s', l).group(1)) > t0]
        v.check(not late, '%d fps: the newcomer in %s is not parked off the stage after its call-in (%s)' % (f, body, late[0].strip() if late else 'none'))
    return v.ok, v.lines


def check_trap_after_finish(a, out):
    """Stage Banish Trap after a mid-battle KO (7 Dec, RP6 + Deck online FFA: "their player Lightning is falling into the banish trap but not being affected"; the old "after ANY tag-in the traps no
    longer affect the human"). Free-for-all, the CPU slot fighter is KO'd by HP 0 at 24 s (retail KO chain: a finish phase, tag-in comes later); the SURVIVING slot fighter, the human (an idle pad: no AI to walk off), is then put on the trap floor at 34 s.
    Retail's finish machine (FUN_08B05F90, first state) tore down both slot fighters' stage-trap machines (+0x800, state 5 = ended), the survivor kept the dead one: no drain, no pull back, floating
    at y -10 in script 101. Checks: the finish ran ([KOCAM] mid-battle KO), the survivor's machine is not ended after it ([TRAPSM] after the finish), and the trap takes him (machine state 1 after the
    placement). PSPRECOMP_TAGTEAM_SLOTTEARDOWN_OLD=1 (--env) makes it fail."""
    v = Verdict()
    secs = 62
    for attempt in (1, 2):
        d = os.path.join(out, 'run%d' % attempt)
        env = ['PSPRECOMP_TAGTEAM_TRAPLOG=1', 'PSPRECOMP_TAGTEAM_TRAPMOD=4', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:24', 'PSPRECOMP_TAGTEAM_TRAPPLACEX=100:34:25.5,12,-25.5'] + a.env_extra
        lines = log_lines(fast_wait([fast_run(a, d, 'ffa4', env, secs, player=31, extra=('--stage', '16'))])[0])
        ko, _ = first_t(lines, r'\[KOCAM\] t=([\d.]+)s .*mid-battle KO of slotC')
        put, _ = first_t(lines, r'\[TRAP\] t=([\d.]+) fighter 100 ')
        sts = [float(m.group(1)) for l in lines for m in [re.search(r'^\[STATE\] t=([\d.]+)s', l)] if m]
        if ko is not None and put is not None and sts and sts[-1] >= put + 8.0:   # (a loaded host runs fewer frames in the same wall seconds: the trap needs ~2 s to take him)
            break
        v.note('attempt %d: %s; %s' % (attempt, 'no mid-battle KO of the CPU slot fighter' if ko is None else 'the survivor was not placed' if put is None else 'the fight ended too early after the placement', 'retrying with more time' if attempt == 1 else 'giving up'))
        secs = int(secs * 1.6)
    if not v.check(ko is not None and put is not None and sts and sts[-1] >= put + 8.0, 'the CPU slot fighter\'s mid-battle KO (finish phase) happened and the human was put on the trap floor ([KOCAM] mid-battle KO of slotC, [TRAP] fighter 100 put at)'):
        return v.ok, v.lines
    fin = [l for l in lines if re.search(r'\[TRAPSM\] t=[\d.]+s after the finish: slot 0 .*alive', l)]
    v.check(bool(fin) and 'ENDED' not in fin[0], 'after the finish the surviving slot fighter (the human)\'s stage-trap machine is not ended (%s)' % (fin[0].split('machine at')[1].strip() if fin else 'no [TRAPSM] after the finish line'))
    st = [int(m.group(2)) for l in lines for m in [re.search(r'\[TRAPSM\] t=([\d.]+) machine \S+ fighter \S+ \(slotH\) active \d state (\d)', l)] if m and float(m.group(1)) >= put]
    v.check(1 in st, 'the trap takes the human (the survivor) put on its floor (machine state 1 after the placement; states seen %s)' % (sorted(set(st)) if st else 'none'))
    return v.ok, v.lines


def check_mp_team_stale_ffa(a, out):
    """Online Team 2v2 whose host has an old Free-for-all saved as its lobby (settings.ini tagteam_lobby, as after an earlier online FFA): the host picks Team 2 vs 2 in the room (tools/mp_menus.py,
    the real menus) and the battle must run the TEAM logic on both copies: the host's lobby is mode 1 ([LOBBY] host: mode 1) and the setup block says g_ffa 0 / custom-FFA 0 (9 Dec, user list "FFA
    behaviour appearing in online 2v2": FFA HUD layout, CPUs of one team fighting; cause: the mode choice was dropped after a first online match, fixed 5 Dec by the room-host flow).
    PSPRECOMP_TAGTEAM_ONLINEFLOW_OLD=1 (--env) is the old flow. 16 Dec: with the Teams preset the host's lobby is mode 3 + preset and both copies build two teams of two;
    TEAMSPRESET_OLD runs keep the old mode 1 / g_ffa 0 / no [FFA] expectations. Both teams' reserve rows (KO order) show the CPU seats' tag-ins
    (TAGTEAM_RESALL_OLD=1 fails it)."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['MP_INI=tagteam_lobby=3,4,0,9,0,0,0,0,1,0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--battle', '--secs', '12', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the two-copy Team 2v2 with a stale FFA lobby reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    preset = not any('TEAMSPRESET_OLD' in e or 'OWNTEAMS_OLD' in e for e in a.env_extra)
    first = None
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        if preset:   # Team 2 vs 2 is the Teams mode with a preset (lobby mode 3, the FFA engine with teams), so the stale FFA must give way to the preset's two teams of two
            if side == 'A':
                v.check(any('[ONLINEMS] chosen: mode 3 size 4 (Team 2 vs 2)' in l for l in lines) and any('[LOBBY] Teams preset: Team 2 vs 2' in l for l in lines), "the host's lobby is the Team 2 vs 2 preset, not the stale Free-for-all")
            lay = [m.group(1) for l in lines for m in [re.search(r'\[TEAMS\] 4 players, 2 teams: ([\d,]+)', l)] if m]
            v.check(bool(lay) and lay[0].split(',').count('0') == 2 and lay[0].split(',').count('1') == 2, 'copy %s: the battle builds two teams of two (%s)' % (side, lay[0] if lay else 'none'))
            if lay:
                if first is None: first = lay[0]
                else: v.check(lay[0] == first, 'copy %s: the same layout as copy A' % side)
            ko = [l for l in lines if 'KO order shown:' in l]
            rws = re.findall(r'\| TEAM ([A-F]):((?: [^|\s]+)*)', ko[-1]) if ko else []
            v.check(len([t for t, nm in rws if nm.strip()]) >= 2, "copy %s: both teams' reserve rows show the CPU seats' tag-ins (%s)" % (side, ko[-1].split('shown:')[-1].strip() if ko else 'no KO order line'))
            continue
        sb = [l for l in lines if '[TAGTEAM] setup block:' in l]
        v.check(bool(sb) and all('custom-FFA 0 g_ffa 0' in l for l in sb), 'copy %s: every setup block runs the team logic (custom-FFA 0 g_ffa 0; %d blocks)%s' % (side, len(sb), '' if not sb else ': ' + sb[-1][-90:]))
        if side == 'A':
            hl = [l for l in lines if l.startswith('[LOBBY] host: mode')]
            v.check(bool(hl) and all(l.startswith('[LOBBY] host: mode 1 ') for l in hl), 'the host\'s lobby is Team 2 vs 2 (%s)' % (hl[-1][:50] if hl else 'no [LOBBY] host line'))
        ffa = [l for l in lines if l.startswith('[FFA]')]
        v.check(not ffa, 'copy %s: no [FFA] line in a team battle (%d)' % (side, len(ffa)))
    return v.ok, v.lines

def check_ffa_jobs(a, out):
    """10 Dec (ffa-offline-jobs): the single player Free-for-all has the online players screen's JOB per fighter. Test aid TEST_FFAJOBS="P1 main,tag;P2;P3;P4" (3 = Thief for P1's main, 14 = Ninja
    for P2's main, 16 = Random): the team records carry the jobs ([FFAJOB] team record ...), the Thief's start bonus ([JOBFX] job 3 EX 0 -> 5000) and the Ninja's (assist filled) are applied, and
    a random CPU job is resolved. PSPRECOMP_TAGTEAM_FFAJOB_OFFLINE_OLD=1 (--env) = the old offline FFA: no job lines, the check fails."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_TEST_FFAJOBS=3,0;14,0;16,16;16,16', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,0;24,0;9,0', 'PSPRECOMP_TAGTEAM_TEST_FFAP1=28,29'] + a.env_extra   # (P1 else Random: now and then P2's 31, and this path keeps a job per character)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 14, player='kain')])[0])
    rec = [l for l in lines if l.startswith('[FFAJOB] team record')]
    v.note(' | '.join(rec[:4]) if rec else 'no [FFAJOB] team record line')
    v.check(any('job 3' in l for l in rec), "the human's chosen job (Thief) is in his team record")
    # The job bonuses now come from retail's own job path (qol-jobs, #197): the record carries the job, retail applies
    # it
    v.check(any('job 14' in l for l in rec), "a CPU's chosen job (Ninja) is in its team record")
    return v.ok, v.lines

def check_cpu_downed_target(a, out):
    """9 Dec (vb-b; user 7 Dec: "CPUs must not lock on to downed players"): FFA 4, 2v2 and 3v3 with a fighter KO'd at 8 s (tag-in 15 s later / a fallen extra lying 4 s): from then on no CPU-driven fighter's
    foe word, target word or lock answer may name a downed / dead / held / parked fighter for 2 ticks ([TGTAUDIT] lines come from tgt_audit(), measured BEFORE aim_fix runs in the tick). PSPRECOMP_TAGTEAM_TGTAUDIT=0 turns the audit off."""
    v = Verdict()
    runs = [(m, fast_run(a, os.path.join(out, m), m, ['PSPRECOMP_TAGTEAM_KOLIST=%s' % ko, 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=15'] + a.env_extra, 40)) for m, ko in (('ffa4', 'cpu:8'), ('2v2', 'enemy2:8'), ('3v3', 'enemy2:8'))]
    for (m, _), lg in zip(runs, fast_wait([r for _, r in runs])):
        lines = log_lines(lg)
        v.check(any('[KOLIST]' in l for l in lines), '%s: the KO happened' % m)
        bad = [l for l in lines if '[TGTAUDIT]' in l and 'cleared' not in l]
        fin = [float(m[1]) for m in (re.search(r'\[KOEVT\] t=([\d.]+)s finish start', l) for l in lines) if m]   # the KO's own first frames: retail names the loser to the winner again each tick, aim_fix takes it back each tick
        bad = [l for l in bad if not (l.rstrip().endswith('for 2 ticks') and any(0 <= float(re.search(r't=([\d.]+)s', l)[1]) - t <= 0.2 for t in fin))]
        v.check(not bad, '%s: no CPU fighter names a downed fighter (%s)' % (m, bad[0].strip() if bad else 'none'))
    return v.ok, v.lines

def check_sp_no_human_fill(a, out):
    """11 Dec (issue #218, user: "all three rows were the player's own members, with no CPU rows: then there should be no cpu"): single player 2v2 with CPU fill on
    (test aid PSPRECOMP_TAGTEAM_TEST_SPFILL=5, no lobby walk) and a party of one own member (no clones: PSPRECOMP_TAGTEAM_CLONES=0): the enemy side still gets its
    fill CPU, the human's side gets none (no team 0 partner). PSPRECOMP_TAGTEAM_SPFILL_OLD=1 (--env) makes it fail (a CPU fill partner joins the human's side)."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TAGTEAM_CLONES=0', 'PSPRECOMP_TAGTEAM_TEST_SPFILL=5'] + a.env_extra, 12)])[0])
    v.check(any(re.search(r'\[CPUFILL\] side 1: an empty place, CPU', l) for l in lines), 'the enemy side got its CPU fill')
    part = [l for l in lines if re.search(r'\[TAGTEAM\] team 0 extra: party member [1-9]', l)]
    v.check(not part, "the human's side has no CPU partner (%s)" % (part[0].strip() if part else 'none'))
    return v.ok, v.lines

def check_sp_xas_keep(a, out):
    """11 Dec (issue #218, the invisible fighter): 2v2 with Golbez (char 8) as the human's partner, the human KO'd at 10 s (KOLIST): his slot is rebuilt as Golbez on
    the files already loaded, and the partner's old body (down) has its own assist. That assist's file release (~6 s later) listed Golbez's D_ file (213) and freed
    it under the slot fighter. Now a file of a character on the stage is kept: the [XAS] release line must say "(kept)" for an id. PSPRECOMP_TAGTEAM_XASKEEP_OLD=1
    (--env) makes it fail."""
    v = Verdict()
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '2v2', ['PSPRECOMP_TAGTEAM_KOLIST=human:10', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'] + a.env_extra, 24, extra=('--partner', '8'))])[0])
    v.check(any(re.search(r'rebuild \S+: char \d+ -> 8 ', l) for l in lines), "the human's slot was rebuilt as the partner Golbez")
    rel = [l for l in lines if re.search(r'\[XAS\] t=\S+ assist file id \d+: ', l)]
    v.check(bool(rel), 'the partner\'s assist files were released (%d line(s))' % len(rel))
    v.check(any('(kept)' in l for l in rel), "a file the slot fighter uses was kept (%s)" % (rel[0].strip() if rel else 'none'))
    return v.ok, v.lines

def check_sp_spread_hud(a, out):
    """18 Dec (user: "when spread ui is on can we move the tag team hud to the sides of the screen on ultrawide"): 2v2 in a 1280x400 window with widescreen and Spread HUD on:
    [TTSPREAD] moves your side panels / reserves left and the other side's right by the canvas's extra half width (Spread Amount 100%). A window capture is kept for a look
    (run/battle_gl_012.tga). PSPRECOMP_TAGTEAM_SPREAD_OLD=1 (--env) fails it."""
    v = Verdict()
    d = os.path.join(out, 'run')
    old = {k: os.environ.get(k) for k in ('BT_WINDOW', 'BT_WIDESCREEN', 'BT_WINDOW_SHOT')}
    os.environ.update({'BT_WINDOW': '1280x400', 'BT_WIDESCREEN': '1', 'BT_WINDOW_SHOT': '1'})
    try:
        log = fast_wait([fast_run(a, d, '2v2', ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_WIDE_HUD=1', 'PSPRECOMP_WIDE_HUD_AMOUNT=100'] + a.env_extra, 16, fps=60, extra=('--shots', '12'))])[0]
    finally:
        for k, val in old.items():
            if val is None: os.environ.pop(k, None)
            else: os.environ[k] = val
    rx = re.compile(r'\[TTSPREAD\] side panels / reserves moved by (-?[\d.]+) \(left\) (-?[\d.]+) \(right\), canvas (\d+) wide')
    rows = [m for m in (rx.search(l) for l in log_lines(log)) if m and int(m[3]) > 480]
    v.check(bool(rows), 'a wide canvas was used ([TTSPREAD] with a canvas over 480: %d)' % len(rows))
    if rows:
        l, r, w = float(rows[-1][1]), float(rows[-1][2]), int(rows[-1][3])
        half = (w - 480) / 2.0
        v.check(abs(l + half) < 1.0 and abs(r - half) < 1.0, 'the sides go to the edges (left %.1f, right %.1f, want -/+%.1f)' % (l, r, half))
    return v.ok, v.lines


def check_sp_corner_free(a, out):
    """28 Dec (user, Pixel: "the icon (slow, delay, lag) does cover the NEXT panels with a black box"): the frame rate number and the LAG / DELAY / SLOW icons stand left of the
    other teams' reserve rows. Offline Free-for-all with the icons forced on (PSPRECOMP_TEST_NETICONS) and the frame rate shown: in the picture every pixel in an icon's own colour is left of
    the rows ([TTCORNER]). PSPRECOMP_TAGTEAM_CORNER_OLD=1 (--env) fails it."""
    from PIL import Image
    v = Verdict(); _, L = sp_solo_run(a, out, 'ffa', ['--ev', 'tt.char main 15;tt.char tag 3'], ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TEST_NETICONS=1', 'PSPRECOMP_FPS_COUNTER=1'])
    rows = [m for l in L for m in [re.search(r"\[TTCORNER\] the other teams' rows start ([\d.]+) of (\d+) from the right", l)] if m]
    shot = os.path.join(out, 'run', 'battle.png')
    if not v.check(bool(rows) and float(rows[-1][1]) > 0, 'the other teams have reserve rows (%s)' % (rows[-1][0] if rows else 'no line')) or not v.check(os.path.exists(shot), 'the picture was taken'):
        return v.ok, v.lines
    im = Image.open(shot).convert('RGB'); w, h = im.size; px = im.load(); edge = w * (1 - float(rows[-1][1]) / float(rows[-1][2]))
    xs = [x for y in range(h // 2) for x in range(w) if px[x, y] in ((255, 154, 40), (255, 208, 64), (96, 200, 255), (255, 30, 30))]
    v.check(len(xs) > 100, 'the icons are on the picture (%d pixels)' % len(xs))
    v.check(bool(xs) and max(xs) < edge, 'they end left of the rows (at %d, the rows start at %.0f of %d)' % (max(xs or [0]), edge, w))
    return v.ok, v.lines


def check_vig_wide(a, out):
    """The tag team lock-on screen pulse (red-orange edges) on a widescreen picture (27 Nov TODO "target-warning effect misses the widescreen corners"): it used to be drawn
    on the centred 480 wide layer, so the wide picture's left / right edges had none. 2v2, a 1280x400 window with widescreen on, the pulse held at its peak
    (PSPRECOMP_TAGTEAM_VIG_TEST=1), a window capture: the outermost columns are tinted red-orange (r well above b) and the picture's centre-left strip outside
    the old 480 canvas is no longer the plain scene. PSPRECOMP_TAGTEAM_VIG_WIDE_OLD=1 (--env) makes it fail."""
    from PIL import Image
    v = Verdict()
    d = os.path.join(out, 'run')
    old = {k: os.environ.get(k) for k in ('BT_WINDOW', 'BT_WIDESCREEN', 'BT_WINDOW_SHOT')}
    os.environ.update({'BT_WINDOW': '1280x400', 'BT_WIDESCREEN': '1', 'BT_WINDOW_SHOT': '1'})
    try:
        fast_wait([fast_run(a, d, '2v2', ['PSPRECOMP_TAGTEAM_VIG_TEST=1'] + a.env_extra, 16, fps=60, extra=('--shots', '12'))])
    finally:
        for k, val in old.items():
            if val is None: os.environ.pop(k, None)
            else: os.environ[k] = val
    shot = os.path.join(d, 'battle_gl_012.tga')
    if not v.check(os.path.exists(shot), 'the window capture was taken'):
        return v.ok, v.lines
    im = Image.open(shot).convert('RGB')
    w, h = im.size
    def tint(x0, x1):
        px = [im.getpixel((x, y)) for x in range(x0, x1) for y in range(40, h - 70, 6)]
        return sum(p[0] - p[2] for p in px) / len(px)
    l, r, mid = tint(0, 8), tint(w - 8, w), tint(w // 2 - 200, w // 2 - 190)
    v.check(w >= 1000, 'a wide window capture (%dx%d)' % (w, h))
    v.check(l > 25 and r > 25, 'the pulse tints the real left / right edges (r-b left %.0f, right %.0f, need > 25; scene without it is about -25)' % (l, r))
    return v.ok, v.lines


# ---- Emendatus (an ISO patch mod, docs/xdelta-mods.md): installed by the game's own importer, then a fight with it on. The patch is not ours to ship. ----
EMD_ENV = {'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_NO_SAVE': '1', 'PSPRECOMP_RUMBLE': '0', 'PSPRECOMP_NO_DEVICE_RUMBLE': '1'}


def emendatus_patch(folder):
    """The newest Emendatus<month>.<day>.<year>.xdelta of folder by its date (a name without a date is the oldest), or None."""
    def date(p):
        m = re.search(r'(\d+)\.(\d+)\.(\d+)\.xdelta$', p)
        return (int(m[3]), int(m[1]), int(m[2])) if m else (0, 0, 0)
    return max(glob.glob(os.path.join(glob.escape(folder), 'Emendatus*.xdelta')), key=date, default=None)


def emendatus_setup(a, out, v):
    """Install the newest patch of PSPRECOMP_TEST_XDELTA_DIR (~/dissidia/xdelta) into <out>/mods and make <out>/ms0, the work folder's save in the mod's own save set:
    (mods, ms0), or None when the check ends here (v says SKIPPED or why it failed)."""
    patch = emendatus_patch(os.path.expanduser(os.environ.get('PSPRECOMP_TEST_XDELTA_DIR', '~/dissidia/xdelta')))
    if not patch:
        v.note('SKIPPED: no Emendatus*.xdelta on this machine')
        return None
    saves = glob.glob(os.path.join(glob.escape(os.path.abspath(a.work)), 'ms0', 'PSP', 'SAVEDATA', '*[0-9]GameData00'))
    if not saves:
        v.note('SKIPPED: no Dissidia 012 save in %s/ms0' % a.work)
        return None
    mods, ms0 = os.path.join(out, 'mods'), os.path.join(out, 'ms0')
    for d in (mods, ms0):
        shutil.rmtree(d, ignore_errors=True)
    os.makedirs(mods)
    for d in saves:
        shutil.copytree(d, os.path.join(ms0, 'PSP', 'SAVEDATA', os.path.basename(d).replace('GameData00', 'EMDTGameData00')))
    work = os.path.abspath(a.work)
    env = dict(os.environ, PSPRECOMP_MODS=mods, PSPRECOMP_MS0=ms0, PSPRECOMP_XMOD_IMPORT=patch, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy', **EMD_ENV)
    with open(os.path.join(out, 'import.log'), 'w') as f:
        try:
            rc = subprocess.run([os.path.join(work, 'build', 'psprecomp_runtime')], cwd=work, env=env, stdout=f, stderr=subprocess.STDOUT, timeout=300).returncode
        except subprocess.TimeoutExpired:
            rc = -1
    if not v.check(rc == 0 and glob.glob(glob.escape(mods) + '/*/mod.json'), '%s installed (rc %d)' % (os.path.basename(patch), rc)):
        shutil.rmtree(mods, ignore_errors=True)
        return None
    return mods, ms0


def emendatus_log(v, side, lines):
    """What every copy of an Emendatus check must show: the mod is on and nothing crashed."""
    v.check(any(re.match(r'\[XMOD\] emendatus\S*: on', l, re.I) for l in lines), '%s: the mod is on' % side)
    bad = [l for l in lines if re.search(r'\[RUN\] game process exited, code 1(32|34|35|36|39)|\[XMOD\] interpreter: .* the call is cut short', l)]
    v.check(not bad, '%s: no crash (%s)' % (side, bad[0][:140] if bad else 'none'))
    full = [l for l in lines if re.search(r'alloc\(\d+\) FAILED', l)]
    v.check(not full, '%s: no failed allocation (%d%s)' % (side, len(full), ': ' + full[0][:140] if full else ''))


def check_sp_emendatus(a, out):
    """Emendatus: the patch installs and one offline 1v1 runs with it on."""
    v = Verdict()
    s = emendatus_setup(a, out, v)
    if not s:
        return v.ok, v.lines
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), '1v1', ['PSPRECOMP_MODS=' + s[0], 'PSPRECOMP_SD_TRACE=1'] + a.env_extra, 20, extra=('--save-dir', s[1]), penv=EMD_ENV)])[0])
    emendatus_log(v, 'offline', lines)
    v.check(any(re.search(r"mode=0 dir='\w{9}EMDTExtGameData00'", l) for l in lines), "the mod asks for its second save by the right name")
    v.check(any('[TEST] battle started' in l for l in lines), 'the battle started')
    t = max([int(m[1]) / 1000 for m in (re.search(r'\[TEST\] quit at gt=(\d+)', l) for l in lines) if m], default=0)
    v.check(t >= 15, 'the fight ran (%.1f s)' % t)
    shutil.rmtree(s[0], ignore_errors=True)   # (~600 MB)
    return v.ok, v.lines


def emendatus_online(a, out, v, tool, args):
    """One two-copy online run (tool + args) with the mod on both copies; the copies' log lines, [] when it did not run (see emendatus_setup)."""
    s = emendatus_setup(a, out, v)
    if not s:
        return []
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), tool), '--work', os.path.abspath(a.work), '--out', out] + [x.replace('<ms0>', s[1]) for x in args]
    r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, PSPRECOMP_MODS=s[0], **EMD_ENV))
    v.check(r.returncode == 0, 'the battle ran in sync (%s rc %d)%s' % (tool, r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    logs = [log_lines(os.path.join(out, 'run_%s.log' % c)) for c in 'AB']
    for c, l in zip('AB', logs):
        emendatus_log(v, c, l)
    shutil.rmtree(s[0], ignore_errors=True)
    return logs


def rb_1v1_sync(lines, pre=''):
    """(ok, text): a 1v1 rollback fight's checks agreed for 900 frames or more. A difference counts although the game repairs it quietly (a resync)."""
    n = [m.groups() for m in (re.match(r'\[NETLINK\] frame (\d+): (\d+) checks agreed, .*?(\d+) rollbacks', l) for l in lines) if m]
    bad = [l for l in lines if re.match(r'\[ROLLBACK\] check at frame \d+ differs', l)]
    return bool(n) and int(n[-1][1]) > 0 and not bad, '%sin sync with rollback on (%s)' % (pre, bad[0][:120] if bad else 'frame %s, %s checks agreed, %s rollbacks' % n[-1] if n else 'no rollback statistics')


def check_mp_emendatus_1v1(a, out):
    """Emendatus: a basic online Group Battle 1v1 (two copies, rollback on) starts and stays in sync."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    logs = emendatus_online(a, out, v, 'mp_fast.py', ['--mode', 'plain', '--secs', '40', '--slot', str(lock[0]), '--env', ' '.join(['PSPRECOMP_ROLLBACK=1', 'MP_SAVE=<ms0>'] + list(a.env_extra))])
    lock[1].close()
    for c, lines in zip('AB', logs):
        v.check(any('[NETLINK] linked with' in l for l in lines), '%s: the copies linked' % c)
        v.check(*rb_1v1_sync(lines, c + ': '))
    return v.ok, v.lines


def check_mp_emendatus_2v2(a, out):
    """Emendatus: a basic online Team 2v2 (two players, each with a CPU partner) starts and stays in sync (mp_diverge.py's own verdict)."""
    v = Verdict()
    emendatus_online(a, out, v, 'mp_diverge.py', ['--same', '--mode', 'team2', '--net', 'lan', '--walk', a.walk, '--env', ' '.join(a.env_extra), '--env-a', 'MP_SAVE=<ms0>', '--env-b', 'MP_SAVE=<ms0>'])
    return v.ok, v.lines


def rb_group_sync(lines, pre=''):
    """(ok, text): a group fight ran on rollback (it did roll back) and its checks agreed; a difference counts although a resync repairs it."""
    n = [int(m.group(1)) for m in (re.match(r'\[ROLLBACK\] .* predicted frames, (\d+) rollbacks', l) for l in lines) if m]
    bad = [l for l in lines if re.match(r'\[ROLLBACK\] check at frame \d+ differs|\[TTLOCK\] frame \d+ delivered in lock step outside a root pass', l)]
    return bool(n) and max(n) > 0 and not bad, '%sin sync with rollback on (%s)' % (pre, bad[0][:120] if bad else '%d rollbacks' % max(n) if n else 'no rollback statistics')


def check_mp_emendatus_ffa_rb(a, out):
    """Emendatus: an online free-for-all (two players and CPU teams, 60 s of fighting) with rollback on starts, rolls back and stays in sync at 100 ms of lag.
    The lag starts with the fight: under it a menu press can get lost, and both copies then sit in the same party."""
    v = Verdict()
    gate = os.path.join(os.path.abspath(out), 'lag.on')
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_NET_SIMLAG=100,20,1', 'PSPRECOMP_NET_SIMLAG_GATE=' + gate]
    done = threading.Event()

    def lag_on():
        while not done.wait(1):
            if all('[ROLLBACK] on (' in l for l in ('\n'.join(log_lines(os.path.join(out, 'run_%s.log' % c))) for c in 'AB')):
                open(gate, 'w').close()
                return
    t = threading.Thread(target=lag_on, daemon=True)
    t.start()
    logs = emendatus_online(a, out, v, 'mp_diverge.py', ['--same', '--mode', 'ffa', '--net', 'lan', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env + list(a.env_extra)),
                                                         '--env-a', 'MP_SAVE=<ms0>', '--env-b', 'MP_SAVE=<ms0>'])
    done.set()
    t.join()
    if logs:
        v.check(os.path.exists(gate), 'the lag was on in the fight')
    for c, lines in zip('AB', logs):
        v.check(*rb_group_sync(lines, c + ': '))
    return v.ok, v.lines


def skip_reason(lines):
    """The reason of a check that did not run here (a line "SKIPPED: ..."), or None."""
    return next((l[len('SKIPPED:'):].strip() for l in lines if l.startswith('SKIPPED:')), None)


HOST_LOCKS = []


def host_pairs_wanted(name):
    """Half the game copies the check starts (its '--n'); until 28 Dec this was guessed from the name: the eight copies of mp_ffa_queue counted as two and four more ran beside them."""
    f = CHECKS.get(name)
    n = [int(x) for x in re.findall(r"(?:'--n', '|human_swap\(a, out, )(\d+)", inspect.getsource(f))] if f else []
    return max([(x + 1) // 2 for x in n] + [5 if '5v5' in name else 3 if '12' in name or name == 'mp_rb_ts_lead' else 2 if 'soak' in name else 1])


def host_pairs(name):
    """28 Dec: --jobs limits one run only. Three runs side by side put eight game pairs on one graphics card (2 to 12 fps), and four checks failed for it. Every check of every
    run on this host waits here for its share of TT_HOST_PAIRS (default 4) game pairs, held until this process ends; one waits at a time, so a big check gets its turn."""
    import fcntl
    if not name.startswith(('mp_', 'sp_', 'ge_')): return
    if os.environ.get('TT_HOST_PAIRS') == '0': return   # a trial by hand: no queue
    cap = max(1, int(os.environ.get('TT_HOST_PAIRS', '4')))
    want = min(cap, host_pairs_wanted(name))
    first, t0 = open('/tmp/tt_host_first.lock', 'w'), time.time()
    fcntl.flock(first, fcntl.LOCK_EX)
    while len(HOST_LOCKS) < want:
        for k in range(cap):
            f = open('/tmp/tt_host_pair_%d.lock' % k, 'w')
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError:
                f.close(); continue
            HOST_LOCKS.append(f)
            if len(HOST_LOCKS) == want: break
        else:
            time.sleep(2)
    if shutil.which('nvidia-smi'):   # a copy started while the graphics memory is full keeps its data outside it and draws at 2 fps for its whole life, also when the memory is free again (28 Dec)
        need = min(4600, 1000 * host_pairs_wanted(name))   # MB: 300 to 500 a copy
        while time.time() - t0 < 1800:
            r = subprocess.run(['nvidia-smi', '--query-gpu=memory.free', '--format=csv,noheader,nounits'], capture_output=True, text=True)
            if r.returncode != 0 or int(r.stdout.split()[0]) >= need: break
            time.sleep(3)
    busy = glob.glob('/sys/class/drm/card*/device/gpu_busy_percent')   # AMD: a copy started on a card with no time left draws at 3 to 12 fps, and so do the ones beside it (28 Dec)
    while busy and time.time() - t0 < 600:
        v = []
        for _ in range(10):
            v.append(max(int(open(f).read() or 0) for f in busy)); time.sleep(0.2)
        if sum(v) / len(v) < 85: break
        time.sleep(2)
    first.close()
    if time.time() - t0 > 5: print('waited %d s for this host to have room' % (time.time() - t0), flush=True)


PARKED = ('sp_shared_split', 'sp_shared_join')   # split screen for players is hidden: --only runs them; back in the full run when it returns (issue: split screen polish)
PICTURES = ('mp_job_drawer', 'mp_lobby_first', 'mp_rb_tag_replay', 'mp_menu_cache', 'mp_menu_gpu', 'mp_menu_late')   # online checks that look at the pictures, or need the drawing (frame replay is off without it) or its cost
# Always on this computer: the desktop lacks what they need (it failed or tested less there, without saying so).
LOCAL_ONLY = ('win_pread', 'build_fresh', 'build_gen_fp', 'sas_volume', 'sp_rumble_detect',   # the Windows cross compiler, the whole build folder, the unit test sources
              'mp_rb_tag_replay', 'sp_lock_ring',   # Xvfb
              'sp_dlc_look', 'sp_emendatus', 'mp_emendatus_1v1', 'mp_emendatus_2v2', 'mp_emendatus_ffa_rb',   # the DLC files, the newest Emendatus patch
              'mp_ffa_ownitem', 'mp_ffa_mirror', 'mp_team1v1_xrec_saves', 'mp_team1v1_readylag', 'mp_team1v1_xrec_tagmenu', 'mp_extra_summon', 'mp_short_intro', 'mp_banter_host')   # the devices' saves
RAY_QUERY = ('sp_rt_memo', 'sp_rt_low_size', 'sp_replay_rt_free',   # on the remote when there is one: they need a GPU with ray queries, which this server's card has not,
             'mp_soak_teams10', 'mp_group5v5', 'mp_group5v5_rb')   # or the memory for ten copies
CHECKS = {'sp_hide_hud': check_hide_hud, 'sp_summon_card': check_summon_card, 'sp_ko_band': check_ko_band, 'sp_menu_glow': check_sp_menu_glow, 'sp_tagin_camera': check_sp_tagin_camera, 'sp_tagin_lowfloor': check_sp_tagin_lowfloor, 'sp_banter_frame': check_banter_frame, 'sp_lock_list': check_lock_list, 'sp_exb_extra_camera': check_exb_extra_camera, 'sp_sharp_hud': check_sp_sharp_hud, 'sp_lock_aim': check_lock_aim, 'sp_touch_onelock': check_touch_onelock, 'sp_boot_menu': check_sp_boot_menu, 'mp_rb_glide': check_mp_rb_glide, 'mp_rotate_pending': check_mp_rotate_pending, 'mp_teams_finorder': check_mp_teams_finorder, 'mp_ai_slot_target': check_mp_ai_slot_target, 'sp_ffa_earlytag': check_sp_ffa_earlytag, 'mp_team2_bench': check_mp_team2_bench, 'mp_human_tag': check_mp_human_tag, 'mp_human_ko_in': check_mp_human_ko_in, 'sp_pause_music': check_sp_pause_music, 'sp_replay_hdr': check_sp_replay_hdr, 'sp_replay_heavy': check_sp_replay_heavy, 'sp_refl_mask': check_sp_refl_mask, 'sp_rt_low_size': check_sp_rt_low_size, 'sp_replay_rt_free': check_sp_replay_rt_free, 'mp_rb_tag_replay': check_mp_rb_tag_replay, 'mp_ctl_early': check_mp_ctl_early, 'mp_ctl_early_pro': lambda a, o: check_mp_ctl_early(a, o, True), 'sp_ffa_solo': lambda a, o: check_sp_ffa_solo(a, o, 'ffa'), 'sp_custom_solo': lambda a, o: check_sp_ffa_solo(a, o, 'custom'), 'sp_1v1_solo': lambda a, o: check_sp_ffa_solo(a, o, '1v1'), 'sp_2v2_solo': lambda a, o: check_sp_ffa_solo(a, o, '2v2'), 'sp_3v3_solo': lambda a, o: check_sp_ffa_solo(a, o, '3v3'), 'sp_ffa_cputag': check_sp_ffa_cputag, 'sp_custom_line': check_sp_custom_line, 'sp_vk_join': check_sp_vk_join, 'sp_lock_ring': check_sp_lock_ring, 'mp_match_end': check_mp_match_end, 'sp_ring_wrap': check_sp_ring_wrap, 'sp_ffa_own_invincible': check_ffa_own_invincible, 'sp_ffa_assist_banks': check_ffa_assist_banks, 'mp_no_partyselect': check_mp_no_partyselect, 'sp_victory_unlocked': check_sp_victory_unlocked, 'mp_own_confirm': check_mp_own_confirm, 'sp_rt_memo': check_sp_rt_memo, 'sp_replay_fx': check_sp_replay_fx, 'sp_replay_fxshader': check_sp_replay_fxshader, 'mp_ffa_leftnew': check_mp_ffa_leftnew, 'mp_ready_used': check_mp_ready_used, 'mp_ffa_tallyback': check_mp_ffa_tallyback, 'sp_sas_keyon': check_sp_sas_keyon, 'sas_volume': check_sas_volume, **{'sp_shared_' + c: (lambda a, out, c=c: check_sp_shared(a, out, c)) for c in SPS_CASES}, 'mp_ffa_rematch_lone': check_mp_ffa_rematch_lone, 'sp_eyestuck_detect': check_sp_eyestuck_detect, 'mp_room_title': check_mp_room_title, 'mp_ffa_cpu_pick': check_mp_ffa_cpu_pick, 'mp_leave_dialog': check_mp_leave_dialog, 'sp_field_fps': check_sp_field_fps, 'sp_overhead_choice': check_sp_overhead_choice, 'sp_emendatus': check_sp_emendatus, 'mp_emendatus_1v1': check_mp_emendatus_1v1, 'mp_emendatus_2v2': check_mp_emendatus_2v2, 'mp_emendatus_ffa_rb': check_mp_emendatus_ffa_rb, 'mp_rb_badpage': check_mp_rb_badpage, 'mp_rb_fxlist': check_mp_rb_fxlist, 'mp_rb_fxlist_task': check_mp_rb_fxlist_task, 'sp_cam_jump': check_sp_cam_jump, 'sp_wall_fade': check_sp_wall_fade, 'sp_panel_numbers': check_sp_panel_numbers, 'sp_target_lines': check_sp_target_lines, 'sp_spawn_scan': check_sp_spawn_scan, 'sp_capture_wake': check_sp_capture_wake, 'sp_ffa_finwinner': check_ffa_finwinner, 'sp_ffa_finpose': check_ffa_finpose, 'sp_ffa_lockpark': check_ffa_lockpark, 'sp_lockon': check_lockon, 'sp_lock_touch': check_lock_touch, 'sp_touch_dpad': check_touch_dpad, 'sp_out_summon': check_out_summon, 'mp_rb_xas_nofile': check_mp_rb_xas_nofile, 'mp_rb_xas_ahead': check_mp_rb_xas_ahead, 'mp_rb_cpu_assist': check_mp_rb_cpu_assist, 'mp_rb_relearn': check_mp_rb_relearn, 'sp_cpu_assist': check_sp_cpu_assist, 'sp_tex_blocks': check_sp_tex_blocks, 'sp_readahead': check_sp_readahead, 'sp_gelist_room': check_sp_gelist_room, 'mp_member_table_late': check_mp_member_table_late, 'mp_member_table_lost': check_mp_member_table_lost, 'mp_rb_lockon': check_mp_rb_lockon, 'sp_parked_draw': check_parked_draw, 'sp_extra_orbs': check_extra_orbs, 'mp_rb_ffaout_predicts': check_mp_rb_ffaout_predicts, 'mp_extra_late_camslot': check_mp_extra_late_camslot, 'mp_rb_layout_split': check_mp_rb_layout_split, 'win_pread': check_win_pread, 'sp_ffa_vshold': check_ffa_vshold, 'mp_oppinfo_rules': check_mp_oppinfo_rules, 'sp_excore_ring': check_sp_excore_ring, 'sp_excore_light': check_sp_excore_light, 'sp_job_bonus': check_sp_job_bonus, 'sp_job_slot': check_sp_job_slot, 'mp_jobs_online': check_mp_jobs_online, 'mp_cpu_jobs12': check_mp_cpu_jobs12, 'mp_cpu_pool': check_mp_cpu_pool, 'sp_trap_after_finish': check_trap_after_finish, 'sp_ffa_dupteam': check_ffa_dupteam, 'sp_group_regress': check_sp_group_regress, 'mp_team_lobby': check_mp_team_lobby, 'mp_view_settings': check_mp_view_settings, 'mp_analog_walk': check_mp_analog_walk, 'mp_short_intro': check_mp_short_intro, 'mp_banter_host': check_mp_banter_host, 'mp_room_host_leave': check_mp_room_host_leave, 'mp_link_lost_dialog': check_mp_link_lost_dialog, 'mp_hud_sprites': check_mp_hud_sprites, 'mp_extra_analog': check_mp_extra_analog, 'mp_rb_analog_wobble': check_mp_rb_analog_wobble, 'mp_ko_decided': check_mp_ko_decided, 'build_fresh': check_build_fresh, 'build_gen_fp': check_build_gen_fp, 'mp_ffa_cpu_damage': check_mp_ffa_cpu_damage, 'mp_ffa_group_picks': check_mp_ffa_group_picks, 'mp_ffa_concurrent_picks': check_mp_ffa_concurrent_picks, 'mp_ffa3_cards': check_mp_ffa3_cards, 'mp_ffa3_samechar': check_mp_ffa3_samechar, 'mp_net_sidefill': check_mp_net_sidefill, 'mp_extra_hud': check_mp_extra_hud, 'mp_rb_gewalk': check_mp_rb_gewalk, 'mp_rb_list_lead': check_mp_rb_list_lead, 'mp_ffa_tagin_level': check_mp_ffa_tagin_level, 'mp_ffa_tagin_level_ko': lambda a, o: check_mp_ffa_tagin_level(a, o, ko=True), 'mp_ffa_rowless': check_mp_ffa_rowless, 'mp_ffa_forfeit': check_mp_ffa_forfeit, 'mp_ffa_queue': check_mp_ffa_queue, 'mp_extra_level': check_mp_extra_level, 'mp_ffa_five': check_mp_ffa_five, 'mp_ffa_tagin_mateside': check_mp_ffa_tagin_mateside, 'mp_ffa_ownitem': check_mp_ffa_ownitem, 'mp_save_loadout': check_mp_save_loadout, 'sp_own_gear': check_sp_own_gear, 'mp_rb_loadui': check_mp_rb_loadui, 'mp_rb_loadui_order': check_mp_rb_loadui_order, 'mp_pack3_corec': check_mp_pack3_corec, 'mp_newroom_fresh_host': check_mp_newroom_fresh_host, 'mp_ffa_mirror': check_mp_ffa_mirror, 'mp_ffa_tagmenu': check_mp_ffa_tagmenu, 'mp_ffa_bench_return': check_mp_ffa_bench_return, 'mp_tag_extra_back': check_mp_tag_extra_back, 'mp_rb_tagin_guessed': check_mp_rb_tagin_guessed, 'mp_rb_rebuild_guessed': check_mp_rb_rebuild_guessed, 'mp_rb_bshot_rec': check_mp_rb_bshot_rec, 'mp_rb_brkdrop_view': check_mp_rb_brkdrop_view, 'mp_rb_fxcull': check_mp_rb_fxcull, 'mp_rb_force_strict': check_mp_rb_force_strict, 'mp_soak_ffa3': check_mp_soak_ffa3, 'mp_soak_teams10': check_mp_soak_teams10, 'mp_group5v5': check_mp_group5v5, 'mp_group5v5_rb': lambda a, o: check_mp_group5v5(a, o, rb=True), 'mp_fxpool_fifo': check_mp_fxpool_fifo, 'mp_fxpool_room': check_mp_fxpool_room, 'mp_rb_sndowner': check_mp_rb_sndowner, 'mp_heaphdr': check_mp_heaphdr, 'mp_tagin_camera': check_mp_tagin_camera, 'mp_rb_start_stall': check_mp_rb_start_stall, 'mp_ffa_own_tagin': check_mp_ffa_own_tagin, 'mp_ffa_own_session': check_mp_ffa_own_session, 'mp_ffa_own_pick': check_mp_ffa_own_pick, 'mp_extra_driver': check_mp_extra_driver, 'mp_six_fighters': check_mp_six_fighters, 'mp_extra_ko': check_mp_extra_ko, 'mp_rotate_callin': check_mp_rotate_callin, 'mp_extra_assist': check_mp_extra_assist, 'mp_extra_summon': check_mp_extra_summon, 'mp_extra_exburst': check_mp_extra_exburst, 'mp_teams_lockcycle': check_mp_teams_lockcycle, 'mp_teams_rstick_hit': check_mp_teams_rstick_hit, 'sp_paradigm_label': check_sp_paradigm_label, 'mp_extra_ko_rb': check_mp_extra_ko_rb, 'mp_ffa6_teams': check_mp_ffa6_teams, 'mp_teams_mode': check_mp_teams_mode, 'mp_teams_result': check_mp_teams_result, 'mp_rotate_teams': check_mp_rotate_teams, 'mp_rotate_humans': check_mp_rotate_humans, 'mp_tag_menu': check_mp_tag_menu, 'mp_tag_menu_players': check_mp_tag_menu_players, 'mp_tag_menu_all': check_mp_tag_menu_all, 'mp_tag_keeplock': check_mp_tag_keeplock, 'mp_tag_back': check_mp_tag_back, 'mp_team1v1': check_mp_team1v1, 'mp_team1v1_xrec': check_mp_team1v1_xrec, 'mp_team1v1_xrec_saves': check_mp_team1v1_xrec_saves, 'mp_team1v1_xrec_tagmenu': check_mp_team1v1_xrec_tagmenu, 'mp_team1v1_readylag': check_mp_team1v1_readylag, 'mp_team1v1_teamlock': check_mp_team1v1_teamlock, 'sp_team1v1': check_sp_team1v1, 'sp_modesel_last': check_sp_modesel_last, 'mp_tag_rules': check_mp_tag_rules, 'mp_tag_neutral': check_mp_tag_neutral, 'mp_tag_cpu_extra': check_mp_tag_cpu_extra, 'mp_teams12': check_mp_teams12, 'mp_cpu_lineup': check_mp_cpu_lineup, 'mp_team_preset': check_mp_team_preset, 'mp_room_overflow': check_mp_room_overflow, 'mp_room_start_loss': check_mp_room_start_loss, 'mp_ptp_reopen': check_mp_ptp_reopen, 'mp_room_12': check_mp_room_12, 'mp_fighters_pp': check_mp_fighters_pp, 'mp_party_panel': check_mp_party_panel, 'mp_proper_menu': check_mp_proper_menu, 'mp_room_16': check_mp_room_16, 'mp_xpick_race': check_mp_xpick_race, 'mp_teams_pick_race': check_mp_teams_pick_race, 'mp_order32': check_mp_order32, 'sp_ffa_ko': check_ffa_ko, 'sp_ffa_burst_wait': check_ffa_burst_wait, 'sp_ffa_stagebrv': check_ffa_stagebrv, 'sp_ffa_ko_hud': check_ffa_ko_hud, 'sp_wide_hp_bar': check_wide_hp_bar, 'sp_ffa_tagin': check_ffa_tagin, 'sp_ffa_finpark': check_ffa_finpark, 'sp_lockhold_combo': check_lockhold_combo, 'sp_chase_noslow': check_chase_noslow, 'sp_hud_hold': check_sp_hud_hold, 'sp_chase_real': check_chase_real, 'sp_chase_steal': check_chase_steal, 'sp_chase_two': check_chase_two, 'sp_swap_tracks': check_swap_tracks, 'sp_chase_two_everyone': check_chase_two_everyone, 'sp_chase_two_slow': check_chase_two_slow, 'mp_chase_two_lan': check_mp_chase_two_lan, 'mp_chase_two_ffa': check_mp_chase_two_ffa, 'mp_chase_two_sig': check_mp_chase_two_sig, 'mp_chase_two_prompt': check_mp_chase_two_prompt, 'mp_1v1_chase_same': check_1v1_chase_same, 'mp_rb_chase_two': check_mp_rb_chase_two, 'mp_rb_chase_two_repair': check_mp_rb_chase_two_repair, 'mp_rb_chase_three': check_mp_rb_chase_three, 'mp_rb_chase_two_ffa': check_mp_rb_chase_two_ffa, 'sp_chase_three_slow': lambda a, o: check_chase_two_slow(a, o, '3v3', CHASE3_ENV[:1] + ['PSPRECOMP_TAGTEAM_FORCECHAIN=24.2,24.8,30.2,30.8,36.2,36.8']), 'sp_chase_two_ko': check_chase_two_ko, 'sp_chase_two_hit': check_chase_two_hit, 'sp_chase_two_exburst': check_chase_two_exburst, 'sp_chase_two_assist': check_chase_two_assist, 'sp_chase_two_break': check_chase_two_break, 'sp_chase_two_pull': check_chase_two_pull, 'sp_chase_two_tagin': check_chase_two_tagin, 'sp_chase_two_3v3': check_chase_two_third('3v3'), 'sp_chase_two_ffa': check_chase_two_third('ffa4', third=False), 'sp_chase_two_ffa6': check_chase_two_third('3v3', ['PSPRECOMP_TAGTEAM_FFA=6']), 'sp_chase_two_cam': check_chase_two_cam, 'sp_chase_two_watch': check_chase_two_watch, 'sp_ffa6_teams': check_ffa6_teams, 'sp_oob_stale': check_oob_stale, 'sp_floor_moved': check_floor_moved, 'sp_mgrheap_room': check_mgrheap_room, 'sp_fxtable_room': check_fxtable_room, 'sp_tex_reuse': check_tex_reuse, 'mp_snd_prelink': check_snd_prelink, 'sp_entrcam_ease': check_entrcam_ease, 'sp_pause_hitstop': check_pause_hitstop, 'sp_gfx_freed': check_gfx_freed, 'sp_tagin_xcopies': check_tagin_xcopies, 'sp_dlg_swallow': check_dlg_swallow, 'sp_clkwatch': check_clkwatch, 'sp_dlc_look': check_dlc_look, 'sp_ffa_mirror_tagin': check_ffa_mirror_tagin, 'sp_exb_outsider_floor': check_sp_exb_outsider_floor, 'sp_regnum_dei': check_sp_regnum_dei, 'sp_exb_field_view': check_sp_exb_field_view, 'sp_brkstop_dead': check_sp_brkstop_dead, 'sp_brkword_ko': check_sp_brkword_ko, 'mp_room_stuck': check_mp_room_stuck, 'sp_ffa_park_callin': check_ffa_park_callin, 'mp_link_cycle': check_mp_link_cycle, 'sp_vig_wide': check_vig_wide, 'sp_corner_free': check_sp_corner_free, 'sp_spread_hud': check_sp_spread_hud, 'sp_ffa_jobs': check_ffa_jobs, 'mp_team_stale_ffa': check_mp_team_stale_ffa, 'sp_cpu_downed_target': check_cpu_downed_target, 'mp_watch_ko_rollback': check_mp_watch_ko_rollback, 'mp_watch_ko_lockstep': check_mp_watch_ko_lockstep, 'mp_rb_cutin': check_mp_rb_cutin, 'mp_rb_hold_guess': check_mp_rb_hold_guess, 'mp_rb_age_resim': check_mp_rb_age_resim, 'mp_rb_tt_hostexact': check_mp_rb_tt_hostexact, 'mp_rb_summon_mixed': check_mp_rb_summon_mixed, 'mp_rb_crystal_stop': check_mp_rb_crystal_stop, 'mp_rb_orb_resync': check_mp_rb_orb_resync, 'mp_rb_hold_lag': check_mp_rb_hold_lag, 'mp_rb_orb_billboard': check_mp_rb_orb_billboard, 'mp_rb_fx_block': check_mp_rb_fx_block, 'mp_rb_ts_lead': check_mp_rb_ts_lead, 'mp_rb_ts_start': check_mp_rb_ts_start, 'mp_rb_hpb_frame': check_mp_rb_hpb_frame, 'mp_rb_textpool': check_mp_rb_textpool, 'mp_rb_late_start': check_mp_rb_late_start, 'mp_rb_resync_over_load': check_mp_rb_resync_over_load, 'mp_adjlv_owner': check_mp_adjlv_owner, 'mp_adjlv_ownrow': check_mp_adjlv_ownrow, 'mp_ttdrv_roster': check_mp_ttdrv_roster, 'mp_ffa_dup_pick': check_mp_ffa_dup_pick, 'mp_ffa_nav': check_mp_ffa_nav, 'mp_teams_nav': check_mp_teams_nav, 'mp_teams_nav_member': check_mp_teams_nav_member, 'mp_teams_mirror': check_mp_teams_mirror, 'mp_job_drawer': check_mp_job_drawer, 'mp_menu_cache': check_mp_menu_cache, 'mp_menu_late': check_mp_menu_late, 'mp_net_menu_fps': check_mp_net_menu_fps, 'mp_menu_gpu': check_mp_menu_gpu, 'mp_lobby_first': check_mp_lobby_first, 'mp_oppinfo_pages': check_mp_oppinfo_pages, 'mp_oppinfo_late': check_mp_oppinfo_late, 'mp_extra_lock_ffa': check_mp_extra_lock_ffa, 'mp_extra_lock_2v2': check_mp_extra_lock_2v2, 'mp_ffa_onlook': check_mp_ffa_onlook, 'sp_rumble': check_sp_rumble, 'sp_rumble_detect': check_sp_rumble_detect, 'sp_rumble_match': check_sp_rumble_match, 'mp_fx_timer': check_mp_fx_timer, 'mp_fx_heap': check_mp_fx_heap, 'mp_rb_resync_ffa': check_mp_rb_resync_ffa, 'mp_rb_ground_guess': check_mp_rb_ground_guess, 'mp_ffa_pending_tagin': check_mp_ffa_pending_tagin, 'mp_rb_floorq_miss': check_mp_rb_floorq_miss, 'mp_rb_floorq_brain': check_mp_rb_floorq_brain, 'mp_ffa_out_predicts': check_mp_ffa_out_predicts, 'mp_rb_out_lastwords': check_mp_rb_out_lastwords, 'mp_rb_intro_replay': check_mp_rb_intro_replay, 'mp_rb_finish_ph4': check_mp_rb_finish_ph4, 'mp_rb_finish_frame': check_mp_rb_finish_frame, 'mp_decided_finish': check_mp_decided_finish, 'mp_rb_loadresim_tt': check_mp_rb_loadresim_tt, 'mp_rb_firstwait': check_mp_rb_firstwait, 'mp_rb_summon_tt': check_mp_rb_summon_tt, 'mp_rb_scenewait': check_mp_rb_scenewait, 'mp_rb_loadstep': check_mp_rb_loadstep, 'mp_rb_loadstep90': check_mp_rb_loadstep90, 'getenv_hot': check_getenv_hot, 'mp_net_slowhost': check_mp_net_slowhost, 'mp_net_slowhost_ls': lambda a, o: check_mp_net_slowhost(a, o, rb=False), 'mp_direct_lanpref': check_mp_direct_lanpref, 'mp_net_farping': check_mp_net_farping, 'mp_direct_lantell': check_mp_direct_lantell, 'mp_rb_agree': check_mp_rb_agree, 'mp_rb_agree_slow': check_mp_rb_agree_slow, 'mp_rb_rebuild_slow': check_mp_rb_rebuild_slow, 'mp_rb_midfin': check_mp_rb_midfin, 'mp_rb_xas_hold': check_mp_rb_xas_hold, 'mp_rb_loadresim_l30': check_mp_rb_loadresim_l30, 'mp_rb_resync_camshown': check_mp_rb_resync_camshown, 'mp_rb_resync_fxheap': check_mp_rb_resync_fxheap, 'mp_rb_resync_models': check_mp_rb_resync_models, 'mp_rb_resync_bones': check_mp_rb_resync_bones, 'mp_rb_resync_xas': check_mp_rb_resync_xas, 'mp_rb_out_catchup': check_mp_rb_out_catchup, 'mp_rb_slow_link': check_mp_rb_slow_link, 'mp_rb_event_delay': check_mp_rb_event_delay, 'mp_rb_stale_barrier': check_mp_rb_stale_barrier, 'mp_adjtbl_ignored': check_mp_adjtbl_ignored, 'mp_rb_peer_left_ko': check_mp_rb_peer_left_ko, 'mp_ls_peer_left_ko': check_mp_ls_peer_left_ko, 'mp_rb_lockhold_journal': check_mp_rb_lockhold_journal, 'sp_no_human_fill': check_sp_no_human_fill, 'sp_xas_keep': check_sp_xas_keep, 'ge_garbage': check_ge_garbage, 'malloc_threshold': check_malloc_threshold, 'debug_threads': check_debug_threads, 'ge_stale': check_ge_stale}


def run_check(a, name, out):
    """Run one named check in this process; (ok, lines)."""
    if name not in PICTURES: os.environ.setdefault('MP_NODRAW', '1')   # its online copies draw nothing
    if 'Popen(' in inspect.getsource(CHECKS.get(name, run_check)): os.environ.setdefault('MP_BATTLE_FF', '1')   # it presses buttons itself while the harness runs: real time
    if name in ('sp_tag', 'sp_plain'):
        sc = mp_test.load_scale()   # a loaded host runs fewer frames in the same wall seconds
        if sc > 1.0:
            a.seconds = int(a.seconds * sc)
        ok, lines = check_sp(a, out, name == 'sp_tag')
        if not ok and os.environ.get('TT_CHILD'):   # a loaded host runs fewer frames in the same wall seconds ("acted" counts, camera lines): one retry with 1.5x the time
            a.seconds = int(a.seconds * 1.5)
            ok2, lines2 = check_sp(a, out + '_retry', name == 'sp_tag')
            lines += ['-- retry with %d s --' % a.seconds] + lines2
            return ok2, lines
        return ok, lines
    if name == 'sp_ffa_then_2v2':   # release set: a Free-for-all then a Tag Team 2v2 in ONE game process (tools/ffa_then_2v2.py); the human's fighter of the 2v2 must be the party's lead and start
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ffa_then_2v2.py'), '--work', os.path.abspath(a.work), '--out', out], capture_output=True, text=True)
        return r.returncode == 0, (r.stdout + r.stderr[-1500:]).splitlines()
    if name == 'sp_battle_reset':   # baseline: the 2nd battle of one process starts in the same state as the 1st (tools/ffa_battle_reset_test.py, [TTSIG] signatures; tt_battle_reset)
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ffa_battle_reset_test.py'), '--work', os.path.abspath(a.work), '--out', out] + [x for kv in a.env_extra for x in ('--env', kv)], capture_output=True, text=True)
        return r.returncode == 0, (r.stdout + r.stderr[-1500:]).splitlines()
    if name == 'sp_ffa_banter_order':   # baseline: two single player Free-for-alls in ONE game process (tools/ffa_banter_test.py); the second one's start banters (P3 / P4) must come before the vs display
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ffa_banter_test.py'), '--work', os.path.abspath(a.work), '--out', out] + [x for kv in a.env_extra for x in ('--env', kv)], capture_output=True, text=True)
        return r.returncode == 0, (r.stdout + r.stderr[-1500:]).splitlines()
    if name == 'sp_field_camera':   # baseline: the Story 000 overworld (tools/field_cam_test.py): no battle free hold on the field (the camera "came off" the walker), the right stick turns the camera there
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'field_cam_test.py'), '--work', os.path.abspath(a.work), '--out', out] + [x for kv in a.env_extra for x in ('--env', kv)], capture_output=True, text=True)
        return r.returncode == 0, (r.stdout + r.stderr[-1500:]).splitlines()
    if name in ('sp_ffa_forfeit_held', 'sp_ffa_forfeit_hp0', 'sp_ffa_forfeit_hp0'):   # baseline: pause > Forfeit while a fallen CPU slot fighter waits for his tag-in must end the Free-for-all (was: hang, battle clock frozen)
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ffa_banter_test.py'), '--work', os.path.abspath(a.work), '--out', out,
                            '--env', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:15'] + (['--env', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'] if name == 'sp_ffa_forfeit_held' else []) + [x for kv in a.env_extra for x in ('--env', kv)], capture_output=True, text=True)
        lines = (r.stdout + r.stderr[-1500:]).splitlines()
        if r.returncode == 2:
            lines.insert(0, 'FAIL  pause > Forfeit with a parked slot KO: the first Free-for-all never ended (PSPRECOMP_TAGTEAM_FFAFORFEIT_OLD=1 does this; _hp0, the CPU at HP 0 as after a real hit: PSPRECOMP_TAGTEAM_FORFEITMID_OLD=1)')
        return r.returncode == 0, lines
    if name == 'sp_3v3_extras':
        return check_3v3_extras(a, out)
    if name in CHECKS:
        ok, lines = CHECKS[name](a, out)
        if not ok and name in KNOWN_FAIL:   # a documented, not yet fixed bug: labelled in the summary, does not fail the run
            lines.append('KNOWN FAIL (expected, %s)' % KNOWN_FAIL[name])
            return True, lines
        return ok, lines
    for n, args in ONLINE + ONLINE_EXT:
        if n == name:
            cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out] + args
            if a.save_b:
                cmd += ['--save-b', a.save_b]
            cmd += ['--walk', a.walk]
            if a.env_extra:   # --env K=V (an _OLD opt-out) reaches the online checks too: mp_diverge takes one space-separated --env
                if '--env' in cmd:
                    i = cmd.index('--env') + 1
                    cmd[i] = ' '.join([cmd[i]] + list(a.env_extra))
                else:
                    cmd += ['--env', ' '.join(a.env_extra)]
            r = subprocess.run(cmd, capture_output=True, text=True)
            lines = (r.stdout + r.stderr[-1500:]).splitlines()
            if r.returncode == 2:   # could not run (no second save): a failure of the check, never a silent pass
                return False, lines
            if r.returncode and retryable(lines):   # one retry for a menu step that missed its timing on a loaded host (never for a desync)
                lines = ['-- first run failed only with: %s; retrying once --' % ('; '.join(l.strip()[:90] for l in lines if l.startswith(('NETSYNC', 'walk failed'))))] + lines
                for c in 'AB':   # the retry writes over them
                    if os.path.exists(os.path.join(out, 'run_%s.log' % c)):
                        shutil.copy(os.path.join(out, 'run_%s.log' % c), os.path.join(out, 'first_run_%s.log' % c))
                r = subprocess.run(cmd, capture_output=True, text=True)
                lines += ['-- retry --'] + (r.stdout + r.stderr[-1500:]).splitlines()
            return r.returncode == 0, lines
    raise SystemExit('unknown check ' + name)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--out', default=None)
    ap.add_argument('--seconds', type=int, default=24)
    ap.add_argument('--baseline', action='store_true', help='also run the plain 1v1 check and the online two-copy checks')
    ap.add_argument('--jobs', type=int, default=4, help='checks run in parallel on this host (default 4: other sessions\' rigs run on this host too; 0 with --remote: the remote only, retries too)')
    ap.add_argument('--remote', default=None, help='run a share of the checks on this host over ssh (the desktop, 192.168.2.131) when it is idle; see the docstring')
    ap.add_argument('--remote-jobs', type=int, default=3, help='checks in parallel on the remote (default 3)')
    ap.add_argument('--no-throttle', action='store_true', help='start local checks up to --jobs whatever the host load')
    ap.add_argument('--no-xdev', action='store_true', help='with --baseline: skip the cross-device online test (tools/xdev_test.py: the real machines, run when reachable and idle)')
    ap.add_argument('--xdev-targets', default='desktop,deck,laptop,rp6', help='xdev_test.py --targets')
    ap.add_argument('--walk', choices=('fast', 'old'), default='fast', help='online checks: how the two copies reach the fight: fast = tools/mp_fast.py (no menu walk, default), old = the recorded title -> Communications walk')
    ap.add_argument('--no-online', action='store_true', help='with --baseline: skip the two-copy online checks (single-player checks only)')
    ap.add_argument('--extended', action='store_true', help='also run the release-only extended checks (EXTENDED: the niche single-player regressions; tools/full_regression.sh --release)')
    ap.add_argument('--all', action='store_true', help='every check there is, in one pool (--baseline --extended and the checks in neither list); --remote shares it with the desktop')
    ap.add_argument('--resume', action='store_true', help='go on with a stopped run in --out: checks that passed there on the same build are kept')
    ap.add_argument('--env', action='append', default=[], metavar='K=V', help='extra environment for the extended single-player checks (e.g. the _OLD opt-out of a fix, to see its check fail)')
    ap.add_argument('--only', default=None, help='comma-separated check names to run (instead of the default set)')
    ap.add_argument('--save-b', default=None, help='the second save (a Deck ms0) for the divergent online checks (default: $PSPRECOMP_TEST_SAVE_B or ~/dissidia/tt/s2/saves/deck/ms0)')
    ap.add_argument('--partner-char', type=int, default=0, help='charId of the human\'s partner (default: a copy of your fighter)')
    ap.add_argument('--enemy2-char', type=int, default=0, help='charId of the enemy\'s second fighter')
    ap.add_argument('--max-bad-cam', type=int, default=5)
    ap.add_argument('--min-changes', type=int, default=8)
    a = ap.parse_args()
    a.env_extra = a.env
    a.baseline |= a.all; a.extended |= a.all
    out = os.path.abspath(a.out or tempfile.mkdtemp(prefix='tagteam_test_'))
    os.makedirs(out, exist_ok=True)
    names = a.only.split(',') if a.only else ['sp_tag'] + (['sp_boot_menu', 'sp_menu_glow', 'sp_tagin_camera', 'sp_tagin_lowfloor', 'sp_lock_list', 'sp_exb_extra_camera', 'sp_banter_frame', 'sp_hide_hud', 'sp_summon_card', 'sp_ko_band', 'sp_shared_1v1', 'sp_shared_2v2', 'sp_shared_3v3', 'sp_shared_ffa', 'sp_shared_split', 'sp_shared_join', 'sp_shared_pick', 'sp_shared_circle', 'sp_plain', 'sp_pause_music', 'sp_ring_wrap', 'sp_vk_join', 'sp_lock_ring', 'sp_ffa_assist_banks', 'sp_ffa_own_invincible', 'sp_cpu_assist', 'sp_tex_blocks', 'sp_victory_unlocked', 'sp_ffa_finwinner', 'sp_ffa_finpose', 'sp_ffa_lockpark', 'sp_lockon', 'sp_lock_aim', 'sp_touch_onelock', 'sp_lock_touch', 'sp_touch_dpad', 'sp_out_summon', 'build_fresh', 'build_gen_fp', 'sp_own_gear', 'sp_ffa_banter_order', 'sp_battle_reset', 'sp_parked_draw', 'sp_trap_after_finish', 'sp_ffa_dupteam', 'sp_group_regress', 'sp_ffa_park_callin', 'sp_ffa_forfeit_held', 'sp_ffa_forfeit_hp0', 'sp_field_camera', 'sp_job_bonus', 'sp_job_slot', 'sp_ffa_jobs', 'sp_cpu_downed_target', 'sp_no_human_fill', 'sp_xas_keep', 'sp_ffa_burst_wait', 'sp_ffa_stagebrv', 'sp_ffa_ko_hud', 'sp_wide_hp_bar', 'sp_ffa_finpark', 'sp_chase_real', 'sp_chase_steal', 'sp_swap_tracks', 'sp_chase_two', 'sp_chase_two_slow', 'sp_chase_two_cam', 'sp_ffa6_teams', 'sp_dlg_swallow', 'sp_clkwatch', 'sp_brkstop_dead', 'sp_rumble', 'sp_rumble_detect', 'sp_rumble_match', 'sp_exb_outsider_floor', 'sp_regnum_dei', 'sp_exb_field_view', 'sp_team1v1', 'sp_modesel_last', 'sp_corner_free', 'sp_spread_hud', 'sp_paradigm_label', 'sp_mgrheap_room', 'sp_fxtable_room', 'sp_extra_orbs', 'sp_tex_reuse', 'sp_entrcam_ease', 'sp_pause_hitstop', 'sp_gfx_freed', 'sp_tagin_xcopies', 'ge_garbage', 'malloc_threshold', 'debug_threads', 'ge_stale', 'sp_emendatus'] + ([] if a.no_online else [n for n, _ in ONLINE] + ['mp_emendatus_1v1', 'mp_emendatus_2v2', 'mp_emendatus_ffa_rb', 'mp_ffa_cpu_damage', 'mp_room_stuck', 'mp_ffa_group_picks', 'mp_ffa_concurrent_picks', 'mp_ffa3_cards', 'mp_ffa3_samechar', 'mp_net_sidefill', 'mp_extra_hud', 'mp_rb_gewalk', 'mp_rb_list_lead', 'mp_rb_analog_wobble', 'mp_short_intro', 'mp_banter_host', 'mp_room_host_leave', 'mp_link_lost_dialog', 'mp_hud_sprites', 'mp_extra_analog', 'mp_ffa_tagin_level', 'mp_ffa_tagin_level_ko', 'mp_ffa_tagin_mateside', 'mp_ffa_five', 'mp_extra_level', 'mp_ffa_ownitem', 'mp_pack3_corec', 'mp_newroom_fresh_host', 'mp_ffa_mirror', 'mp_ffa_tagmenu', 'mp_rb_tagin_guessed', 'mp_rb_rebuild_guessed', 'mp_rb_bshot_rec', 'mp_rb_brkdrop_view', 'mp_rb_fxcull', 'mp_rb_fxlist', 'mp_rb_fxlist_task', 'mp_rb_force_strict', 'mp_tagin_camera', 'mp_rb_start_stall', 'mp_soak_ffa3', 'mp_soak_teams10', 'mp_group5v5', 'mp_group5v5_rb', 'mp_fxpool_fifo', 'mp_fxpool_room', 'mp_rb_sndowner', 'mp_heaphdr', 'mp_ffa_own_tagin', 'mp_ffa_own_session', 'mp_ffa_leftnew', 'mp_ffa_tallyback', 'mp_ffa_own_pick', 'mp_teams_pick_race', 'mp_extra_driver', 'mp_six_fighters', 'mp_extra_ko', 'mp_extra_ko_rb', 'mp_rotate_callin', 'mp_extra_assist', 'mp_extra_summon', 'mp_extra_exburst', 'mp_teams_lockcycle', 'mp_teams_rstick_hit', 'mp_ffa6_teams', 'mp_teams_mode', 'mp_teams_result', 'mp_rotate_teams', 'mp_rotate_humans', 'mp_rotate_pending', 'mp_teams_finorder', 'mp_ai_slot_target', 'mp_tag_menu', 'mp_tag_extra_back', 'mp_tag_menu_players', 'mp_tag_menu_all', 'mp_tag_keeplock', 'mp_tag_back', 'mp_team1v1', 'mp_team1v1_xrec', 'mp_team1v1_xrec_saves', 'mp_team1v1_readylag', 'mp_team1v1_teamlock', 'mp_tag_rules', 'mp_tag_neutral', 'mp_tag_cpu_extra', 'mp_teams12', 'mp_cpu_lineup', 'mp_jobs_online', 'mp_cpu_jobs12', 'mp_cpu_pool', 'mp_party_panel', 'mp_proper_menu', 'mp_team_preset', 'mp_room_overflow', 'mp_room_start_loss', 'mp_member_table_late', 'mp_member_table_lost', 'mp_ptp_reopen', 'mp_team_lobby', 'mp_view_settings', 'mp_analog_walk', 'mp_ko_decided', 'mp_team_stale_ffa', 'mp_watch_ko_rollback', 'mp_watch_ko_lockstep', 'mp_rb_cutin', 'mp_rb_hold_guess', 'mp_rb_summon_mixed', 'mp_rb_crystal_stop', 'mp_rb_orb_resync', 'mp_rb_hold_lag', 'mp_rb_orb_billboard', 'mp_rb_fx_block', 'mp_rb_ts_lead', 'mp_rb_ts_start', 'mp_rb_hpb_frame', 'mp_rb_textpool', 'mp_rb_late_start', 'mp_rb_resync_over_load', 'mp_adjlv_owner', 'mp_adjlv_ownrow', 'mp_fx_timer', 'mp_fx_heap', 'mp_rb_resync_ffa', 'mp_rb_ground_guess', 'mp_ffa_pending_tagin', 'mp_rb_floorq_miss', 'mp_rb_floorq_brain', 'mp_ffa_out_predicts', 'mp_rb_out_lastwords', 'mp_rb_intro_replay', 'mp_rb_finish_ph4', 'mp_rb_finish_frame', 'mp_decided_finish', 'mp_rb_loadresim_tt', 'mp_rb_firstwait', 'mp_rb_summon_tt', 'mp_rb_scenewait', 'mp_rb_loadstep', 'mp_rb_loadstep90', 'getenv_hot', 'mp_net_slowhost', 'mp_net_slowhost_ls', 'mp_direct_lanpref', 'mp_net_farping', 'mp_direct_lantell', 'mp_rb_agree', 'mp_rb_agree_slow', 'mp_rb_rebuild_slow', 'mp_match_end', 'mp_rb_midfin', 'mp_rb_xas_hold', 'mp_rb_badpage', 'mp_rb_loadresim_l30', 'mp_rb_resync_camshown', 'mp_rb_resync_fxheap', 'mp_rb_resync_models', 'mp_rb_resync_bones', 'mp_rb_resync_xas', 'mp_rb_out_catchup', 'mp_rb_xas_ahead', 'mp_rb_glide', 'mp_rb_slow_link', 'mp_rb_event_delay', 'mp_rb_stale_barrier', 'mp_adjtbl_ignored', 'mp_rb_peer_left_ko', 'mp_ls_peer_left_ko', 'mp_rb_lockhold_journal', 'mp_snd_prelink', 'mp_rb_age_resim', 'mp_rb_tt_hostexact', 'mp_ttdrv_roster', 'mp_ffa_dup_pick', 'mp_ffa_nav', 'mp_teams_nav', 'mp_teams_nav_member', 'mp_teams_mirror', 'mp_job_drawer', 'mp_menu_cache', 'mp_menu_late', 'mp_menu_gpu', 'mp_net_menu_fps', 'mp_lobby_first', 'mp_oppinfo_pages', 'mp_oppinfo_late', 'mp_extra_lock_ffa', 'mp_extra_lock_2v2', 'mp_ffa_onlook']) if a.baseline else [])
    if a.extended and not a.only:
        names += [n for n in EXTENDED if n not in names]
    if a.all and not a.only:
        names += [n for n in CHECKS if n not in names]
    if not a.only:
        names = [n for n in names if n not in PARKED]
    results = {}
    t0 = time.time()
    if os.environ.get('TT_CHILD') and len(names) == 1:   # a child of the parallel run: one check, result in the exit status
        host_pairs(names[0])
        ok, lines = run_check(a, names[0], os.path.join(out, names[0]))
        for dp, _, fs in os.walk(os.path.join(out, names[0])):   # a game that drew nothing passes no check, whatever its log says
            for f in fs:
                if f.startswith('run_') and f.endswith('.log') and sum('ran into empty memory' in l for l in log_lines(os.path.join(dp, f))) >= 10:
                    ok = False; lines.append('FAIL  %s: the game drew nothing (its drawing lists were empty)' % f)
                if f.startswith('run_') and f.endswith('.log') and 'wants_vulkan' in fs and any('[RT] Vulkan window failed' in l for l in log_lines(os.path.join(dp, f))):
                    ok = False; lines.append('FAIL  %s: Vulkan was asked for and the game ran on OpenGL (no Vulkan on this display)' % f)
        print('\n'.join(lines))
        print('CHECK %s: %s' % (names[0], 'PASS' if ok else 'FAIL'))
        sys.exit(0 if ok else 1)
    if names == ['sp_tag'] and not a.only:   # the plain single-player run (no --baseline): in this process, logs in OUT/tag
        ok, lines = run_check(a, 'sp_tag', os.path.join(out, 'tag'))
        print('\n'.join(lines))
        print('RESULT: ' + ('PASS' if ok else 'FAIL') + '  (logs in %s)' % out)
        sys.exit(0 if ok else 1)
    if not os.environ.get('TT_NO_GATE') and names != ['sp_boot_menu']:   # first: does the game show its menu and a fight at all? (on this machine)
        ok, lines = check_sp_boot_menu(a, os.path.join(out, 'sp_boot_menu'))
        if not ok:
            print('\n'.join(lines)); print('RESULT: FAIL  (sp_boot_menu: the game does not get to its menu or shows nothing; the other checks were not started; logs in %s)' % out)
            sys.exit(1)
        print('PASS  sp_boot_menu (first)', flush=True); names = [n for n in names if n != 'sp_boot_menu']
    # parallel: every check is a child process of this script (--only NAME) with its own out subdir and log; the longest checks first
    tf = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'check_times.json')   # seconds of each check in an earlier run; a finished run writes OUT/check_times.json (copy it here now and then)
    times = json.load(open(tf))
    order = sorted(names, key=lambda n: -times.get(n, 200 if n.startswith('mp_') else 90))
    h = hashlib.sha256(' '.join(a.env_extra).encode())
    for f in ('psprecomp_runtime', 'shaders.pack'):
        with open(os.path.join(a.work, 'build', f), 'rb') as fh:
            h.update(hashlib.file_digest(fh, 'sha256').digest())
    idf = os.path.join(out, 'build.id')
    if a.resume:
        if not os.path.exists(idf) or open(idf).read() != h.hexdigest():
            sys.exit('--resume: %s is not a run of this build and --env' % out)
        for n in list(order):
            if not os.path.isdir(os.path.join(out, n + '.desktop')) and any(l == 'CHECK %s: PASS' % n for l in log_lines(os.path.join(out, n, 'check.log'))):   # (a pass on the rerun after a desktop failure is no pass yet)
                results[n] = (True, times.get(n, 0)); order.remove(n)
        print('resumed: %d checks passed before, %d to run' % (len(results), len(order)), flush=True)
    open(idf, 'w').write(h.hexdigest())
    for n in order: shutil.rmtree(os.path.join(out, n + '.desktop'), ignore_errors=True)   # an earlier run's failure says nothing about this one
    pending, running, trouble = list(order), {}, 0
    where = {n: 'earlier' for n in results}
    rem, rem_ok, retried, used = None, False, set(), set()
    if a.remote:
        rem = tt_remote.Remote(a.remote)
        ok_r, why = rem.probe()
        print('remote %s: %s' % (a.remote, why if ok_r else 'NOT used: ' + why), flush=True)
        if ok_r:
            err = rem.prepare(a.work, os.path.dirname(os.path.abspath(__file__)), a.save_b or bt_save_b())
            if err:
                print('remote %s: NOT used: setup failed: %s' % (a.remote, err), flush=True)
                ok_r = False
        rem_ok = ok_r
        if a.jobs == 0 and not rem_ok:   # the remote only: never fall back to this host
            print('RESULT: FAIL  (--jobs 0 and the remote cannot be used: nothing was run)', flush=True)
            sys.exit(2)
    cores = os.cpu_count() or 4
    last_start, last_rstart, throttled, last_watch = 0.0, 0.0, False, 0.0
    child_args = ['--seconds', str(a.seconds), '--max-bad-cam', str(a.max_bad_cam), '--min-changes', str(a.min_changes), '--partner-char', str(a.partner_char),
                  '--enemy2-char', str(a.enemy2_char)] + [x for kv in a.env_extra for x in ('--env', kv)]

    def local_room():
        """True when another local check may start: under --jobs and (unless --no-throttle) the load other sessions put on the host (load average minus about 2.2 per
        running check of this run) leaves room for it on the cores."""
        nonlocal throttled
        if a.jobs == 0 and rem_ok:   # --jobs 0: the remote only (e.g. this host cannot render)
            return False
        nloc = len([1 for v in running.values() if not v[4]])
        if nloc >= max(1, a.jobs):
            return False
        if a.no_throttle or nloc == 0:
            return True
        ext = max(0.0, os.getloadavg()[0] - 2.2 * nloc)
        if ext + 2.2 * (nloc + 1) > cores:
            if not throttled:
                print('THROTTLE: other load %.1f on %d cores, %d local check(s) running: waiting before the next local start' % (ext, cores, nloc), flush=True)
                throttled = True
            return False
        throttled = False
        return True

    def start_local(n):
        d = os.path.join(out, n)
        os.makedirs(d, exist_ok=True)
        cmd = [sys.executable, os.path.abspath(__file__), '--work', a.work, '--out', out, '--only', n] + child_args + (['--save-b', a.save_b] if a.save_b else [])
        lf = open(os.path.join(d, 'check.log'), 'w')
        running[n] = (subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT, env=dict(os.environ, TT_CHILD='1', **({'TT_SLOT_HALF': '0'} if a.remote else {})), start_new_session=True), time.time(), lf, 'local', False)
        where[n] = 'local (after a desktop failure)' if n in retried else 'local'
        print('START %s on local (%d running)' % (n, len(running)), flush=True)

    def start_remote(n):
        d = os.path.join(out, n)
        os.makedirs(d, exist_ok=True)
        lf = open(os.path.join(d, 'check.log'), 'w')
        running[n] = (rem.start(n, child_args, lf), time.time(), lf, 'desktop', True)
        where[n] = 'desktop'
        used.add('desktop')
        print('START %s on desktop (%d running)' % (n, len(running)), flush=True)

    TWO_HOSTS = ('mp_room_12', 'mp_room_16')   # they put a part of their copies on the desktop themselves

    if rem_ok:   # first, one at a time, with the desktop to themselves: later its load from our own checks refuses their copies
        pending.sort(key=lambda n: n not in TWO_HOSTS)

    def two_hosts_now():
        return any(n in running for n in TWO_HOSTS)

    HARD = ('TTVS', 'BANTER', 'ROSTER', 'RESULT', 'CLOUD', 'DESYNC')

    def real_difference(n):
        """The remote check failed because the two copies really differ (not a walk timeout / short battle / ssh trouble)."""
        try:
            ls = open(os.path.join(out, n, 'check.log'), errors='replace').read().splitlines()
        except OSError:
            return False
        for l in ls:
            if l.startswith(HARD) or (l.startswith('NETSYNC') and 'mismatch' in l and 'too short' not in l) or (l.startswith('FAIL') and re.search(r'(desyncs|mismatched) [1-9]', l)):
                return True
        return False

    while pending or running:
        now = time.time()
        if rem_ok and any(v[4] for v in running.values()) and now - last_watch >= 15:   # the user starts a game there: off the desktop at once (its checks run locally instead)
            last_watch = now
            why = rem.busy_now()
            if why:
                print('remote %s: busy now (%s): stopping its checks, rerunning them locally, desktop off for the rest of this run' % (a.remote, why), flush=True)
                rem.kill()
                rem_ok = False
                for n in [n for n, v in running.items() if v[4]]:
                    p_, t_, lf_, wh_, _ = running.pop(n)
                    lf_.close()
                    try:
                        os.killpg(p_.pid, signal.SIGTERM)
                    except OSError:
                        pass
                    rem.fetch(out, n)
                    os.replace(os.path.join(out, n, 'check.log'), os.path.join(out, n, 'check.desktop_stopped.log'))
                    pending.insert(0, n)
                    retried.add(n)
        far = next((i for i, n in enumerate(pending) if a.jobs == 0 or n not in retried and n not in TWO_HOSTS and n not in LOCAL_ONLY), None)   # (not only the first in line: a check that has to run here kept the desktop idle)
        if rem_ok and far is not None and not two_hosts_now() and not any(n in TWO_HOSTS for n in pending) and len([1 for v in running.values() if v[4]]) < max(1, a.remote_jobs) and now - last_rstart >= 10:
            start_remote(pending.pop(far))
            last_rstart = time.time()
        elif pending and now - last_start >= 15 and local_room():
            near = next((i for i, n in enumerate(pending) if (n not in RAY_QUERY or not rem_ok or n in retried) and not (n in TWO_HOSTS and two_hosts_now())), None if two_hosts_now() else 0)
            if near is not None:
                start_local(pending.pop(near))
                last_start = time.time()
        time.sleep(2)
        for n in list(running):
            p, t, lf, wh, is_rem = running[n]
            if p.poll() is None:
                continue
            lf.close()
            del running[n]
            rc = p.returncode
            if is_rem:
                got = rem.fetch(out, n)
                txt = open(os.path.join(out, n, 'check.log'), errors='replace').read()
                if rc == 255 or not got or ('CHECK %s:' % n) not in txt:   # ssh / setup trouble, not a verdict
                    # One check without a verdict says nothing about the others: the desktop stays in use while it answers (28 Dec: win_pread, whose compiler is not there, ended
                    # the desktop's part of a full run, and the clean-up stopped the two checks beside it).
                    trouble += 1
                    ok_r, why = rem.probe(max_load_frac=99) if trouble < 6 else (False, 'the sixth time')
                    print('remote %s: no verdict (rc %d) for %s: rerunning it locally%s' % (a.remote, rc, n, '' if ok_r else ', desktop off for the rest of this run (%s)' % why), flush=True)
                    if not ok_r:
                        if rem_ok: rem.cleanup()
                        rem_ok = False
                    os.replace(os.path.join(out, n, 'check.log'), os.path.join(out, n, 'check.remote_failed.log'))
                    pending.insert(0, n)
                    retried.add(n)
                    continue
                if rc == 0 and n not in retried and n not in RAY_QUERY and a.jobs and skip_reason(txt.splitlines()):   # (something is missing there: it says so and tests nothing)
                    print('SKIPPED %s on desktop: running it locally' % n, flush=True)
                    pending.insert(0, n)
                    retried.add(n)
                    continue
                if rc != 0 and not real_difference(n) and not (a.jobs == 0 and n in retried):   # (--jobs 0: one retry on the remote, then its verdict stands)
                    print('FAIL  %s on desktop (%.0f s) without a real difference (timing): rerunning it locally' % (n, time.time() - t), flush=True)
                    shutil.rmtree(os.path.join(out, n + '.desktop'), ignore_errors=True)
                    os.replace(os.path.join(out, n), os.path.join(out, n + '.desktop'))   # (kept: the rerun writes the same file names)
                    pending.insert(0, n)
                    retried.add(n)
                    continue
            results[n] = (rc == 0, time.time() - t)
            print('%s %s on %s (%.0f s)' % ('PASS ' if rc == 0 else 'FAIL ', n, where[n], time.time() - t), flush=True)
    json.dump({**times, **{n: round(v[1]) for n, v in results.items() if v[0]}}, open(os.path.join(out, 'check_times.json'), 'w'), indent=0, sort_keys=True)
    if rem and used:
        rem.cleanup()   # (also when it was switched off: kills anything left of this run there)
    print('placement: ' + ', '.join('%s=%s' % (n, where.get(n, '?')) for n in names), flush=True)
    reran = {n for n in results if results[n][0] and os.path.isdir(os.path.join(out, n + '.desktop'))}   # failed on the desktop first: a pass on the rerun does not clear it (docs/testing.md)
    ok = all(v[0] for v in results.values()) and not reran
    print('---- summary (%d checks, --jobs %d, wall %.0f s, sum of checks %.0f s) ----' % (len(results), a.jobs, time.time() - t0, sum(v[1] for v in results.values())))
    for n in names:
        okn, secs = results[n]
        first, skipped = '', None
        okn = okn and n not in reran
        try:
            ls = open(os.path.join(out, n + ('.desktop' if n in reran else ''), 'check.log'), errors='replace').read().splitlines()
            fails = [l for l in ls if l.startswith(('FAIL', 'NETSYNC', 'DESYNC', 'TTVS', 'BANTER', 'ROSTER', 'RESULT', 'CLOUD', 'walk failed')) and not l.startswith('FAIL  mp_diverge')]
            first = (fails[0] if fails else '')[:150]
            skipped = skip_reason(ls) if okn else None
        except OSError:
            pass
        known = ''
        try:
            if n in KNOWN_FAIL and 'KNOWN FAIL' in open(os.path.join(out, n, 'check.log'), errors='replace').read():
                known = 'KNOWN FAIL (%s)' % KNOWN_FAIL[n]
        except OSError:
            pass
        print('%s  %-24s %4.0f s  %s' % ('SKIPPED' if skipped else 'KNOWN-FAIL' if known else 'PASS' if okn else 'FAIL', n, secs, skipped or known or ('' if okn else ('(passed on a rerun) ' if n in reran else '') + first + '   [' + os.path.join(out, n + ('.desktop' if n in reran else '')) + ']')))
    if a.baseline and not a.no_online and not a.no_xdev and not a.only:   # the real devices (own dirs there; skipped with a printed reason when offline / busy)
        try:
            r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'xdev_test.py'), '--work', a.work, '--targets', a.xdev_targets, '--out', os.path.join(out, 'xdev')], timeout=4500)
            print('xdev (cross-device online test): ' + {0: 'PASS or skipped', 1: 'FAIL', 2: 'could not run (not counted)'}.get(r.returncode, 'rc %d' % r.returncode))
            ok = ok and r.returncode != 1
        except subprocess.TimeoutExpired:
            print('xdev: timed out (not counted)')
    print('RESULT: ' + ('PASS' if ok else 'FAIL') + '  (logs in %s)' % out)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
