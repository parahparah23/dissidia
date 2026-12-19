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
(docs/tag-team.md, "Regression: reading a failure"). --only runs the named checks (sp_tag, sp_plain, mp_same_lan, mp_div_<mode>_<lan|internet>, mp_div_stale_team2_lan, sp_3v3_extras). --extended adds the release-only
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
import json
import os
import re
import math
import shutil
import signal
import subprocess
import sys
import tempfile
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
    ('mp_same_lan', ['--same', '--mode', 'team2', '--net', 'lan']),
    ('mp_div_team2_lan', ['--mode', 'team2', '--net', 'lan', '--slow', 'a']),
    ('mp_div_team2_internet', ['--mode', 'team2', '--net', 'internet', '--slow', 'b']),
    ('mp_div_team2_lag', ['--mode', 'team2', '--net', 'lan', '--slow', 'a', '--env', 'PSPRECOMP_NET_SIMLAG=100,20,1']),   # 7 Dec: 100 ms link. The REMATCHLINK net forced "connected" 2.5 s into the first match's start: desync from frame 0 (with PSPRECOMP_TAGTEAM_REMATCHGATE_OLD=1 added to --env this must FAIL)
    # 11 Dec: a member that is not listening yet must still get every word: the 100 ms link (input delay 5-6, the lead runs 9 words ahead) and the member sends nothing
    # for its first 1.5 s (PSPRECOMP_TEST_TTLOCK_MUTE_MS). The newest 8 words alone lost word 0 for good and both copies waited for ever (the start barrier made it
    # every other run of mp_div_team2_lag; the RP6 as a late third human). PSPRECOMP_TTLOCK_WANT_OLD=1 (--env) makes it fail.
    # 11 Dec (xdev team3 host crash): tag rollback with forced rollbacks (every 5th frame re-simulated) across the extras' set-up. Two bugs spun the game in
    # `libc: _exit: something wrong`: the extras' damage-module copies (host statics, PSPRECOMP_TTRB_AFD_OLD=1) and the sound heap learned line by line
    # (a sound object's vtable undone, PSPRECOMP_ROLLBACK_SKEEP_LEARN_ALL=1). Each hit about 1 run in 2-3 (one run of this check is not a proof).
    ('mp_rb_team3_force', ['--mode', 'team3', '--net', 'lan', '--slow', 'a', '--env', 'PSPRECOMP_ROLLBACK=1 PSPRECOMP_TTROLLBACK=1 PSPRECOMP_ROLLBACK_FORCE=5 PSPRECOMP_ROLLBACK_FORCE_LIGHT=1']),
    ('mp_div_team2_mute', ['--mode', 'team2', '--net', 'lan', '--slow', 'a', '--env', 'PSPRECOMP_NET_SIMLAG=100,20,1 PSPRECOMP_TEST_TTLOCK_MUTE_MS=1500']),
    ('mp_div_stale_team2_lan', ['--mode', 'team2', '--net', 'lan', '--slow', 'b', '--stale']),   # B has played before (stale team records): the 26 Nov VS line-up / banter bug
    ('mp_div_team3_lan', ['--mode', 'team3', '--net', 'lan', '--slow', 'b']),
    ('mp_div_team3_internet', ['--mode', 'team3', '--net', 'internet', '--slow', 'a']),
    ('mp_div_ffa_lan', ['--mode', 'ffa', '--net', 'lan', '--slow', 'a']),
    ('mp_pack_bartz_internet', ['--same', '--mode', 'team2', '--net', 'internet', '--pack']),   # A has the Bartz D1 moves installed, B gets the pack online (27 Nov: ability costs + chrl row differed -> desync); fails (rc 2) without ~/dissidia/tt/s2/packmods_bartz (a built mods folder with bartz-dff)
    ('mp_div_fps90_internet', ['--mode', 'team2', '--net', 'internet', '--slow', 'a', '--fps-a', '120', '--fps-b', '90']),   # 27 Nov: every copy above 30 fps (one copy at 30 makes the group run at 30), an uneven-step rate (90) against 120: the fighters' first update took each machine's own frame step
    ('mp_div_unlocked_lan', ['--mode', 'team2', '--net', 'lan', '--slow', 'b', '--fps-a', '90', '--fps-b', '1000']),   # 1000 = the Unlocked setting
    ('mp_div_ffa_internet', ['--mode', 'ffa', '--net', 'internet', '--slow', 'b']),
]


EXTENDED = [   # release-only single-player checks (run with --extended; tools/full_regression.sh --release): one name per line, each handled by run_check()
    'sp_vig_wide',   # 9 Dec: the lock-on screen pulse reaches the real corners of a widescreen picture; PSPRECOMP_TAGTEAM_VIG_WIDE_OLD=1 (--env) makes it fail
    'sp_ffa_ko',
    'sp_ffa_tagin',
    'sp_lockhold_combo',
    'sp_chase_noslow',
    'sp_excore_ring',    # 19 Dec: texture offset steps (the EX core ring's flipbook) are not blended at 150 fps; real GPU (BT_GPU=auto, ~100 s); PSPRECOMP_INTERP_UVSTEP_OLD=1 (--env) makes it fail
    'sp_excore_light',   # 19 Dec: the EX core's pickup light stays on at 150 fps (no 1-in-5 gaps); needs a real GPU (BT_GPU=auto, ~100 s); PSPRECOMP_EXCORE_LIGHT_OLD=1 (--env) makes it fail
    'sp_dlc_look',
    'sp_3v3_extras',
    'sp_ffa_then_2v2',
    'sp_ffa_mirror_tagin',
    'mp_tag_forfeit',
    'mp_tag_forfeit_host',
    'mp_tag_forfeit_down',
    'mp_link_cycle',   # 9 Dec: online link layer after a match (net owner), 2 cycles each of rematch and leave-room; PSPRECOMP_LINKQUEUE_OLD=1 (--env) makes it fail
]

ONLINE_EXT = [  # release-only online checks (EXTENDED names, mp_diverge.py --forfeit: one player forfeits from the pause menu, BOTH copies must end the match as a forfeit, no disconnect pause)
    ('mp_tag_forfeit', ['--same', '--mode', 'team2', '--net', 'lan', '--forfeit', 'B', '--secs', '20']),   # the joiner forfeits (5 Dec: the other machine showed the disconnect countdown)
    ('mp_tag_forfeit_host', ['--same', '--mode', 'team2', '--net', 'lan', '--forfeit', 'A', '--secs', '20']),   # the host forfeits
    ('mp_tag_forfeit_down', ['--same', '--mode', 'team2', '--net', 'lan', '--forfeit', 'A', '--secs', '20', '--env', 'PSPRECOMP_TAGTEAM_TEST_FORFEITNOBODY=1']),   # 7 Dec: the forfeiter drives nobody at that frame (the AI holds his slot after a swap): the match must still end (FORFEITDOWN_OLD)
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
    ev = ['PSPRECOMP_TAGTEAM_JOBLOG=1', 'PSPRECOMP_TAGTEAM_JOBPROBE=1', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,0;24,0;9,0'] + a.env_extra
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
    "Also check if a tag in has their job effects"): online Teams (A B A, no CPUs, low HP so tag-ins come in), every copy sets a main job and a tag-in job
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
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_JOBLOG=1', 'PSPRECOMP_TAGTEAM_JOBPROBE=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '0',
           '--ffa-teams', '3', '--my-team', 'A:0,B:1,C:0', '--tag', '--job', '--secs', '200', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env]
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


def check_mp_cpu_jobs_mixed(a, out):
    """17 Dec (final review): a group with an older build. Copy B plays as a build from before the CPU edits (PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1: no "knows the CPU
    edits" beacon bit; PSPRECOMP_TAGTEAM_CPUJOB_OLD=1: the old CPU jobs). Online Teams, 2 humans + 6 CPU rows, low HP so the waiting rows and the tag-ins come in. The new
    copy A must use the old rule too: every CPU fighter that comes in ([JOBFX] init) has the same job on both copies, NETSYNC 0. PSPRECOMP_TAGTEAM_CPUJOBMIX_OLD=1 (on A)
    fails it (A used the new rule: rows 5.. and the tag-ins got other jobs)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_JOBLOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '2', '--cpus', '6',
           '--ffa-teams', '8', '--my-team', 'A:0,B:1', '--cpu-teams', '0,1,0,1,0,1', '--secs', '240', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env,
           '--env-b', 'PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1 PSPRECOMP_TAGTEAM_CPUJOB_OLD=1']
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the battle ran on both copies (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    got = {}
    for c in 'AB':
        p_ = os.path.join(out, 'run_%s.log' % c); L = log_lines(p_) if os.path.exists(p_) else []
        bt = next((i for i, l in enumerate(L) if '[OVL] resident overlay id=1 (battle)' in l), len(L))
        g = {}
        for l in L[bt:]:
            m = re.search(r'\[JOBFX\] init actor \S+ char (\d+) side (\d): member \d+.* job (\d+) ', l)
            if m and (int(m[1]), int(m[2])) not in g: g[(int(m[1]), int(m[2]))] = int(m[3])
        got[c] = g
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    both = sorted(set(got['A']) & set(got['B']))
    bad = {k: (got['A'][k], got['B'][k]) for k in both if got['A'][k] != got['B'][k]}
    v.note('fighters that came in (char, side): job  A %s  B %s' % (got['A'], got['B']))
    v.check(len(both) >= 6 and not bad, 'every fighter that came in has the same job on the new and the old copy (%d compared, mismatches (char, side): (A, B) %s)' % (len(both), bad))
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
    spectating starts while he waits for his tag-in. Fixes: KCR_NOPHASE / KCHOLD / KCONCE / SPEC_WAIT (docs/tag-team.md \"regression: extended checks\")."""
    v = Verdict()
    secs = 44
    for attempt in (1, 2):
        d = os.path.join(out, 'run%d' % attempt)
        lines = log_lines(fast_wait([fast_run(a, d, 'ffa4', ['PSPRECOMP_TAGTEAM_TEST_KILLHUMAN=3'] + a.env_extra, secs)])[0])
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


