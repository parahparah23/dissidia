#!/usr/bin/env python3
"""Watch mode end to end, event driven (no menu walk, docs/watch-mode.md "Testing"): a local spectator server with one recording, the game's own start menu
opens Communications > Watch by itself (PSPRECOMP_TEST_FAST_WATCH), the match plays, is left, and a normal fight follows in the same run.
Hidden, muted, nice 19; ~40 s. Nothing leaves this machine.

  watch_test.py --work W RECORDING.dspcrec [--out DIR] [--seconds 8]      (a recording: tools/replay_convert.py, or PSPRECOMP_SPECTATE_RECORD)
  watch_test.py --work W RECORDING.dspcrec --compare [--from TICK]        the match is watched to its end, recorded again and compared with its source, tick by tick
  watch_test.py --work W RECORDING.dspcrec --live [--seconds 30]          the recording is published to the local server as it runs, and joined while it is live

With more than two fighters the camera also goes once through all of them (Triangle), a picture each.
"""
import argparse, json, os, re, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time, urllib.request
HERE = os.path.dirname(os.path.abspath(__file__)); TOOLS = os.path.join(HERE, '..', '..', '..', 'tools'); sys.path[:0] = [HERE, TOOLS, os.path.join(TOOLS, 'spectate_server')]
import replay_convert as RC
import schema as S
import spectate_server as SS

FIELDS = ('x', 'y', 'z', 'yaw', 'script', 'motion', 'mtime', 'hp', 'brv', 'ex', 'assist', 'flags', 'target')
F_OUT = 0x80


def as_replay(blob):
    """The server takes recordings of Battle Replay saves only. A recording of a fight as it was fought (PSPRECOMP_SPECTATE_RECORD, how a match with more than two
    fighters is recorded: no save holds one) gets the replay entry in its header here, and an end if the game was stopped before the fight was over."""
    out, o, real, at, d, head, last = [blob[:8]], 8, S.parse_details, [], None, None, 0
    def spy(p, r, fighters): at.append(r.o); return real(p, r, fighters)
    S.parse_details = spy
    try:
        while o + 4 <= len(blob):
            n, = struct.unpack_from('<I', blob, o); raw = blob[o + 4:o + 4 + n]; o += 4 + n
            if len(raw) < n: break
            d = S.parse_datagram(raw)
            if d['type'] == S.T_TICKS: first, k = struct.unpack_from('<IB', d['payload']); last = first + k - 1
            if d['type'] == S.T_HEADER:
                p = d['payload']; at.clear(); h = S.parse_header(p); head = (d, h)
                if at and not (h.get('details') or {}).get('replay'):
                    body = b'\x01' + struct.pack('<I', 0) + S.enc_str('test')
                    raw = S.make_datagram(b'', d['type'], d['pid'], d['match_id'], d['seq'], p[:at[0]] + bytes([p[at[0]] + 1]) + p[at[0] + 1:] + b'\x03' + struct.pack('<H', len(body)) + body, d['flags'])
            out.append(struct.pack('<I', len(raw)) + raw)
    finally: S.parse_details = real
    if d['type'] != S.T_RESULT:
        end = {'end_kind': 1, 'winner_team': 0, 'end_tick': last, 'fighters': [dict(fid=f['fid'], hp_left=0, brv_left=0, ko_count=0, hp_dmg=0, brv_dmg=0, max_combo=0) for f in head[1]['fighters']], 'players': []}
        raw = S.make_datagram(b'', S.T_RESULT, d['pid'], d['match_id'], d['seq'] + 1, S.enc_result(end), d['flags']); out.append(struct.pack('<I', len(raw)) + raw)
    return b''.join(out)


