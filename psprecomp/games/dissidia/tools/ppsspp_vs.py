#!/usr/bin/env python3
"""ppsspp_vs.py - this game (side A, pro mode, Extras OFF, pad link off = retail exchange) against a real PPSSPP in a Group Battle 1v1.

Needs a running PPSSPP (tools/ppsspp_run.sh) sitting on the Group Battle main screen of Communications Mode (use `nav` once from the autosave notice),
with its built-in pro adhoc server (127.0.0.1:27312) on; this host's other loopback address 127.0.0.2 is ours (PPSSPP maps datagram source IPs to players).
  ppsspp_vs.py nav [--port-file F]                     PPSSPP: autosave notice -> load the save -> Communications Mode -> Group Battle (fixed delays)
  ppsspp_vs.py run --work W --out DIR [--secs 30] [--trace] [--env K=V ...]
        ours: fast boot to the Group Battle screen, creates the room; PPSSPP searches + requests entry; ours starts the group and picks Party A,
        PPSSPP Party B; both pick the first fighter and Enter Battle; then `--secs` of inputs on both (stick / buttons).  --trace: PSPRECOMP_RETAIL_TRACE=1
        on ours (compare with `ppsspp_trace.py trace` run beside it).  Leaves ours running; stop it with `stop`.
        --pp-host: PPSSPP creates the room and is Party A, ours searches / requests entry.  --chords: R+Square / R+Triangle / R+Cross every ~4 s on both sides.
        --ex-fill: sets both fighters' EX gauge full on both sides (each side's own addresses) a few times, so the chords start EX Mode.  Do not use --shots (reading
        VRAM through the debugger stalls PPSSPP in a fight, and ours with it).  Restart PPSSPP (and `nav`) between runs: its built-in adhoc server hangs on a stale client.
  ppsspp_vs.py look [btn ...]                          PPSSPP: tap buttons / wait (wSEC), save /tmp/look.png (both VRAM buffers)
  ppsspp_vs.py stop --out DIR                          stop ours (the pids in DIR/pids)
"""
import argparse, os, re, signal, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
BTN = {'select': 0x1, 'start': 0x8, 'up': 0x10, 'right': 0x20, 'down': 0x40, 'left': 0x80, 'l': 0x100, 'r': 0x200, 'triangle': 0x1000, 'circle': 0x2000, 'cross': 0x4000, 'square': 0x8000}
DEF_PORT_FILE = os.path.expanduser('~/dissidia/proadhoc_out/vs/port.txt')


def pp(port_file):
    from ppsspp_ws import PP
    return PP(int(open(port_file).read()))


def tap(p, *names, gap=0.5, wait=0.0):
    from ppsspp_ws import tap as t
    for n in names:
        t(p, n, 4)
        time.sleep(gap)
    time.sleep(wait)


def nav(a):
    p = pp(a.port_file)
    tap(p, 'cross', wait=24)                 # autosave notice (the title menu comes ~20 s later; an early Cross opens Extras)
    tap(p, 'cross', wait=6)                  # LOAD GAME
    tap(p, 'cross', wait=10)                 # the slot -> load completed
    tap(p, 'circle', wait=6)                 # start menu
    tap(p, 'down', 'down', 'cross', wait=4)  # Communications Mode
    tap(p, 'down', 'cross', wait=8)          # Group Battle
    print('nav done (check with: look)')


def look(a):
    from ppsspp_ws import fb2
    from PIL import Image
    p = pp(a.port_file)
    for b in a.buttons:
        if b.startswith('w'):
            time.sleep(float(b[1:]))
        else:
            tap(p, b)
    fb2(p, '/tmp/lk')
    x, y = Image.open('/tmp/lk_a.png'), Image.open('/tmp/lk_b.png')
    c = Image.new('RGB', (960, 272)); c.paste(x, (0, 0)); c.paste(y, (480, 0)); c.save('/tmp/look.png')
    print('/tmp/look.png')


def _readers(p):
    import base64, struct, socket, mp_test as m
    def pu(a):
        return struct.unpack('<I', base64.b64decode(p.call('memory.read', address=a, size=4, timeout=20)['base64']))[0]
    def ou(a):
        with socket.create_connection(('127.0.0.1', m.PORT['A']), timeout=15) as sk:
            sk.sendall(b'R %X 4\n' % a); f = sk.makefile('rb'); f.readline(); return struct.unpack('<I', f.read(4))[0]
    def pw(a, v):
        p.call('memory.write', address=a, base64=base64.b64encode(struct.pack('<I', v)).decode())
    def ow(a, v):
        with socket.create_connection(('127.0.0.1', m.PORT['A']), timeout=15) as sk:
            sk.sendall(b'W %X %s\n' % (a, struct.pack('<I', v).hex().encode())); sk.makefile('rb').readline()
    return pu, ou, pw, ow


