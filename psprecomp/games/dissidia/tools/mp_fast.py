#!/usr/bin/env python3
"""mp_fast.py - the fast (no menu walk) start of a multi-copy online fight on this host.

Used by mp_test.py / mp_diverge.py / tagteam_test.py's online cases as their default start (their `--walk old` / MP_WALK=walk = the old recorded
title -> start menu -> Communications walk, kept as the fallback); also runnable alone (two copies, a few moves, the lock-step statistics):

  mp_fast.py --work DIR [--work-b DIR] [--mode plain|team2|team3|tagduel|ffa|duel] [--secs 40] [--net lan|internet] [--ff 4] [--out DIR]

What is skipped / what is real (docs/testing.md "Fast start" and "Kept on the menus"):
  * boot: PSPRECOMP_TEST_FAST_BOOT=1 + PSPRECOMP_TEST_FAST_COMM=7 - no copyright pages, the title loads the save itself and its way out launches the
    Communications > Group Battle app directly (the start menu's own launcher record, tagteam_menu.cpp sm_push_hook) instead of the start menu;
    saving is blocked (PSPRECOMP_NO_SAVE=1 from mp_test.Copy). The tag modes: PSPRECOMP_TEST_FAST_COMM_TAG=1 (= the Mode Select's choice) and the host's
    lobby record in the copy's settings (`tagteam_lobby=<mode>,<size>,...`, what the Mode Select writes).
  * lobby: the game's real ad-hoc matching session (A creates the room, B searches and requests entry, A starts, party / setup / line-up records travel in
    the game's lobby packets, the battle runs on the game's network object, NETLINK / NETSYNC checks as always). Only the presses are driven, event by event:
    every step waits for the log line the previous one produced (`[ADHOC] matching N started`, `match N event E`, `joined group`, `[TTCPU] group: ...`,
    `[TTCPU] row N is this player's own`, ...) and a press that got lost (screen still loading) is repeated after a time-out, instead of the walk's fixed naps.
  * with --ff N the menus run at N x real time until the battle starts (the debug socket's FF); the fight itself always runs at 1x.
"""
import argparse
import os
import re
import socket
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

# mode -> (host lobby record mode, size, tag modes on)
LOBBY = {'plain': None, 'team2': (1, 2), 'team3': (1, 3), 'tagduel': (2, 1), 'ffa': (3, 4), 'duel': (0, 1)}
TS = [0.0]
LOGF = [None]   # OUT/harness.log: the steps with their times


def t0():
    TS[0] = time.time()


def log(msg):
    print('[mp_fast] +%5.1fs %s' % (time.time() - TS[0], msg), file=sys.stderr, flush=True)
    if LOGF[0]:
        with open(LOGF[0], 'a') as fh: fh.write('+%5.1fs %s\n' % (time.time() - TS[0], msg))


def fast_env(side, mode, fill=False):
    """Environment + settings.ini lines a copy needs for the fast start (merged into mp_test.Copy's env by Copy.start)."""
    env = {'PSPRECOMP_TEST_FAST_BOOT': '1', 'PSPRECOMP_TEST_FAST_COMM': '7', 'PSPRECOMP_ADHOC_LOG': '1'}
    ini = []
    lb = LOBBY.get(mode or 'plain')
    if lb:
        env['PSPRECOMP_TEST_FAST_COMM_TAG'] = '1'
        if lb[0] == 3 and not os.environ.get('MP_FFA_MENU'):   # the free-for-all has its own players screen online (tools/mp_menus.py walks it); the fast start's Party Select presses use the old sides flow
            env['PSPRECOMP_TAGTEAM_FFAMENU_OLD'] = '1'
        ini.append('tagteam_lobby=%d,%d,%d,%s,%s,%s,0,0,0,1' % (lb[0], lb[1], 1 if fill else 0, os.environ.get('MP_LOBBY_STRENGTH', '5'), os.environ.get('MP_LOBBY_STAGE', '0'), os.environ.get('MP_LOBBY_RULES', '0')))   # (MP_LOBBY_STAGE / MP_LOBBY_RULES: debug, the host's stage / rules)
    return env, ini


PARTYSEL = 0x09B6DF08   # the Party Select object (PSPRECOMP_TTMENUS_PSDUMP prints it)


def guest_word(m, c, addr):
    """One 32-bit word of the copy's guest memory (the debug socket's R); None when it cannot be read."""
    try:
        with socket.create_connection(('127.0.0.1', m.PORT[c.side]), timeout=5) as so:
            so.sendall(b'R %x 4\n' % addr)
            f = so.makefile('rb')
            return int.from_bytes(f.read(4), 'little') if f.readline().startswith(b'OK') else None
    except OSError:
        return None


def partysel_ready(S, m, copies):
    """Wait until Party Select takes the pad. "[PARTYSEL] up" comes before that: on a slow link or a busy computer the screen waits for the host's records first, and the Right of
    "Right, Cross" was lost (28 Dec, mp_rb_slow_link and mp_adjlv_owner: everybody in Party A, for good). Its state word (+344) is 3 from then on."""
    try:
        S.wait(lambda: all(guest_word(m, c, PARTYSEL + 0x344) == 3 for c in copies), 15, 'Party Select takes the pad')
    except RuntimeError as e:
        log('%s: pressing all the same' % e)


