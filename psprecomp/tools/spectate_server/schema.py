"""Spectator wire schema: ONE module for everything protocol-specific.

Implements docs/SPECTATOR_PROTOCOL.md v1 plus PROTOCOL_V2.md (datagram version 2: token never on UDP; link budget) (game -> server; section numbers below refer to it) and defines the server -> viewer stream
records. When the protocol changes, adapt this file (parse/encode, decode_ticks, fighter state) and nothing else.

Ambiguities of the spec that this decoder resolves (confirm with the client agent):
  * delta tick, fighter fmask bit3 clear: mtime += 8 if bit2 (script+motion) is also clear, else mtime is left unchanged.
  * full record, fighter absent from active_mask: its previous state is carried forward (never seen: all zero with flag bit7 tagged_out).
  * v1.1 additions (optional, see SPECTATOR_PROTOCOL_ADDENDUM in the server README): ACK trailing budget fields, HEARTBEAT rtt_ms in the
    old reserved u16, datagram `flags` bits 4-7 = (decimate in use - 1): tick i of a datagram is first_tick + i * decimate.
  * hp / brv are held as u16 / i16 (clamped); positions are the raw i16 (1/32 u).
Internal fighter state (13 fields): x y z yaw script motion mtime hp brv ex assist flags target.

Stream records (server -> viewers, one WS binary message each, and what is stored): u8 kind + body
  0 INFO   json: {match, mode, mode_name, stage, tick_hz:30, rules[8], teams, players[{pid,rank,team,name,flags}],
                  fighters[{fid,team,owner,char,costume,role,hp_max,brv_base,party_pos,char_name}], started}
  1 KEY    u32 tick, u8 tflags (bit0 paused), N x FIGHTER(22 B: i16 x,y,z u8 yaw u16 script,motion,mtime,hp i16 brv u8 ex,assist u16 flags u8 target)
  2 DELTA  u32 tick, u8 tflags, N x (u16 mask of changed fields, changed values in field order)   (vs the previous KEY/DELTA)
  3 EVENT  u32 tick, u8 type, u8 a, u8 b, i32 value, u8 n, n extra bytes     (types as in spec 5)
  4 END    json: {end_kind, winner_team, end_tick, fighters[{fid,hp_left,brv_left,ko_count,hp_dmg,brv_dmg,max_combo}],
                  players[{pid,placement,score}], incomplete?}
"""
import hashlib, hmac, json, struct
import unicodedata

MAGIC = b"DSPC"
VER = 2          # protocol v2: HELLO carries no token (registered over HTTPS), see PROTOCOL_V2.md
T_HELLO, T_HEADER, T_TICKS, T_HB, T_RESULT, T_BYE, T_ENTS = 1, 2, 3, 4, 5, 6, 7
T_WELCOME, T_ACK, T_ERROR = 0x81, 0x82, 0x83
R_INFO, R_KEY, R_DELTA, R_EVENT, R_END, R_ENT = 0, 1, 2, 3, 4, 5
DG = struct.Struct("<4sBBHQQIH")           # magic ver type flags publisher_id match_id seq len  (30 bytes)
FIGHTER = struct.Struct("<hhhBHHHHhBBHB")
NFIELDS = 13
FIELD_FMT = list("hhhBHHHHhBBHB")
FIELD_NAMES = ["x", "y", "z", "yaw", "script", "motion", "mtime", "hp", "brv", "ex", "assist", "flags", "target"]
ZERO_FIGHTER = (0, 0, 0, 0, 0, 0xFFFF, 0, 0, 0, 0, 255, 0x80, 255)
MODES = {0: "unknown", 1: "1v1", 2: "group", 3: "tag2v2", 4: "tag3v3", 5: "ffa", 6: "pve", 7: "assist", 8: "party5v5", 9: "other"}
EVENT_NAMES = {1: "brv_break", 2: "brv_hit", 3: "hp_hit", 4: "ko", 5: "ex_mode_start", 6: "ex_mode_end", 7: "exb_start", 8: "exb_end",
               9: "summon", 10: "assist_call", 11: "tag_in", 12: "tag_out", 13: "wall_rush", 14: "chase", 15: "ex_core_pickup",
               16: "stage_trap", 17: "player_left", 18: "pause", 19: "low_hp", 20: "lock_on", 21: "match_start", 22: "match_end", 23: "hp_move", 24: "se", 25: "voice", 26: "bgm", 27: "brv_move", 28: "chase_end", 29: "banter", 30: "banter_text", 31: "banter_anim"}