def publish(blob, udp, cred, stop):
    """Sends a recording to the server as a playing game does: signed, 30 ticks a second."""
    tok, pid = bytes.fromhex(cred['token']), int(cred['publisher_id'], 16); o, t0, first, seq = 8, 0, None, 0
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as so:
        def send(typ, mid, payload, flags=0):
            nonlocal seq
            seq += 1; so.sendto(S.make_datagram(tok, typ, pid, mid, seq, payload, flags), ('127.0.0.1', udp))
        send(S.T_HELLO, 0, S.enc_hello('Test')); time.sleep(0.5)
        while o + 4 <= len(blob) and not stop.is_set():
            n, = struct.unpack_from('<I', blob, o); d = S.parse_datagram(blob[o + 4:o + 4 + n]); o += 4 + n
            if d['type'] == S.T_TICKS:
                t, = struct.unpack_from('<I', d['payload'])
                if first is None: first, t0 = t, time.time()
                time.sleep(max(0, t0 + (t - first) / 30 - time.time()))
            send(d['type'], d['match_id'], d['payload'], d['flags'])


def ticks_of(blob):
    """replay.bin -> (INFO, {tick: [fighter states]})"""
    o, info, st, out = 0, {}, [], {}
    while o + 4 <= len(blob):
        n, = struct.unpack_from('<I', blob, o); r = blob[o + 4:o + 4 + n]; o += 4 + n
        if r[0] == S.R_INFO: info = json.loads(r[1:])
        elif r[0] in (S.R_KEY, S.R_DELTA): t, _, st = S.apply_record(st, r, len(st)); out[t] = st
    return info, out


