"""Anonymous site analytics for the spectator site (15 Dec 2026).

The viewer (spectator/web/src/analytics.js) and the homepage POST small batches to /api/beacon. Nothing identifies a person: a visitor
is sha256(day salt + address + browser) cut to 16 hex digits, and the salt is a random value that changes every UTC day (kept only for
that day, so counts survive a restart; older salts are deleted, so old visitor hashes can not be recomputed). The address itself is
never stored. Kept: page kind, referring host, screen class, phone or not, disc state, timings. Rows older than RETAIN_DAYS are deleted.
Read with GET /api/analytics?days=N (admin key) or tools: `python3 analytics.py <db> [days]`.
"""
import hashlib
import json
import os
import secrets
import sqlite3
import sys
import threading
import time

RETAIN_DAYS = 400
PAGES = {"lobby", "live", "history", "match", "players", "player", "me", "file", "debug", "home", "stats"}
TIMINGS = {"disc", "fig3d"}
DISC = {"", "handle", "extract", "opfs", "file", "none"}
SCHEMA = """
CREATE TABLE IF NOT EXISTS events(at REAL, day TEXT, visitor TEXT, kind TEXT, page TEXT, ref TEXT, screen TEXT, mobile INT, disc TEXT, data TEXT);
CREATE INDEX IF NOT EXISTS events_day ON events(day);
CREATE TABLE IF NOT EXISTS salts(day TEXT PRIMARY KEY, salt TEXT);
"""


def day_of(t):
    return time.strftime("%Y-%m-%d", time.gmtime(t))


def screen_class(w):
    try: w = int(w)
    except (TypeError, ValueError): return ""
    return "phone" if w < 700 else "tablet" if w < 1100 else "laptop" if w < 1700 else "desktop" if w < 2600 else "large"


def _num(v, hi=600000):
    try: v = int(v)
    except (TypeError, ValueError): return None
    return v if 0 <= v <= hi else None


def _host(v):
    v = str(v or "")[:80].lower()
    return v if v and all(c.isalnum() or c in ".-:" for c in v) else ""


