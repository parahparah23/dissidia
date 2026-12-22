// The game's own attack effects in the 3D view, from the viewer's disc (fx/disc/fxcore.js draws them). What is shown is a pure function of the session time.
// Tick clock: session time x 60, so an effect's age is the difference of two ticks.
import * as THREE from 'three';
import { isoState, onDisc } from '../iso/state.js';
import { loadFxBank, visualOf } from '../iso/fxbank.js';
import { charIdAt } from '../chartrack.js';
import { bankOfShot, shotPose } from '../fx/shots.js';
import { SpawnedLayer } from './spawned.js';
import { runTick } from '../fx/runs.js';
import { CODE_FX, PRESS_FX, pressStage, afterIds } from '../fx/burstfx.js';
import { fxUpdate, fxDispose, projVisuals, fxInstances, fxGroupHas } from '../fx/disc/fxcore.js';

const FOE_OUT = 0x0220, FOE_IN = 0x011F, HIT_WINDOW = 0x0200, HIT_REACH = 8, HIT_LIFE = 2, BURST_LIFE = 8, AFTER_LIFE = 5;   // s an effect may outlive the script (AFTER: the burst) that started it
const TAIL = 1.5;   // seconds a shot's effect may fade after the shot ended (the slowest fade is 30 ticks; the rest is for birth effects)
const E = new THREE.Euler(0, 0, 0, 'YXZ');
/** the session time at which a run was at timeline tick T (the inverse of runTick; a hit stop counts as its first moment) */
function timeOf(run, T) {
  const p = run.samples, n = p.length - 1, end = runTick(run, run.t1 ?? p[n].t); if (T >= end) return (run.t1 ?? p[n].t) + (T - end) / 60; if (T <= p[0].mt * 2) return p[0].t - (p[0].mt * 2 - T) / 60;
  let lo = 0, hi = n; while (hi - lo > 1) { const m = (lo + hi) >> 1; if (p[m].mt * 2 < T) lo = m; else hi = m; }
  const a = p[lo], b = p[hi]; return b.mt > a.mt ? a.t + (b.t - a.t) * Math.min(1, (T / 2 - a.mt) / (b.mt - a.mt)) : b.t;
}
/** an effect the game's code moves by itself: its one bone is the place at(T) = {x, y, z, yaw} */
const placed = (ctx, at, floor) => ({ ...ctx, boneIndex: () => 0, hasBone: () => true, boneOk: (b) => b === 0, poseAt: (T) => { const p = at(T), M = new THREE.Matrix4().makeRotationY(p.yaw || 0).setPosition(p.x, floor + p.y, p.z); return { root: M, bones: [M] }; } });
export class DiscFxLayer {
  constructor(scene, renderer, session) {
    this.view = { scene, renderer, camera: null }; this.session = session; this.handled = new Set(); this.bad = new Set(); this.found = new Map(); this.list = []; this.banks = new Map(); this.hits = new WeakMap(); this.spawned = new SpawnedLayer(scene, session); this.noProps = new Set();
    this.un = onDisc(() => { this.spawned.reset(); this.found.clear(); this.bad.clear(); this.banks.clear(); this.hits = new WeakMap(); });
  }
  /** false for what began in the other space: before the burst on screen, or inside a burst that is over */
  here(t0) { return this.own ? t0 >= this.own.own0 - .1 : !this.session.bursts.some((w) => w.own0 != null && w.t1 != null && this.t >= w.t1 && t0 >= w.own0 - .1 && t0 < w.t1 - .01); }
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
    this.handled.clear(); this.list.length = 0; this.fighters = fighters; this.t = t; this.on = isoState.ready && fx !== 'off'; this.flash = fx === 'full'; if (!this.on) { if (this.spawned.live.length) this.spawned.begin(); return; }
    this.spawned.begin(); fighters.forEach((fi) => { if (fi.kind === 'iso') this.spawned.preload(fi.f.charId); }); this.noProps.clear(); this.own = this.session.burstSpace === 'own' ? this.session.ownBurst(t) : null;
    this.shots(t, yOf, low); sample.fighters.forEach((f, i) => { if (!f.out) { this.run(i, f, t, low); if (this.own && this.own.a === i) this.coded(i, t, yOf); } }); this.aftermath(t, yOf); this.objects(t, yOf, sample); this.contacts(t, yOf);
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
  /** a run of fighter i as the effects see it at time t: its timeline, its clock and the body at any tick of it; null when his disc model or bank is not there */
  runView(i, run, t, ex) {
    const fi = this.fighters[i], bank = run.char === fi.f.charId ? this.bank(run.char) : null, rig = fi.rig.active(), mi = bank ? rig.motionOf(run.script, run.motion) : null; if (mi == null) return null;
    const S = this.session, here = S.rootAt(i, this.t), dy = fi.group.position.y - (here ? here.y : 0), names = rig.c.bones.length, tl = bank.timelines.get(mi) || { ranged: [], keyed: [] }, phase = bank.phases.get(run.script);
    const tick = runTick(run, t), ended = run.t1 != null && t >= run.t1, endTick = ended ? runTick(run, run.t1) : Infinity, roots = new Map(), poses = new Map();
    const root = (T) => { const k = T >= tick - 1e-6 ? tick : T; let m = roots.get(k); if (!m) { const r = S.rootAt(i, k === tick ? t : timeOf(run, k)); m = new THREE.Matrix4().makeRotationY(r.yaw).setPosition(r.x, r.y + dy, r.z); roots.set(k, m); } return m; };
    const runs = S.runs.lists[i] || [], at = runs.indexOf(run), own = { bank, tl, tick, script: run.script, prev: (runs[at - 1] || {}).script, next: (runs[at + 1] || {}).script, ended, endTick, key: 'run' + i + ':' + run.t0, props: new Set(), pass: (f) => { const ph = (f || 0) & 0xFF, md = ((f || 0) >> 8) & 0xFF; return (!ph || phase == null || ph === phase) && (!md || md === (ex ? 2 : 1)); } };
    own.ctx = { fx: bank.fx, tick, motionName: rig.c.motions[mi].name, phase, ex, boneIndex: (n) => rig.boneIndex(n), hasBone: (n) => rig.boneIndex(n) >= 0, boneOk: (b) => b >= 0 && b < names, ownsProp: (id) => own.props.has(id) || (id < 0 && own.props.size > 0),
      poseAt: (T) => { let p = poses.get(T); if (!p) { const R = root(T); p = { root: R, bones: rig.poseAt(mi, Math.min(T, endTick) / 2).map((b) => R.clone().multiply(b)) }; poses.set(T, p); } return p; } };
    /** the tick (of this run) an object on bone `id` came out: earlier runs that already held it count */
    own.since = (id, start) => {
      if (start > 0) return start; const L = S.runs.lists[i]; let k = L.indexOf(run), since = start;
      for (; k > 0; k--) { const p = L[k - 1], pm = rig.motionOf(p.script, p.motion), ev = pm != null && p.t1 != null && L[k].t0 - p.t1 < .1 && (bank.timelines.get(pm) || tl).ranged.find((e) => (e.op === 0x075A || e.op === 0x0C65) && e.args[0] === id); if (!ev || ev.end < runTick(p, p.t1) - 2) break; since -= runTick(p, p.t1) - ev.start; if (ev.start > 0 || since < -1200) break; }
      return since;
    };
    return own;
  }
  /** what fighter i's scripts started: trails, casts, glows, weapons (projectiles come from the stream). An effect reads the body where it was at its own tick. */
  run(i, f, t, low) {
    if (!this.owns(i)) return;
    for (const run of this.session.runs.at(i, t, this.own && this.own.a === i ? BURST_LIFE : HIT_LIFE)) {
      const own = this.here(run.t0) && this.runView(i, run, t, !!f.exMode); if (!own || this.bad.has(own.key)) continue;
      if (!own.ended && this.spawned.held(own, run.char, this.list)) this.noProps.add(i); const burst = this.own && this.own.a === i; if (!burst) own.ctx.screen = null;   // (screen effects belong to the burst's own camera)
      if (burst) own.ctx.foePosAt = (T) => { const r = this.session.rootAt(this.own.b, timeOf(run, T)); return new THREE.Vector3(r.x, r.y, r.z); };
      const from = (x) => x.tick + (x.recs && x.recs[0] && x.recs[0].delay > 0 ? x.recs[0].delay : 0);   // drawn oldest first, so what comes later covers it (none of them write depth)
      for (const x of fxInstances(own.bank.fx, own.tl, own.ctx).sort((p, q) => from(p) - from(q))) {
        if (x.tick > Math.min(own.tick, own.endTick)) continue;
        if (burst && x.type === 'proj' && !(run.t1 != null && t - run.t1 > HIT_LIFE) && !this.streamed(i, own.bank.magi, x.proj, timeOf(run, x.tick))) this.list.push({ ...x, ctx: own.ctx, key: own.key, of: 'burst', i });   // (the stream rarely has a burst's shots: they fly by their record)
        if (x.type !== 'fx' || (low && !burst)) continue;   // (Low drops a move's trails and glows, never a burst's: they are the scene)
        this.list.push({ ...x, end: x.kind === 'ranged' || (x.kind === 'motion' && own.ended && x.recs[0].attach & 0x100) ? Math.min(x.end ?? Infinity, own.endTick) : x.end, ctx: own.ctx, key: own.key, of: 'run', i });
      }
    }
  }
  /** fighter i as an effect sees it on the session clock (tick = seconds x 60), whatever script he plays at that moment */
  clockView(i, t) {
    const views = new Map(), at = (T) => { const s = Math.min(T / 60, t), run = this.session.runs.at(i, s, 0).pop(); if (!run) return null; if (!views.has(run)) views.set(run, this.runView(i, run, t, true)); const v = views.get(run); return v && { v, T: runTick(run, s) }; };
    const now = at(t * 60); if (!now) return null; const c = now.v.ctx;
    return { fx: c.fx, tick: t * 60, boneIndex: c.boneIndex, hasBone: c.hasBone, boneOk: c.boneOk, poseAt: (T) => { const p = at(T) || now; return p.v.ctx.poseAt(p.T); } };
  }
  /** effects the prompt code of a burst starts (fx/burstfx.js), on the session clock: a waiting motion that loops does not start them again */
  coded(i, t, yOf) {
    const w = this.own, S = this.session, runs = (S.runs.lists[i] || []).filter((r) => r.t0 >= w.own0 - .1 && r.t0 <= t), steps = [];
    for (const r of runs) { const g = steps[steps.length - 1]; if (g && g.script === r.script) g.t1 = r.t1; else steps.push({ script: r.script, t0: r.t0, t1: r.t1 }); }
    const table = CODE_FX[charIdAt(S.match, i, t)], ctx = table && this.owns(i) && this.clockView(i, t); if (!ctx) return; const fin = steps.find((g) => g.script >= 8500);
    for (const g of steps) (table[g.script] || []).forEach(([at, id, o], idx) => {
      const t0 = g.t0 + at / 60, key = 'code' + i + ':' + g.t0 + ':' + idx, recs = ctx.fx.byId.get(id); if (t0 > t || (g.t1 != null && t0 >= g.t1) || !recs || this.bad.has(key) || (o.when && !o.when(steps.filter((x) => x.t0 < g.t0).map((x) => x.script)))) return;
      const past = Array.isArray(o.until) && steps.find((x) => x.t0 > g.t0 && o.until.includes(x.script)), end = o.to != null ? g.t0 + o.to / 60 : o.until === 'finish' ? fin && fin.t0 : Array.isArray(o.until) ? past && past.t0 + (o.late || 0) / 60 : g.t1, v = o.foe && S.rootAt(w.b, t0); if (o.sky && end != null && t >= end) return;
      this.list[o.sky ? 'unshift' : 'push']({ type: v ? 'hit' : 'fx', tick: t0 * 60, end: end == null ? null : end * 60, recs: recs.slice(0, 1), foe: v ? [v.x, v.y + 1, v.z] : null, kind: 'ranged', idx, key, of: 'code', i, ...(o.sky ? { scale: 2 } : {}), ...(o.at ? { bone: 0, ctx: placed(ctx, (T) => o.at(T - t0 * 60), yOf(0)) } : { ctx }) });
    });
  }
  /** the blasts right after a burst, back on the stage: around the burster, and where the victim stood when it began */
  aftermath(t, yOf) {
    const S = this.session; if (S.burstAt(t)) return;
    for (const w of S.bursts) {
      if (w.t1 == null || t < w.t1 || t > w.t1 + AFTER_LIFE || !this.owns(w.a)) continue; const last = (S.runs.lists[w.a] || []).filter((r) => r.t0 < w.t1 && r.script >= 8000 && r.script !== 8600).pop(), ids = last && afterIds(charIdAt(S.match, w.a, w.t1), last.script), ctx = ids && this.clockView(w.a, t); if (!ctx) continue;
      const add = (id, foe) => { const recs = ctx.fx.byId.get(id), key = 'after' + w.a + ':' + w.t1 + ':' + id; if (recs && !this.bad.has(key)) this.list.push({ type: foe ? 'hit' : 'fx', tick: w.t1 * 60, recs: recs.slice(0, 1), foe, kind: 'keyed', idx: id, key, of: 'after', i: w.a, ctx }); };
      for (const id of ids.self) add(id, null); if (w.pre) for (const id of ids.foe) add(id, [w.pre.b.x, yOf(w.pre.b.y), w.pre.b.z]);
    }
  }
  /** the stream shows this shot itself */
  streamed(i, magi, rec, t) { return this.session.shots.list.some((s) => s.owner === i && Math.abs(s.t0 - t) < .35 && magi.get(s.type) === rec); }
  /** how solid the victim of burst w is at time t: the burster's scripts fade them out and in, and it lasts until something changes it */
  foeAlpha(w, t) {
    const ev = []; for (const run of this.session.runs.lists[w.a] || []) {
      if (run.t0 < w.own0 - .1 || run.t0 > t) continue; const own = this.fighters[w.a].kind === 'iso' && this.runView(w.a, run, t, true); if (!own) continue;
      for (const e of own.tl.keyed) if ((e.op === FOE_OUT || e.op === FOE_IN) && own.pass(e.x) && e.frame <= Math.min(own.tick, own.endTick)) ev.push([timeOf(run, e.frame), e.op === FOE_IN ? 1 : -1, e.args[0] || 1, e.op === FOE_IN ? 1 : (e.args[1] || 0) / 100]);
    }
    ev.sort((a, b) => a[0] - b[0]); let a = 1; ev.forEach(([at, dir, n, goal], k) => { const step = (Math.min(t, k + 1 < ev.length ? ev[k + 1][0] : t) - at) * 60 / n; a = dir > 0 ? Math.min(Math.max(a, goal), a + step) : Math.max(Math.min(a, goal), a - step); }); return a;
  }
  /** aeons and weapons: the stream's summoned objects that have a model here need no light pillar */
  objects(t, yOf, sample) {
    const near = new Map(), ownerOf = (i, at) => { const k = i + ':' + at; if (!near.has(k)) { const run = i >= 0 && this.owns(i) && this.session.runs.at(i, at, .3).pop(); near.set(k, run ? this.runView(i, run, at, !!sample.fighters[i].exMode) : null); } return near.get(k); };
    this.spawned.streamed(t, yOf, ownerOf, this.list, this.handled);
    for (const e of sample.ents || []) if (e.kind === 3 && e.type === 65535 && this.noProps.has(e.owner)) this.handled.add(e.id);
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
    { const id = PRESS_FX[char], run = id && S.runs.at(e.src, e.t, 0).pop(); if (id && own && run && pressStage(run.script)) { const out = { fx: own.fx, recs: own.fx.byId.get(id).slice(0, 1) }; this.hits.set(e, out); return out; } }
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
      const c = this.here(e.t) && this.contactOf(e), key = 'hit' + e.t + ':' + e.dst; if (!c || this.bad.has(key)) continue;
      const once = e.dst + ':' + c.recs[0].index + ':' + Math.round(e.t * 10); if (seen.has(once)) continue; seen.add(once);   // the BRV and the HP part of one hit
      const v = this.session.rootAt(e.dst, e.t), a = this.session.rootAt(e.src, e.t); if (!v || !a) continue;
      const root = new THREE.Matrix4().makeRotationY(a.yaw).setPosition(a.x, yOf(a.y), a.z), pose = { root, bones: [] }, foe = [v.x, yOf(v.y) + 1, v.z];
      this.list.push({ type: 'hit', tick: Math.round(e.t * 60), recs: c.recs, foe, key, of: 'hit', dst: e.dst, ctx: { fx: c.fx, tick: t * 60, poseAt: () => pose, boneIndex: () => -1, boneOk: () => false } });
    }
  }
  shots(t, yOf, low) {
    for (const shot of this.session.shots.at(t, TAIL)) {
      const r = this.here(shot.t0) && this.look(shot); if (!r || this.bad.has(shot.key)) { this.handled.delete(shot.id); continue; }   // (a newer shot may reuse the id)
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
    for (const inst of fxUpdate(this.view, this.list, { flash: this.flash, screen: this.flash ? this.screen : null })) this.bad.add(inst.key);   // the stand-in takes over from the next frame on
  }
  dispose() { this.un(); this.spawned.reset(); fxDispose(this.view); }
}
