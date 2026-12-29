#!/usr/bin/env python3
"""mp_fast.pick_fighters must not press Circle when the fighter was taken between two reads of the log (29 Dec, mp_rb_hpb_frame: Circle on the list opened
the question whether to leave, which took every later press). No game: a copy whose log grows by one line with every read."""
import types
import mp_fast

LIST, OPEN = '[TTGB] setup screen 0: column 0 row 0 state 7\n', '[TTGB] setup screen 0: column 0 row 0 state 5\n'
OWN = "[TTCPU] row 1 (char 31) is this player's own\n"


def run(start):
    """The picker is open for `start` reads, then the list is back and the fighter taken. Returns the presses."""
    lines, reads, pressed = [LIST] + [OPEN] * start + [LIST + OWN], [0], []

    def text():
        reads[0] += 1
        return ''.join(lines[:reads[0]])
    c = types.SimpleNamespace(side='B', text=text)
    S = types.SimpleNamespace(m=types.SimpleNamespace(SCALE=1.0), press=lambda c, *n, gap=0: pressed.extend(n))
    mp_fast.pick_fighters(S, [c], timeout=5.0)
    return pressed


mp_fast.log = lambda *a: None
for n in range(1, 10):
    assert 'circle' not in run(n), 'Circle pressed on the list (picker open for %d reads)' % n
print('ok')