class Analytics:
    def __init__(self, path):
        self.db = sqlite3.connect(path, check_same_thread=False, isolation_level=None)
        self.db.executescript(SCHEMA)
        self.lock = threading.Lock()
        self.salt_day, self.salt = "", ""
        self.last_prune = 0.0

    def _salt(self, day):
        if day != self.salt_day:
            row = self.db.execute("SELECT salt FROM salts WHERE day=?", (day,)).fetchone()
            salt = row[0] if row else secrets.token_hex(16)
            if not row: self.db.execute("INSERT OR REPLACE INTO salts VALUES(?,?)", (day, salt))
            self.db.execute("DELETE FROM salts WHERE day<>?", (day,))
            self.salt_day, self.salt = day, salt
        return self.salt

    def record(self, body, ip, ua):
        """One beacon batch (bytes). Returns the number of events kept."""
        try: b = json.loads(body[:16384])
        except ValueError: return 0
        if not isinstance(b, dict) or not isinstance(b.get("ev"), list): return 0
        now = time.time(); day = day_of(now)
        rows = []
        with self.lock:
            visitor = hashlib.sha256((self._salt(day) + "|" + ip + "|" + (ua or "")[:300]).encode()).hexdigest()[:16]
            scr, mob = screen_class(b.get("w")), 1 if b.get("mobile") else 0
            for e in b["ev"][:50]:
                if not isinstance(e, dict): continue
                k = e.get("k")
                if k == "view":
                    page = e.get("p") if e.get("p") in PAGES else "other"
                    data = {n: _num(e.get(n)) for n in ("ttfb", "dcl", "page", "cached", "dns", "conn", "tls", "wait") if _num(e.get(n)) is not None}
                    xf = _num(e.get("xfer"), 1 << 30)
                    if xf is not None: data["xfer"] = xf
                    disc = e.get("disc") if e.get("disc") in DISC else ""
                    rows.append((now, day, visitor, "view", page, _host(e.get("ref")), scr, mob, disc, json.dumps(data) if data else ""))
                elif k == "time" and e.get("n") in TIMINGS and _num(e.get("ms")) is not None:
                    extra = {"ms": _num(e.get("ms"))}
                    for n in ("via", "models"):
                        if isinstance(e.get(n), str) and len(e[n]) <= 12 and e[n].isalpha(): extra[n] = e[n]
                    rows.append((now, day, visitor, "time:" + e["n"], "", "", scr, mob, "", json.dumps(extra)))
            if rows: self.db.executemany("INSERT INTO events VALUES(?,?,?,?,?,?,?,?,?,?)", rows)
            if now - self.last_prune > 86400:
                self.last_prune = now
                self.db.execute("DELETE FROM events WHERE day<?", (day_of(now - RETAIN_DAYS * 86400),))
        return len(rows)

    def summary(self, days=30):
        days = max(1, min(RETAIN_DAYS, int(days)))
        since = day_of(time.time() - (days - 1) * 86400)
        q = lambda sql, *a: self.db.execute(sql, (since,) + a).fetchall()
        with self.lock:
            per_day = q("SELECT day, COUNT(*), COUNT(DISTINCT visitor) FROM events WHERE day>=? AND kind='view' GROUP BY day ORDER BY day")
            total = q("SELECT COUNT(*), COUNT(DISTINCT visitor||day) FROM events WHERE day>=? AND kind='view'")[0]
            pages = q("SELECT page, COUNT(*), COUNT(DISTINCT visitor||day) FROM events WHERE day>=? AND kind='view' GROUP BY page ORDER BY 2 DESC")
            refs = q("SELECT ref, COUNT(*) FROM events WHERE day>=? AND kind='view' AND ref<>'' GROUP BY ref ORDER BY 2 DESC LIMIT 20")
            screens = q("SELECT screen, mobile, COUNT(DISTINCT visitor||day) FROM events WHERE day>=? AND kind='view' GROUP BY screen, mobile ORDER BY 3 DESC")
            discs = q("SELECT disc, COUNT(DISTINCT visitor||day) FROM events WHERE day>=? AND kind='view' AND page<>'home' GROUP BY disc ORDER BY 2 DESC")
            loads = q("SELECT data FROM events WHERE day>=? AND kind='view' AND data LIKE '%\"page\"%'")
            times = q("SELECT kind, data FROM events WHERE day>=? AND kind LIKE 'time:%'")

        def dist(vals):
            vals = sorted(v for v in vals if v is not None)
            if not vals: return None
            at = lambda p: vals[min(len(vals) - 1, int(p * len(vals)))]
            return {"n": len(vals), "p50": at(0.5), "p75": at(0.75), "p95": at(0.95), "slow": sum(1 for v in vals if v > 3000)}
        lj = [json.loads(d) for (d,) in loads]
        tj = {}
        for kind, d in times: tj.setdefault(kind[5:], []).append(json.loads(d))
        return {
            "days": days, "since": since, "views": total[0], "visitors": total[1],
            "per_day": [{"day": d, "views": v, "visitors": u} for d, v, u in per_day],
            "pages": [{"page": p, "views": v, "visitors": u} for p, v, u in pages],
            "referrers": [{"host": r, "views": v} for r, v in refs],
            "screens": [{"screen": s or "?", "mobile": bool(m), "visitors": u} for s, m, u in screens],
            "disc": [{"disc": d or "no disc", "visitors": u} for d, u in discs],
            "load": {
                "first_byte": dist(d.get("ttfb") for d in lj), "dns": dist(d.get("dns") for d in lj), "connect": dist(d.get("conn") for d in lj),
                "tls": dist(d.get("tls") for d in lj), "server_wait": dist(d.get("wait") for d in lj), "page_shown": dist(d.get("page") for d in lj),
                "page_shown_cached": dist(d.get("page") for d in lj if d.get("cached") == 1),
                "page_shown_downloaded": dist(d.get("page") for d in lj if d.get("cached") == 0),
                "disc_restored": dist(d.get("ms") for d in tj.get("disc", []) if d.get("via") not in (None, "none")),
                "figure_3d": dist(d.get("ms") for d in tj.get("fig3d", [])),
            },
        }


if __name__ == "__main__":
    a = Analytics(os.path.expanduser(sys.argv[1]))
    print(json.dumps(a.summary(int(sys.argv[2]) if len(sys.argv) > 2 else 30), indent=1))
