// Which way a stand-in figure faces (3D) / the 2D wedge points. The stream's own yaw is not reliable for the stand-ins
// (idle fighters often look away from their foe), so: moving (ground speed > MOVE) -> the direction of movement;
//   standing still                -> the locked-on target (the stream's target if it is a live foe, else the nearest live foe);
//   neither                       -> keep the current heading.
//   attacking (aim = true)        -> the target, even while moving (a swing points at its target), turning faster.
// The heading turns with a short exponential slerp (never snaps; a seek / first sample snaps). One FacingTracker per viewer, same code live and in replay (it only reads the samples).
const MOVE = 1.2;   // m/s
const wrap = (a) => Math.atan2(Math.sin(a), Math.cos(a));
export class FacingTracker {
  constructor() { this.s = []; }
  /** st: this fighter's sample, all: the sample's fighters, match: the match, i: index, dt: game dt (<0 / 0 = paused / seek) */
  yaw(i, st, all, match, dt, snap, aim = false) {
    const o = this.s[i] || (this.s[i] = { yaw: null, px: st.x, pz: st.z, v: 0, vx: 0, vz: 0 });
    if (dt > 0 && !snap) { const k = Math.min(1, dt * 10), vx = (st.x - o.px) / dt, vz = (st.z - o.pz) / dt; o.vx += (vx - o.vx) * k; o.vz += (vz - o.vz) * k; o.v = Math.hypot(o.vx, o.vz); }
    else if (snap) { o.vx = o.vz = o.v = 0; }
    o.px = st.x; o.pz = st.z;
    let want = null;
    const tg = (aim || !(o.v > MOVE && !st.air)) ? this.target(i, st, all, match) : null;
    if (tg) want = Math.atan2(tg.x - st.x, tg.z - st.z); else if (o.v > MOVE && !st.air) want = Math.atan2(o.vx, o.vz);
    if (o.yaw == null) o.yaw = want == null ? st.yaw : want;
    else if (want != null) o.yaw = snap ? want : wrap(o.yaw + wrap(want - o.yaw) * Math.min(1, Math.max(0, dt) * (aim ? 16 : 8)));
    return o.yaw;
  }
  target(i, st, all, match) {
    const alive = (f, j) => f && !f.out && !f.ko && j !== i && match.fighters[j].team !== match.fighters[i].team;
    const t = all[st.target]; if (alive(t, st.target)) return t;
    let best = null, bd = 1e18; all.forEach((f, j) => { if (alive(f, j)) { const d = (f.x - st.x) ** 2 + (f.z - st.z) ** 2; if (d < bd) { bd = d; best = f; } } }); return best;
  }
}