def check_chase_steal(a, out):
    """(14 Dec, desktop offline 2v2, user: "looks like chases are broken") retail has one chase controller; a second pair's chase start 0.3 s into the human's chase took it
    over and the human's chase was cut off. 2v2, CPUs fighting (BT_NO_FREEZE=1): FORCECHASE slotC on slotH at 10 s, FORCECHAIN = the two extras start a chase at 10.4 s.
    The second start must be refused ([CHASESTEAL]), the first pair must not be recovered out of its chase ("RECOVERY ... with another chase running"), its chase ends on
    its own, and both extras keep starting moves afterwards. PSPRECOMP_TAGTEAM_CHASESTEAL_OLD=1 (--env) fails it."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_FORCECHASE=slot1', 'PSPRECOMP_TAGTEAM_FORCECHASE_FOE=slot0', 'PSPRECOMP_TAGTEAM_FORCECHASE_NOGATE=1',
           'PSPRECOMP_TAGTEAM_FORCECHASE_AT=10', 'PSPRECOMP_TAGTEAM_FORCECHAIN=10.4']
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
    """(13 Dec, user: "the Chase slow: Chasers only option does not work. everyone is still slowed. this used to work awhile ago") FFA single player at 120 fps (the desktop), the CPUs' own chases
    (no FORCECHASE): spectate.cpp's chase-start hook (4 Dec) was registered after tagteam.cpp's and replaced it, so tag team never saw a real chase start and nobody outside a chase kept the normal step.
    Every chase start ([CHASEDBG] START) must reach tag team ([CHASE] start), and fighters outside the chase keep a normal step while the slow motion runs ([CHSTEP] out rows with ch1 < 1, step >= 1).
    PSPRECOMP_SPECTATE_CHASEHOOK_OLD=1 (--env) fails it."""
    v = Verdict()
    secs = 120
    for attempt in (1, 2):
        lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run%d' % attempt), 'ffa4', ['PSPRECOMP_TAGTEAM_CHASESTEPLOG=1', 'PSPRECOMP_TAGTEAM_LOG=1'] + a.env_extra, secs, fps=120)])[0])
        starts = [l for l in lines if re.search(r'\[CHASEDBG\] t=[\d.]+s START', l)]
        if starts:
            break
        v.note('attempt %d: no chase in %d s (CPU behaviour varies); %s' % (attempt, secs, 'retrying with more time' if attempt == 1 else 'giving up'))
        secs = int(secs * 1.5)
    if not v.check(bool(starts), 'the CPUs started a chase of their own ([CHASEDBG] START, %d)' % len(starts)):
        return v.ok, v.lines
    tt = [l for l in lines if re.search(r'^\[CHASE\] t=[\d.]+s start:', l)]
    v.check(len(tt) >= len(starts), 'every chase start reaches tag team\'s hook (%d [CHASE] start lines for %d chases)' % (len(tt), len(starts)))
    rx = re.compile(r'\[CHSTEP\] t=[\d.]+s (\w+) \S+ chase (IN|out)\s+step ([\d.]+) \(game ([\d.]+)\) clk [\d.]+ ch1 ([\d.]+)')
    rows = [m for m in (rx.search(l) for l in lines) if m]
    out_slow = [m for m in rows if m[2] == 'out' and float(m[5]) < 1.0]
    bad = [m for m in out_slow if float(m[3]) < 1.0]
    v.note('%d [CHSTEP] rows, %d of fighters outside the chase during its slow motion, %d of them slowed' % (len(rows), len(out_slow), len(bad)))
    v.check(len(out_slow) >= 20, 'fighters outside the chase were seen during its slow motion (%d rows, want >= 20)' % len(out_slow))
    # (a few rows at the chase's hit states 4 / 5 / 7 stay slow: another slow-motion channel (the hit stop of the chase's blow) is down too; 178 of 7444 rows in the first run)
    v.check(len(bad) <= 0.05 * max(1, len(out_slow)), 'fighters outside the chase keep the normal step (%d of %d rows slowed, at most 5 %%: the chase hit\'s own hit stop)' % (len(bad), len(out_slow)))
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
    # (13 Dec, user: "switching targets shows the red part of the bar for the diff of hp of the new target") a big panel changing fighter starts no damage ghost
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
    """FFA single player, ~45 s: from 8 s the extras' BRV is held at 1 and the first extra caught in its break hit stop is KO'd inside it (test aid TEST_BRKKO, like the RP6 13 Dec FFA where Kain's Jump broke and then KO'd Kuja).
    The break's state 1 switches the camera manager off (*0x08B3D6B8 +0x8BC = 0) and darkens the stage; its state 3 undoes it. Without the fix (PSPRECOMP_TAGTEAM_BRKSTOP_DEAD_OLD=1)
    a KO'd extra's damage handler was no longer stepped, so the manager stayed off: every camera frozen for the rest of the battle, the sky dark."""
    v = Verdict()
    env = ['PSPRECOMP_TAGTEAM_TEST_BRKKO=1'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 45)])[0])
    ko, _ = first_t(lines, r'\[BRKKO\] t=([\d.]+)s test: extra')
    v.check(ko is not None, 'an extra was KO\'d inside its break hit stop (%s)' % ('at %.1f s' % ko if ko is not None else 'no break seen'))
    on = [l for l in lines if '[BRKKO]' in l and 'camera manager on' in l]
    v.note(on[0].strip() if on else 'no 2 s report')
    v.check(bool(on) and on[0].rstrip().endswith('camera manager on 1'), 'the camera manager is back on 2 s after the KO (+0x8BC == 1)')
    v.check(any('[BRKSTOP]' in l for l in lines), 'the KO\'d extra\'s break hit stop was ended ([BRKSTOP])')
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
    """Hold L = lock on the EX Core (a hold fires [LOCKHOLD] 'L held'); L + another button (the assist call) must not. The headless fight has no EX Core out, so the line says 'no EX core out, nothing changes':
    it is printed exactly when the hold counted (the same decision that would move the lock to the core)."""
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    sc = os.path.join(out, 'script.txt')
    open(sc, 'w').write(LOCKHOLD_SCRIPT)
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'plain', ['PSPRECOMP_LOCKHOLD_LOG=1'] + a.env_extra, 10, script=sc)])[0])
    held = [l for l in lines if re.search(r'\[LOCKHOLD\] t=[\d.]+ owner \S+ L held', l)]
    combo = [l for l in lines if 'a combo, not a hold' in l]
    downs = [l for l in lines if re.search(r'\[LOCKHOLD\] t=[\d.]+ ctrl L DOWN', l)]
    v.check(len(downs) >= 3, 'the script\'s three L presses reached the game (%d [LOCKHOLD] ctrl L DOWN lines)' % len(downs))
    v.check(len(held) == 1, 'only the plain L hold counted as a hold (%d [LOCKHOLD] "L held" lines, want 1: the old build counted the L + Square one too)' % len(held))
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
        slow_out = [m for m in rows if m[2] == 'out' and float(m[5]) < 1.0]
        hum = [m for m in slow_out if m[1] == 'slotH']
        bad = [m for m in slow_out if float(m[3]) < 1.0]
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
        for kv in os.environ.get('TT_3V3_ENV', '').split():   # e.g. PSPRECOMP_TAGTEAM_EXTRALB_OLD=1: shows the check failing with the fix off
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
    # (15 Dec, #232: the tag-ins are the default picks (third row, one per copy); the old fixed cursors landed on a fighter another player had as his main,
    # which the FFA Player Select now greys out (user 15 Dec: nobody shares a fighter in FFA), so the pick could not be made)
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in range(20, 44):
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
            lineups[side] = sorted(re.sub(r'^team \d+:', '', t).replace('/You/', '/%s/' % side) for t in teams)
        else:
            lineups[side] = None
        extras[side] = sorted(re.findall(r'\[TTLOCK\] extra \d+ \(\w+, char (\d+), side (\d+)\) is human-driven', '\n'.join(lines)))
        xfiles[side] = re.findall(r'\[XAS\] t=[\d.]+s extra \w+ \(char (\d+), side \d\) got assist actor \w+: char (\d+) \(file id (\d+)', '\n'.join(lines))   # 9 Dec: the extras' assist files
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
            v.check(7 in fx and fx[7][0] == 'for100', 'copy A: Cecil\'s face strip is his own (for100), not Kain\'s for110 (%s)' % (fx.get(7),))
            rows = [l for l in lines if l.startswith('[RESHUD]') and 'rows:' in l and '(none)' not in l]
            nr = max((l.count(' R') for l in rows), default=0)
            v.check(nr >= 2, 'copy A: one reserve row per other player (most right rows %d, want 2; last: %s)' % (nr, rows[-1].strip() if rows else 'none'))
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
            toasts = [l for l in lines if '[TAGMENU]' in l and 'toast' in l]
            v.check(any(re.search(r'toast tagged in: ', l) for l in toasts), "copy A: the toast said his tag-in went through (%s)" % ('; '.join(t.strip()[-50:] for t in toasts) or 'no toast'))
        tagin[side] = [re.sub(r'\b0[0-9A-F]{7}\b,? ?', '', l.strip()) for l in lines if '[TAGMENU]' in l and 'tags in' in l and 'toast' not in l]
    v.check(bool(tagin['A']) and tagin['A'] == tagin['B'], 'both copies logged the same tag-in (%s / %s)' % (tagin['A'][:1] or 'none', tagin['B'][:1] or 'none'))
    return v.ok, v.lines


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
    for n in range(20, 44):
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
        asks = [int(m.group(1)) for l in lines for m in [re.search(r"\[ONLINEMS\] free-for-all: MAIN -> the game's Player Select on row (\d)", l)] if m]
        first[side] = asks[0] if asks else None
        tags = [l for l in lines if "[ONLINEMS] free-for-all: TAG-IN -> the game's Player Select" in l]
        v.check(len(asks) == 1 and len(tags) == 1, 'copy %s asked for its MAIN / TAG-IN once each (%d / %d)' % (side, len(asks), len(tags)))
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
    # (15 Dec, #232: the tag-ins are the default picks (third row, one per copy); the old fixed cursors landed on a fighter another player had as his main,
    # which the FFA Player Select now greys out (user 15 Dec: nobody shares a fighter in FFA), so the pick could not be made)
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in range(20, 44):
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


def check_mp_own_start(a, out):
    """#232 spike 0.2a (docs/own-session.md): an online battle started from our own copy of the battle tables, without retail's Communications Enter steps.
    Run 1: a normal two-copy free-for-all (mp_menus.py --mode ffa --battle) writes the setup and party tables at retail's mode-5 start (PSPRECOMP_OWNSTART_DUMP).
    Run 2: the same walk with PSPRECOMP_TEST_OWNSTART_TABLES=<those files>: the host writes the tables itself, the members' sync waits answer ready, the session sends are
    skipped, and retail's own state-37 handler leaves for the mode-5 start. 15 Dec bug: the Free-for-all players screen kept the host's pad in battle (it only let go after
    0.4 s without a setup screen tick in the menus; this start has no such gap), so the host's Cross never reached the VS card and the battle never started.
    Asserts: both runs rc 0; run 2's host logs the own start reaching the mode-5 start; every copy of run 2 logs [TTLOCK] start and NETSYNC 0 mismatched.
    PSPRECOMP_TAGTEAM_FFAOPAD_OLD=1 (--env) makes it fail (run 2 stays on the VS card)."""
    import fcntl
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in range(20, 44):
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB); lock = (n, f); break
        except OSError:
            f.close()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    tables = os.path.join(os.path.abspath(out), 'tables')
    os.makedirs(tables, exist_ok=True)
    def walk(sub, extra):
        d = os.path.join(out, sub); os.makedirs(d, exist_ok=True)
        env = ' '.join(['PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_OWNSTART_PROBE=1', 'PSPRECOMP_CLOUD=0'] + extra + list(a.env_extra))
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2',
               '--secs', '15', '--slot', str(lock[0]), '--out', d, '--env', env]
        return d, subprocess.run(cmd, capture_output=True, text=True)
    try:
        d1, r1 = walk('normal', ['PSPRECOMP_OWNSTART_DUMP=' + tables])
        v.check(r1.returncode == 0, 'run 1 (normal start, tables written) reached the fight (rc %d)%s' % (r1.returncode, '' if r1.returncode == 0 else ': ' + r1.stderr[-300:].replace('\n', ' | ')))
        have = all(os.path.exists(os.path.join(tables, n)) for n in ('setup.bin', 'party.bin'))
        v.check(have, 'run 1 wrote setup.bin and party.bin')
        if not have:
            return v.ok, v.lines
        d2, r2 = walk('own', ['PSPRECOMP_TEST_OWNSTART_TABLES=' + tables])
    finally:
        lock[1].close()
    v.check(r2.returncode == 0, 'run 2 (own start from the tables) reached the fight (rc %d)%s' % (r2.returncode, '' if r2.returncode == 0 else ': ' + r2.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(d2, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        if side == 'A':
            v.check(any('[OWNSTART] test start reached retail' in l for l in lines), 'host: the own start reached retail\'s mode-5 start')
        v.check(any('[TTLOCK] start' in l for l in lines), 'copy %s: the lock-step battle started ([TTLOCK] start)' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_own_records(a, out):
    """#232 spike 0.3 (docs/own-session.md, own_session.cpp): the fighter record blocks (5448 bytes per party row, built by each machine from its own save)
    also go over our side channel (PSPRECOMP_TEST_OWNREC=1, channel 6, chunks + CRC + acknowledgement). At retail's mode-5 start every copy compares each
    block it received on our channel with the bytes retail's PTP transfer put in its party table. 3 copies via mp_menus ffa --tag (2 rows per player).
    Asserts: rc 0; every copy received at least 4 blocks, all complete and the SAME bytes as retail's table; [TTLOCK] start and NETSYNC 0 on every copy.
    A measure (no fix, so no opt-out): it fails if the channel loses a block or our copy of the record differs from retail's."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    # (16 Dec: with the own setup exchange (phase 1, the default) retail's PTP transfer is skipped and the blocks are dropped when it ends, so the compare
    # saw 0 blocks: the measure needs retail's transfer, OWNSESSION_OLD)
    env = ' '.join(['PSPRECOMP_TEST_OWNREC=1', 'PSPRECOMP_TAGTEAM_OWNSESSION_OLD=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '15', '--slot', str(lock[0]), '--out', out, '--env', env]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'the three-copy free-for-all reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        tot = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[OWNREC\] at the battle start: (\d+) block\(s\) received on our channel, (\d+) differ', l)] if m]
        v.note('copy %s: %s' % (side, tot[-1] if tot else 'no compare line'))
        v.check(bool(tot) and tot[-1][0] >= 4 and tot[-1][1] == 0, 'copy %s: at least 4 blocks received, none differs from retail\'s table (%s)' % (side, tot[-1] if tot else 'none'))
        v.check(any('[TTLOCK] start' in l for l in lines), 'copy %s: [TTLOCK] start' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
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


def check_mp_ffa6_teams(a, out):
    """15 Dec (#232 phase 2, own teams): the online Free-for-all of SIX: 2 humans + 4 CPU teams (the players screen holds six teams: ADD CPU TEAM goes 2 -> 3 -> 4 -> 6),
    host layout PSPRECOMP_TAGTEAM_LOBBY_TEAMS=0,1,0,1,2,2 (each human with a CPU partner, two CPUs as the third team: 2 v 2 v 2). The member gets the wide layout in the roster
    ('W' tail), both copies build "6 players, 3 teams: 0,1,0,1,2,2 (assigned)", the six bodies get fids 0..5 (the second extra of a side 4 + side: the 15 Dec bug gave both extras
    of a side fid 2), hits only between teams, NETSYNC 0. PSPRECOMP_TAGTEAM_OWNTEAMS_OLD=1 (--env) fails it (four teams at most)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOBBY_TEAMS=0,1,0,1,2,2', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '2', '--cpus', '3',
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
    (only the fighters who started had rows); PSPRECOMP_TAGTEAM_ROTLVL_OLD=1 fails the level line when a CPU seat rotates into a slot (no CPU record: Lv1)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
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
        v.check('4' in b1 and set(b1) <= {'4', '5'}, 'copy %s: waiting seats rotated in (%s; seat 5 only when its team still fights)' % (side, ','.join(b1) or 'none'))
        if side == 'A':   # (15 Dec: the host's Battle Lobby row ON STAGE = 4)
            v.check(any("4 fighters on the stage (the lobby's ON STAGE)" in l for l in lines), "the host's lobby row ON STAGE puts 4 fighters on the stage")
        if side == 'A':   # (15 Dec: the players' teams come from their beacons, the last one seen when the pick row is gone; never the seat default)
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
        elif side == 'A':   # (17 Dec: the host's Battle Lobby comes first, while the players pick: it has the players' seats only, the CPU rows come later; the members never open it)
            hp = pnl[-1].split(',') if pnl else []
            v.check(bool(hp) and bool(hst) and sorted(hst[0].split(',')[:len(hp)]) == sorted(hp), "copy A: the host's Battle Lobby panel groups the players' seats as the host's layout (panel %s, host %s)" % (pnl[-1] if pnl else 'none', hst[0] if hst else 'none'))
        rch = [m.group(1) for m in (re.search(r'\[ROTATE\] t=[\d.]+s .*waiting seat \d+ \((?:player|CPU), ([^)]+)\) comes', l) for l in lines) if m]
        res = [l for l in lines if '[FFARES] result of the battle' in l]
        miss = [c for c in dict.fromkeys(rch[:len(b1)]) if not res or not re.search(r'\| \d+\. P\d+ %s[ +]' % re.escape(c), res[0])]
        lv1 = [c for c in dict.fromkeys(rch[:len(b1)]) if res and re.search(r'\| \d+\. P\d+ %s\S* CPU Lv1 ' % re.escape(c), res[0])]
        v.check(bool(res) and not lv1, 'copy %s: CPU seats that rotated in fight at the CPUs\' level, not Lv1 (%s)' % (side, ','.join(lv1) or 'ok'))
        v.check(bool(res) and bool(rch) and not miss, 'copy %s: the result has a row for every seat that rotated in (%s%s)' % (side, ','.join(rch[:len(b1)]) or 'none', '; missing ' + ','.join(miss) if miss else ''))
        drop = [l for l in lines if 'a second partner was queued' in l]
        v.check(len(drop) >= 2, 'copy %s: one extra a side at the start (%d second partners dropped)' % (side, len(drop)))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rotate_humans(a, out):
    """15 Dec (#232 rotation, more humans than the stage): a Teams battle of 4 humans with a tag-in each (teams A B A B), ON STAGE 3, every fighter
    AI-driven (PSPRECOMP_TAGTEAM_TEST_HUMANAI=1: the copies have no pads). The waiting player seat rotates in when a fighter of its team falls; a fallen
    player who still has a fighter goes to the END of his team's line and comes back with it later ("[ROTATE] ... goes to the end of its team's line
    with X left", then that seat comes in again); the same order on every copy, NETSYNC 0; the result has one row per player, with the fighter he came
    back with as his tag ("+X"). PSPRECOMP_TAGTEAM_ROTKEEP_OLD=1 (--env) fails it (a team whose seats still waited counted as out: the battle was decided
    before the waiting seat came in); PSPRECOMP_TAGTEAM_ROTBACK_OLD=1 fails it (a fallen seat had played: nobody went back in the line);
    PSPRECOMP_TAGTEAM_ROTPLAYERBIT_OLD=1 fails the 'is the player' line (the slot kept the old body's +0x5B0 bit 2 on the old owner's side: one run split A+C / B+D)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1', 'PSPRECOMP_TAGTEAM_TEST_HUMANAI=1'] + list(a.env_extra))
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
        r0 = next((i for i, l in enumerate(lines) if re.search(r"seat 0's \S+ tags out .* to the end of the line; waiting seat 4", l)), None)   # (16 Dec, device test: the tag-in stood at (0,0,0); TAGTEAM_TAGPOS_OLD=1 fails it)
        rb = next((m for l in reversed(lines[max(0, (r0 or 0) - 400):r0 or 0]) for m in [re.search(r'\[TAGMENU\] t=\S+ ([0-9A-F]{8}) going out stands at (-?[\d.]+),(-?[\d.]+),(-?[\d.]+) ', l)] if m), None)   # (17 Dec: the outgoing fighter's live place; the rebuild's logged pos is the side's spawn spot, which only matched while he stood near it)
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
        gb = [re.sub(r't=[\d.]+s rebuild [0-9A-F]{8}: ', '', l.strip()) for l in lines if 'gauges from the bench:' in l]   # (16 Dec: the fighter who went out comes back with his EX / assist gauges)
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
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
    # the switching press at 14.5 s, not 13.5: battle phase 3 (input on) starts at 13.5 s, a press there raced it (19 Dec, one run in two: L never seen)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '4', '--cpus', '0',
           '--ffa-teams', '4', '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--secs', '90', '--post-cross', '45', '--tagmenu', '12:0:0x100:400;14.5:0:0x100:400;17:0:tri', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = log_lines(os.path.join(out, 'run_A.log')) if os.path.exists(os.path.join(out, 'run_A.log')) else []
    tin = [i for i, l in enumerate(L) if re.search(r'\[TAGMENU\] t=.*his own .* tags in', l)]
    sw = [l for l in L[:tin[0] if tin else len(L)] if (mm := re.search(r'\[LOCKCHG\] t=([\d.]+)s .*local human\): lock (\w+)->(\w+) \(foe\)', l)) and 13.0 <= float(mm.group(1)) <= 16.5 and mm.group(2) != mm.group(3) and mm.group(2) != '00000000']
    v.check(bool(sw), 'copy A switched his lock to his other foe with L before the tag-in (%d lock changes at 13-16.5 s)' % len(sw))
    v.check(bool(tin), 'copy A tagged in his own tag-in')
    ts = [m for m in (re.search(r'\[TGTSYNC\] t=([\d.]+)s \w+ \(c\d+\) before: 2FC \w+ 300 (\w+) .* -> new foe (\w+)', l) for l in L[tin[0]:tin[0] + 400] if tin) if m][:1]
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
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
    ds = [l for l in L if '[NETSYNC] DESYNC' in l]   # (17 Dec: tag_live() for the lone battle let the queued extras spawn, differently on the machines)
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


def check_mp_team1v1_xrec_rp6(a, out):
    """17 Dec: the device pair itself: copy A (host, side 0) on the desktop's save, copy B on the RP6's (PSPRECOMP_TEST_SAVE_RP6, default ~/dissidia/tt/s2/saves/rp6/ms0),
    FIGHTERS 4, KOs on both sides: every 2nd-4th pick comes in with the same stats on both copies, no DESYNC."""
    sa = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_DESK', '~/dissidia/tt/s2/saves/desk131/ms0'))
    sb = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_RP6', '~/dissidia/tt/s2/saves/rp6_slot05/ms0'))   # (the RP6 played slot GameData05, here renamed to the first slot: the harness loads the first)
    return check_mp_team1v1_xrec(a, out, 'MP_SAVE=' + sb, fpp=4, kolist='slot0:30,slot1:40,slot0:50,slot1:60,slot0:70,slot1:80', save_a=sa)


def check_mp_team1v1_readylag(a, out):
    """18 Dec (user, Team 1 vs 1 RP6 + desktop: desync when Cecil tagged in fresh; the desktop finished the rebuild at lock-step frame 2855, the RP6 a frame later): the rebuild
    of a tag-in finishes on the same lock-step frame on every copy, also when one copy's files come later. As mp_team1v1_xrec_rp6 with copy B's files 3 frames late
    (PSPRECOMP_TAGTEAM_TEST_READY_LAG=3): no DESYNC. PSPRECOMP_TTLOCK_REBUILD_MIN_OLD=1 (--env) fails it (the minimum was rollback-only)."""
    sa = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_DESK', '~/dissidia/tt/s2/saves/desk131/ms0'))
    sb = os.path.expanduser(os.environ.get('PSPRECOMP_TEST_SAVE_RP6', '~/dissidia/tt/s2/saves/rp6_slot05/ms0'))
    return check_mp_team1v1_xrec(a, out, 'MP_SAVE=' + sb + ' PSPRECOMP_TAGTEAM_TEST_READY_LAG=3', fpp=4, kolist='slot0:30,slot1:40,slot0:50,slot1:60,slot0:70,slot1:80', save_a=sa)


def check_mp_team1v1_xrec_tagmenu(a, out):
    """17 Dec (user: desync when Cecil, the RP6's 4th pick, was TAGGED in by hand, fresh: base BRV 997 / HP 6756 on the desktop, 1036 / 9971 on the RP6; the desktop played save
    slot GameData00, the RP6 GameData05): mp_team1v1_xrec_rp6 with the tag-in menu instead of KOs: both players tag every reserve in fresh (SELECT + face), no DESYNC."""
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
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
    # 17 Dec (user: "the before battle summery and opponent info screen only showed 2 fighters from each team"): the VS cards show every reserve (VSALLRES_OLD) and the
    # opponent info page lists every opponent fighter (OPPINFO_ALLRES_OLD)
    vc = [l for l in L if '[TTVS] ffa cards' in l]
    v.check(bool(vc) and all(t.endswith('+%d' % (fpp - 1)) for t in vc[-1].split(':', 1)[-1].split()), 'the VS page shows each player\'s %d fighters (%s)' % (fpp, vc[-1].split(': ', 1)[-1] if vc else 'no [TTVS] ffa cards line'))
    op = [int(m.group(1)) for m in (re.search(r'\[OPPINFO\] page \w+: (\d+) opponent', l) for l in L) if m]
    v.check(bool(op) and op[-1] >= fpp, 'the opponent info page lists the %d opponent fighters (%s)' % (fpp, op[-1] if op else 'no [OPPINFO] page line'))
    inv = [l for l in L if '[INVIS]' in l and ' slot: ' in l and ' model 00000000 ' in l]   # (17 Dec: the side object's put-back zeroed a new graphics node: SLOTOBJ200_OLD)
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=900)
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


def check_sp_modesel_last(a, out):
    """17 Dec (user: "only have the cursor on it by default the first time you go to the menu, otherwise it's the last played mode"): Battle Mode > Tag Team Battle
    (tools/menu_shots.py, row 4), the Mode Select opens on Team 1 vs 1; Down, Cross (Team 2 vs 2, Party Select), Circle, Cross: it opens on Team 2 vs 2.
    PSPRECOMP_TAGTEAM_MSLAST_OLD=1 (--env) fails it (Team 1 vs 1 every time)."""
    v = Verdict()
    env = dict(os.environ, MENU_WORK=os.path.abspath(a.work), PSPRECOMP_CLOUD='0')
    for kv in a.env_extra:
        k, _, val = kv.partition('='); env[k] = val
    subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'menu_shots.py'), 'start', os.path.join(out, 'ms'), '--nav', 'down,down,down,down,cross,down,cross,circle,cross'],   # (menu_shots empties its out dir)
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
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
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_TEST_NOTNEUTRAL=300', 'PSPRECOMP_TAGTEAM_TAGMENU_FREE=1', 'PSPRECOMP_TAGTEAM_TEST_TAGENTR=60'] + list(a.env_extra))   # (16 Dec: TAGENTR: the tag-in waits for an entrance first; TAGWAIT2_OLD then skips the neutral wait's line)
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=600)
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=2400)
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
    the host's FIGHTERS at 3 (test aid PSPRECOMP_TAGTEAM_TEST_FPP=3), low HP: every copy picks a main, a tag-in and a 3RD (event pick 3), the members get the host's
    limit and every player's picks in the roster, a 3rd pick comes in on a KO (an order entry past the record's rows), the same entries on every copy, NETSYNC 0.
    PSPRECOMP_TAGTEAM_FIGHTERS_OLD=1 fails it (no 3RD field: the pick is refused)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=3', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team2', '--battle', '--n', '4',
           '--my-team', 'A:0,B:1,C:0,D:1', '--tag', '--extra', '1', '--job', '--secs', '240', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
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
    xj = {}
    for c in 'ABCD':
        for m in (re.search(r'\[FIGHTERS\] my pick 3\'s job: (\d+) \(char (\d+)\)', l) for l in L[c]):
            if m: xj[int(m.group(2))] = int(m.group(1))
    fj = [(int(m.group(1)), int(m.group(2))) for m in (re.search(r'\[FIGHTERS\] char (\d+) \(pick 3\) fights with job (\d+)', l) for c in 'ABCD' for l in L[c]) if m]
    v.check(bool(fj) and all(xj.get(ch) == j for ch, j in fj) and len({ch for ch, _ in fj} & set(came)) > 0, '3rd picks fight with their owner\'s job (set %s, fought %s; PSPRECOMP_TAGTEAM_XJOB_OLD=1 = default job)' % (xj, sorted(set(fj))))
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
    # 16 Dec (CPU edits, user: "allow people to edit the cpus on their team including removing fighters or the cpu entirely" / "adding cpus to your team is fine, allow it")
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
    # 17 Dec (user: "Adding a Random fighter to a CPU when no character is left for that slot shows nothing"): a Random add gets a fighter (here the pool is big enough
    # either way; mp_cpu_pool runs the short pool, where PSPRECOMP_TAGTEAM_CPURAND_OLD=1 fails)
    ra = [l for l in mm if 'cpuedit: A CPU 0 after the Random add' in l]; rx = re.search(r'"x": \[(\d+)', ra[-1]) if ra else None
    v.check(bool(rx) and int(rx.group(1)) > 0, 'copy A (host): a Random add of CPU 0\'s 3rd gets a fighter (char %s)' % (rx.group(1) if rx else 'none'))
    v.check(be_all.get('A') and be_all.get('A') == be_all.get('B') and ch2 > 0 and len(be_all['A']) > 1 and be_all['A'][1][0] == str(ch2), 'both copies: the battle uses the edited CPU line-up (new CPU 1 = char %d; %s / %s)' % (ch2, be_all.get('A'), be_all.get('B')))
    for c in 'AB':
        v.check(any(re.search(r'\[CPUEDIT\] battle: CPU fighter char %d .* fights with job 7' % ch2, l) or re.search(r'\[JOBFX\] init actor \S+ char %d .* job 7 ' % ch2, l) for l in L[c]), 'copy %s: the battle gives the edited CPU fighter (char %d) the job a player set (Black Mage)' % (c, ch2))
    # 16 Dec (user, RP6: "pressing O brings up the retail "disconnect" dialog box. I was trying to exit the new party panel submenu")
    v.check(any('the Circle that closes one of our panels is ours' in l for l in L['B']), 'copy B: the Circle that closes the party panel never reaches the retail screen')
    st = [l for l in mm if 'cpuedit: B state after the Circle' in l]
    v.check(bool(st) and '"screen":true' in st[-1] and '"panel":[0,' in st[-1], 'copy B: after a real Circle the panel is closed and the players screen still has the screen (no retail disconnect dialog; %s)' % (st[-1][-120:] if st else 'no state'))
    fl = [l for l in L['A'] if '[EVENT] tt.fpp' in l]
    v.check(len(fl) >= 3 and 'OK FIGHTERS 3' in fl[0] and 'ERR' in fl[1] and 'FIGHTERS floor' in fl[1], 'the host\'s FIGHTERS stops at the biggest team (3 members): the first step down passes, the second is refused')
    v.check(any('[PARTYPANEL] FIGHTERS floor' in l for l in L['A']), 'copy A (host): the floor refusal says why')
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=500)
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
    PSPRECOMP_TAGTEAM_TEAMSPRESET_OLD=1 fails it (retail's party flow, no preset). 16 Dec: also the host places every member and locks the room at once,
    no copy posts its own join; PSPRECOMP_TAGTEAM_FASTPS_OLD=1 fails it."""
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
        v.check(not any('joins Party' in l for l in lines), 'copy %s: posts no join of its own' % side)
        if side == 'A':
            v.check(any('Team 3 vs 3: the Teams mode with two teams of 3' in l for l in lines), 'copy A (host): Team 3 vs 3 is the Teams mode with a preset')
            v.check(any('Team 3 vs 3: 2 CPU row(s) for 4 player(s)' in l for l in lines), 'copy A (host): two CPU rows fill the teams')
            v.check(not any('DONE refused' in l for l in lines), 'copy A (host): DONE was not refused')
            v.check(any("[FASTPS] host placed the room's members at once" in l for l in lines), 'copy A (host): places every member itself (no hidden Party Select joins)')
            v.check(any('[FASTPS] all 4 members placed: the host locks the room now' in l for l in lines), 'copy A (host): locks the room at once (no 10 s countdown)')
        lay = [m.group(1) for l in lines for m in [re.search(r'\[TEAMS\] 6 players, 2 teams: ([\d,]+)', l)] if m]
        v.check(bool(lay) and lay[0].split(',').count('0') == 3 and lay[0].split(',').count('1') == 3, 'copy %s: the battle builds two teams of three (%s)' % (side, lay[0] if lay else 'none'))
        if lay:
            if first is None: first = lay[0]
            else: v.check(lay[0] == first, 'copy %s: the same layout as copy A' % side)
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
           '--ffa-teams', '12', '--my-team', 'A:0,B:1,C:0', '--cpu-teams', '1,0,1,0,1,0,1,0,1', '--secs', '600', '--rematch', '1', '--slot', str(lock[0]), '--out', out, '--env', env]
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
        elif side == 'A':   # (17 Dec: the host's Battle Lobby comes first, before the CPU rows: its panel has the players' seats only; the members never open it)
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
        ds = sum(1 for l in lines if l.startswith('[NETSYNC] DESYNC'))   # (17 Dec: the count restarts each battle; a first-battle split a resync patched passed)
        v.check(bool(mm) and mm[-1] == 0 and ds == 0, 'copy %s: NETSYNC desyncs %d in every battle (mismatched %s)' % (side, ds, mm[-1] if mm else 'no count'))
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
        if side == 'B':   # (17 Dec, user: "On the client side, custom game mode shows as FFA"; PSPRECOMP_TAGTEAM_ROOMTYPE_OLD=1 fails it)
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
           '--secs', '10', '--slot', str(lock[0]), '--out', out, '--env', env]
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
            # (19 Dec, user: "the targeting marker needs to work properly for players 3-6"): the "you are targeted" marker of C's HUD is about its extra: the
            # fighter it counts as "me" and as the player's own ("hum") is the extra, and an enemy whose target word names the extra lights it. HUDSIDE_OLD: hum = slot 0's fighter.
            xa = [m.group(1) for l in lines for m in [re.search(r'\[LOCALPL\] .* ([0-9A-F]{8}) \(extra, char \d+\): this machine\'s local player now', l)] if m]
            au = [m for l in lines for m in [re.search(r'\[LOCKIND\] audit \S+ ([0-9A-F]{8}) c\d+: \+2FC ([0-9A-F]{8}) \+300 ([0-9A-F]{8}) .* me ([0-9A-F]{8}) hum ([0-9A-F]{8}) -> (ON|off)', l)] if m]
            mine = [m for m in au if xa and m.group(4) == xa[0]]
            v.note('copy C: %d marker audit lines, %d about its extra, %d ON' % (len(au), len(mine), sum(m.group(6) == 'ON' for m in mine)))
            v.check(bool(mine) and all(m.group(5) == m.group(4) for m in mine), 'copy C: the marker\'s own fighter is its extra (me == hum; %s)' % (sorted(set((m.group(4), m.group(5)) for m in mine))[:3] if mine else 'no audit line about the extra'))
            v.check(all((m.group(6) == 'ON') == (xa[0] in (m.group(2), m.group(3))) for m in mine), 'copy C: the marker lights exactly when an enemy\'s target names its extra')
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
    # (user: "use vaan from my Ender save, he has a manual summon"): the user's Ender save (pulled from the RP6, docs/testing.md) when it is here: C picks Vaan
    # (char 30, stone 28); else the test aid writes stone 18. TT_ENDER_SAVE = its ms0 folder.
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
        rb = [l for l in lines if re.search(r'\[SUMSTONE\] t=[\d.]+s side 1: entry rebuilt for partner %s .*stone \d+ -> %d' % (X, stone), l)]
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
    1.5 s (an HP attack in EX Mode starts the burst). Asserts on every copy: [EXMODE] "EX Mode on" for C's extra (its address from C's [LOCALPL] "now" line),
    an EX Burst with that extra as the attacker, at the same battle time on every copy; NETSYNC 0."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TAGTEAM_GAUGESET=extra1:8:10000:-1'] + list(a.env_extra))
    press = ';'.join(['C:14:200,8200,200:300:exmode'] + ['C:%.1f:8000:150' % (15.5 + 1.5 * k) for k in range(9)] + ['C:26.5:0:10:burst'])
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--secs', '36', '--press', press, '--slot', str(lock[0]), '--out', out, '--env', env]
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
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:14', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1'] + list(a.env_extra))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '6', '--ffa-teams', '6',
           '--my-team', 'A:0,B:1,C:0,D:1,E:0,F:1', '--on-stage', '4', '--secs', '75', '--round-secs', '900', '--drive-test', 'F', '--drive-delay', '30', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1500)
        v.check(r.returncode == 0, 'the battle ran (rc %d)' % r.returncode)
    except subprocess.TimeoutExpired:
        v.check(False, 'mp_menus timed out')
    lock[1].close()
    logs = {c: log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else [] for c in 'ABCDEF'}
    for c, lines in logs.items():
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC 0 mismatched (%s)' % (c, mm[-1] if mm else 'no NETSYNC line'))
    F = logs['F']
    ci = [i for i, l in enumerate(F) if re.search(r'\[ROTATE\] .*waiting seat \d+ \(player, [^)]+\) comes in$', l)]
    v.check(bool(ci), 'copy F: its waiting player is called in as an extra (%s)' % (F[ci[0]].split('] ', 1)[-1][:80] if ci else 'no [ROTATE] comes in'))
    now = [l for l in F[ci[0]:] if re.search(r'\[LOCALPL\] .*\(extra, char \d+\): this machine\'s local player now', l)] if ci else []
    v.check(bool(now), 'copy F: the mark moves to the called-in extra (%s)' % (now[0].split('] ', 1)[-1][:70] if now else 'none'))
    v.check(any("[HUDLOCAL]" in l and "side 1's" in l for l in F), 'copy F: the HUD\'s own panel is side 1\'s ([HUDLOCAL])')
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
               '--my-team', 'A:0,B:0,C:1', '--cpu-teams', '1', '--secs', '40', '--press', presses, '--slot', str(lock[0]), '--out', o, '--env', env]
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
    (a slot fighter) attacks from 12 to 50 s (forward + Square, every 4th a Triangle) and turns its view with the right stick (debug socket A2, the input the
    mouse camera gives) for 0.7 s every 3 s; the other copies do nothing. Asserts: A's fighter deals HP damage ([HPDMG] slotH > extra on copy A), NETSYNC 0
    mismatched on every copy, no resync patch that did not hold. Found by it (19 Dec): the split at frame 164 (the extras' start) of the user's matches; the host's
    CPU line-up differed (the members' battle snapshot had no picks: the roster sent them only with a limit above 2). PSPRECOMP_TAGTEAM_ROSTERPICKS_OLD=1 fails it (--env)."""
    v = Verdict()
    # the user's case: the victim is C's NEXT member, tagged in after C's first extra was KO'd (KOLIST extra1 on the lock-step frame: the same KO on every copy)
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_NETSYNC_RING=1', 'PSPRECOMP_TAGTEAM_KOLIST=extra1:16', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1',
                    'PSPRECOMP_TAGTEAM_KOLIST_NAT=1', 'PSPRECOMP_TAGTEAM_CALLIN_DELAY=4'] + list(a.env_extra))
    presses = ';'.join('A:%.1f:%s:400' % (12 + 0.8 * k, '1010' if k % 4 == 3 else '8010') for k in range(60))
    rsticks = ';'.join('A:%d:255:128:700' % t for t in range(12, 60, 3))
    logs = {}
    for attempt in range(3):
        lock = mp_slot()
        if not lock:
            v.check(False, 'no free port slot')
            return v.ok, v.lines
        o = os.path.join(out, 'run%d' % attempt)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'teams', '--battle', '--n', '3', '--cpus', '1',
               '--my-team', 'A:0,B:0,C:1', '--cpu-teams', '1', '--tag', '--secs', '70', '--press', presses, '--rstick', rsticks, '--slot', str(lock[0]), '--out', o, '--env', env]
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
    # (rb, mp_extra_ko_rb: rollback on, a mispredicted word every 3rd frame from frame 321 on, so the KO frame 480 is re-simulated: the undo puts the mark back where it was and
    # the re-simulated frame must move it again - it follows the battle state, which the re-simulation replays. The last mark line after the re-simulated KO is the slot fighter's.)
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
    fighters, C..F drive extras (retail made them spectators). Each copy holds the stick up 1.5 s and presses L twice (--drive-test). Asserts on every copy:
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
           '--drive-test', 'A,B,C,D,E,F', '--drive-delay', '40', '--secs', '90', '--slot', str(lock[0]), '--out', out, '--env', env]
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
        # (lock-on, the walk curves round the target as the fighter closes in: later steps read 0.5-0.8 on the fighter's OWN camera too (s10 [XVIEW]); the start of the hold shows the view)
        v.check(len(steps) >= 3 and min(steps[:2]) > 0.9, 'copy %s (%s): the walk starts into the shown screen (first two of %d steps cos > 0.9: %s)' % (side, role, len(steps), ' '.join('%.2f' % c for c in steps)))
        if role == 'extra':
            v.check(any(re.search(r"\[LOCALPL\] .*\(extra, char \d+\): this machine's local player now", l) for l in lines), "copy %s: retail's local-player mark moved to its extra" % side)
            v.check(any('[HUDLOCAL]' in l for l in lines), "copy %s: the HUD's own panel is its extra ([HUDLOCAL])" % side)
            sh = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[XVIEW\] .*\(extra \d+\) .* camslot (-?\d+) .*\| shown slot (\d+) ', l)] if m]
            v.check(bool(sh) and sh[-1][0] >= 4 and sh[-1][1] == sh[-1][0], "copy %s: the game shows its extra's camera slot (camslot / shown: %s)" % (side, (sh[-1] if sh else '-',)))
    return v.ok, v.lines