HISTORY_EVENTS = ("exb_start", "ex_mode_start", "assist_call", "summon", "chase", "tag_in", "brv_break")   # what the match history can be filtered by
TICK_HZ = 30
KEY_EVERY = 60
MAX_FIGHTERS = 16
MAX_DATAGRAM = 1200
NAME_MAX = 24
EV_DELTA_MTIME = 8
CARD_KEYS = ("icon", "play_s", "msg")   # a player's friend card, as keys of an info player


class Bad(Exception):
    pass


def _need(c, why):
    if not c:
        raise Bad(why)


# ---------------------------------------------------------------- primitives
def varint(n):
    out = bytearray()
    while True:
        b = n & 0x7F; n >>= 7
        if n: out.append(b | 0x80)
        else:
            out.append(b); return bytes(out)


def zz(n):
    return varint((n << 1) ^ (n >> 63) if n < 0 else n << 1)


class Rd:
    """bounds-checked little-endian reader"""
    def __init__(self, b, o=0):
        self.b, self.o = b, o

    def need(self, n):
        if self.o + n > len(self.b): raise Bad("short")

    def u8(self): self.need(1); v = self.b[self.o]; self.o += 1; return v
    def u16(self): self.need(2); v = struct.unpack_from("<H", self.b, self.o)[0]; self.o += 2; return v
    def u32(self): self.need(4); v = struct.unpack_from("<I", self.b, self.o)[0]; self.o += 4; return v
    def u64(self): self.need(8); v = struct.unpack_from("<Q", self.b, self.o)[0]; self.o += 8; return v
    def raw(self, n): self.need(n); v = self.b[self.o:self.o + n]; self.o += n; return v

    def var(self):
        v, sh = 0, 0
        while True:
            b = self.u8(); v |= (b & 0x7F) << sh; sh += 7
            if not b & 0x80: return v
            if sh > 63: raise Bad("varint")

    def zz(self):
        v = self.var(); return (v >> 1) ^ -(v & 1)

    def s(self, maxlen=255):
        n = self.u8(); _need(n <= maxlen, "str")
        return self.raw(n).decode("utf-8", "replace")


BLANK_CHARS = "\u115f\u1160\u3164\uffa0\u2800"    # printable by category, but they show as nothing (empty-looking names)


def clean_name(s, maxb=NAME_MAX):
    """player-typed text (names, friend-card message): printable characters only (no controls, newlines or bidi overrides), at most 2 stacked marks.
    The result is still plain text that may contain < > & quotes: whatever shows it must insert it as text, never as markup."""
    out, marks = [], 0
    for c in s:
        if not c.isprintable() or c in BLANK_CHARS: continue
        if unicodedata.category(c) in ("Mn", "Me"):
            marks += 1
            if marks > 2 or not out: continue
        else:
            marks = 0
        out.append(c)
    s = "".join(out)
    return s.encode("utf-8")[:maxb].decode("utf-8", "ignore").strip()


def tag(token, data):
    return hmac.new(token, data, hashlib.sha256).digest()[:8]


# ---------------------------------------------------------------- datagram
def parse_datagram(b):
    """-> dict(type, flags, pid, match_id, seq, payload, tag, signed) ; raises Bad. Tag NOT verified here."""
    _need(DG.size + 8 <= len(b) <= MAX_DATAGRAM, "size")
    magic, ver, typ, flags, pid, mid, seq, ln = DG.unpack_from(b, 0)
    _need(magic == MAGIC, "magic")
    _need(ver == VER, "ver")
    _need(DG.size + ln + 8 == len(b), "len")
    return {"type": typ, "flags": flags, "pid": pid, "match_id": mid, "seq": seq, "payload": b[DG.size:DG.size + ln],
            "tag": b[DG.size + ln:], "signed": b[:DG.size + ln]}


def make_datagram(token, typ, pid, match_id, seq, payload, flags=0):
    d = DG.pack(MAGIC, VER, typ, flags, pid, match_id, seq, len(payload)) + payload
    return d + tag(token, d)


def parse_hello(p):
    r = Rd(p)
    pmin, pmax = r.u8(), r.u8()
    plat, flags = r.u8(), r.u8()
    ver = r.s(); name = clean_name(r.s()); mac = r.raw(8)
    return {"pmin": pmin, "pmax": pmax, "platform": plat, "flags": flags, "version": ver[:32], "name": name, "mac_hash": mac}