def _fighters(rd):
    """(fighter, EX gauge address, EX flag byte) of both fighters, read through rd (actor addresses differ between the two machines)."""
    bo = rd(0x089D6A10); out = []
    for k in (0x38, 0x3C):
        f = rd(bo + k); st = rd(f + 0x52C)
        g = (st if 0x08000000 <= st < 0x0C000000 else f + 0x52C) + 0x18
        out.append((f, g, rd(f + 0x5B0) >> 16 & 0xFF, rd(g)))
    return out


def ex_fill(A, p, tag=''):
    """Both fighters' EX gauge (status +0x18, status = fighter +0x52C) to 10000.0 on both sides (each side's own addresses), so R+Square starts EX Mode on both."""
    pu, ou, pw, ow = _readers(p)
    fp, fo = _fighters(pu), _fighters(ou)
    for (f, g, fl, v), w in ((x, pw) for x in fp):
        w(g, 0x461C4000)
    for (f, g, fl, v), w in ((x, ow) for x in fo):
        w(g, 0x461C4000)
    print(tag, *['%s fighter %08X gauge@%08X was %08X exflag %02X' % (n, f, g, v, fl) for n, L in (('pp', fp), ('ours', fo)) for (f, g, fl, v) in L], sep='\n  ')


def ex_fill_check(A, p):
    pu, ou, pw, ow = _readers(p)
    print('ex check: pp', [('%02X' % x[2], '%08X' % x[3]) for x in _fighters(pu)], 'ours', [('%02X' % x[2], '%08X' % x[3]) for x in _fighters(ou)])


