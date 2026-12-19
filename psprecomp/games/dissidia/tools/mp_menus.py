#!/usr/bin/env python3
"""Online tag-team menu walk (menus under test): two copies from the Group Battle screen to the battle, screenshots of every screen.

  mp_menus.py --work W --mode team2|team3|ffa|tagduel [--out DIR] [--secs N] [--old]

Flow under test (docs/tag-team.md "Online menu flow"): A: Create Room, then the Mode Select (the host's choice); B: Search for a Room (room list with the game type column),
joins, never sees a mode menu. Event-driven presses over the debug socket (no sleeps for the logic). --old: the pre-5-Dec flow (PSPRECOMP_TAGTEAM_ONLINEFLOW_OLD=1).
"""
import argparse, os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mp_test as m
import mp_fast as f
TAG_HOLD = {}   # copy side -> time its --tagmenu SELECT hold ends (post-cross leaves it alone till then)

MODE_NAMES = {'team1': 'Team 1 vs 1', 'team2': 'Team 2 vs 2', 'team3': 'Team 3 vs 3', 'tagduel': 'Tag Duel', 'ffa': 'Free-for-all', 'teams': 'Custom'}   # the Mode Select's row names ([ONLINEMS] sel N (name))
MODES = {'team1': 0, 'team2': 1, 'team3': 2, 'ffa': 3, 'teams': 4, 'tagduel': 99}   # row of the Mode Select since 9 Dec (kLobbyModes: Team 2 vs 2, Team 3 vs 3, Free-for-all; Duel and Tag Duel removed); the walk matches MODE_NAMES


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--work', required=True)
    ap.add_argument('--mode', choices=sorted(MODE_NAMES), default='team2')
    ap.add_argument('--out', required=True)
    ap.add_argument('--secs', type=float, default=15)
    ap.add_argument('--slot', type=int, default=4)
    ap.add_argument('--env', default='')
    ap.add_argument('--ff', type=int, default=4)
    ap.add_argument('--same-party', action='store_true', help='both copies take Party A (the free-for-all flow: no sides)')
    ap.add_argument('--battle', action='store_true', help='go on to the lock-step battle (Party Select, picks, Enter Battle)')
    ap.add_argument('--menus', action='store_true', help='no fast boot: title > Communications > Tag Team Battle row (the list screens are under test too; ~40 s more)')
    ap.add_argument('--env-b', default='')
    ap.add_argument('--env-c', default='', help='extra env for the third copy only')
    ap.add_argument('--probe-ps', action='store_true', help='debug: at Party Select, FIRSTCALL phases (idle, then B right+cross) to find the join functions')
    ap.add_argument('--tagmenu', default='', help='Teams mode (15 Dec): the tag-in menu, "SECS:COPY:FACE;...": SECS after that copy\'s first battle started it holds SELECT with FACE (tri / circle / cross / square = bench place 1-4; tap = SELECT alone) for 0.4 s; a 4th field = hold ms (>= 1000: a shot mid-hold)')
    ap.add_argument('--on-stage', type=int, default=0, choices=[0, 3, 4], help='Teams mode: the Battle Lobby\'s ON STAGE (fighters at once; the other seats wait)')
    ap.add_argument('--drive-delay', type=float, default=12.0, help='--drive-test: seconds after the battle started (past the intro banters: six fighters need ~40)')
    ap.add_argument('--rstick', default='', help='19 Dec (#232 desync with the view turned): "<copy>:<s>:<x>:<y>:<ms>;..." - <s> seconds after that copy\'s battle started it holds the RIGHT stick at x,y (0-255, 128 = centre) for <ms> (debug socket A2: the same input as the mouse camera)')
    ap.add_argument('--press', default='', help='19 Dec (#232, extras feature-complete): "<copy>:<s>:<hex mask>:<ms>[:<shot>];..." - <s> seconds after that copy\'s battle started it holds the buttons <mask> (battle_test BTN bits, e.g. 2200 = R+Circle; a comma list = one after the other, 200,2200 = R then R+Circle) for <ms> each; a screenshot <shot>_<copy> 0.6 s later')
    ap.add_argument('--drive-test', default='', help='18 Dec (#232 fighter role): comma list of copies (A,C): 12 s after its battle started each holds the left stick up 1.5 s (screenshot drive_<copy>_walk), then presses L twice 2 s apart (shots drive_<copy>_lock / _unlock); with PSPRECOMP_TAGTEAM_XVIEWLOG=1 the [XVIEW] lines show the walk and the camera')
    ap.add_argument('--fight', action='store_true', help='in battle every copy attacks (forward + Square) until its result is in')
    ap.add_argument('--round-secs', type=int, default=420, help='--rematch: how long a round may take to come back to the players screen')
    ap.add_argument('--n', type=int, default=2, help='copies (the free-for-all flow: 2-16; past 10 the extra members join the room as overflow members, #232)')
    ap.add_argument('--remote', type=int, default=0, help='16 Dec (#232, 10+ humans): the LAST N copies run on the desktop (xdev_test.XCopy, ssh); every copy then goes through a local relay (internet mode)')
    ap.add_argument('--cpus', type=int, default=0, help='free-for-all: CPU teams the host adds')
    ap.add_argument('--strength', type=int, default=0, help='the CPU strength 1-9 the host sets on the players screen (event tt.strength; 0 = as the lobby has it)')
    ap.add_argument('--my-team', default='', help='--mode teams: each copy picks its team on the players screen, "A:0,B:1" (TEAM field: Left from MAIN, Cross = next team; 15 Dec)')
    ap.add_argument('--cpu-teams', default='', help='--mode teams: the host sets the CPU rows\' teams, "1,0,2,2" in row order (Cross on the CPU row = next team)')
    ap.add_argument('--ffa-teams', type=int, default=4, help='free-for-all: the most teams the players screen holds (6 with our own teams, 15 Dec; four -> six is one press)')
    ap.add_argument('--old-party', action='store_true', help='free-for-all: the old Party Select presses (PSPRECOMP_TAGTEAM_ONLINEFLOW_OLD runs)')
    ap.add_argument('--tag', action='store_true', help='free-for-all: every human also picks a tag-in')
    ap.add_argument('--extra', type=int, default=0, help='Teams mode with the host\'s FIGHTERS above 2 (16 Dec, #232; env PSPRECOMP_TAGTEAM_TEST_FPP): every human picks this many more fighters (3rd..) after the tag-in (event pick 3.., then Down 2+k and the copy index in Rights in the picker)')
    ap.add_argument('--extra-copies', default='', help='with --extra: comma list of the copy indexes that pick fighters 3.. (default: every copy; 16 Dec, party panel: unequal shares of the team budget)')
    ap.add_argument('--cpu-edit-test', action='store_true', help='16 Dec (CPU edits, after --party-test): the member B edits the CPU of its team (fighter + job), is refused a CPU of the other team and a CPU past the team budget (TEAM FULL), removes its CPU (confirm), adds a CPU to its team and gives it a job; the host removes the 3rd of the other CPU; a real Circle closes the party panel')
    ap.add_argument('--party-test', action='store_true', help='16 Dec (FIGHTERS party panel): after the picks every copy tries one pick past its team budget (event pick 4, refused), then screenshots of the party panel (own row, and on the host a CPU row)')
    ap.add_argument('--floor-test', action='store_true', help='16 Dec (FIGHTERS floor): after the mains the host moves CPU row 1 to team B (three members), steps FIGHTERS down twice (the second is refused) and back')
    ap.add_argument('--same-main', action='store_true', help='free-for-all: every human picks the SAME main (the first character of the picker; 9 Dec: the game must allow it for players of one party column)')
    ap.add_argument('--same-tag', action='store_true', help='free-for-all: every human picks the SAME tag-in (the first character of the picker, with --tag)')
    ap.add_argument('--main-rights', default='', help='free-for-all: comma list, per copy the number of Rights in the Player Select for the MAIN (default: the copy index, 0 with --same-main)')
    ap.add_argument('--tag-rights', default='', help='free-for-all: comma list, per copy the number of Rights in the Player Select for the TAG-IN (given: no Down Down first; default: Down Down + the copy index)')
    ap.add_argument('--pick-order', default='', help='free-for-all: comma list of copy indexes, the order the copies pick in (2,0,1: C first; default 0,1,2..)')
    ap.add_argument('--tag-copies', default='', help='free-for-all, with --tag: comma list of the copy indexes that pick a tag-in (default: every copy; 14 Dec #231: "1,2" = the host has none, a gap below the party mate\'s planned tag-in row)')
    ap.add_argument('--tag-ev', action='store_true', help='with --tag: open the TAG-IN Player Select over the event socket (G tt.pick tag), no field walk (17 Dec: the walk misses the field with FIGHTERS 3+)')
    ap.add_argument('--extra-ev', action='store_true', help='with --extra: claim picks 3.. by char id over the event socket (event xpick, the next free char), no picker walk (16 Dec: with a high FIGHTERS limit most fighters are taken)')
    ap.add_argument('--same-extra', action='store_true', help='with --extra: every copy picks the SAME extra fighters, all copies at once (16 Dec: the pick race of picks 3-5)')
    ap.add_argument('--concurrent', action='store_true', help='free-for-all: every copy picks at the same time (the race of two players of one party column on the next free row)')
    ap.add_argument('--probe-job', action='store_true', help='debug: team flow, at the setup screen B presses R (Job Settings), FIRSTCALL phases / ROWDUMP show the job screen')
    ap.add_argument('--job-adv', action='store_true', help='with --job: the first copy first tries an advanced job in the job drawer (refused), Circle, then its pick (16 Dec)')
    ap.add_argument('--job', action='store_true', help='free-for-all: every human sets a job (copy k: k+1 steps from Freelancer)')
    ap.add_argument('--result', action='store_true', help='free-for-all: after the battle starts wait for the result screen (use --env with PSPRECOMP_TTNET_LOWHP=1:600,2:600,3:600 PSPRECOMP_TTNET_LOWHP_HP=0), shoot every ~0.7 s from A and the last copy, then Cross')
    ap.add_argument('--post-cross', type=float, default=0, help='free-for-all: after the battle starts press Cross on every copy every 3 s for this long (the fight ends by itself with PSPRECOMP_TAGTEAM_DEBUG_LOWHP=<s>), shoot every 10 s')
    ap.add_argument('--accept-delay', type=float, default=0, help='seconds the host waits after the entry request before accepting (the joiner must keep waiting in the room)')
    ap.add_argument('--idle-peers', type=int, default=0, help='extra copies that only sit in the relay room (an idle stranger on the public relay: they beacon but never join a room); MP_NETMODE=internet runs')
    ap.add_argument('--oppinfo', type=int, default=0, help='free-for-all: on the Opponent Info page press Square this many times on every copy (screenshot after each)')
    ap.add_argument('--rematch', type=int, default=0, help='free-for-all: after the first battle starts, this many more matches (fight to the end, Cross through the result, READY / DONE / lobby again); the fight must end by itself: --cpus 1 and --env PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10')
    ap.add_argument('--job-shot', action='store_true', help='players screen (17 Dec): copy A opens his job drawer, shots j_A_jobdrawer / j_A_jobdrawer_mime')
    ap.add_argument('--nav-probe', action='store_true', help='free-for-all (16 Dec): after the picks the host walks MAIN / JOB / TAG-IN with Left / Right on his own row, then Right / Left between ADD CPU TEAM and DONE (tagteam_test mp_ffa_nav)')
    ap.add_argument('--lobby-moves', type=int, default=0, help='Teams mode (16 Dec): in the first Battle Lobby the host moves the cursor down this many rows and back up, 0.7 s apart (tagteam_test mp_menu_gpu)')
    ap.add_argument('--lobby-idle', type=float, default=0, help='Teams mode (16 Dec): the host sits this many seconds in the first Battle Lobby, nothing pressed, between two tt.state markers (tagteam_test mp_menu_late)')
    ap.add_argument('--ps-idle', type=float, default=0, help='free-for-all (16 Dec): after the picks every copy sits this many seconds on the players screen, nothing pressed, between two tt.state markers (tagteam_test mp_menu_cache)')
    ap.add_argument('--stop-at', default='', help='stop after this shot name (room, list, modesel, ...)')
    a = ap.parse_args(argv)
    out = os.path.abspath(a.out); os.makedirs(out, exist_ok=True)
    work = os.path.abspath(os.path.expanduser(a.work))
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    m.configure_fast('plain')   # no preset lobby: the host chooses in the menu
    if a.menus:
        m.FAST = False
    udp = 49600 + 64 * a.slot
    names = 'ABCDEFGHIJKLMNOP'[:max(2, a.n)]   # (16 Dec, SEATS16: up to 16)
    # (copies past the 8th: debug / UDP ports outside the slot's own range, which holds 8)
    ports = [udp + 8 * k if k < 8 else 56000 + 64 * a.slot + 8 * (k - 8) for k in range(len(names))]
    nloc = len(names) - max(0, min(a.remote, len(names) - 1))
    relay = None
    if nloc < len(names):   # (16 Dec, #232: copies on the desktop; one relay room for all, as xdev_test --all)
        import fcntl, subprocess, xdev_test as x, mp_diverge as d
        xl = open('/tmp/xdev_run.lock', 'w')   # (the desktop's xdev dirs: one run at a time)
        fcntl.flock(xl, fcntl.LOCK_EX | fcntl.LOCK_NB)
        okd, why = x.probe('desktop')   # (wakes it)
        if not okd:
            raise RuntimeError('the desktop cannot run copies: %s' % why)
        rport = 47900 + a.slot
        relay = subprocess.Popen([d.build_relay(), '--port', str(rport), '--bind', '0.0.0.0'], stdout=open(os.path.join(out, 'relay.log'), 'w'), stderr=subprocess.STDOUT, start_new_session=True)
        time.sleep(0.5)
        net = {'MP_NETMODE': 'internet', 'PSPRECOMP_ADHOC_SERVER': '%s:%d' % (x.HOST_IP, rport), 'PSPRECOMP_ADHOC_ROOM': 'mpm%d_%d' % (a.slot, os.getpid())}
    cs = []
    for k, s in enumerate(names):
        m.PORT[s] = 9760 + 8 * a.slot + k if k < 8 else 9300 + 8 * a.slot + (k - 8)
        peers = {} if relay else {'PSPRECOMP_ADHOC_PEERS': ','.join('127.0.0.1:%d' % pp for q, pp in enumerate(ports) if q != k)}
        e = {'PSPRECOMP_ADHOC_SPAN': '4', 'PSPRECOMP_ADHOC_PORT': str(ports[k]), **peers, **(net if relay else {}),
             **({} if a.menus else {'PSPRECOMP_TEST_FAST_COMM_TAG': '1'}), 'PSPRECOMP_TTMENUS_TEST': '1', 'PSPRECOMP_ADHOC_LOG': '1', **kv(a.env), **(kv(a.env_b) if k == 1 else {}), **(kv(a.env_c) if k == 2 else {})}
        if k >= nloc:
            e.update(PSPRECOMP_CLOUD='0', PSPRECOMP_TTMENUS_TEST='1', MP_FPS='30', MP_RS='1')
            cs.append(x.XCopy(s, work, out, e, 'desktop', '%d_%s' % (os.getpid(), s), 9800 + k))
        else:
            cs.append(m.Copy(s, work, out, e))
    A, B = cs[0], cs[1]
    idle = []
    for k in range(a.idle_peers):
        m.PORT['I%d' % k] = 9760 + 8 * a.slot + len(names) + k
        idle.append(m.Copy('I%d' % k, work, out, {'PSPRECOMP_ADHOC_SPAN': '4', 'PSPRECOMP_ADHOC_PORT': str(udp + 8 * (len(names) + k)), 'PSPRECOMP_ADHOC_PEERS': '', 'PSPRECOMP_ADHOC_LOG': '1', **kv(a.env)}))
    S = f.Steps(m, cs, a.ff, out)
    m.SCALE = m.load_scale()
    try:
        for c in idle + cs:
            c.start(); time.sleep(0.4)
        f.t0()
        for c in cs:
            m.wait(lambda c=c: 'Debug socket listening' in c.text(), 90, 'debug socket')
            if not a.menus:
                S.wait(lambda c=c: 'Communications launch' in c.text(), 60, 'launch')
        if a.menus:
            for c in cs:   # title: Cross until the save list opens, Cross loads the save (mp_test.walk)
                end = time.time() + 150 * m.SCALE
                while not ('list dialog opened' in c.text() or 'complete: mode=4' in c.text()):
                    if time.time() > end:
                        raise RuntimeError('the save list never opened (%s)' % c.side)
                    c.press('cross', gap=1.0)
                time.sleep(0.6); c.press('cross')
            for c in cs:
                m.wait(lambda c=c: 'complete: mode=4 result=0x00000000' in c.text(), 60, 'save load ' + c.side)
            time.sleep(15)
            for c in cs:
                c.press('down', 'down', 'cross', gap=1.2)   # Communications Mode
            time.sleep(2); m.shot(A, out, '00_comm_list_A')
            for c in cs:
                c.press('up', 'cross', gap=1.2)   # the Tag Team Battle row (the last, Up from the first)
            time.sleep(3); m.shot(A, out, '00_after_tag_row_A'); m.shot(B, out, '00_after_tag_row_B')
            f.log('Tag Team row chosen: mode select log lines: %d' % f.count(A, r'mode select: ') )
        if a.ff:
            for c in cs:
                c.cmd('FF 120000 %d' % a.ff)
        time.sleep(1.0)
        S.shot('0_groupbattle')
        S.wait(lambda: f.has(A, r'matching \d+ started'), 20, 'room creation (A)', lambda: S.press(A, 'cross'), 2.5)
        f.log('A: room created')
        time.sleep(1.5)
        m.shot(A, out, '1_A_after_create')
        # the host's Mode Select (new flow): wait for it, pick the mode with Down presses counted from the top row
        if not os.environ.get('NOMS'):
            if f.has(A, r'\[ONLINEMS\] mode select open') or a.env.find('ONLINEFLOW_OLD') < 0:
                try:
                    host_pick_mode(A, S, out, a.mode)
                except RuntimeError as ex:
                    f.log('no Mode Select: %s' % ex)
        time.sleep(1.5); m.shot(A, out, '4_A_room')
        preset = a.mode in ('team1', 'team2', 'team3') and 'PSPRECOMP_TAGTEAM_TEAMSPRESET_OLD' not in a.env and 'PSPRECOMP_TAGTEAM_OWNTEAMS_OLD' not in a.env   # 16 Dec: online 2v2 / 3v3 are the Teams mode with a preset
        if (a.mode in ('ffa', 'teams') or preset) and a.battle and not a.old_party:   # the free-for-all flow (docs "Online menu flow"): no Party Select presses, the players screen
            return ffa_flow(a, cs, S, out)
        S.press(B, 'down', 'down', 'cross')
        S.wait(lambda: f.has(B, r'match \d+ event 1 '), 25, 'B: the room is listed')
        time.sleep(1.0); m.shot(B, out, '5_B_room_list')
        if a.stop_at == 'list':
            return 0
        S.wait(lambda: f.has(A, r'match \d+ event 2 '), 20, 'A: entry request', lambda: S.press(B, 'cross'), 2.5)
        time.sleep(1.0); m.shot(A, out, '6_A_request'); m.shot(B, out, '6_B_waiting')
        if a.accept_delay: time.sleep(a.accept_delay)
        S.press(A, 'up', 'cross'); time.sleep(0.8)
        bg = r'joined group "\d+"'
        S.wait(lambda: f.has(A, bg) and f.has(B, bg), 20, 'battle group', lambda: S.press(A, 'cross'), 2.0)
        f.log('battle group formed')
        time.sleep(2); m.shot(A, out, '7_A_after_start'); m.shot(B, out, '7_B_after_start')
        if a.battle:
            both = (A, B)
            def counts(c):
                ms = re.findall(r'\[PARTYSEL\] (?:up:|now) party A (\d+), party B (\d+)', c.text())
                return (int(ms[-1][0]), int(ms[-1][1])) if ms else (-1, -1)
            S.wait(lambda: counts(A)[0] >= 0 and counts(B)[0] >= 0, 60, 'Party Select up')
            time.sleep(0.5)
            m.shot(A, out, '9_A_partyselect'); m.shot(B, out, '9_B_partyselect')
            if a.probe_ps:
                S.press(A, 'cross'); S.wait(lambda: sum(counts(B)) >= 1, 10, 'A seated')
                B.cmd('W 09FFFF00 01'); time.sleep(4); B.cmd('W 09FFFF00 02')
                S.press(B, 'right', gap=1.0); S.press(B, 'cross', gap=1.0)
                S.wait(lambda: sum(counts(B)) >= 2, 10, 'B seated'); time.sleep(1.0)
                B.cmd('W 09FFFF00 00'); time.sleep(1.0); f.log('probe done'); return 0
            def pick():
                if a.same_party:   # the free-for-all flow: both only press Cross, one after the other (the game puts the hands on balanced columns)
                    for k, c in enumerate(both):
                        if sum(counts(c)) < k + 1:
                            S.press(c, 'cross')
                            S.wait(lambda c=c, k=k: sum(counts(c)) >= k + 1, 6, 'seat ' + c.side)
                else:
                    if counts(A)[0] < 1:
                        S.press(A, 'cross')
                    if counts(B)[1] < 1:
                        S.press(B, 'right', 'cross')
            pick()
            S.wait(lambda: sum(counts(A)) >= 2 and sum(counts(B)) >= 2, 40, 'both chose a party', pick, 3.0)
            f.log('parties chosen %s' % (counts(A),))
            S.wait(lambda: f.has(A, r'\[LOBBY\] host: mode'), 40, 'the setup screen (A)')
            time.sleep(1.0); m.shot(A, out, 'a_A_setup'); m.shot(B, out, 'a_B_setup')
            nrow = {c.side: f.count(c, r"is this player's own") for c in both}
            own = lambda c: f.count(c, r"is this player's own") > nrow[c.side]
            if not a.same_party:   # team modes: mp_fast.walk_fast's three Crosses (Player Select, the first character, YES), a lost one repeats
                for c in both:
                    for gap in (1.6, 1.2, 2.2):
                        S.press(c, 'cross', gap=gap * m.SCALE)
                for c in both:
                    S.wait(lambda c=c: own(c), 40, 'the player row (%s)' % c.side, lambda c=c: S.press(c, 'cross'), 8)
            for i, c in enumerate(both if a.same_party else ()):   # one copy at a time (as mp_fast.walk_fast_n: the second one picks another character, a Right in the picker)
                n0 = own(c) and 0
                for attempt in range(5):
                    cnt = f.count(c, r"is this player's own")
                    S.press(c, 'cross', gap=0.5); time.sleep((2.5 + 2 * attempt) * m.SCALE)
                    if i: S.press(c, 'right', gap=0.4)
                    S.press(c, 'cross', gap=1.5); time.sleep(1.5); S.press(c, 'cross', gap=0.5)
                    try:
                        m.wait(lambda c=c, cnt=cnt: f.count(c, r"is this player's own") > cnt, 10 + 8 * attempt, 'pick ' + c.side)
                        break
                    except RuntimeError:
                        m.shot(c, out, 'pickfail')
                else:
                    raise RuntimeError('copy %s never registered its pick' % c.side)
                time.sleep(1.0)
            time.sleep(1.5); m.shot(A, out, 'b_A_picked'); m.shot(B, out, 'b_B_picked')
            if a.probe_job:
                S.press(B, 'r', gap=2.5); S.press(B, 'right', gap=1.0); S.press(B, 'right', gap=1.0); m.shot(B, out, 'j2_B_job_right')
                S.press(B, 'down', gap=1.0); m.shot(B, out, 'j3_B_job_down'); S.press(B, 'cross', gap=2.0); m.shot(B, out, 'j4_B_after_ok'); time.sleep(1.0); f.log('probe job done'); return 0
            import threading, xdev_test as x
            done = threading.Event()
            def nexter():
                while not done.wait(3.0):
                    for c in both:
                        if f.count(c, r'\[POOLGEN\] match') > 0 and not x.in_battle(c):
                            try:
                                c.cmd('B %X 120' % m.BTN['cross'])
                            except OSError:
                                pass
            threading.Thread(target=nexter, daemon=True).start()
            try:
                x.lobby_enter(list(both), out)
            finally:
                done.set()
            if a.ff:
                for c in both:
                    c.cmd('FF 0')
            f.log('in the lock-step battle')
            time.sleep(a.secs); m.shot(A, out, 'd_A_battle'); m.shot(B, out, 'd_B_battle')
            if a.post_cross:   # team flow too (9 Dec): the fight ends by itself (PSPRECOMP_TAGTEAM_DEBUG_LOWHP=<s>), Cross on every copy through the result / end-of-battle screens, shots every ~12 s
                t_end = time.time() + a.post_cross; k = 0
                every = int(os.environ.get('MP_SHOT_EVERY', '4')); step = float(os.environ.get('MP_PRESS_STEP', '3'))
                while time.time() < t_end:
                    if k % int(os.environ.get('MP_PRESS_EVERY', '1')) == 0:
                        for c in both:
                            try: c.cmd('B %X 120' % m.BTN['cross'])
                            except OSError: pass
                    time.sleep(step); k += 1
                    if k % every == 0:
                        for c in both: m.shot(c, out, 'pc%03d_%s' % (k, c.side))
                for c in both: m.shot(c, out, 'post_%s' % c.side)
            return 0
        time.sleep(a.secs)
        m.shot(A, out, '8_A'); m.shot(B, out, '8_B')
        return 0
    finally:
        for c in cs + idle:
            c.stop()
        if relay:
            relay.terminate()


