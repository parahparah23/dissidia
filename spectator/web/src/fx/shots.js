// The life of every projectile in the stream: who fired it, its magi record and its path. A pure history of the frames, so any time can be asked for (seek, pause, live alike).
import { charIdAt } from '../chartrack.js';
const TICK = 1 / 30, GAP = 0.1, CUT = 1, BULLET = 1, BEAM = 2, ASSIST = 4, DYING = 65535;   // a dying bullet loses its record and owner for its last ticks

export class ShotTracker {
  /** kinds: the stream object kinds it follows */
  constructor(kinds = [BULLET, BEAM]) { this.kinds = kinds; this.reset(); }
  reset() { this.list = []; this.open = new Map(); this.match = null; this.prev = -1; }   // open: stream object id -> its shot
  push(frame, match) {
    this.match = match; const seen = new Set(), ents = frame.ents || [];
    for (const e of ents) {
      if (!this.kinds.includes(e.kind) || (e.kind === BULLET && e.type === DYING)) continue;
      let s = this.open.get(e.id);
      const old = s, seenAt = s ? s.path[s.path.length - 1].t : 0, away = frame.t - seenAt;   // a stream with gaps: still the same shot when no frame without it came between
      if (!s || s.type !== e.type || away > CUT || (away > GAP && seenAt < this.prev)) {
        const out = ents.filter((x) => x.kind === ASSIST); out.sort((a, b) => (b.owner === e.owner) - (a.owner === e.owner));
        s = { key: this.list.length + 1, id: e.id, owner: e.owner, char: 0, assists: out.map((x) => x.type), kind: e.kind, type: e.type, t0: frame.t, t1: null, path: [] };
        if (old && old.t1 == null) old.t1 = old.path[old.path.length - 1].t + TICK;
        this.list.push(s); this.open.set(e.id, s);
      }
      seen.add(s); s.t1 = null; s.path.push({ t: frame.t, x: e.x, y: e.y, z: e.z, yaw: e.yaw, pitch: e.pitch, scale: e.scale });
    }
    for (const [id, s] of this.open) if (!seen.has(s)) { const last = s.path[s.path.length - 1].t; s.t1 = last + TICK; if (frame.t - last > GAP) this.open.delete(id); }
    this.prev = frame.t;
  }
  _name(s) { s.char = s.owner >= 0 && this.match ? charIdAt(this.match, s.owner, s.t0) : 0; return s; }   // asked late: an old stream names a tag-in's character only afterwards
  /** the shots in the air at time t, and those that ended at most `tail` seconds before it */
  at(t, tail = 1) { return this.list.filter((s) => s.t0 <= t && (s.t1 == null || t < s.t1 + tail)).map((s) => this._name(s)); }
  all() { return this.list.map((s) => this._name(s)); }
}
const lerp = (a, b, k) => a + (b - a) * k, lerpA = (a, b, k) => a + Math.atan2(Math.sin(b - a), Math.cos(b - a)) * k;
/** where a shot is at time t, held at both ends of its life */
export function shotPose(shot, t) {
  const p = shot.path; let lo = 0, hi = p.length - 1; if (t <= p[0].t) return p[0]; if (t >= p[hi].t) return p[hi];
  while (hi - lo > 1) { const m = (lo + hi) >> 1; if (p[m].t <= t) lo = m; else hi = m; }
  const a = p[lo], b = p[hi], k = (t - a.t) / (b.t - a.t); return { t, x: lerp(a.x, b.x, k), y: lerp(a.y, b.y, k), z: lerp(a.z, b.z, k), yaw: lerpA(a.yaw, b.yaw, k), pitch: lerp(a.pitch, b.pitch, k), scale: a.scale };
}
/** the effect bank that holds a shot's record: the owner's own, else an assist's (its assist file, then its main one). load(charId, assist) -> Promise<bank | null> */
export async function bankOfShot(shot, load) {
  for (const [c, a] of [[shot.char, false], ...shot.assists.flatMap((c) => [[c, true], [c, false]])]) { const b = c ? await load(c, a) : null; if (b && b.magi.has(shot.type)) return b; }
  return null;
}
