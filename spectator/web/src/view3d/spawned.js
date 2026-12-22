// Objects a move spawns: Yuna's aeons, Gilgamesh's and Bartz's weapons, with their own model, motion and effects from the viewer's disc
// (psprecomp/games/dissidia/docs/spawned-objects.md). An object that plays a script is in the stream with its place; a weapon without one hangs on
// the bone its owner's timeline names. Gilgamesh's random weapon is not in the stream: the row the event names is shown.
import * as THREE from 'three';
import { isoGet } from '../iso/isofs.js';
import { arcRead, mpkNamed, DV } from '../iso/objx.js';
import { loadBankFile } from '../iso/fxbank.js';
import { createObjectRig } from '../iso/rigs.js';
import { shotPose } from '../fx/shots.js';
import { fxInstances } from '../fx/disc/fxcore.js';
import { codeHeld } from '../fx/burstfx.js';

const POINT_DOWN = new THREE.Matrix4().makeRotationZ(-Math.PI / 2);   // (a sword that hangs in the air: the blade towards the ground)
const HOLD = 0x075A, SUMMON = 0x0C65, PROP_FX = 0x055F, OWNER_FX = 0x0335, NONE = 65535, FADE = 10;
/** rows of the battle table 'wpnp' (main.bin): what each spawn event stands for -> {rows: [{char, stem, script, effect}]} */
export async function loadSpawnTables() {
  const main = mpkNamed(await isoGet('general_archive/main/main.bin')), wp = arcRead(main['battle.bin']).find((e) => e.tag === 'wpnp').data, d = DV(wp), oe = main['objentry.bin'], od = DV(oe), stems = new Map();
  for (let i = 0, n = od.getUint32(4, true); i < n; i++) { const o = 8 + 0x44 * i; let s = ''; for (let k = o + 0x34; k < o + 0x44 && oe[k]; k++) s += String.fromCharCode(oe[k]); stems.set(od.getUint16(o, true), s.toLowerCase()); }
  return { rows: Array.from({ length: d.getUint32(4, true) }, (_, i) => { const o = 8 + 0x3C * i; return { char: d.getUint16(o + 4, true), stem: stems.get(d.getUint16(o + 8, true)) || null, script: d.getInt16(o + 0x1C, true), effect: d.getInt16(o + 0x22, true) }; }) };
}
const eventsOf = (tl) => tl.ranged.filter((e) => e.op === HOLD || e.op === SUMMON);