def check_mp_ffa_pick_race(a, out):
    """#232 phase 1 (15 Dec): two players who pick the same fighter in the same moment both kept it (each Player Select greyed it out only once the
    other's beacon was in; user 15 Dec: in FFA nobody shares a fighter). Rule (tagteam.cpp dissidia_tagteam_ffa_pick_conflicts, no message of its own):
    the lower room member id keeps the fighter, the other copy takes its pick back with an on-screen notice. 3 copies pick the SAME main at the same
    time (mp_menus ffa --n 3 --concurrent --same-main); the harness may stall after that (two players without a main), so its exit code is not checked.
    Asserts: the host (member 0) has no [PICKRACE] line and keeps its main; copies B and C each log [PICKRACE] and end with no main.
    PSPRECOMP_TAGTEAM_PICKRACE_OLD=1 (--env): all three keep it, the check fails."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_FFASHARE_OLD=1'] + list(a.env_extra))   # (18 Dec: FFA players may share a fighter now; the race rule is the 15 Dec one, kept with FFASHARE_OLD)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--concurrent',
           '--same-main', '--secs', '5', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        subprocess.run(cmd, capture_output=True, text=True, timeout=600)
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    for side in 'ABC':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        race = [l for l in lines if '[PICKRACE]' in l]
        mains = [int(m.group(1)) for l in lines for m in [re.search(r'\[FFAROSTER\] my MAIN pick: char (-?\d+)', l)] if m]
        v.note('copy %s: MAIN picks %s, %d race line(s)' % (side, mains, len(race)))
        if side == 'A':
            v.check(not race and bool(mains) and mains[-1] > 0, 'copy A (host): keeps its main (%s), no race line' % (mains[-1] if mains else 'none'))
        else:
            v.check(bool(race), 'copy %s: gave the shared fighter up ([PICKRACE])' % side)
            v.check(bool(mains) and mains[-1] <= 0, 'copy %s: ends with no main (%s)' % (side, mains[-1] if mains else 'none'))
    return v.ok, v.lines


def check_mp_order32(a, out):
    """16 Dec (#232): order entries past 9. A side's order list holds every player's main, tag-in and FIGHTERS picks (Team 3 vs 3 with the host's limit 5:
    15 entries a side), but order_mark marked entries 0-9 only, so entry 10+ never counted as fielded and could come in again. 6 copies, low HP, a long fight:
    asserts an entry past 9 was marked ([ORDER32]), no entry of a side comes in twice, the same entries on every copy, NETSYNC 0.
    PSPRECOMP_TAGTEAM_ORDER32_OLD=1 (--env) fails it (no [ORDER32] line; entries past 9 repeat)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1', 'PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1', 'PSPRECOMP_TAGTEAM_TEST_FPP=5', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10', 'PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1'] + list(a.env_extra))
    sides = 'ABCDEF'
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'team3', '--battle', '--n', '6',
           '--my-team', ','.join('%s:%d' % (c, i & 1) for i, c in enumerate(sides)), '--tag', '--extra', '3', '--extra-ev', '--secs', '420', '--fight', '--slot', str(lock[0]), '--out', out, '--env', env]
    try:
        subprocess.run(cmd, capture_output=True, text=True, timeout=2400)
    except subprocess.TimeoutExpired:
        pass
    lock[1].close()
    L = {c: (log_lines(os.path.join(out, 'run_%s.log' % c)) if os.path.exists(os.path.join(out, 'run_%s.log' % c)) else []) for c in sides}
    ent = {c: [m.group(1, 2) for m in (re.search(r'side (\d+): order entry (\d+) \(char \d+, player \d+\) comes in; fielded mask', l) for l in L[c]) if m] for c in sides}
    v.note('copy A: entries in %s' % ent['A'])
    v.check(any('[ORDER32]' in l for l in L['A']), 'copy A: an order entry past 9 was marked fielded ([ORDER32])')
    v.check(len(ent['A']) == len(set(ent['A'])), 'copy A: no order entry comes in twice (%s)' % ent['A'])
    v.check(bool(ent['A']) and all(ent[c] == ent['A'] for c in sides), 'every copy brings in the same order entries (%d on A)' % len(ent['A']))
    for c in sides:
        nm = [re.search(r'NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l) for l in L[c]]; nm = [m for m in nm if m]
        v.check(bool(nm) and int(nm[-1].group(2)) == 0 and int(nm[-1].group(1)) > 300, 'copy %s: NETSYNC mismatched %s' % (c, nm[-1].group(2) if nm else 'no count'))
    return v.ok, v.lines


def check_mp_xpick_race(a, out):
    """16 Dec (#232 FIGHTERS): the pick race for picks 3-5. Team 2 vs 2 with the host's FIGHTERS at 3 (PSPRECOMP_TAGTEAM_TEST_FPP=3): every copy picks
    its own main and tag-in, then all four pick the SAME 3RD fighter at the same moment (mp_menus --extra 1 --same-extra). Rule as for main and tag-in
    (dissidia_tagteam_ffa_pick_conflicts): the lower member id keeps it, the others take their 3RD back. Asserts: the host keeps its 3RD with no race
    line, at least one member gives it up ([PICKRACE] ... my 3RD pick goes back), and no two copies end with the same 3RD.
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
        subprocess.run(cmd, capture_output=True, text=True, timeout=900)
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
    held = [c for c in last.values() if c and c > 0]
    v.check(len(held) == len(set(held)), 'no two copies hold the same 3RD (%s)' % last)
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
    """Online free-for-all, two copies, two CPU fills (mp_menus.py --mode ffa --cpus 2, the real players screen flow): the CPU fills' extras must deal and take HP damage
    ([HPDMG] extra > extra on both copies), no [HPWHIFF] on an extra ("HP damage step with no registered hit") and NETSYNC 0 mismatches. 7 Dec bug: the hit table (8 entries, one per
    attacker actor, never freed) was full of the attackers of earlier battles of the app run, so a new attacker's hits were never recorded and its damage steps were whiffs.
    PSPRECOMP_TAGTEAM_TEST_HITTAB=8 puts 8 stale attackers in the table before the first hit, so this one fight shows it; with PSPRECOMP_TAGTEAM_HITTAB_OLD=1 (--env) the check fails.
    The same run also checks the host's Battle Lobby of the online Free-for-all (see the end): FFAASSISTROW_OLD=1 / FFAASSIST_OLD=1 / LOBBYCPUROWS_OLD=1 / FFAMENU_OLD=1 make it fail."""
    import fcntl
    v = Verdict()
    os.makedirs(out, exist_ok=True)
    lock = None
    for n in range(20, 44):   # a port slot of tools/mp_menus.py / mp_fast.py (debug ports 9760 + 8N), claimed by a flock so parallel checks do not share one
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
    for side in 'AB':   # 10 Dec: Opponent Info of the online Free-for-all lists the CPU fighters too (they had "no record yet"); PSPRECOMP_OPPINFO_CPUREC_OFF=1 fails it
        L = log_lines(os.path.join(out, 'run_%s.log' % side)) if os.path.exists(os.path.join(out, 'run_%s.log' % side)) else []
        pg = [int(m.group(1)) for l in L for m in [re.search(r'\[OPPINFO\] page \w+: (\d+) opponent', l)] if m]
        nr = [l for l in L if l.startswith('[OPPINFO]') and 'no record yet' in l]
        v.check(pg and pg[-1] >= 3 and not nr, 'copy %s: Opponent Info lists every opponent incl. the CPU teams (%s opponents, %d without a record)' % (side, pg[-1] if pg else 'no page', len(nr)))
    v.check(r.returncode == 0, 'the two-copy free-for-all with 2 CPU fills reached the fight (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + r.stderr[-300:].replace('\n', ' | ')))
    for side in 'AB':
        path = os.path.join(out, 'run_%s.log' % side)
        lines = log_lines(path) if os.path.exists(path) else []
        dmg = [l for l in lines if l.startswith('[HPDMG]')]
        ee = [l for l in dmg if re.search(r'\] t=[\d.]+s extra[PE] .* > extra[PE]\b', l)]
        wh = [l for l in lines if l.startswith('[HPWHIFF]') and ' extra' in l[:40]]
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.note('copy %s: %d HPDMG lines, %d extra > extra, %d extra HPWHIFF' % (side, len(dmg), len(ee), len(wh)))
        v.check(len(ee) > 0, 'copy %s: the CPU fills\' extras hurt each other ([HPDMG] extra > extra)' % side)
        v.check(not wh, 'copy %s: no [HPWHIFF] on an extra (%d)%s' % (side, len(wh), ': ' + wh[0][:160] if wh else ''))
        v.check(mm and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    # the same run, the host's Battle Lobby of the online Free-for-all (7 Dec): no ASSIST row (FFAASSISTROW_OLD=1: the row), assist always on (FFAASSIST_OLD=1: the lobby's own value, default off here),
    # no CPU FILL / CPU STRENGTH rows (the players screen has the CPU teams)
    A = log_lines(os.path.join(out, 'run_A.log'))
    rows = [l for l in A if l.startswith('[TTLOBBYROWS]') and ' sp 0 ' in l and ' mode 3 ' in l]
    last = rows[-1].split(': ', 1)[1] if rows else ''
    v.note('FFA lobby rows: ' + (last or 'none'))
    v.check(bool(rows) and 'ASSIST' not in last.split(','), 'the online Free-for-all lobby has no Assist row')
    v.check(bool(rows) and 'CPU FILL' not in last and 'CPU STRENGTH' not in last, 'the online Free-for-all lobby has no CPU FILL / CPU STRENGTH rows')
    hl = [l for l in A if l.startswith('[LOBBY] host: mode 3')]
    v.check(bool(hl) and ' assist on' in hl[-1], 'the online Free-for-all lobby\'s assist is always on (%s)' % (hl[-1][:120] if hl else 'no [LOBBY] host line'))
    return v.ok, v.lines


# 7 Dec: the retail Group Battle tally ("Tournament", 1st..5th rows) showed "Lv" with no icon / name on every row of the devices' builds. Cause: the generated code of ~/dissidia/work_tsgen4
# (a Nov 20 generator run) lacked these functions, which the Dec 4 generator finds; the runtime built fine with PSPRECOMP_ALLOW_STALE. (overlay dir name, function)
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
    for n in range(44, 60):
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
    mine = set()
    for f in ('build.ninja', 'CMakeFiles/psprecomp_runtime.dir/flags.make'):
        try:
            mine |= set(re.findall(r'PSPRECOMP_GEN_FP=\\?"([0-9a-f]*)', open(os.path.join(build, f), errors='replace').read()))
        except OSError:
            pass
    v.check(sorted(mine) == [full[0]] or (old == 'ON' and mine), 'the work build itself has that fingerprint (%s)' % (','.join(sorted(mine)) or 'none'))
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
    for n in range(20, 44):
        f = open('/tmp/mp_menus_slot_%d.lock' % n, 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            f.close(); continue
        if slot_ports_free(n): return n, f
        print('slot %d: its ports are in use by copies outside this run (another session?): skipped' % n, flush=True)
        f.close()
    return None


def slot_ports_free(n):
    """16 Dec: the flock only keeps out runs that share this /tmp; another session's copies on the same slot's ports joined our rooms (reg232d). True when the
    slot's UDP ports (mp_menus / mp_fast: 49600 + 64n + 8k, span 4) and debug ports (9760 + 8n + k) can all be bound."""
    import socket
    for kind, ports in ((socket.SOCK_DGRAM, [49600 + 64 * n + q for q in range(64)]), (socket.SOCK_STREAM, [9760 + 8 * n + k for k in range(8)])):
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
    frame 300, slowed watcher, tools/mp_fast.py --mode plain --n 3 --forfeit-stall) but plain lockstep. Passes when mp_fast exits 0 (`no early quit (it played the fight out)`), neither
    fighter log has `battle ends at frame`, and the leader logged `[NETLINK] fight over:` with every watcher having the last frames. PSPRECOMP_ROLLBACK_FLUSH_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = ['PSPRECOMP_NET_LINK_LOG=1', 'PSPRECOMP_NETLINK_TEST_KO=300', 'PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS=60'] + list(a.env_extra)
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
    # (12 Dec, issue #223: hold passes are recorded as gameplay passes by default now, so the barrier path this checks runs only with PSPRECOMP_ROLLBACK_HOLD_LOGIC_OLD=1)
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
        after = [l for l in ls[hold[-1]:]] if hold else []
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
        after = ls[hold[-1]:] if hold else []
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
        # (14 Dec, #234) a frame re-simulated with changed pads (a real late word from the peer, not a forced rollback) may differ from its first pass:
        # the input was different. Only frames whose re-simulation had the same pads are compared.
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
    v.check(bool(m) and m.group(1) == 'PASS', 'the suite run passes (%s)' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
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
    v.check(bool(m) and m.group(1) == 'PASS', 'the suite run passes (%s)' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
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
    v.check(bool(m) and m.group(1) == 'PASS', 'the suite run passes (%s)' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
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
    makes it fail (the intro lead of the RP6 case, TS_PINTRIP_OLD / DELAY_LEAD_OLD: mp_rb_ts_start)."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    env = dict(os.environ, RBQA_WORK=os.path.abspath(a.work), RBQA_SLOT0=str(lock[0]), RBQA_ENV=';'.join(list(a.env_extra)))
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rollback_suite.py'), 'run', '--only', 'net_ts_lead', '--repeats', '1', '--jobs', '1', '--out', out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    lock[1].close()
    txt = r.stdout + r.stderr
    m = re.search(r'\[suite\] (PASS|FAIL|ERROR)\s+net_ts_lead r0 (\[.*?\])', txt)
    v.check(bool(m) and m.group(1) == 'PASS', 'the suite run passes (%s)' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
    try:
        la = open(os.path.join(out, 'net_ts_lead_r0', 'run_A.log'), errors='replace').read()
        lb = open(os.path.join(out, 'net_ts_lead_r0', 'run_B.log'), errors='replace').read()
    except OSError:
        la = lb = ''
    v.check('test: a 240 ms hitch at frame 300' in lb, 'B hitched at frame 300')
    slow = [int(f) for f in re.findall(r'\[NETLINK\] frame (\d+): time sync: this copy runs [\d.]+ frames ahead', la)]
    even = [int(f) for f in re.findall(r'\[NETLINK\] frame (\d+): time sync: even', la)]
    s0 = next((f for f in slow if f >= 300), None)
    e0 = next((f for f in even if s0 is not None and f >= s0), None)
    v.check(s0 is not None and s0 <= 390, 'A slows down within 90 frames of the hitch (first at %s)' % s0)
    v.check(e0 is not None and e0 <= 700, 'A is even again within 400 frames (at %s)' % e0)
    ups = [(int(f), int(d)) for f, d in re.findall(r'\[NETLINK\] frame (\d+): input delay \d+ -> (\d+)', lb) if int(f) >= 300 and int(d) > 0]
    v.check(not ups, 'B adds no input delay for running behind (%s)' % ups[:3])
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
    v.check(bool(m) and m.group(1) == 'PASS', 'the suite run passes (%s)' % (m.group(1) + ' ' + m.group(2) if m else 'no result: ' + txt[-200:].replace('\n', ' | ')))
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
           '--slow', 'a', '--kolist', 'none', '--secs', '40', '--walk', a.walk, '--env', ' '.join(env)]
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
    both CPUs fall, B's slot fighter falls, the first CPU's tag-in falls, while the second CPU's tag-in is still due.
    Passes when mp_diverge exits 0 and on both copies every CALLIN queued line is followed by its spawn ([TAGTEAM] spawn side) before [TEAMS] decided, NETSYNC 0 mismatched.
    PSPRECOMP_TAGTEAM_FFA_LATEPEND_OLD=1 (--env) makes it fail (bug 2); PSPRECOMP_TAGTEAM_FFAKEEP_PEND_OLD=1 too (bug 1)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--kolist', 'extra0:22,extra1:34,slot1:40,extra0:46', '--secs', '110', '--walk', a.walk, '--env', ' '.join(env)]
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
    rollback on, SIMLAG 60,10,0), KOLIST slot0:20,slot0:32 with KOLIST_HP1 (the second leaves HP 1:
    the next real hit ends the match, through the retail chain), PSPRECOMP_TTRB_MISPREDICT=1 + MISPREDICT_KO=1 + MISPREDICT_DEPTH=4:
    every guessable frame with a slot fighter at HP 0 is played with a wrong word and re-simulated 4 frames later. Passes when mp_diverge passes (results
    agree), NETSYNC has 0 mismatches and no frame was guessed between the KO and the end of the rollback engine, on both copies. PSPRECOMP_TTRB_FINISH_PH4_OLD=1 (--env) makes it fail (the phase-4 frames are guessed, never repaired)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_NET_SIMLAG=60,10,0', 'PSPRECOMP_TTRB_MISPREDICT=1',
           'PSPRECOMP_TTRB_MISPREDICT_KO=1', 'PSPRECOMP_TTRB_MISPREDICT_DEPTH=4', 'PSPRECOMP_TAGTEAM_KOLIST_HP1=1'] + list(a.env_extra)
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


def check_mp_rb_loadresim_tt(a, out):
    """13 Dec (ffa17 r3: battle_clock split at frame 11167, one copy 5 clock steps behind): a rollback taken in the game's loading loop (a mask-2 pass after a
    'not delivered' answer) re-simulated with the loop's pause filter and 'frames flow' byte still in place, so the re-simulated passes stepped nothing. The 1v1
    pad link had the fix (rollback.cpp net_go_flag / scene_filter_play); the tag / FFA provider was left out. Two copies (mp_diverge.py ffa lan, rollback on,
    no KO list, 70 s), copy B stalls 4 s at lock-step frame 600 (test aid PSPRECOMP_TTRB_TEST_STALL, B only): A runs out of guesses, waits in its loading loop
    and takes the correction there. Passes when A logged a delivery outside a root pass and the fix's restore line, no re-simulation stepped nothing, mp_diverge
    passes and NETSYNC has 0 mismatches on both copies. PSPRECOMP_ROLLBACK_LOADRESIM_TT_OLD=1 (--env) makes it fail (A's re-simulation steps nothing:
    RESIM STEPPED NOTHING, battle_clock apart)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '70', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_TTRB_TEST_STALL=600:4000']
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


def check_mp_rb_loadresim_l30(a, out):
    """13 Dec (RP6 vs Pixel FFA F9: the Pixel, 30 Hz logic at 240 fps, "RESIM STEPPED NOTHING: frames 505..512", then 40+ resyncs and heavy lag): a rollback taken
    in the loading loop on a drawn-only displayed frame re-simulated every pass as drawn-only (the scene-list hook turned the playing filter (1, 1) into (4, 4); its
    30 Hz gate had no re-simulation exemption, unlike the global step / slow-motion / UI gates). mp_rb_loadresim_tt stalls B, so the 30 fps copy A waits, where
    30 Hz logic is off. Here A (120 fps) stalls 4 s at lock-step frame 600 (PSPRECOMP_TTRB_TEST_STALL, A only), B runs at 240 fps (30 Hz logic; a tag battle with
    a 30 fps player runs everyone at 30, so A must be above 30 too) and takes its loading-loop
    rollbacks on drawn-only frames only (test aid PSPRECOMP_ROLLBACK_TEST_M2_DRAWN=1, B only). Passes when B took such a rollback, no re-simulation stepped
    nothing and NETSYNC has 0 mismatches on both copies. PSPRECOMP_L30_RESIM_DRAWN_OLD=1 (--env) makes it fail (RESIM STEPPED NOTHING on B)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1', 'PSPRECOMP_CLOUD=0'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'ffa', '--net', 'lan',
           '--slow', 'none', '--kolist', 'none', '--secs', '70', '--walk', a.walk, '--fps-a', '120', '--fps-b', '240', '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TTRB_TEST_STALL=600:4000',
           '--env-b', 'PSPRECOMP_ROLLBACK_TEST_M2_DRAWN=1']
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
        n = sum(1 for l in lines if l.startswith('[TTWAIT]'))
        v.check(n > 0, 'copy %s: %d [TTWAIT] lines' % (side, n))
        v.check(ev < 4000, 'copy %s: %.0f ms held for tag events (< 4000)' % (side, ev))
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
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
           '--slow', 'none', '--kolist', 'none', '--secs', '60', '--walk', a.walk, '--env', ' '.join(env), '--env-b', 'PSPRECOMP_ROLLBACK_RESYNC_AT=700 PSPRECOMP_ROLLBACK_TEST_NOLEARN=1']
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


def check_mp_rb_intro_replay(a, out):
    """11 Dec (ffa_rb_100 after the KO-mark fix, split at frame 1343: fighter0 +0x10D8 0 vs 2.0f): a called-in fighter's intro line (intro_load / intro_play /
    intro_free, host-side work on the sound objects at timers the rollback host state keeps) was replayed by a re-simulation that crossed its frame ("intro line
    length 0.00 s", played twice) and the copies came out apart. The frames around those timers are now delivered strictly (every earlier word real, no
    re-simulation pending). Two copies (tools/mp_diverge.py ffa lan, rollback on), KOLIST extra0:22 (a CPU tag-in comes with its intro line), 60 s,
    PSPRECOMP_TTRB_MISPREDICT=1 + PSPRECOMP_TTRB_MISPREDICT_INTRO=1: every frame in the intro window that is not delivered strictly is played with a wrong word
    and re-simulated. Passes when on both copies an intro line played, none played in a re-simulated pass, the strict window was logged ([TTLOCK] ... an intro
    line is due), and NETSYNC has 0 mismatches. PSPRECOMP_TTRB_INTRO_STRICT_OLD=1 (--env) makes it fail: with the rollback taken 4 frames late (MISPREDICT_DEPTH=4) a call-in's
    line plays again in the re-simulation ('intro line length 0.00 s', 'playing (in a re-simulated pass)'), as in the 11 Dec frame-1343 split."""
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
        v.check(any('an intro line is due' in l for l in lines), 'copy %s: the intro window was delivered strictly ([TTLOCK] ... an intro line is due)' % side)
        mm = [int(m.group(1)) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared \d+, mismatched (\d+)', l)] if m]
        v.check(bool(mm) and mm[-1] == 0, 'copy %s: NETSYNC mismatched %s' % (side, mm[-1] if mm else 'no count'))
    return v.ok, v.lines


def check_mp_rb_floorq_miss(a, out):
    """11 Dec (rollback QA, 2v2 internet, split fighter0.block300 at frames 751-755 while slot 0 was rebuilt): a fighter's ground step FUN_0883B470 asks the floor
    query FUN_088976E4 with a fresh 0x30-byte struct on its stack and copies its floor attributes to actor +0x3C4..+0x3C7. On a miss (no floor: the rebuilt
    fighter stands at (0,0,0) until the rebuild finishes) the query leaves the struct untouched, so each machine stored its own stack leftovers. Now the
    struct is cleared before those calls (framerate.cpp floorq_hook). Two copies (tools/mp_diverge.py team2 lan, rollback, no KOs, 30 s): every ground-step
    query of lock-step frames 600..603 misses on both copies (PSPRECOMP_TEST_FLOORQ_MISS=600) and copy A has other stack leftovers there
    (PSPRECOMP_TEST_FLOORQ_JUNK=CF1F00CC, --env-a). Passes when mp_diverge exits 0 and both copies checked past frame 610 with 0 NETSYNC mismatches.
    PSPRECOMP_FLOORQ_CLEAR_OLD=1 (--env) makes it fail (fighter0.block300 differs from frame 601: +0x3C4 CC1F00CC vs B's leftovers)."""
    v = Verdict()
    env = ['PSPRECOMP_ROLLBACK=1', 'PSPRECOMP_TTROLLBACK=1', 'PSPRECOMP_CLOUD=0', 'PSPRECOMP_TEST_FLOORQ_MISS=600'] + list(a.env_extra)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_diverge.py'), '--work', os.path.abspath(a.work), '--out', out, '--mode', 'team2', '--net', 'lan',
           '--slow', 'a', '--kolist', 'none', '--secs', '30', '--walk', a.walk, '--env', ' '.join(env), '--env-a', 'PSPRECOMP_TEST_FLOORQ_JUNK=CF1F00CC']
    r = subprocess.run(cmd, capture_output=True, text=True)
    v.check(r.returncode == 0, 'mp_diverge: no desync (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    for side in 'AB':
        lines = log_lines(os.path.join(out, 'run_%s.log' % side))
        cm = [(int(m.group(1)), int(m.group(2))) for l in lines for m in [re.search(r'\[NETSYNC\] so far: frames compared (\d+), mismatched (\d+)', l)] if m]
        v.check(bool(cm) and cm[-1][0] > 610 and cm[-1][1] == 0, 'copy %s: NETSYNC compared %s, mismatched %s (past the forced misses at 600..603)' % (side, cm[-1][0] if cm else '-', cm[-1][1] if cm else '-'))
    return v.ok, v.lines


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


def check_mp_ffa_stage_row(a, out):
    """14 Dec: online FFA, 3 copies, C (a member of the host's party) picks first and A / C pick the same two characters (party column 30 31 31 30 of C, A, C, A).
    stage_index took the first row with the stage character (A's row 4 for C's fielded row 1): the roster named A the owner of slot 0, so the slot driver
    ([TTDRV], plan step 1), the slot fighter's FFA seat ([TEAMS]) and the slot's own tag-ins went to A. Passes when the battle starts on every copy, no copy
    logs a driver disagreement (`[TTDRV] ... is driven by`), and every copy's slot 0 driver is C. PSPRECOMP_TAGTEAM_STAGEROW_OLD=1 (--env) makes it fail."""
    v = Verdict()
    lock = mp_slot()
    if not lock:
        v.check(False, 'no free port slot')
        return v.ok, v.lines
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', 'ffa', '--battle', '--n', '3', '--tag',
           '--main-rights', '0,3,1', '--tag-rights', '1,2,0', '--pick-order', '2,0,1', '--secs', '30', '--slot', str(lock[0]), '--out', out,
           '--env', ' '.join(['PSPRECOMP_TAGTEAM_FFAROW_OLD=1', 'PSPRECOMP_TAGTEAM_OWNPICK_OLD=1'] + a.env_extra)]   # (15 Dec: A and C sharing a fighter only exists on retail's online Player Select; the FFA default (own pick) greys it out)   # (#231 step 2a: the planned rows put the first seat on row 0, so the stage character is always on its first row; the old layout keeps stage_index under test)
    r = subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    v.check(r.returncode == 0, 'mp_menus exit 0 (rc %d)%s' % (r.returncode, '' if r.returncode == 0 else ': ' + (r.stdout + r.stderr)[-300:].replace('\n', ' | ')))
    cmac = None
    for l in log_lines(os.path.join(out, 'run_A.log')):
        m = re.search(r'\[ADHOC\] peer (\S+) \("C"\)', l)
        if m: cmac = m.group(1); break
    v.check(cmac is not None, "copy C's MAC found (%s)" % cmac)
    for side in 'ABC':
        ls = log_lines(os.path.join(out, 'run_%s.log' % side))
        dis = [l for l in ls if '[TTDRV]' in l and 'is driven by' in l]
        fd = [re.search(r'\] battle \d+: slot drivers (\S+) (\S+)', l) for l in ls]; fd = [m.groups() for m in fd if m]
        v.check(not dis, 'copy %s: the roster and the session agree on the slot drivers%s' % (side, '' if not dis else ' (' + dis[0].strip()[:160] + ')'))
        v.check(bool(fd) and cmac is not None and fd[0][0] == cmac, 'copy %s: slot 0 is driven by C (%s)' % (side, fd[0][0] if fd else 'no drivers line'))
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
           '--same-main', '--battle', '--secs', '25', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(['PSPRECOMP_CLOUD=0', 'PSPRECOMP_TAGTEAM_LOG=1'] + list(a.env_extra)), '--env-c', 'MP_SAVE=' + sc]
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
    st = {c: sorted(set(m.group(1) + ':' + m.group(2) for m in (re.search(r'\[TAGTEAM\] stats (\w+): \+10A8 \d+ (\d+ \d+)', l) for l in L[c]) if m)) for c in 'ABC'}
    v.check(bool(st['A']) and st['A'] == st['B'] == st['C'], 'the extras have the same base BRV / max HP on every copy (A %s | B %s | C %s)' % (' '.join(st['A']), ' '.join(st['B']), ' '.join(st['C'])))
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
    # 17 Dec (desktop: the first Battle Lobby showed no rows): its rows' text is drawn (dark pixels in the rows area of the shot: 2669 when drawn, 0 with
    # PSPRECOMP_TAGTEAM_LOBBYTITLE_OLD=1: two titles a frame restarted the entry fade every frame)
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
    # (16 Dec, MENULATE: the hand / glow are drawn last and animate every frame, so a second may rasterise every frame, but only their boxes)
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
           '--main-rights', '0,3,1', '--tag-rights', '0,2,0', '--secs', '10', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)]
    subprocess.run(cmd, capture_output=True, text=True)
    lock[1].close()
    own = {}; la = log_lines(os.path.join(out, 'run_A.log'))
    for l in la:
        m = re.search(r"\[TTCPU\] row (\d+) \(char (\d+)\) is this player's own", l)
        if m: own[int(m.group(1))] = int(m.group(2))
    # 16 Dec: the own Player Select opens on the row's previous fighter (A's main), which is greyed, so the tag-in may stay unpicked: the rule is the grey-out itself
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
    extra = ['--main-rights', '0,3,1', '--tag-rights', '4,2,1', '--pick-order', '2,0,1'] if mode == 'ffa' else []   # (16 Dec: the FFA greys every taken fighter (15 Dec rule); the tag-in cursor starts on the copy's main: C +1, A +4, B +2 land on free ones)
    if mode == 'ffa':
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_menus.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--battle', '--n', '3', '--tag',
               '--secs', '40', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)] + extra
    else:   # (mp_menus' team2 seats 2 copies only)
        cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp_fast.py'), '--work', os.path.abspath(a.work), '--mode', mode, '--n', '3',
               '--secs', '40', '--slot', str(lock[0]), '--out', out, '--env', ' '.join(a.env_extra)]
    os.makedirs(out, exist_ok=True)
    p = subprocess.Popen(cmd, stdout=open(os.path.join(out, 'mp_menus.out'), 'w'), stderr=subprocess.STDOUT)
    logs = {c: os.path.join(out, 'run_%s.log' % c) for c in 'ABC'}
    def text(c):
        try: return open(logs[c], errors='replace').read()
        except OSError: return ''
    t0 = time.time(); drv = None; actor = None
    while time.time() - t0 < 420 and p.poll() is None and drv is None:
        for k, c in enumerate('ABC'):
            m = re.search(r'\[TTLOCK\] view: chase camera on the extra this machine drives, ([0-9A-F]{8})', text(c)) or \
                re.search(r'\[LOCALPL\] t=[\d.]+s ([0-9A-F]{8}) \(extra, char \d+\): this machine\'s local player now', text(c))   # (18 Dec: the chase camera is LOCALPL_OLD only)
            if m: drv, actor = k, m.group(1); break
        time.sleep(1)
    v.check(drv is not None, 'a copy drives an extra (%s, %s)' % ('ABC'[drv] if drv is not None else None, actor))
    if drv is not None:
        time.sleep(12)   # the intro
        for i in range(5):
            try:
                sk = socket.create_connection(('127.0.0.1', 9760 + 8 * lock[0] + drv), 3); sk.sendall(b'B 100 120\n'); sk.recv(64); sk.close()
            except OSError as e: v.check(False, 'L press %d: %s' % (i, e))
            time.sleep(2.5)
    p.wait(); lock[1].close()
    if actor:
        for c in 'ABC':
            ls = log_lines(logs[c])
            ch = set()
            for l in ls:
                m = re.search(r'\[LOCKCHG\] t=([0-9.]+)s \S+ %s: lock ([0-9A-F]{8})->([0-9A-F]{8})' % actor, l)
                if m and m.group(2) != m.group(3): ch.add(round(float(m.group(1)) / 2.5))   # one per press (rollback re-runs log a change again)
            bad = [l for l in ls if re.search(r'\[NETSYNC\].*mismatched [1-9]', l)]
            v.check(len(ch) >= 4, 'copy %s: the extra %s changed its lock on %d press(es)' % (c, actor, len(ch)))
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