def parse_header(p):
    r = Rd(p)
    _need(r.u8() == 1, "header_version")
    mode, n, teams, stage = r.u8(), r.u8(), r.u8(), r.u16()
    _need(1 <= n <= MAX_FIGHTERS and 2 <= teams <= 8, "header counts")
    rules = list(r.raw(8))
    room_hash, roster_hash, ordinal, start = r.u64(), r.u64(), r.u32(), r.u32()
    players = []
    for _ in range(r.u8()):
        pid = r.u8(); rank = r.u8(); mac = r.raw(8); fl = r.u8(); team = r.u8(); name = clean_name(r.s())
        players.append({"pid": pid, "rank": rank, "mac_hash": mac.hex(), "flags": fl, "team": team, "name": name})
    _need(len(players) <= MAX_FIGHTERS, "players")
    fighters = []
    for _ in range(n):
        f = {"fid": r.u8(), "team": r.u8(), "owner": r.u8(), "char": r.u8(), "costume": r.u8(), "role": r.u8(),
             "hp_max": r.u16(), "brv_base": r.u16(), "party_pos": r.u8(), "char_name": clean_name(r.s(), 32)}
        fighters.append(f)
    _need([f["fid"] for f in fighters] == list(range(n)), "fids")
    rev = r.u8() if r.o < len(p) else 0          # header_rev (0 = an older client that does not send it)
    if r.o + 7 <= len(p):                        # the sender's friend card: u16 icon (user_iconNNN), u32 play time in seconds, str message (not sent by older clients)
        icon, play_s, msg = r.u16(), r.u32(), clean_name(r.s(), 200)
        card = {}
        if 0 < icon <= 999: card["icon"] = icon
        if play_s: card["play_s"] = play_s
        if msg: card["msg"] = msg
        for pl in players:
            if pl["flags"] & 1: pl.update(card)
    details = parse_details(p, r, fighters) if r.o < len(p) else None
    return {"mode": mode if mode in MODES else 9, "stage": stage, "teams": teams, "rules": rules, "room_hash": room_hash,
            "roster_hash": roster_hash, "ordinal": ordinal, "start_unix": start, "players": players, "fighters": fighters, "rev": rev,
            **({"details": details} if details else {})}


JUDGEMENT = {0: "none", 1: "cosmos", 2: "chaos", 3: "double", 4: "random"}


def parse_details(p, r, fighters):
    """Match details after the friend card (spectate.cpp put_details): u8 count, then {u8 type, u16 len, bytes}. Type 1 = rules (judgement, the
    rule header bytes, the 21 rule scalers of referee.md), type 2 = one fighter's build (level, set, equipment, accessories, assist, summonstone,
    ATK / DEF / HP / BRV): put on that fighter as "build". Unknown types are skipped; a short or broken entry ends the walk. Returns the rules dict."""
    out = {}
    try:
        for _ in range(r.u8()):
            typ, ln = r.u8(), r.u16(); body = r.raw(ln); q = Rd(body)
            if typ == 1:
                j = q.u8(); hdr = list(q.raw(4)); n = q.u8()
                out = {"judgement": j, "judgement_name": JUDGEMENT.get(j, "?"), "rule_header": hdr,
                       "scalers": [struct.unpack_from("<h", q.raw(2))[0] for _ in range(n)]}
            elif typ == 2:
                fid = q.u8(); b = {"level": q.u8(), "set": q.u8(), "equip": [q.u16() for _ in range(4)]}
                b["acc"] = [q.u16() for _ in range(q.u8())]
                b["assist"], b["assist_costume"], b["stone"] = q.u8(), q.u8(), q.u16()
                b["atk"], b["def"], b["hp"], b["brv"] = q.u16(), q.u16(), q.u32(), q.u16()
                if q.o < len(body):   # the job (group / tag battles; 0..15, 255 none) and the team's advanced jobs (sent since the job field was added)
                    j = q.u8(); adv = [q.u8() for _ in range(min(q.u8(), 3))]
                    if j < 16: b["job"] = j
                    if adv: b["adv_jobs"] = [a for a in adv if a < 16]
                if fid < len(fighters): fighters[fid]["build"] = b
    except (Bad, ValueError, struct.error, IndexError):
        pass
    return out


def parse_hb(p):
    r = Rd(p); d = {"tick": r.u32(), "state": r.u8(), "active": r.u8()}
    d["rtt_ms"] = r.u16() if r.o + 2 <= len(p) else 0        # v1 addition: was `reserved`; client-measured RTT in ms, 0 = unknown
    return d


def parse_bye(p):
    return {"reason": Rd(p).u8()}


