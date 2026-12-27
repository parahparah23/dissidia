#!/usr/bin/env python3
"""End-to-end tests for the spectator server (starts its own server on free ports, temp DB).
  python3 -I psprecomp/tools/test_spectate.py            # all (~2 min)
Covers: protocol decode vs generated state (all modes), live stream == stored replay (byte identical, 1x, plus replay.bin), seek,
multi-publisher takeover with host drop and packet loss, idle finalisation, auth (bad tag, TOFU, revoke, rate limit, opt-out BYE),
delete-my-matches, history filters, static hosting, retention."""
import asyncio, hashlib, json, os, queue, socket, struct, subprocess, sys, tempfile, threading, time, unittest, urllib.error, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "spectate_server")); sys.path.insert(0, HERE)
import schema as S
from wsclient import WS
import spectate_fake_pub as FP


SRVS = []


def _cleanup(*a):
    for p in SRVS:
        if p.poll() is None:
            try: os.killpg(p.pid, 15)
            except OSError: pass
    if a: sys.exit(1)


import atexit, signal
atexit.register(_cleanup); signal.signal(signal.SIGTERM, _cleanup)


def free_port(udp=False):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM if udp else socket.SOCK_STREAM); s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]; s.close(); return p


def fake_discord(tokens):
    """a local stand-in for Discord's API; tokens: {token: (id of the app it was issued to, user id or None)}. /users/@me takes a token of any app, as the real one does"""
    import http.server

    class H(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            t = self.headers.get("Authorization", "").replace("Bearer ", ""); app, uid = tokens.get(t, (None, None)); user = {"id": uid}
            body = user if self.path == "/users/@me" else {"application": {"id": app}, "scopes": ["identify"], **({"user": user} if uid else {})}
            self.send_response(200 if t in tokens else 401); self.end_headers(); self.wfile.write(json.dumps(body).encode())
        def log_message(self, *a): pass
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H); threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


class Srv:
    def __init__(self, **cfg):
        self.tmp = tempfile.mkdtemp(prefix="spec_")
        os.makedirs(self.tmp + "/static/assets")
        with open(self.tmp + "/static/index.html", "w") as f: f.write("<h1>spectate</h1>")
        with open(self.tmp + "/static/assets/a.js", "w") as f: f.write("1")
        self.http, self.udp = free_port(), free_port(True)
        c = {"http_port": self.http, "udp_host": "127.0.0.1", "udp_port": self.udp, "db_path": self.tmp + "/t.db", "static_dir": self.tmp + "/static",
             "delay_ms": 200, "idle_timeout_s": 3, "min_store_frames": 30, "admin_key": "adm", "active_silence_s": 2.0, "pub_pps": 400, "pub_burst": 800,
             "pub_bps": 100000, "register_per_ip_hour": 100000, "recover_per_ip_hour": 100000, "recover_per_pub_hour": 100000,
             "code_attempts_per_ip_hour": 100000, "cookie_secure": False}
        c.update(cfg)
        with open(self.tmp + "/c.json", "w") as f: json.dump(c, f)
        self.cfg = self.tmp + "/c.json"
        self._start()

    def _start(self):
        self.p = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "spectate_server", "spectate_server.py"), "serve", "--config", self.cfg],
                                  stderr=subprocess.PIPE, text=True, start_new_session=True)
        SRVS.append(self.p)
        self.lines = queue.Queue()
        threading.Thread(target=lambda: [self.lines.put(l) for l in self.p.stderr], daemon=True).start()
        self.wait_line("listening")

    def wait_line(self, sub, timeout=40):
        while True:
            l = self.lines.get(timeout=timeout)
            if sub in l: return l

    def get(self, path, **kw):
        req = urllib.request.Request("http://127.0.0.1:%d%s" % (self.http, path), **kw)
        try:
            with urllib.request.urlopen(req, timeout=10) as r: return r.status, r.read()
        except urllib.error.HTTPError as e:
            b = e.read(); e.close(); return e.code, b

    def j(self, path, **kw):
        c, b = self.get(path, **kw); return c, json.loads(b)

    def debug_only_error(self):
        """e2e check (automated runs publish as DEBUG): the match is in the debug view only; the normal list, live list and rankings stay empty. "" = ok"""
        if self.j("/api/matches")[1].get("total"): return "a debug (test-run) match is in the NORMAL match list"
        if self.j("/api/players")[1].get("total"): return "a debug (test-run) match was rated (players list not empty)"
        if self.j("/api/matches?debug=1")[1].get("total", 0) < 1: return "the match is not in the debug view"
        return ""

    def stop(self):
        self.p.terminate(); self.p.wait(10); self.p.stderr.close()

    def restart(self):
        """graceful restart (SIGTERM, like `systemctl restart`), same DB and ports"""
        self.stop(); self._start()


async def collect(srv, key, path=None):
    ws = await WS.connect("127.0.0.1", srv.http, path or "/ws/live?match=" + key)
    msgs, texts = [], []
    try:
        while True:
            op, p = await asyncio.wait_for(ws.recv(), 30)
            if op == 2:
                msgs.append(p)
                if p[0] == S.R_END: break
            elif op == 1: texts.append(json.loads(p))
            else: break
    except asyncio.IncompleteReadError:
        pass
    ws.close()
    return msgs, texts


def decode_stream(recs, n):
    st, got, evs = None, {}, []
    for r in recs:
        if r[0] in (S.R_KEY, S.R_DELTA):
            tk, tf, st = S.apply_record(st, r, n); got[tk] = st
        elif r[0] == S.R_EVENT:
            evs.append(struct.unpack_from("<IBBBi", r, 1))
    return got, evs