def host_pick_mode(A, S, out, mode, wait=15):
    """The host's Mode Select (new flow): wait for it, then Down until the logged row is the wanted mode, Cross. RuntimeError when it never opens."""
    S.wait(lambda: f.has(A, r'\[ONLINEMS\] mode select open'), wait, 'the host Mode Select')
    m.shot(A, out, '2_A_modesel')
    # Down until the logged row is the wanted one (the start row is the saved lobby's). Matched by the row's name in the log line
    # (`[ONLINEMS] sel <row> (<name>)`): the row number is the menu's own (11 Dec: 3 rows, Free-for-all = 2), not MODES' kLobbyModes index
    # (ffa = 4), so the walk never matched, went 7 rows down and opened a 3v3 room; the free-for-all checks timed out on Party Select.
    # Each press waits for its own `sel` line.
    want = MODE_NAMES[mode]
    for _ in range(7):
        n0 = len(re.findall(r'\[ONLINEMS\] sel \d+ \(', A.text()))
        if n0 and re.findall(r'\[ONLINEMS\] sel \d+ \(([^)]*)\)', A.text())[-1] == want:
            break
        S.press(A, 'down', gap=0.2)
        try:
            S.wait(lambda: len(re.findall(r'\[ONLINEMS\] sel \d+ \(', A.text())) > n0, 5, 'the Mode Select row after Down')
        except RuntimeError:
            pass
        sel = re.findall(r'\[ONLINEMS\] sel \d+ \(([^)]*)\)', A.text())
        if sel and sel[-1] == want:
            break
    time.sleep(0.5); m.shot(A, out, '3_A_modesel_pick')
    S.press(A, 'cross')
    S.wait(lambda: f.has(A, r'\[ONLINEMS\] chosen'), 10, 'mode chosen')