def parse_result(p):
    r = Rd(p)
    _need(r.u8() == 1, "result_version")
    d = {"end_kind": r.u8(), "winner_team": r.u8(), "end_tick": r.u32(), "fighters": [], "players": []}
    for _ in range(r.u8()):
        fid = r.u8(); hp = r.u16(); brv = struct.unpack("<h", r.raw(2))[0]; ko = r.u16(); hd = r.u32(); bd = r.u32(); mc = r.u16(); r.u16()
        d["fighters"].append({"fid": fid, "hp_left": hp, "brv_left": brv, "ko_count": ko, "hp_dmg": hd, "brv_dmg": bd, "max_combo": mc})
    for _ in range(r.u8()):
        d["players"].append({"pid": r.u8(), "placement": r.u8(), "score": r.u32()})
    # optional trailer (SPECTATOR_PROTOCOL.md 6): u8 ext_count, each u8 type, u16 len, bytes; unknown types are skipped, a damaged trailer is ignored (the fixed part stays valid)
    try:
        for _ in range(r.u8() if r.o < len(r.b) else 0):
            t, ln = r.u8(), r.u16(); e = Rd(r.raw(ln))
            if t == 1:      # per fighter flags: bit0 started / entered the fight, bit1 a tag-in came in for it
                for i, f in enumerate(d["fighters"]):
                    if e.o < len(e.b): fl = e.u8(); f["started"] = bool(fl & 1); f["tagged_in"] = bool(fl & 2)
            elif t == 2:    # planned partners that never entered: (fid of the fighter they stood behind, char id)
                d["planned"] = []
                for _ in range(e.u8()): d["planned"].append({"fid": e.u8(), "char_id": e.u8()})
    except Bad:
        pass
    return d


def decode_ticks(p, n, base, step=1):
    """TICKS payload -> (flags, event_base_seq, [events], [(tick, [state]*n)]). base = previous states (n tuples) or None."""
    r = Rd(p)
    first, k, flags, ebase, ecount = r.u32(), r.u8(), r.u8(), r.u16(), r.u8()
    _need(1 <= k <= 4 and ecount <= 32, "ticks")
    prev = list(base) if base else [ZERO_FIGHTER] * n
    if len(prev) < n: prev += [ZERO_FIGHTER] * (n - len(prev))      # fighters that joined with a newer header: out until a tick says otherwise
    out = []
    for i in range(k):
        if i == 0:
            mask = r.var()
            _need(mask < (1 << n), "mask")
            st = list(prev)
            for f in range(n):
                if mask >> f & 1:
                    x, y, z = struct.unpack("<hhh", r.raw(6))
                    yaw, script, motion, mtime = r.u8(), r.u16(), r.u16(), r.u16()
                    hp = min(65535, r.var()); brv = max(-32768, min(32767, r.zz()))
                    ex, asg, fl, tg = r.u8(), r.u8(), r.u16(), r.u8()
                    st[f] = (x, y, z, yaw, script, motion, mtime, hp, brv, ex, asg, fl, tg)
        else:
            mask = r.var()
            _need(mask < (1 << n), "mask")
            st = list(prev)
            for f in range(n):
                if not mask >> f & 1: continue
                fm = r.u8()
                x, y, z, yaw, script, motion, mtime, hp, brv, ex, asg, fl, tg = st[f]
                if fm & 1: x, y, z = (_w16(x + r.zz()), _w16(y + r.zz()), _w16(z + r.zz()))
                if fm & 2: yaw = (yaw + r.zz()) & 255
                if fm & 4: script, motion = r.u16(), r.u16()
                if fm & 8: mtime = r.u16()
                elif not fm & 4: mtime = min(65535, mtime + EV_DELTA_MTIME)
                if fm & 16: hp = max(0, min(65535, hp + r.zz()))
                if fm & 32: brv = max(-32768, min(32767, brv + r.zz()))
                if fm & 64: ex, asg = r.u8(), r.u8()
                if fm & 128: fl, tg = r.u16(), r.u8()
                st[f] = (x, y, z, yaw, script, motion, mtime, hp, brv, ex, asg, fl, tg)
        out.append((first + i * step, st)); prev = st
    events = []
    for i in range(ecount):
        seq, tick, ty, a, b, val, nx = r.u16(), r.var(), r.u8(), r.u8(), r.u8(), r.zz(), r.u8()
        _need(nx <= 32, "extra")
        events.append({"seq": seq, "tick": tick, "type": ty, "a": a, "b": b, "value": val, "extra": r.raw(nx)})
    _need(r.o == len(p), "trail")
    return flags, ebase, events, out