def compare(src, got, start=0):
    """The match and its watched copy -> what is wrong. The two may number the fighters differently: each one's best match is taken."""
    (si, a), (gi, b) = src, got
    on = lambda f: not f[11] & F_OUT
    key = lambda f: (f[4], f[6], f[0], f[2])
    probe = list(b)[len(b) // 4::max(1, len(b) // 60)]; best = (-1, 0)     # the copy's clock against the source's: the shift under which most fighters agree
    keys = {t: {key(f) for f in st if on(f)} for t, st in a.items()}
    for d in range(min(a) - max(b), max(a) - min(b) + 1): best = max(best, (sum(key(g) in keys[t + d] for t in probe if t + d in keys for g in b[t] if on(g)), d))
    d = best[1]; both = [t for t in b if t + d in a and t + d > start]; bad, who = [], {}
    for f in range(len(si['fighters'])):
        score = [(sum(f < len(a[t + d]) and g < len(b[t]) and on(a[t + d][f]) and key(a[t + d][f]) == key(b[t][g]) for t in both), -g) for g in range(len(gi['fighters'])) if g not in who.values()]
        if score and max(score)[0]: who[f] = -max(score)[1]
    need = [t for t in a if t >= start]
    if len(si['fighters']) == 2: need = need[:next((i for i, t in enumerate(need) if not all(f[7] for f in a[t])), len(need))]   # a KO ends it: the game's own finish
    print('compare: %d source ticks, %d in the copy, %d common (shift %d), fighters %s' % (len(need), len(b), len(both), d, who))
    for f, c in enumerate(si['fighters']):
        ts = [t for t in both if f < len(a[t + d]) and on(a[t + d][f])]
        if not ts: print('  fighter %d: never on the stage' % f); continue
        if f not in who: bad.append('fighter %d is not in the copy' % f); continue
        gone = {t for t in ts if who[f] >= len(b[t]) or not on(b[t][who[f]])}; ts = [t for t in ts if t not in gone]
        off = {k: [t + d for t in ts if abs(a[t + d][f][i] - b[t][who[f]][i]) > (8 if i < 3 else 0)] for i, k in enumerate(FIELDS) if k not in ('motion', 'flags', 'target')}
        print('  fighter %d (char %d): %d ticks on the stage, missing in %d%s; ' % (f, c['char'], len(ts) + len(gone), len(gone), ' (%d..%d)' % (min(gone) + d, max(gone) + d) if gone else '')
              + ', '.join('%s %s' % (k, '%d off (%s)' % (len(v), ' '.join(map(str, v[:4]))) if v else 'equal') for k, v in off.items()))
        if len(gone) > 0.03 * (len(ts) + len(gone)): bad.append('fighter %d is missing in %d ticks' % (f, len(gone)))
        bad += ['fighter %d: %s differs in %d of %d ticks' % (f, k, len(off[k]), len(ts)) for k in ('x', 'y', 'z', 'yaw', 'script', 'mtime', 'hp', 'brv') if len(off[k]) > 0.01 * len(ts)]
    if len(both) < 0.9 * len(need): bad.append('only %d of %d ticks were watched' % (len(both), len(need)))
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('recording'); ap.add_argument('--work', required=True); ap.add_argument('--out'); ap.add_argument('--seconds', type=float, default=8, help='how long to watch')
    ap.add_argument('--compare', action='store_true'); ap.add_argument('--no-draw', action='store_true', help='nothing is drawn, no pictures: much faster when the graphics card is busy'); ap.add_argument('--live', action='store_true'); ap.add_argument('--keys', default='', help='buttons (hex, comma separated) pressed 2 s apart: 80 = 5 s back, 20 = 5 s on'); ap.add_argument('--from', dest='start', type=int, default=0, help='start at this tick')
    a = ap.parse_args(); work = os.path.abspath(a.work); out = os.path.abspath(a.out or tempfile.mkdtemp(prefix='watch_test_')); os.makedirs(out, exist_ok=True)
    import battle_test as bt, spectate_fake_pub as FP, test_spectate as T
    srv = T.Srv(store_cpu_matches=True); base = 'http://127.0.0.1:%d' % srv.http; tmp = tempfile.mkdtemp(prefix='watch_run_'); p = None; stop = threading.Event(); log = os.path.join(out, 'run.log')
    try:
        cr = FP.register(base)

        def upload(path):                                                  # -> what the server makes of it
            with open(path, 'rb') as f:
                req = urllib.request.Request(base + '/api/replays', as_replay(f.read()), {'X-Spectate-Publisher': cr['publisher_id'], 'X-Spectate-Token': cr['token'], 'Content-Type': 'application/octet-stream'}, method='POST')
            r = json.load(urllib.request.urlopen(req, timeout=60)); print('uploaded:', r)
            return ticks_of(urllib.request.urlopen(base + '/api/matches/%s/replay.bin' % r['id'], timeout=60).read())
        if a.live:
            with open(a.recording, 'rb') as f: blob = f.read()
            _, recs = SS.replay_match(as_replay(blob)); src = ticks_of(b''.join(struct.pack('<I', len(r)) + r for r in recs))
        else: src = upload(a.recording)
        fighters = len(src[0]['fighters']); again = os.path.join(out, 'watched.dspcrec')
        if os.path.exists(again): os.remove(again)
        ms0 = os.path.join(tmp, 'ms0'); shutil.copytree(os.path.join(work, 'ms0'), ms0, ignore=shutil.ignore_patterns('cloud', 'cloud.ini', 'cloud*.json'))
        env = RC.game_env(tmp, work, ms0, '', '', 0); port = bt.free_port()
        for k in ('REPLAY_PLAY', 'REPLAY_QUIT', 'REPLAY_FF', 'SPECTATE_RECORD', 'NO_RASTER'): env.pop('PSPRECOMP_' + k)
        env.update(PSPRECOMP_SPECTATE_HTTP=base, PSPRECOMP_SPECTATE_DEBUG='1', PSPRECOMP_TEST_FAST_WATCH='live,fight' if a.live else 'stored,fight', PSPRECOMP_WATCH_LOG='1', PSPRECOMP_DEBUG_PORT=str(port))
        if a.start: env['PSPRECOMP_WATCH_FROM'] = str(a.start)
        old = os.environ.get('PSPRECOMP_WATCH_OLD')                        # game_env drops the caller's variables; with this one the test must fail
        if old: env['PSPRECOMP_WATCH_OLD'] = old
        if os.environ.get('PSPRECOMP_WATCH_FREECAM'): env['PSPRECOMP_WATCH_FREECAM'] = '1'   # must fail too
        if a.compare: env['PSPRECOMP_SPECTATE_RECORD'] = again
        if a.no_draw: env['PSPRECOMP_NO_RASTER'] = '2'
        with open(log, 'wb') as lf:
            p = subprocess.Popen(['nice', '-n', '19', os.path.join(work, 'build', 'psprecomp_runtime')], cwd=work, stdout=lf, stderr=lf, env=env, start_new_session=True)
        pos = 0

        def cmd(line):
            with socket.create_connection(('127.0.0.1', port), 5) as s:
                s.sendall(line.encode() + b'\n'); return s.recv(4096)

        def r32(at): return int.from_bytes(cmd('RAW %08x 4' % at)[-4:], 'little')

        def wait(rx, secs, moving=None):                                   # `moving`: `secs` count from the last new line with this in it
            nonlocal pos
            end = time.time() + secs; seen = 0
            while time.time() < end:
                with open(log, 'rb') as f: f.seek(pos); text = f.read(); m = re.search(rx.encode(), text)
                if m: pos += m.end(); print('ok:', m.group(0).decode(errors='replace')); return m
                if p.poll() is not None: break
                if moving and text.count(moving) > seen: seen = text.count(moving); end = time.time() + secs
                time.sleep(0.5 if moving else 0.05)
            raise SystemExit('FAILED: no /%s/ (game %s), log %s' % (rx, 'running' if p.poll() is None else 'exited %s' % p.poll(), log))
        if a.live: threading.Thread(target=publish, args=(blob, srv.udp, cr, stop), daemon=True).start()
        wait(r'\[MENUSET\] Watch chosen', 60); wait(r'\[WATCH\] test: match \S+ chosen', 15); wait(r'\[WATCH\] puppets [^\n]*', 60)
        t0 = time.time(); time.sleep(min(a.seconds, 6)); a.no_draw or cmd('S ' + os.path.join(out, 'watch.tga'))
        for k in range(fighters if fighters > 2 and not a.no_draw else 0): cmd('B 1000 250'); time.sleep(1.5); cmd('V ' + os.path.join(out, 'watch_%d.tga' % (k + 1)))
        for k in filter(None, a.keys.split(',')): cmd('B %s 250' % k); time.sleep(2)
        cmd('B 8000 250'); time.sleep(0.7); cmd('DCAM 1'); time.sleep(0.7)   # Square, then F5: no free camera while a match is watched
        with open(log, 'rb') as f: cam = re.findall(rb'Debug camera (on|off)', f.read())
        if cam != [b'on', b'off']: raise SystemExit('FAILED: the free camera is on in a watched match (%s), log %s' % (b' '.join(cam).decode() or 'the request was not seen', log))
        print('ok: no free camera')
        time.sleep(max(0, t0 + a.seconds - time.time()))
        if a.compare: wait(r'\[WATCH\] leaving at tick (\d+)', 120, b'[WATCH] tick ')   # at its end it leaves by itself; a busy machine may be slow, a match that stands still is a failure
        else: cmd('B 2000 600'); wait(r'\[WATCH\] leaving at tick (\d+)', 15)
        wait(r'\[WATCH\] save data in memory put back', 15); wait(r'\[WATCH\] back to the start menu', 5)
        wait(r'\[WATCH\] back on the list, row (\d+) of \d+', 20)           # not the main menu
        end = time.time() + 120                                            # the normal fight: Cross passes its VS page; the scene manager's phase says when it runs
        while time.time() < end:
            m = r32(0x089D6A10)
            if r32(0x089DD4C0) == 1 and 0x08800000 <= m < 0x0A000000 and r32(m + 0x4C) != 9:
                if r32(m + 0x48) == 3: break
                if r32(m + 0x48) < 2: cmd('B 4000 60')
            time.sleep(0.25)
        else: raise SystemExit('FAILED: no normal fight after the watched match, log ' + log)
        a.no_draw or cmd('S ' + os.path.join(out, 'fight.tga')); print('ok: a normal fight runs (mode %d)' % r32(r32(0x089D6A10) + 0x4C))
        time.sleep(2)
        if p.poll() is not None: raise SystemExit('FAILED: the game exited (%s) in the normal fight, log %s' % (p.poll(), log))
        if a.compare:
            bad = compare(src, upload(again), a.start)
            if bad: raise SystemExit('FAILED: ' + '; '.join(bad) + ', log ' + log)
        print('PASS, pictures and log in ' + out); return 0
    finally:
        stop.set()
        if p and p.poll() is None:
            os.killpg(p.pid, signal.SIGTERM)
            try: p.wait(8)
            except subprocess.TimeoutExpired: os.killpg(p.pid, signal.SIGKILL); p.wait()
        srv.stop(); shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