def ffa_flow(a, cs, S, out):
    """Room -> everybody joins -> the free-for-all players screen on every copy -> picks (the game's Player Select) -> the host's CPU teams, DONE, Battle Lobby -> battle."""
    import threading, xdev_test as x
    A = cs[0]
    def fixcur(c):   # (a member's cursor also has the READY row now: a stray Down while the Player Select was not open yet put it there)
        r = re.findall(r'ffao cursor row id (-?\d+)', c.text())
        if r and int(r[-1]) == 102: S.press(c, 'down', gap=0.5)
    for i, c in enumerate(cs[1:], 1):
        S.press(c, 'down', 'down', 'cross')
        S.wait(lambda c=c: f.has(c, r'match \d+ event 1 '), 25, 'the room is listed (%s)' % c.side)
        time.sleep(0.3)
        S.wait(lambda i=i, c=c: f.count(A, r'match \d+ event 2 ') >= i or f.has(c, r'\[OWNROOM\] this copy is an overflow member'), 20, 'entry request (%s)' % c.side, lambda c=c: S.press(c, 'cross'), 2.5)
        f.log('%s joined the room%s' % (c.side, ' (as an overflow member: the room is full)' if f.has(c, r'\[OWNROOM\] this copy is an overflow member') else ''))
    time.sleep(1.0); m.shot(A, out, '6_A_room_full'); m.shot(cs[1], out, '6_%s_room_full' % cs[1].side); m.shot(cs[-1], out, '6_%s_room_full' % cs[-1].side)
    if f.has(A, r'\[ROOMPAGE\] room screen: [1-9]'):   # 16 Dec (#232): members past the game's ten: the room screen's page 2 (R), back with L
        S.press(A, 'r', gap=1.0); m.shot(A, out, '6b_A_room_page2'); S.press(A, 'l', gap=1.0)
        f.log('room page 2: %s' % ('shown' if f.has(A, r'\[ROOMPAGE\] page 2') else 'NOT shown'))
    S.press(A, 'up', 'cross'); time.sleep(0.8)
    bg = r'joined group "\d+"'
    S.wait(lambda: all(f.has(c, bg) for c in cs), 30, 'the battle group', lambda: S.press(A, 'cross'), 2.0)
    f.log('battle group formed')
    S.wait(lambda: all(f.has(c, r'players screen up') for c in cs), 60, 'the players screen on every copy')
    f.log('free-for-all players screen up on every copy')
    time.sleep(1.0)
    for c in cs: m.shot(c, out, 'e_%s_players_preparing' % c.side)
    S.wait(lambda: all(f.has(c, r'setup screen ready') for c in cs), 60, 'picks enabled on every copy')
    f.log('picks enabled')
    def ev(c, cmd, secs=20.0):
        """One players screen action on copy c: (ok, reply). Retried while the screen is not up yet / busy."""
        import socket
        end = time.time() + secs * m.SCALE; last = (False, 'no reply')
        while time.time() < end:
            try:
                with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=10) as so:
                    so.sendall(('G tt.%s\n' % cmd).encode()); fh = so.makefile('rb'); h = fh.readline().decode(errors='replace').strip()
                    last = (True, fh.read(int(h[3:])).decode(errors='replace')) if h.startswith('OK ') else (False, h[4:])
            except OSError as e:
                last = (False, str(e))
            if last[0] or last[1] not in ('not-on-players-screen', 'timeout', 'the_battle_is_starting'): break
            time.sleep(0.5)
        f.log('%s: event %s -> %s %s' % (c.side, cmd, 'OK' if last[0] else 'ERR', last[1][:120]))
        return last
    lobby_first = [False]
    def set_on_stage():   # --on-stage N (15 Dec, Teams mode): the lobby's row ON STAGE (above the four tag rows): Right once = 4 fighters, twice = 3
        want = {4: 'ON STAGE 4 fighters', 3: 'ON STAGE 3 fighters'}[a.on_stage]
        for _ in range((1 if 'TAGRULEROWS_OLD' in a.env else 5) + (0 if 'FIGHTERS_OLD' in a.env else 1)): S.press(A, 'up', gap=0.6)   # 16 Dec: TAG-IN / TAG COOLDOWN / TAG COST / TAG TIMING now follow ON STAGE; FIGHTERS is the last row
        for _ in range(2):
            if f.count(A, re.escape(want)) > 0: break
            S.press(A, 'right', gap=0.8)
        S.wait(lambda: f.count(A, re.escape(want)) > 0, 10, 'the lobby ' + want)
        time.sleep(1.0); m.shot(A, out, 'h2_A_battle_lobby_on_stage')
    if a.mode in ('teams', 'team1', 'team2', 'team3'):   # 16 Dec (LOBBYFIRST): the host's Battle Lobby opens first in the Teams mode; SELECT closes it (back to his players screen)
        time.sleep(1.5)
        if f.has(A, r'Teams: the Battle Lobby first'):
            m.shot(A, out, 'e2_A_lobby_first')
            lobby_first[0] = 'LOBBYONCE_OLD' not in a.env and not os.environ.get('PSPRECOMP_TAGTEAM_LOBBYONCE_OLD')   # (LOBBYONCE: no second lobby after DONE, its rows are set here)
            if lobby_first[0] and getattr(a, 'on_stage', 0): set_on_stage()
            if a.lobby_idle: time.sleep(a.lobby_idle); f.log('first Battle Lobby idle done')
            if a.lobby_moves:
                for d in ['down'] * a.lobby_moves + ['up'] * a.lobby_moves: S.press(A, d, gap=0.7)
                f.log('first Battle Lobby moves done')   # (the window: the lobby's open / closed lines; tt.state has no answer while it is up)
            for _ in range(6):
                if f.has(A, r'the first Battle Lobby is closed'): break
                S.press(A, 'select', gap=1.5)
            S.wait(lambda: f.has(A, r'the first Battle Lobby is closed'), 15, 'the first Battle Lobby closed')
            f.log('the first Battle Lobby closed')
    def own(c): return f.count(c, r"is this player's own") + (f.count(c, r"my (MAIN|TAG-IN) pick: char [1-9]") if f.has(c, r"this copy is an overflow member") else 0)   # (16 Dec: an overflow member's pick is in its beacon only: the party columns hold five rows)
    def pick_main(i, c):
        spec = a.main_rights.split(',')[i] if a.main_rights else ''
        dn = len(spec) - len(spec.lstrip('d'))   # (16 Dec, 12 copies: "d3" = Down, then 3 Rights: the picker's top row does not wrap, its right end was a taken fighter; "dd3" = two Downs)
        ri = int(spec.lstrip('d') or 0) if a.main_rights else 0 if a.same_main else i
        for attempt in range(5):
            n0 = own(c)
            S.press(c, 'cross', gap=0.5); time.sleep((2.5 + 2 * attempt) * m.SCALE)
            if dn: S.press(c, *(['down'] * dn), gap=0.4)
            if ri: S.press(c, *(['right'] * ri), gap=0.4)
            S.press(c, 'cross', gap=1.5); time.sleep(1.5); S.press(c, 'cross', gap=0.5)
            try:
                m.wait(lambda c=c, n0=n0: own(c) > n0, 10 + 8 * attempt, 'pick ' + c.side)
                break
            except RuntimeError:
                m.shot(c, out, 'pickfail')
        else:
            raise RuntimeError('copy %s never registered its pick' % c.side)
        time.sleep(1.0)
    def pick_tag(i, c):
        ri = int(a.tag_rights.split(',')[i]) if a.tag_rights else 0 if a.same_tag else i
        for attempt in range(5):
            n0 = own(c)
            if a.party_test or a.tag_ev:   # (16 Dec, party panel: the TAG-IN pick is the panel's slot 2; the event opens the panel and presses Cross on it)
                import socket
                with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=10) as so: so.sendall(b'G tt.pick tag\n'); so.makefile('rb').readline()
                time.sleep((2.5 + 2 * attempt) * m.SCALE)
            else:
                fixcur(c)
                S.press(c, 'left', 'left', 'left', 'left', 'left', 'right', 'right', *(['right'] if a.mode in ('teams', 'team1', 'team2', 'team3') else []), gap=0.3)   # the TAG-IN field of his own row (MAIN, JOB, TAG-IN; Teams mode: TEAM first)
                S.press(c, 'cross', gap=0.5); time.sleep((2.5 + 2 * attempt) * m.SCALE)
            S.press(c, *((['down', 'down'] if not a.tag_rights else []) + ['right'] * ri), gap=0.4) if (ri or not a.tag_rights) else None
            S.press(c, 'cross', gap=1.5); time.sleep(1.5); S.press(c, 'cross', gap=0.5)
            try:
                m.wait(lambda c=c, n0=n0: own(c) > n0, 10 + 8 * attempt, 'tag pick ' + c.side)
                break
            except RuntimeError:
                m.shot(c, out, 'tagfail')
        else:
            raise RuntimeError('copy %s never registered its tag-in' % c.side)
        time.sleep(1.0)
    tag_set = {int(x) for x in a.tag_copies.split(',') if x.strip()} if a.tag_copies else None
    def tag_on(i): return tag_set is None or i in tag_set
    if a.concurrent:   # every copy at once: a main then (with --tag) a tag-in each, in a thread per copy (the real race of two players of one party column)
        import threading
        errs = []
        def both_picks(i, c):
            try:
                pick_main(i, c)
                if a.tag and tag_on(i): pick_tag(i, c)
            except Exception as e:
                errs.append((c.side, e))
        ths = [threading.Thread(target=both_picks, args=(i, c)) for i, c in enumerate(cs)]
        for t in ths: t.start()
        for t in ths: t.join()
        if errs: raise RuntimeError('concurrent picks failed: %r' % (errs,))
    else:
        # MP_FFA_PICK_ORDER=2,0,1 (or a.pick_order): the copies pick in this order (14 Dec: a member of the host's party picking first takes the party's
        # first row, so the host is the party's second human, a spectator at the start: the desktop / Pixel / RP6 white screen)
        po = getattr(a, 'pick_order', '') or os.environ.get('MP_FFA_PICK_ORDER', '')
        order = [int(x) for x in po.split(',') if x.strip()] if po else list(range(len(cs)))
        for i in order:   # one copy at a time, each step confirmed by the log (the game's own Player Select: Cross opens it, a Right makes it another character, Cross, YES)
            pick_main(i, cs[i])
        if a.tag:
            for i in order:
                if tag_on(i): pick_tag(i, cs[i])
    if a.extra:   # 16 Dec (#232 FIGHTERS): picks 3.. over the event socket (it opens the Player Select on that field), then the picker walk
        import socket
        def ev1(c, cmd):
            with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=10) as so:
                so.sendall(('G tt.%s\n' % cmd).encode()); fh = so.makefile('rb'); h = fh.readline().decode(errors='replace').strip()
                return (True, fh.read(int(h[3:])).decode(errors='replace')) if h.startswith('OK ') else (False, h[4:])
        names = ['3RD', '4TH', '5TH']
        def extras(i, c):
            if a.extra_ev:
                for xk in range(a.extra):
                    ok_ = False
                    for t in range(40):
                        ch = 2 + (5 * i + 3 * xk + t) % 30
                        try: r_ = ev1(c, 'xpick %d %d' % (3 + xk, ch))
                        except OSError as e: r_ = (False, str(e))
                        if r_[0]: ok_ = True; f.log('%s: event xpick %d char %d -> %s' % (c.side, 3 + xk, ch, r_)); break
                    if not ok_: raise RuntimeError('copy %s: no free fighter for pick %d (%s)' % (c.side, 3 + xk, r_))
                    time.sleep(1.5)
                return
            for xk in range(a.extra):
                for attempt in range(5):
                    n0 = f.count(c, r'\[FIGHTERS\] my %s pick: char [1-9]' % names[xk])
                    try: r_ = ev1(c, 'pick %d' % (3 + xk))
                    except OSError as e: r_ = (False, str(e))
                    f.log('%s: event pick %d -> %s' % (c.side, 3 + xk, r_))
                    time.sleep((2.5 + 2 * attempt) * m.SCALE)
                    S.press(c, *(['down'] * (2 + xk) + ['right'] * (0 if a.same_extra else i)), gap=0.4)
                    for step in range(1 if a.same_extra else 10):   # (a greyed-out fighter refuses Cross and the picker stays open: one Right and again)
                        S.press(c, 'cross', gap=1.5); time.sleep(1.5); S.press(c, 'cross', gap=0.5); time.sleep(1.0)
                        if f.count(c, r'\[FIGHTERS\] my %s pick: char [1-9]' % names[xk]) > n0 or (a.same_extra and f.has(c, r'\[PICKRACE\].*my %s pick goes back' % names[xk])): break
                        S.press(c, 'right', gap=0.4)
                    try:
                        m.wait(lambda c=c, n0=n0, xk=xk: f.count(c, r'\[FIGHTERS\] my %s pick: char [1-9]' % names[xk]) > n0 or (a.same_extra and f.has(c, r'\[PICKRACE\]')), 10 + 8 * attempt, '%s pick %s' % (names[xk], c.side))
                        break
                    except RuntimeError:
                        m.shot(c, out, 'xfail_%d' % xk)
                else:
                    raise RuntimeError('copy %s never registered its %s pick' % (c.side, names[xk]))
                time.sleep(1.0)
        if a.same_extra:   # all copies at once (threads), the race of one fighter
            import threading
            xerrs = []
            def run_x(i, c):
                try: extras(i, c)
                except Exception as e: xerrs.append((c.side, e))
            ths = [threading.Thread(target=run_x, args=(i, c)) for i, c in enumerate(cs)]
            for t in ths: t.start()
            for t in ths: t.join()
            if xerrs: raise RuntimeError('same-extra picks failed: %r' % (xerrs,))
        else:
            for i, c in enumerate(cs):
                if not a.extra_copies or i in {int(x) for x in a.extra_copies.split(',') if x.strip()}: extras(i, c)
        if a.job:   # (the job of each extra pick: copy k, pick 3 + x: job k + 5 + x)
            for i, c in enumerate(cs):
                for xk in range(a.extra): f.log('%s: event job %d -> %s' % (c.side, 3 + xk, ev1(c, 'job %d %d' % (3 + xk, i + 5 + xk))))
        f.log('extra fighters picked')
    if a.party_test:   # (16 Dec) the picks left the party panel open: close it, the walk below is on the rows
        import socket
        for c in cs:
            try:
                with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=10) as so: so.sendall(b'G tt.party close\n'); so.makefile('rb').readline()
            except OSError: pass
    f.log('fighters picked')
    EV = os.environ.get('MP_EVENTS_OLD') != '1'   # 16 Dec (user: "event based actions so harnesses don't have to menu walk"): the players screen's actions over the debug socket (G tt.<action>); MP_EVENTS_OLD=1: the press walk
    if a.job and EV:
        for i, c in enumerate(cs):
            if a.job_adv and c is cs[0]:
                ok_, r_ = ev(c, 'job main 10')
                if ok_: raise RuntimeError('the advanced job Knight was taken: %s' % r_)
            ev(c, 'job main %d' % (i + 1))
            if a.tag: ev(c, 'job tag %d' % (i + 3))
        f.log('jobs set')
    elif a.job:
        drawer = 'PSPRECOMP_TAGTEAM_JOBMENU_OLD' not in a.env   # 16 Dec: Cross on a JOB field opens the job drawer (Down to the job, Cross sets it)
        def set_job(c, steps):
            if not drawer: S.press(c, *(['cross'] * steps), gap=0.5); return
            S.press(c, 'cross', gap=0.6)
            if a.job_adv and c is cs[0]:   # an advanced job (Knight, 10 Downs) is refused: the drawer stays open, Circle closes it, then the real pick
                S.press(c, *(['down'] * 10), gap=0.25); S.press(c, 'cross', gap=0.6); m.shot(c, out, 'f0_%s_job_advanced' % c.side)
                S.press(c, 'circle', gap=0.6); S.press(c, 'cross', gap=0.6)
            S.press(c, *(['down'] * steps), gap=0.25)
            m.shot(c, out, 'f0_%s_job_drawer' % c.side)
            S.press(c, 'cross', gap=0.6)
        for i, c in enumerate(cs):
            fixcur(c)
            S.press(c, 'left', 'left', 'left', 'left', 'right', gap=0.3)   # the main's JOB
            set_job(c, i + 1)
            if a.tag:
                S.press(c, 'right', 'right', gap=0.4)              # the tag-in's JOB
                set_job(c, i + 3)
                S.press(c, 'left', 'left', 'left', gap=0.4)
            else:
                S.press(c, 'left', gap=0.4)
        f.log('jobs set')
    time.sleep(1.5)
    for c in cs: m.shot(c, out, 'f_%s_players_picked' % c.side)
    def cursor(c):
        r = re.findall(r'ffao cursor row id (-?\d+)', c.text()); return int(r[-1]) if r else None
    if a.ps_idle:
        ev(A, 'state'); time.sleep(a.ps_idle); ev(A, 'state'); f.log('players screen idle done')
    if a.job_shot:   # 17 Dec: copy A opens his MAIN's job drawer on the players screen, shots of it (j_A_jobdrawer*), Down x9 to Mime, shot, Circle
        for _ in range(8):
            if cursor(A) == 0: break
            S.press(A, 'up', gap=0.4)
        S.press(A, 'left', 'left', 'left', 'left', 'left', 'right', gap=0.3); S.press(A, 'cross', gap=1.5)
        m.shot(A, out, 'j_A_jobdrawer'); S.press(A, *(['down'] * 9), gap=0.25); time.sleep(1.0); m.shot(A, out, 'j_A_jobdrawer_mime')
        S.press(A, 'circle', gap=1.0); f.log('job drawer shots done')
    if a.nav_probe:   # (the game logs `ffao field N` / `ffao cursor row id N` on every change; tagteam_test reads them after the NAVPROBE markers)
        ev(A, 'state')   # (marker: [EVENT] tt.state in run_A.log)
        for _ in range(8):
            if cursor(A) == 0: break
            S.press(A, 'up', gap=0.4)
        S.press(A, 'left', 'left', 'left', 'left', 'right', 'right', 'right', 'right', 'left', 'left', 'left', gap=0.4)
        for _ in range(16):
            if cursor(A) == 100: break
            S.press(A, 'down', gap=0.4)
        S.press(A, 'right', gap=0.6); S.press(A, 'left', gap=0.6)
        ev(A, 'state')
        for _ in range(8):
            if cursor(A) == 0: break
            S.press(A, 'up', gap=0.4)
        if len(cs) > 1 and 'PSPRECOMP_TAGTEAM_TEST_FPP' in a.env:   # 17 Dec: a member's ADD CPU (row id 103, the host's FIGHTERS above 2) -> Right -> READY (102) -> Left
            B = cs[1]
            for _ in range(16):
                if cursor(B) == 103: break
                S.press(B, 'down', gap=0.4)
            f.log('member nav: at row id %s' % cursor(B))
            S.press(B, 'right', gap=0.6); f.log('member nav: after Right %s' % cursor(B)); S.press(B, 'left', gap=0.6); f.log('member nav: after Left %s' % cursor(B))
            for _ in range(8):
                if cursor(B) == 0: break
                S.press(B, 'up', gap=0.4)
        f.log('nav probe done')
    def goto(c, want):
        for _ in range(16):   # (16 Dec: up to 12 seats in the Teams mode)
            if cursor(c) == want: return True
            S.press(c, 'down', gap=0.4)
        return cursor(c) == want
    def rows(c):   # (`ffao cursor row id N (R rows, H humans)`: a full screen (4 rows) has no ADD CPU TEAM row)
        r = re.findall(r'ffao cursor row id -?\d+ \((\d+) rows', c.text()); return int(r[-1]) if r else 0
    for k in range(a.cpus):
        if EV:
            def nrows():
                import json
                ok2, st = ev(A, 'state')
                try: return len(json.loads(st).get('rows', [])) if ok2 else -1   # (-1: {"screen":false}, the players screen is not up yet)
                except ValueError: return -1
            S.wait(lambda: nrows() >= 0, 30, 'the host players screen (tt.state)')   # 16 Dec: right after the lobby rows (--on-stage, TAG rules) the screen can still be closed: state had no 'rows' (KeyError)
            n0 = nrows()
            if n0 >= a.ffa_teams: f.log('the players screen is full (%d rows): no CPU team added' % n0); break
            ok_, r_ = ev(A, 'add_cpu')
            if not ok_: raise RuntimeError('add_cpu: ' + r_)
            S.wait(lambda n0=n0: nrows() > n0, 10, 'a CPU row added'); continue
        if rows(A) >= a.ffa_teams:   # 11 Dec (xdev ffa on devices): the host's saved lobby had CPU FILL on, its fill row took the 4th seat already
            f.log('the players screen is full (%d rows): no CPU team added' % rows(A)); break
        if not goto(A, 100): raise RuntimeError('no ADD CPU TEAM row')
        S.press(A, 'cross', gap=0.8)
    if a.my_team or a.cpu_teams:   # --mode teams (15 Dec): the TEAM picks, as a player makes them (each press waits for its own log line)
        L = 'ABCD'
        def cur_id(c):
            r = re.findall(r'ffao cursor row id (-?\d+)', c.text()); return int(r[-1]) if r else None
        for spec in [x_ for x_ in a.my_team.split(',') if x_]:
            side, t = spec.split(':'); c = next(cc for cc in cs if cc.side == side); t = int(t)
            if EV:
                ok_, r_ = ev(c, 'team %d' % t); f.log('%s: my team %s' % (side, r_[-1] if ok_ else '?')); continue
            for _ in range(8):   # his own row: the host's is row 0, a member's is the only row id below 100 he can reach
                cid = cur_id(c)
                if cid is not None and cid < 100 and (c is not A or cid == 0): break
                S.press(c, 'up', gap=0.4)
            for _ in range(4): S.press(c, 'left', gap=0.3)
            for _ in range(5):
                got = re.findall(r'Teams: my team -> ([A-F-])', c.text())
                if got and got[-1] == L[t]: break
                S.press(c, 'cross', gap=0.6)
            got = re.findall(r'Teams: my team -> ([A-F-])', c.text())
            f.log('%s: my team %s' % (side, got[-1] if got else '?'))
            for _ in range(4): S.press(c, 'right', gap=0.3)
        h = int((re.findall(r'ffao cursor row id -?\d+ \(\d+ rows, (\d+) humans', A.text()) or ['0'])[-1])
        for k, t in enumerate([int(v_) for v_ in a.cpu_teams.split(',') if v_ != '']):
            if EV:
                ok_, r_ = ev(A, 'cpu_team %d %d' % (k, t)); f.log('CPU team %d: team %s' % (k + 1, r_[-1] if ok_ else '?')); continue
            if not goto(A, h + k): raise RuntimeError('no CPU row %d' % (h + k))
            for _ in range(5):
                got = re.findall(r'Teams: CPU team %d -> team ([A-D])' % (k + 1), A.text())
                if got and got[-1] == L[t]: break
                S.press(A, 'cross', gap=0.6)
            got = re.findall(r'Teams: CPU team %d -> team ([A-D])' % (k + 1), A.text())
            f.log('CPU team %d: team %s' % (k + 1, got[-1] if got else '?'))
    if a.strength: ev(A, 'strength %d' % a.strength)
    if a.floor_test:   # (16 Dec) the host's FIGHTERS never goes below the biggest team's members
        import socket
        def evh(c, cmd):
            with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=10) as so:
                so.sendall(('G tt.%s\n' % cmd).encode()); fh = so.makefile('rb'); h = fh.readline().decode(errors='replace').strip()
                return (True, fh.read(int(h[3:])).decode(errors='replace')) if h.startswith('OK ') else (False, h[4:])
        hc = cs[0]; f.log('floor: cpu_team 0 0 -> %s' % (evh(hc, 'cpu_team 0 0'),)); time.sleep(1.0)
        f.log('floor: fpp -1 -> %s' % (evh(hc, 'fpp -1'),)); time.sleep(0.5); f.log('floor: fpp -1 again -> %s' % (evh(hc, 'fpp -1'),)); time.sleep(0.5)
        m.shot(hc, out, 'floor_%s_refused' % hc.side)
        f.log('floor: fpp +1 -> %s' % (evh(hc, 'fpp 1'),)); time.sleep(0.5); f.log('floor: cpu_team 0 1 -> %s' % (evh(hc, 'cpu_team 0 1'),)); time.sleep(1.0)
    if a.party_test:   # (16 Dec) a pick past the team's budget is refused; the party panel of every copy's own row, and the host's CPU rows
        import socket
        def evp(c, cmd):
            with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=10) as so:
                so.sendall(('G tt.%s\n' % cmd).encode()); fh = so.makefile('rb'); h = fh.readline().decode(errors='replace').strip()
                return (True, fh.read(int(h[3:])).decode(errors='replace')) if h.startswith('OK ') else (False, h[4:])
        xs = {int(x) for x in a.extra_copies.split(',') if x.strip()} if a.extra_copies else set(range(len(cs)))
        for i, c in enumerate(cs):
            if i in xs: f.log('%s: over-budget pick 4 -> %s' % (c.side, evp(c, 'pick %d' % (3 + a.extra))))
            time.sleep(1.0)
        for i, c in enumerate(cs):
            f.log('%s: party open -> %s' % (c.side, evp(c, 'party open'))); time.sleep(1.5); m.shot(c, out, 'party_%s_panel_own' % c.side)
            evp(c, 'party slot 1'); time.sleep(0.8); m.shot(c, out, 'party_%s_panel_slot2' % c.side); evp(c, 'party close'); time.sleep(0.8); m.shot(c, out, 'party_%s_rows' % c.side)
        for k in range(a.cpus):
            f.log('host: party cpu %d -> %s' % (k, evp(cs[0], 'party cpu %d' % k))); time.sleep(1.5); m.shot(cs[0], out, 'party_%s_panel_cpu%d' % (cs[0].side, k)); evp(cs[0], 'party close'); time.sleep(0.8)
    if a.cpu_edit_test:   # (16 Dec) the CPU edits: a member edits / removes / adds the CPUs of his team over the host
        import json, socket
        def evc(c, cmd):
            with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=10) as so:
                so.sendall(('G tt.%s\n' % cmd).encode()); fh = so.makefile('rb'); h = fh.readline().decode(errors='replace').strip()
                return (True, fh.read(int(h[3:])).decode(errors='replace')) if h.startswith('OK ') else (False, h[4:])
        hc, mc = cs[0], cs[1]
        def free_chars(c, k=1):
            ok, st = evc(c, 'state'); used = set(); ros = []
            if ok:
                js = json.loads(st); ros = [x for x in js.get('roster', []) if x]
                for r in js['rows']: used |= {r['main'], r['tag']} | set(r['x'])
            return [ch for ch in reversed(ros) if ch not in used][:k] or [0]
        def lg(msg, r): f.log('cpuedit: %s -> %s' % (msg, r))
        lg('B party cpu 0', evc(mc, 'party cpu 0')); time.sleep(1.5); m.shot(mc, out, 'cpuedit_B_panel_cpu0')
        ch1 = free_chars(mc)[0]; lg('B cpu set 0 0 %d 7' % ch1, evc(mc, 'cpu set 0 0 %d 7' % ch1)); time.sleep(2.0); m.shot(mc, out, 'cpuedit_B_panel_cpu0_edited'); m.shot(hc, out, 'cpuedit_A_rows_after_B_edit')
        lg('B cpu add (team full)', evc(mc, 'cpu add')); time.sleep(0.8); m.shot(mc, out, 'cpuedit_B_team_full'); time.sleep(1.5)
        lg('B cpu set 1 0 (other team)', evc(mc, 'cpu set 1 0 %d -1' % free_chars(mc)[0]))
        lg('B cpu pick 0 0 (grid)', evc(mc, 'cpu pick 0 0')); time.sleep(1.2); m.shot(mc, out, 'cpuedit_B_grid'); evc(mc, 'party close'); time.sleep(0.6)
        lg('B cpu del 0 0 (confirm)', evc(mc, 'cpu del 0 0')); time.sleep(1.0); m.shot(mc, out, 'cpuedit_B_remove_confirm')
        lg('B cpu confirm', evc(mc, 'cpu confirm')); time.sleep(2.0); m.shot(mc, out, 'cpuedit_B_rows_removed')
        lg('B cpu add', evc(mc, 'cpu add')); time.sleep(2.0)
        ch2 = free_chars(mc)[0]; lg('B cpu set 1 0 %d 7' % ch2, evc(mc, 'cpu set 1 0 %d 7' % ch2)); time.sleep(2.0); m.shot(mc, out, 'cpuedit_B_rows_added')
        lg('A cpu del 0 2', evc(hc, 'cpu del 0 2')); time.sleep(1.5)
        lg('A party cpu 0', evc(hc, 'party cpu 0')); time.sleep(1.0); evc(hc, 'party slot 2'); time.sleep(1.0); m.shot(hc, out, 'cpuedit_A_panel_cpu0_plus'); evc(hc, 'party close'); time.sleep(0.6)
        # 17 Dec (user: "Adding a Random fighter to a CPU when no character is left for that slot shows nothing"): a Random add (char 0) of the 3rd, the state, then removed again
        lg('A cpu set 0 2 0 -1 (Random add)', evc(hc, 'cpu set 0 2 0 -1')); time.sleep(2.0)
        ok_, st_ = evc(hc, 'state'); r0 = [r for r in json.loads(st_)['rows'] if r.get('kind') == 1][:1] if ok_ else []
        lg('A CPU 0 after the Random add', json.dumps(r0)); m.shot(hc, out, 'cpuedit_A_rows_random_add')
        lg('A cpu del 0 2 (again)', evc(hc, 'cpu del 0 2')); time.sleep(1.5)
        lg('B party open', evc(mc, 'party open')); time.sleep(1.0); mc.cmd('B %X 400' % m.BTN['circle']); time.sleep(2.5)
        lg('B state after the Circle', evc(mc, 'state')); m.shot(mc, out, 'cpuedit_B_after_circle')
    time.sleep(1.0); m.shot(A, out, 'g_A_players_host')
    for c in cs[1:]: m.shot(c, out, 'g_%s_players_member' % c.side)
    def to_battle(rnd):   # DONE / READY / the Battle Lobby / Enter Battle; rnd > 0 (--rematch): every log wait counts only lines after the previous round
        n_lob = f.count(A, r'the Battle Lobby is done'); n_start = {c.side: f.count(c, r'\[TTLOCK\] start') for c in cs}
        def started(c): return (x.in_battle(c) if rnd == 0 else f.count(c, r'\[TTLOCK\] start') > n_start[c.side])
        if EV and a.extra and rnd == 0: time.sleep(4.0 * m.SCALE)   # (17 Dec: the players screen puts the cursor back on the last pick's field a few seconds after its Player Select closed: a DONE / READY sent before that landed as a new 3RD pick)
        if EV: ev(A, 'done'); time.sleep(1.0)
        else:
            if not goto(A, 101): raise RuntimeError('no DONE row')
            S.press(A, 'cross', gap=1.0)   # (round 5: before anybody is ready DONE must do nothing)
        time.sleep(1.5); m.shot(A, out, ('r%d_' % rnd if rnd else '') + 'g2_A_done_not_ready'); m.shot(cs[-1], out, ('r%d_' % rnd if rnd else '') + 'g2_%s_not_ready' % cs[-1].side)
        for c in cs[1:]:   # 11 Dec (xdev ffa, laptop): the setup list re-opened under the cursor (back to row 1) and ate the Cross: each READY is confirmed by its log line, retried
            for attempt in range(6):
                n0 = f.count(c, r'free-for-all: READY on')
                if EV:
                    ok_, r_ = ev(c, 'ready')
                    try: m.wait(lambda c=c, n0=n0: f.count(c, r'free-for-all: READY on') > n0, 5, 'READY ' + c.side); break
                    except RuntimeError: f.log('%s: READY not taken (attempt %d)' % (c.side, attempt + 1)); continue
                if not goto(c, 102):   # (the players screen lets go for ~6 s after the picks, every run: no cursor then; wait it out)
                    f.log('%s: no READY row yet (attempt %d)' % (c.side, attempt + 1)); time.sleep(3.0 * m.SCALE); continue
                S.press(c, 'cross', gap=1.0)
                try:
                    m.wait(lambda c=c, n0=n0: f.count(c, r'free-for-all: READY on') > n0, 5, 'READY ' + c.side); break
                except RuntimeError:
                    f.log('%s: READY not taken (attempt %d)' % (c.side, attempt + 1))
            else:
                raise RuntimeError('copy %s never got READY' % c.side)
        time.sleep(1.5); m.shot(A, out, ('r%d_' % rnd if rnd else '') + 'g3_A_all_ready'); m.shot(cs[-1], out, ('r%d_' % rnd if rnd else '') + 'g3_%s_ready' % cs[-1].side)
        if EV: ev(A, 'done'); time.sleep(1.0)
        else: S.press(A, 'cross', gap=1.0)
        time.sleep(2.0); m.shot(A, out, ('r%d_' % rnd if rnd else '') + 'h_A_battle_lobby')
        for c in cs[1:]: m.shot(c, out, ('r%d_' % rnd if rnd else '') + 'h_%s_waiting' % c.side)
        if getattr(a, 'on_stage', 0) and rnd == 0 and not lobby_first[0]: set_on_stage()   # (16 Dec, LOBBYONCE: set in the first lobby when it opened first)
        for _ in range(6):
            time.sleep(1.0)   # (16 Dec, LOBBYONCE: after a first lobby DONE goes straight on: no SELECT then)
            if f.count(A, r'the Battle Lobby is done') > n_lob: break
            S.press(A, 'select', gap=1.5)
            if f.count(A, r'the Battle Lobby is done') > n_lob: break
        S.wait(lambda: f.count(A, r'the Battle Lobby is done') > n_lob, 15, 'the lobby closed')
        done = threading.Event()
        oi_hold = threading.Event()   # --oppinfo: no Cross while the page is stepped through
        def nexter():
            while not done.wait(3.0):
                if oi_hold.is_set(): continue
                for c in cs:
                    if f.count(c, r'\[POOLGEN\] match') > 0 and not started(c):
                        try: c.cmd('B %X 120' % m.BTN['cross'])
                        except OSError: pass
        threading.Thread(target=nexter, daemon=True).start()
        if getattr(a, 'tagmenu', '') and rnd == 0:   # --tagmenu: SELECT + a face button on one copy at a set time of the first battle
            faces = {'tri': 0x1000, 'circle': 0x2000, 'cross': 0x4000, 'square': 0x8000, 'tap': 0}
            def tagmenu(spec):
                parts = spec.split(':'); secs, ci, face = parts[:3]; ms = int(parts[3]) if len(parts) > 3 else 400; c = cs[int(ci)]
                while not done.is_set() and not started(c): time.sleep(0.2)
                t0 = time.time()
                while time.time() - t0 < float(secs) * m.SCALE: time.sleep(0.2)
                TAG_HOLD[c.side] = time.time() + ms / 1000.0 + 0.3   # (17 Dec: a post-cross Cross sent mid-hold replaced this press: SELECT + face cut short)
                mask = int(face, 16) if face.startswith('0x') else 0x1 | faces[face]   # (17 Dec: "0x100" = that button mask alone, no SELECT: L switches the lock before a tag-in)
                try: c.cmd('B %X %d' % (mask, ms)); f.log('tag-in menu: copy %s buttons %X (%s) for %d ms' % (c.side, mask, face, ms))
                except OSError: pass
                if ms >= 1000: time.sleep(ms / 2000.0); m.shot(c, out, 'tagmenu_%s_%s' % (c.side, face))   # (a long hold: the strip, shot in the middle)
            for spec in a.tagmenu.split(';'):
                threading.Thread(target=tagmenu, args=(spec,), daemon=True).start()
        if getattr(a, 'drive_test', ''):   # --drive-test A,C (18 Dec): walk forward, then L (lock on) and L again, on the listed copies
            def drive(c):
                t_end = time.time() + 300
                while time.time() < t_end and not started(c): time.sleep(0.2)
                time.sleep(a.drive_delay)
                try:
                    print('[drive-test] %s: stick up 1.5 s' % c.side, flush=True)
                    c.cmd('A 128 0 1500'); time.sleep(0.8); m.shot(c, out, 'drive_%s_walk' % c.side); time.sleep(1.7)
                    print('[drive-test] %s: L' % c.side, flush=True)
                    c.cmd('B 100 120'); time.sleep(1.5); m.shot(c, out, 'drive_%s_lock' % c.side); time.sleep(0.5)
                    print('[drive-test] %s: L again' % c.side, flush=True)
                    c.cmd('B 100 120'); time.sleep(1.5); m.shot(c, out, 'drive_%s_unlock' % c.side)
                except OSError: pass
            for c in cs:
                if c.side in a.drive_test.split(','): threading.Thread(target=drive, args=(c,), daemon=True).start()
        if getattr(a, 'press', ''):   # --press (19 Dec): timed button holds per copy
            def presser(c, items):
                t_end = time.time() + 300
                while time.time() < t_end and not started(c): time.sleep(0.2)
                t0 = time.time()
                for at, mask, ms, shot in sorted(items):
                    time.sleep(max(0.0, t0 + at - time.time()))
                    try:
                        for j, mk in enumerate(mask):   # (a sequence: each mask held ms, one after the other; R then R+Circle is how the game reads the assist / summon call)
                            print('[press] %s: buttons %X for %d ms at %.1f s' % (c.side, mk, ms, at + j * ms / 1000.0), flush=True); c.cmd('B %X %d' % (mk, ms + 40)); time.sleep(ms / 1000.0)
                        if shot: time.sleep(0.6); m.shot(c, out, '%s_%s' % (shot, c.side))
                    except OSError: pass
            per = {}
            for spec in a.press.split(';'):
                if not spec.strip(): continue
                f_ = spec.split(':'); per.setdefault(f_[0], []).append((float(f_[1]), [int(h, 16) for h in f_[2].split(',')], int(f_[3]), f_[4] if len(f_) > 4 else ''))
            for c in cs:
                if c.side in per: threading.Thread(target=presser, args=(c, per[c.side]), daemon=True).start()
        if getattr(a, 'rstick', ''):   # --rstick (19 Dec): timed right-stick holds per copy (turns the free camera like the mouse camera does)
            def rsticker(c, items):
                t_end = time.time() + 300
                while time.time() < t_end and not started(c): time.sleep(0.2)
                t0 = time.time()
                for at, x, y, ms in sorted(items):
                    time.sleep(max(0.0, t0 + at - time.time()))
                    try:
                        print('[rstick] %s: right stick %d,%d for %d ms at %.1f s' % (c.side, x, y, ms, at), flush=True); c.cmd('A2 %d %d %d' % (x, y, ms))
                    except OSError: pass
            rper = {}
            for spec in a.rstick.split(';'):
                if not spec.strip(): continue
                f_ = spec.split(':'); rper.setdefault(f_[0], []).append((float(f_[1]), int(f_[2]), int(f_[3]), int(f_[4])))
            for c in cs:
                if c.side in rper: threading.Thread(target=rsticker, args=(c, rper[c.side]), daemon=True).start()
        if getattr(a, 'fight', False):   # --fight (15 Dec): human fighters attack (forward + Square, now and then Triangle-less dash) until this copy's result is in: battles of humans only end
            n_res0 = {c.side: f.count(c, r'\[FFARES\] result of the battle') for c in cs}
            def fighter():
                k = 0
                while not done.wait(0.7):
                    k += 1
                    for c in cs:
                        if not started(c) or f.count(c, r'\[FFARES\] result of the battle') > n_res0[c.side]: continue
                        try: c.cmd('B %X 450' % (0x10 | 0x8000) if k % 3 else 'B %X 200' % 0x8000)
                        except OSError: pass
            threading.Thread(target=fighter, daemon=True).start()
        if getattr(a, 'oppinfo', 0):   # --oppinfo N: the Opponent Info page, stepped through with Square on every copy
            def oi_shots():
                for c in cs:
                    t_end = time.time() + 180
                    while time.time() < t_end and not f.has(c, r'\[OPPINFO\] page'): time.sleep(0.2)
                oi_hold.set()
                time.sleep(1.5)
                for c in cs: m.shot(c, out, ('r%d_' % rnd if rnd else '') + 'oi0_%s' % c.side)
                for k in range(1, a.oppinfo + 1):
                    for c in cs:
                        try: c.cmd('B 8000 30')
                        except OSError: pass
                    time.sleep(1.5)
                    for c in cs: m.shot(c, out, ('r%d_' % rnd if rnd else '') + 'oi%d_%s' % (k, c.side))
                oi_hold.clear()
            threading.Thread(target=oi_shots, daemon=True).start()
        if a.result:   # --result: the pre-battle roster page, shot from a member (the last copy) and the host as soon as its line-up is logged
            def vs_shots():
                t_end = time.time() + 150
                while time.time() < t_end and not f.has(cs[0], r'\[TTVS\] line-up'): time.sleep(0.2)
                for k in range(6):
                    for c in (cs[-1], cs[0]): m.shot(c, out, ('r%d_' % rnd if rnd else '') + 'vs%d_%s' % (k, c.side))
            threading.Thread(target=vs_shots, daemon=True).start()
        try:
            end = time.time() + 120 * m.SCALE
            while time.time() < end and not all(started(c) for c in cs):
                time.sleep(2.0)
            if not all(started(c) for c in cs):
                for c in cs: m.shot(c, out, ('r%d_' % rnd if rnd else '') + 'stuck_%s' % c.side)
                raise RuntimeError('the battle never started')
        finally:
            done.set()
        if a.ff:
            for c in cs: c.cmd('FF 0')
        f.log('in the lock-step battle')
    to_battle(0)
    for rnd in range(1, a.rematch + 1):   # --rematch N: fight to the end (needs a way to end it: --cpus 1 + PSPRECOMP_TAGTEAM_DEBUG_LOWHP), Cross through the result until each copy is back on the players screen, again
        n_back = {c.side: f.count(c, r'back from the battle') for c in cs}
        def back(c): return f.count(c, r'back from the battle') > n_back[c.side]
        t_end = time.time() + a.round_secs * m.SCALE
        n_res = {c.side: f.count(c, r'\[FFARES\] the result screen is up') for c in cs}; res_shot = set()
        while time.time() < t_end and not all(back(c) for c in cs):
            for c in cs:
                if c.side not in res_shot and f.count(c, r'\[FFARES\] the result screen is up') > n_res[c.side]:   # (15 Dec: the own result screen, once its rows are in, before Cross skips it)
                    res_shot.add(c.side); time.sleep(4.0); m.shot(c, out, 'r%d_result_%s' % (rnd, c.side))
                if not back(c) and c.side not in res_shot and f.count(c, r'\[FFARES\] result of the battle') > 0 and f.count(c, r'\[FFARES\] the result screen is up') <= n_res[c.side]:
                    continue   # (the result is decided, its screen not up yet: no Cross that would skip it)
                if not back(c):
                    try: c.cmd('B %X 120' % m.BTN['cross'])
                    except OSError: pass
            time.sleep(3.0)
        if not all(back(c) for c in cs):
            for c in cs: m.shot(c, out, 'r%d_notback_%s' % (rnd, c.side))
            raise RuntimeError('round %d: not every copy came back to the players screen' % rnd)
        f.log('round %d: every copy is back on the players screen' % rnd)
        time.sleep(2.0)
        to_battle(rnd)
    if a.post_cross:
        t_end = time.time() + a.post_cross; k = 0
        while time.time() < t_end:
            for c in cs:
                if time.time() < TAG_HOLD.get(c.side, 0): continue   # (its --tagmenu hold is running)
                try: c.cmd('B %X 120' % m.BTN['cross'])
                except OSError: pass
            time.sleep(3.0); k += 1
            if k % 4 == 0:
                for c in cs: m.shot(c, out, 'pc%02d_%s' % (k, c.side))
        for c in cs: m.shot(c, out, 'post_%s' % c.side)
        return 0
    if a.fight:   # (16 Dec: --fight was parsed and never used) every copy runs forward and attacks, so HP drops and the waiting seats rotate in
        t_end = time.time() + a.secs
        while time.time() < t_end:
            for c in cs:
                try: c.cmd('B %X 600' % m.BTN['up']); c.cmd('B %X 120' % 0x8000)   # (Square)
                except OSError: pass
            time.sleep(0.8)
    else:
        time.sleep(a.secs)
    for c in cs: m.shot(c, out, 'i_%s_battle' % c.side)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