def check_mp_ffa_onlook(a, out):
    """14 Dec [ONLOOK] (user, online FFA: "kain's skin is not the one I picked"): online every fighter other than retail's two slot fighters (the extras, the tag-ins)
    wore the default outfit; the pick lives in the player's own save, which the other copies cannot see. Each player now sends his own rows' outfits (beacon
    byte 39, roster byte 54) and an extra wears its driver's. 3 copies via mp_menus ffa --tag, every copy's save wears outfit 3 (PSPRECOMP_TAGTEAM_TEST_SAVELOOK=3).
    Passes when every copy decides outfit 3 for the extra (`[LOOKPLAN] ... (asked 3)`) and no copy logs a mismatch. PSPRECOMP_TAGTEAM_ONLOOK_OLD=1 (--env) makes it fail."""
    # (15 Dec, #232: the tag-ins are the default picks (third row, one per copy); the old fixed cursors landed on a fighter another player had as his main,
    # which the FFA Player Select now greys out (user 15 Dec: nobody shares a fighter in FFA), so the pick could not be made)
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
        asked = [re.search(r'\(asked (\d+)\)', l).group(1) for l in ls if '[LOOKPLAN]' in l and 'asked' in l]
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
        for m in re.finditer(r'S?P?R?\d+/([^/|\s]+)/L(\d+)/j\d+/pl', lu[-1]):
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
        cards = [(side if m.group(1) == 'You' else m.group(1), int(m.group(2))) for m in re.finditer(r'\d+/([^/|\s]+)/L(\d+)/j\d+/pl', lu[-1])]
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
        if preset:   # 16 Dec: Team 2 vs 2 is the Teams mode with a preset (lobby mode 3, the FFA engine with teams), so the stale FFA must give way to the preset's two teams of two
            if side == 'A':
                v.check(any('[ONLINEMS] chosen: mode 3 size 4 (Team 2 vs 2)' in l for l in lines) and any('[LOBBY] Teams preset: Team 2 vs 2' in l for l in lines), "the host's lobby is the Team 2 vs 2 preset, not the stale Free-for-all")
            lay = [m.group(1) for l in lines for m in [re.search(r'\[TEAMS\] 4 players, 2 teams: ([\d,]+)', l)] if m]
            v.check(bool(lay) and lay[0].split(',').count('0') == 2 and lay[0].split(',').count('1') == 2, 'copy %s: the battle builds two teams of two (%s)' % (side, lay[0] if lay else 'none'))
            if lay:
                if first is None: first = lay[0]
                else: v.check(lay[0] == first, 'copy %s: the same layout as copy A' % side)
            ko = [l for l in lines if 'KO order shown:' in l]   # (16 Dec, device test: the CPU seats' tag-ins are on the reserve rows too; TAGTEAM_RESALL_OLD=1 fails it)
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
    env = ['PSPRECOMP_TAGTEAM_TEST_FFAJOBS=3,0;14,0;16,16;16,16', 'PSPRECOMP_TAGTEAM_TEST_FFACFG=31,0;24,0;9,0'] + a.env_extra
    lines = log_lines(fast_wait([fast_run(a, os.path.join(out, 'run'), 'ffa4', env, 14, player='kain')])[0])
    rec = [l for l in lines if l.startswith('[FFAJOB] team record')]
    v.note(' | '.join(rec[:4]) if rec else 'no [FFAJOB] team record line')
    v.check(any('job 3' in l for l in rec), "the human's chosen job (Thief) is in his team record")
    # 10 Dec: the job bonuses now come from retail's own job path (qol-jobs, #197): the record carries the job, retail applies it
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


