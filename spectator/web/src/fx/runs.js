// Every fighter's script runs: from the moment a move's script starts until the next one takes over, with its motion time. A pure history of the frames.
import { charIdAt } from '../chartrack.js';
const DROP = 2;   // motion frames the time must fall back for a new run of the same script

export class RunTracker {
  constructor() { this.reset(); }
  reset() { this.lists = []; this.match = null; }
  push(frame, match) {
    this.match = match;
    frame.fighters.forEach((f, i) => {
      const L = this.lists[i] || (this.lists[i] = []), r = L[L.length - 1], open = r && r.t1 == null;
      if (f.out || f.hidden) { if (open) r.t1 = frame.t; return; }
      const last = open ? r.samples[r.samples.length - 1] : null;
      if (last && r.script === f.script && r.motion === f.motion && f.mt >= last.mt - DROP) { r.samples.push({ t: frame.t, mt: f.mt }); return; }
      if (open) r.t1 = frame.t;
      L.push({ i, char: 0, script: f.script, motion: f.motion, t0: frame.t, t1: null, samples: [{ t: frame.t, mt: f.mt }] });
    });
  }
  /** fighter i's run at time t and those that ended at most `keep` seconds before, oldest first */
  at(i, t, keep = 3) {
    const L = this.lists[i] || [], out = []; let hi = L.length;
    { let lo = 0; while (lo < hi) { const m = (lo + hi) >> 1; if (L[m].t0 <= t) lo = m + 1; else hi = m; } }
    for (let k = hi - 1; k >= 0 && (L[k].t1 == null || t < L[k].t1 + keep); k--) out.unshift(L[k]);
    for (const r of out) r.char = this.match ? charIdAt(this.match, i, r.t0) : 0; return out;
  }
}
/** the run's time in 60 Hz timeline ticks at time t; it counts on after the run ended, so what it started can finish */
export function runTick(run, t) {
  const p = run.samples, n = p.length - 1; if (t <= p[0].t) return Math.max(0, p[0].mt * 2 - (p[0].t - t) * 60);
  if (t >= p[n].t) return p[n].mt * 2 + (run.t1 == null ? 0 : (t - p[n].t) * 60);
  let lo = 0, hi = n; while (hi - lo > 1) { const m = (lo + hi) >> 1; if (p[m].t <= t) lo = m; else hi = m; }
  return (p[lo].mt + (p[hi].mt - p[lo].mt) * (t - p[lo].t) / (p[hi].t - p[lo].t)) * 2;
}