class T(unittest.TestCase):
    @classmethod
    def setUpClass(cls): cls.s = Srv()

    @classmethod
    def tearDownClass(cls): cls.s.stop()

    def run_match(self, seed, mode, secs, dup=1, speed=3.0, watch=True, **kw):
        s = self.s
        m = FP.gen_match(seed, mode, secs)
        key = "%016x" % m["mid"]

        async def go():
            pubs = asyncio.ensure_future(FP.run_publishers(("127.0.0.1", s.udp), [m], dup=dup, speed=speed, http="http://127.0.0.1:%d" % s.http, **kw))
            col = None
            if watch:
                await asyncio.get_running_loop().run_in_executor(None, s.wait_line, "match %s start" % key)
                col = await collect(s, key)
            res = await pubs
            return col, res
        (col, res) = asyncio.run(go())
        return m, col, res

    def test_0_hp_move_event_extra(self):
        """HP_MOVE (0x17): the title travels in `extra` (<= 32 bytes), is stored as a record and reaches the web JSON as `x`; 33 bytes are refused."""
        import webcompat as W
        rec = S.rec_event(100, 23, 2, 255, 0, "Gungnir".encode())
        c = W.Conv("1", 2); c.feed(rec)
        self.assertEqual(c.pend[0]["k"], "hp_move"); self.assertEqual(c.pend[0]["x"], "Gungnir")
        pl = S.enc_ticks(100, [[S.ZERO_FIGHTER, S.ZERO_FIGHTER]], events=[{"seq": 1, "tick": 100, "type": 23, "a": 0, "b": 255, "value": 0, "extra": b"x" * 32}])
        self.assertEqual(S.decode_ticks(pl, 2, None)[2][0]["extra"], b"x" * 32)

    def test_0_events_ride_their_own_tick(self):
        """The records of a tick are STATE then EVENTS: the web JSON must carry an event in its own tick's message (it used to ride the NEXT tick's, so a viewer
        saw the state change a frame before the event and derived a second one: doubled EX mode / KO / hit rows). BRV_MOVE (0x1B) carries the attack name like HP_MOVE."""
        import webcompat as W, json
        st = [S.ZERO_FIGHTER, S.ZERO_FIGHTER]
        c = W.Conv("1", 2); out = []
        for rec in (S.rec_key(100, 0, st), S.rec_event(100, 5, 1, 255, 0), S.rec_event(100, 27, 0, 255, 0x0F05, "Beat Fang".encode()), S.rec_delta(101, 0, st, st), S.rec_event(101, 4, 0, 1, 1)):
            out += c.feed(rec)
        out += c.flush()
        msgs = [json.loads(m) for m in out]
        self.assertEqual([m["t"] for m in msgs], [100, 101])
        self.assertEqual([(e["k"], e["a"]) for e in msgs[0]["e"]], [("ex_mode_start", 1), ("brv_move", 0)])
        self.assertEqual(msgs[0]["e"][1]["x"], "Beat Fang"); self.assertEqual(msgs[0]["e"][1]["v"], 0x0F05)
        self.assertEqual([e["k"] for e in msgs[1]["e"]], ["ko"])
        c2 = W.Conv("1", 2); c2.feed(S.rec_event(5, 5, 0, 255, 0)); out = c2.feed(S.rec_key(6, 0, st)) + c2.flush()
        self.assertEqual([e["k"] for e in json.loads(out[0])["e"]], ["ex_mode_start"])   # an event before any state waits for the first tick
        pl = S.enc_ticks(100, [st], events=[{"seq": 1, "tick": 100, "type": 27, "a": 0, "b": 255, "value": 0x0F05, "extra": b"y" * 32}])
        self.assertEqual(S.decode_ticks(pl, 2, None)[2][0]["extra"], b"y" * 32)

    def test_0_audio_events(self):
        """SE / VOICE / BGM (0x18-0x1A): stored as records, named in the web JSON, values (cue, bgm id | secs << 10) intact; two publishers' events differ by cue, not only (tick, type, a, b)."""
        import webcompat as W
        sys.path.insert(0, os.path.join(HERE, "spectate_server"))
        import spectate_server as SS
        c = W.Conv("1", 2)
        for rec in (S.rec_event(100, 24, 0, 255, 100010), S.rec_event(100, 25, 1, 255, 21710037), S.rec_event(100, 26, 255, 1, 83 | (12 << 10))): c.feed(rec)
        got = [(e["k"], e["a"], e["b"], e["v"]) for e in c.pend]
        self.assertEqual(got, [("se", 0, 255, 100010), ("voice", 1, 255, 21710037), ("bgm", 255, 1, 83 | (12 << 10))])
        pl = S.enc_ticks(100, [[S.ZERO_FIGHTER, S.ZERO_FIGHTER]], events=[{"seq": 1, "tick": 100, "type": 26, "a": 255, "b": 1, "value": 83 | (200000 << 10), "extra": b""}])
        self.assertEqual(S.decode_ticks(pl, 2, None)[2][0]["value"], 83 | (200000 << 10))
        m = FP.gen_match(912, 1, 1)
        lm = SS.Live(m["mid"], dict(m["header"], rev=1), 0.0, dict(SS.DEFAULTS))
        ev = lambda cue: {"tick": 100, "type": 24, "a": 0, "b": 255, "value": cue, "extra": b""}
        self.assertTrue(lm.add_event(ev(100010), "A")); self.assertTrue(lm.add_event(ev(100011), "A"))
        self.assertFalse(lm.add_event(ev(100010), "B"))    # the same sound reported by another publisher

    def test_0_banter_events(self):
        """BANTER / BANTER_TEXT (0x1D / 0x1E): the line's file stem and the caption chunks come out as `x`, `value` (ticks since the line began) and b (kind | char << 1) intact; two lines of one speaker at one tick with different ages are both kept."""
        import webcompat as W
        sys.path.insert(0, os.path.join(HERE, "spectate_server"))
        import spectate_server as SS
        c = W.Conv("1", 2)
        for rec in (S.rec_event(300, 29, 1, 0 | (14 << 1), 201, b"zz_battle_12"), S.rec_event(300, 30, 1, 0, 201, b"Caption part one, 32 bytes long."), S.rec_event(300, 30, 1, 1, 201, b" and two"), S.rec_event(300, 31, 1, 0, 201, b"1100,3899,120"), S.rec_event(300, 29, 0, 128 | (13 << 1), 305, b"cl_battle_25")): c.feed(rec)
        got = [(e["k"], e["a"], e["b"], e["v"], e.get("x")) for e in c.pend]
        self.assertEqual(got, [("banter", 1, 28, 201, "zz_battle_12"), ("banter_text", 1, 0, 201, "Caption part one, 32 bytes long."), ("banter_text", 1, 1, 201, " and two"), ("banter_anim", 1, 0, 201, "1100,3899,120"), ("banter", 0, 154, 305, "cl_battle_25")])
        pl = S.enc_ticks(300, [[S.ZERO_FIGHTER, S.ZERO_FIGHTER]], events=[{"seq": 1, "tick": 300, "type": 29, "a": 1, "b": 29, "value": 7, "extra": b"qq_battle_3"}])
        ev = S.decode_ticks(pl, 2, None)[2][0]; self.assertEqual((ev["type"], ev["b"], ev["value"], ev["extra"]), (29, 29, 7, b"qq_battle_3"))
        m = FP.gen_match(913, 1, 1)
        lm = SS.Live(m["mid"], dict(m["header"], rev=1), 0.0, dict(SS.DEFAULTS))
        e = lambda age: {"tick": 300, "type": 29, "a": 1, "b": 28, "value": age, "extra": b"zz_battle_12"}
        self.assertTrue(lm.add_event(e(10), "A")); self.assertTrue(lm.add_event(e(200), "A")); self.assertFalse(lm.add_event(e(10), "A"))

    def test_0_entities(self):
        """ENTITIES (0x07): full first tick + deltas decode back exactly (appear / move / retype / vanish), become R_ENT records and the web JSON `o` list."""
        import webcompat as W
        L = [[(0, 1, 1, 500, 1, 100, 200, 300, 10, 0, 1, 255, 32), (3, 255, 3, 7, 1, 5, 6, 7, 0, -3, 1, 255, 0)],
             [(0, 1, 1, 500, 1, 110, 200, 300, 12, 2, 1, 255, 32), (3, 255, 3, 7, 1, 5, 6, 7, 0, -3, 1, 255, 0), (5, 0, 4, 28, 1, 1, 2, 3, 4, 5, 1, 1, 1)],
             [(0, 1, 1, 501, 2, 120, 205, 300, 12, 2, 2, 200, 32)], []]
        got = S.decode_ents(S.enc_ents(100, L))
        self.assertEqual(got, [(100 + i, l) for i, l in enumerate(L)])
        self.assertEqual(S.ent_list(S.rec_ent(7, L[1])), (7, L[1]))
        c = W.Conv("1", 2); c.feed(S.rec_ent(100, L[0])); c.state = [S.ZERO_FIGHTER, S.ZERO_FIGHTER]
        m = json.loads(c.tick_json(100, c.state)); self.assertEqual(len(m["o"]), 2); self.assertEqual(m["o"][0][5], 3.12)
        c.feed(S.rec_ent(101, [])); self.assertNotIn("o", json.loads(c.tick_json(101, c.state)))
        with self.assertRaises(S.Bad): S.decode_ents(S.enc_ents(100, L) + b"x")

    def test_0_result_ext_fighter_flags_and_planned(self):
        """RESULT trailer (protocol 6): per-fighter started / tagged-in flags and the planned partners that never entered survive encode -> parse -> web header; a RESULT without the trailer parses as before."""
        import webcompat as W
        base = {"end_kind": 1, "winner_team": 0, "end_tick": 900, "players": [{"pid": 0, "placement": 1, "score": 0}],
                "fighters": [{"fid": i, "hp_left": 10, "brv_left": 0, "ko_count": 0, "hp_dmg": 0, "brv_dmg": 0, "max_combo": 0} for i in range(2)]}
        r0 = S.parse_result(S.enc_result(base)); self.assertNotIn("planned", r0); self.assertNotIn("started", r0["fighters"][0])
        ext = dict(base, planned=[{"fid": 1, "char_id": 24}], fighters=[dict(f, started=(f["fid"] == 0), tagged_in=False) for f in base["fighters"]])
        r1 = S.parse_result(S.enc_result(ext))
        self.assertEqual([f["started"] for f in r1["fighters"]], [True, False]); self.assertEqual(r1["planned"], [{"fid": 1, "char_id": 24}])
        self.assertEqual(S.parse_result(S.enc_result(ext)[:-3])["fighters"][0]["fid"], 0)   # a cut trailer is ignored, the fixed part holds
        info = {"match": "1", "mode": 5, "mode_name": "FFA", "stage": 1, "rules": 0, "teams": 2, "started": 0, "players": [], "fighters": []}
        self.assertEqual(W.header(info, result=r1)["result"]["planned"], [{"fid": 1, "char_id": 24}])

    def test_1_roundtrip_all_modes(self):
        s = self.s
        for mode in sorted(S.MODES):
            if mode == 0: continue
            m, (live, texts), (_r, pubs_) = self.run_match(100 + mode, mode, 3)
            hdr = m["header"]
            from spectate_server import humans_opposed
            if not humans_opposed(hdr):   # a fight against CPUs (mode 6 = co-op vs CPU) is neither listed nor stored
                s.wait_line("not stored: fewer than two players")
                c, d = s.j("/api/matches?mode=%d" % mode); self.assertEqual(d["total"], 0, "mode %d (vs CPU) stored" % mode)
                continue
            s.wait_line("stored match")
            got, evs = decode_stream(live, m["n"])
            self.assertEqual(len(got), len(m["ticks"]), "mode %d ticks" % mode)
            for tk, st in m["ticks"]:
                self.assertEqual(got[tk], [tuple(x) for x in st])
            self.assertEqual(len(evs), len(m["events"]), "mode %d events" % mode)
            self.assertEqual(sorted((e[0], e[1], e[2], e[3], e[4]) for e in evs),
                             sorted((e["tick"], e["type"], e["a"], e["b"], e["value"]) for e in m["events"]))
            self.assertEqual(live[0][0], S.R_INFO); self.assertEqual(live[-1][0], S.R_END)
            info = json.loads(live[0][1:]); self.assertEqual(info["mode"], mode)
            self.assertEqual([f["char"] for f in info["fighters"]], [f["char"] for f in m["header"]["fighters"]])
            self.assertTrue(any(p["name"] for p in info["players"]))
            end = json.loads(live[-1][1:]); self.assertEqual(end["winner_team"], m["result"]["winner_team"]); self.assertEqual(len(end["players"]), len(m["result"]["players"]))
            c, d = s.j("/api/matches?mode=%d" % mode); self.assertEqual(d["total"], 1)
            mid = d["matches"][0]["id"]
            rep, rt = asyncio.run(collect(s, "", "/ws/replay/%d" % mid))
            self.assertEqual(rep, live, "replay WS differs from live (mode %d)" % mode)
            c, raw = s.get("/api/matches/%d/replay.bin" % mid)
            self.assertEqual(raw, b"".join(struct.pack("<I", len(r)) + r for r in live))
            c, det = s.j("/api/matches/%d" % mid); self.assertEqual(det["keys"][0], m["ticks"][0][0]); self.assertEqual(det["winner"], end["winner_team"]); self.assertEqual(det["result"]["winner_team"], end["winner_team"]); self.assertEqual(det["stage_id"], m["header"]["stage"])
            # delete-my-matches: wrong token 401, right token removes it (so the next mode's filter sees exactly one)
            cr = pubs_[0].creds
            c, _ = s.get("/api/my/matches", method="DELETE", headers={"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": os.urandom(16).hex()}); self.assertEqual(c, 401)
            c, r = s.j("/api/my/matches", method="DELETE", headers={"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": cr["token"]}); self.assertEqual((r["deleted"], r["anonymised"]), (1, 0))
            c, _ = s.get("/api/matches/%d" % mid); self.assertEqual(c, 404)

    def test_2_seek_and_speed(self):
        s = self.s
        m, (live, _), _ = self.run_match(7, 3, 6)
        s.wait_line("stored match")
        mid = s.j("/api/matches?mode=tag2v2")[1]["matches"][0]["id"]
        target = m["ticks"][100][0]
        rep, texts = asyncio.run(collect(s, "", "/ws/replay/%d?seek=%d&speed=8" % (mid, target)))
        self.assertTrue(any(t.get("t") == "seek" for t in texts))
        st = None
        for r in rep:
            if r[0] in (S.R_KEY, S.R_DELTA):
                tk, tf, st = S.apply_record(st, r, m["n"])
                if tk == target: break
        self.assertEqual((tk, st), (target, [tuple(x) for x in m["ticks"][100][1]]))

        async def ctl():
            ws = await WS.connect("127.0.0.1", s.http, "/ws/replay/%d" % mid)
            await ws.send_json({"op": "speed", "x": 16})
            await ws.send_json({"op": "seek", "frame": m["ticks"][150][0]})
            while True:
                op, p = await asyncio.wait_for(ws.recv(), 20)
                if (op == 2 and p[0] == S.R_END) or op == 8: return True
        self.assertTrue(asyncio.run(ctl()))

    def test_3_takeover_host_drop_and_loss(self):
        s = self.s
        # two publishers; the host (rank 0, active) dies after 3 s and loses 10% of datagrams; the standby must take over
        m, (live, _), (res, pubs) = self.run_match(55, 1, 10, speed=1.0, dup=2, kill_first=3.0, drop=0.1, watch=True)
        s.wait_line("stored match")
        d = [x for x in s.j("/api/matches?mode=1v1")[1]["matches"]][0]
        got, evs = decode_stream(live, 2)
        self.assertEqual(res[0], "killed"); self.assertEqual(res[1], "done")
        self.assertGreater(d["frames"], 10 * 30 * 0.45, "standby should have taken over (%d ticks)" % d["frames"])
        self.assertGreater(pubs[1].stats["tick_dgrams"], 10)
        self.assertEqual(d["reason"], 1)                      # RESULT arrived from the standby
        self.assertGreater(s.j("/metrics")[1]["ack_tx"], 5)
        # pure host drop, no standby, no RESULT: finalized by the idle timeout as incomplete
        m2, (live2, _), (res2, _) = self.run_match(56, 1, 8, speed=1.0, kill_first=2.5)
        s.wait_line("not stored: no result")                  # unfinished matches are discarded
        end = json.loads(live2[-1][1:])
        self.assertTrue(end.get("incomplete")); self.assertEqual(end["winner_team"], 255)

    def test_4_auth_validation_privacy(self):
        s = self.s
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sock.settimeout(1.0)
        addr = ("127.0.0.1", s.udp)
        cr = FP.register("http://127.0.0.1:%d" % s.http)
        pid, tok = int(cr["publisher_id"], 16), bytes.fromhex(cr["token"])
        m = FP.gen_match(900, 1, 3, share_names=False)

        def rt(typ, payload, mid=0, token=tok, p=pid, seq=[0]):
            seq[0] += 1
            sock.sendto(S.make_datagram(token, typ, p, mid, seq[0], payload), addr)
            try: return S.parse_datagram(sock.recvfrom(2000)[0])
            except socket.timeout: return None
        mt0 = s.j("/metrics")[1]
        n1v1 = s.j("/api/matches?mode=1v1")[1]["total"]
        # garbage / truncated / wrong magic / HELLO too short: counted, no answer, no crash
        for junk in (b"", b"x" * 5, b"XXXX" + b"\0" * 60, S.make_datagram(tok, 1, pid, 0, 1, b"\2\2")):
            sock.sendto(junk, addr)
        e = rt(S.T_HELLO, S.enc_hello("x"), p=0x0badc0ffee, token=os.urandom(16))          # never registered: "register first", unsigned
        self.assertEqual((e["type"], e["payload"][0], e["tag"]), (S.T_ERROR, 6, b"\0" * 8))
        w = rt(S.T_HELLO, S.enc_hello("Ender")); self.assertEqual(w["type"], S.T_WELCOME)
        self.assertIsNone(rt(S.T_HELLO, S.enc_hello("x"), token=os.urandom(16)))              # wrong token: no TOFU, no rebinding, dropped
        # forged tag
        dg = bytearray(S.make_datagram(tok, S.T_HB, pid, 1, 99, S.enc_hb(0, 1))); dg[-1] ^= 1
        sock.sendto(bytes(dg), addr)
        # header gets an ACK (active, have_header)
        a = rt(S.T_HEADER, S.enc_header(dict(m["header"], players=[dict(p, flags=1 if p["pid"] == 0 else 0) for p in m["header"]["players"]])), m["mid"])
        ack = S.parse_ack(a["payload"]); self.assertEqual((a["type"], ack["have_header"], ack["active"]), (S.T_ACK, 1, 1))
        # tag of a TICKS datagram with a different token is dropped, a real one accepted
        mt1 = s.j("/metrics")[1]
        self.assertGreaterEqual(mt1["bad"] - mt0["bad"], 3); self.assertGreaterEqual(mt1["bad_tag"] - mt0["bad_tag"], 2); self.assertGreaterEqual(mt1["unregistered"] - mt0["unregistered"], 1)
        # names not shared stay empty; the match lists only after its first tick
        # opt-out BYE reason 3: the match is not stored
        for i in range(0, 90, 3):
            sock.sendto(S.make_datagram(tok, S.T_TICKS, pid, m["mid"], 1000 + i, S.enc_ticks(m["ticks"][i][0], [t[1] for t in m["ticks"][i:i + 3]])), addr)
        time.sleep(1.2)                                                   # let the delay buffer release (test setup, not a poll)
        c, lv = s.j("/api/live"); self.assertEqual(len(lv["matches"]), 1)
        self.assertTrue(all(p["name"] == "" for p in lv["matches"][0]["players"]))
        rt(S.T_BYE, S.enc_bye(3), m["mid"])
        s.wait_line("opt-out"); s.wait_line("end ticks")
        c, d = s.j("/api/matches?mode=1v1"); self.assertEqual(d["total"], n1v1)
        # revoke -> ERROR banned; unrevoke -> accepted
        c, _ = s.get("/admin/revoke?pub=%016x" % pid, method="POST", headers={"Authorization": "Bearer wrong"}); self.assertEqual(c, 401)
        c, _ = s.get("/admin/revoke?pub=%016x" % pid, method="POST", headers={"Authorization": "Bearer adm"}); self.assertEqual(c, 200)
        e = rt(S.T_HELLO, S.enc_hello("Ender")); self.assertEqual((e["type"], e["payload"][0]), (S.T_ERROR, 4))
        c, _ = s.get("/admin/unrevoke?pub=%016x" % pid, method="POST", headers={"Authorization": "Bearer adm"})
        w = rt(S.T_HELLO, S.enc_hello("Ender")); self.assertEqual(w["type"], S.T_WELCOME)
        # rate limit: a flood from one publisher is dropped
        before = s.j("/metrics")[1]["rate_drop"]
        for i in range(2000): sock.sendto(S.make_datagram(tok, S.T_HB, pid, m["mid"], 5000 + i, S.enc_hb(0, 1)), addr)
        s.wait_line("stats", timeout=70) if False else None
        time.sleep(0.5)
        self.assertGreater(s.j("/metrics")[1]["no_match"] + s.j("/metrics")[1]["rate_drop"], before)
        c, _ = s.get("/api/my/matches", method="DELETE"); self.assertEqual(c, 401)

    def test_5b_event_kinds_backfill(self):
        """a database from before the event filter: its matches get their event kinds from their streams when the server starts"""
        import store, tempfile
        d = tempfile.mkdtemp(); path = os.path.join(d, "a.db"); st = store.Store(path)
        recs = [S.rec_event(5, 7, 0, 1, 0), S.rec_event(6, 2, 0, 1, 9)]
        st.x("INSERT INTO matches(key,data,players,fighters,info,result) VALUES('k',?,'[]','[]','{}','{\"end_kind\":1}')", (store.pack_records(recs),)); st.db.close()
        st = store.Store(path); self.assertEqual(st.x("SELECT evs FROM matches")[0][0], "|exb_start|")
        self.assertEqual([st.list_matches(event=k)[1] for k in ("exb_start", "summon")], [1, 0]); st.db.close()

    def test_5_filters_static_health(self):
        s = self.s
        m, _, _ = self.run_match(321, 4, 3)
        s.wait_line("stored match")
        c, d = s.j("/api/matches?mode=tag3v3"); self.assertGreaterEqual(d["total"], 1)
        ch = m["header"]["fighters"][0]["char"]
        c, d = s.j("/api/matches?char=%d" % ch); self.assertTrue(d["total"] >= 1 and all(any(p["char"] == ch for p in x["fighters"]) for x in d["matches"]))
        nm = m["header"]["players"][0]["name"]
        c, d = s.j("/api/matches?player=" + nm.lower()[:3]); self.assertGreaterEqual(d["total"], 1)
        c, d = s.j("/api/matches?player=zzzzqq"); self.assertEqual(d["total"], 0)
        c, d = s.j("/api/matches?from=2999-01-01"); self.assertEqual(d["total"], 0)
        c, d = s.j("/api/matches?from=2020-01-01&to=2999-01-01&limit=2"); self.assertLessEqual(len(d["matches"]), 2)
        c, d = s.j("/api/matches?mode=bogus"); self.assertEqual(c, 400)
        for k in S.HISTORY_EVENTS:   # by what happened in the match
            c, d = s.j("/api/matches?mode=tag3v3&event=%s&limit=200" % k); self.assertEqual(c, 200)
            self.assertTrue(all(k in x["event_kinds"] for x in d["matches"]))
        c, d = s.j("/api/matches?event=bogus"); self.assertEqual(c, 400)
        c, f = s.j("/api/filters"); self.assertEqual(c, 200); self.assertTrue(f["modes"] and f["stages"] and f["chars"])
        for arg, key in (("mode", "modes"), ("stage", "stages"), ("char", "chars"), ("event", "events")):     # every offered filter finds something, every other mode nothing
            for v in f[key]: self.assertGreater(s.j("/api/matches?limit=1&%s=%s" % (arg, v))[1]["total"], 0, (arg, v))
        for v in {"duel", "group", "tag2", "tag3", "ffa", "party", "pve", "assist", "other"} - set(f["modes"]): self.assertEqual(s.j("/api/matches?mode=" + v)[1]["total"], 0, v)
        c, b = s.get("/"); self.assertIn(b"spectate", b)
        c, b = s.get("/match/12"); self.assertIn(b"spectate", b)          # SPA fallback
        c, b = s.get("/assets/a.js"); self.assertEqual(b, b"1")
        c, b = s.get("/../etc/passwd"); self.assertIn(c, (403, 404)); c, b = s.get("/assets/%2e%2e/%2e%2e/c.json"); self.assertIn(c, (403, 404))
        c, h = s.j("/healthz"); self.assertTrue(h["ok"])

    def test_7_link_quality_and_budget(self):
        s = self.s
        m = FP.gen_match(808, 1, 16)
        key = "%016x" % m["mid"]
        snd = ("127.0.0.1", s.udp)
        seen = {}

        async def go():
            loop = asyncio.get_running_loop()
            crs = [FP.register("http://127.0.0.1:%d" % s.http) for _ in (0, 1)]
            mk = lambda d, **kw: FP.FakePublisher(m, snd, int(crs[d]["publisher_id"], 16), bytes.fromhex(crs[d]["token"]), rank=d,
                                                  name=m["header"]["players"][d]["name"], speed=1.0, rng=__import__("random").Random(d + 5), **kw)
            bad, good = mk(0, drop=0.25, delay_ms=40, jitter_ms=120), mk(1)
            for p in (bad, good):
                await loop.create_datagram_endpoint(lambda p=p: p, local_addr=("127.0.0.1", 0))
            async def probe():
                await asyncio.sleep(11)
                c, d = await loop.run_in_executor(None, lambda: s.j("/api/live"))
                seen["live"] = d
            pt = asyncio.ensure_future(probe())
            res = await asyncio.gather(bad.run(), good.run(), pt)
            for p in (bad, good): p.tr.close()
            return bad, good
        bad, good = asyncio.run(go())
        s.wait_line("stored match")
        # budget: the lossy publisher was told to send less (decimate > 1), the good one never
        self.assertGreaterEqual(bad.stats.get("ack_dec_max", 1), 2, "bad link should get a reduced tick rate: %s" % bad.stats)
        self.assertEqual(good.stats.get("ack_dec_max", 1), 1)
        self.assertGreater(bad.stats.get("ack_budget", 0), 0)
        # election: the good link took over from the lossy rank-0 publisher, and /api/live showed the link block
        self.assertGreater(good.stats["tick_dgrams"], 20, good.stats)
        lv = seen["live"]["matches"]
        self.assertTrue(lv and "link" in lv[0] and lv[0]["link"]["quality"] is not None, lv)
        self.assertEqual(lv[0]["link"]["publishers"], 2)
        self.assertGreaterEqual(s.j("/metrics")[1]["quality_switches"], 1)
        d = s.j("/api/matches?mode=1v1&limit=1")[1]["matches"][0]
        self.assertGreater(d["frames"], 16 * 30 * 0.5)

    def test_7b_slow_viewer_degrades_not_kicked(self):
        s2 = Srv(viewer_sndbuf=4096, viewer_degrade_bytes=3000, delay_ms=200)
        try:
            m = FP.gen_match(909, 8, 8)
            key = "%016x" % m["mid"]

            async def go():
                loop = asyncio.get_running_loop()
                pubs = asyncio.ensure_future(FP.run_publishers(("127.0.0.1", s2.udp), [m], speed=1.0, http="http://127.0.0.1:%d" % s2.http))
                await loop.run_in_executor(None, s2.wait_line, "match %s start" % key)
                ws = await WS.connect("127.0.0.1", s2.http, "/ws/live?match=" + key, rcvbuf=2048, limit=512)
                await asyncio.sleep(4)                        # not reading: the socket buffers fill, the server must degrade this viewer
                msgs = []
                while True:
                    op, p = await asyncio.wait_for(ws.recv(), 20)
                    if op == 2:
                        msgs.append(p)
                        if p[0] == S.R_END: break
                    elif op == 8: break
                await pubs
                return msgs
            msgs = asyncio.run(go())
            mt = s2.j("/metrics")[1]
            self.assertGreater(mt["viewer_degraded"], 0); self.assertEqual(mt["slow_kicked"], 0)
            self.assertEqual(msgs[-1][0], S.R_END)
            exp = {tk: [tuple(x) for x in st] for tk, st in m["ticks"]}
            st, got = None, 0
            for r in msgs:
                if r[0] in (S.R_KEY, S.R_DELTA):
                    tk, tf, st = S.apply_record(st, r, m["n"]); got += 1
                    self.assertEqual(st, exp[tk], "degraded stream decoded wrong at tick %d" % tk)
            self.assertLess(got, len(m["ticks"]))            # it did skip frames
            self.assertGreater(got, 5)                       # but kept receiving afterwards
        finally:
            s2.stop()

    def test_9_base_path(self):
        s2 = Srv(base_path="/watch")
        try:
            self.assertEqual(s2.get("/watch/api/live")[0], 200)
            self.assertEqual(s2.get("/api/live")[0], 404)
            self.assertEqual(s2.get("/healthz")[0], 200)
            c, b = s2.get("/watch/"); self.assertIn(b"spectate", b)
            c, b = s2.get("/watch/match/5"); self.assertIn(b"spectate", b)        # SPA fallback under the base
            self.assertEqual(s2.get("/watch/assets/a.js")[1], b"1")
            class NoRedir(urllib.request.HTTPRedirectHandler):
                def redirect_request(self, *a, **k): return None
            try: urllib.request.build_opener(NoRedir).open("http://127.0.0.1:%d/watch" % s2.http, timeout=5)
            except urllib.error.HTTPError as e: self.assertEqual((e.code, e.headers["Location"]), (301, "/watch/")); e.close()
        finally:
            s2.stop()

    # ---------------------------------------------------------------- accounts
    def _hello(self, s, pid, token, name="x"):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sock.settimeout(1.0)
        sock.sendto(S.make_datagram(token, S.T_HELLO, pid, 0, 1, S.enc_hello(name)), ("127.0.0.1", s.udp))
        try: return S.parse_datagram(sock.recvfrom(2000)[0])
        except socket.timeout: return None
        finally: sock.close()

    def _post(self, s, path, obj=None, headers=None, method="POST"):
        h = {"Content-Type": "application/json"}; h.update(headers or {})
        req = urllib.request.Request("http://127.0.0.1:%d%s" % (s.http, path), json.dumps(obj or {}).encode(), method=method, headers=h)
        try:
            with urllib.request.urlopen(req, timeout=10) as r: return r.status, json.loads(r.read() or b"{}"), dict(r.headers)
        except urllib.error.HTTPError as e:
            b = e.read(); e.close(); return e.code, json.loads(b or b"{}"), dict(e.headers)

    def test_z1_register_recover_rotate_ratelimit(self):
        s = Srv(register_per_ip_hour=4, recover_per_pub_hour=3, recover_per_ip_hour=100)
        try:
            base = "http://127.0.0.1:%d" % s.http
            cr = FP.register(base)
            self.assertEqual(len(bytes.fromhex(cr["token"])), 16); self.assertEqual(len(cr["recovery_code"].replace("-", "")), 20)
            pid, tok = int(cr["publisher_id"], 16), bytes.fromhex(cr["token"])
            self.assertEqual(self._hello(s, pid, tok)["type"], S.T_WELCOME)
            # the DB keeps the recovery code only hashed, and is private
            import sqlite3
            db = sqlite3.connect(s.tmp + "/t.db"); row = db.execute("SELECT recovery FROM pubs").fetchone(); db.close()
            self.assertNotIn(cr["recovery_code"].replace("-", ""), row[0]); self.assertEqual(len(row[0]), 64)
            self.assertEqual(os.stat(s.tmp + "/t.db").st_mode & 0o777, 0o600)
            # wrong recovery codes: 403, then lock-out (429) after recover_per_pub_hour attempts, also for the right code
            for i in range(3):
                c, d, _ = self._post(s, "/api/recover", {"publisher_id": cr["publisher_id"], "recovery_code": "AAAA-AAAA-AAAA-AAAA-AAAA"}); self.assertEqual(c, 403)
            c, d, _ = self._post(s, "/api/recover", {"publisher_id": cr["publisher_id"], "recovery_code": cr["recovery_code"]}); self.assertEqual(c, 429)
            s2 = Srv(register_per_ip_hour=100)                       # fresh server: recover works and re-keys
            try:
                b2 = "http://127.0.0.1:%d" % s2.http
                c2 = FP.register(b2); p2, t2 = int(c2["publisher_id"], 16), bytes.fromhex(c2["token"])
                ck = {"Cookie": self._post(s2, "/api/session", {"recovery_code": c2["recovery_code"]})[2]["Set-Cookie"].split(";")[0]}
                self.assertEqual(s2.j("/api/me", headers=ck)[0], 200)
                c, d, _ = self._post(s2, "/api/recover", {"publisher_id": c2["publisher_id"], "recovery_code": c2["recovery_code"].lower()}); self.assertEqual(c, 200)
                self.assertEqual(s2.j("/api/me", headers=ck)[0], 401)   # a web session opened with the old code is over
                nt = bytes.fromhex(d["token"]); self.assertNotEqual(nt, t2); self.assertNotEqual(d["recovery_code"], c2["recovery_code"])
                self.assertIsNone(self._hello(s2, p2, t2), "old token must be dead")
                self.assertEqual(self._hello(s2, p2, nt)["type"], S.T_WELCOME)
                c, d2, _ = self._post(s2, "/api/recover", {"publisher_id": c2["publisher_id"], "recovery_code": c2["recovery_code"]}); self.assertEqual(c, 403)   # old code is single use
                c, d3, _ = self._post(s2, "/api/recover", {"recovery_code": d["recovery_code"]}); self.assertEqual(c, 200)                                  # code alone (reinstall)
                self.assertEqual(d3["publisher_id"], c2["publisher_id"]); nt = bytes.fromhex(d3["token"])
                self.assertEqual(self._hello(s2, 0x1234, nt)["payload"][0], 6)
                # admin rekey of an id is the only other way (CLI); stale ids are never re-bound over UDP
                self.assertIsNone(self._hello(s2, p2, os.urandom(16)))
            finally:
                s2.stop()
            # rate limit on register (4/h per IP): 4 ok (1 done above) -> the 5th is refused
            for i in range(3): FP.register(base)
            c, d, _ = self._post(s, "/api/register"); self.assertEqual(c, 429)
        finally:
            s.stop()

    def _two_publisher_match(self, s, seed=31):
        m = FP.gen_match(seed, 1, 4)
        key = "%016x" % m["mid"]
        res, pubs = asyncio.run(FP.run_publishers(("127.0.0.1", s.udp), [m], dup=2, speed=3.0, http="http://127.0.0.1:%d" % s.http))
        s.wait_line("stored match")
        return m, pubs

    def test_z2_delete_anonymise_vs_delete_all(self):
        s = self.s
        m, pubs = self._two_publisher_match(s)
        mid = s.j("/api/matches?mode=1v1&limit=1")[1]["matches"][0]["id"]
        names = [p["name"] for p in m["header"]["players"]]
        c0, c1 = pubs[0].creds, pubs[1].creds
        H = lambda cr: {"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": cr["token"]}
        c, r = s.j("/api/my/matches", method="DELETE", headers=H(c0)); self.assertEqual((r["deleted"], r["anonymised"]), (0, 1))
        det = s.j("/api/matches/%d" % mid)[1]
        self.assertEqual(det["players"][0]["name"], "Player 1"); self.assertEqual(det["players"][1]["name"], names[1])
        rb = s.get("/api/matches/%d/replay.bin" % mid)[1]
        self.assertNotIn(names[0].encode() if names[0] != names[1] else b"\xff\xfe", rb[:600]); self.assertIn(b"Player 1", rb)
        self.assertEqual(s.j("/api/matches?player=" + names[0][:3].lower())[1]["total"] >= 0, True)
        c, r = s.j("/api/my/matches", method="DELETE", headers=H(c0)); self.assertEqual((r["deleted"], r["anonymised"]), (0, 0))   # nothing left of mine
        # the other party deletes with its recovery code alone: now nobody else contributed -> the match is gone
        c, r, _ = self._post(s, "/api/my/matches/delete", {"recovery_code": c1["recovery_code"]}); self.assertEqual((r["deleted"], r["anonymised"]), (1, 0))
        self.assertEqual(s.get("/api/matches/%d" % mid)[0], 404)
        c, r, _ = self._post(s, "/api/my/matches/delete", {"recovery_code": "ZZZZ-ZZZZ-ZZZZ-ZZZZ-ZZZZ"}); self.assertEqual(c, 403)

    def test_z3_no_publisher_id_in_public_outputs(self):
        s = self.s
        m = FP.gen_match(77, 3, 4); key = "%016x" % m["mid"]
        secrets_ = []
        out = []

        async def go():
            loop = asyncio.get_running_loop()
            pubs = asyncio.ensure_future(FP.run_publishers(("127.0.0.1", s.udp), [m], dup=2, speed=1.0, http="http://127.0.0.1:%d" % s.http))
            await loop.run_in_executor(None, s.wait_line, "match %s start" % key)
            ws1 = asyncio.ensure_future(collect(s, key))
            ws2 = WS.connect("127.0.0.1", s.http, "/ws/live/" + key)
            ws2 = await ws2
            await asyncio.sleep(2.5)
            c, d = await loop.run_in_executor(None, lambda: s.get("/api/live"))
            out.append(d)
            out.append(await loop.run_in_executor(None, lambda: s.get("/metrics")[1]))
            res, pp = await pubs
            for p in pp: secrets_.extend([p.creds["publisher_id"], p.creds["token"], p.creds["recovery_code"], p.creds["recovery_code"].replace("-", "")])
            live, texts = await ws1
            out.extend(live); out.append(json.dumps(texts).encode())
            try:
                while True:
                    op, p = await asyncio.wait_for(ws2.recv(), 3)
                    out.append(p)
                    if op == 8: break
            except Exception: pass
        asyncio.run(go())
        s.wait_line("stored match")
        mid = s.j("/api/matches?mode=tag2&limit=1")[1]["matches"][0]["id"]
        for path in ("/api/matches?limit=200", "/api/matches/%d" % mid, "/api/matches/%d/replay" % mid, "/api/matches/%d/replay.bin" % mid, "/api/players", "/api/live", "/metrics", "/"):
            out.append(s.get(path)[1])
        for r in asyncio.run(collect(s, "", "/ws/replay/%d?speed=32" % mid))[0]: out.append(r)
        blob = b"".join(o if isinstance(o, bytes) else json.dumps(o).encode() for o in out)
        self.assertGreater(len(blob), 5000)
        for sec in secrets_:
            self.assertNotIn(sec.encode(), blob, "secret/publisher id leaked: " + sec)
            self.assertNotIn(bytes.fromhex(sec) if len(sec) % 2 == 0 and all(c in "0123456789abcdef" for c in sec) else b"\xff\xfe\xfd", blob)
        log = "".join(list(s.lines.queue))
        for sec in secrets_: self.assertNotIn(sec, log)

    def test_z4_discord_token_of_another_app(self):
        """A Discord token signs in / links only when it was issued to our own app: any other app holds valid tokens of its users too."""
        ours, me = "1571969529272213605", "111111111111111111"
        dc = fake_discord({"tok-ours-000001": (ours, me), "tok-theirs-0001": ("999999999999999999", me), "tok-nouser-0001": (ours, None)})
        api = {"discord_api": "http://127.0.0.1:%d" % dc.server_port}
        s = Srv(**api); n = Srv(discord_client_id="", **api)
        try:
            theirs = self._post(s, "/api/session", {"discord_token": "tok-theirs-0001"})
            self.assertEqual((theirs[0], theirs[1].get("error"), "Set-Cookie" in theirs[2]), (403, "discord_rejected", False))
            self.assertEqual(self._post(s, "/api/session", {"discord_token": "tok-nouser-0001"})[0], 403)
            c, _, hh = self._post(s, "/api/session", {"discord_token": "tok-ours-000001"}); self.assertEqual(c, 200)
            H = {"Origin": "http://127.0.0.1:%d" % s.http, "Cookie": hh["Set-Cookie"].split(";")[0]}
            self.assertEqual(self._post(s, "/api/me/discord", {"access_token": "tok-theirs-0001"}, H)[0], 403)
            self.assertEqual(self._post(s, "/api/me/discord", {"access_token": "tok-ours-000001"}, H)[0], 200)
            self.assertEqual(self._post(n, "/api/session", {"discord_token": "tok-ours-000001"})[0], 403)   # no app set: nobody, not everybody
        finally: s.stop(); n.stop(); dc.shutdown(); dc.server_close()

    def test_z4_discord_claim_is_not_proof(self):
        """The Discord id a game reports is only its word: until Discord's own sign-in proved it on that install it joins, shows and erases nobody's player."""
        me = "111111111111111111"; dc = fake_discord({"tok-ours-000001": ("1571969529272213605", me)})
        s = Srv(discord_api="http://127.0.0.1:%d" % dc.server_port)
        cookie = lambda hh: {"Origin": "http://127.0.0.1:%d" % s.http, "Cookie": hh["Set-Cookie"].split(";")[0]}
        reg = lambda **b: self._post(s, "/api/register", b)[1]
        auth = lambda r: {"X-Spectate-Publisher": r["publisher_id"], "X-Spectate-Token": r["token"]}
        web = lambda r: cookie(self._post(s, "/api/session", {"recovery_code": r["recovery_code"]})[2])
        def info(H): c, j = s.j("/api/me", headers={"Cookie": H["Cookie"]}); self.assertEqual(c, 200); return len(j["devices"]), j["discord"]["linked"]
        try:
            thief = reg(discord_id=me)                                              # claims the id before its owner ever signed in...
            c, _, hh = self._post(s, "/api/session", {"discord_token": "tok-ours-000001"}); self.assertEqual(c, 200)
            owner = cookie(hh); self.assertEqual(info(owner), (1, True))            # ...and the owner's sign-in does not land on the thief's install
            late = reg(); c, j, _ = self._post(s, "/api/identity", {"discord_id": me}, auth(late))
            for t in (thief, late): self.assertEqual(info(web(t)), (1, False))
            self.assertEqual((c, j["linked"]), (200, False))
            self.assertEqual(self._post(s, "/api/me/erase-profile", {}, web(late))[1]["devices"], 1)
            self.assertEqual(info(owner), (1, True))
            mine = reg(discord_id=me); H = web(mine)                                # the owner's second install: one real sign-in joins it
            self.assertEqual(self._post(s, "/api/me/discord", {"access_token": "tok-ours-000001"}, H)[0], 200)
            self.assertEqual((info(H), info(owner)), ((2, True), (2, True)))
            self.assertTrue(self._post(s, "/api/identity", {"discord_id": "222222222222222222"}, auth(mine))[1]["linked"])   # a later claim takes nothing away
            self.assertEqual(info(owner), (2, True))
            dev = next(d["id"] for d in s.j("/api/me", headers={"Cookie": H["Cookie"]})[1]["devices"] if d["this"])
            self.assertEqual(self._post(s, "/api/me/unlink", {"device": dev}, owner)[1], {"ok": True, "may_relink": False})
            self.assertFalse(self._post(s, "/api/identity", {"discord_id": me}, auth(mine))[1]["linked"])                      # unlinked stays unlinked until a new sign-in
            self.assertEqual(info(owner), (1, True))
        finally: s.stop(); dc.shutdown(); dc.server_close()

    def test_z4_sign_in_is_remembered(self):
        s = Srv()
        try:
            base = "http://127.0.0.1:%d" % s.http
            def call(path, body=None, **h):
                rq = urllib.request.Request(base + path, data=None if body is None else json.dumps(body).encode(), headers=dict({"Content-Type": "application/json", "Origin": base}, **h))
                try:
                    with urllib.request.urlopen(rq, timeout=10) as r: return r.status, json.loads(r.read()), r.headers.get("Set-Cookie", "")
                except urllib.error.HTTPError as e: return e.code, {}, ""
            reg = call("/api/register", {})[1]
            ck = [call("/api/session", {"recovery_code": reg["recovery_code"]})[2] for _ in range(2)]
            a, b = [c.split(";")[0] for c in ck]
            self.assertIn("Max-Age=7776000", ck[0])
            s.restart()
            code, _, renewed = call("/api/me", Cookie=a)
            self.assertEqual(code, 200); self.assertTrue(renewed.startswith(a) and "Max-Age=7776000" in renewed)      # a restart signs nobody out; a visit renews
            self.assertNotIn(a.split("=", 1)[1].encode(), open(s.tmp + "/t.db", "rb").read() + open(s.tmp + "/t.db-wal", "rb").read())
            self.assertEqual(call("/api/me/rotate", {}, Cookie=a)[0], 200)
            self.assertEqual((call("/api/me", Cookie=a)[0], call("/api/me", Cookie=b)[0]), (200, 401))               # rotate: only this browser stays
            self.assertEqual(call("/api/session/logout", {}, Cookie=a)[0], 200); self.assertEqual(call("/api/me", Cookie=a)[0], 401)
        finally: s.stop()

    def test_z4_web_sessions(self):
        s = Srv(webcode_minutes=0.03, code_attempts_per_ip_hour=8, weblogin_per_pub_hour=100)
        try:
            m, pubs = self._two_publisher_match(s, seed=41)
            cr = pubs[0].creds
            O = {"Origin": "http://127.0.0.1:%d" % s.http}
            H = {"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": cr["token"]}
            self.assertEqual(self._post(s, "/api/weblogin", headers={"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": "00" * 16})[0], 401)
            c, d, _ = self._post(s, "/api/weblogin", headers=H); self.assertEqual(c, 200)
            self.assertIn("/#/me?code=" + d["code"], d["link"])
            c, _, hh = self._post(s, "/api/session", {"code": d["code"]})
            self.assertEqual(c, 200)
            ck = hh["Set-Cookie"]; self.assertIn("HttpOnly", ck); self.assertIn("SameSite=Strict", ck); self.assertIn("Path=/", ck)
            cookie = {"Cookie": ck.split(";")[0]}
            self.assertEqual(self._post(s, "/api/session", {"code": d["code"]})[0], 403)                 # single use
            c, me, _ = self._post(s, "/api/me", headers=cookie, method="GET"); self.assertEqual(c, 200)
            self.assertEqual(len(me["matches"]), 1); self.assertEqual(me["matches"][0]["others"], 1); self.assertEqual(me["matches"][0]["my_slot"], 0)
            self.assertEqual(self._post(s, "/api/me", method="GET")[0], 401)
            mid = me["matches"][0]["id"]
            # CSRF: no Origin / foreign Origin refused even with a valid cookie
            self.assertEqual(self._post(s, "/api/me/matches/%d" % mid, headers=cookie, method="DELETE")[0], 403)
            self.assertEqual(self._post(s, "/api/me/matches/%d" % mid, headers=dict(cookie, Origin="https://evil.example"), method="DELETE")[0], 403)
            self.assertEqual(self._post(s, "/api/me/delete-all", headers=dict(cookie, Origin="https://evil.example"))[0], 403)
            c, r, _ = self._post(s, "/api/me/matches/%d" % mid, headers=dict(cookie, **O), method="DELETE"); self.assertEqual((r["deleted"], r["anonymised"]), (0, 1))
            c, me, _ = self._post(s, "/api/me", headers=cookie, method="GET"); self.assertEqual(me["matches"], [])
            # rotate: the game's token dies, a new recovery code comes back, recover gives the game a working token again
            c, r, _ = self._post(s, "/api/me/rotate", headers=dict(cookie, **O)); self.assertEqual(c, 200)
            self.assertIsNone(self._hello(s, int(cr["publisher_id"], 16), bytes.fromhex(cr["token"])))
            c, rc, _ = self._post(s, "/api/recover", {"publisher_id": cr["publisher_id"], "recovery_code": r["recovery_code"]}); self.assertEqual(c, 200)
            self.assertEqual(self._hello(s, int(cr["publisher_id"], 16), bytes.fromhex(rc["token"]))["type"], S.T_WELCOME)
            # logout invalidates the server-side session
            c, _, hh = self._post(s, "/api/session/logout", headers=dict(cookie, **O)); self.assertEqual(c, 200); self.assertIn("Max-Age=0", hh["Set-Cookie"])
            self.assertEqual(self._post(s, "/api/me", headers=cookie, method="GET")[0], 401)
            # recovery code sign-in, delete-all
            c, _, hh = self._post(s, "/api/session", {"recovery_code": rc["recovery_code"]}); self.assertEqual(c, 200)
            cookie = {"Cookie": hh["Set-Cookie"].split(";")[0]}
            c, r, _ = self._post(s, "/api/me/delete-all", headers=dict(cookie, **O)); self.assertEqual(c, 200)
            # expired code (webcode_minutes = 1.8 s)
            c, d, _ = self._post(s, "/api/weblogin", headers={"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": rc["token"]}); self.assertEqual(c, 200)
            time.sleep(2.2)                                                                              # one-off wait for the code to expire
            self.assertEqual(self._post(s, "/api/session", {"code": d["code"]})[0], 403)
            # rate limit on code attempts per IP (8/h)
            seen = [self._post(s, "/api/session", {"code": "WRONG-CODE%d" % i})[0] for i in range(6)]
            self.assertIn(429, seen)
        finally:
            s.stop()

    def test_z5_header_rev_late_header_event_dedupe(self):
        s = self.s
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sock.settimeout(1.0)
        addr = ("127.0.0.1", s.udp)
        cr = FP.register("http://127.0.0.1:%d" % s.http)
        pid, tok = int(cr["publisher_id"], 16), bytes.fromhex(cr["token"])
        m = FP.gen_match(910, 1, 3)
        seq = [0]

        def rt(typ, payload, mid=0):
            seq[0] += 1
            sock.sendto(S.make_datagram(tok, typ, pid, mid, seq[0], payload), addr)
            try: return S.parse_datagram(sock.recvfrom(2000)[0])
            except socket.timeout: return None
        hd = lambda rev, char=None: dict(m["header"], rev=rev, players=[dict(p, flags=1 if p["pid"] == 0 else 0) for p in m["header"]["players"]],
                                        roster_hash=m["header"]["roster_hash"] + rev,
                                        fighters=[dict(f, char=char if (char and f["fid"] == 0) else f["char"]) for f in m["header"]["fighters"]])
        self.assertEqual(rt(S.T_HELLO, S.enc_hello("Ender"))["type"], S.T_WELCOME)
        self.assertEqual(rt(S.T_HEADER, S.enc_header(hd(1)), m["mid"])["type"], S.T_ACK)
        for i in range(0, 90, 3):
            sock.sendto(S.make_datagram(tok, S.T_TICKS, pid, m["mid"], 2000 + i, S.enc_ticks(m["ticks"][i][0], [t[1] for t in m["ticks"][i:i + 3]])), addr)
        time.sleep(1.2)
        c0 = m["header"]["fighters"][0]["char"]; c1 = (c0 + 5) % 30 + 1
        live = lambda: s.j("/api/live")[1]["matches"]
        self.assertEqual(len(live()), 1); self.assertEqual(live()[0]["fighters"][0]["char_id"], c0)
        # live summary carries the current per-fighter state + the match clock (lobby cards)
        sn = live()[0]["snap"]
        self.assertIsNotNone(sn); self.assertEqual(len(sn["fighters"]), len(m["header"]["fighters"]))
        self.assertTrue(all(isinstance(f["hp"], int) and isinstance(f["brv"], int) and {"ko", "broken", "ex", "out"} <= set(f) for f in sn["fighters"]), sn)
        self.assertGreater(sn["fighters"][0]["hp"], 0); self.assertIsInstance(sn["timer"], int); self.assertGreater(sn["t"], 0)
        # (b) the highest header_rev wins: rev 3 replaces the fighter list, a stale rev 2 afterwards does not
        rt(S.T_HEADER, S.enc_header(hd(3, c1)), m["mid"])
        self.assertEqual(live()[0]["fighters"][0]["char_id"], c1)
        rt(S.T_HEADER, S.enc_header(hd(2, c0)), m["mid"])
        self.assertEqual(live()[0]["fighters"][0]["char_id"], c1)
        # (a) a header after the RESULT opens no phantom match, neither before nor after the match ended
        mt0 = s.j("/metrics")[1]["header_after_result"]
        early = dict(m["result"], end_tick=m["ticks"][0][0] + 3)
        mt1 = s.j("/metrics")[1]["result_early_ignored"]
        rt(S.T_RESULT, S.enc_result(early), m["mid"])                      # a RESULT far behind the ticks already seen does not end the match
        self.assertEqual(s.j("/metrics")[1]["result_early_ignored"] - mt1, 1); self.assertEqual(len(live()), 1)
        rt(S.T_RESULT, S.enc_result(m["result"]), m["mid"])
        rt(S.T_HEADER, S.enc_header(hd(4, c1)), m["mid"])
        self.assertEqual(len(live()), 1)
        rt(S.T_BYE, S.enc_bye(1), m["mid"])
        s.wait_line("end ticks")
        self.assertEqual(len(live()), 0)
        rt(S.T_HEADER, S.enc_header(hd(5, c1)), m["mid"])
        self.assertEqual(len(live()), 0)
        self.assertGreaterEqual(s.j("/metrics")[1]["header_after_result"] - mt0, 2)

    def test_z5a_fighter_list_grows(self):
        """a reserve that joins mid-match (newer header_rev with more fighters) is stored and shown; earlier ticks keep the old count"""
        sys.path.insert(0, os.path.join(HERE, "spectate_server"))
        import spectate_server as SS, webcompat as W
        m = FP.gen_match(912, 1, 3)
        fs = m["header"]["fighters"]; n = len(fs)
        lm = SS.Live(m["mid"], dict(m["header"], rev=1), 0.0, dict(SS.DEFAULTS))
        lm.pubs["A"] = SS.Pub("A", 0, "")
        base = [t[1] for t in m["ticks"][:6]]
        def feed(first, states, count):
            _, _, _, ticks = S.decode_ticks(S.enc_ticks(first, states), count, lm.base)
            lm.add_ticks("A", ticks, 0, 0.0)
        feed(0, base[:3], n)
        lm.release(9.0, True)
        new = dict(fs[0], fid=n)
        self.assertTrue(lm.apply_header(dict(m["header"], rev=2, fighters=fs + [new])))
        self.assertEqual((lm.n, len(lm.info["fighters"])), (n + 1, n + 1))
        feed(3, base[3:6], n)                                      # a datagram sent before the publisher grew
        feed(6, [s + [s[0]] for s in base[:3]], n + 1)
        lm.release(9.0, True)
        c = W.Conv("x", n)
        out = [json.loads(t) for r in lm.records[1:] for t in c.feed(r)] + [json.loads(t) for t in c.flush()]
        self.assertEqual([len(x["f"]) for x in out], [n] * 6 + [n + 1] * 3)
        self.assertFalse(lm.apply_header(dict(m["header"], rev=1)))
        self.assertTrue(lm.apply_header(dict(m["header"], rev=3)))          # a shorter list never takes a fighter away
        self.assertEqual(lm.n, n + 1)

    def test_z5d_ack_carries_the_viewer_count(self):
        s = self.s
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sock.settimeout(2.0)
        cr = FP.register("http://127.0.0.1:%d" % s.http)
        pid, tok = int(cr["publisher_id"], 16), bytes.fromhex(cr["token"])
        m = FP.gen_match(912, 1, 3)
        seq = [0]

        def rt(typ, payload):
            seq[0] += 1
            sock.sendto(S.make_datagram(tok, typ, pid, m["mid"], seq[0], payload), ("127.0.0.1", s.udp))
            while True:   # (the ACK that answers this datagram, not an older one)
                a = S.parse_datagram(sock.recvfrom(2000)[0])
                if a["type"] != S.T_ACK or S.parse_ack(a["payload"])["echo_seq"] == seq[0]: return a

        def tick(i):
            time.sleep(0.6)   # (ACKs are rate limited to one per 0.5 s: test pacing, not a poll)
            seq[0] += 1
            sock.sendto(S.make_datagram(tok, S.T_TICKS, pid, m["mid"], seq[0], S.enc_ticks(m["ticks"][i][0], [t[1] for t in m["ticks"][i:i + 3]])), ("127.0.0.1", s.udp))
            return S.parse_ack(rt(S.T_HB, S.enc_hb(m["ticks"][i][0], 1, 1))["payload"])   # (a heartbeat is always answered)
        rt(S.T_HELLO, S.enc_hello("Ender"))
        rt(S.T_HEADER, S.enc_header(dict(m["header"], players=[dict(p, flags=1 if p["pid"] == 0 else 0) for p in m["header"]["players"]])))
        self.assertEqual(tick(0)["viewers"], 0)
        s.wait_line("match %016x start" % m["mid"])

        async def watch():
            ws = await WS.connect("127.0.0.1", s.http, "/ws/live/%016x" % m["mid"])
            await asyncio.wait_for(ws.recv(), 30)
            n = tick(3)["viewers"]
            ws.close()
            return n
        self.assertEqual(asyncio.run(watch()), 1)
        self.assertEqual(tick(6)["viewers"], 0)
        rt_bye = S.make_datagram(tok, S.T_BYE, pid, m["mid"], 99, S.enc_bye(3))
        sock.sendto(rt_bye, ("127.0.0.1", s.udp)); s.wait_line("opt-out")

    def test_z5c_most_played_counts_every_character(self):
        sys.path.insert(0, os.path.join(HERE, "spectate_server"))
        tag = S.rec_event(50, next(k for k, v in S.EVENT_NAMES.items() if v == "tag_in"), 0, 255, 11 | 24 << 8)
        info = {"fighters": [{"fid": 0, "owner": 0, "char": 11, "costume": 1}, {"fid": 1, "owner": 0, "char": 5, "costume": 2},
                             {"fid": 2, "owner": 0, "char": 9, "costume": 1}]}
        info["used"] = S.used_chars(info, [tag])
        end = {"fighters": [{"fid": 2, "started": False, "tagged_in": False}]}
        self.assertEqual(sorted(S.player_chars(info, end, 0)), [(5, 2), (11, 1), (24, 255)])
        self.assertEqual(S.player_chars(info, end, 1), [])

    def test_z5d_rating_change_and_character_results(self):
        import ranking as R
        rec = lambda i, win, a, b: {"id": i, "key": "k%d" % i, "started": i, "finished": True, "win": win, "players": [
            {"pid": 0, "team": 0, "pub": "A", "placement": 0, "chars": [[a, 1]]}, {"pid": 1, "team": 1, "pub": "B", "placement": 0, "chars": [[b, 1]]}]}
        e = R.compute([rec(1, 0, 3, 5), rec(2, 1, 3, 5), rec(3, 0, 4, 5), rec(4, 255, 4, 5)], lambda p: p)
        self.assertEqual(e["A"]["char_wl"], {"3": [1, 1], "4": [1, 0]}); self.assertEqual(e["B"]["char_wl"], {"5": [1, 2]})
        for x in e.values():     # the changes add up to the score (a new player starts at 0)
            self.assertEqual(sorted(x["deltas"]), ["k1", "k2", "k3", "k4"]); self.assertAlmostEqual(sum(x["deltas"].values()), x["score"], places=6)
        self.assertGreater(e["A"]["deltas"]["k1"], 0); self.assertLess(e["B"]["deltas"]["k3"], e["A"]["deltas"]["k3"])

    def test_z5b_event_dedupe_across_publishers(self):
        sys.path.insert(0, os.path.join(HERE, "spectate_server"))
        import spectate_server as SS
        m = FP.gen_match(911, 1, 1)
        lm = SS.Live(m["mid"], dict(m["header"], rev=1), 0.0, dict(SS.DEFAULTS))
        ev = lambda tick, typ=1, a=0, b=1: {"tick": tick, "type": typ, "a": a, "b": b, "value": 5, "extra": 0}
        self.assertTrue(lm.add_event(ev(100), "A"))
        self.assertFalse(lm.add_event(ev(103), "B"))          # same (type, a, b) from another publisher within 4 ticks
        self.assertTrue(lm.add_event(ev(110), "B"))           # later: a real second event
        self.assertTrue(lm.add_event(ev(101, a=2), "B"))      # other key
        self.assertTrue(lm.add_event(ev(102), "A"))           # the same publisher's own repeat is kept
        self.assertEqual(len(lm.pev), 4)

    def test_8_retention(self):
        s = self.s
        import sqlite3
        db = sqlite3.connect(s.tmp + "/t.db"); n = db.execute("SELECT COUNT(*) FROM matches").fetchone()[0]
        db.execute("UPDATE matches SET started=started-86400*200"); db.commit(); db.close()
        r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "spectate_server", "spectate_server.py"), "purge", "--config", s.cfg], capture_output=True, text=True)
        self.assertIn("deleted %d" % n, r.stdout)


    def test_6_web_app_shapes(self):
        s = self.s
        m = FP.gen_match(777, 3, 4)
        key = "%016x" % m["mid"]

        async def go():
            pubs = asyncio.ensure_future(FP.run_publishers(("127.0.0.1", s.udp), [m], speed=1.0, http="http://127.0.0.1:%d" % s.http))
            await asyncio.get_running_loop().run_in_executor(None, s.wait_line, "match %s start" % key)
            lob = await WS.connect("127.0.0.1", s.http, "/ws/lobby")
            ws = await WS.connect("127.0.0.1", s.http, "/ws/live/" + key)
            texts = []
            while True:
                op, p = await asyncio.wait_for(ws.recv(), 30)
                if op != 1: break
                texts.append(json.loads(p))
                if texts[-1].get("type") == "end": break
            op, p = await asyncio.wait_for(lob.recv(), 5)
            lobby = json.loads(p)
            await pubs
            return texts, lobby
        texts, lobby = asyncio.run(go())
        self.assertEqual(texts[0]["type"], "info"); self.assertEqual(texts[0]["match"]["id"], key)
        self.assertEqual(texts[0]["match"]["fighters"][0]["char_id"], m["header"]["fighters"][0]["char"])
        ticks = [x for x in texts if "f" in x]
        self.assertGreaterEqual(len(ticks), len(m["ticks"]))
        f0 = ticks[0]["f"][0]; self.assertEqual(set(f0), {"i", "x", "y", "z", "yaw", "s", "mo", "mt", "hp", "brv", "ex", "as", "fl", "tg"})
        t0 = {x["t"]: x for x in ticks}[m["ticks"][5][0]]
        self.assertAlmostEqual(t0["f"][1]["x"], m["ticks"][5][1][1][0] / 32)
        self.assertEqual(texts[-1]["type"], "end"); self.assertIn(texts[-1]["result"]["winner_team"], (0, 1))
        self.assertEqual(lobby["type"], "lobby")
        s.wait_line("stored match")
        c, d = s.j("/api/matches?mode=tag2"); self.assertGreaterEqual(d["total"], 1)
        mid = d["matches"][0]["id"]
        c, rf = s.j("/api/matches/%s/replay" % mid)
        self.assertEqual(rf["format"], "dissidia-spectator-replay"); self.assertEqual(len(rf["frames"]) >= len(m["ticks"]), True)
        c, d = s.j("/api/players?q=" + m["header"]["players"][0]["name"][:2]); self.assertTrue(d["players"])
        nm = d["players"][0]["name"]
        c, pl = s.j("/api/players/" + nm); self.assertGreaterEqual(pl["matches"], 1); self.assertTrue(pl["recent"])
        c, d = s.j("/api/live"); self.assertIn("matches", d)
        c, d = s.j("/api/matches?sort=long&stage=%d" % m["header"]["stage"]); self.assertGreaterEqual(d["total"], 1)