def _w16(v):
    return (v + 32768) % 65536 - 32768


# ---------------------------------------------------------------- publisher-side encoders (fake publisher, tests)
def enc_str(s):
    b = s.encode("utf-8")[:255]; return bytes([len(b)]) + b


def enc_hello(name="", mac=b"\0" * 8, version="v0.0-test", platform=0, flags=0):
    p = struct.pack("<BB", 2, 2) + struct.pack("<BB", platform, flags) + enc_str(version) + enc_str(name) + mac
    return p + b"\0" * max(0, 64 - DG.size - 8 - len(p))


def enc_header(h):
    p = struct.pack("<BBBBH", 1, h["mode"], len(h["fighters"]), h["teams"], h["stage"]) + bytes(h["rules"])
    p += struct.pack("<QQII", h["room_hash"], h["roster_hash"], h["ordinal"], h["start_unix"]) + bytes([len(h["players"])])
    for pl in h["players"]:
        p += struct.pack("<BB", pl["pid"], pl["rank"]) + bytes.fromhex(pl["mac_hash"]) + struct.pack("<BB", pl["flags"], pl["team"]) + enc_str(pl["name"])
    for f in h["fighters"]:
        p += struct.pack("<BBBBBBHHB", f["fid"], f["team"], f["owner"], f["char"], f["costume"], f["role"], f["hp_max"], f["brv_base"], f["party_pos"]) + enc_str(f.get("char_name", ""))
    if h.get("rev") is not None: p += bytes([h["rev"] & 0xFF])
    if h.get("card"): p += struct.pack("<HI", h["card"].get("icon", 0), h["card"].get("play_s", 0)) + enc_str(h["card"].get("msg", ""))
    if h.get("card") and (h.get("details") or any("build" in f for f in h["fighters"])):   # match details (parse_details), after the card
        ents = []
        if h.get("details"):
            d = h["details"]; ents.append(bytes([1]) + bytes([d["judgement"]]) + bytes(d["rule_header"]) + bytes([len(d["scalers"])]) + struct.pack("<%dh" % len(d["scalers"]), *d["scalers"]))
        for f in h["fighters"]:
            b = f.get("build")
            if b: ents.append(bytes([2, f["fid"], b["level"], b["set"]]) + struct.pack("<4H", *b["equip"]) + bytes([len(b["acc"])]) + struct.pack("<%dH" % len(b["acc"]), *b["acc"])
                              + struct.pack("<BBHHHIH", b["assist"], b["assist_costume"], b["stone"], b["atk"], b["def"], b["hp"], b["brv"])
                              + (bytes([b.get("job", 255), len(b.get("adv_jobs", []))] + b.get("adv_jobs", [])) if "job" in b or "adv_jobs" in b else b""))
        p += bytes([len(ents)]) + b"".join(e[:1] + struct.pack("<H", len(e) - 1) + e[1:] for e in ents)
    return p


def _zzd(v): return zz(v)


def enc_ticks(first_tick, states_list, present=None, flags=1, events=(), ebase=0):
    """states_list: 1..4 lists of N state tuples; first is sent full (all fighters in `present`, default all), others as deltas."""
    n = len(states_list[0])
    p = struct.pack("<IBBHB", first_tick, len(states_list), flags, ebase, len(events))
    mask = present if present is not None else (1 << n) - 1
    p += varint(mask)
    for f in range(n):
        if mask >> f & 1:
            x, y, z, yaw, script, motion, mtime, hp, brv, ex, asg, fl, tg = states_list[0][f]
            p += struct.pack("<hhhBHHH", x, y, z, yaw, script, motion, mtime) + varint(hp) + zz(brv) + struct.pack("<BBHB", ex, asg, fl, tg)
    prev = states_list[0]
    for st in states_list[1:]:
        ch, body = 0, b""
        for f in range(n):
            a, b = prev[f], st[f]
            if a == b: continue
            ch |= 1 << f
            fm, fb = 0, b""
            if a[:3] != b[:3]:
                fm |= 1; fb += b"".join(zz(_w16(b[i] - a[i])) for i in range(3))
            if a[3] != b[3]:
                d = (b[3] - a[3] + 128) % 256 - 128; fm |= 2; fb += zz(d)
            if a[4:6] != b[4:6]:
                fm |= 4; fb += struct.pack("<HH", b[4], b[5])
            if b[6] != a[6] and not (b[6] == min(65535, a[6] + EV_DELTA_MTIME) and not fm & 4):
                fm |= 8; fb += struct.pack("<H", b[6])
            if a[7] != b[7]: fm |= 16; fb += zz(b[7] - a[7])
            if a[8] != b[8]: fm |= 32; fb += zz(b[8] - a[8])
            if a[9:11] != b[9:11]: fm |= 64; fb += struct.pack("<BB", b[9], b[10])
            if a[11:13] != b[11:13]: fm |= 128; fb += struct.pack("<HB", b[11], b[12])
            body += bytes([fm]) + fb
        p += varint(ch) + body
        prev = st
    for e in events:
        p += struct.pack("<H", e["seq"]) + varint(e["tick"]) + bytes([e["type"], e["a"], e["b"]]) + zz(e["value"]) + bytes([len(e.get("extra", b""))]) + e.get("extra", b"")
    return p