class Steps:
    """Event-driven press steps over a list of mp_test.Copy objects."""

    def __init__(self, m, copies, ff=0, shots=None):
        self.m, self.cs, self.ff, self.shots = m, copies, ff, shots

    def wait(self, pred, timeout, what, again=None, every=4.0):
        """Wait for pred(); `again()` (a repeated press) every `every` seconds while it is still false. Times scale with the host load."""
        sc = self.m.SCALE
        end = time.time() + timeout * sc
        nxt = time.time() + every * sc
        while time.time() < end:
            if pred():
                return
            if again and time.time() >= nxt:
                nxt = time.time() + every * sc
                again()
            time.sleep(0.15)
        if self.shots:
            self.shot('timeout')
        raise RuntimeError('timeout: ' + what)

    def press(self, c, *names, gap=0.35):
        for n in names:
            c.cmd('B %X %d' % (self.m.BTN[n], 120 if self.m.XF > 1 else max(40, 480 // self.m.SPEED)))   # (after fight_speed cmd() itself shortens it)
            self.m.mnap(gap)

    def shot(self, name):
        if os.environ.get('MP_KILL_B_AT') == name:   # test: the peer dies at this step (a lost peer in the lobby / setup screens); copy A is watched for 45 s
            import signal
            os.killpg(self.cs[1].proc.pid, signal.SIGKILL)
            time.sleep(45)
            self.m.shot(self.cs[0], os.environ.get('MP_KILL_OUT') or self.shots, 'after_loss_' + name)
            self.press(self.cs[0], 'cross')
            time.sleep(8)
            self.m.shot(self.cs[0], os.environ.get('MP_KILL_OUT') or self.shots, 'after_press_' + name)
            raise RuntimeError('MP_KILL_B_AT %s: copy B killed, copy A watched' % name)
        for c in self.cs:   # (mp_test.shot returns without --shots; mp_take / mp_forfeit replace it with a hook on 'before_enter')
            self.m.shot(c, self.shots, name)


def has(c, pat):
    return re.search(pat, c.text()) is not None


def count(c, pat):
    return len(re.findall(pat, c.text()))


def no_inline_lobby(mode):
    """True when the host's Battle Lobby does not open by itself on the setup screen, so the walk need not wait 25 s for it: the plain Group Battle (no tag
    team) and the free-for-all (lobby mode 3: tagteam_menu.cpp opens the inline lobby only for `Lb[0] != 3`). MP_INLINE_WAIT_OLD=1: wait anyway (before 9 Dec)."""
    if os.environ.get('MP_INLINE_WAIT_OLD') == '1':
        return False
    lb = LOBBY.get(mode or 'plain')
    return lb is None or lb[0] == 3


def pick_old():
    """MP_PICK_OLD=1: the fighter picks with the old fixed gaps, one copy after the other (before 9 Dec)."""
    return os.environ.get('MP_PICK_OLD') == '1'


def pick_plain(S, cs, timeout=40.0, rights=None):
    """The plain Group Battle's pick (20 Dec): it logs no player row, so each press is timed by the copy's `[TTGB] setup screen` state lines (the list 7, Player
    Select / its YES dialog 5): on the list a Cross opens Player Select (repeated after 2 s while the list stays), in it a Cross every second (the character,
    then YES) until the copy is back on the list. The old three Crosses at fixed gaps lost one on the desktop display (that copy stayed on "Play as this
    character?" and the battle never started). A copy whose log has no state line (an older build) gets the old gaps. MP_PICK_OLD=1: the old gaps.
    rights[side]: that many Rights once in Player Select (a rematch: the cursor starts on the last pick, which is greyed out and takes no Cross)."""
    import xdev_test as x
    sc = S.m.SCALE
    st = {c.side: {'last': 0.0, 'seen5': False, 'done': False, 'n': 0} for c in cs}
    rights = rights or {}
    t0 = time.time()
    end = t0 + timeout * sc
    while time.time() < end:
        busy = False
        for c in cs:
            k = st[c.side]
            if k['done']:
                continue
            busy = True
            g = x.gb_state(c)
            now = time.time()
            if not g:
                if now - t0 > 10.0 * sc:   # no state line: an older build
                    for gap in (1.6, 1.2, 2.2):
                        S.press(c, 'cross', gap=gap * sc)
                    k['done'] = True
                continue
            if g[2] == 5:
                k['seen5'] = True
                k['back'] = 0.0
                if now - k['last'] > 1.0 * sc:
                    if rights.get(c.side) and k['n'] % 5 == 0:   # (again after five Crosses that did nothing: a slow device drops a press)
                        time.sleep(0.4 * sc)   # (the picker's first frames drop presses)
                        S.press(c, *(['right'] * rights[c.side]), gap=0.3)
                    k['n'] += 1
                    S.press(c, 'cross', gap=0.05)
                    k['last'] = time.time()
            elif g[2] == 7:
                if k['seen5']:
                    k['back'] = k.get('back') or now
                    if now - k['back'] < 2.5 * sc:   # (a slow device takes the last Cross late: it opens Player Select again)
                        continue
                    k['done'] = True
                    log('%s: fighter picked' % c.side)
                elif now - k['last'] > 2.0 * sc:
                    S.press(c, 'cross', gap=0.05)
                    k['last'] = now
        if not busy:
            return
        time.sleep(0.2)
    raise RuntimeError('the fighter pick (plain) did not finish: %s' % ', '.join('%s %s' % (c.side, x.gb_state(c)) for c in cs if not st[c.side]['done']))


def pick_fighters(S, cs, rights=None, timeout=60.0):
    """Every copy picks its fighter on the tag setup screen AT THE SAME TIME, each press timed by the copy's own `[TTGB] setup screen` state lines (9 Dec,
    docs/battle-engine/menu-quickbattle.md: the screen's list is state 7, Player Select / its YES dialog state 5): on the list (7) a Cross opens Player Select
    (repeated after 2 s while the list stays); in Player Select (5) `rights[side]` Right presses once, then a Cross every second (the character, then YES) until
    the copy logs its own row ("is this player's own"). A picker that opens again after the row was taken (a Cross that crossed the log) is closed with Circle.
    Replaces the old fixed gaps per copy, one copy after the other, with long retries (MP_PICK_OLD=1 keeps them)."""
    import xdev_test as x
    sc = S.m.SCALE
    rights = rights or {}
    own0 = {c.side: count(c, r"is this player's own") for c in cs}
    st = {c.side: {'last': 0.0, 'right': False, 'done': False, 'reopen': 0.0, 'tries': 0} for c in cs}
    end = time.time() + timeout * sc
    hard, seen = time.time() + 4 * timeout * sc, None
    while time.time() < end:
        busy = False
        s = [(x.gb_state(c), count(c, r"is this player's own")) for c in cs]
        if s != seen:   # (a busy machine: the time runs only while no copy's menu moves on)
            seen, end = s, min(hard, time.time() + timeout * sc)
        for c in cs:
            k = st[c.side]
            own = count(c, r"is this player's own")   # before the state: the list's line comes first in the log, so a taken fighter never goes with an old "picker open" (Circle on the list asks to leave)
            g = x.gb_state(c)
            now = time.time()
            if own > own0[c.side]:
                if not k['done']:
                    k['done'] = True
                    log('%s: fighter picked' % c.side)
                if g and g[2] == 5 and now - k['reopen'] > 1.5:   # a late Cross reopened Player Select: back to the list
                    S.press(c, 'circle', gap=0.05)
                    k['reopen'] = now
                    busy = True
                continue
            busy = True
            if not g:
                continue
            if g[2] == 7:
                k['tries'] = 0
            if g[2] == 7 and now - k['last'] > 2.0 * sc:
                S.press(c, 'cross', gap=0.05)
                k['last'] = now
            elif g[2] == 5 and now - k['last'] > 1.0 * sc:
                if not k['right'] and rights.get(c.side):
                    k['right'] = True
                    time.sleep(0.4 * sc)   # (the picker's first frames drop presses)
                    S.press(c, *(['right'] * rights[c.side]), gap=0.3)
                elif k['tries'] >= 4:   # Player Select opened again on the fighter just taken: greyed out, it takes no Cross (as pick_plain)
                    k['tries'] = 0
                    S.press(c, 'right', gap=0.3)
                k['tries'] += 1
                S.press(c, 'cross', gap=0.05)
                k['last'] = time.time()
        if not busy:
            return
        time.sleep(0.15)
    raise RuntimeError('fighter picks: %s' % ', '.join('%s=%s' % (c.side, 'ok' if st[c.side]['done'] else 'missing') for c in cs))

def room_menu(m, c):
    """(state, cursor) of the Group Battle main menu (docs/battle-engine/menu-multilobby.md: app *0x08A6D710, its screen stack +0x1B0), None when it is not up.
    State 1 = it takes input; cursor 0 / 1 = Create Room, 2 = Search for a Room."""
    def word(a):
        return guest_word(m, c, a) or 0
    app = word(0x08A6D710)
    scr = word(app + 0x1B4) if app and word(app + 0x1B8) == 0 else 0   # (its top screen, and that screen's id)
    return (word(scr + 0x80), word(scr + 0x78)) if 0x08800000 <= scr < 0x0C000000 else None


def open_search(S, c):
    """Group Battle main menu: Search for a Room. Every press waits for what the menu shows (a Down pressed while it opened was lost, and the Cross made a room)."""
    def step():
        r = room_menu(S.m, c)
        if os.environ.get('MP_DBG'): log('room menu %s' % (r,))
        if r and r[0] == 1:
            S.press(c, 'cross' if r[1] == 2 else 'down')
        return has(c, r'matching \d+ created: mode=2')
    S.wait(step, 60, '%s: the room search is open' % c.side)


def walk_fast(m, a, b, slack=0.0, menu_mode=None, shots=None, ff=None, reentry=False):

    """The fast start of two copies into the lock-step battle (mp_test.walk's contract: returns once both copies are in the battle, else RuntimeError)."""
    m.SCALE = m.load_scale()
    if ff is None:
        ff = int(os.environ.get('MP_FF', '10'))
    S = Steps(m, (a, b), ff, shots)
    both = (a, b)
    t0()
    if not reentry:   # (reentry = link_cycle_test.py: the copies are already running; their text() holds only what came after the caller's mark)
        for c in both:
            m.wait(lambda c=c: 'Debug socket listening' in c.text(), 90, 'debug socket ' + c.side)
        for c in both:
            S.wait(lambda c=c: 'Communications launch' in c.text(), 60, 'the Communications launch ' + c.side)
    log('Group Battle screen up')
    if ff:
        m.menu_speed(both, ff)
    m.mnap(0.8)
    S.wait(lambda: has(a, r'matching \d+ started'), 20, 'room creation (A)', lambda: S.press(a, 'cross'), 2.5)   # A: Create Room (Custom)
    log('A: room created')
    open_search(S, b)
    S.wait(lambda: has(b, r'match \d+ event 1 '), 25, 'B: the room is listed', None)
    log('B: room listed')
    m.mnap(0.25)
    # B: request entry. The request counts only while it stands: a repeat Cross that lands after the request went out
    # cancels it ("matching 1 cancel", event 5 on A), and A then started the group alone (tag2_rb_100 r1: "the battle
    # group (A start + YES)" timed out).
    def entry_standing():
        ev = re.findall(r'match \d+ event ([25]) ', a.text())   # 2 = an entry request, 5 = its cancel (hellos and the rest do not count)
        return bool(ev) and ev[-1] == '2'
    for _ in range(3):
        S.wait(entry_standing, 20, 'A: entry request', lambda: S.press(b, 'cross'), 2.5)
        time.sleep(1.0 + slack)
        if entry_standing():
            break
        log('B: the entry request was cancelled (a repeat press): requesting again')
    log('A: entry request in')
    S.press(a, 'up', 'cross')                                                                                           # A: Start Group Battle
    m.mnap(0.8)
    battle_group = r'joined group "\d+"'
    S.wait(lambda: has(a, battle_group) and has(b, battle_group), 20, 'the battle group (A start + YES)', lambda: has(a, battle_group) or S.press(a, 'cross'), 2.0)   # YES
    log('battle group formed')
    # Party Select: A takes Party A, B Party B (a lost press repeats until the party shows in the group line)
    # Party Select ("[PARTYSEL] up" / "party A n, party B m" from tagteam_menu.cpp's ready test): A takes Party A, B Party B (a lost press repeats until the counts show it)
    def counts(c):
        ms = re.findall(r'\[PARTYSEL\] (?:up:|now) party A (\d+), party B (\d+)', c.text())
        return (int(ms[-1][0]), int(ms[-1][1])) if ms else (-1, -1)
    S.wait(lambda: counts(a)[0] >= 0 and counts(b)[0] >= 0, 60, 'Party Select up')
    partysel_ready(S, m, both)
    log('Party Select up')
    m.mnap(0.5)

    def pick():
        if counts(a)[0] < 1:
            S.press(a, 'cross')
        if counts(b)[1] < 1:
            S.press(b, 'right', 'cross')
    pick()
    S.wait(lambda: counts(a)[0] >= 1 and counts(b)[1] >= 1 and counts(a)[1] >= 1 and counts(b)[0] >= 1, 40, 'Party A / Party B', pick, 3.0)
    log('A: Party A, B: Party B')
    S.shot('partyselect')
    tag = '[TTFMT]' in a.text() or menu_mode not in (None, 'plain') or 'tag team on' in a.text()
    if tag:
        S.wait(lambda: has(a, r'\[LOBBY\] host: mode' + (r'|P \S+ state 37 ' if reentry else '')), 40, 'the setup screen (A)')   # (a second room: the lobby record is not restored again, the app trace says it)
    else:   # the plain Group Battle logs nothing there: the old walk's timing (A answers the retail format dialog with Tournament)
        time.sleep((6.0 + slack) * m.SCALE)
        S.press(a, 'cross')
        import xdev_test as x
        try:   # a copy tied to a headset's 72 Hz is still on its way to the dialog: the Cross is lost, press again
            S.wait(lambda: x.gb_state(a), 12, 'the setup screen (A)', lambda: S.press(a, 'cross'), 3.0)
        except RuntimeError:
            pass   # an older build logs no state line
    log('setup screen')
    S.shot('setup')
    try:   # the online 2v2 / 3v3 battle lobby opens by itself on the host (inline step): the walk closes it like the host would (Circle) before it goes on
        if no_inline_lobby('plain' if not tag else (menu_mode or 'team2')):   # plain / free-for-all have no inline lobby: no 25 s wait for it
            raise RuntimeError('no inline lobby in this mode (MP_INLINE_WAIT_OLD=1 waits)')
        S.wait(lambda: has(a, r'team lobby: the host.s Battle Lobby opens by itself'), 25, 'the inline lobby (A)')
        m.mnap(1.0)
        for pr in filter(None, os.environ.get('MP_LOBBY_EDIT', '').split(',')): S.press(a, pr, gap=0.5)   # the host edits the lobby live (e.g. 'down,right,right,right' = the STAGE row, 3 stages on) before closing it
        m.mnap(1.5)
        n0 = count(a, r'setup screen dialog closed'); (a.cmd('B %X %s' % (m.BTN['circle'], os.environ['MP_LOBBY_CLOSE_MS'])) if os.environ.get('MP_LOBBY_CLOSE_MS') else S.press(a, 'circle'))   # (MP_LOBBY_CLOSE_MS: a long Circle, as a thumb holds it; regression mp_team_lobby)
        S.wait(lambda: count(a, r'setup screen dialog closed') > n0, 8, 'the inline lobby closed (A)')
        log('inline lobby closed')
    except Exception as e:
        log('inline lobby step: %s' % e)
    # setup screen: the first slot -> Player Select -> the character -> YES; one Cross repeated until each copy logged its own row
    nrow = {c.side: count(c, r"is this player's own") for c in both}

    def own(c):
        return count(c, r"is this player's own") > nrow[c.side]
    if tag and not pick_old():   # both copies at once, each press timed by the copy's setup screen state (pick_fighters)
        pick_fighters(S, both, timeout=40)
    elif not tag and not pick_old():   # the plain Group Battle, timed by the same state lines (pick_plain)
        pick_plain(S, both, timeout=40)
    else:
        for c in both:   # the old walk's three Crosses with their gaps (a repeated Cross would reopen Player Select and pick a second fighter); a lost one repeats after 8 s
            for gap in (1.6, 1.2, 2.2):
                S.press(c, 'cross', gap=gap * m.SCALE)
        for c in both:
            if tag:   # (the plain Group Battle logs no player row: the gaps above are the old walk's)
                S.wait(lambda c=c: own(c), 40, 'the player row (%s)' % c.side, lambda c=c: S.press(c, 'cross'), 8)
    log('both copies picked their fighter')
    time.sleep(1.5 if pick_old() or not tag else 0.5)
    S.shot('before_enter')
    import xdev_test as x
    x.lobby_down(both, S.shots, 60 * m.SCALE)
    for c in both:
        S.press(c, 'cross')                                                                                              # Enter Battle
    end = time.time() + 90 * m.SCALE
    while time.time() < end:                                                                                              # "Next" on the opponent pages until the lock-step runs
        busy = [c for c in both if not any(x in c.text() for x in m.IN_BATTLE)]
        if not busy:
            m.fight_speed(both)
            log('in the lock-step battle')
            return
        m.mnap(1.5)
        for c in busy:
            c.press('cross', gap=0.1)
    raise RuntimeError('the battle never started')


def walk_fast_n(m, cs, mode, shots=None, ff=None, rights=None):
    """The fast start for N >= 2 copies (tag modes team2 / team3 / ffa: 3-4 humans = Group Battle / free-for-all): cs[0] creates the room, the others join one
    after the other, each takes a party (xdev_test.PARTY_B join Party B), everybody picks a fighter, the parties are filled with CPU rows and Enter Battle is pressed
    (xdev_test.fill_parties / lobby_enter, the rig the real-device test uses, driven by each copy's log). Returns once every copy is in the lock-step battle.
    rights (plain only): {side: Rights in Player Select}; every copy then picks at once (pick_plain) instead of one after the other with fixed gaps."""
    import xdev_test as x
    m.SCALE = m.load_scale()
    if ff is None:
        ff = int(os.environ.get('MP_FF', '10'))
    a = cs[0]
    S = Steps(m, cs, ff, shots)
    t0()
    for c in cs:
        m.wait(lambda c=c: 'Debug socket listening' in c.text(), 90, 'debug socket ' + c.side)
    for c in cs:
        S.wait(lambda c=c: 'Communications launch' in c.text(), 60, 'the Communications launch ' + c.side)
    log('Group Battle screen up (%d copies)' % len(cs))
    if ff:
        m.menu_speed(cs, ff)
    m.mnap(0.8)
    S.wait(lambda: has(a, r'matching \d+ started'), 20, 'room creation (A)', lambda: S.press(a, 'cross'), 2.5)
    if mode == 'ffa' and os.environ.get('MP_FFA_MENU'):   # the free-for-all's own online players screen: mp_menus walks it
        import mp_menus, argparse   # (joins, battle group, players screen, picks, one CPU team, DONE / READY, the Battle Lobby, until every copy is in the battle)
        fa = mp_menus.parser().parse_args(['--work', '-', '--out', '-', '--mode', 'ffa'])
        fa.cpus = int(os.environ.get('MP_FFA_CPUS', '1')); fa.result = False; fa.ff = 0; fa.post_cross = 0; fa.secs = 0
        try:   # (the preset lobby can skip the Mode Select; when it opens, take the free-for-all row by name)
            mp_menus.host_pick_mode(a, S, shots, 'ffa', wait=15)
        except RuntimeError as ex:
            log('no Mode Select: %s' % ex)
        mp_menus.ffa_flow(fa, cs, S, shots)
        return
    for i, c in enumerate(cs[1:], 1):
        open_search(S, c)
        S.wait(lambda c=c: has(c, r'match \d+ event 1 '), 25, 'the room is listed (%s)' % c.side)
        m.mnap(0.25)
        S.wait(lambda i=i: count(a, r'match \d+ event 2 ') >= i, 20, 'entry request (%s)' % c.side, lambda c=c: S.press(c, 'cross'), 2.5)
        log('%s joined the room' % c.side)
    m.shot(a, shots, 'room')
    m.mnap(1.0)
    S.press(a, 'up', 'cross')
    m.mnap(0.8)
    battle_group = r'joined group "\d+"'
    S.wait(lambda: all(has(c, battle_group) for c in cs), 30, 'the battle group', lambda: has(a, battle_group) or S.press(a, 'cross'), 2.0)   # (not once the host is in: his players screen is up then, 29 Dec: a Cross closed the lobby and opened the picker)
    log('battle group formed')

    def counts(c):
        ms = re.findall(r'\[PARTYSEL\] (?:up:|now) party A (\d+), party B (\d+)', c.text())
        return (int(ms[-1][0]), int(ms[-1][1])) if ms else (-1, -1)
    S.wait(lambda: all(counts(c)[0] >= 0 for c in cs), 60, 'Party Select up')
    partysel_ready(S, m, cs)
    m.mnap(0.5)

    for i, c in enumerate(cs):   # one copy after the other: the group counts show it (a copy sees the others' choices, so its own is the (i+1)th)
        press = lambda c=c, i=i: S.press(c, *(['right'] if i in x.PARTY_B else []), 'cross')
        press()
        S.wait(lambda c=c, i=i: sum(counts(c)) >= i + 1, 30, 'Party choice (%s)' % c.side, press, 3.0)
    S.wait(lambda: all(sum(counts(c)) >= len(cs) for c in cs), 40, 'every copy in a party')
    want_b = sum(i in x.PARTY_B for i in range(len(cs)))
    if counts(a)[1] != want_b:   # an empty Party B is the CPU party: the Battle Lobby does not open by itself then, and the walk stood there for minutes
        raise RuntimeError('Party B has %d player(s), wanted %d: a Right press was lost' % (counts(a)[1], want_b))
    log('parties chosen')
    plain = mode == 'plain'   # the plain (non-tag) Group Battle with 3-4 humans (retail watchers, issue #194): it logs no setup-screen / player-row line, so the old walk's gaps are used
    if plain:
        time.sleep(6.0 * m.SCALE)
        S.press(a, 'cross')   # A answers the retail format dialog with Tournament
        time.sleep(4.0 * m.SCALE)
    else:
        S.wait(lambda: has(a, r'\[LOBBY\] host: mode'), 40, 'the setup screen (A)')
    log('setup screen')
    try:   # the online 2v2 / 3v3 battle lobby opens by itself on the host (inline step): the walk closes it like the host would (Circle) before it goes on
        if no_inline_lobby(mode):   # plain / free-for-all have no inline lobby: no 25 s wait for it
            raise RuntimeError('no inline lobby in this mode (MP_INLINE_WAIT_OLD=1 waits)')
        S.wait(lambda: has(a, r'team lobby: the host.s Battle Lobby opens by itself'), 25, 'the inline lobby (A)')
        m.mnap(1.0)
        for pr in filter(None, os.environ.get('MP_LOBBY_EDIT', '').split(',')): S.press(a, pr, gap=0.5)   # the host edits the lobby live (e.g. 'down,right,right,right' = the STAGE row, 3 stages on) before closing it
        m.mnap(1.5)
        n0 = count(a, r'setup screen dialog closed'); (a.cmd('B %X %s' % (m.BTN['circle'], os.environ['MP_LOBBY_CLOSE_MS'])) if os.environ.get('MP_LOBBY_CLOSE_MS') else S.press(a, 'circle'))   # (MP_LOBBY_CLOSE_MS: a long Circle, as a thumb holds it; regression mp_team_lobby)
        S.wait(lambda: count(a, r'setup screen dialog closed') > n0, 8, 'the inline lobby closed (A)')
        log('inline lobby closed')
    except Exception as e:
        log('inline lobby step: %s' % e)
    own = lambda c: count(c, "is this player's own")
    if not plain and not pick_old():   # every copy at once, each press timed by its setup screen state (pick_fighters); copy i moves i places right in Player Select as before
        pick_fighters(S, cs, rights={c.side: i for i, c in enumerate(cs)}, timeout=90)
    for i, c in enumerate(cs if not plain and pick_old() else []):   # one copy at a time, each step confirmed by the log (a slow copy loses presses made while its picker loads)
        n0 = own(c)
        for attempt in range(5):
            S.press(c, 'cross', gap=0.5)
            time.sleep((2.5 + 2 * attempt) * m.SCALE)
            if i:
                S.press(c, *(['right'] * i), gap=0.4)
            S.press(c, 'cross', gap=1.5)
            m.mnap(1.5)
            S.press(c, 'cross', gap=0.5)
            try:
                m.wait(lambda: own(c) > n0, 10 + 8 * attempt, 'pick registered ' + c.side)
                break
            except RuntimeError:
                m.shot(c, shots, 'pickfail')
        else:
            raise RuntimeError('copy %s never registered its character pick' % c.side)
        m.mnap(1.0)
    if plain and rights:
        pick_plain(S, cs, timeout=120, rights=rights)
    elif plain:
        for i, c in enumerate(cs):   # one copy after the other: Cross (first free slot of the copy's party), the picker, Right x its row, Cross, Cross
            S.press(c, 'cross', gap=1.6 * m.SCALE)
            time.sleep(2.5 * m.SCALE)
            if i // 2:
                S.press(c, *(['right'] * (i // 2)), gap=0.4)
            S.press(c, 'cross', gap=1.5 * m.SCALE)
            m.mnap(1.5)
            S.press(c, 'cross', gap=0.5)
            time.sleep(2.0 * m.SCALE)
    log('fighters picked')
    if os.environ.get('MP_LOBBY_TEAMS_UI'):   # the host sets the team layout through the Battle Lobby's TEAMS row: MP_LOBBY_TEAMS_UI = the presses made while editing the seats,
        # e.g. "down,left,down,left,left" (Select opens the lobby, Up = the TEAMS row (last), Cross edits, Select twice closes); screenshots 'lobby', 'lobby_edit' and 'lobby_teams' on the host
        m.mnap(1.0)
        S.press(a, 'select'); time.sleep(1.5 * m.SCALE); m.shot(a, shots, 'lobby')
        S.press(a, 'up', gap=0.4); S.press(a, 'cross', gap=0.4); time.sleep(0.8 * m.SCALE); m.shot(a, shots, 'lobby_edit')
        for pr in os.environ['MP_LOBBY_TEAMS_UI'].split(','):
            S.press(a, pr, gap=0.4)
        time.sleep(0.8 * m.SCALE); m.shot(a, shots, 'lobby_teams')
        n_closed = count(a, r'setup screen dialog closed')
        for _ in range(4):   # Circle (leaves the seat editor), Circle (closes the lobby): repeated until the log says the dialog is closed
            S.press(a, 'select', gap=0.6 * m.SCALE)   # (Select, not Circle: a Circle that closes the lobby also reaches the retail screen below, which asks "Disconnect from wireless?")
            time.sleep(1.2 * m.SCALE)
            if count(a, r'setup screen dialog closed') > n_closed:
                break
        time.sleep(1.5 * m.SCALE)
        for c in cs[1:]:
            m.shot(c, shots, 'member_panel')
        m.shot(a, shots, 'setup_teams')
        log('team layout set through the lobby')
    if os.environ.get('MP_FILL_PARTIES') == '1':   # (the real-device rig's 5-row parties: minutes of presses; off here)
        x.fill_parties(cs, shots)
    import threading
    done = threading.Event()

    def nexter():   # the opponent-info pages after Enter Battle wait for Cross ("Next"): a copy whose battle setup started (POOLGEN) and is not linked yet gets one
        while not done.wait(3.0):
            for c in cs:
                if count(c, r'\[POOLGEN\] match') > 0 and not x.in_battle(c):
                    try:
                        c.cmd('B %X 120' % m.BTN['cross'])
                    except OSError:
                        pass
    th = threading.Thread(target=nexter, daemon=True)
    th.start()
    try:
        if plain:
            for c in cs:
                m.shot(c, shots, 'plain_before_enter')
            for i, c in enumerate(cs):   # a copy's cursor starts on its own row (1st + its slot in the party): Enter Battle is 5 rows down from the 1st
                S.press(c, *(['down'] * (5 - i // 2)), gap=0.3)
            for c in cs[1:] + cs[:1]:
                S.press(c, 'cross')
                m.mnap(1.0)
            end = time.time() + 120 * m.SCALE
            while not all(x.in_battle(c) for c in cs):
                if time.time() > end:
                    for c in cs:
                        m.shot(c, shots, 'plain_stuck')
                    raise RuntimeError('the battle never started (plain)')
                m.mnap(1.5)
        else:
            x.lobby_enter(cs, shots)
    finally:
        done.set()
    m.fight_speed(cs)
    log('in the lock-step battle')


def forfeit_stall(m, cs, stall, out):
    """Issue #194 repro: the fight ends the natural way (env PSPRECOMP_NETLINK_TEST_KO=<frame> sets both fighters' HP to 1, the pad exercise lands a hit) while the last copy (a watcher
    in the first round) is stopped (SIGSTOP) for `stall` seconds, i.e. it is behind and still holds frames of the fight when the fighters' LEAVE arrives. Then every copy runs on and the
    watcher's log is checked; returns 1 when the watcher quit the battle early ('battle ends at frame N: the fighters left the battle')."""
    import signal, threading
    import xdev_test as x
    w = cs[-1]
    pg = os.getpgid(w.proc.pid)
    n0 = len(re.findall(r'battle ends at frame', w.text()))
    log('the fighters play on for %.1f s (the watcher %s is slowed with PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS in --env)' % (stall, w.side))
    x.exercise_all(cs[:2] + cs[2:-1], stall)
    m.mnap(15)
    quit_ = re.findall(r'\[NETLINK\] battle ends at frame \d+: [^\n]*', w.text())[n0:]
    ended = [re.findall(r'\[NETLINK\] battle ends at frame \d+: [^\n]*', c.text()) for c in cs]
    m.shot(w, out, 'watcher_after'); m.shot(cs[0], out, 'A_after')
    log('fighters ended: %s' % ended[:2])
    log('watcher %s: %s' % (w.side, quit_[0] if quit_ else 'no early quit (it played the fight out)'))
    return 1 if quit_ else 0


def main(argv):
    import mp_test as m
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--work-b')
    ap.add_argument('--n', type=int, default=2, help='copies (3-4: Group Battle / free-for-all with more humans; tag modes only)')
    ap.add_argument('--mode', choices=sorted(LOBBY), default='plain')
    ap.add_argument('--secs', type=float, default=40)
    ap.add_argument('--ff', type=int, default=10, help='menus at N x real time until the battle (0 = real time)')
    ap.add_argument('--out', default=os.path.join(os.getcwd(), 'mp_fast_out'))
    ap.add_argument('--env', default='')
    ap.add_argument('--env-a', default='', help='extra env for copy A only (K=V ...)')
    ap.add_argument('--shots', action='store_true')
    ap.add_argument('--post-cross', type=float, default=0, help='after the fight: press Cross on every copy every 3 s for this long (the result screens and the way back), then a screenshot of each')
    ap.add_argument('--forfeit-stall', type=float, default=0, help='plain, 3-4 copies (issue #194): the last copy (a watcher) is slowed (env PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS) while the fighters play this many seconds and PSPRECOMP_NETLINK_TEST_KO=<frame> ends their fight; exit 1 when the watcher quit the battle early')
    ap.add_argument('--slot', type=int, default=0, help='port slot: debug ports 9760 + 8N, UDP 49600 + 64N')
    ap.add_argument('--keep', action='store_true')
    ap.add_argument('--kill-b', type=float, default=0, help='plain 2-copy: kill copy B after N s of fighting (a lost peer), then watch A for 25 s (bug: frozen screen after a lost peer)')
    ap.add_argument('--net', choices=('lan', 'pro'), default='lan', help='pro = through a pro adhoc server, PPSSPP-compatible transport (mp_test.pro_env)')
    ap.add_argument('--pro-server', default=None, help='--net pro: an existing server host:port (PPSSPP\'s built-in one) instead of tools/pro_adhoc_server.py')
    a = ap.parse_args(argv)
    out = os.path.abspath(os.path.expanduser(a.out))
    os.makedirs(out, exist_ok=True)
    work = os.path.abspath(os.path.expanduser(a.work))
    workb = os.path.abspath(os.path.expanduser(a.work_b or a.work))
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    LOGF[0] = os.path.join(out, 'harness.log')
    m.configure_fast(a.mode)
    udp = 49600 + 64 * a.slot
    names = 'ABCDEFGH'[:a.n]
    for k, s in enumerate(names):
        m.PORT[s] = 9760 + 8 * a.slot + k
    ports = [udp + 8 * k for k in range(a.n)]
    cs = []
    for k, s in enumerate(names):
        peers = ','.join('127.0.0.1:%d' % p for q, p in enumerate(ports) if q != k)
        e = {'PSPRECOMP_ADHOC_SPAN': '4', 'PSPRECOMP_ADHOC_PORT': str(ports[k]), 'PSPRECOMP_ADHOC_PEERS': peers, **(m.pro_env(k, out, server=a.pro_server, **({} if a.pro_server else {'port': 27312 + a.slot, 'net': a.slot})) if a.net == 'pro' else {}), **kv(a.env), **(kv(a.env_a) if k == 0 else {})}
        if k == 0:
            e.setdefault('MP_FILL', '1')   # (--env-a MP_FILL= : the host's CPU fill off, so a Team battle has no partners)
        cs.append(m.Copy(s, work if k != 1 else workb, out, e))
    srv = m.start_pro_server(out, 27312 + a.slot) if a.net == 'pro' and not a.pro_server else None
    try:
        for c in cs:
            c.start()
            m.mnap(0.4)
        if a.n == 2:
            walk_fast(m, cs[0], cs[1], 0.0, a.mode if a.mode != 'plain' else None, out if a.shots else None, a.ff)
            m.exercise(cs[0], cs[1], a.kill_b or a.secs, m.ANGLE_MOVES + m.MOVES if os.environ.get('MP_ANGLE_MOVES') else m.MOVES)
            if a.kill_b:
                import signal
                os.killpg(cs[1].proc.pid, signal.SIGKILL)
                m.mnap(45)
                m.shot(cs[0], out, 'after_loss')
        else:
            walk_fast_n(m, cs, a.mode, out if a.shots else None, a.ff)
            import xdev_test as x
            x.exercise_all(cs, a.secs)
            if a.forfeit_stall:
                return forfeit_stall(m, cs, a.forfeit_stall, out)
        if a.post_cross:
            if os.environ.get('MP_FC_GATE'):   # debug: FIRSTCALL gate (PSPRECOMP_FIRSTCALL=<addr>:<file> in --env-a) on from here for copy A
                cs[0].cmd('W %s 01' % os.environ['MP_FC_GATE'])
            t_end = time.time() + a.post_cross
            while time.time() < t_end:
                for c in cs:
                    S_press = getattr(m, 'press_c', None)
                    c.press('cross', gap=0.1)
                m.mnap(3)
                if os.environ.get('MP_POST_SHOTS'):
                    for c in cs: m.shot(c, out, 'pc%03d_%s' % (int(time.time() - t_end + a.post_cross), c.side))
            for c in cs:
                m.shot(c, out, 'post_' + c.side)
        m.mnap(11)
        for c in cs:
            print(m.stats(c))
        return 1 if any(m.desynced(c) for c in cs) else 0
    finally:
        if not a.keep:
            for c in cs:
                c.stop()
            m.stop_proc(srv)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
