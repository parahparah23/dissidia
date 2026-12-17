#!/usr/bin/env python3
"""One-time clean-up of stored matches that are not fights between players (15 Dec 2026).

Before the game's fix (spectate.cpp fight_macs, 15 Dec) every copy in a Group Battle room of 3+ members sent its own view of a fight:
the opponent's owner was unknown (shown as a CPU), each copy hashed its own match id, and the watching members' copies even claimed a
fighter for themselves (matches 62-65 of 11 Dec: one fight, four records). The server now stores only fights with players on two
opposing teams (spectate_server.humans_opposed); this tool brings the stored data in line:

  * views of ONE fight (same mode and stage, started within 10 s, the same characters) are merged into one match: the fighters are the
    two views whose RESULT ends on the same tick (+-2: the fighters' copies run in lock-step, a watcher's copy lags), each claiming its
    own fighter. The kept match gets both owners and the players' teams, its stream's INFO record is rewritten to match, the other views'
    publishers are added to it and the other views are deleted; its rating record is rebuilt (watchers, who drove no fighter, are left out).
  * any other stored match without players on two opposing teams (a fight against CPUs) is deleted with its rating record.

    cleanup_views.py [--db PATH]            # dry run: prints what it would do
    cleanup_views.py [--db PATH] --apply    # does it (stop nothing: SQLite serialises the writes; run it while no match is being stored)
"""
import argparse, json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import schema as S  # noqa: E402
from store import Store, unpack_records, pack_records  # noqa: E402
from spectate_server import humans_opposed  # noqa: E402


def claims(info):
    """{fid: owner pid} of the fighters this view says a player drives"""
    pids = {p["pid"] for p in info.get("players", [])}
    return {f["fid"]: f["owner"] for f in info.get("fighters", []) if f.get("owner", 255) != 255 and f.get("owner") in pids}


def plan(rows):
    """rows: [{id, key, started, mode, stage, info, result, pubs}] of the stored matches that fail humans_opposed -> (merges, deletes)
    merges: [(keep row, [other rows], new info)]; deletes: [row]"""
    left, merges, deletes = list(rows), [], []
    while left:
        r = left.pop(0)
        chars = sorted(f["char"] for f in r["info"]["fighters"])
        grp = [r] + [o for o in left if o["mode"] == r["mode"] and o["stage"] == r["stage"] and abs(o["started"] - r["started"]) < 10
                     and sorted(f["char"] for f in o["info"]["fighters"]) == chars]
        for o in grp[1:]: left.remove(o)
        pair = None
        for i, a in enumerate(grp):
            for b in grp[i + 1:]:
                ca, cb = claims(a["info"]), claims(b["info"])
                if len(ca) != 1 or len(cb) != 1: continue
                fa, fb = next(iter(ca)), next(iter(cb))
                char_a = next(f["char"] for f in a["info"]["fighters"] if f["fid"] == fa)
                char_b = next(f["char"] for f in b["info"]["fighters"] if f["fid"] == fb)
                if char_a == char_b or ca[fa] == cb[fb]: continue
                if abs(a["result"].get("end_tick", 0) - b["result"].get("end_tick", -99)) > 2: continue
                pair = (a, b, char_b, cb[fb]); break
            if pair: break
        if not pair:
            deletes.extend(grp); continue
        a, b, char_b, owner_b = pair
        info = json.loads(json.dumps(a["info"]))
        fb = next(f for f in info["fighters"] if f["char"] == char_b and f.get("owner", 255) == 255)
        fb["owner"] = owner_b
        own = {f["owner"]: f["team"] for f in info["fighters"] if f.get("owner", 255) != 255}
        for p in info["players"]:
            if p["pid"] in own: p["team"] = own[p["pid"]]
        # a watcher's copy wrongly claimed a fighter; only the pair's claims are kept (already the case in a's info: one claim + the one set here)
        if not humans_opposed(info):
            deletes.extend(grp); continue
        merges.append((a, [o for o in grp if o is not a], info))
    return merges, deletes


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--db", default=os.path.expanduser("~/.local/share/dissidia_spectate/spectate.db"))
    ap.add_argument("--apply", action="store_true")
    a = ap.parse_args(argv)
    st = Store(a.db)
    rows = []
    for r in st.x("SELECT id, key, started, mode, stage, info, result, debug FROM matches ORDER BY id"):
        info = json.loads(r["info"])
        if humans_opposed(info): continue
        rows.append({"id": r["id"], "key": r["key"], "started": r["started"], "mode": r["mode"], "stage": r["stage"], "info": info,
                     "result": json.loads(r["result"] or "{}"), "debug": r["debug"], "pubs": st.pubs_of_match(r["id"])})
    merges, deletes = plan(rows)
    say = lambda r: "match %d (key %s, mode %d, stage %d, fighters %s)" % (r["id"], r["key"], r["mode"], r["stage"],
                                                                          [(f["char"], f.get("owner")) for f in r["info"]["fighters"]])
    for keep, others, info in merges:
        print("MERGE into %s: owners -> %s; drop %s" % (say(keep), [(f["char"], f["owner"]) for f in info["fighters"]], ", ".join(str(o["id"]) for o in others)))
    for r in deletes:
        print("DELETE %s: no players on two opposing teams" % say(r))
    if not merges and not deletes:
        print("nothing to do"); return 0
    if not a.apply:
        print("(dry run: --apply does it)"); return 0
    for keep, others, info in merges:
        mid = keep["id"]
        recs = unpack_records(st.get_data(mid))
        if recs and recs[0][0] == S.R_INFO:
            old = json.loads(recs[0][1:].decode())
            old["fighters"], old["players"] = info["fighters"], info["players"]
            recs[0] = S.rec_info(old)
        with st.lock:
            st.db.execute("UPDATE matches SET info=?, players=?, fighters=?, data=?, size=? WHERE id=?",
                          (json.dumps(info, separators=(",", ":")), json.dumps(info["players"], separators=(",", ":")),
                           json.dumps(info["fighters"], separators=(",", ":")), pack_records(recs), len(pack_records(recs)), mid))
            for o in others:
                for p, sl in o["pubs"]:
                    if not st.db.execute("SELECT 1 FROM match_pubs WHERE match_id=? AND pub=?", (mid, p)).fetchone():
                        st.db.execute("INSERT INTO match_pubs(match_id,pub,slot) VALUES(?,?,?)", (mid, p, sl))
                st.db.execute("DELETE FROM matches WHERE id=?", (o["id"],)); st.db.execute("DELETE FROM match_pubs WHERE match_id=?", (o["id"],))
                st.db.execute("DELETE FROM rating_records WHERE key=?", (o["key"],))
            st.db.commit()
        st.refresh_rating(mid)
        print("merged into %d" % mid)
    for r in deletes:
        n = st.delete_key(r["key"])
        print("deleted %d (%d row(s))" % (r["id"], n))
    return 0


if __name__ == "__main__":
    sys.exit(main())