def enc_hb(tick, state, active=0, rtt_ms=0): return struct.pack("<IBBH", tick, state, active, min(65535, rtt_ms))
def enc_bye(reason): return bytes([reason])


def enc_result(d):
    p = struct.pack("<BBBIB", 1, d["end_kind"], d["winner_team"], d["end_tick"], len(d["fighters"]))
    for f in d["fighters"]:
        p += struct.pack("<BHhHIIHH", f["fid"], f["hp_left"], f["brv_left"], f["ko_count"], f["hp_dmg"], f["brv_dmg"], f["max_combo"], 0)
    p += bytes([len(d["players"])])
    for pl in d["players"]:
        p += struct.pack("<BBI", pl["pid"], pl["placement"], pl["score"])
    exts = []
    if any("started" in f for f in d["fighters"]):
        exts.append(bytes([1]) + struct.pack("<H", len(d["fighters"])) + bytes((1 if f.get("started", True) else 0) | (2 if f.get("tagged_in") else 0) for f in d["fighters"]))
    if d.get("planned"):
        body = bytes([len(d["planned"])]) + b"".join(bytes([q["fid"], q["char_id"]]) for q in d["planned"])
        exts.append(bytes([2]) + struct.pack("<H", len(body)) + body)
    if exts: p += bytes([len(exts)]) + b"".join(exts)
    return p


# ---------------------------------------------------------------- server -> publisher
def enc_welcome(token, pid, seq, kmax=4, decimate=1, server_unix=0, motd="", flags=0):
    return make_datagram(token, T_WELCOME, pid, 0, seq, struct.pack("<BBHBI", 1, flags, kmax, decimate, server_unix) + enc_str(motd))


def enc_ack(token, pid, match_id, seq, have_header, active, want_key, result_ok, last_tick, acked_ev, kmax, decimate,
            budget_bps=0, bflags=0, quality=100, echo_seq=0, rflags=0, viewers=0):
    """v1 base fields + OPTIONAL trailing link-budget fields (readers of plain v1 ignore them): u32 budget_bps (0 = no limit),
    u8 bflags (bit0 degraded (event-only: send no ticks, only events/heartbeats; the `decimate` field is authoritative for the tick rate)), u8 quality 0..100, u32 echo_seq (publisher datagram seq this ACK answers), u8 rflags (bit0 = rank-change notifications are waiting: poll GET /api/my/rank; parse only if the payload is >= 24 bytes), u16 viewers (people watching this match live right now; parse only if the payload is >= 26 bytes)"""
    return make_datagram(token, T_ACK, pid, match_id, seq, struct.pack("<BBBBIHHBIBBIBH", have_header, active, want_key, result_ok, last_tick, acked_ev,
                                                                        kmax, decimate, budget_bps, bflags, quality, echo_seq, rflags, min(viewers, 0xFFFF)))


def enc_error(token, pid, seq, code, text=""):
    return make_datagram(token, T_ERROR, pid, 0, seq, bytes([code]) + enc_str(text))


def enc_error_unsigned(pid, code, text=""):
    """ERROR 1 (bad version) and 6 (register first) cannot be signed (the server has no token for the sender): zero tag"""
    d = DG.pack(MAGIC, VER, T_ERROR, 0, pid, 0, 0, 1 + 1 + len(text.encode()[:255])) + bytes([code]) + enc_str(text)
    return d + b"\0" * 8