def run_check(a, name, out):
    """Run one named check in this process; (ok, lines)."""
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
    if name == 'sp_field_camera':   # baseline (11 Dec): the Story 000 overworld (tools/field_cam_test.py): no battle free hold on the field (the camera "came off" the walker), the right stick turns the camera there
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'field_cam_test.py'), '--work', os.path.abspath(a.work), '--out', out] + [x for kv in a.env_extra for x in ('--env', kv)], capture_output=True, text=True)
        return r.returncode == 0, (r.stdout + r.stderr[-1500:]).splitlines()
    if name == 'sp_ffa_forfeit_held':   # baseline (9 Dec, [FFAFORFEIT]): pause > Forfeit while a fallen CPU slot fighter waits for his tag-in must end the Free-for-all (was: hang, battle clock frozen)
        r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ffa_banter_test.py'), '--work', os.path.abspath(a.work), '--out', out,
                            '--env', 'PSPRECOMP_TAGTEAM_KOLIST=cpu:15', '--env', 'PSPRECOMP_TAGTEAM_KOLIST_NAT=1'] + [x for kv in a.env_extra for x in ('--env', kv)], capture_output=True, text=True)
        lines = (r.stdout + r.stderr[-1500:]).splitlines()
        if r.returncode == 2:
            lines.insert(0, 'FAIL  pause > Forfeit with a parked slot KO: the first Free-for-all never ended (PSPRECOMP_TAGTEAM_FFAFORFEIT_OLD=1 does this)')
        return r.returncode == 0, lines
    if name == 'sp_3v3_extras':
        return check_3v3_extras(a, out)
    ext = {'sp_excore_ring': check_sp_excore_ring, 'sp_excore_light': check_sp_excore_light, 'sp_job_bonus': check_sp_job_bonus, 'sp_job_slot': check_sp_job_slot, 'mp_jobs_online': check_mp_jobs_online, 'mp_cpu_jobs12': check_mp_cpu_jobs12, 'mp_cpu_pool': check_mp_cpu_pool, 'mp_cpu_jobs_mixed': check_mp_cpu_jobs_mixed, 'sp_trap_after_finish': check_trap_after_finish, 'sp_ffa_dupteam': check_ffa_dupteam, 'sp_group_regress': check_sp_group_regress, 'mp_team_lobby': check_mp_team_lobby, 'mp_view_settings': check_mp_view_settings, 'mp_analog_walk': check_mp_analog_walk, 'mp_ko_decided': check_mp_ko_decided, 'build_fresh': check_build_fresh, 'build_gen_fp': check_build_gen_fp, 'mp_ffa_cpu_damage': check_mp_ffa_cpu_damage, 'mp_ffa_group_picks': check_mp_ffa_group_picks, 'mp_ffa_concurrent_picks': check_mp_ffa_concurrent_picks, 'mp_ffa3_cards': check_mp_ffa3_cards, 'mp_ffa_ownitem': check_mp_ffa_ownitem, 'mp_ffa_mirror': check_mp_ffa_mirror, 'mp_ffa_tagmenu': check_mp_ffa_tagmenu, 'mp_ffa_own_tagin': check_mp_ffa_own_tagin, 'mp_own_start': check_mp_own_start, 'mp_own_records': check_mp_own_records, 'mp_ffa_own_session': check_mp_ffa_own_session, 'mp_ffa_own_pick': check_mp_ffa_own_pick, 'mp_ffa_pick_race': check_mp_ffa_pick_race, 'mp_extra_driver': check_mp_extra_driver, 'mp_six_fighters': check_mp_six_fighters, 'mp_extra_ko': check_mp_extra_ko, 'mp_rotate_callin': check_mp_rotate_callin, 'mp_extra_assist': check_mp_extra_assist, 'mp_extra_summon': check_mp_extra_summon, 'mp_extra_exburst': check_mp_extra_exburst, 'mp_teams_lockcycle': check_mp_teams_lockcycle, 'mp_teams_rstick_hit': check_mp_teams_rstick_hit, 'sp_paradigm_label': check_sp_paradigm_label, 'mp_extra_ko_rb': check_mp_extra_ko_rb, 'mp_ffa6_teams': check_mp_ffa6_teams, 'mp_teams_mode': check_mp_teams_mode, 'mp_teams_result': check_mp_teams_result, 'mp_rotate_teams': check_mp_rotate_teams, 'mp_rotate_humans': check_mp_rotate_humans, 'mp_tag_menu': check_mp_tag_menu, 'mp_tag_menu_players': check_mp_tag_menu_players, 'mp_tag_menu_all': check_mp_tag_menu_all, 'mp_tag_keeplock': check_mp_tag_keeplock, 'mp_tag_back': check_mp_tag_back, 'mp_team1v1': check_mp_team1v1, 'mp_team1v1_xrec': check_mp_team1v1_xrec, 'mp_team1v1_xrec_saves': check_mp_team1v1_xrec_saves, 'mp_team1v1_xrec_rp6': check_mp_team1v1_xrec_rp6, 'mp_team1v1_xrec_tagmenu': check_mp_team1v1_xrec_tagmenu, 'mp_team1v1_readylag': check_mp_team1v1_readylag, 'mp_team1v1_teamlock': check_mp_team1v1_teamlock, 'sp_team1v1': check_sp_team1v1, 'sp_modesel_last': check_sp_modesel_last, 'mp_tag_rules': check_mp_tag_rules, 'mp_tag_neutral': check_mp_tag_neutral, 'mp_tag_cpu_extra': check_mp_tag_cpu_extra, 'mp_teams12': check_mp_teams12, 'mp_cpu_lineup': check_mp_cpu_lineup, 'mp_team_preset': check_mp_team_preset, 'mp_room_overflow': check_mp_room_overflow, 'mp_ptp_reopen': check_mp_ptp_reopen, 'mp_room_12': check_mp_room_12, 'mp_fighters_pp': check_mp_fighters_pp, 'mp_party_panel': check_mp_party_panel, 'mp_proper_menu': check_mp_proper_menu, 'mp_room_16': check_mp_room_16, 'mp_xpick_race': check_mp_xpick_race, 'mp_teams_pick_race': check_mp_teams_pick_race, 'mp_order32': check_mp_order32, 'sp_ffa_ko': check_ffa_ko, 'sp_ffa_ko_hud': check_ffa_ko_hud, 'sp_wide_hp_bar': check_wide_hp_bar, 'sp_ffa_tagin': check_ffa_tagin, 'sp_ffa_finpark': check_ffa_finpark, 'sp_lockhold_combo': check_lockhold_combo, 'sp_chase_noslow': check_chase_noslow, 'sp_hud_hold': check_sp_hud_hold, 'sp_chase_real': check_chase_real, 'sp_chase_steal': check_chase_steal, 'sp_ffa6_teams': check_ffa6_teams, 'sp_dlg_swallow': check_dlg_swallow, 'sp_clkwatch': check_clkwatch, 'sp_dlc_look': check_dlc_look, 'sp_ffa_mirror_tagin': check_ffa_mirror_tagin, 'sp_exb_outsider_floor': check_sp_exb_outsider_floor, 'sp_regnum_dei': check_sp_regnum_dei, 'sp_brkstop_dead': check_sp_brkstop_dead, 'mp_room_stuck': check_mp_room_stuck, 'sp_ffa_park_callin': check_ffa_park_callin, 'mp_link_cycle': check_mp_link_cycle, 'sp_vig_wide': check_vig_wide, 'sp_spread_hud': check_sp_spread_hud, 'sp_ffa_jobs': check_ffa_jobs, 'mp_team_stale_ffa': check_mp_team_stale_ffa, 'sp_cpu_downed_target': check_cpu_downed_target, 'mp_watch_ko_rollback': check_mp_watch_ko_rollback, 'mp_watch_ko_lockstep': check_mp_watch_ko_lockstep, 'mp_rb_cutin': check_mp_rb_cutin, 'mp_rb_hold_guess': check_mp_rb_hold_guess, 'mp_rb_summon_mixed': check_mp_rb_summon_mixed, 'mp_rb_crystal_stop': check_mp_rb_crystal_stop, 'mp_rb_orb_resync': check_mp_rb_orb_resync, 'mp_rb_hold_lag': check_mp_rb_hold_lag, 'mp_rb_orb_billboard': check_mp_rb_orb_billboard, 'mp_rb_fx_block': check_mp_rb_fx_block, 'mp_rb_ts_lead': check_mp_rb_ts_lead, 'mp_rb_ts_start': check_mp_rb_ts_start, 'mp_rb_hpb_frame': check_mp_rb_hpb_frame, 'mp_rb_textpool': check_mp_rb_textpool, 'mp_rb_late_start': check_mp_rb_late_start, 'mp_rb_resync_over_load': check_mp_rb_resync_over_load, 'mp_adjlv_owner': check_mp_adjlv_owner, 'mp_adjlv_ownrow': check_mp_adjlv_ownrow, 'mp_ttdrv_roster': check_mp_ttdrv_roster, 'mp_ffa_stage_row': check_mp_ffa_stage_row, 'mp_ffa_dup_pick': check_mp_ffa_dup_pick, 'mp_ffa_nav': check_mp_ffa_nav, 'mp_teams_nav': check_mp_teams_nav, 'mp_teams_nav_member': check_mp_teams_nav_member, 'mp_teams_mirror': check_mp_teams_mirror, 'mp_job_drawer': check_mp_job_drawer, 'mp_menu_cache': check_mp_menu_cache, 'mp_menu_late': check_mp_menu_late, 'mp_net_menu_fps': check_mp_net_menu_fps, 'mp_menu_gpu': check_mp_menu_gpu, 'mp_lobby_first': check_mp_lobby_first, 'mp_oppinfo_pages': check_mp_oppinfo_pages, 'mp_oppinfo_late': check_mp_oppinfo_late, 'mp_extra_lock_ffa': check_mp_extra_lock_ffa, 'mp_extra_lock_2v2': check_mp_extra_lock_2v2, 'mp_ffa_onlook': check_mp_ffa_onlook, 'sp_rumble': check_sp_rumble, 'mp_rb_ground_guess': check_mp_rb_ground_guess, 'mp_ffa_pending_tagin': check_mp_ffa_pending_tagin, 'mp_rb_floorq_miss': check_mp_rb_floorq_miss, 'mp_ffa_out_predicts': check_mp_ffa_out_predicts, 'mp_rb_intro_replay': check_mp_rb_intro_replay, 'mp_rb_finish_ph4': check_mp_rb_finish_ph4, 'mp_rb_loadresim_tt': check_mp_rb_loadresim_tt, 'mp_rb_loadresim_l30': check_mp_rb_loadresim_l30, 'mp_rb_resync_camshown': check_mp_rb_resync_camshown, 'mp_rb_event_delay': check_mp_rb_event_delay, 'mp_rb_stale_barrier': check_mp_rb_stale_barrier, 'mp_adjtbl_ignored': check_mp_adjtbl_ignored, 'mp_rb_peer_left_ko': check_mp_rb_peer_left_ko, 'mp_rb_lockhold_journal': check_mp_rb_lockhold_journal, 'sp_no_human_fill': check_sp_no_human_fill, 'sp_xas_keep': check_sp_xas_keep, 'ge_garbage': check_ge_garbage, 'malloc_threshold': check_malloc_threshold, 'ge_stale': check_ge_stale}
    if name in ext:
        ok, lines = ext[name](a, out)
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
    ap.add_argument('--env', action='append', default=[], metavar='K=V', help='extra environment for the extended single-player checks (e.g. the _OLD opt-out of a fix, to see its check fail)')
    ap.add_argument('--only', default=None, help='comma-separated check names to run (instead of the default set)')
    ap.add_argument('--save-b', default=None, help='the second save (a Deck ms0) for the divergent online checks (default: $PSPRECOMP_TEST_SAVE_B or ~/dissidia/tt/s2/saves/deck/ms0)')
    ap.add_argument('--partner-char', type=int, default=0, help='charId of the human\'s partner (default: a copy of your fighter)')
    ap.add_argument('--enemy2-char', type=int, default=0, help='charId of the enemy\'s second fighter')
    ap.add_argument('--max-bad-cam', type=int, default=5)
    ap.add_argument('--min-changes', type=int, default=8)
    a = ap.parse_args()
    a.env_extra = a.env
    out = os.path.abspath(a.out or tempfile.mkdtemp(prefix='tagteam_test_'))
    os.makedirs(out, exist_ok=True)
    names = a.only.split(',') if a.only else ['sp_tag'] + (['sp_plain', 'build_fresh', 'build_gen_fp', 'sp_ffa_banter_order', 'sp_battle_reset', 'sp_trap_after_finish', 'sp_ffa_dupteam', 'sp_group_regress', 'sp_ffa_park_callin', 'sp_ffa_forfeit_held', 'sp_field_camera', 'sp_job_bonus', 'sp_job_slot', 'sp_ffa_jobs', 'sp_cpu_downed_target', 'sp_no_human_fill', 'sp_xas_keep', 'sp_ffa_ko_hud', 'sp_wide_hp_bar', 'sp_ffa_finpark', 'sp_chase_real', 'sp_chase_steal', 'sp_ffa6_teams', 'sp_dlg_swallow', 'sp_clkwatch', 'sp_brkstop_dead', 'sp_rumble', 'sp_exb_outsider_floor', 'sp_regnum_dei', 'sp_team1v1', 'sp_modesel_last', 'sp_spread_hud', 'sp_paradigm_label', 'ge_garbage', 'malloc_threshold', 'ge_stale'] + ([] if a.no_online else [n for n, _ in ONLINE] + ['mp_ffa_cpu_damage', 'mp_room_stuck', 'mp_ffa_group_picks', 'mp_ffa_concurrent_picks', 'mp_ffa3_cards', 'mp_ffa_ownitem', 'mp_ffa_mirror', 'mp_ffa_tagmenu', 'mp_ffa_own_tagin', 'mp_own_start', 'mp_own_records', 'mp_ffa_own_session', 'mp_ffa_own_pick', 'mp_ffa_pick_race', 'mp_teams_pick_race', 'mp_extra_driver', 'mp_six_fighters', 'mp_extra_ko', 'mp_extra_ko_rb', 'mp_rotate_callin', 'mp_extra_assist', 'mp_extra_summon', 'mp_extra_exburst', 'mp_teams_lockcycle', 'mp_teams_rstick_hit', 'mp_ffa6_teams', 'mp_teams_mode', 'mp_teams_result', 'mp_rotate_teams', 'mp_rotate_humans', 'mp_tag_menu', 'mp_tag_menu_players', 'mp_tag_menu_all', 'mp_tag_keeplock', 'mp_tag_back', 'mp_team1v1', 'mp_team1v1_xrec', 'mp_team1v1_xrec_saves', 'mp_team1v1_readylag', 'mp_team1v1_teamlock', 'mp_tag_rules', 'mp_tag_neutral', 'mp_tag_cpu_extra', 'mp_teams12', 'mp_cpu_lineup', 'mp_jobs_online', 'mp_cpu_jobs12', 'mp_cpu_pool', 'mp_cpu_jobs_mixed', 'mp_party_panel', 'mp_proper_menu', 'mp_team_preset', 'mp_room_overflow', 'mp_ptp_reopen', 'mp_team_lobby', 'mp_view_settings', 'mp_analog_walk', 'mp_ko_decided', 'mp_team_stale_ffa', 'mp_watch_ko_rollback', 'mp_watch_ko_lockstep', 'mp_rb_cutin', 'mp_rb_hold_guess', 'mp_rb_summon_mixed', 'mp_rb_crystal_stop', 'mp_rb_orb_resync', 'mp_rb_hold_lag', 'mp_rb_orb_billboard', 'mp_rb_fx_block', 'mp_rb_ts_lead', 'mp_rb_ts_start', 'mp_rb_hpb_frame', 'mp_rb_textpool', 'mp_rb_late_start', 'mp_rb_resync_over_load', 'mp_adjlv_owner', 'mp_adjlv_ownrow', 'mp_rb_ground_guess', 'mp_ffa_pending_tagin', 'mp_rb_floorq_miss', 'mp_ffa_out_predicts', 'mp_rb_intro_replay', 'mp_rb_finish_ph4', 'mp_rb_loadresim_tt', 'mp_rb_loadresim_l30', 'mp_rb_resync_camshown', 'mp_rb_event_delay', 'mp_rb_stale_barrier', 'mp_adjtbl_ignored', 'mp_rb_peer_left_ko', 'mp_rb_lockhold_journal', 'mp_ttdrv_roster', 'mp_ffa_stage_row', 'mp_ffa_dup_pick', 'mp_ffa_nav', 'mp_teams_nav', 'mp_teams_nav_member', 'mp_teams_mirror', 'mp_job_drawer', 'mp_menu_cache', 'mp_menu_late', 'mp_menu_gpu', 'mp_net_menu_fps', 'mp_lobby_first', 'mp_oppinfo_pages', 'mp_oppinfo_late', 'mp_extra_lock_ffa', 'mp_extra_lock_2v2', 'mp_ffa_onlook']) if a.baseline else [])
    if a.extended and not a.only:
        names += [n for n in EXTENDED if n not in names]
    results = {}
    t0 = time.time()
    if os.environ.get('TT_CHILD') and len(names) == 1:   # a child of the parallel run: one check, result in the exit status
        ok, lines = run_check(a, names[0], os.path.join(out, names[0]))
        print('\n'.join(lines))
        print('CHECK %s: %s' % (names[0], 'PASS' if ok else 'FAIL'))
        sys.exit(0 if ok else 1)
    if names == ['sp_tag'] and not a.only:   # the plain single-player run (no --baseline): in this process, logs in OUT/tag
        ok, lines = run_check(a, 'sp_tag', os.path.join(out, 'tag'))
        print('\n'.join(lines))
        print('RESULT: ' + ('PASS' if ok else 'FAIL') + '  (logs in %s)' % out)
        sys.exit(0 if ok else 1)
    # parallel: every check is a child process of this script (--only NAME) with its own out subdir and log; the longest checks first
    order = sorted(names, key=lambda n: 0 if n.startswith('mp_') else 1)
    pending, running = list(order), {}
    where = {}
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
        running[n] = (subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT, env=dict(os.environ, TT_CHILD='1'), start_new_session=True), time.time(), lf, 'local', False)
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

    HARD = ('TTVS', 'BANTER', 'ROSTER', 'RESULT', 'CLOUD', 'DESYNC')

    def real_difference(n):
        """The remote check failed because the two copies really differ (not a walk timeout / short battle / ssh trouble)."""
        try:
            ls = open(os.path.join(out, n, 'check.log'), errors='replace').read().splitlines()
        except OSError:
            return False
        for l in ls:
            if l.startswith(HARD) or (l.startswith('NETSYNC') and 'mismatch' in l and 'too short' not in l):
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
                    rem.fetch(out)
                    os.replace(os.path.join(out, n, 'check.log'), os.path.join(out, n, 'check.desktop_stopped.log'))
                    pending.insert(0, n)
                    retried.add(n)
        if rem_ok and pending and (pending[0] not in retried or a.jobs == 0) and len([1 for v in running.values() if v[4]]) < max(1, a.remote_jobs) and now - last_rstart >= 10:
            start_remote(pending.pop(0))
            last_rstart = time.time()
        elif pending and now - last_start >= 15 and local_room():
            start_local(pending.pop(0))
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
                got = rem.fetch(out)
                txt = open(os.path.join(out, n, 'check.log'), errors='replace').read()
                if rc == 255 or not got or ('CHECK %s:' % n) not in txt:   # ssh / setup trouble, not a verdict
                    print('remote %s: ssh/rsync trouble (rc %d) for %s: rerunning it locally, desktop off for the rest of this run' % (a.remote, rc, n), flush=True)
                    rem.cleanup()
                    rem_ok = False
                    os.replace(os.path.join(out, n, 'check.log'), os.path.join(out, n, 'check.remote_failed.log'))
                    pending.insert(0, n)
                    retried.add(n)
                    continue
                if rc != 0 and not real_difference(n) and not (a.jobs == 0 and n in retried):   # (--jobs 0: one retry on the remote, then its verdict stands)
                    print('FAIL  %s on desktop (%.0f s) without a real difference (timing): rerunning it locally' % (n, time.time() - t), flush=True)
                    os.replace(os.path.join(out, n, 'check.log'), os.path.join(out, n, 'check.desktop.log'))
                    pending.insert(0, n)
                    retried.add(n)
                    continue
            results[n] = (rc == 0, time.time() - t)
            print('%s %s on %s (%.0f s)' % ('PASS ' if rc == 0 else 'FAIL ', n, where[n], time.time() - t), flush=True)
    if rem and used:
        rem.cleanup()   # (also when it was switched off: kills anything left of this run there)
    print('placement: ' + ', '.join('%s=%s' % (n, where.get(n, '?')) for n in names), flush=True)
    ok = all(v[0] for v in results.values())
    print('---- summary (%d checks, --jobs %d, wall %.0f s, sum of checks %.0f s) ----' % (len(results), a.jobs, time.time() - t0, sum(v[1] for v in results.values())))
    for n in names:
        okn, secs = results[n]
        first = ''
        try:
            ls = open(os.path.join(out, n, 'check.log'), errors='replace').read().splitlines()
            fails = [l for l in ls if l.startswith(('FAIL', 'NETSYNC', 'DESYNC', 'TTVS', 'BANTER', 'ROSTER', 'RESULT', 'CLOUD', 'walk failed')) and not l.startswith('FAIL  mp_diverge')]
            first = (fails[0] if fails else '')[:150]
        except OSError:
            pass
        known = ''
        try:
            if n in KNOWN_FAIL and 'KNOWN FAIL' in open(os.path.join(out, n, 'check.log'), errors='replace').read():
                known = 'KNOWN FAIL (%s)' % KNOWN_FAIL[n]
        except OSError:
            pass
        print('%s  %-24s %4.0f s  %s' % ('KNOWN-FAIL' if known else ('PASS' if okn else 'FAIL'), n, secs, known or ('' if okn else first + '   [' + os.path.join(out, n) + ']')))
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
