"""Global ranking of spectator-site players (issue #179). Pure functions, no I/O, deterministic: the same stored matches + identity edges
always give the same ratings, so a merge / deletion simply re-rates everything (Store -> `compute`).

Design (documented in PROTOCOL_V2.md "Ranking and identity"):
  * Skill model: OpenSkill, Plackett-Luce variant (Weng & Lin 2011; MIT-licensed reference implementation openskill.py, re-implemented here
    without dependencies). It rates any number of teams of any size, so 1v1, team battles and free-for-all (every human its own team,
    ranked by `placement`) use one code path. mu0 = 25, sigma0 = 25/3, beta = 25/6, tau = 25/300 (a little drift per match so a long
    streak never freezes a rating), kappa = 1e-4.
  * Ordering: the conservative score `mu - 3*sigma` (a new player starts at 0 and rises as sigma shrinks).
  * Input: MINIMAL rating records (store.rating_records), written when a match is stored and kept when the player deletes their matches /
    replays / name: match, date, mode, per participant team, placement, pseudonymous publisher id, characters + costumes; the result. No names,
    no replay data, no Discord id. Rankings are computed ONLY from these, so deleting replays never moves anybody.
  * Which matches count: FINISHED (a RESULT that is not `incomplete`), with HUMAN players on at least TWO different teams
    (>= 2 humans that oppose each other). A human is an entry of INFO.players that drove a fighter (15 Dec: a Group Battle watcher, no fighter, is not in the fight at all). CPUs (fighters whose owner is 255, and every CPU-filled side) are IGNORED: they do not appear in the rated teams and a team that
    holds no human is dropped. Two humans on the same team against CPUs is co-op, not rated.
  * Teams / placements: a team's placement is the best (lowest) `placement` of its humans from RESULT.players; if the placements are
    missing or all equal it is `winner_team` (winner 1, everybody else 2); a draw (winner 255 and no usable placement) ties all teams.
  * Ranked = at least MIN_RATED rated matches (default 5). Others are "unranked" (still listed after the ranked ones, ordered by matches).
  * Inactivity decay is NOT applied (optional in the brief): the order only changes when matches are played or identities change.
"""
import math

MU0, SIGMA0 = 25.0, 25.0 / 3.0
BETA, TAU, KAPPA = 25.0 / 6.0, 25.0 / 300.0, 1e-4
MIN_RATED = 5


def score(r):
    return r[0] - 3.0 * r[1]


def plackett_luce(teams, ranks):
    """teams: list of lists of [mu, sigma]; ranks: list of ints (lower = better, ties equal). Returns new teams (same shape) as tuples."""
    n = len(teams)
    mu = [sum(p[0] for p in t) for t in teams]
    s2 = [sum(p[1] ** 2 + TAU ** 2 for p in t) for t in teams]          # tau: additive dynamics
    c = math.sqrt(sum(s + BETA ** 2 for s in s2))
    em = [math.exp(m / c) for m in mu]
    sum_q = [sum(em[j] for j in range(n) if ranks[j] >= ranks[q]) for q in range(n)]
    a = [sum(1 for j in range(n) if ranks[j] == ranks[q]) for q in range(n)]
    out = []
    for i in range(n):
        omega = delta = 0.0
        for q in range(n):
            if ranks[q] <= ranks[i]:
                r = em[i] / sum_q[q]
                delta += r * (1 - r) / a[q]
                omega += ((1 - r) if q == i else -r) / a[q]
        gamma = math.sqrt(s2[i]) / c
        omega *= s2[i] / c
        delta *= gamma * s2[i] / (c * c)
        team = []
        for p in teams[i]:
            ps2 = p[1] ** 2 + TAU ** 2
            team.append((p[0] + (ps2 / s2[i]) * omega, p[1] * math.sqrt(max(1 - (ps2 / s2[i]) * delta, KAPPA))))
        out.append(team)
    return out


def match_teams(m, key):
    """m: rating record {players:[{pid,team,pub,placement,chars}], win, finished}. key(player) -> entity key or None (a human nobody can be identified for:
    rated for this match only, never listed). -> (teams, placements) of the humans of one finished match, or None when it is not rateable."""
    if not m["finished"]: return None
    humans = [p for p in m["players"] if p.get("chars")]   # 15 Dec: a member who drove no fighter (a Group Battle watcher) is not in the fight
    by_team = {}
    for p in humans: by_team.setdefault(p["team"], []).append(p)
    if len(humans) < 2 or len(by_team) < 2: return None
    win = m["win"]
    teams = sorted(by_team)
    tp = []
    for t in teams:
        ps = [p["placement"] for p in by_team[t] if p.get("placement")]
        tp.append(min(ps) if ps else None)
    if any(x is None for x in tp) or len(set(tp)) == 1:
        tp = [1 if (win != 255 and t == win) else 2 for t in teams] if win != 255 else [1] * len(teams)
    return [by_team[t] for t in teams], tp