def parse_ack(p):
    r = Rd(p)
    d = {"have_header": r.u8(), "active": r.u8(), "want_key": r.u8(), "result_ok": r.u8(), "last_tick": r.u32(), "acked_event_seq": r.u16(),
         "kmax": r.u16(), "decimate": r.u8(), "budget_bps": 0, "event_only": 0, "quality": 100, "echo_seq": 0, "viewers": 0}
    if r.o + 10 <= len(p):
        d["budget_bps"] = r.u32(); d["event_only"] = r.u8() & 1; d["quality"] = r.u8(); d["echo_seq"] = r.u32()
    if len(p) >= 26:
        r.u8(); d["viewers"] = r.u16()          # (rflags, viewers)
    return d


# ---------------------------------------------------------------- stream records
def rec_info(d):
    return bytes([R_INFO]) + json.dumps(d, separators=(",", ":"), sort_keys=True).encode()


def rec_end(d):
    return bytes([R_END]) + json.dumps(d, separators=(",", ":"), sort_keys=True).encode()


def rec_key(tick, tflags, states):
    return bytes([R_KEY]) + struct.pack("<IB", tick, tflags) + b"".join(FIGHTER.pack(*s) for s in states)


def rec_event(tick, ty, a, b, value, extra=b""):
    return bytes([R_EVENT]) + struct.pack("<IBBBiB", tick, ty, a, b, max(-2**31, min(2**31 - 1, value)), len(extra)) + extra


def rec_delta(tick, tflags, prev, states):
    out = [bytes([R_DELTA]), struct.pack("<IB", tick, tflags)]
    for a, b in zip(prev, states):
        mask, vals = 0, []
        for i in range(NFIELDS):
            if a[i] != b[i]:
                mask |= 1 << i
                vals.append(struct.pack("<" + FIELD_FMT[i], b[i]))
        out.append(struct.pack("<H", mask)); out.extend(vals)
    return b"".join(out)


def rec_tick(rec):
    """tick of a KEY/DELTA/EVENT record, else None"""
    if rec[0] in (R_KEY, R_DELTA, R_EVENT):
        return struct.unpack_from("<I", rec, 1)[0]
    return None


