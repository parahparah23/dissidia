#!/usr/bin/env python3
"""burst_recordings.py <replay.json> <out.bin>: one EX Burst out of a stored replay for the debug page "EX Bursts" (public/bursts/<character>.bin, gzipped replay JSON).
The replays come from the game itself: a CPU of strength 9 does the burst (test script line `exburst cpu`, games/dissidia/docs/testing.md), so every script,
position, press result and spawned object is what a real match streams. Kept: 1 s before the burst to 2.5 s after it, without names, spoken lines, equipment and dates."""
import gzip, json, sys

d = json.load(open(sys.argv[1])); F = d["frames"]; m = d["match"]
on = [f for f in F if any(8000 <= (x.get("s") or 0) < 8800 for x in f["f"])]
last = max(f["t"] for f in on if any(8000 <= (x.get("s") or 0) < 8600 for x in f["f"]))   # (Feral Chaos goes back to the stage between his two parts)
own = next(x["i"] for x in on[0]["f"] if 8000 <= (x.get("s") or 0) < 8800)
keep = [f for f in F if on[0]["t"] - 30 <= f["t"] <= last + 75]
for f in keep:
    f["e"] = [e for e in f.get("e", []) if not str(e["k"]).startswith("banter") and e["k"] not in ("ko", "match_end")]   # (a KO banner and its grey picture would hide the finisher)
    for x in f["f"]:
        x["fl"] &= ~1; x["hp"] = max(1, x["hp"])
        if x["i"] == own and f["t"] <= last: x["fl"] |= 8   # (a forced burst starts without EX Mode, a real one never does)
    if not f["e"]: del f["e"]
for p in m["players"]: p.clear(); p.update(pid=0, team=0, rank=0, name="")
for f in m["fighters"]: f.update(name="", owner=255); f.pop("build", None)
for k in ("details", "result"): m.pop(k, None)
m["start_unix"] = 0; m["id"] = "burst"; m["duration"] = (keep[-1]["t"] - keep[0]["t"]) / 30
d["frames"] = keep; open(sys.argv[2], "wb").write(gzip.compress(json.dumps(d, separators=(",", ":")).encode(), 9, mtime=0))
