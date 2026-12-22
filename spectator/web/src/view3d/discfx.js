// The game's own attack effects in the 3D view, from the viewer's disc (fx/disc/fxcore.js draws them). What is shown is a pure function of the session time.
// Tick clock: session time x 60, so an effect's age is the difference of two ticks.
import * as THREE from 'three';
import { isoState, onDisc } from '../iso/state.js';
import { loadFxBank, visualOf } from '../iso/fxbank.js';
import { bankOfShot, shotPose } from '../fx/shots.js';
import { fxUpdate, fxDispose, projVisuals } from '../fx/disc/fxcore.js';

const TAIL = 1.5;   // seconds a shot's effect may fade after the shot ended (the slowest fade is 30 ticks; the rest is for birth effects)
const E = new THREE.Euler(0, 0, 0, 'YXZ');
export class DiscFxLayer {
  constructor(scene, renderer, session) {
    this.view = { scene, renderer, camera: null }; this.session = session; this.handled = new Set(); this.bad = new Set(); this.found = new Map(); this.list = [];
    this.un = onDisc(() => { this.found.clear(); this.bad.clear(); });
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
  plan(t, yOf, { fx = 'full', low = false } = {}) {
    this.handled.clear(); this.list.length = 0; this.flash = fx === 'full'; if (!isoState.ready || fx === 'off') return;
    this.shots(t, yOf, low);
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