def apply_record(state, rec, n):
    """viewer-side decode (tests, fake viewer). -> (tick, tflags, states)
    The fighter count may grow mid-match: a KEY holds as many fighters as its length says, a DELTA as many as the state it changes (n is unused for KEY)."""
    tick, tf = struct.unpack_from("<IB", rec, 1)
    o = 6
    if rec[0] == R_KEY:
        return tick, tf, [FIGHTER.unpack_from(rec, o + i * FIGHTER.size) for i in range((len(rec) - o) // FIGHTER.size)]
    new = []
    for i in range(len(state)):
        mask = struct.unpack_from("<H", rec, o)[0]; o += 2
        s = list(state[i])
        for j in range(NFIELDS):
            if mask >> j & 1:
                s[j] = struct.unpack_from("<" + FIELD_FMT[j], rec, o)[0]; o += struct.calcsize(FIELD_FMT[j])
        new.append(tuple(s))
    return tick, tf, new


# ---- every character a match used (a header only holds each fid's CURRENT character)
def used_chars(info, recs=()):
    """-> [[fid, char, costume]] (costume 255 = unknown): the header history info["used"], the final list and the TAG_IN events of the records"""
    seen = {}

    def add(fid, ch, co):
        if ch and seen.get((fid, ch), 255) == 255: seen[(fid, ch)] = co
    for fid, ch, co in info.get("used", ()): add(fid, ch, co)
    for f in info.get("fighters", ()): add(f["fid"], f["char"], f.get("costume", 255))
    for r in recs:
        if r[0] == R_EVENT:
            _, ty, a, _, v, _ = struct.unpack_from("<IBBBiB", r, 1)
            if EVENT_NAMES.get(ty) == "tag_in": add(a, v & 255, 255); add(a, (v >> 8) & 255, 255)    # value = in | out << 8 | hp_max << 16
    return [[fid, ch, co] for (fid, ch), co in seen.items()]


def player_chars(info, end, pid):
    """-> [(char, costume)]: each character player `pid` had on stage in the match, once (fighters that never entered do not count)"""
    absent = {x["fid"] for x in end.get("fighters", ()) if x.get("started") is False and not x.get("tagged_in")}
    fids = {f["fid"] for f in info.get("fighters", ()) if f["owner"] == pid} - absent
    out = {}
    for fid, ch, co in info.get("used") or used_chars(info):
        if fid in fids and out.get(ch, 255) == 255: out[ch] = co
    return list(out.items())


# ---- entities (0x07 ENTITIES): projectiles / beams, summoned objects, assists, EX cores. Entity tuple:
#      (slot, owner, kind, type, gen, x, y, z, yaw, pitch, state, life, scale)  x,y,z = raw i16 (game units * 32), pitch = i8, kind 1 bullet 2 beam 3 summon 4 assist 5 core 6 other
ENT = struct.Struct("<BBBHBhhhBbBBB")     # as stored in an R_ENT record (17 B)
MAX_ENT = 32


def decode_ents(p):
    """ENTITIES payload -> [(tick, [entity tuples sorted by slot])]. Stateless: the first tick is full, the others are deltas against the previous tick of the datagram."""
    r = Rd(p); first, k = r.u32(), r.u8(); _need(1 <= k <= 4, "ents k")
    out, prev = [], {}
    def full(slot):
        owner, kind, typ, gen = r.u8(), r.u8(), r.u16(), r.u8(); x, y, z = struct.unpack("<hhh", r.raw(6)); yaw, pitch, st, life, sc = r.u8(), struct.unpack("<b", r.raw(1))[0], r.u8(), r.u8(), r.u8()
        return (slot, owner, kind, typ, gen, x, y, z, yaw, pitch, st, life, sc)
    for i in range(k):
        if i == 0:
            mask = r.var(); _need(mask < (1 << MAX_ENT), "ents mask")
            cur = {s: full(s) for s in range(MAX_ENT) if mask >> s & 1}
        else:
            mask, changed = r.var(), r.var(); _need(mask < (1 << MAX_ENT) and changed & ~mask == 0, "ents mask")
            cur = {}
            for s in range(MAX_ENT):
                if not mask >> s & 1: continue
                if not changed >> s & 1:
                    _need(s in prev, "ents carry"); cur[s] = prev[s]; continue
                fm = r.u8()
                if fm & 1: cur[s] = full(s); continue
                _need(s in prev, "ents delta base"); e = list(prev[s])
                if fm & 2: e[5], e[6], e[7] = _w16(e[5] + r.zz()), _w16(e[6] + r.zz()), _w16(e[7] + r.zz())
                if fm & 4: e[8] = (e[8] + r.zz()) & 255; e[9] = max(-128, min(127, e[9] + r.zz()))
                if fm & 8: e[10], e[11], e[12] = r.u8(), r.u8(), r.u8()
                cur[s] = tuple(e)
        out.append((first + i, [cur[s] for s in sorted(cur)])); prev = cur
    _need(r.o == len(p), "ents trail")
    return out


def rec_ent(tick, ents):
    return bytes([R_ENT]) + struct.pack("<IB", tick, len(ents)) + b"".join(ENT.pack(*e) for e in ents)


def ent_list(rec):
    """R_ENT record -> (tick, [entity tuples])"""
    tick, n = struct.unpack_from("<IB", rec, 1)
    return tick, [ENT.unpack_from(rec, 6 + i * ENT.size) for i in range(n)]


def _enc_ent_full(e):
    slot, owner, kind, typ, gen, x, y, z, yaw, pitch, st, life, sc = e
    return struct.pack("<BBHBhhhBbBBB", owner, kind, typ, gen, x, y, z, yaw, pitch, st, life, sc)


def enc_ents(first_tick, lists):
    """test / fake publisher encoder: 1..4 per-tick lists of entity tuples -> ENTITIES payload (first full, others deltas, as the game sends them)"""
    p = struct.pack("<IB", first_tick, len(lists)); mask = 0
    for e in lists[0]: mask |= 1 << e[0]
    p += varint(mask)
    for e in sorted(lists[0]): p += _enc_ent_full(e)
    prev = {e[0]: e for e in lists[0]}
    for lst in lists[1:]:
        cur = {e[0]: e for e in lst}; mask = changed = 0; body = b""
        for s in sorted(cur):
            e, o = cur[s], prev.get(s); mask |= 1 << s
            if o is None or o[1:5] != e[1:5]:
                changed |= 1 << s; body += bytes([1]) + _enc_ent_full(e); continue
            fm, fb = 0, b""
            if o[5:8] != e[5:8]: fm |= 2; fb += b"".join(zz(_w16(e[5 + i] - o[5 + i])) for i in range(3))
            if o[8:10] != e[8:10]: fm |= 4; fb += zz((e[8] - o[8] + 128) % 256 - 128) + zz(e[9] - o[9])
            if o[10:13] != e[10:13]: fm |= 8; fb += bytes(e[10:13])
            if fm: changed |= 1 << s; body += bytes([fm]) + fb
        p += varint(mask) + varint(changed) + body; prev = cur
    return p