def run(a):
    import mp_test as m
    out = os.path.abspath(a.out); os.makedirs(out, exist_ok=True)
    m.configure_fast(None)
    env = m.pro_env(0, out, server=a.server)
    env.pop('PSPRECOMP_PRO_EXT', None)
    env.update({'PSPRECOMP_PRO_EXT': '0'})
    if not a.link_default:
        env['PSPRECOMP_NET_LINK'] = '0'
    else:
        env.pop('PSPRECOMP_NET_LINK', None)
    if a.trace:
        env['PSPRECOMP_RETAIL_TRACE'] = '1'
    env.update(dict(x.split('=', 1) for x in a.env))
    A = m.Copy('A', os.path.abspath(a.work), out, env)
    A.start()
    open(os.path.join(out, 'pids'), 'w').write(str(A.proc.pid))
    p = pp(a.port_file)

    def waitlog(pat, t, what):
        end = time.time() + t * a.scale
        while time.time() < end:
            if re.search(pat, A.text()):
                return
            time.sleep(0.3)
        raise SystemExit('timeout: ' + what)
    waitlog('Communications launch', 400, 'launch'); time.sleep(3)
    if a.pp_host:
        # PPSSPP creates the room, ours searches + requests entry; PPSSPP is Party A + picks the format, ours Party B
        tap(p, 'cross'); time.sleep(6 * a.scale); print('room (PPSSPP)')
        A.cmd('B 40 120'); time.sleep(0.8); A.cmd('B 40 120'); time.sleep(0.8); A.cmd('B 4000 120'); time.sleep(6 * a.scale)
        A.cmd('B 4000 120'); time.sleep(5 * a.scale); print('entry requested')
        tap(p, 'up'); tap(p, 'cross', wait=2); tap(p, 'cross'); waitlog(r'PARTYSEL\] up', 60, 'party select'); print('party select'); time.sleep(1.5)
        tap(p, 'cross', wait=1.5); A.cmd('B 20 120'); time.sleep(0.8); A.cmd('B 4000 120'); waitlog(r'party A 1, party B 1', 30, 'parties'); print('parties set')
        time.sleep(20 * a.scale); tap(p, "cross"); time.sleep(12 * a.scale)      # the timer, then the battle format (Tournament) on PPSSPP
        for g in (3.0, 3.0, 4.0):
            A.cmd('B 4000 120'); tap(p, 'cross'); time.sleep(g * a.scale)
        time.sleep(1.5)
        for _ in range(5):
            A.cmd('B 40 120'); tap(p, 'down')
        A.cmd('B 4000 120'); tap(p, 'cross'); print('enter battle')
    else:
        A.cmd('B 4000 120'); waitlog(r'matching \d+ started', 40, 'room'); print('room')
        tap(p, 'down', 'down', 'cross'); time.sleep(6 * a.scale)
        tap(p, 'cross'); waitlog(r'match \d+ event 2 ', 40, 'entry request'); print('entry request'); time.sleep(1.5)
        A.cmd('B 10 120'); time.sleep(0.4); A.cmd('B 4000 120'); time.sleep(2); A.cmd('B 4000 120')
        waitlog(r'PARTYSEL\] up', 60, 'party select'); print('party select'); time.sleep(1.5)
        A.cmd('B 4000 120'); time.sleep(1.5); tap(p, 'right', 'cross'); waitlog(r'party A 1, party B 1', 30, 'parties'); print('parties set')
        time.sleep(16 * a.scale); A.cmd('B 4000 120'); time.sleep(12 * a.scale)      # the battle format (Tournament)
        for g in (3.0, 3.0, 4.0):                                                        # first slot -> Player Select -> fighter -> YES, both sides
            A.cmd('B 4000 120'); tap(p, 'cross'); time.sleep(g * a.scale)
        time.sleep(1.5)
        for _ in range(5):
            A.cmd('B 40 120'); tap(p, 'down')
        A.cmd('B 4000 120'); tap(p, 'cross'); print('enter battle')
    for _ in range(60):
        time.sleep(2)
        if 'GE_3D_STATS' in A.text():
            break
        A.cmd('B 4000 120'); tap(p, 'cross')
    print('in battle (our 3D)'); time.sleep(8 * a.scale)
    om = ['A 255 128 900', 'B 8000 150', 'A 128 0 700', 'B 2000 150', 'B 0 128 600', 'B 4000 150', 'B 1000 150', 'A 128 255 800', 'B 8000 150', 'B 2000 150', 'A 255 255 500', 'B 2000 150']
    pm = [('a', 1.0, 0.0), ('b', 'square'), ('a', 0.0, -1.0), ('b', 'cross'), ('a', -1.0, 0.0), ('b', 'triangle'), ('b', 'circle'), ('a', 0.0, 1.0), ('b', 'square'), ('a', 1.0, 1.0), ('b', 'cross'), ('b', 'square')]
    exdone = False; done_at = set()
    end, i = time.time() + a.secs, 0
    while time.time() < end:
        A.cmd(om[i % len(om)]); mv = pm[(i + 3) % len(pm)]
        if mv[0] == 'a':
            p.send(dict(event='input.analog.send', x=mv[1], y=mv[2], stick='left'))
        else:
            p.send(dict(event='input.buttons.press', button=mv[1], duration=5))
        if a.ex_fill and i in (4, 100, 190) and i not in done_at:
            done_at.add(i); ex_fill(A, p, 'ex gauge fill'); exdone = True
        if a.ex_fill and exdone and i in (10, 24, 40, 60, 106, 120, 135):
            try:
                ex_fill_check(A, p)
            except Exception as e:
                print('ex check failed', repr(e)[:80])
        if a.chords and i % 6 == 5:           # R+Square (EX Mode when the gauge is full), R+Triangle (dash), R+Cross (dodge) on both sides
            ch = [('rtrigger', 'square', 0x8200), ('rtrigger', 'triangle', 0x1200), ('rtrigger', 'cross', 0x4200)][(i // 6) % 3]
            A.cmd('B %x 150' % ch[2])
            p.send(dict(event='input.buttons.press', button=ch[0], duration=6)); p.send(dict(event='input.buttons.press', button=ch[1], duration=6))
        time.sleep(0.7); i += 1
        if a.shots and i % a.shots == 0:
            try:
                from ppsspp_ws import fb2
                fb2(p, os.path.join(out, 'shot_%03d' % i))
            except Exception as e:
                print('shot failed', e)
    p.send(dict(event='input.analog.send', x=0.0, y=0.0, stick='left'))
    print('exercised %d input steps; run `look` to see whether PPSSPP shows "Network sync failed"' % i)


def stop(a):
    try:
        os.killpg(int(open(os.path.join(a.out, 'pids')).read()), signal.SIGTERM)
    except (OSError, ValueError):
        pass


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    for n in ('nav', 'look', 'run', 'stop'):
        s = sub.add_parser(n)
        s.add_argument('--port-file', default=DEF_PORT_FILE)
        if n == 'look':
            s.add_argument('buttons', nargs='*')
        if n in ('run', 'stop'):
            s.add_argument('--out', required=True)
        if n == 'run':
            s.add_argument('--work', required=True)
            s.add_argument('--secs', type=float, default=30)
            s.add_argument('--server', default='127.0.0.1:27312')
            s.add_argument('--scale', type=float, default=1.0, help='multiply the open-loop waits (a slow PPSSPP: interpreter core)')
            s.add_argument('--trace', action='store_true')
            s.add_argument('--link-default', action='store_true', help='do not set PSPRECOMP_NET_LINK=0 for ours: the user\'s situation (retail mode must keep the pad link off by itself)')
            s.add_argument('--chords', action='store_true', help='also R+Square / R+Triangle / R+Cross chords every ~4 s on both sides')
            s.add_argument('--pp-host', action='store_true', help='PPSSPP hosts the room (default: ours hosts)')
            s.add_argument('--ex-fill', action='store_true', help='after a few steps set both fighters EX gauge full on both sides (chords then start EX Mode)')
            s.add_argument('--shots', type=int, default=0, help='save PPSSPP VRAM screenshots every N input steps')
            s.add_argument('--env', nargs='*', default=[])
    a = ap.parse_args()
    {'nav': nav, 'look': look, 'run': run, 'stop': stop}[a.cmd](a)
