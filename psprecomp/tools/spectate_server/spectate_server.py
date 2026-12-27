#!/usr/bin/env python3
"""Dissidia spectator service: ingest (UDP + HTTP POST) -> live WebSocket API -> SQLite history/replay -> static web app.

stdlib only (Python >= 3.9), one process, asyncio, separate from the unauthenticated ad-hoc relay.
  spectate_server.py serve [--config FILE]
  spectate_server.py tokens | revoke TOKEN | unrevoke TOKEN | purge | stats   (TOKEN = the 16-hex publisher id; the token itself is a secret the server only uses to check tags)
Config: JSON, see spectate_server.example.json (all keys optional). See README.md for the API and deploy steps.
"""
import argparse, threading, math, asyncio, base64, hashlib, hmac, json, re, secrets, logging, mimetypes, os, signal, struct, sys, time
from urllib.parse import urlsplit, parse_qs, unquote

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import schema as S
import webcompat as W
import ranking as R
import ranknotify as RN
import identity as ID
import replay_jobs as RJ
from store import Store, unpack_records
from analytics import Analytics

log = logging.getLogger("spectate")
TICK = 1 / 30
DEFAULTS = {
    "http_host": "127.0.0.1", "http_port": 8800, "udp_host": "0.0.0.0", "udp_port": 27610,
    "db_path": "~/.local/state/dissidia-spectate/spectate.db", "static_dir": "", "cors": True,
    "delay_ms": 750, "idle_timeout_s": 15, "min_store_frames": 300, "max_replay_bytes": 4000000, "replays_per_pub_hour": 60, "replay_jobs_dir": "", "replay_saves_per_pub_hour": 10, "replay_saves_waiting": 5, "replay_saves_waiting_all": 100, "max_match_s": 3600,
    "active_silence_s": 3.0, "merge_window_s": 90, "resume_window_s": 600,
    "max_live_matches": 200, "max_live_per_pub": 2, "max_viewers": 3000, "max_viewers_per_ip": 100,
    "pub_pps": 40, "pub_burst": 120, "pub_bps": 8192, "ip_pps": 1500, "ip_burst": 3000, "register_per_ip_hour": 10, "recover_per_ip_hour": 20, "recover_per_pub_hour": 5,
    "decimate_above_live": 300, "k_max": 4, "motd": "", "base_path": "",
    "elect_hysteresis": 15, "elect_dwell_s": 3.0, "viewer_degrade_bytes": 65536, "public_url": "", "cookie_secure": True, "session_hours": 2160, "webcode_minutes": 10,
    "weblogin_per_pub_hour": 10, "code_attempts_per_ip_hour": 30, "viewer_kick_bytes": 4194304, "viewer_sndbuf": 0,
    "keep_days": 90, "max_matches": 20000, "max_db_mb": 4096, "purge_every_s": 3600,
    "min_rated_matches": 5, "link_per_ip_hour": 30, "discord_client_id": "1571969529272213605", "rank_per_pub_hour": 240, "ident_per_pub_hour": 120,
    "admin_key": "", "trust_proxy_header": True, "log_level": "INFO",
}


def now_m():
    return time.monotonic()


# The page shows player-typed names and messages. It inserts them as text only; this is the second line: no inline or foreign script can run in it.
PAGE_CSP = "script-src 'self' 'wasm-unsafe-eval' blob:; object-src 'none'; base-uri 'none'; frame-ancestors 'self'"


def humans_opposed(info):
    """15 Dec (user: only human games are recorded and ranked): True when players' fighters stand on at least two different teams. A fighter
    counts as a player's when its owner is a pid of INFO.players (255 = CPU); a fight against CPUs, co-op against CPUs included, is False."""
    pids = {p.get("pid") for p in info.get("players", [])}
    return len({f.get("team") for f in info.get("fighters", []) if f.get("owner", 255) != 255 and f.get("owner") in pids}) >= 2

class Bucket:
    __slots__ = ("rate", "burst", "t", "ts")

    def __init__(self, rate, burst):
        self.rate, self.burst, self.t, self.ts = rate, burst, burst, now_m()

    def take(self, cost=1):
        n = now_m()
        self.t = min(self.burst, self.t + (n - self.ts) * self.rate); self.ts = n
        if self.t >= cost:
            self.t -= cost
            return True
        return False


def ws_frame(op, payload):
    n = len(payload)
    h = bytes([0x80 | op]) + (bytes([n]) if n < 126 else b"\x7e" + struct.pack(">H", n) if n < 65536 else b"\x7f" + struct.pack(">Q", n))
    return h + payload