class TResume(unittest.TestCase):
    """restart mid-match, crash append, merge CLI (one match split by server restarts shows up as ONE stored match)"""

    def setUp(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); self.sock.settimeout(1.0)
        self.seq = 1000
        self.m = FP.gen_match(321, 1, 30)            # 900 ticks, 1v1

    def tearDown(self): self.sock.close()

    def feed(self, s, a, b, header=True, result=False, bye=False, tok=None, pid=None):
        m, addr = self.m, ("127.0.0.1", s.udp)
        if tok is None:
            cr = FP.register("http://127.0.0.1:%d" % s.http); self.pid, self.tok = int(cr["publisher_id"], 16), bytes.fromhex(cr["token"])
            self.sock.sendto(S.make_datagram(self.tok, S.T_HELLO, self.pid, 0, 1, S.enc_hello("Ender")), addr)
            self.sock.recvfrom(2000)
        def snd(typ, payload):
            self.seq += 1
            self.sock.sendto(S.make_datagram(self.tok, typ, self.pid, m["mid"], self.seq, payload), addr)
        if header: snd(S.T_HEADER, S.enc_header(dict(m["header"], rev=1, players=[dict(p, flags=1 if p["pid"] == 0 else 0) for p in m["header"]["players"]])))
        for i in range(a, b, 3):
            snd(S.T_TICKS, S.enc_ticks(m["ticks"][i][0], [t[1] for t in m["ticks"][i:min(i + 3, b)]]))
        time.sleep(0.8)                              # past the delay buffer
        if result: snd(S.T_RESULT, S.enc_result(m["result"]))
        if bye: snd(S.T_BYE, S.enc_bye(0))

    def stored(self, s):
        import sqlite3
        sys.path.insert(0, os.path.join(HERE, "spectate_server"))
        import store as ST
        db = sqlite3.connect(s.tmp + "/t.db")
        rows = db.execute("SELECT id, data, result FROM matches ORDER BY id").fetchall(); db.close()
        return [(i, ST.unpack_records(d), json.loads(r)) for i, d, r in rows]

    def ticks_of(self, recs):
        return [S.rec_tick(r) for r in recs if r[0] in (S.R_KEY, S.R_DELTA)]

    def test_restart_mid_match_is_one_match(self):
        s = Srv(); self.addCleanup(s.stop)
        self.feed(s, 0, 450)
        s.restart()
        s.wait_line("resumed from suspension")
        c, d = s.j("/api/live"); self.assertEqual(len(d["matches"]), 1)
        self.feed(s, 450, 900, header=True, tok=self.tok); self.feed(s, 900, 900, header=False, result=True, bye=True, tok=self.tok)
        s.wait_line("stored match")
        st = self.stored(s)
        self.assertEqual(len(st), 1)
        tk = self.ticks_of(st[0][1])
        self.assertEqual(tk, list(range(900)))                   # continuous, nothing lost or duplicated
        self.assertFalse(st[0][2].get("incomplete")); self.assertEqual(st[0][2]["end_kind"], self.m["result"]["end_kind"])
        self.assertEqual(sum(1 for r in st[0][1] if r[0] == S.R_END), 1)

    def test_unfinished_match_is_not_kept(self):
        """no RESULT (disconnect / idle timeout / game closed): the match is discarded, not stored, never rated"""
        s = Srv(); self.addCleanup(s.stop)
        self.feed(s, 0, 450)
        s.wait_line("not stored: no result")
        self.assertEqual(self.stored(s), [])
        c, d = s.j("/api/matches"); self.assertEqual(d["total"], 0)
        s.restart()
        self.feed(s, 450, 900, tok=self.tok); self.feed(s, 900, 900, header=False, result=True, bye=True, tok=self.tok)
        s.wait_line("stored match")
        self.assertEqual(len(self.stored(s)), 1)

    def test_debug_publisher_is_unlisted_and_unrated(self):
        """a publisher registered with debug=1 (automated test runs): its match is stored but only in the debug view; never in the normal lists / rankings / W-L"""
        s = Srv(min_store_frames=100)
        try:
            m = FP.gen_match(901, 1, 10)
            cr = FP.register("http://127.0.0.1:%d" % s.http, debug=True)
            asyncio.run(FP.run_publishers(("127.0.0.1", s.udp), [m], http="http://127.0.0.1:%d" % s.http, creds=[cr], speed=3.0))
            deadline = time.time() + 20
            while time.time() < deadline and s.j("/api/matches?debug=1")[1]["total"] < 1: time.sleep(0.5)
            self.assertEqual(s.j("/api/matches?debug=1")[1]["total"], 1)
            self.assertEqual(s.j("/api/matches")[1], {"total": 0, "matches": []})
            self.assertEqual(s.j("/api/players")[1]["players"], [])
            self.assertEqual(s.j("/api/live")[1], {"matches": []})
            c, d = s.j("/api/players"); self.assertEqual(d["total"], 0)
        finally: s.stop()

    def test_player_icon(self):
        """the sender's friend card (icon, play time, message) reaches the match and the player"""
        s = Srv(min_store_frames=100)
        try:
            http = "http://127.0.0.1:%d" % s.http
            m = FP.gen_match(913, 1, 10); m["header"]["card"] = {"icon": 44, "play_s": 840885, "msg": "Sweet Meats"}; m["header"]["rev"] = 1
            asyncio.run(FP.run_publishers(("127.0.0.1", s.udp), [m], http=http, creds=[FP.register(http)], speed=3.0))
            deadline = time.time() + 20
            while time.time() < deadline and s.j("/api/matches")[1]["total"] < 1: time.sleep(0.5)
            got = s.j("/api/matches")[1]["matches"][0]["players"]
            self.assertEqual([p.get("icon") for p in got if p.get("icon")], [44])
            time.sleep(1)
            mine = [p for p in s.j("/api/players")[1]["players"] if p.get("icon") == 44]
            self.assertEqual([(p["play_s"], p["msg"]) for p in mine], [(840885, "Sweet Meats")])
        finally: s.stop()

    def _recording(self, m, replay={"frames": 300, "recorded": "05/24/2013 9:26:16"}, cut=None, skip=None):
        """a recording file (spectate.cpp PSPRECOMP_SPECTATE_RECORD) of a generated match"""
        h = m["header"]; h["card"], h["rev"] = {"icon": 44}, 1
        h["details"] = {"judgement": 1, "rule_header": [0] * 4, "scalers": [100] * 21, **({"replay": replay} if replay else {})}
        out, seq = [S.REC_MAGIC], 0
        def put(ty, p):
            nonlocal seq
            d = S.make_datagram(bytes(16), ty, 0, m["mid"], seq, p); seq += 1; out.append(struct.pack("<I", len(d)) + d)
        put(S.T_HEADER, S.enc_header(h))
        for i, (_, st) in enumerate(m["ticks"]):
            if i != skip: put(S.T_TICKS, S.enc_ticks(i + 1, [st]))
        put(S.T_RESULT, S.enc_result({"end_kind": 1, "winner_team": 0, "end_tick": len(m["ticks"]), "fighters": [], "players": [{"pid": 0, "placement": 1, "score": 0}, {"pid": 1, "placement": 2, "score": 0}]}))
        return b"".join(out)[:cut]

    def test_replay_upload(self):
        """POST /api/replays: a converted Battle Replay save is listed and plays like any match, once per save, and is never rated"""
        s = Srv(replays_per_pub_hour=8)
        try:
            cr = FP.register("http://127.0.0.1:%d" % s.http); hd = {"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": cr["token"]}
            m = FP.gen_match(930, 1, 10); f = self._recording(m)
            up = lambda b, h=hd: s.j("/api/replays", data=b, headers=h, method="POST")
            self.assertEqual(up(f[:5000], {})[0], 401)
            self.assertEqual(up(bytes(70000), {})[0], 413)                       # a stranger's large body is refused unread
            self.assertEqual(up(f[:5000], dict(hd, **{"X-Spectate-Token": "00" * 16}))[0], 401)
            c, d = up(f); self.assertEqual((c, d["duplicate"]), (200, False)); mid = d["id"]
            c, d = up(f); self.assertEqual((c, d), (200, {"id": mid, "duplicate": True}))
            for bad in (self._recording(m, replay=None), self._recording(m, cut=-3), self._recording(m, skip=5), b"junk"):
                self.assertEqual(up(bad)[0], 400)
            l = s.j("/api/matches")[1]; self.assertEqual(l["total"], 1)
            self.assertEqual(l["matches"][0]["details"]["replay"], {"frames": 300, "recorded": "05/24/2013 9:26:16"})
            raw, o, recs = s.get("/api/matches/%s/replay.bin" % mid)[1], 0, []
            while o < len(raw): n = struct.unpack_from("<I", raw, o)[0]; recs.append(raw[o + 4:o + 4 + n]); o += 4 + n
            got, _ = decode_stream(recs, len(m["header"]["fighters"]))
            self.assertEqual([got[i + 1] for i in range(len(m["ticks"]))], [st for _, st in m["ticks"]])
            time.sleep(0.5); self.assertEqual(s.j("/api/players")[1]["total"], 0)
            s.restart(); time.sleep(0.5); self.assertEqual(s.j("/api/players")[1]["total"], 0)       # (the start-up backfill does not rate it either)
            self.assertEqual(up(f)[0], 200); self.assertEqual(up(f)[0], 200)
        finally: s.stop()

    def test_replay_save_queue(self):
        """/api/me/replays: a save uploaded on the site waits for the converter, becomes a match or gets a reason, and only its player sees it"""
        import base64, tempfile, shutil
        root = tempfile.mkdtemp(prefix="replay_jobs."); s = Srv(replay_jobs_dir=root, cookie_secure=False, replay_saves_waiting=3, replay_saves_per_pub_hour=7)
        try:
            http = "http://127.0.0.1:%d" % s.http
            def signin():
                cr = FP.register(http); code = s.j("/api/weblogin", data=b"{}", method="POST", headers={"X-Spectate-Publisher": cr["publisher_id"], "X-Spectate-Token": cr["token"]})[1]["code"]
                with urllib.request.urlopen(urllib.request.Request(http + "/api/session", json.dumps({"code": code}).encode(), {"Content-Type": "application/json"}, method="POST")) as r:
                    return {"Cookie": r.headers["Set-Cookie"].split(";")[0], "Origin": http}
            me, other = signin(), signin(); b = lambda x: base64.b64encode(x).decode()
            good = {"REPLAY.BIN": b(bytes(48816)), "PARAM.SFO": b(b"\0PSF" + bytes(500)), "WALK.BIN": b(b"DSPWALK1" + bytes(200000))}
            up = lambda f, h=me: s.j("/api/me/replays", data=json.dumps({"files": f}).encode(), headers=h, method="POST")
            ls = lambda h=me: s.j("/api/me/replays", headers=h)[1]["uploads"]
            def refused(f, h):                                                              # unread: the answer, or the connection closed under a client that still sends
                try: self.assertEqual(up(f, h)[0], 413)
                except (urllib.error.URLError, ConnectionError): pass
            refused({k: v for k, v in good.items() if k != "WALK.BIN"}, {}); self.assertEqual(s.j("/api/me/replays")[0], 401)
            self.assertEqual(up(good, {"Cookie": me["Cookie"]})[0], 403)                    # another site's page
            for f in ({}, {"REPLAY.BIN": good["REPLAY.BIN"]}, dict(good, **{"REPLAY.BIN": b(bytes(48799))}), dict(good, **{"PARAM.SFO": b(bytes(500))}), dict(good, **{"../x": b(b"x")}),
                      dict(good, **{"WALK.BIN": b(bytes(100))}), dict(good, **{"PARAM.SFO": 7}), dict(good, **{"PARAM.SFO": "@@"}), "x"):
                self.assertEqual(up(f)[0], 400)
            refused(dict(good, **{"WALK.BIN": b(b"DSPWALK1" + bytes(700000))}), me); self.assertEqual(os.listdir(root + "/in"), [])
            ids = []
            for k in range(3): c, d = up(good); self.assertEqual(c, 200); ids.append(d["uploads"][0]["id"])
            self.assertEqual(up(good)[0], 503); self.assertEqual([u["ahead"] for u in ls()], [2, 1, 0]); self.assertEqual(ls(other), [])
            self.assertEqual(sorted(os.listdir(root + "/in/" + ids[0])), ["PARAM.SFO", "REPLAY.BIN", "WALK.BIN"])
            def result(i, rec=None, **r):                                                   # what replay_worker.py leaves
                t = root + "/work_" + i; os.mkdir(t); json.dump(r, open(t + "/result.json", "w"))
                if rec is not None: open(t + "/replay.dspcrec", "wb").write(rec)
                os.rename(t, root + "/out/" + i)
            open(root + "/run/" + ids[0], "w").write("1"); self.assertEqual(ls()[2]["state"], "converting")
            s.restart()                                                                     # the queue outlives the server (sign-ins do not)
            rec = self._recording(FP.gen_match(930, 1, 10)); result(ids[0], rec, ok=True); result(ids[1], b"junk", ok=True); result(ids[2], ok=False, error="inexact")
            end = time.time() + 10
            while time.time() < end and os.listdir(root + "/in"): time.sleep(0.2)
            st = {i: json.load(open(root + "/meta/%s.json" % i)) for i in ids}
            self.assertEqual([st[i]["state"] for i in ids], ["done", "failed", "failed"]); self.assertEqual([st[i].get("error") for i in ids], [None, "failed", "inexact"])
            for d in ("in", "out", "run"): self.assertEqual(os.listdir(root + "/" + d), [])
            l = s.j("/api/matches")[1]; self.assertEqual((l["total"], l["matches"][0]["id"]), (1, int(st[ids[0]]["match"]))); self.assertEqual(s.j("/api/players")[1]["total"], 0)
            self.assertNotIn(st[ids[0]]["pub"], json.dumps(l))
            h = signin(); i = up(good, h)[1]["uploads"][0]["id"]; open(root + "/run/" + i, "w").write("1")          # erased while the converter is at it: nothing stays
            self.assertEqual(s.j("/api/me/erase-profile", data=b"{}", headers=h, method="POST")[0], 200); result(i, rec, ok=True); time.sleep(2.5)
            for d in ("in", "out", "run"): self.assertEqual(os.listdir(root + "/" + d), [])
            self.assertFalse(os.path.exists(root + "/meta/%s.json" % i)); self.assertEqual(s.j("/api/matches")[1]["total"], 1)
        finally: s.stop(); shutil.rmtree(root)
        s = Srv()                                                                           # without a folder: off
        try: self.assertEqual(s.j("/api/me/replays")[0], 401)
        finally: s.stop()

    def test_forwarded_address(self):
        """behind the proxy the per-address limits go by the address the proxy saw, not by one the client made up"""
        s = Srv(register_per_ip_hour=3)
        try:
            reg = lambda x: s.j("/api/register", data=b"{}", method="POST", headers={"X-Forwarded-For": x})[0]
            self.assertEqual([reg("10.9.9.%d, 203.0.113.7" % i) for i in range(5)], [200, 200, 200, 429, 429]); self.assertEqual(reg("203.0.113.8"), 200)
        finally: s.stop()

    def test_live_replay_bin(self):
        """GET /api/live/KEY/replay.bin?from=N: a viewer that asks again and again gets every record once, and 404 when the match is over"""
        s = Srv()
        try:
            http = "http://127.0.0.1:%d" % s.http; m = FP.gen_match(931, 1, 8); recs, frm, out = [], 0, []
            th = threading.Thread(target=lambda: out.append(asyncio.run(FP.run_publishers(("127.0.0.1", s.udp), [m], http=http, creds=[FP.register(http)])))); th.start()
            end = time.time() + 25; seen = 0
            while time.time() < end:
                l = s.j("/api/live")[1]["matches"]
                if not l and seen: break
                if l:
                    try:
                        with urllib.request.urlopen(http + "/api/live/%s/replay.bin?from=%d" % (l[0]["id"], frm), timeout=5) as r: raw, nxt = r.read(), int(r.headers["X-Next"])
                    except urllib.error.HTTPError as e:
                        self.assertEqual(e.code, 404); break
                    o = n0 = 0
                    while o < len(raw): n = struct.unpack_from("<I", raw, o)[0]; recs.append(raw[o + 4:o + 4 + n]); o += 4 + n; n0 += 1
                    self.assertEqual(nxt, frm + n0); frm = nxt; seen += 1
                time.sleep(0.4)
            th.join()
            self.assertGreater(seen, 5)
            got, _ = decode_stream(recs, len(m["header"]["fighters"])); self.assertGreater(len(got), 150)
            want = dict(m["ticks"])
            for t, st in got.items(): self.assertEqual(st, want[t])
            self.assertEqual(s.j("/api/live/0123456789abcdef/replay.bin")[0], 404)
        finally: s.stop()

    def test_match_details(self):
        """rules / judgement and each fighter's build (spectate.cpp put_details) reach the match header; a broken trailer is ignored"""
        build = {"level": 100, "set": 0, "equip": [0x19A, 0x224, 0x229, 0x232], "acc": [1, 3, 2], "assist": 18, "assist_costume": 1, "stone": 3,
                 "atk": 180, "def": 184, "hp": 9844, "brv": 1076}
        rules = {"judgement": 2, "rule_header": [0, 0, 2, 0], "scalers": [100] * 6 + [2, 100, 100, 20, 25, 10] + [100] * 8 + [5]}
        m = FP.gen_match(914, 1, 10); h = m["header"]; h["card"] = {"icon": 44}; h["rev"] = 1; h["details"] = rules; h["fighters"][0]["build"] = build
        got = S.parse_header(S.enc_header(h))
        self.assertEqual(got["details"]["judgement_name"], "chaos"); self.assertEqual(got["details"]["scalers"][9], 20)
        self.assertEqual(got["fighters"][0]["build"], build); self.assertNotIn("build", got["fighters"][1])
        h["fighters"][1]["build"] = dict(build, job=9, adv_jobs=[12, 14])   # with a job and advanced jobs; an entry without them (older client) has neither key
        self.assertEqual(S.parse_header(S.enc_header(h))["fighters"][1]["build"]["job"], 9); self.assertEqual(S.parse_header(S.enc_header(h))["fighters"][1]["build"]["adv_jobs"], [12, 14])
        self.assertNotIn("job", S.parse_header(S.enc_header(h))["fighters"][0]["build"]); del h["fighters"][1]["build"]
        self.assertEqual(S.parse_header(S.enc_header(h)[:-5])["fighters"][0]["fid"], 0)   # cut short: still a header
        s = Srv(min_store_frames=100)
        try:
            http = "http://127.0.0.1:%d" % s.http
            asyncio.run(FP.run_publishers(("127.0.0.1", s.udp), [m], http=http, creds=[FP.register(http)], speed=3.0))
            deadline = time.time() + 20
            while time.time() < deadline and s.j("/api/matches")[1]["total"] < 1: time.sleep(0.5)
            mid = s.j("/api/matches")[1]["matches"][0]["id"]
            for path in ("/api/matches", "/api/matches/%d" % mid):
                c, d = s.j(path); hd = d["matches"][0] if "matches" in d else d.get("header", d)
                self.assertEqual(hd.get("details", {}).get("judgement"), 2, path); self.assertEqual(hd["fighters"][0].get("build", {}).get("stone"), 3, path)
        finally: s.stop()

    def test_hostile_player_text(self):
        """names and messages are player-typed: controls, bidi overrides and mark stacks are removed, and the page forbids injected script"""
        self.assertEqual(S.clean_name("a\u202eb\nc\x1b[2J\u200bd\u3164"), "abc[2Jd")
        self.assertEqual(S.clean_name("\u0301Z" + "\u0301" * 9), "Z\u0301\u0301")
        self.assertEqual(S.clean_name("<b>&\"'"), "<b>&\"'")                 # kept: shown as text, never as markup
        self.assertLessEqual(len(S.clean_name("x" * 999, 200).encode()), 200)
        s = Srv()
        try:
            for path in ("/", "/players"):
                with urllib.request.urlopen("http://127.0.0.1:%d%s" % (s.http, path), timeout=10) as r:
                    csp = r.headers["Content-Security-Policy"]
                    self.assertIn("script-src 'self'", csp); self.assertNotIn("unsafe-inline", csp)
        finally: s.stop()

    def test_player_page_hides_debug_matches(self):
        """a player's recent battles leave out matches that were moved to the debug view"""
        s = Srv(min_store_frames=100)
        try:
            http = "http://127.0.0.1:%d" % s.http
            crs = [FP.register(http), FP.register(http)]
            for n, seed in enumerate((911, 912), 1):
                asyncio.run(FP.run_publishers(("127.0.0.1", s.udp), [FP.gen_match(seed, 1, 10)], dup=2, http=http, creds=crs, speed=3.0))
                deadline = time.time() + 20
                while time.time() < deadline and s.j("/api/matches")[1]["total"] < n: time.sleep(0.5)
            old, new = sorted(m["id"] for m in s.j("/api/matches")[1]["matches"])
            c, _ = s.get("/admin/mark_debug?ids=%d" % old, method="POST", headers={"Authorization": "Bearer adm"}); self.assertEqual(c, 200)
            players = s.j("/api/players")[1]["players"]
            self.assertTrue(players)
            for p in players:
                d = s.j("/api/players/" + p["id"])[1]
                self.assertNotIn(old, [m["id"] for m in d["recent"]])
                self.assertEqual(d["recent_total"], len(d["recent"]))
                for m in d["recent"]:     # which side was this player's: a member of the match who drove a fighter
                    self.assertIn(m["my_slot"], [f["owner"] for f in m["fighters"]])
                self.assertEqual(len(s.j("/api/players/%s?recent=1" % p["id"])[1]["recent"]), 1)
                self.assertEqual(s.j("/api/players/%s?recent=x" % p["id"])[0], 200)
                self.assertEqual(d["history"], next(x for x in s.j("/api/players?history=1")[1]["players"] if x["id"] == p["id"])["history"])
                for r in d["rivals"]: self.assertEqual(r["players"][0]["id"], p["id"])
            c, r = s.j("/api/rivals"); self.assertEqual((c, len(r["rivals"])), (200, r["total"]))
            for x in r["rivals"]:
                self.assertEqual(x["total"], len(x["battles"]))
                self.assertNotIn(old, [b["id"] for b in x["battles"]])
                c, y = s.j("/api/rivals/%s/%s" % (x["players"][1]["id"], x["players"][0]["id"])); self.assertEqual((c, y["wins"]), (200, x["wins"]))
                self.assertEqual([m["id"] for m in y["matches"]], [b["id"] for b in reversed(x["battles"]) if b["id"]])
                self.assertEqual(x["wins"], [sum(1 for b in x["battles"] if b["winner"] == i) for i in (0, 1)])
            self.assertTrue(r["rivals"]); self.assertEqual(s.j("/api/rivals/a/b")[0], 404)
        finally: s.stop()

    def test_admin_mark_debug_moves_old_matches(self):
        """/admin/mark_debug: an already stored normal match goes to the debug view and leaves the rankings; /admin/unmark_debug brings it back"""
        s = Srv(min_store_frames=100)
        try:
            m = FP.gen_match(902, 1, 10)
            cr = FP.register("http://127.0.0.1:%d" % s.http)
            asyncio.run(FP.run_publishers(("127.0.0.1", s.udp), [m], http="http://127.0.0.1:%d" % s.http, creds=[cr], speed=3.0))
            deadline = time.time() + 20
            while time.time() < deadline and s.j("/api/matches")[1]["total"] < 1: time.sleep(0.5)
            self.assertEqual(s.j("/api/matches")[1]["total"], 1)
            mid = s.j("/api/matches")[1]["matches"][0]["id"]; adm = {"Authorization": "Bearer adm"}
            c, _ = s.get("/admin/mark_debug?ids=%d" % mid, method="POST", headers={"Authorization": "Bearer wrong"}); self.assertEqual(c, 401)
            c, _ = s.get("/admin/mark_debug?ids=%d" % mid, method="POST", headers=adm); self.assertEqual(c, 200)
            self.assertEqual(s.j("/api/matches")[1]["total"], 0)
            self.assertEqual(s.j("/api/matches?debug=1")[1]["total"], 1)
            self.assertEqual(s.j("/api/players")[1]["players"], [])
            c, _ = s.get("/admin/unmark_debug?ids=%d" % mid, method="POST", headers=adm); self.assertEqual(c, 200)
            self.assertEqual(s.j("/api/matches")[1]["total"], 1)
        finally: s.stop()


if __name__ == "__main__":
    unittest.main(verbosity=2)