export class SpawnedLayer {
  constructor(scene, session) { this.scene = scene; this.session = session; this.pool = new Map(); this.banks = new Map(); this.live = []; this.tables = null; this.busy = 0; this.loaded = new Set(); }
  reset() { for (const a of this.pool.values()) for (const r of a) if (r.rig) this.drop(r.rig); this.pool.clear(); this.banks.clear(); this.live = []; this.tables = null; this._asked = false; this.loaded = new Set(); }
  drop(rig) { this.scene.remove(rig.object); rig.dispose(); }
  wait(p) { this.busy++; return p.finally(() => { this.busy--; }); }
  /** the n-th copy of an object's model, null while it loads */
  body(stem, n) {
    const a = this.pool.get(stem) || []; this.pool.set(stem, a);
    if (!a[n]) { const slot = a[n] = { rig: null }; this.wait(createObjectRig(stem)).then((r) => { if (this.pool.get(stem) !== a) return r.dispose(); slot.rig = r; r.object.matrixAutoUpdate = false; r.object.visible = false; r.mats = new Set(); r.object.traverse((m) => { if (m.material) [].concat(m.material).forEach((x) => r.mats.add(x)); }); this.scene.add(r.object); }).catch((e) => console.warn('object model failed', stem, e)); }
    return a[n].rig;
  }
  bank(stem) { if (!this.banks.has(stem)) { this.banks.set(stem, null); this.wait(loadBankFile(`obj/${stem}.objx`)).then((b) => this.banks.set(stem, b)).catch((e) => console.warn('object effects failed', stem, e)); } return this.banks.get(stem); }
  /** loads every object a character can call, so none of them comes late */
  preload(char) {
    if (this.loaded.has(char) || !this.tables) return; this.loaded.add(char);
    for (const stem of new Set(this.tables.rows.filter((r) => r.char === char && r.stem).map((r) => r.stem))) { this.body(stem, 0); this.bank(stem); }
  }
  begin() {
    if (!this._asked) { this._asked = true; this.wait(loadSpawnTables()).then((t) => { this.tables = t; }).catch((e) => console.warn('no spawn table', e)); }
    for (const x of this.live) x.rig.object.visible = false; this.live = []; this.count = new Map();
  }
  show(stem, M, script, mt, alpha) {
    const n = this.count.get(stem) || 0; this.count.set(stem, n + 1); const rig = this.body(stem, n); if (!rig) return null;
    rig.object.matrix.copy(M); rig.pose({ script, motion: -1, mt: mt / 2 }); rig.object.visible = alpha > .01;
    const clear = alpha < .99; for (const m of rig.mats) { if (m.transparent !== clear) { m.transparent = clear; m.needsUpdate = true; } m.opacity = alpha; m.depthWrite = !clear; m.alphaTest = .35 * alpha; }
    const it = { stem, rig }; this.live.push(it); return it;
  }
  /** the table row of a streamed object: its owner's row with that script, told apart by what the owner's timeline spawns at that time */
  rowOf(char, script, owner, nth) {
    let rows = this.tables.rows.filter((r) => r.char === char && r.stem && r.script === script); if (rows.length < 2) return rows[0] || null;
    if (owner) { const near = eventsOf(owner.tl).filter((e) => e.start <= owner.tick + 6 && e.end >= owner.tick - 24).map((e) => this.tables.rows[e.args[1]]), named = near.filter((r) => rows.includes(r)); if (named.length) rows = [...new Set(named)]; }
    return rows[Math.min(nth, rows.length - 1)];
  }
  /** objects of the stream that play a script (aeons). ownerOf(i, t) -> the owner's run at that time ({tl, tick, bank}) */
  streamed(t, yOf, ownerOf, out, handled) {
    if (!this.tables) return; const spawns = this.session.spawns.at(t, FADE / 60), nth = new Map();
    for (const s of spawns) {
      if (s.type === NONE) continue; const own = ownerOf(s.owner, s.t0 + .05), k = s.owner + ':' + s.type, n = nth.get(k) || 0; nth.set(k, n + 1);
      s.row = s.row || (own ? this.rowOf(s.char, s.type, own, n) : null); const row = s.row; if (!row) continue;
      const over = s.t1 != null && t >= s.t1, near = (x) => x !== s && x.id === s.id, from = spawns.some((x) => near(x) && x.t1 != null && Math.abs(x.t1 - s.t0) < .1), next = over && spawns.some((x) => near(x) && Math.abs(x.t0 - s.t1) < .1); if (next) continue;
      const tick = (t - s.t0) * 60, alpha = Math.min(1, from ? 1 : (tick + 2) / FADE, over ? 1 - (t - s.t1) * 60 / FADE : 1);
      const root = (T) => { const p = shotPose(s, s.t0 + T / 60); return new THREE.Matrix4().makeRotationY(p.yaw).setPosition(p.x, yOf(p.y), p.z); };
      const it = this.show(row.stem, root(tick), row.script, tick, alpha), b = this.bank(row.stem); if (it) handled.add(s.id); if (!it || !b) continue;   // (no model: the stand-in stays)
      const rig = it.rig, mi = rig.motionOf(row.script, -1); if (mi == null) continue; const tl = b.timelines.get(mi), poses = new Map();
      const ctx = { fx: b.fx, tick, boneIndex: (q) => rig.boneIndex(q), hasBone: (q) => rig.boneIndex(q) >= 0, boneOk: (q) => q >= 0 && q < rig.c.bones.length, poseAt: (T) => { let p = poses.get(T); if (!p) { const R = root(T); p = { root: R, bones: rig.poseAt(mi, T / 2).map((m) => R.clone().multiply(m)) }; poses.set(T, p); } return p; } };
      const add = (x) => out.push({ ...x, of: 'spawn', key: 'spawn' + s.key }), end = s.t1 == null ? Infinity : (s.t1 - s.t0) * 60;
      if (b.fx && row.effect >= 0 && b.fx.byId.has(row.effect)) add({ type: 'fx', tick: 0, recs: b.fx.byId.get(row.effect), kind: 'spawn', idx: 0, ctx });
      if (b.fx && tl) for (const x of fxInstances(b.fx, tl, ctx)) if (x.type === 'fx' && x.tick <= end) add({ ...x, end: x.kind === 'ranged' ? Math.min(x.end ?? Infinity, end) : x.end, ctx });
      const oc = own && { ...ctx, fx: own.bank.fx }; if (oc && tl) for (const e of tl.keyed) { const recs = e.op === OWNER_FX && e.frame <= end && oc.fx.byId.get(e.args[0]); if (recs) add({ type: 'fx', tick: e.frame, recs: recs.slice(0, 1), life: e.args[1] > 0 ? e.args[1] : null, bone: e.args[2] || 0, kind: 'keyed', idx: 0, ctx: oc }); }
    }
  }
  /** weapons in the hands of a fighter: `own` = his run as the effects see it. True when his objects need no stand-in */
  held(own, char, out) {
    if (!this.tables || !this.tables.rows.some((r) => r.char === char && r.stem && r.script <= 0)) return false;
    const { ctx, tl, tick, endTick } = own; own.props = new Set(); let all = true;
    const coded = codeHeld(char, own.script, own).map(([bone, row, high]) => ({ high, op: HOLD, start: 0, end: NONE, pad: 0, args: [bone, row, 0, 0, 0, 0], since: own.script === 8101 ? 0 : -999 }));   // (they appear with 8101)
    [...eventsOf(tl), ...coded].forEach((e, idx) => {
      const [id, ri, , release, fin, fout] = e.args, row = this.tables.rows[ri]; if (!row || !row.stem || row.script > 0 || !own.pass(e.pad)) return;
      const end = Math.min(e.end === NONE ? Infinity : e.end, endTick); if (tick < e.start || tick >= end + (own.ended ? 0 : fout || 0)) return;
      const local = new THREE.Matrix4(); if (e.op === SUMMON) local.makeTranslation(e.args[6], e.args[7], e.args[8]);
      const M = (T) => { if (e.high) { const R = ctx.poseAt(T).root.elements; return POINT_DOWN.clone().setPosition(R[12], R[13] - 1.2 + e.high(T), R[14] + .5); } const p = ctx.poseAt(release > 0 ? Math.min(T, e.start + 1) : T), m = (e.op === SUMMON && e.args[9]) || (id & 0x4000) || !p.bones[id] ? p.root : p.bones[id]; const pos = new THREE.Vector3(), q = new THREE.Quaternion(), s = new THREE.Vector3(); m.decompose(pos, q, s); return new THREE.Matrix4().compose(pos, q, s.setScalar(1)).multiply(local); };
      const since = e.since ?? own.since(id, e.start), alpha = Math.min(1, since === e.start && fin > 0 ? (tick - e.start) / fin : 1, tick >= end && fout > 0 ? 1 - (tick - end) / fout : 1);
      const it = this.show(row.stem, M(tick), 0, 0, alpha), b = this.bank(row.stem); if (!it) all = false; if (!it || !b || !b.fx) return; own.props.add(id); const rig = it.rig;
      const rest = rig.view.bones.map((o) => { o.updateWorldMatrix(true, false); return new THREE.Matrix4().copy(rig.object.matrixWorld).invert().multiply(o.matrixWorld); }), poses = new Map();
      const mine = { fx: b.fx, tick, boneIndex: (q) => rig.boneIndex(q), boneOk: (q) => q >= 0 && q < rest.length, poseAt: (T) => { let p = poses.get(T); if (!p) { const R = M(T); p = { root: R, bones: rest.map((m) => R.clone().multiply(m)) }; poses.set(T, p); } return p; } };
      const add = (x) => out.push({ ...x, of: 'spawn', key: own.key + ':w' + idx, ctx: mine });
      if (row.effect >= 0 && b.fx.byId.has(row.effect)) add({ type: 'fx', tick: since, recs: b.fx.byId.get(row.effect), kind: 'spawn', idx: 0, end });
      for (const x of tl.ranged) {   // trails the owner's timeline plays on the weapon: records of the weapon's own bank
        if (x.op !== PROP_FX || !own.pass(x.pad) || !(x.args[4] === id || x.args[4] < 0)) continue;
        const recs = (b.fx.byId.get(x.args[1]) || []).filter((r) => r.trig === 0 && ((r.keys >>> (x.args[2] || 0)) & 1)), on = recs.filter((r) => rig.boneIndex(r.bone) >= 0), pick = (on.length ? on : recs).slice(0, 1);
        if (pick.length) add({ type: 'fx', tick: x.start, end: Math.min(x.end === NONE ? Infinity : x.end, endTick), recs: pick, kind: 'ranged', idx: 0, scale: x.args[3] > 0 ? x.args[3] : 1, trail: true });
      }
    });
    return all;
  }
}
