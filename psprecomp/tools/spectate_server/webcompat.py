"""Web app (spectator/web) wire shapes: match header JSON, spec-section-9 tick JSON, replay file, player stats.
Everything the browser app reads that is not the native binary stream lives here (its protocol.js `API`/`fromWireMatch`/`normResult`
read exactly these). Units follow the spec: positions raw/32, yaw radians, mt = mtime/4 (60 Hz timeline ticks), ex/as 0..200."""
import json, math, struct

import schema as S

SHORT = {"duel": 1, "group": 2, "tag2": 3, "tag3": 4, "ffa": 5, "party": 8, "pve": 6, "assist": 7, "other": 9}
EVNAME = S.EVENT_NAMES


def header(info, live=False, viewers=0, duration=0.0, result=None, ident=None, extra=None):
    """INFO (+ optional result) -> header json for fromWireMatch"""
    h = {"id": ident if ident is not None else info["match"], "mode": info["mode"], "mode_name": info["mode_name"], "stage": info["stage"], "stage_id": info["stage"],
         "rules": info["rules"], "team_count": info["teams"], "start_unix": info["started"], "live": live, "viewers": viewers, "duration": duration,
         "players": info["players"],
         "fighters": [dict(f, char_id=f["char"], name=_owner_name(info, f)) for f in info["fighters"]]}
    if result is not None:
        h["result"] = {"winner_team": result["winner_team"], "end_kind": result["end_kind"], "end_tick": result["end_tick"],
                       "fighters": [dict(x, hp_damage_dealt=x["hp_dmg"], brv_damage_dealt=x["brv_dmg"]) for x in result["fighters"]]}
        if result.get("planned"): h["result"]["planned"] = [dict(q) for q in result["planned"]]   # planned partners that never entered (optional)
    if info.get("details"): h["details"] = info["details"]   # rules + judgement (each fighter's build rides on its fighter as "build")
    if extra: h.update(extra)
    return h


def _owner_name(info, f):
    if f["owner"] == 255: return "CPU"
    for p in info["players"]:
        if p["pid"] == f["owner"]: return p["name"]
    return ""


class Conv:
    """records -> tick JSON strings (stateful). feed(rec) -> list of str; END returns [] (handled by caller)."""

    def __init__(self, match_id, n):
        self.m, self.n, self.state, self.pend = match_id, n, None, []
        self.held = None        # the newest tick, kept until the next one arrives: its events follow its state record (see feed)
        self.ents = []          # current objects: [slot, owner, kind, type, gen, x, y, z, yaw, pitch, state, life, scale] (changes with R_ENT records)

    def feed(self, rec):
        k = rec[0]
        if k == S.R_EVENT:
            tick, ty, a, b, val, nx = struct.unpack_from("<IBBBiB", rec, 1)
            ev = {"q": 0, "t": tick, "k": EVNAME.get(ty, ty), "a": a, "b": b, "v": val}
            if ty in (23, 27, 29, 30, 31) and nx:   # HP_MOVE (banner title), BRV_MOVE (attack name), BANTER (voice line file stem) and BANTER_TEXT (caption chunk): UTF-8, short text only
                ev["x"] = bytes(rec[13:13 + nx]).decode("utf-8", "replace")[:32]
            (self.held[3] if self.held else self.pend).append(ev)   # an event record FOLLOWS the state record of its tick: it belongs to that tick's message
            return []
        if k == S.R_ENT:
            self.ents = [[e[0], e[1], e[2], e[3], e[4], round(e[5] / 32, 2), round(e[6] / 32, 2), round(e[7] / 32, 2), round(e[8] * math.tau / 256, 3), e[9], e[10], e[11], e[12]] for e in S.ent_list(rec)[1]]
            return []
        if k in (S.R_KEY, S.R_DELTA):
            tick, tf, self.state = S.apply_record(self.state, rec, self.n)
            out = self.release()
            self.held = (tick, self.state, self.ents, [])
            return out
        return []

    def release(self):
        """the held tick as a message (with the events that followed its record)"""
        if self.held is None: return []
        tick, st, ents, evs = self.held; self.held = None
        return [self.tick_json(tick, st, ents, evs)]

    def flush(self):
        """the held tick and any events still pending at the end (an extra message carrying the last state)"""
        out = self.release()
        if self.pend and self.state is not None:
            out.append(self.tick_json(max(e["t"] for e in self.pend), self.state))
        return out

    def tick_json(self, tick, st, ents=None, evs=None):
        ents = self.ents if ents is None else ents
        m = {"m": self.m, "t": tick, "f": [
            {"i": i, "x": s[0] / 32, "y": s[1] / 32, "z": s[2] / 32, "yaw": round(s[3] * math.tau / 256, 3), "s": s[4], "mo": s[5], "mt": s[6] // 4,
             "hp": s[7], "brv": s[8], "ex": s[9], "as": s[10], "fl": s[11], "tg": s[12]} for i, s in enumerate(st)]}
        if ents: m["o"] = ents      # absent = none (the replay and live JSON repeat the list on every tick while objects exist)
        if evs is not None: evs = self.pend + evs; self.pend = []
        else: evs, self.pend = self.pend, []
        if evs: m["e"] = evs
        return json.dumps(m, separators=(",", ":"))


def replay_file(info, records, ident, duration, result):
    n = len(info["fighters"])
    c = Conv(str(ident), n)
    frames = []
    for r in records:
        for t in c.feed(r): frames.append(json.loads(t))
    for t in c.flush(): frames.append(json.loads(t))
    return {"format": "dissidia-spectator-replay", "version": 1, "match": header(info, False, 0, duration, result, str(ident)), "frames": frames}


def players_index(rows):
    """rows from Store.list_matches (with info/result) -> {name: stats}"""
    idx = {}
    for r in rows:
        info, res = r["info"], r["result"]
        win = res.get("winner_team", 255)
        for p in info["players"]:
            if not p["name"]: continue
            e = idx.setdefault(p["name"], {"name": p["name"], "matches": 0, "wins": 0, "last": 0, "chars": {}})
            e["matches"] += 1
            if win != 255 and p["team"] == win: e["wins"] += 1
            e["last"] = max(e["last"], r["started"] * 1000)
            for ch, _ in S.player_chars(info, res, p["pid"]):
                e["chars"][str(ch)] = e["chars"].get(str(ch), 0) + 1
    return idx