async def ws_read(reader, limit=65536):
    """-> (opcode, payload) of one complete message (control frames returned as they come)"""
    data, op0 = b"", None
    while True:
        b0, b1 = await reader.readexactly(2)
        op, fin, ln, masked = b0 & 15, b0 & 0x80, b1 & 0x7F, b1 & 0x80
        if ln == 126: ln = struct.unpack(">H", await reader.readexactly(2))[0]
        elif ln == 127: ln = struct.unpack(">Q", await reader.readexactly(8))[0]
        if ln > limit: raise ValueError("ws frame too big")
        mask = await reader.readexactly(4) if masked else None
        p = await reader.readexactly(ln) if ln else b""
        if mask and ln:
            p = (int.from_bytes(p, "big") ^ int.from_bytes((mask * (ln // 4 + 1))[:ln], "big")).to_bytes(ln, "big")
        if op >= 8:
            return op, p
        if op0 is None: op0 = op
        data += p
        if fin:
            return op0, data


class Link:
    """per-publisher link quality: loss (sequence gaps), jitter, late/out-of-order ticks, bandwidth, client-reported RTT, score, budget"""
    LEVELS = [(0, 0, 4), (1, 2000, 4), (2, 1200, 4), (3, 300, 4)]          # level -> (decimate-1 offset unused, budget_bps, k_max)

    def __init__(self):
        self.last_seq = None
        self.lost = self.got = 0
        self.loss = 0.0
        self.ooo = 0
        self.hb_jit = self.tjit = 0.0
        self.last_hb = self.last_tarr = self.last_tfirst = None
        self.bytes = 0
        self.bw = 0.0
        self.rtt = None
        self.ticks_in = self.ticks_late = 0
        self.late_ewma = 0.0
        self.score = 100.0
        self.t_upd = now_m()
        self.level, self.want, self.want_since = 0, 0, now_m()

    def on_datagram(self, seq, nbytes, t, hb):
        self.bytes += nbytes
        if self.last_seq is None:
            self.last_seq = seq
        else:
            d = (seq - self.last_seq) & 0xFFFFFFFF
            if 0 < d < 0x80000000:
                self.lost += d - 1; self.got += 1; self.last_seq = seq
            else:
                self.ooo += 1; self.got += 1
                if self.lost > 0: self.lost -= 1
        if hb:
            if self.last_hb is not None:
                self.hb_jit += (abs((t - self.last_hb) - 1.0) - self.hb_jit) / 8
            self.last_hb = t

    def on_ticks(self, first_tick, t, late, total):
        if self.last_tarr is not None and first_tick > self.last_tfirst:
            d = abs((t - self.last_tarr) - (first_tick - self.last_tfirst) / S.TICK_HZ)
            self.tjit += (min(d, 2.0) - self.tjit) / 16
        if self.last_tarr is None or first_tick > self.last_tfirst:
            self.last_tarr, self.last_tfirst = t, first_tick
        else:
            self.ooo += 1
        self.ticks_in += total; self.ticks_late += late

    def update(self, t):
        dt = t - self.t_upd
        if dt < 1.0: return
        self.t_upd = t
        self.bw = 0.7 * self.bw + 0.3 * self.bytes / dt; self.bytes = 0
        n = self.lost + self.got
        if n >= 5:
            self.loss = 0.6 * self.loss + 0.4 * (self.lost / n); self.lost = self.got = 0
        if self.ticks_in:
            self.late_ewma = 0.7 * self.late_ewma + 0.3 * self.ticks_late / self.ticks_in; self.ticks_in = self.ticks_late = 0
        jit = max(self.hb_jit, self.tjit) * 1000
        rtt = self.rtt or 0
        self.score = max(0.0, min(100.0, 100 - min(60, self.loss * 100 * 3) - min(25, jit / 8) - min(15, rtt / 20) - min(15, self.late_ewma * 100 * 2)))
        want = 0 if self.score >= 70 else 1 if self.score >= 50 else 2 if self.score >= 30 else 3
        if want != self.want: self.want, self.want_since = want, t
        if want > self.level and t - self.want_since >= 3: self.level = want          # degrade quickly
        elif want < self.level and t - self.want_since >= 10: self.level -= 1; self.want_since = t   # recover slowly, one step at a time

    def decimate(self): return (1, 2, 3, 15)[self.level]
    def budget_bps(self): return self.LEVELS[self.level][1]
    def event_only(self): return self.level >= 3

    def info(self):
        return {"quality": int(round(self.score)), "rtt_ms": self.rtt, "loss_pct": round(self.loss * 100, 1), "jitter_ms": round(max(self.hb_jit, self.tjit) * 1000),
                "late_pct": round(self.late_ewma * 100, 1), "kbps": round(self.bw * 8 / 1000, 1), "decimate": self.decimate(), "event_only": self.event_only()}


class Viewer(dict):
    __hash__ = object.__hash__
    __eq__ = object.__eq__


class Pub:
    """one publisher inside one match"""
    __slots__ = ("pid", "rank", "last", "done", "ticks", "hb_state", "ev_acked", "acks", "last_ack", "want_key", "name", "mac", "slot", "optout")

    def __init__(self, pid, rank, mac):
        self.pid, self.rank, self.mac = pid, rank, mac
        self.last, self.done, self.ticks, self.hb_state = now_m(), False, 0, 0
        self.ev_acked, self.last_ack, self.want_key, self.name = None, 0.0, False, ""
        self.slot, self.optout = -1, False


class Live:
    """One in-progress match: merges all publishers' ticks, applies the delay buffer, produces stream records."""

    def __init__(self, mid, hdr, delay, cfg):
        self.mid = mid
        self.key = "%016x" % mid
        self.hdr = hdr
        self.n = len(hdr["fighters"])
        self.sig = (hdr["roster_hash"], self.n, hdr["stage"])
        self.pubs = {}
        self.nsrc = {}                       # player pid -> {publisher: (priority, name)}
        self.cards = {}                      # player pid -> friend card {icon, play_s, msg} (each player's own client sends theirs)
        self.started = int(time.time())
        self.pending, self.pev, self.evseen = {}, [], set()
        self.ents, self.last_ents = {}, []      # tick -> entity tuples (ENTITIES datagrams), the list last stored
        self.evrecent = {}                   # (type, a, b) -> [(tick, publisher)] for the cross-publisher dedupe
        self.hdr_rev = hdr.get("rev", 0)
        self.info_locked = False
        self.records = [b""]
        self.kidx, self.key_frames = None, []
        self.prev, self.last_key, self.last_tick, self.first_tick = None, 0, -1, None
        self.base = None                     # newest known state (decode base for the next datagram)
        self.max_seen = -1
        self.n_events = 0
        self.viewers = set()
        self.watched = False                 # a viewer attached at some point
        self.last_rx = self.last_tick_rx = now_m()
        self.result, self.result_at, self.result_ok = None, 0, set()
        self.end = None
        self.deleted = False
        self.active = None
        self.dups = self.late = 0
        self.delay = delay
        self.tflags = 0
        self.conv, self.cmsgs, self.cviewers = None, [], set()
        self.takeovers = self.quality_switches = 0
        self.chal = None
        self.used = []
        self.note_used(hdr["fighters"])
        self.refresh_info()

    def note_used(self, fighters):
        self.used = S.used_chars({"used": self.used, "fighters": fighters})

    # --- suspend / resume (graceful restart)
    def dump(self):
        return {"mid": self.mid, "hdr": self.hdr, "started": self.started, "key_frames": self.key_frames, "n_events": self.n_events, "first_tick": self.first_tick,
                "last_tick": self.last_tick, "last_key": self.last_key, "kidx": self.kidx, "prev": [list(x) for x in self.prev] if self.prev else None,
                "hdr_rev": self.hdr_rev, "info_locked": self.info_locked, "watched": self.watched, "last_ents": [list(e) for e in self.last_ents],
                "used": self.used, "evseen": [list(k) for k in self.evseen], "nsrc": {str(a): {k: list(v) for k, v in b.items()} for a, b in self.nsrc.items()},
                "pubs": [{"pub": k, "rank": p.rank, "mac": p.mac, "slot": p.slot, "optout": p.optout, "ev_acked": p.ev_acked, "ticks": p.ticks} for k, p in self.pubs.items()]}

    @classmethod
    def load(cls, st, recs, delay, cfg):
        lm = cls(st["mid"], st["hdr"], delay, cfg)
        lm.started, lm.key_frames, lm.n_events, lm.first_tick, lm.last_tick = st["started"], st["key_frames"], st["n_events"], st["first_tick"], st["last_tick"]
        lm.last_key, lm.kidx, lm.hdr_rev, lm.info_locked, lm.watched = st["last_key"], st["kidx"], st["hdr_rev"], st["info_locked"], st["watched"]
        lm.prev = [tuple(x) for x in st["prev"]] if st["prev"] else None
        lm.base, lm.max_seen = lm.prev, lm.last_tick
        lm.last_ents = [tuple(e) for e in st["last_ents"]]
        lm.evseen = {tuple(k) for k in st["evseen"]}
        lm.nsrc = {int(a): {k: tuple(v) for k, v in b.items()} for a, b in st["nsrc"].items()}
        lm.records = recs
        lm.used = st.get("used", lm.used)
        lm.refresh_info(force=True)
        for d in st["pubs"]:
            p = Pub(d["pub"], d["rank"], d["mac"]); p.slot, p.optout, p.ev_acked, p.ticks = d["slot"], d["optout"], d["ev_acked"], d["ticks"]
            p.want_key = True                    # the first ACK asks the (re)connected publisher for a full keyframe
            lm.pubs[d["pub"]] = p
        return lm

    # --- info
    def refresh_info(self, force=False):
        if self.info_locked and not force: return
        h = self.hdr
        players = []
        for p in h["players"]:
            srcs = self.nsrc.get(p["pid"], {})
            live = [(pr, nm) for k, (pr, nm) in srcs.items() if nm and not (k in self.pubs and self.pubs[k].optout)]
            if live: nm = max(live, key=lambda x: x[0])[1]
            elif any(nm for nm in (v[1] for v in srcs.values())): nm = "Player %d" % (p["pid"] + 1)      # only an opted-out party named this player
            else: nm = p["name"]
            players.append({"pid": p["pid"], "rank": p["rank"], "team": p["team"], "name": nm, "flags": p["flags"] & 6})
            if not (srcs and not live and nm == "Player %d" % (p["pid"] + 1)): players[-1].update(self.cards.get(p["pid"], {}))   # not for an opted-out player
        info = {"match": self.key, "mode": h["mode"], "mode_name": S.MODES[h["mode"]], "stage": h["stage"], "tick_hz": S.TICK_HZ,
                "rules": h["rules"], "teams": h["teams"], "players": players, "fighters": h["fighters"], "used": self.used, "started": self.started, **({"details": h["details"]} if h.get("details") else {})}
        self.info = info
        self.records[0] = S.rec_info(info)

    def set_name(self, src, pid, prio, name):
        if name:
            cur = self.nsrc.setdefault(pid, {}).get(src)
            if cur is None or cur[0] < prio:
                self.nsrc[pid][src] = (prio, name); self.refresh_info()

    # --- publishers / election
    def elect(self, t, silence, links=None, hyst=15.0, dwell=3.0):
        """active publisher: lowest rank at the start; afterwards the best link wins, but only when it is better by `hyst` points for `dwell`
        seconds (no flapping); a silent active is replaced at once by the best alive one."""
        alive = {k: p for k, p in self.pubs.items() if not p.done and t - p.last < silence}
        if not alive:
            return self.active
        sc = (lambda k: links[k].score if links and k in links else 100.0)
        best = min(alive, key=lambda k: (-int(sc(k) // hyst), alive[k].rank))
        cur = self.pubs.get(self.active)
        if self.active not in alive:
            if self.active is not None: self.takeovers += 1
            self.active = best; self.pubs[best].want_key = True; self.chal = None
        elif best != self.active:
            if cur.ticks == 0 and sc(best) >= sc(self.active) - hyst and alive[best].rank < cur.rank:
                self.active = best; self.pubs[best].want_key = True; self.chal = None      # still no data: rank rule
            elif sc(best) > sc(self.active) + hyst:
                if self.chal is None or self.chal[0] != best: self.chal = (best, t)
                elif t - self.chal[1] >= dwell:
                    self.active = best; self.pubs[best].want_key = True; self.chal = None; self.takeovers += 1; self.quality_switches += 1
            else:
                self.chal = None
        else:
            self.chal = None
        return self.active

    # --- ticks
    def add_ticks(self, pub, ticks, tflags, t):
        p = self.pubs[pub]
        late0 = self.late + self.dups
        for tk, st in ticks:
            self.base = st
            if self.max_seen >= 0 and tk > self.max_seen + 36000: continue
            if tk <= self.last_tick:
                self.late += 1; continue
            if tk in self.pending:
                self.dups += 1; continue
            self.pending[tk] = (t, tflags, st)
            p.ticks += 1
            self.max_seen = max(self.max_seen, tk)
        return self.late + self.dups - late0

    def add_ents(self, ticks):
        for tk, lst in ticks:
            if tk > self.last_tick and len(self.ents) < 400: self.ents[tk] = lst

    def set_card(self, pid, pl):
        card = {k: pl[k] for k in S.CARD_KEYS if k in pl}
        if card and self.cards.get(pid) != card:
            self.cards[pid] = card; self.refresh_info(force=True)

    def apply_header(self, hdr):
        """a header with a newer header_rev (wrapping u8) replaces the fighter and player lists (a slot's character changed mid-match, or a
        reserve joined: the list grows, fids are never taken away)"""
        if hdr["stage"] != self.sig[2] or not self.rev_newer(hdr):
            return False
        fighters = hdr["fighters"] + self.hdr["fighters"][len(hdr["fighters"]):]
        self.n = len(fighters)
        self.hdr = dict(self.hdr, fighters=fighters, players=hdr["players"], teams=max(hdr["teams"], self.hdr["teams"]),
                        roster_hash=hdr["roster_hash"], rev=hdr["rev"])
        self.hdr_rev = hdr["rev"]
        self.sig = (hdr["roster_hash"], self.n, hdr["stage"])
        self.note_used(fighters)
        self.refresh_info(force=True)
        return True

    def rev_newer(self, hdr):
        return 0 < ((hdr.get("rev", 0) - self.hdr_rev) & 0xFF) < 0x80

    EV_DEDUPE_TICKS = 4

    def add_event(self, ev, pub=None):
        k = (ev["tick"], ev["type"], ev["a"], ev["b"], ev["value"] if ev["type"] in (24, 25, 29, 30, 31) else 0)   # (sound effects / voices differ by cue, a banter line and its caption chunks by their age; the music state of two publishers is one event, the first wins)
        if k in self.evseen: return False
        rec = self.evrecent.setdefault(k[1:], [])
        if any(pb != pub and abs(tk - ev["tick"]) <= self.EV_DEDUPE_TICKS for tk, pb in rec):
            self.evseen.add(k); return False          # the same event reported by another publisher a few ticks off
        rec.append((ev["tick"], pub)); del rec[:-8]
        self.evseen.add(k)
        self.pev.append((ev["tick"], ev["type"], ev["a"], ev["b"], ev["value"], ev["extra"]))
        return True

    def _emit_events(self, upto, out):
        keep = []
        for ev in sorted(self.pev, key=lambda e: e[0]):
            if ev[0] <= upto:
                out.append(S.rec_event(*ev)); self.n_events += 1
            else:
                keep.append(ev)
        self.pev = keep

    def release(self, t, force=False):
        out = []
        self._emit_events(self.last_tick, out)
        while self.pending:
            f = min(self.pending)
            arr, tf, st = self.pending[f]
            if not force and arr + self.delay > t:
                break
            del self.pending[f]
            if self.prev is not None and len(st) < len(self.prev):     # decoded before the fighter list grew
                st = st + self.prev[len(st):]
            ents = self.ents.pop(f, None)
            for k in [k for k in self.ents if k < f - 8]: del self.ents[k]
            if ents is not None and ents != self.last_ents:     # the objects of this tick, stored only when they changed (before the tick's own record)
                out.append(S.rec_ent(f, ents)); self.last_ents = ents
            if self.prev is None or len(st) != len(self.prev) or f - self.last_key >= S.KEY_EVERY:
                out.append(S.rec_key(f, tf, st))
                self.kidx = len(self.records) + len(out) - 1
                self.key_frames.append(f); self.last_key = f
                self.info_locked = True
            else:
                out.append(S.rec_delta(f, tf, self.prev, st))
            self.prev, self.last_tick = st, f
            if self.first_tick is None: self.first_tick = f
            self._emit_events(f, out)
        if force or (not self.pending and t - self.last_tick_rx > self.delay + 0.25):
            self._emit_events(1 << 40, out)
        self.records.extend(out)
        return out

    def link(self, links):
        a = self.pubs.get(self.active)
        lk = links.get(self.active) if links else None
        d = lk.info() if lk else {"quality": 100}
        d.update({"publishers": sum(1 for p in self.pubs.values() if not p.done), "takeovers": self.takeovers,
                  "quality_switches": self.quality_switches})
        return d

    def snap(self):
        """current per-fighter state + match clock for the lobby cards (None until the first state); timer = time left (elapsed when unlimited)"""
        st = self.prev
        if st is None or self.last_tick < 0: return None
        clock = self.last_tick / S.TICK_HZ
        r = self.info.get("rules") or []
        lim = r[0] * 60 if r and r[0] != 255 else 0
        return {"timer": max(0, math.ceil(lim - clock)) if lim else int(clock), "t": round(clock, 1),
                "fighters": [{"hp": max(0, s[7]), "brv": max(0, s[8]), "ko": bool(s[11] & 1 or s[7] <= 0), "broken": bool(s[11] & 4),
                              "ex": bool(s[11] & 8), "out": bool(s[11] & 128)} for s in st]}

    def listing(self):
        return {"id": self.key, "mode": self.info["mode"], "mode_name": self.info["mode_name"], "stage": self.info["stage"],
                "started": self.started, "tick": max(self.last_tick, 0), "players": self.info["players"], "fighters": self.info["fighters"],
                "viewers": len(self.viewers)}

    def convert(self, recs):
        """feed released records to the shared JSON converter (only after the first compat viewer subscribed); -> new text messages"""
        if self.conv is None: return []
        out = []
        for r in recs:
            if r[0] == S.R_KEY: self.cmsgs = []
            for t in self.conv.feed(r):
                out.append((t, r[0] == S.R_KEY)); self.cmsgs.append(t)
        return out

    def compat_catchup(self):
        if self.conv is None:
            self.conv = W.Conv(self.key, self.n)
            self.cmsgs = []
            if self.kidx is not None:
                for r in self.records[self.kidx:]:
                    for t in self.conv.feed(r): self.cmsgs.append(t)
        return list(self.cmsgs)

    def catchup(self):
        """records a late joiner needs: info + last keyframe + everything after"""
        if self.kidx is None: return self.records[:1]
        return self.records[:1] + self.records[self.kidx:]


def replay_match(data, max_ticks=108000):
    """A recording file of a Battle Replay save -> the match dict and records insert_match() stores. No state is touched (runs in an executor); raises S.Bad."""
    lm = res = None
    try:
        for d in S.rec_file(data):
            typ, p = d["type"], d["payload"]
            if typ == S.T_HEADER:
                hdr = S.parse_header(p)
                if lm is None:
                    S._need((hdr.get("details") or {}).get("replay"), "not a replay")
                    lm = Live(d["match_id"], hdr, 0, {}); lm.key = "r" + lm.key; lm.refresh_info(force=True)
                    lm.pubs[""] = Pub("", 255, "")
                else: S._need(lm.apply_header(hdr), "header")
                continue
            S._need(lm is not None and res is None and d["match_id"] == lm.mid, "order")
            if typ == S.T_TICKS:
                _, _, evs, ticks = S.decode_ticks(p, lm.n, lm.base)
                S._need(ticks[0][0] == lm.max_seen + 1 or lm.max_seen < 0, "gap")
                S._need(ticks[-1][0] < max_ticks, "too long")
                lm.release(0, force=True)                    # (the tick before: its ENTITIES came after it)
                lm.add_ticks("", ticks, 0, 0)
                for e in evs: lm.add_event(e, "")
            elif typ == S.T_ENTS: lm.add_ents(S.decode_ents(p))
            elif typ == S.T_RESULT: res = S.parse_result(p)
            else: raise S.Bad("type")
        S._need(lm is not None and res is not None and lm.max_seen >= 0, "unfinished")
    except (struct.error, IndexError, ValueError) as e:
        raise S.Bad(str(e))
    lm.release(0, force=True)
    lm.records.append(S.rec_end(res))
    return {"key": lm.key, "started": lm.started, "info": lm.info, "end": res, "first_frame": lm.first_tick, "last_frame": lm.last_tick,
            "key_frames": lm.key_frames, "n_events": lm.n_events}, lm.records


class Server:
    def __init__(self, cfg):
        self.cfg = cfg
        self.store = Store(os.path.expanduser(cfg["db_path"]))
        # anonymous page counts and load timings (analytics.py): a separate file next to the database
        self.analytics = Analytics(os.path.join(os.path.dirname(os.path.expanduser(cfg["db_path"])), "analytics.db")) if cfg.get("analytics", True) else None
        self.beacon_buckets = {}
        self.live = {}
        self.alias = {}                      # match_id (int) -> Live
        self.ended_keys = {}                 # live key -> time it ended (so a refresh of a finished, unsaved match gets 410 instead of 404)
        self.finished = {}                   # match_id (int) -> monotonic time it ended (late headers of these are ignored)
        self.ipb, self.pubb, self.pubbw, self.regb, self.regerr, self.recb, self.recpub = {}, {}, {}, {}, {}, {}, {}
        self.debug_pubs = self.store.debug_pubs()   # publishers registered by automated test runs (PSPRECOMP_SPECTATE_DEBUG): their matches are 'debug' (unlisted, never rated)
        self.pubs = {}                       # pub hex -> [token, last_seen, revoked, seq_max, seq_bits, tx_seq]
        self.links = {}                      # pub hex -> Link
        self.hello_name = {}                 # pub hex -> (name, mac_hash hex)
        self.replayb, self.replay_lock = {}, asyncio.Lock()
        self.jobs = RJ.ReplayJobs(cfg["replay_jobs_dir"]) if cfg["replay_jobs_dir"] else None      # Battle Replay saves uploaded on the site
        self.viewers = {}
        self.ip_viewers = {}
        self.listwatch, self.lobbywatch = set(), set()
        self.pcache = (0, None)
        self.rank_ver, self.rank_cache, self.loop = 1, None, None
        self.rank_lock = threading.Lock()
        self.rank_pending = self.store.rank_pending_pubs()       # pubs with unacknowledged rank-change events (the UDP ACK says so)
        self.secret = self.store.secret()      # hashes Discord ids at rest
        self.webcodes = {}
        self.transport = None
        self.m = {k: 0 for k in ("rx_pkts", "rx_bytes", "bad", "bad_tag", "rate_drop", "no_match", "denied", "header_after_result", "result_early_ignored", "tx_bytes", "tx_msgs", "stored",
                                 "dropped_short", "dropped_unfinished", "slow_kicked", "dup_ticks", "late_ticks", "http_reqs", "ws_total", "replay_drop", "result_mismatch",
                                 "ack_tx", "takeovers", "optout_deleted", "viewer_degraded", "quality_switches", "unregistered", "registered", "recovered", "reg_denied")}
        self.t0 = time.time()
        self._badlog_t, self._badlog_n = 0.0, 0
        self.static = os.path.realpath(os.path.expanduser(cfg["static_dir"])) if cfg["static_dir"] else ""
        self.delay = cfg["delay_ms"] / 1000

    # ------------------------------------------------------------ ingest
    def bucket(self, d, k, rate, burst):
        b = d.get(k)
        if b is None:
            if len(d) > 50000: d.clear()
            b = d[k] = Bucket(rate, burst)
        return b

    def udp_reply(self, addr, data):
        if self.transport is not None:
            self.transport.sendto(data, addr)
            self.m["tx_bytes"] += 0

    def txseq(self, rec):
        rec[5] = (rec[5] + 1) & 0xFFFFFFFF
        return rec[5]

    def error(self, addr, token, pid, code, text):
        self.udp_reply(addr, S.enc_error(token, pid, 0, code, text))

    def ingest(self, data, addr):
        """one datagram from addr=(ip,port)"""
        ip = addr[0]
        c, m = self.cfg, self.m
        m["rx_pkts"] += 1; m["rx_bytes"] += len(data)
        if not self.bucket(self.ipb, ip, c["ip_pps"], c["ip_burst"]).take():
            m["rate_drop"] += 1; return
        try:
            d = S.parse_datagram(data)
        except S.Bad as e:
            m["bad"] += 1; self.badlog("datagram", ip, e, len(data)); return
        pub = "%016x" % d["pid"]
        typ = d["type"]
        rec = self.pubs.get(pub)
        t = now_m()
        if typ == S.T_HELLO:
            self.on_hello(d, pub, rec, addr, ip, data)
            return
        if rec is None:
            self.register_first(addr, ip, d["pid"]); return
        if not hmac.compare_digest(S.tag(rec[0], d["signed"]), d["tag"]):
            m["bad_tag"] += 1; return
        if rec[2]:
            m["denied"] += 1; self.error(addr, rec[0], d["pid"], 4, "banned"); return
        if not self.bucket(self.pubb, pub, c["pub_pps"], c["pub_burst"]).take() or not self.bucket(self.pubbw, pub, c["pub_bps"], c["pub_bps"] * 3).take(len(data)):
            m["rate_drop"] += 1; return
        # replay guard (64-wide window)
        seq = d["seq"]
        if rec[3] is None: rec[3], rec[4] = seq, 1
        else:
            diff = (seq - rec[3]) & 0xFFFFFFFF
            if diff == 0 or (diff >= 0x80000000 and (rec[3] - seq) < 64 and rec[4] >> (rec[3] - seq) & 1):
                m["replay_drop"] += 1; return
            if diff < 0x80000000:
                rec[4] = ((rec[4] << diff) | 1) & ((1 << 64) - 1) if diff < 64 else 1; rec[3] = seq
            elif rec[3] - seq < 64:
                rec[4] |= 1 << (rec[3] - seq)
        rec[1] = time.time()
        lk = self.links.get(pub)
        if lk is None: lk = self.links[pub] = Link()
        lk.on_datagram(d["seq"], len(data), t, typ == S.T_HB)
        try:
            self.dispatch(d, pub, rec, addr, t)
        except S.Bad as e:
            m["bad"] += 1; self.badlog("type %#x" % typ, ip, e, len(data))

    def badlog(self, what, ip, err, size):
        """why a datagram failed to parse: INFO, at most 5 per 10 s (the counter `bad` keeps counting)"""
        t = now_m()
        if t - self._badlog_t > 10: self._badlog_t, self._badlog_n = t, 0
        if self._badlog_n < 5:
            self._badlog_n += 1; log.info("bad %s from %s: %s (%d bytes)", what, ip, err, size)

    def on_hello(self, d, pub, rec, addr, ip, data):
        """v2: HELLO carries no token. The publisher must have registered over HTTPS (POST /api/register); the tag is checked with the stored token."""
        c, m = self.cfg, self.m
        if len(data) < 64:
            m["bad"] += 1; return
        if rec is None:
            self.register_first(addr, ip, d["pid"]); return
        if not hmac.compare_digest(S.tag(rec[0], d["signed"]), d["tag"]):
            m["bad_tag"] += 1; return
        try:
            h = S.parse_hello(d["payload"])
        except S.Bad:
            m["bad"] += 1; return
        if h["pmin"] > 2 or h["pmax"] < 2:
            m["bad"] += 1; self.udp_reply(addr, S.enc_error(rec[0], d["pid"], 0, 1, "bad version")); return
        if rec[2]: m["denied"] += 1; self.error(addr, rec[0], d["pid"], 4, "banned"); return
        rec[1] = time.time()
        rec[3], rec[4] = None, 0                     # a valid HELLO starts a new session: the replay window (sequence numbers) restarts
        self.hello_name[pub] = (h["name"], h["mac_hash"].hex())
        for lm in self.live.values():
            if pub in lm.pubs:
                self.apply_hello_name(lm, pub)
        dec = 2 if len(self.live) > c["decimate_above_live"] else 1
        self.udp_reply(addr, S.enc_welcome(rec[0], d["pid"], self.txseq(rec), c["k_max"], dec, int(time.time()), c["motd"]))

    def register_first(self, addr, ip, pid):
        self.m["unregistered"] += 1
        if self.bucket(self.regerr, ip, 1.0, 3).take():
            self.udp_reply(addr, S.enc_error_unsigned(pid, 6, "register first"))

    def apply_hello_name(self, lm, pub):
        name, mac = self.hello_name.get(pub, ("", ""))
        if not name: return
        for pl in lm.hdr["players"]:
            if pl["mac_hash"] == mac:
                lm.set_name(pub, pl["pid"], 2, name)

    def find_match(self, mid, hdr):
        lm = self.alias.get(mid)
        if lm is not None and lm.end is None and lm.result is None:
            return lm
        if hdr is None: return None
        # fallback merge (2.2): same room + roster whose start is within the merge window
        for o in self.live.values():
            if o.end is None and o.result is None and o.sig == (hdr["roster_hash"], len(hdr["fighters"]), hdr["stage"]) \
                    and o.hdr["room_hash"] == hdr["room_hash"] and time.time() - o.started < self.cfg["merge_window_s"] and o.hdr["ordinal"] == hdr["ordinal"]:
                return o
        return None

    def ack(self, lm, pub, rec, addr, d, force=False):
        p = lm.pubs[pub]
        t = now_m()
        if not force and t - p.last_ack < 0.5: return
        p.last_ack = t
        act = 1 if lm.elect(t, self.cfg["active_silence_s"], self.links, self.cfg["elect_hysteresis"], self.cfg["elect_dwell_s"]) == pub else 0
        lk = self.links.get(pub) or Link()
        dec = max(lk.decimate(), 2 if len(self.live) > self.cfg["decimate_above_live"] else 1)
        self.udp_reply(addr, S.enc_ack(rec[0], d["pid"], d["match_id"], self.txseq(rec), 1, act, 1 if (p.want_key and act) else 0,
                                   1 if pub in lm.result_ok else 0, max(lm.max_seen, 0), (p.ev_acked or 0) & 0xFFFF, self.cfg["k_max"], dec,
                                   lk.budget_bps(), 1 if lk.event_only() else 0, int(lk.score), d["seq"] & 0xFFFFFFFF, 1 if pub in self.rank_pending else 0, len(lm.viewers) + len(lm.cviewers)))
        if act: p.want_key = False
        self.m["ack_tx"] += 1

    def dispatch(self, d, pub, rec, addr, t):
        c, m = self.cfg, self.m
        typ, mid = d["type"], d["match_id"]
        if typ == S.T_HEADER:
            hdr = S.parse_header(d["payload"])
            old = self.alias.get(mid)
            if (old is not None and (old.result is not None or old.end is not None)) or mid in self.finished:
                m["header_after_result"] += 1          # a late header of a finished match: no phantom match
                if old is not None and pub in old.pubs: self.ack(old, pub, rec, addr, d, True)
                return
            lm = self.find_match(mid, hdr)
            if lm is None:
                if len(self.live) >= c["max_live_matches"] or sum(1 for x in self.live.values() if pub in x.pubs) >= c["max_live_per_pub"]:
                    m["denied"] += 1; return
                lm = Live(mid, hdr, self.delay, c)
                self.live[lm.key] = lm
                log.info("match %s start mode=%s fighters=%d", lm.key, lm.info["mode_name"], lm.n)
            else:
                sig = (hdr["roster_hash"], len(hdr["fighters"]), hdr["stage"])
                if lm.rev_newer(hdr):
                    n0 = lm.n
                    if not lm.apply_header(hdr): m["denied"] += 1; return       # the highest header_rev wins (fighter + player lists)
                    if lm.n != n0: self.send_info(lm)
                elif hdr.get("rev", 0) == lm.hdr_rev and (sig != lm.sig or [(f["team"], f["char"]) for f in hdr["fighters"]] != [(f["team"], f["char"]) for f in lm.hdr["fighters"]]):
                    m["denied"] += 1; return
                elif len(hdr["fighters"]) > lm.n or hdr["stage"] != lm.sig[2]:
                    m["denied"] += 1; return
            self.alias[mid] = lm
            if pub not in lm.pubs:
                own = next((pl for pl in hdr["players"] if pl["flags"] & 1), None)
                lm.pubs[pub] = Pub(pub, own["rank"] if own else 255, own["mac_hash"] if own else "")
                lm.pubs[pub].slot = own["pid"] if own else -1
                if len(lm.pubs) > 1: log.info("match %s: publisher %d joined", lm.key, len(lm.pubs))
            p = lm.pubs[pub]; p.last = t; p.done = False
            lm.last_rx = t
            # names: a player's own entry (bit0, sent by that client) and HELLO names win over names others report
            for pl in hdr["players"]:
                lm.set_name(pub, pl["pid"], 2 if pl["flags"] & 1 else 1, pl["name"])
                if pl["flags"] & 1: lm.set_card(pl["pid"], pl)
            self.apply_hello_name(lm, pub)
            lm.elect(t, c["active_silence_s"], self.links, c["elect_hysteresis"], c["elect_dwell_s"])
            self.ack(lm, pub, rec, addr, d, True)
            return
        lm = self.alias.get(mid)
        if lm is None or pub not in lm.pubs or lm.end is not None:
            m["no_match"] += 1
            if mid in self.finished or (lm is not None and lm.end is not None):
                return                      # the client still sends after the RESULT (post-KO phase): the match is over, not an error
            if typ in (S.T_TICKS, S.T_HB): self.error(addr, rec[0], d["pid"], 5, "unknown match")
            return
        p = lm.pubs[pub]; p.last = t; lm.last_rx = t
        if typ == S.T_HB:
            hb = S.parse_hb(d["payload"])
            p.hb_state = hb["state"]
            lk = self.links.get(pub)
            if lk is not None and hb["rtt_ms"]:
                lk.rtt = hb["rtt_ms"] if lk.rtt is None else lk.rtt * 0.7 + hb["rtt_ms"] * 0.3
            if hb["state"] == 2: p.done = True
            self.ack(lm, pub, rec, addr, d)
        elif typ == S.T_TICKS:
            step = ((d["flags"] >> 4) & 15) + 1
            flags, ebase, evs, ticks = S.decode_ticks(d["payload"], lm.n, lm.base, step)
            late = lm.add_ticks(pub, ticks, 1 if flags & 2 else 0, t)
            lk = self.links.get(pub)
            if lk is not None: lk.on_ticks(ticks[0][0], t, late, len(ticks))
            lm.last_tick_rx = t
            if evs:
                if p.ev_acked is None: p.ev_acked = (evs[0]["seq"] - 1) & 0xFFFF
                for e in sorted(evs, key=lambda e: (e["seq"] - p.ev_acked) & 0xFFFF):
                    if 0 < (e["seq"] - p.ev_acked) & 0xFFFF < 0x8000:
                        lm.add_event(e, pub)
                        if (e["seq"] - p.ev_acked) & 0xFFFF == 1: p.ev_acked = e["seq"]
                    elif (e["seq"] - p.ev_acked) & 0xFFFF == 0 or (e["seq"] - p.ev_acked) & 0xFFFF >= 0x8000:
                        pass                         # old retransmit
        elif typ == S.T_ENTS:
            lm.add_ents(S.decode_ents(d["payload"]))
        elif typ == S.T_RESULT:
            r = S.parse_result(d["payload"])
            if lm.result is None and lm.max_seen >= 0 and r["end_tick"] + 60 < lm.max_seen:
                # a RESULT far behind the ticks already received (a standby client that thought its fight was over, e.g. a loading glitch): not the end of the match
                m["result_early_ignored"] += 1; lm.result_ok.add(pub)
                log.warning("match %s: ignored early RESULT (end_tick %d, ticks seen up to %d, kind %d)", lm.key, r["end_tick"], lm.max_seen, r["end_kind"])
                self.ack(lm, pub, rec, addr, d, True); return
            if lm.result is None:
                lm.result, lm.result_at = r, t
            elif r["winner_team"] != lm.result["winner_team"] or r["end_kind"] != lm.result["end_kind"]:
                m["result_mismatch"] += 1; log.warning("match %s: result mismatch between publishers", lm.key)
            lm.result_ok.add(pub)
            self.ack(lm, pub, rec, addr, d, True)
        elif typ == S.T_BYE:
            reason = S.parse_bye(d["payload"])["reason"]
            p.done = True
            if reason == 3:
                p.optout = True; lm.refresh_info()
                log.info("match %s: opt-out BYE", lm.key)
        else:
            m["bad"] += 1

    # ------------------------------------------------------------ live loop
    def live_info(self, lm, extra=0):
        return {"type": "info", "match": W.header(lm.info, True, len(lm.viewers) + len(lm.cviewers) + extra, max(lm.last_tick, 0) / S.TICK_HZ)}

    def send_info(self, lm):
        """the fighter list grew: viewers need the new header before the ticks that carry the new fighter"""
        for v in list(lm.viewers): self.vwrite(v, ws_frame(2, lm.records[0]))
        for v in list(lm.cviewers): self.vwrite(v, self.jmsg(self.live_info(lm)))

    def send_viewers(self, lm, recs):
        if not recs: return
        full = None
        for v in list(lm.viewers):
            lvl = self.vlevel(v)
            if lvl == 0 and not v.get("need_key"):
                if full is None: full = b"".join(ws_frame(2, r) for r in recs)
                self.vwrite(v, full, len(recs))
            else:
                # degraded: KEY / EVENT / END only (a KEY is a full state); deltas resume only after a KEY
                part = []
                for r in recs:
                    if r[0] == S.R_KEY and lvl == 0: v["need_key"] = False
                    if r[0] != S.R_DELTA or (lvl == 0 and not v.get("need_key")):
                        part.append(r)
                if part: self.vwrite(v, b"".join(ws_frame(2, r) for r in part), len(part))
        if lm.cviewers:
            msgs = lm.convert(recs)
            if msgs:
                full = None
                for v in list(lm.cviewers):
                    lvl = self.vlevel(v)
                    if lvl == 0:
                        if full is None: full = b"".join(ws_frame(1, t.encode()) for t, k in msgs)
                        self.vwrite(v, full)
                    else:
                        v["skip"] = v.get("skip", 0)
                        out = []
                        for t, k in msgs:
                            v["skip"] += 1
                            if (lvl == 1 and v["skip"] % 3 == 0) or k:      # level 1: 10 Hz; level 2: keyframes (2 Hz) only
                                if lvl == 1 or k: out.append(ws_frame(1, t.encode()))
                        if out: self.vwrite(v, b"".join(out))

    def vlevel(self, v):
        """viewer degradation level 0 full / 1 reduced / 2 keyframes only, with hysteresis; driven by the socket write buffer"""
        tr = v["w"].transport
        if tr is None or tr.is_closing(): return 0
        n = tr.get_write_buffer_size()
        lim = self.cfg["viewer_degrade_bytes"]
        lvl = v.get("lvl", 0)
        t = now_m()
        if n > lim * 4 and lvl < 2 or (n > lim and lvl < 1):
            v["lvl"] = lvl + 1; v["lvl_t"] = t; self.m["viewer_degraded"] += 1
        elif lvl > 0 and n < lim / 8 and t - v.get("lvl_t", 0) > 2.0:
            v["lvl"] = lvl - 1; v["lvl_t"] = t
            if lvl == 1: v["need_key"] = True
        return v.get("lvl", 0)

    def vwrite(self, v, buf, nmsg=1):
        tr = v["w"].transport
        if tr is None or tr.is_closing():
            self.drop_viewer(v); return
        if tr.get_write_buffer_size() > self.cfg["viewer_kick_bytes"]:
            self.m["slow_kicked"] += 1
            tr.abort(); self.drop_viewer(v); return
        tr.write(buf)
        self.m["tx_bytes"] += len(buf); self.m["tx_msgs"] += nmsg

    def drop_viewer(self, v):
        for lm in self.live.values(): lm.viewers.discard(v); lm.cviewers.discard(v)
        self.listwatch.discard(v); self.lobbywatch.discard(v)

    def finish(self, lm):
        if self.live.get(lm.key) is not lm or lm.end is not None:
            return
        self.store.drop_suspended(lm.key)
        out = lm.release(now_m(), force=True)
        end = dict(lm.result) if lm.result else {"end_kind": 0, "winner_team": 255, "end_tick": max(lm.last_tick, 0), "fighters": [], "players": [], "incomplete": True}
        lm.end = end
        er = S.rec_end(end)
        lm.records.append(er); out.append(er)
        self.send_viewers(lm, out)
        if lm.cviewers:
            tail = b"".join(ws_frame(1, t.encode()) for t in lm.conv.flush())
            tail += ws_frame(1, json.dumps({"type": "end", "result": W.header(lm.info, result=end)["result"]}).encode())
            for v in list(lm.cviewers): self.vwrite(v, tail)
        for v in list(lm.viewers) + list(lm.cviewers):
            try: v["w"].write(ws_frame(8, struct.pack(">H", 1000) + b"match over"))
            except Exception: pass
        lm.viewers.clear(); lm.cviewers.clear()
        del self.live[lm.key]
        tn = now_m(); self.ended_keys[lm.key] = tn
        for k in [k for k, v in self.ended_keys.items() if tn - v > 86400]: del self.ended_keys[k]
        for k in [k for k, v in self.alias.items() if v is lm]:
            del self.alias[k]
            if lm.result is not None: self.finished[k] = tn      # only a match that really ended blocks a late header; one cut off by the idle timeout is re-opened by its publisher (and appended to the stored segment)
        for k in [k for k, v in self.finished.items() if tn - v > 900]: del self.finished[k]
        ticks = lm.last_tick - (lm.first_tick or 0) + 1
        log.info("match %s end ticks=%d pubs=%d dups=%d late=%d result=%s", lm.key, ticks, len(lm.pubs), lm.dups, lm.late, bool(lm.result))
        self.m["dup_ticks"] += lm.dups; self.m["late_ticks"] += lm.late; self.m["quality_switches"] += lm.quality_switches; self.m["takeovers"] += lm.takeovers
        if lm.result is None:
            self.m["dropped_unfinished"] += 1
            log.info("match %s not stored: no result (disconnect / timeout / game closed)", lm.key); return
        if not self.cfg.get("store_cpu_matches") and not humans_opposed(lm.info):
            self.m["dropped_cpu"] = self.m.get("dropped_cpu", 0) + 1
            log.info("match %s not stored: fewer than two players on opposing sides (a fight against CPUs)", lm.key); return
        contrib = [(k, p.slot) for k, p in lm.pubs.items() if not p.optout]
        if not contrib:
            self.m["optout_deleted"] += 1; self.m["dropped_short"] += 1; return        # everybody opted out: nothing is stored
        if any(p.optout for p in lm.pubs.values()):
            lm.refresh_info(force=True); lm.records[0] = S.rec_info(lm.info)
        # crash path: a stored, unfinished match of the same key whose ticks continue here -> this segment is appended to it
        tgt = None
        if lm.first_tick is not None:
            try: tgt = self.store.find_resume_target(lm.key, lm.first_tick, self.cfg["resume_window_s"])
            except Exception: log.exception("resume lookup failed")
        if lm.first_tick is None or (tgt is None and ticks < self.cfg["min_store_frames"] and not (lm.watched and lm.result is not None and lm.first_tick is not None)):
            self.m["dropped_short"] += 1
            log.info("match %s not stored: %s (ticks=%d, min_store_frames=%d, finished=%s, watched=%s)", lm.key, "no ticks" if lm.first_tick is None else "too short", ticks,
                     self.cfg["min_store_frames"], lm.result is not None, lm.watched); return          # a short match that finished and was watched is kept
        mm = {"key": lm.key, "started": lm.started, "info": lm.info, "end": end, "first_frame": lm.first_tick,
              "last_frame": lm.last_tick, "key_frames": lm.key_frames, "n_events": lm.n_events,
              "rating_pubs": [(k, p.slot) for k, p in lm.pubs.items()], "debug": self.is_debug(lm)}      # incl. opted-out installs: the minimal rating record keeps their (pseudonymous) id
        asyncio.get_running_loop().run_in_executor(None, self._store, mm, lm.records, contrib, tgt)

    def suspend(self, lm):
        """graceful shutdown: keep a live, unfinished match for the next start (finished normally if it cannot be resumed)"""
        if lm.result is not None or lm.end is not None or lm.first_tick is None or all(p.optout for p in lm.pubs.values()):
            self.finish(lm); return
        lm.release(now_m(), force=True)
        self.store.save_suspended(lm.key, lm.dump(), lm.records)
        for v in list(lm.viewers) + list(lm.cviewers):
            try: v["w"].write(ws_frame(8, struct.pack(">H", 1001) + b"server restarting"))
            except Exception: pass
        log.info("match %s suspended at tick %d", lm.key, lm.last_tick)

    def restore_suspended(self):
        for key, saved, st, recs in self.store.load_suspended():
            try:
                lm = Live.load(st, recs, self.delay, self.cfg)
            except Exception:
                log.exception("suspended match %s unreadable, dropped", key); self.store.drop_suspended(key); continue
            self.live[lm.key] = lm; self.alias[lm.mid] = lm
            log.info("match %s resumed from suspension (tick %d, saved %ds ago); finishes after %ds without data", lm.key, lm.last_tick, time.time() - saved, self.cfg["idle_timeout_s"])

    def _store(self, m, recs, pubs, tgt=None):
        try:
            if tgt is not None:
                self.store.append_match(tgt, recs, pubs)
                log.info("appended to stored match %d (%s, continuing ticks from %d)", tgt, m["key"], m["first_frame"])
                if self.loop: self.loop.call_soon_threadsafe(self.on_stored, tgt)
                return
            mid = self.store.insert_match(m, recs, pubs)
            self.m["stored"] += 1
            log.info("stored match %d (%s)", mid, m["key"])
            if self.loop: self.loop.call_soon_threadsafe(self.on_stored, mid)
        except Exception:
            log.exception("store failed")

    async def tick_loop(self):
        nxt, last_list, last_purge, last_rev, last_stat, last_lobby, last_ping = now_m(), 0, now_m(), now_m(), now_m(), 0, now_m()
        c = self.cfg
        while True:
            t = now_m()
            for lm in list(self.live.values()):
                if lm.end is not None: continue
                self.send_viewers(lm, lm.release(t))
                for k in lm.pubs:
                    if k in self.links: self.links[k].update(t)
                lm.elect(t, c["active_silence_s"], self.links, c["elect_hysteresis"], c["elect_dwell_s"])
                maxd = c["max_match_s"] and time.time() - lm.started > c["max_match_s"]
                all_done = lm.pubs and all(p.done for p in lm.pubs.values()) and not lm.pending
                if (lm.result is not None and t - lm.result_at > self.delay + 0.4) or t - lm.last_rx > c["idle_timeout_s"] or maxd or all_done \
                        or (lm.first_tick is not None and t - lm.last_tick_rx > 2 * c["idle_timeout_s"]):
                    self.finish(lm)
            if t - last_list > 2 and self.listwatch:
                last_list = t
                msgs = {d: ws_frame(1, json.dumps({"t": "list", "matches": self.listing(d)}).encode()) for d in {v["debug"] for v in self.listwatch}}
                for v in list(self.listwatch): self.vwrite(v, msgs[v["debug"]])
            if self.lobbywatch and t - last_lobby > 1:
                last_lobby = t
                msgs = {d: ws_frame(1, json.dumps({"type": "lobby", "matches": self.live_headers(d)}).encode()) for d in {v["debug"] for v in self.lobbywatch}}
                for v in list(self.lobbywatch): self.vwrite(v, msgs[v["debug"]])
            if t - last_rev > 14.9 and self.webcodes:
                now = time.time()
                for k in [k for k, v in self.webcodes.items() if v[1] < now]: del self.webcodes[k]
            if t - last_ping > 25:
                last_ping = t
                for v in list(self.viewers.values()):
                    tr = v["w"].transport
                    if tr is not None and not tr.is_closing(): tr.write(ws_frame(9, b""))
            if t - last_rev > 15:
                last_rev = t
                rv = self.store.revoked_set()
                for k, r in self.pubs.items(): r[2] = k in rv
            if t - last_purge > c["purge_every_s"]:
                last_purge = t; self.store.purge_sessions()
                await asyncio.get_running_loop().run_in_executor(None, self.purge)
            if t - last_stat > 60:
                last_stat = t
                log.info("stats live=%d viewers=%d rx=%d bad=%d badtag=%d drop=%d tx_MB=%.1f stored=%d", len(self.live), len(self.viewers),
                         self.m["rx_pkts"], self.m["bad"], self.m["bad_tag"], self.m["rate_drop"], self.m["tx_bytes"] / 1e6, self.m["stored"])
            nxt += TICK
            if nxt < now_m() - 1: nxt = now_m()
            await asyncio.sleep(max(0, nxt - now_m()))

    def purge(self):
        c = self.cfg
        n = self.store.purge(c["keep_days"], c["max_matches"], c["max_db_mb"] * 1048576)
        if n:
            log.info("retention: deleted %d matches", n)
            if self.loop: self.loop.call_soon_threadsafe(self.on_changed)
        return n

    def is_debug(self, lm): return any(k in self.debug_pubs for k in lm.pubs)

    def shown(self, lm):   # a fight against CPUs (an older game build still sends them) is not listed: it is never stored either (finish)
        return bool(self.cfg.get("store_cpu_matches")) or humans_opposed(lm.info)

    def live_headers(self, debug=False):
        t = now_m()
        return [W.header(lm.info, True, len(lm.viewers) + len(lm.cviewers), max(lm.last_tick, 0) / S.TICK_HZ, extra={"link": lm.link(self.links), "snap": lm.snap()}) for lm in
                sorted(self.live.values(), key=lambda x: x.started, reverse=True) if lm.first_tick is not None and t - lm.last_tick_rx < 10 and self.is_debug(lm) == debug and self.shown(lm)]

    def listing(self, debug=False):
        t = now_m()
        return [lm.listing() for lm in sorted(self.live.values(), key=lambda x: x.started, reverse=True)
                if lm.first_tick is not None and t - lm.last_tick_rx < 10 and self.is_debug(lm) == debug and self.shown(lm)]

    # ------------------------------------------------------------ http
    async def http(self, reader, writer):
        peer = writer.get_extra_info("peername") or ("?", 0)
        ip = peer[0]
        try:
            while True:
                try:
                    head = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 60)
                except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, asyncio.TimeoutError, ConnectionError):
                    return
                lines = head.decode("latin1").split("\r\n")
                try:
                    method, target, _ = lines[0].split(" ", 2)
                except ValueError:
                    return
                hd = {}
                for ln in lines[1:]:
                    if ":" in ln:
                        k, v = ln.split(":", 1); hd[k.strip().lower()] = v.strip()
                if self.cfg["trust_proxy_header"] and ip in ("127.0.0.1", "::1") and hd.get("x-forwarded-for"):
                    ip = hd["x-forwarded-for"].split(",")[-1].strip()      # the last one is the proxy's own; those before it are whatever the client sent
                body = b""
                cl = int(hd.get("content-length", "0") or 0)
                # a replay upload is the one large body: only for a registered publisher, checked before it is read
                big = method == "POST" and target.split("?")[0].endswith("/api/replays") and self.auth_pub(hd) is not None
                # (the other one: a Battle Replay save from a signed-in player)
                save = self.jobs is not None and method == "POST" and target.split("?")[0].endswith("/api/me/replays") and self.session_pub(hd)[0] is not None
                if cl > (self.cfg["max_replay_bytes"] if big else RJ.MAX_BODY if save else 65536):
                    await self.reply(writer, 413, {"error": "too_big"}); return
                if cl: body = await reader.readexactly(cl)
                self.m["http_reqs"] += 1
                u = urlsplit(target)
                q = {k: v[0] for k, v in parse_qs(u.query).items()}
                upath = u.path
                bp = self.cfg["base_path"].rstrip("/")
                if bp:
                    if upath == bp:
                        await self.reply(writer, 301, b"", extra=["Location: " + bp + "/"]); continue
                    if upath.startswith(bp + "/"): upath = upath[len(bp):]
                    elif upath != "/healthz":
                        await self.reply(writer, 404, {"error": "not_found", "hint": "site is under " + bp + "/"}); continue
                if hd.get("upgrade", "").lower() == "websocket":
                    await self.websocket(reader, writer, upath, q, hd, ip)
                    return
                keep = await self.route(writer, method, unquote(upath), q, hd, body, ip)
                if not keep or hd.get("connection", "").lower() == "close":
                    return
        except (ConnectionError, asyncio.IncompleteReadError):
            pass
        except Exception:
            log.exception("http error")
        finally:
            try: writer.close()
            except Exception: pass

    async def reply(self, w, code, body, ctype="application/json", extra=None, head=False, cors=True):
        if not isinstance(body, (bytes, bytearray)):
            body = json.dumps(body, separators=(",", ":")).encode()
        reason = {200: "OK", 301: "Moved Permanently", 204: "No Content", 304: "Not Modified", 400: "Bad Request", 401: "Unauthorized", 403: "Forbidden", 404: "Not Found", 405: "Method Not Allowed",
                  413: "Payload Too Large", 429: "Too Many Requests", 503: "Service Unavailable"}.get(code, "OK")
        h = ["HTTP/1.1 %d %s" % (code, reason), "Content-Type: " + ctype, "Content-Length: %d" % len(body), "X-Content-Type-Options: nosniff"]
        if self.cfg["cors"] and cors:
            h += ["Access-Control-Allow-Origin: *", "Access-Control-Allow-Headers: X-Spectate-Token, Authorization, Content-Type",
                  "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS"]
        h += extra or []
        w.write(("\r\n".join(h) + "\r\n\r\n").encode() + (b"" if head else body))
        await w.drain()

    async def route(self, w, method, path, q, hd, body, ip):
        loop = asyncio.get_running_loop()
        private = path in ("/api/me", "/api/register", "/api/recover", "/api/weblogin", "/api/session", "/api/identity", "/api/replays") or path.startswith(("/api/me/", "/api/session/", "/api/my/"))
        if method == "OPTIONS":
            await self.reply(w, 204, b"", cors=not private); return True
        head = method == "HEAD"
        if method not in ("GET", "HEAD", "POST", "DELETE"):
            await self.reply(w, 405, {"error": "method"}); return True
        if path == "/api/discord/client" and method in ("GET", "HEAD"):
            await self.reply(w, 200, {"client_id": self.cfg.get("discord_client_id", "")}, head=head); return True
        if path == "/healthz":
            await self.reply(w, 200, {"ok": True, "live": len(self.live), "uptime": int(time.time() - self.t0)}); return True
        if path == "/metrics":
            await self.reply(w, 200, dict(self.m, live=len(self.live), viewers=len(self.viewers), uptime=int(time.time() - self.t0),
                                          **{"db_" + k: v for k, v in self.store.stats().items()}))
            return True
        if path == "/api/beacon" and method == "POST":   # analytics.py: anonymous counts from the viewer and the homepage
            b = self.beacon_buckets.get(ip)
            if b is None:
                if len(self.beacon_buckets) > 20000: self.beacon_buckets.clear()
                b = self.beacon_buckets[ip] = Bucket(0.5, 30)
            if self.analytics and b.take() and len(body) <= 16384 and hd.get("dnt") != "1" and hd.get("sec-gpc") != "1":
                await loop.run_in_executor(None, self.analytics.record, body, ip, hd.get("user-agent", ""))
            await self.reply(w, 204, b""); return True
        if path == "/api/analytics" and method in ("GET", "HEAD"):   # the summary, for the admin key only (#/stats in the viewer)
            ak = self.cfg["admin_key"]
            if not ak or not hmac.compare_digest(hd.get("authorization", ""), "Bearer " + ak) or not self.analytics:
                await self.reply(w, 401, {"error": "auth"}); return True
            try: days = int(q.get("days", 30))
            except ValueError: days = 30
            await self.reply(w, 200, await loop.run_in_executor(None, self.analytics.summary, days), extra=["Cache-Control: no-store"], head=head); return True
        if path == "/api/live":
            await self.reply(w, 200, {"matches": self.live_headers(q.get("debug") == "1")}, head=head); return True
        if path.startswith("/api/live/") and len(path) > 10:
            # state of one match id (the live key): live / finished (+ stored id and header) / ended and not saved / unknown
            key = unquote(path[10:])
            if key.endswith("/replay.bin"):     # the records so far, for a viewer that asks again and again (the game's Watch mode); X-Next = the next call's `from`
                lm = self.live.get(key[:-11])
                if lm is None or lm.first_tick is None:
                    await self.reply(w, 404, {"error": "not_found"}, head=head); return True
                try: frm = max(0, int(q.get("from", 0)))
                except ValueError:
                    await self.reply(w, 400, {"error": "bad_query"}); return True
                recs = lm.records[frm:]; lm.watched = True
                await self.reply(w, 200, b"".join(struct.pack("<I", len(r)) + r for r in recs), "application/octet-stream", ["X-Next: %d" % (frm + len(recs))], head=head); return True
            if key in self.live and self.live[key].end is None:
                await self.reply(w, 200, {"state": "live", "id": key}, head=head); return True
            sid = await loop.run_in_executor(None, self.store.id_by_key, key)
            if sid is not None:
                row = await loop.run_in_executor(None, self.store.get_match, sid)
                await self.reply(w, 200, {"state": "finished", "stored": True, "id": str(sid), "match": self.row_header(row, True)}, head=head); return True
            if key in self.ended_keys or key in self.live:
                await self.reply(w, 410, {"state": "ended", "stored": False, "error": "ended_not_saved"}, head=head); return True
            await self.reply(w, 404, {"state": "unknown", "error": "not_found"}, head=head); return True
        if path == "/api/matches":
            try:
                rows, total = await loop.run_in_executor(None, lambda: self.store.list_matches(
                    mode=self.mode_arg(q.get("mode")), char=int(q["char"]) if q.get("char") else None, player=q.get("player"),
                    since=self.date(q.get("from")), until=self.date(q.get("to"), True),
                    limit=max(1, min(200, int(q.get("limit", 50)))), offset=max(0, int(q.get("offset", 0))),
                    stage=int(q["stage"]) if q.get("stage") else None, event=self.event_arg(q.get("event")), longest=q.get("sort") == "long", debug=q.get("debug") == "1"))
            except (ValueError, KeyError):
                await self.reply(w, 400, {"error": "bad_query"}); return True
            await self.reply(w, 200, {"total": total, "matches": [self.row_header(r) for r in rows]}, head=head); return True
        if path == "/api/filters":
            f = await loop.run_in_executor(None, self.store.filters)
            await self.reply(w, 200, dict(f, modes=[k for k, n in W.SHORT.items() if n in f["modes"]]), head=head); return True
        if path == "/api/rivals":
            rk = await self.ranking()
            try: n = max(1, min(100, int(q.get("limit", 20))))
            except ValueError: n = 20
            ids = await loop.run_in_executor(None, self.store.match_ids)
            await self.reply(w, 200, {"rivals": [self.rival_json(rk, k, ids) for k in rk["rivals"][:n]], "total": len(rk["rivals"])}, head=head); return True
        if path.startswith("/api/rivals/"):
            rk = await self.ranking(); two = path[len("/api/rivals/"):].split("/")
            pair = tuple(sorted(two))
            if len(two) != 2 or pair not in rk["pairs"]:
                await self.reply(w, 404, {"error": "unknown pair"}); return True
            ids = await loop.run_in_executor(None, self.store.match_ids)
            keys = [k for _, k, _ in reversed(rk["pairs"][pair]) if k in ids][:100]
            rows = await loop.run_in_executor(None, lambda: [self.store.get_match(ids[k]) for k in keys])
            await self.reply(w, 200, dict(self.rival_json(rk, pair, ids), matches=[self.row_header(r) for r in rows if r]), head=head); return True
        if path == "/api/players" or path.startswith("/api/players/"):
            rk = await self.ranking()
            if path == "/api/players":
                f = q.get("q", "").lower()
                lst = [dict(self.player_json(e, i), **({"history": self.history_json(e)} if q.get("history") == "1" else {})) for i, e in enumerate(rk["order"]) if f in (e["name"] or "Anonymous player").lower()]
                srt = q.get("sort", "rank")
                if srt == "matches": lst.sort(key=lambda x: (-x["matches"], x["order"]))
                elif srt == "recent": lst.sort(key=lambda x: (-x["last"], x["order"]))
                elif srt == "name": lst.sort(key=lambda x: (x["name"].lower(), x["order"]))
                await self.reply(w, 200, {"players": lst[:max(1, min(500, int(q.get("limit", 200) or 200)))], "total": len(lst), "min_rated": self.cfg["min_rated_matches"],
                                          "ranked": sum(1 for e in rk["order"] if e["ranked"])}, head=head); return True
            key = path[len("/api/players/"):]
            idx = next((i for i, e in enumerate(rk["order"]) if e["id"] == key), None)
            if idx is None: idx = next((i for i, e in enumerate(rk["order"]) if (e["name"] or "").lower() == key.lower()), None)
            if idx is None:
                await self.reply(w, 404, {"error": "unknown player"}); return True
            e = rk["order"][idx]
            try: n = max(1, min(500, int(q.get("recent", 12))))
            except ValueError: n = 12
            rows, total = await loop.run_in_executor(None, self.store.recent_for_pubs, rk["members"][e["id"]], n)
            recent = []
            for r, slot in rows:
                x = self.row_header(r); x["my_slot"] = slot; d = e["deltas"].get(r["key"])
                if d is not None: x["rating_delta"] = round(d, 2)
                recent.append(x)
            ids = await loop.run_in_executor(None, self.store.match_ids)
            riv = [self.rival_json(rk, k, ids, e["id"]) for k in sorted((k for k in rk["pairs"] if e["id"] in k), key=lambda k: (-len(rk["pairs"][k]), -rk["pairs"][k][-1][0]))[:20]]
            await self.reply(w, 200, dict(self.player_json(e, idx), char_wl=e["char_wl"], history=self.history_json(e), rivals=riv, min_rated=self.cfg["min_rated_matches"], recent=recent, recent_total=total), head=head); return True
        if path.startswith("/api/matches/"):
            parts = path[len("/api/matches/"):].split("/")
            try: mid = int(parts[0])
            except ValueError:
                await self.reply(w, 404, {"error": "not_found"}); return True
            if len(parts) == 1 and method == "DELETE":
                await self.reply(w, 403, {"error": "use DELETE /api/my/matches"}); return True
            row = await loop.run_in_executor(None, self.store.get_match, mid)
            if not row:
                await self.reply(w, 404, {"error": "not_found"}); return True
            if len(parts) == 1:
                await self.reply(w, 200, self.row_header(row, True), head=head); return True
            if parts[1] == "replay":
                blob = await loop.run_in_executor(None, self.store.get_data, mid)
                rf = await loop.run_in_executor(None, lambda: W.replay_file(row["info"], unpack_records(blob), mid, row["duration"], row["result"]))
                await self.reply(w, 200, rf, head=head); return True
            if parts[1] == "replay.bin":
                blob = await loop.run_in_executor(None, self.store.get_data, mid)
                recs = unpack_records(blob)
                await self.reply(w, 200, b"".join(struct.pack("<I", len(r)) + r for r in recs), "application/octet-stream", head=head); return True
            await self.reply(w, 404, {"error": "not_found"}); return True
        if private:
            return await self.private_route(w, method, path, q, hd, body, ip)
        if path.startswith("/admin/") and method == "POST":
            ak = self.cfg["admin_key"]
            if not ak or hd.get("authorization", "") != "Bearer " + ak:
                await self.reply(w, 401, {"error": "auth"}); return True
            try: th = "%016x" % int(q.get("pub", ""), 16)
            except ValueError: th = ""
            if path == "/admin/rerate":                     # stored matches / identities were changed outside the server process (CLI merge, tests)
                self.on_changed(); await self.reply(w, 200, {"ok": True}); return True
            if path in ("/admin/mark_debug", "/admin/unmark_debug"):   # ?ids=1,2,3 and / or ?before=<unix time>: move stored matches to the debug view (and out of the rankings) / back
                try: ids = [int(x) for x in q.get("ids", "").split(",") if x.strip()]; before = float(q["before"]) if q.get("before") else None
                except ValueError: await self.reply(w, 400, {"error": "bad_args"}); return True
                dbg = path == "/admin/mark_debug"
                done = await loop.run_in_executor(None, lambda: self.store.mark_debug(ids, before, dbg))
                self.debug_pubs = self.store.debug_pubs(); self.on_changed(); await self.reply(w, 200, {"ok": True, "changed": done}); return True
            if path in ("/admin/revoke", "/admin/unrevoke") and th:
                await loop.run_in_executor(None, self.store.set_revoked, th, path == "/admin/revoke", q.get("note"))
                if th in self.pubs: self.pubs[th][2] = path == "/admin/revoke"
                await self.reply(w, 200, {"ok": True}); return True
            await self.reply(w, 400, {"error": "bad_admin"}); return True
        if path.startswith("/api/") or path.startswith("/ws/"):
            await self.reply(w, 404, {"error": "not_found"}); return True
        if method in ("GET", "HEAD"):
            await self.serve_static(w, path, head, hd)
            return True
        await self.reply(w, 405, {"error": "method"}); return True

    # ------------------------------------------------------------ Battle Replay saves
    async def store_replay(self, pub, body):
        """a recording of a replay save -> the stored match: (HTTP status, answer)"""
        loop, c = asyncio.get_running_loop(), self.cfg
        try: mm, recs = await loop.run_in_executor(None, replay_match, body)
        except S.Bad as e: return 400, {"error": "bad_recording", "why": str(e)}
        if mm["last_frame"] - mm["first_frame"] + 1 < c["min_store_frames"]: return 400, {"error": "too_short"}
        async with self.replay_lock:                    # the same save uploaded twice is one match
            old = await loop.run_in_executor(None, self.store.id_by_key, mm["key"])
            if old is not None: return 200, {"id": str(old), "duplicate": True}
            mm["debug"] = pub in self.debug_pubs
            mid = await loop.run_in_executor(None, self.store.insert_match, mm, recs, [(pub, -1)])
        self.m["stored"] += 1; log.info("stored replay %d (%s)", mid, mm["key"])
        self.on_stored(mid)
        return 200, {"id": str(mid), "duplicate": False}

    async def jobs_loop(self):
        """takes in what the converter (replay_worker.py) has finished"""
        while True:
            await asyncio.sleep(1)
            try:
                for jid, pub, rec, err in self.jobs.finished():
                    if rec and not self.pub_ok_status(pub): rec, err = None, "failed"       # (erased or blocked meanwhile)
                    if rec:
                        try: body = RJ.read_result(rec, "replay.dspcrec", self.cfg["max_replay_bytes"])
                        except OSError: body = b""
                        code, d = (400, {"error": "too_big"}) if len(body) > self.cfg["max_replay_bytes"] else await self.store_replay(pub, body)
                        if jid not in self.jobs.jobs:                                            # erased while it was being stored
                            if code == 200: await asyncio.get_running_loop().run_in_executor(None, self.store.delete_by_pub, pub); self.on_changed()
                            continue
                        if code == 200: self.jobs.close(jid, match=d["id"], duplicate=d["duplicate"]); continue
                        log.warning("replay save %s: %s", jid[:8], d); err = "too_short" if d["error"] == "too_short" else "failed"
                    self.jobs.close(jid, error=err)
                self.jobs.forget()
            except Exception: log.exception("replay jobs")

    # ------------------------------------------------------------ accounts: register / recover / web sessions
    ALPHA = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"

    def newcode(self, groups, size=4):
        return "-".join("".join(secrets.choice(self.ALPHA) for _ in range(size)) for _ in range(groups))

    def jbody(self, body):
        try:
            d = json.loads(body or b"{}")
            return d if isinstance(d, dict) else {}
        except ValueError:
            return {}

    def origin_ok(self, hd):
        """CSRF: cookie-authenticated POST/DELETE must carry our own Origin (on top of SameSite=Strict on the cookie)"""
        o = hd.get("origin", "")
        if not o: return False
        pu = self.cfg["public_url"]
        if pu:
            u = urlsplit(pu); return o == "%s://%s" % (u.scheme, u.netloc)
        scheme = "https" if (self.cfg["cookie_secure"] or hd.get("x-forwarded-proto") == "https") else "http"
        return o == "%s://%s" % (scheme, hd.get("host", ""))

    def cookie_hdr(self, sid, maxage):
        bp = self.cfg["base_path"].rstrip("/") or "/"
        return "Set-Cookie: dsid=%s; Path=%s; Max-Age=%d; HttpOnly; SameSite=Strict%s" % (sid, bp, maxage, "; Secure" if self.cfg["cookie_secure"] else "")

    def session_pub(self, hd):
        ck = hd.get("cookie", "")
        sid = next((c.split("=", 1)[1] for c in (x.strip() for x in ck.split(";")) if c.startswith("dsid=")), "")
        s = self.store.session(sid)
        return (s[0] if s and self.pub_ok_status(s[0]) else None), sid

    def make_session(self, pub):
        sid = secrets.token_urlsafe(32)
        self.store.set_session(sid, pub, time.time() + self.cfg["session_hours"] * 3600)
        return sid

    def pub_ok_status(self, pub):
        r = self.pubs.get(pub)
        return r is not None and not r[2]

    def new_token(self, pub):
        tok = secrets.token_bytes(16)
        r = self.pubs.get(pub)
        if r is not None:
            r[0] = tok; r[3], r[4] = None, 0
        return tok

    async def create_pub(self, debug=False):
        """a new publisher (an install that registers, or a player who first signs in on the site with Discord) -> (id, token, recovery code)"""
        pub = "%016x" % secrets.randbits(64)
        while pub in self.pubs or int(pub, 16) == 0: pub = "%016x" % secrets.randbits(64)
        tok, code = secrets.token_bytes(16), self.newcode(5)
        await asyncio.get_running_loop().run_in_executor(None, self.store.register_pub, pub, tok, code, time.time(), debug)
        self.pubs[pub] = [tok, time.time(), False, None, 0, 0]
        if debug: self.debug_pubs.add(pub)
        self.m["registered"] += 1
        return pub, tok, code

    async def private_route(self, w, method, path, q, hd, body, ip):
        loop = asyncio.get_running_loop()
        c, m = self.cfg, self.m
        nc = ["Cache-Control: no-store"]
        R = lambda code, obj, extra=None: self.reply(w, code, obj, extra=(extra or []) + nc, cors=False)
        data = self.jbody(body)
        # --- register (HTTPS only: the token is returned once and never travels on UDP)
        if path == "/api/register" and method == "POST":
            if not self.bucket(self.regb, ("reg", ip), c["register_per_ip_hour"] / 3600, c["register_per_ip_hour"]).take():
                m["reg_denied"] += 1; await R(429, {"error": "rate_limited"}); return True
            pub, tok, code = await self.create_pub(bool(data.get("debug")))
            self.apply_ident(pub, data)
            await R(200, {"proto": 2, "publisher_id": pub, "token": tok.hex(), "recovery_code": code, "udp_port": c["udp_port"]}); return True
        # --- recover: recovery code -> new token (old one dies) + a fresh recovery code
        if path == "/api/recover" and method == "POST":
            code = str(data.get("recovery_code", ""))
            try: pub = "%016x" % int(str(data["publisher_id"]), 16) if data.get("publisher_id") else ""
            except ValueError: pub = "bad"
            if not pub:                                         # a reinstall lost the id: the code (100 bits) identifies the publisher
                pub = (await loop.run_in_executor(None, self.store.pub_by_recovery, code))[0] or "unknown"
            if not self.bucket(self.recb, ip, c["recover_per_ip_hour"] / 3600, c["recover_per_ip_hour"]).take() or \
                    not self.bucket(self.recpub, pub, c["recover_per_pub_hour"] / 3600, c["recover_per_pub_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            ok, revoked = await loop.run_in_executor(None, self.store.check_recovery, pub, code)
            if not ok or revoked:
                await R(403 if not revoked else 403, {"error": "bad_recovery"}); return True
            tok, ncode = self.new_token(pub), self.newcode(5)
            await loop.run_in_executor(None, self.store.rekey, pub, tok, ncode)
            await loop.run_in_executor(None, self.store.drop_other_sessions, pub, "")   # whoever had the old code is signed out
            m["recovered"] += 1
            self.apply_ident(pub, data)
            await R(200, {"proto": 2, "publisher_id": pub, "token": tok.hex(), "recovery_code": ncode, "udp_port": c["udp_port"]}); return True
        # --- a converted Battle Replay save (games/dissidia/tools/replay_convert.py): one recording file, stored as a finished match, never rated
        if path == "/api/replays" and method == "POST":
            pub = self.auth_pub(hd)
            if pub is None: await R(401, {"error": "auth"}); return True
            n = c["replays_per_pub_hour"]
            if not self.bucket(self.replayb, pub, n / 3600, n).take() or not self.bucket(self.replayb, ("ip", ip), n / 3600, n).take():
                await R(429, {"error": "rate_limited"}); return True
            await R(*await self.store_replay(pub, body)); return True
        # --- game-authenticated delete (token in headers, HTTPS only)
        if path == "/api/my/matches" and method in ("DELETE", "POST"):
            pub, tok = hd.get("x-spectate-publisher", ""), hd.get("x-spectate-token", "")
            try: pub = "%016x" % int(pub, 16); tokb = bytes.fromhex(tok)
            except ValueError: pub, tokb = "", b""
            r = self.pubs.get(pub)
            if r is None or len(tokb) != 16 or not hmac.compare_digest(r[0], tokb):
                await R(401, {"error": "publisher/token"}); return True
            d, a = await loop.run_in_executor(None, self.store.delete_by_pub, pub)
            self.on_changed()
            await R(200, {"ok": True, "deleted": d, "anonymised": a}); return True
        # --- game-authenticated full erasure of the player profile (this install's ratings, names and links)
        if path == "/api/my/profile" and method in ("DELETE", "POST"):
            pub, tok = hd.get("x-spectate-publisher", ""), hd.get("x-spectate-token", "")
            try: pub = "%016x" % int(pub, 16); tokb = bytes.fromhex(tok)
            except ValueError: pub, tokb = "", b""
            r = self.pubs.get(pub)
            if r is None or len(tokb) != 16 or not hmac.compare_digest(r[0], tokb):
                await R(401, {"error": "publisher/token"}); return True
            d, a = await loop.run_in_executor(None, self.store.delete_by_pub, pub)
            if self.jobs is not None: self.jobs.drop(pub)
            n = await loop.run_in_executor(None, self.store.erase_profile, [pub]); self.on_changed()
            await R(200, {"ok": True, "deleted": d, "anonymised": a, "ratings_erased": n}); return True
        # --- rank-change notifications (PROTOCOL_V2.md D.6): poll, ack, settings; publisher-authenticated, HTTPS only
        if path in ("/api/my/rank", "/api/my/rank/ack", "/api/my/rank/settings"):
            pub = self.auth_pub(hd)
            if pub is None:
                await R(401, {"error": "publisher/token"}); return True
            if not self.bucket(self.regb, ("rk", pub), c["rank_per_pub_hour"] / 3600, c["rank_per_pub_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            st = self.store
            if path == "/api/my/rank" and method == "GET":
                rk = await self.ranking()
                e = rk["ent"].get(rk["pubmap"].get(pub))
                rank = e["rank"] if e else None
                evs = await loop.run_in_executor(None, st.rank_pending_events, pub)
                sets = await loop.run_in_executor(None, st.rank_settings, pub)
                last = await loop.run_in_executor(None, st.rank_last_event, pub)
                summ = RN.summarize(evs, sets)
                await R(200, {"ok": True, "rank": rank, "ranked": rank is not None, "previous_rank": last["old"] if last else None,
                              "total_ranked": sum(1 for x in rk["ent"].values() if x["ranked"]), "top3": rank is not None and rank <= RN.PODIUM, "rated": e["rated"] if e else 0,
                              "min_rated": c["min_rated_matches"], "settings": sets, "seq": evs[-1]["id"] if evs else 0,
                              "events": [{"id": x["id"], "at": int(x["at"] * 1000), "old": x["old"], "new": x["new"]} for x in evs],
                              "summary": summ, "notify": bool(summ and summ["notify"])}); return True
            if path == "/api/my/rank/ack" and method == "POST":
                try: upto = int(data.get("upto", 0))
                except (TypeError, ValueError): await R(400, {"error": "bad_upto"}); return True
                more = await loop.run_in_executor(None, st.rank_ack, pub, upto)
                if not more: self.rank_pending.discard(pub)
                await R(200, {"ok": True, "pending": more}); return True
            if path == "/api/my/rank/settings" and method == "POST":
                for k in ("notify_all", "notify_off"):
                    if k in data and not isinstance(data[k], bool): await R(400, {"error": "bad_" + k}); return True
                sets = await loop.run_in_executor(None, lambda: st.set_rank_settings(pub, data.get("notify_all"), data.get("notify_off")))
                await R(200, {"ok": True, "settings": sets}); return True
            await R(405, {"error": "method"}); return True
        # --- identity: Discord id / sidecar uuid (publisher-authenticated, HTTPS only)
        if path == "/api/identity" and method == "POST":
            pub, tok = hd.get("x-spectate-publisher", ""), hd.get("x-spectate-token", "")
            try: pub = "%016x" % int(pub, 16); tokb = bytes.fromhex(tok)
            except ValueError: pub, tokb = "", b""
            r = self.pubs.get(pub)
            if r is None or r[2] or len(tokb) != 16 or not hmac.compare_digest(r[0], tokb):
                await R(401, {"error": "publisher/token"}); return True
            if not self.bucket(self.regb, ("id", pub), c["ident_per_pub_hour"] / 3600, c["ident_per_pub_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            if not self.apply_ident(pub, data):
                await R(400, {"error": "bad_identity"}); return True
            rk = await self.ranking()
            await R(200, {"ok": True, "regenerate": pub in rk["regen"], "linked": self.discord_linked(rk["members"].get(rk["pubmap"].get(pub), [pub]))}); return True
        # --- delete with the recovery code alone (lost install)
        if path == "/api/my/matches/delete" and method == "POST":
            if not self.bucket(self.recb, ip, c["recover_per_ip_hour"] / 3600, c["recover_per_ip_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            pub, revoked = await loop.run_in_executor(None, self.store.pub_by_recovery, str(data.get("recovery_code", "")))
            if not pub:
                await R(403, {"error": "bad_recovery"}); return True
            d, a = await loop.run_in_executor(None, self.store.delete_by_pub, pub)
            self.on_changed()
            await R(200, {"ok": True, "deleted": d, "anonymised": a}); return True
        # --- game-authenticated one-time web sign-in code
        if path in ("/api/weblogin",) and method == "POST":
            pub, tok = hd.get("x-spectate-publisher", ""), hd.get("x-spectate-token", "")
            try: pub = "%016x" % int(pub, 16); tokb = bytes.fromhex(tok)
            except ValueError: pub, tokb = "", b""
            r = self.pubs.get(pub)
            if r is None or r[2] or len(tokb) != 16 or not hmac.compare_digest(r[0], tokb):
                await R(401, {"error": "publisher/token"}); return True
            if not self.bucket(self.regb, ("wl", pub), c["weblogin_per_pub_hour"] / 3600, c["weblogin_per_pub_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            code = self.newcode(2, 5)
            if len(self.webcodes) > 20000: self.webcodes.clear()
            self.webcodes[code] = (pub, time.time() + c["webcode_minutes"] * 60)
            scheme = hd.get("x-forwarded-proto") or ("https" if c["cookie_secure"] else "http")
            base = c["public_url"].rstrip("/") or ("%s://%s%s" % (scheme, hd.get("host", "localhost"), c["base_path"].rstrip("/")))
            await R(200, {"code": code, "expires_in": c["webcode_minutes"] * 60, "link": "%s/#/me?code=%s" % (base, code)}); return True
        # --- exchange a one-time code or the recovery code for a session cookie
        if path == "/api/session" and method == "POST":
            if not self.bucket(self.recb, ("code", ip), c["code_attempts_per_ip_hour"] / 3600, c["code_attempts_per_ip_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            pub = None
            if data.get("code"):
                ent = self.webcodes.pop(str(data["code"]).upper().strip(), None)         # single use, popped before the expiry check
                if ent and ent[1] >= time.time() and self.pub_ok_status(ent[0]): pub = ent[0]
            elif data.get("discord_token"):               # sign in with Discord: the player who linked this account, or a new one
                tok = str(data["discord_token"])
                if not re.fullmatch(r"[A-Za-z0-9._~+/=-]{10,200}", tok):
                    await R(400, {"error": "bad_token"}); return True
                did = await loop.run_in_executor(None, self.discord_user_id, tok, self.cfg.get("discord_client_id"), self.cfg.get("discord_api", "https://discord.com/api/v10"))
                if not did:
                    await R(403, {"error": "discord_rejected"}); return True
                dh = ID.discord_hash(self.secret, did)
                known = await loop.run_in_executor(None, self.store.pubs_by_discord, dh)
                pub = next((x for x in known if self.pub_ok_status(x)), None)
                if not pub:
                    if known or not dh:                   # blocked installs only: no fresh account around the block
                        await R(403, {"error": "discord_rejected"}); return True
                    if not self.bucket(self.regb, ("reg", ip), c["register_per_ip_hour"] / 3600, c["register_per_ip_hour"]).take():
                        m["reg_denied"] += 1; await R(429, {"error": "rate_limited"}); return True
                    pub = (await self.create_pub())[0]
                    self.prove_discord(pub, did)
            elif data.get("recovery_code"):
                p2, revoked = await loop.run_in_executor(None, self.store.pub_by_recovery, str(data["recovery_code"]))
                if p2 and not revoked: pub = p2
            if not pub:
                await R(403, {"error": "bad_code"}); return True
            sid = self.make_session(pub)
            await R(200, {"ok": True}, [self.cookie_hdr(sid, c["session_hours"] * 3600)]); return True
        # --- everything below needs the session cookie; mutations also need our Origin
        pub, sid = self.session_pub(hd)
        if path == "/api/session/logout" and method == "POST":
            if pub and not self.origin_ok(hd): await R(403, {"error": "origin"}); return True
            self.store.drop_session(sid)
            await R(200, {"ok": True}, [self.cookie_hdr("", 0)]); return True
        if not pub:
            await R(401, {"error": "not_signed_in"}); return True
        if method in ("POST", "DELETE") and not self.origin_ok(hd):
            await R(403, {"error": "origin"}); return True
        if path == "/api/me/replays" and self.jobs is not None and method in ("GET", "POST"):
            if method == "POST":
                try: files = RJ.read_files(data)
                except RJ.BadSave as e: await R(400, {"error": str(e)}); return True
                if self.jobs.waiting(pub) >= c["replay_saves_waiting"] or self.jobs.waiting() >= c["replay_saves_waiting_all"]:
                    await R(503, {"error": "queue_full"}); return True
                n = c["replay_saves_per_pub_hour"]
                if not self.bucket(self.replayb, ("save", pub), n / 3600, n).take() or not self.bucket(self.replayb, ("saveip", ip), 2 * n / 3600, 2 * n).take():
                    await R(429, {"error": "rate_limited"}); return True
                self.jobs.add(pub, files)
            await R(200, {"uploads": self.jobs.view(pub)}); return True
        if path == "/api/me" and method == "GET":
            self.store.set_session(sid, pub, time.time() + c["session_hours"] * 3600)      # every visit starts the time over
            rk = await self.ranking()
            ent = rk["pubmap"].get(pub)
            mem = sorted(rk["members"].get(ent, [pub]))
            rows = await loop.run_in_executor(None, self.store.my_matches, mem)
            ms = []
            for row, slot, others in rows:
                hdr = self.row_header(row)
                hdr["my_slot"] = slot; hdr["others"] = others
                ms.append(hdr)
            nm = self.store.name_rows()
            names = sorted(({"device": self.dev_id(p), "this": p == pub, "name": nm[p][0], "at": int(nm[p][1] * 1000)} for p in mem if p in nm and nm[p][0]), key=lambda x: -x["at"])
            await R(200, {"uploads": self.jobs.view(pub) if self.jobs is not None else None, "matches": ms, "devices": self.devices_of(rk, pub, mem), "names": names,
                          "discord": {"linked": self.discord_linked(mem), "client_id": c.get("discord_client_id", "")},
                          "player": next((self.player_json(e, i) for i, e in enumerate(rk["order"]) if e["id"] == ent), None)}, [self.cookie_hdr(sid, c["session_hours"] * 3600)]); return True
        if path == "/api/me/link" and method == "POST":
            # merge another install into this player: its one-time web-login code (Settings > Network > Manage my matches on the web) or its recovery code
            if not self.bucket(self.recb, ("link", ip), c["link_per_ip_hour"] / 3600, c["link_per_ip_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            other = None
            if data.get("code"):
                ent = self.webcodes.pop(str(data["code"]).upper().strip(), None)
                if ent and ent[1] >= time.time() and self.pub_ok_status(ent[0]): other = ent[0]
            elif data.get("recovery_code"):
                p2, revoked = await loop.run_in_executor(None, self.store.pub_by_recovery, str(data["recovery_code"]))
                if p2 and not revoked: other = p2
            if not other:
                await R(403, {"error": "bad_code"}); return True
            if other == pub:
                await R(400, {"error": "same_device"}); return True
            await loop.run_in_executor(None, self.store.add_manual, pub, other); self.on_changed()
            rk = await self.ranking()
            await R(200, {"ok": True, "devices": self.devices_of(rk, pub, sorted(rk["members"].get(rk["pubmap"].get(pub), [pub])))}); return True
        if path == "/api/me/discord" and method == "POST":
            # link this player to a Discord account: the page ran Discord's OAuth (implicit grant, scope identify) and hands over the access token; only the user id is read and kept (hashed)
            if not self.bucket(self.recb, ("dlink", ip), c["link_per_ip_hour"] / 3600, c["link_per_ip_hour"]).take():
                await R(429, {"error": "rate_limited"}); return True
            tok = str(data.get("access_token", ""))
            if not re.fullmatch(r"[A-Za-z0-9._~+/=-]{10,200}", tok):
                await R(400, {"error": "bad_token"}); return True
            did = await loop.run_in_executor(None, self.discord_user_id, tok, self.cfg.get("discord_client_id"), self.cfg.get("discord_api", "https://discord.com/api/v10"))
            if not did:
                await R(403, {"error": "discord_rejected"}); return True
            if not self.prove_discord(pub, did):
                await R(400, {"error": "bad_id"}); return True
            await R(200, {"ok": True}); return True
        if path == "/api/me/unlink" and method == "POST":
            rk = await self.ranking()
            mem = rk["members"].get(rk["pubmap"].get(pub), [pub])
            tgt = next((p for p in mem if self.dev_id(p) == str(data.get("device", ""))), None)
            if not tgt:
                await R(404, {"error": "no_such_device"}); return True
            uid = self.store.idents().get(tgt, ("", "", ""))[1]
            await loop.run_in_executor(None, self.store.remove_manual, [tgt])
            await loop.run_in_executor(None, self.store.set_ident, tgt, "", "", "")      # also cut its Discord / sidecar links; the sidecar links again when it is reported again, Discord needs a new sign-in
            self.on_changed()
            await R(200, {"ok": True, "may_relink": bool(uid)}); return True
        mm = re.match(r"^/api/me/matches/(\d+)$", path)
        if mm and method == "DELETE":
            d, a = await loop.run_in_executor(None, self.store.delete_by_pub, pub, int(mm.group(1))); self.on_changed()
            await R(200, {"ok": True, "deleted": d, "anonymised": a}); return True
        if path == "/api/me/delete-all" and method == "POST":
            d, a = await loop.run_in_executor(None, self.store.delete_by_pub, pub)
            self.on_changed()
            await R(200, {"ok": True, "deleted": d, "anonymised": a}); return True
        if path == "/api/me/erase-profile" and method == "POST":
            # full erasure: matches (as in delete-all), then the player's ratings, names and every identity link; ranks recompute
            rk = await self.ranking()
            mem = list(rk["members"].get(rk["pubmap"].get(pub), [pub]))
            for p in mem:
                if self.jobs is not None: self.jobs.drop(p)
                await loop.run_in_executor(None, self.store.delete_by_pub, p)
            n = await loop.run_in_executor(None, self.store.erase_profile, mem); self.on_changed()
            await R(200, {"ok": True, "devices": len(mem), "ratings_erased": n}); return True
        if path == "/api/me/rotate" and method == "POST":
            self.new_token(pub); ncode = self.newcode(5)
            tok = self.pubs[pub][0]
            await loop.run_in_executor(None, self.store.rekey, pub, tok, ncode)
            for k in [k for k, v in self.webcodes.items() if v[0] == pub]: del self.webcodes[k]
            self.store.drop_other_sessions(pub, sid)       # somebody else may have had the code: only this browser stays signed in
            await R(200, {"ok": True, "recovery_code": ncode}); return True
        await R(404, {"error": "not_found"}); return True

    @staticmethod
    def dev_id(pub): return hashlib.sha256(b"dev|" + pub.encode()).hexdigest()[:8]

    @staticmethod
    def discord_user_id(tok, client_id, api="https://discord.com/api/v10"):
        """the numeric Discord user id for an OAuth access token issued to our own app ('' = rejected); blocking: run it in an executor.
        /oauth2/@me names the app: /users/@me takes a token of any app, so whoever runs one could sign in here as its users"""
        import urllib.request
        try:
            rq = urllib.request.Request(api.rstrip("/") + "/oauth2/@me", headers={"Authorization": "Bearer " + tok, "User-Agent": "DissidiaSpectate (link)"})
            with urllib.request.urlopen(rq, timeout=8) as r: a = json.loads(r.read().decode("utf-8", "replace"))
            if not client_id or str(a["application"]["id"]) != str(client_id): return ""
            did = str(a["user"]["id"])
        except Exception: return ""
        return did if re.fullmatch(r"\d{5,25}", did) else ""

    def apply_ident(self, pub, data):
        """store the Discord id (hashed; a claim, see identity.py) / sidecar uuid a publisher reported; False = a malformed value"""
        did, uid = data.get("discord_id"), data.get("link_uuid")
        dh = ID.discord_hash(self.secret, did) if did else None
        if did and not dh: return False
        if uid is not None and uid != "":
            uid = str(uid).lower()
            if not re.fullmatch(r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}", uid): return False
        else: uid = None
        if dh is None and uid is None: return True
        self.store.set_ident(pub, dh, uid); self.on_changed()
        return True

    def prove_discord(self, pub, did):
        """did came from Discord itself (discord_user_id): this install belongs to that account; False = a malformed id"""
        dh = ID.discord_hash(self.secret, did)
        if not dh: return False
        self.store.set_ident(pub, proven=dh); self.on_changed()
        return True

    def discord_linked(self, mem):
        idn = self.store.idents()
        return any(idn[p][0] for p in mem if p in idn)

    def devices_of(self, rk, me, mem):
        idn = self.store.idents(); man = self.store.manual_links()
        out = []
        for p in mem:
            d, u, _ = idn.get(p, ("", "", ""))
            via = []
            if d and sum(1 for q in mem if q != p and idn.get(q, ("", "", ""))[0] == d): via.append("discord")
            if u and sum(1 for q in mem if q != p and idn.get(q, ("", "", ""))[1] == u): via.append("sidecar")
            if any(p in e for e in man): via.append("manual")
            r = self.store.x("SELECT first_seen,last_seen FROM pubs WHERE pub=?", (p,))
            out.append({"id": self.dev_id(p), "this": p == me, "via": via, "first_seen": int((r[0][0] if r else 0) * 1000), "last_seen": int((r[0][1] if r else 0) * 1000)})
        return out

    def row_header(self, r, keys=False):
        x = W.header(r["info"], False, 0, r["duration"], r["result"], r["id"],
                     {"started": r["started"], "ended": r["ended"], "frames": r["frames"], "winner": r["winner"], "reason": r["reason"], "events": r["events"], "size": r["size"],
                      "tick_hz": r["tick_hz"], "active": 1, "event_kinds": [k for k in (r["evs"] or "").split("|") if k]})
        if keys: x["keys"] = r["keys"]
        return x

    @staticmethod
    def history_json(e):
        return [[int(t * 1000), round(v, 2)] for t, v in e["history"][-200:]]

    def rival_json(self, rk, pair, ids, first=None):
        """one pair of players. `first` = the entity that comes first (a player's own page), else the better placed one. ids {match key: id} of the replays that still exist"""
        pos = {e["id"]: i for i, e in enumerate(rk["order"])}
        a, b = sorted(pair, key=lambda k: (k != first, pos[k]))
        bt = rk["pairs"][pair]
        return {"players": [self.player_json(rk["ent"][k], pos[k]) for k in (a, b)], "wins": [sum(1 for x in bt if x[2] == k) for k in (a, b)], "total": len(bt),
                "battles": [{"t": int(t * 1000), "winner": 0 if win == a else 1 if win == b else -1, "id": ids.get(key)} for t, key, win in bt[-24:]]}

    def player_json(self, e, order):
        top = sorted(e["chars"].items(), key=lambda kv: (-kv[1], int(kv[0])))[:3]
        tc = R.top_costume(e)
        return {"id": e["id"], "name": e["name"] or "Anonymous player", "tag": e["tag"], **(e["card"] if e["name"] else {}), "top_costume": ({"char": tc[0], "costume": tc[1]} if tc else None), "rank": e["rank"], "ranked": e["ranked"], "order": order,
                "rating": {"mu": round(e["mu"], 3), "sigma": round(e["sigma"], 3), "score": round(e["score"], 3)},
                "matches": e["matches"], "rated": e["rated"], "wins": e["wins"], "losses": e["losses"], "draws": e["draws"],
                "last": int(e["last"] * 1000), "chars": e["chars"], "top_chars": [int(c) for c, _ in top]}

    def _rank_compute(self):
        st = self.store
        pubmap, regen = ID.resolve(st.all_pubs(), st.idents(), st.manual_links())
        rows, who = st.rating_rows(), lambda p: pubmap.get(p) or ID.entity_id([p])
        ent = R.compute(rows, who, self.cfg["min_rated_matches"])
        pairs = R.rivals(rows, who)
        members = {}
        for p, e in pubmap.items(): members.setdefault(e, []).append(p)
        R.pick_names(ent, members, st.name_rows())
        R.pick_cards(ent, members, st.card_rows())
        self._rank_events(ent, pubmap)
        return {"ent": ent, "order": R.order(ent), "pubmap": pubmap, "regen": regen, "members": members, "pairs": pairs, "rivals": R.rival_order(pairs, ent)}

    def _rank_events(self, ent, pubmap):
        """after a re-rating: every publisher's old rank -> new rank becomes an event (ranknotify.diff); runs in the compute thread"""
        with self.rank_lock:
            st = self.store
            ranks = {p: ent[e]["rank"] for p, e in pubmap.items() if e in ent}
            ev, snap = RN.diff(st.rank_states(), ranks)
            st.rank_apply(ev, snap, time.time())
            if ev:
                for pub, _, _ in ev: self.rank_pending.add(pub)
                self.m["rank_events"] = self.m.get("rank_events", 0) + len(ev)

    def kick_rank(self):
        """re-rate soon even when nobody asks, so rank-change events exist for the next poll"""
        if self.loop is not None: self.loop.call_soon_threadsafe(lambda: asyncio.ensure_future(self.ranking()))

    def auth_pub(self, hd):
        pub, tok = hd.get("x-spectate-publisher", ""), hd.get("x-spectate-token", "")
        try: pub = "%016x" % int(pub, 16); tokb = bytes.fromhex(tok)
        except ValueError: return None
        r = self.pubs.get(pub)
        if r is None or r[2] or len(tokb) != 16 or not hmac.compare_digest(r[0], tokb): return None
        return pub

    async def ranking(self):
        """ratings + identities, recomputed from the stored facts whenever rank_ver changed (new match, identity change, link, deletion)"""
        c = self.rank_cache
        if c and c[0] == self.rank_ver: return c[1]
        ver = self.rank_ver
        r = await asyncio.get_running_loop().run_in_executor(None, self._rank_compute)
        self.rank_cache = (ver, r)
        return r

    def notify(self, obj, debug=None):
        """one JSON message to every /ws/lobby viewer (debug: True / False = only the debug / the normal view; None = both)"""
        if not self.lobbywatch: return
        msg = ws_frame(1, json.dumps(obj, separators=(",", ":")).encode())
        for v in list(self.lobbywatch):
            if debug is None or v["debug"] == debug: self.vwrite(v, msg)

    def on_stored(self, mid):
        """a finished match was stored (or a segment appended): history + players pages update live"""
        try: row = self.store.get_match(mid)
        except Exception: row = None
        dbg = bool(row and row.get("debug"))
        if row: self.notify({"type": "history", "match": self.row_header(row)}, dbg)
        if dbg: return                                   # a test run: no re-rating, nothing changes for the normal site
        self.rank_ver += 1; self.pcache = (0, None); self.kick_rank()
        self.notify({"type": "players"}, False)

    def on_changed(self):
        """identities / deletions changed: everything is re-rated"""
        self.rank_ver += 1; self.pcache = (0, None); self.kick_rank()
        self.notify({"type": "history", "reload": True}); self.notify({"type": "players"})

    async def players(self):
        t = now_m()
        if self.pcache[1] is None or t - self.pcache[0] > 30:
            rows, _ = await asyncio.get_running_loop().run_in_executor(None, lambda: self.store.list_matches(limit=100000))
            self.pcache = (t, W.players_index(rows))
        return self.pcache[1]

    @staticmethod
    def event_arg(v):
        if v and v not in S.HISTORY_EVENTS: raise ValueError
        return v or None

    @staticmethod
    def mode_arg(v):
        if v is None or v == "": return None
        if v in W.SHORT: return W.SHORT[v]
        if v.isdigit(): return int(v)
        for k, n in S.MODES.items():
            if n == v: return k
        raise ValueError

    @staticmethod
    def date(v, end=False):
        if not v: return None
        try: return float(v)
        except ValueError: pass
        import calendar
        t = calendar.timegm(time.strptime(v[:10], "%Y-%m-%d"))
        return t + 86400 if end else t

    async def serve_static(self, w, path, head, hd=None):
        if not self.static:
            await self.reply(w, 404, {"error": "no_static"}); return
        rel = path.lstrip("/") or "index.html"
        fp = os.path.realpath(os.path.join(self.static, rel))
        if not (fp == self.static or fp.startswith(self.static + os.sep)):
            await self.reply(w, 403, {"error": "forbidden"}); return
        if os.path.isdir(fp): fp = os.path.join(fp, "index.html")
        if not os.path.isfile(fp):
            if "." in os.path.basename(rel):
                await self.reply(w, 404, {"error": "not_found"}); return
            fp = os.path.join(self.static, "index.html")       # SPA fallback
            if not os.path.isfile(fp):
                await self.reply(w, 404, {"error": "not_found"}); return
        ct = mimetypes.guess_type(fp)[0] or "application/octet-stream"
        if ct.startswith("text/") or ct in ("application/javascript", "application/json"): ct += "; charset=utf-8"
        # Caching: files Vite names by content (assets/<name>-<hash>.<ext>) never change: a year, immutable. The rest
        # carry a validator, so a stale browser copy gets a 304, not the file again.
        st = os.stat(fp)
        etag = '"%x-%x"' % (st.st_size, int(st.st_mtime))
        hashed = rel.startswith("assets/") and re.search(r"-[A-Za-z0-9_-]{8,}\.[a-z0-9]+$", rel) is not None
        extra = ["Cache-Control: " + ("no-cache" if fp.endswith(".html") else "public, max-age=31536000, immutable" if hashed else "public, max-age=3600"),
                 "ETag: " + etag, "Last-Modified: " + time.strftime("%a, %d %b %Y %H:%M:%S GMT", time.gmtime(st.st_mtime))]
        if fp.endswith(".html"):
            extra.append("Content-Security-Policy: " + PAGE_CSP)
        hd = hd or {}
        inm, ims = hd.get("if-none-match"), hd.get("if-modified-since")
        if (inm and etag in [t.strip() for t in inm.split(",")]) or (not inm and ims == extra[2][len("Last-Modified: "):]):
            await self.reply(w, 304, b"", ct, extra, head=True); return
        data = await asyncio.get_running_loop().run_in_executor(None, lambda: open(fp, "rb").read())
        await self.reply(w, 200, data, ct, extra, head=head)

    # ------------------------------------------------------------ websockets
    async def websocket(self, reader, writer, path, q, hd, ip):
        if path not in ("/ws/live", "/ws/lobby") and not path.startswith("/ws/replay/") and not path.startswith("/ws/live/"):
            await self.reply(writer, 404, {"error": "not_found"}); return
        if len(self.viewers) >= self.cfg["max_viewers"] or self.ip_viewers.get(ip, 0) >= self.cfg["max_viewers_per_ip"]:
            await self.reply(writer, 503, {"error": "too_many_viewers"}); return
        k = hd.get("sec-websocket-key")
        if not k:
            await self.reply(writer, 400, {"error": "ws"}); return
        acc = base64.b64encode(hashlib.sha1((k + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n" % acc).encode())
        await writer.drain()
        v = Viewer(w=writer, ip=ip, debug=q.get("debug") == "1")
        if self.cfg["viewer_sndbuf"]:
            import socket as _s
            so = writer.get_extra_info("socket")
            if so is not None: so.setsockopt(_s.SOL_SOCKET, _s.SO_SNDBUF, self.cfg["viewer_sndbuf"])
        self.viewers[id(v)] = v
        self.ip_viewers[ip] = self.ip_viewers.get(ip, 0) + 1
        self.m["ws_total"] += 1
        try:
            if path == "/ws/live":
                await self.ws_live(reader, writer, v, q)
            elif path == "/ws/lobby":
                await self.ws_compat(reader, writer, v, None)
            elif path.startswith("/ws/live/"):
                await self.ws_compat(reader, writer, v, unquote(path.rsplit("/", 1)[1]))
            else:
                await self.ws_replay(reader, writer, v, path.rsplit("/", 1)[1], q)
        except (ConnectionError, asyncio.IncompleteReadError, ValueError):
            pass
        except Exception:
            log.exception("ws error")
        finally:
            self.drop_viewer(v)
            self.viewers.pop(id(v), None)
            self.ip_viewers[ip] = self.ip_viewers.get(ip, 1) - 1
            if self.ip_viewers[ip] <= 0: self.ip_viewers.pop(ip, None)
            try: writer.close()
            except Exception: pass

    @staticmethod
    def jmsg(d):
        return ws_frame(1, json.dumps(d, separators=(",", ":")).encode())

    def subscribe(self, v, key):
        lm = self.live.get(key)
        for o in self.live.values(): o.viewers.discard(v)
        if lm is None:
            self.vwrite(v, self.jmsg({"t": "error", "error": "no_such_match", "match": key})); return
        self.vwrite(v, self.jmsg({"t": "sub", "match": key, "delay_ms": self.cfg["delay_ms"]}))
        recs = lm.catchup()
        self.vwrite(v, b"".join(ws_frame(2, r) for r in recs), len(recs))
        lm.viewers.add(v); lm.watched = True

    async def ws_compat(self, reader, writer, v, key):
        """web app shapes: /ws/lobby ({type:'lobby'}) and /ws/live/<id> ({type:'info'} + tick json + {type:'end'})"""
        if key is None:
            self.vwrite(v, self.jmsg({"type": "lobby", "matches": self.live_headers(v["debug"])}))
            self.lobbywatch.add(v)
        else:
            lm = self.live.get(key)
            if lm is None:
                writer.write(ws_frame(8, struct.pack(">H", 4404) + b"no such live match")); await writer.drain(); return
            self.vwrite(v, self.jmsg(self.live_info(lm, 1)))
            msgs = lm.compat_catchup()
            self.vwrite(v, b"".join(ws_frame(1, t.encode()) for t in msgs), len(msgs))
            lm.cviewers.add(v); lm.watched = True
            self.vwrite(v, self.jmsg({"type": "viewers", "n": len(lm.viewers) + len(lm.cviewers)}))
        while True:
            op, p = await asyncio.wait_for(ws_read(reader), 90)
            if op == 8: return
            if op == 9: writer.write(ws_frame(10, p))

    async def ws_live(self, reader, writer, v, q):
        self.vwrite(v, self.jmsg({"t": "list", "matches": self.listing(v["debug"])}))
        self.listwatch.add(v)
        if q.get("match"): self.subscribe(v, q["match"])
        while True:
            op, p = await asyncio.wait_for(ws_read(reader), 90)
            if op == 8: return
            if op == 9: writer.write(ws_frame(10, p)); continue
            if op != 1: continue
            try: msg = json.loads(p)
            except ValueError: continue
            o = msg.get("op")
            if o == "list": self.vwrite(v, self.jmsg({"t": "list", "matches": self.listing(v["debug"])}))
            elif o == "watch": 
                (self.listwatch.add if msg.get("on", True) else self.listwatch.discard)(v)
            elif o == "sub": self.subscribe(v, str(msg.get("match", "")))
            elif o == "unsub":
                for lm in self.live.values(): lm.viewers.discard(v)

    async def ws_replay(self, reader, writer, v, ids, q):
        loop = asyncio.get_running_loop()
        try: mid = int(ids)
        except ValueError: return
        row = await loop.run_in_executor(None, self.store.get_match, mid)
        blob = await loop.run_in_executor(None, self.store.get_data, mid) if row else None
        if not blob:
            writer.write(self.jmsg({"t": "error", "error": "not_found"})); return
        recs = await loop.run_in_executor(None, unpack_records, blob)
        hz = row["tick_hz"]
        fr = [S.rec_tick(r) for r in recs]
        st = {"speed": max(0.1, min(32.0, float(q.get("speed", 1)))), "pause": False, "seek": None, "ev": asyncio.Event()}
        writer.write(self.jmsg({"t": "replay", "id": mid, "frames": row["frames"], "tick_hz": hz, "keys": row["keys"], "last_tick": max(f for f in fr if f is not None)}))

        async def ctl():
            while True:
                op, p = await ws_read(reader)
                if op == 8: raise ConnectionError
                if op == 9: writer.write(ws_frame(10, p)); continue
                if op != 1: continue
                try: m = json.loads(p)
                except ValueError: continue
                o = m.get("op")
                if o == "speed": st["speed"] = max(0.1, min(32.0, float(m.get("x", 1))))
                elif o == "pause": st["pause"] = True
                elif o == "play": st["pause"] = False
                elif o == "seek": st["seek"] = int(m.get("frame", 0))
                st["ev"].set()
        ct = asyncio.ensure_future(ctl())

        def goto(target):
            """index to start from for `target` frame: last key record at/before it; catch-up sends key..target"""
            ki = 1
            for i, r in enumerate(recs):
                if r[0] == S.R_KEY and fr[i] <= target: ki = i
            j = ki
            while j < len(recs) and (fr[j] is None or fr[j] <= target): j += 1
            return ki, j
        try:
            writer.write(ws_frame(2, recs[0]))
            i, t0, f0 = 1, None, None
            target = int(q.get("seek", 0))
            if target > 0:
                ki, i = goto(target)
                writer.write(self.jmsg({"t": "seek", "frame": target}))
                writer.write(b"".join(ws_frame(2, r) for r in recs[ki:i]))
            while i < len(recs):
                if ct.done(): ct.result(); return
                if st["seek"] is not None:
                    target, st["seek"] = st["seek"], None
                    ki, i = goto(target)
                    writer.write(self.jmsg({"t": "seek", "frame": target}))
                    writer.write(b"".join(ws_frame(2, r) for r in recs[ki:i]))
                    t0 = None
                    continue
                if st["pause"]:
                    st["ev"].clear(); await st["ev"].wait(); t0 = None; continue
                f = fr[i]
                if f is not None:
                    if t0 is None: t0, f0, sp0 = now_m(), f, st["speed"]
                    wait = t0 + (f - f0) / (hz * sp0) - now_m()
                    if wait > 0.001:
                        st["ev"].clear()
                        try:
                            await asyncio.wait_for(st["ev"].wait(), wait)
                            if st["speed"] != sp0 or st["pause"]:
                                t0 = None
                            continue
                        except asyncio.TimeoutError:
                            pass
                writer.write(ws_frame(2, recs[i])); i += 1
                if writer.transport.get_write_buffer_size() > 65536: await writer.drain()
            writer.write(ws_frame(8, struct.pack(">H", 1000) + b"end"))
            await writer.drain()
        finally:
            ct.cancel()

    # ------------------------------------------------------------ run
    async def run(self):
        c = self.cfg
        self.pubs = {k: [v[0], v[1], v[2], None, 0, 0] for k, v in self.store.load_pubs().items()}
        loop = asyncio.get_running_loop()
        self.loop = loop
        srv = self

        class UDP(asyncio.DatagramProtocol):
            def connection_made(self, tr): srv.transport = tr

            def datagram_received(self, data, addr):
                try: srv.ingest(data, addr)
                except Exception: log.exception("ingest error")
        await loop.create_datagram_endpoint(UDP, local_addr=(c["udp_host"], c["udp_port"]))
        http = await asyncio.start_server(self.http, c["http_host"], c["http_port"], limit=32768, backlog=1024)
        log.info("listening http %s:%d udp %s:%d db %s static %s", c["http_host"], c["http_port"], c["udp_host"], c["udp_port"], c["db_path"], self.static or "-")
        stop = asyncio.Event()
        for sg in (signal.SIGINT, signal.SIGTERM): loop.add_signal_handler(sg, stop.set)
        self.restore_suspended()
        tl = asyncio.ensure_future(self.tick_loop()); jl = asyncio.ensure_future(self.jobs_loop()) if self.jobs is not None else None
        await stop.wait()
        log.info("shutting down: suspending %d live matches", len(self.live))
        tl.cancel()
        if jl: jl.cancel()
        for lm in list(self.live.values()): self.suspend(lm)
        http.close()
        await asyncio.sleep(0.3)
        self.store.x("PRAGMA wal_checkpoint(TRUNCATE)")


def load_cfg(path):
    cfg = dict(DEFAULTS)
    if path:
        with open(os.path.expanduser(path)) as f: cfg.update({k: v for k, v in json.load(f).items() if not k.startswith("_")})
    return cfg


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", nargs="?", default="serve", choices=["serve", "tokens", "revoke", "unrevoke", "purge", "stats", "rekey", "who", "merge"])
    ap.add_argument("arg", nargs="*")
    ap.add_argument("--config", default=os.environ.get("SPECTATE_CONFIG", "~/.config/dissidia-spectate/config.json"))
    a = ap.parse_args()
    a.args = a.arg; a.arg = a.arg[0] if a.arg else None
    cfg = load_cfg(a.config if os.path.exists(os.path.expanduser(a.config)) else None)
    logging.basicConfig(level=cfg["log_level"], format="%(asctime)s %(levelname)s %(message)s", stream=sys.stderr)
    if a.cmd == "serve":
        os.makedirs(os.path.dirname(os.path.expanduser(cfg["db_path"])), exist_ok=True)
        asyncio.run(Server(cfg).run()); return
    st = Store(os.path.expanduser(cfg["db_path"]))
    if a.cmd == "tokens":
        for r in st.x("SELECT * FROM pubs ORDER BY last_seen DESC"):
            print(r["pub"], time.strftime("%F %T", time.localtime(r["last_seen"])), "REVOKED" if r["revoked"] else "", r["note"] or "")
    elif a.cmd in ("revoke", "unrevoke"):
        t = a.arg or sys.exit("publisher id (16 hex) required")
        th = "%016x" % int(t, 16)
        st.set_revoked(th, a.cmd == "revoke"); print(a.cmd + "d", th, "(running server picks it up within 15 s)")
    elif a.cmd == "rekey":
        th = "%016x" % int(a.arg or sys.exit("publisher id (16 hex) required"), 16)
        import secrets as _s
        tok = _s.token_bytes(16); alpha = Server.ALPHA
        code = "-".join("".join(_s.choice(alpha) for _ in range(4)) for _ in range(5))
        st.rekey(th, tok, code)
        print("new token (give to the player over a private channel; the old one is dead):", tok.hex()); print("new recovery code:", code)
        print("(a running server picks up the new token after a restart; or use the recovery flow instead)")
    elif a.cmd == "merge":
        try: ids = [int(x) for x in a.args]
        except ValueError: sys.exit("usage: merge <id> <id> ...  (stored match ids)")
        if len(ids) < 2: sys.exit("usage: merge <id> <id> ...  (at least two stored match ids of the same key)")
        try: tgt, n = st.merge_matches(ids)
        except ValueError as e: sys.exit("merge refused: %s" % e)
        print("merged %d matches into %d (ticks in order, final RESULT kept); %s deleted" % (n, tgt, " ".join(map(str, ids[1:]))))
    elif a.cmd == "who":
        for r in st.x("SELECT pub, slot FROM match_pubs WHERE match_id=?", (int(a.arg),)): print(r["pub"], "slot", r["slot"])
    elif a.cmd == "purge":
        print("deleted", st.purge(cfg["keep_days"], cfg["max_matches"], cfg["max_db_mb"] * 1048576))
    else:
        print(st.stats())


if __name__ == "__main__":
    main()
