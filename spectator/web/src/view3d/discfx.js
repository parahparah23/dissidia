// The game's own attack effects in the 3D view, from the viewer's disc (fx/disc/fxcore.js draws them). What is shown is a pure function of the session time.
// Tick clock: session time x 60, so an effect's age is the difference of two ticks.
import * as THREE from 'three';
import { isoState, onDisc } from '../iso/state.js';
import { loadFxBank, visualOf } from '../iso/fxbank.js';
import { charIdAt } from '../chartrack.js';
import { bankOfShot, shotPose } from '../fx/shots.js';
import { runTick } from '../fx/runs.js';
import { fxUpdate, fxDispose, projVisuals, fxInstances, fxGroupHas, FX_ROOT_BONE } from '../fx/disc/fxcore.js';

const HIT_WINDOW = 0x0200, HIT_REACH = 8, HIT_LIFE = 2;
const TAIL = 1.5;   // seconds a shot's effect may fade after the shot ended (the slowest fade is 30 ticks; the rest is for birth effects)
const E = new THREE.Euler(0, 0, 0, 'YXZ');
/** the session time at which a run was at timeline tick T (the inverse of runTick; a hit stop counts as its first moment) */
function timeOf(run, T) {
  const p = run.samples, n = p.length - 1, end = runTick(run, run.t1 ?? p[n].t); if (T >= end) return (run.t1 ?? p[n].t) + (T - end) / 60; if (T <= p[0].mt * 2) return p[0].t - (p[0].mt * 2 - T) / 60;
  let lo = 0, hi = n; while (hi - lo > 1) { const m = (lo + hi) >> 1; if (p[m].mt * 2 < T) lo = m; else hi = m; }
  const a = p[lo], b = p[hi]; return b.mt > a.mt ? a.t + (b.t - a.t) * Math.min(1, (T / 2 - a.mt) / (b.mt - a.mt)) : b.t;
}
export class DiscFxLayer {
  constructor(scene, renderer, session) {
    this.view = { scene, renderer, camera: null }; this.session = session; this.handled = new Set(); this.bad = new Set(); this.found = new Map(); this.list = []; this.banks = new Map(); this.hits = new WeakMap();
    this.un = onDisc(() => { this.found.clear(); this.bad.clear(); this.banks.clear(); this.hits = new WeakMap(); });
  }
  /** a shot's record: undefined while loading, null when no bank has it, else {bank, rec, recs} */
  look(shot) {
    const k = `${shot.char}:${shot.assists}:${shot.type}`; if (this.found.has(k)) return this.found.get(k); this.found.set(k, undefined);
    const p = bankOfShot(shot, loadFxBank).then((bank) => (bank ? { bank, kind: visualOf(bank, shot.type), recs: bank.fx ? projVisuals(bank.fx, bank.magi.get(shot.type)) : [] } : null)).catch((e) => { console.warn('effect lookup failed', k, e); return null; });
    p.then((r) => { if (this.found.has(k)) this.found.set(k, r); }); return undefined;
  }
  /** 'visible' | 'hidden' | 'unknown' */
  async kindOf(shot) { const b = await bankOfShot(shot, loadFxBank); return b ? visualOf(b, shot.type) : 'unknown'; }
  /** what to draw at session time t; `handled` = the stream objects that need no stand-in. yOf(y) = the scene height of a stream height */
  plan(t, yOf, { fx = 'full', low = false, sample, fighters } = {}) {
    this.handled.clear(); this.list.length = 0; this.fighters = fighters; this.t = t; this.on = isoState.ready && fx !== 'off'; this.flash = fx === 'full'; if (!this.on) return;
    this.shots(t, yOf, low); sample.fighters.forEach((f, i) => { if (!f.out && !low) this.run(i, f, t); }); this.contacts(t, yOf);
  }
  /** a character's effect bank: undefined while loading, null when there is none */
  bank(char) {
    if (this.banks.has(char)) return this.banks.get(char); this.banks.set(char, undefined); const B = this.banks;
    loadFxBank(char).then((b) => { if (B.has(char)) B.set(char, b && b.fx ? b : null); }); return undefined;
  }
  ready(char) { return !!this.bank(char); }
  /** true when the disc's effects show fighter i's moves, so the generic ones stay away */
  owns(i) { const fi = this.fighters && this.fighters[i]; return !!(this.on && fi && fi.kind === 'iso' && this.ready(fi.f.charId)); }
  /** a contact effect just started on fighter i */
  hitOn(i) { return !!this.on && this.eventsNear((this.t || 0) + .1, .3).some((e) => e.dst === i && this.contactOf(e)); }
  /** hit events of the last `keep` seconds before t */
  eventsNear(t, keep) {
    const L = this.session.eventLog; let lo = 0, hi = L.length; while (lo < hi) { const m = (lo + hi) >> 1; if (L[m].t <= t) lo = m + 1; else hi = m; }
    const out = []; for (let k = lo - 1; k >= 0 && L[k].t > t - keep; k--) if (L[k].k === 'hit' && L[k].src >= 0) out.push(L[k]); return out;
  }
  /** what fighter i's scripts started: trails, casts, glows (projectiles come from the stream). An effect reads the body where it was at its own tick. */
  run(i, f, t) {
    const fi = this.fighters[i]; if (!this.owns(i)) return; const rig = fi.rig.active(), here = this.session.rootAt(i, t), dy = fi.group.position.y - (here ? here.y : 0), names = rig.c.bones.length;
    for (const run of this.session.runs.at(i, t, HIT_LIFE)) {
      if (run.char !== fi.f.charId) continue; const bank = this.bank(run.char), mi = bank && rig.motionOf(run.script, run.motion); if (!bank || mi == null) continue;
      const key = 'run' + i + ':' + run.t0; if (this.bad.has(key)) continue;
      const tick = runTick(run, t), endTick = run.t1 == null ? Infinity : runTick(run, run.t1), tl = bank.timelines.get(mi) || { ranged: [], keyed: [] }, roots = new Map();
      const root = (T) => { const k = T >= tick - 1e-6 ? tick : T; let m = roots.get(k); if (!m) { const r = this.session.rootAt(i, k === tick ? t : timeOf(run, k)); m = new THREE.Matrix4().makeRotationY(r.yaw).setPosition(r.x, r.y + dy, r.z); roots.set(k, m); } return m; };
      const ctx = { fx: bank.fx, tick, motionName: rig.c.motions[mi].name, phase: bank.phases.get(run.script), ex: !!f.exMode, boneIndex: (n) => (n === 'root' ? FX_ROOT_BONE : rig.boneIndex(n)), hasBone: (n) => n === 'root' || rig.boneIndex(n) >= 0, boneOk: (b) => b >= 0 && b < names };
      const poses = new Map(); ctx.poseAt = (T) => { let p = poses.get(T); if (!p) { const R = root(T); p = { root: R, bones: rig.poseAt(mi, Math.min(T, endTick) / 2).map((b) => R.clone().multiply(b)) }; poses.set(T, p); } return p; };
      for (const x of fxInstances(bank.fx, tl, ctx)) {
        if (x.type !== 'fx' || x.tick > Math.min(tick, endTick)) continue;
        if (x.kind === 'ranged') x.end = Math.min(x.end ?? Infinity, endTick);
        this.list.push({ ...x, ctx, key, of: 'run', i });
      }
    }
  }
  /** the contact effect of a hit event: undefined while its bank loads, null when none is known, else {fx, recs} */
  contactOf(e) {
    if (this.hits.has(e)) return this.hits.get(e); const S = this.session, v = S.rootAt(e.dst, e.t), char = charIdAt(S.match, e.src, e.t), own = this.bank(char); let bank = null, id = null;
    let best = HIT_REACH;
    for (const s of S.shots.at(e.t, .35)) {
      if (s.owner !== e.src || !v) continue; const d = Math.min(...[0, .07, .14, .21].map((k) => { const p = shotPose(s, e.t - k); return Math.hypot(p.x - v.x, p.y - v.y - 1, p.z - v.z); })) - s.path[0].scale / 32; if (d > best) continue;   // (the nearest shot; it often ends some ticks before the event arrives, and wide blasts hit from metres away)
      const r = this.look(s); if (r === undefined) return undefined; const a = r ? r.bank.magi.get(s.type).atkp : 0xFFFF; if (a !== 0xFFFF && r.bank.hits.has(a)) { bank = r.bank; id = a; best = d; }
    }
    if (own === undefined) return undefined;
    if (id == null && own) for (const run of S.runs.at(e.src, e.t, .2)) {
      const mi = own.map.get(run.motion) ?? own.map.get(run.script), tl = own.timelines.get(mi), T = runTick(run, e.t); if (!tl) continue;
      for (const r of tl.ranged) if (r.op === HIT_WINDOW && r.start <= T + 4 && r.end >= T - 12 && own.hits.has(r.args[0])) { bank = own; id = r.args[0]; }   // (the event comes some ticks after the contact)
    }
    const h = bank && bank.fx && bank.hits.get(id), bit = h ? h.hit_effect_bit : 0, grp = bit ? bank.fx.fepa.filter((r) => !r.trig && fxGroupHas(r, bit)) : [], contact = grp.filter((r) => r.kinds & 1), recs = (contact.length ? contact : grp).slice(0, 2);
    const out = recs.length ? { fx: bank.fx, recs } : null; this.hits.set(e, out); return out;
  }
  contacts(t, yOf) {
    const seen = new Set();
    for (const e of this.eventsNear(t, HIT_LIFE)) {
      const c = this.contactOf(e), key = 'hit' + e.t + ':' + e.dst; if (!c || this.bad.has(key)) continue;
      const once = e.dst + ':' + c.recs[0].index + ':' + Math.round(e.t * 10); if (seen.has(once)) continue; seen.add(once);   // the BRV and the HP part of one hit
      const v = this.session.rootAt(e.dst, e.t), a = this.session.rootAt(e.src, e.t); if (!v || !a) continue;
      const root = new THREE.Matrix4().makeRotationY(a.yaw).setPosition(a.x, yOf(a.y), a.z), pose = { root, bones: [] }, foe = [v.x, yOf(v.y) + 1, v.z];
      this.list.push({ type: 'hit', tick: Math.round(e.t * 60), recs: c.recs, foe, key, of: 'hit', dst: e.dst, ctx: { fx: c.fx, tick: t * 60, poseAt: () => pose, boneIndex: () => -1, boneOk: () => false } });
    }
  }
  shots(t, yOf, low) {
    for (const shot of this.session.shots.at(t, TAIL)) {
      const r = this.look(shot); if (!r || this.bad.has(shot.key)) { this.handled.delete(shot.id); continue; }   // (a newer shot may reuse the id)
      if (t < (shot.t1 ?? Infinity) + .5) this.handled.add(shot.id);   // (its last ticks are streamed without a record)
      const recs = low ? r.recs.filter((x) => !x._once) : r.recs; if (!recs.length) continue;
      const t0 = Math.round(shot.t0 * 60), now = shotPose(shot, t), cache = new Map();
      const at = (T) => { let m = cache.get(T); if (!m) { const p = shotPose(shot, T / 60); m = new THREE.Matrix4().makeRotationFromEuler(E.set(-p.pitch, p.yaw, 0)).setPosition(p.x, yOf(p.y), p.z); cache.set(T, m); } return m; };
      this.list.push({ type: 'proj', tick: t0, proj: r.bank.magi.get(shot.type), recs, scale: (now.scale || 32) / 32, key: shot.key,
        simShot: { life: shot.t1 == null ? Infinity : Math.round((shot.t1 - shot.t0) * 60), at }, ctx: { fx: r.bank.fx, tick: t * 60, poseAt: (T) => ({ root: at(T), bones: [] }), boneIndex: () => -1, boneOk: () => false } });
    }
  }
  draw(camera) {
    this.view.camera = camera; if (!this.list.length && !this.view.fxv) return;
    for (const inst of fxUpdate(this.view, this.list, { flash: this.flash })) this.bad.add(inst.key);   // the stand-in takes over from the next frame on
  }
  dispose() { this.un(); fxDispose(this.view); }
}