def compute(records, resolve, min_rated=MIN_RATED):
    """records: iterable of MINIMAL rating records {id, started, win, finished, players:[{pid, team, pub, placement, chars:[[char, costume]]}]}
    (no names, no replay data: see store.rating_records) in any order; sorted here by (started, id). resolve(pub) -> entity id.
    Returns {entity: stats}: {id, mu, sigma, score, rated, matches, wins, losses, draws, chars{char: n}, costumes{"char:costume": n}, last, rank, ranked}."""
    ent = {}
    def get(k):
        return ent.setdefault(k, {"id": k, "mu": MU0, "sigma": SIGMA0, "rated": 0, "matches": 0, "wins": 0, "losses": 0, "draws": 0, "chars": {}, "costumes": {}, "last": 0.0, "name": ""})
    for m in sorted(records, key=lambda m: (m["started"], m["id"])):
        key = lambda p: (resolve(p["pub"]) if p.get("pub") else None)
        # ---- stats: finished matches with >= 2 humans (unfinished ones count nowhere, not even in "matches")
        if m["finished"] and len(m["players"]) >= 2:
            win = m["win"]
            for p in m["players"]:
                if not p.get("chars"): continue   # 15 Dec: a Group Battle watcher (drove no fighter) gets no match / win / loss
                k = key(p)
                if not k: continue
                e = get(k)
                e["matches"] += 1; e["last"] = max(e["last"], m["started"])
                if win == 255: e["draws"] += 1
                elif p["team"] == win: e["wins"] += 1
                else: e["losses"] += 1
                for ch, co in p.get("chars", []):
                    e["chars"][str(ch)] = e["chars"].get(str(ch), 0) + 1
                    if co != 255: ck = "%d:%d" % (ch, co); e["costumes"][ck] = e["costumes"].get(ck, 0) + 1
        # ---- rating
        mt = match_teams(m, key)
        if not mt: continue
        teams, ranks = mt
        # one entity can hold two slots of a match (a merged duplicate): count it once, on its first team
        seen, tk, kr = set(), [], []
        for tm, rk in zip(teams, ranks):
            ks = []
            for p in tm:
                k = key(p) or ("anon", m["id"], p["pid"])
                if k in seen: continue
                seen.add(k); ks.append(k)
            if ks: tk.append(ks); kr.append(rk)
        if len(tk) < 2: continue
        old = [[(ent[k]["mu"], ent[k]["sigma"]) if k in ent else (MU0, SIGMA0) for k in ks] for ks in tk]
        new = plackett_luce([[list(p) for p in t] for t in old], kr)
        for ks, nt in zip(tk, new):
            for k, (mu, sg) in zip(ks, nt):
                if isinstance(k, tuple): continue
                e = get(k); e["mu"], e["sigma"] = mu, sg; e["rated"] += 1
    for e in ent.values(): e["score"] = score((e["mu"], e["sigma"]))
    rank_list = sorted((e for e in ent.values() if e["rated"] >= min_rated), key=lambda e: (-e["score"], e["id"]))
    for i, e in enumerate(rank_list): e["rank"] = i + 1
    for e in ent.values():
        e.setdefault("rank", None); e["ranked"] = e["rank"] is not None
    return ent


def pick_names(ent, members, names):
    """display name = the latest name any of the player's installs sent. members {entity: [pub]}, names {pub: (name, at)}; entities without one stay ''."""
    for k, e in ent.items():
        best = max((names[p] for p in members.get(k, []) if p in names), key=lambda t: t[1], default=None)
        e["name"] = best[0] if best else ""


def pick_cards(ent, members, cards):
    """the latest friend card any of the player's installs sent. cards {pub: (card dict, at)}; {} = none."""
    for k, e in ent.items():
        best = max((cards[p] for p in members.get(k, []) if p in cards), key=lambda t: t[1], default=None)
        e["card"] = best[0] if best else {}


def top_costume(e):
    """(char, costume) the player used most with their most-played character, or None"""
    if not e["chars"]: return None
    ch = max(e["chars"].items(), key=lambda kv: (kv[1], -int(kv[0])))[0]
    cs = [(n, k) for k, n in e["costumes"].items() if k.split(":")[0] == ch]
    if not cs: return int(ch), 1
    co = max(cs, key=lambda t: (t[0], -int(t[1].split(":")[1])))[1]
    return int(ch), int(co.split(":")[1])


def order(ent):
    """display order: ranked by rank, then unranked by matches (desc), last seen, id"""
    return sorted(ent.values(), key=lambda e: (e["rank"] is None, e["rank"] or 0, -e["matches"], -e["last"], e["id"]))
