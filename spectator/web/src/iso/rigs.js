// Real character rigs from the viewer's own ISO: GMO model + skeleton animations + the moveset's script -> motion table.
// Everything is decoded in the browser from Blob.slice reads; nothing is uploaded or stored (only kept in memory for the session).
import * as THREE from 'three';
import { ISO, isoHas, isoGet } from './isofs.js';
import { parseGMO, buildCharacter, poseMotion, poseBind } from './gmo.js';
import { charCode, scriptClass, isAttackScript } from '../protocol.js';
import { arcRead, motionMapOf as scriptMotions } from './objx.js';
import { weaponTimelines, scriptPhases, restParts, visibleBones, bodyPart, keptSwitches } from './weaponvis.js';

const COSTUME = ['zako', '1p', '2p', '3p'];   // protocol costume: 0 = manikin, 1..3 outfits
const parsed = new Map();   // key -> Promise<{gmo, map}>

const motionMapOf = (objx) => scriptMotions(arcRead(objx)).map;
export function rigAvailable(charId, costume = 0) {
  const code = charCode(charId); if (!code || !ISO.index) return false;
  return isoHas(`obj/p_${code}_${COSTUME[costume] ?? '1p'}.gmo`) || isoHas(`obj/p_${code}_1p.gmo`);
}
function load(charId, costume, assist) {
  const code = charCode(charId); let cs = COSTUME[costume] ?? '1p';
  if (!isoHas(`obj/p_${code}_${cs}.gmo`)) cs = '1p';
  const key = code + cs + (assist ? ':a' : '');
  if (!parsed.has(key)) parsed.set(key, (async () => {
    const raw = await isoGet(`obj/p_${code}_${cs}.gmo`), gmo = parseGMO(raw);
    const objx = isoHas(`obj/p_${code}.objx`) ? await isoGet(`obj/p_${code}.objx`) : null, map = objx ? motionMapOf(objx) : new Map();
    const tl = objx ? weaponTimelines(objx) : new Map(), phases = objx ? scriptPhases(objx) : new Map();   // which weapon parts are drawn (iso/weaponvis.js)
    if (assist && isoHas(`obj/p_${code}_a.objx`)) for (const [script, motion] of motionMapOf(await isoGet(`obj/p_${code}_a.objx`))) map.set(script, motion);   // an assist's own scripts
    const data = { gmo, map, tl, phases, charId };
    if (gmo.slots > 1 && !assist) data.alts = Array.from({ length: gmo.slots - 1 }, (_, k) => ({ ...data, gmo: parseGMO(raw, k + 1) }));   // model slots 1..: the EX Mode / second form bodies (Cecil's Paladin, Terra's Esper, Onion Knight's Ninja and Sage)
    return data;
  })());
  return parsed.get(key);
}

const JOB = { 8000: 1, 8101: 1, 8103: 1, 8500: 1, 8001: 2, 8102: 2, 8104: 2, 8501: 2 };   // Onion Knight's burst scripts: 1 = Ninja, 2 = Sage

export class IsoRig {
  constructor(data, scene) {
    this.c = data.gmo; this.map = data.map; this.group = new THREE.Group(); this.tl = data.tl || new Map(); this.phases = data.phases || new Map();
    this.view = { scene: this.group, root: null, bones: null };
    buildCharacter(this.c, this.view);
    this.object = this.group; this.charId = data.charId; this.mi = -1; this.fallback = this.find(0);
    this.idle = this.map.get(1) ?? this.map.get(10) ?? 0; this.run = this.map.get(2) ?? this.idle;
    this.loops = new Set([this.idle, this.run]);
    const pm0 = this.view.partMeshes && this.view.partMeshes[bodyPart(this.c)], box = new THREE.Box3().setFromObject(pm0 ? pm0.mesh : this.group); this.height = box.max.y - box.min.y || 1.8;   // the body only: hidden weapon parts must not make a fighter look taller
    this.lastScript = -1; this.rest = restParts(this.c, this.tl, data.charId);
    this.showParts({ script: 1, motion: -1 }, -1, 0);
    this.altData = data.alts || null; this.alts = [];
  }
  /** draw only the parts the game draws: rest weapon(s), switched by the playing motion's show / hide events */
  showParts(s, mi, f) {
    const vis = visibleBones(this.rest, this.tl, mi, f, { ex: !!s.exMode, form: this.charId === 7 ? !!s.form : !!s.exMode, phase: this.phases.get(s.script) || 0, kept: keptSwitches(this.tl, this.map, s.script) });
    for (const p of this.rest.parts) { const pm = this.view.partMeshes && this.view.partMeshes[p.pi]; if (pm) pm.mesh.visible = vis.has(p.bone); }
  }
  /** the model slot the stream's state asks for: Cecil by his form (EX Mode does not change it), Onion Knight by his job (the stream names it only through his burst's scripts), the others by EX Mode */
  slotOf(s) {
    if (this.charId === 7) return s.form ? 1 : 0; if (!s.exMode) { this.job = 1; return 0; }
    if (this.charId === 5) this.job = JOB[s.script] || this.job || 1; return this.charId === 5 ? this.job : 1;
  }
  /** body n (0 or false = the normal one, true = 1), built the first time it is needed; only that one is visible */
  slot(n) {
    n = Number(n); if (!this.altData || n > this.altData.length) return this;
    if (n && !this.alts[n]) { this.alts[n] = new IsoRig(this.altData[n - 1]); this.group.add(this.alts[n].group); }
    this.alts.forEach((r, k) => { r.group.visible = k === n; }); this.alt = n ? this.alts[n] : null;
    if (this.view.root) this.view.root.visible = !this.alt;
    return this.alt || this;
  }
  find(i) { return this.c.motions[i] ? i : 0; }
  /** the animations the character's attack scripts play (distinct GMO motions), for a figure that shows off */
  attackMotions() { return [...new Set([...this.map].filter(([id, mi]) => isAttackScript(id, true) && this.c.motions[mi] && !this.loops.has(mi)).map(([, mi]) => mi))]; }
  /** frame `f` of GMO motion `mi` (held on its last frame) */
  playMotion(mi, f, exMode = false) {
    if (this.altData) { const r = this.slot(!!exMode); if (r !== this) { r.playMotion(mi, f, true); this.mi = r.mi; this.mf = r.mf; return; } }
    const m = this.c.motions[mi], k = Math.min(f, Math.max(1, m.end - m.start)); poseMotion(this.c, this.view, mi, m.start + k);
    this.showParts({ script: this.scriptOf(mi), motion: -1, exMode, form: exMode }, mi, k); this.mi = mi; this.mf = k;
  }
  /** the script that plays GMO motion `mi` (its weapon show / hide events are filtered by that script's phase) */
  scriptOf(mi) { if (!this._so) { this._so = new Map(); for (const [sc, m] of this.map) if (!this._so.has(m)) this._so.set(m, sc); } return this._so.get(mi) ?? 1; }
  /** the body on screen now (the EX Mode / second form when it shows) */
  active() { return this.alt || this; }
  boneIndex(name) { if (!this._bi) { this._bi = new Map(); this.c.bones.forEach((b, i) => { if (!this._bi.has(b.name)) this._bi.set(b.name, i); }); } return this._bi.get(name) ?? -1; }
  /** the GMO motion of a script / motion id of the stream, null when the character has none */
  motionOf(script, motion) { const mi = motion >= 0 && motion !== 65535 && this.map.has(motion) ? this.map.get(motion) : this.map.get(script); return mi != null && this.c.motions[mi] ? mi : null; }
  /** every bone's matrix (relative to the figure) at frame `f` of motion `mi`, without touching the figure; whole and half frames are cached */
  poseAt(mi, f) {
    const m = this.c.motions[mi], len = Math.max(1, m.end - m.start), fr = m.start + (this.loops.has(mi) ? Math.max(0, f) % len : Math.min(Math.max(0, f), len)), k = mi * 1e5 + fr, keep = Number.isInteger(fr * 2), C = this._poses || (this._poses = new Map());
    if (C.has(k)) return C.get(k);
    if (!this._ghost) this._ghost = { bones: this.view.bones.map((b) => { const o = new THREE.Object3D(), l = b.userData.bindLocal; o.position.copy(l.p); o.quaternion.copy(l.q); o.scale.copy(l.s); return o; }) };
    poseMotion(this.c, this._ghost, mi, fr); const out = [];
    this._ghost.bones.forEach((o, i) => { o.updateMatrix(); const p = this.c.bones[i].parent; out.push(p >= 0 ? out[p].clone().multiply(o.matrix) : o.matrix.clone()); });
    if (keep) { C.set(k, out); if (C.size > 240) C.delete(C.keys().next().value); } return out;
  }
  /** Pose from the stream's script id and motion time (animation frames). */
  pose(s) {
    if (this.altData) { const r = this.slot(this.slotOf(s)); if (r !== this) { r.pose(s); this.mi = r.mi; this.mf = r.mf; return; } }
    // the stream's motion is a motion ID: the character's motion table (kind 7) gives the GMO animation; the script's own row is the fallback
    let mi = this.motionOf(s.script, s.motion);
    if (mi == null) { const cls = scriptClass(s.script, s.motion != null && s.motion >= 0 && s.motion !== 65535); mi = cls === 'run' ? this.run : this.idle; this.misses = (this.misses || 0) + (cls === 'attack' ? 1 : 0); }
    const m = this.c.motions[mi]; if (!m) { this.showParts(s, -1, 0); return poseBind(this.view); }
    const len = Math.max(1, m.end - m.start), loop = this.loops.has(mi) || scriptClass(s.script) === 'guard' || scriptClass(s.script) === 'air';
    let f = s.mt; f = loop ? f % len : Math.min(f, len);
    poseMotion(this.c, this.view, mi, m.start + f); this.showParts(s, mi, f); this.mi = mi; this.mf = f;   // (what plays: tests / the debug page)
  }
  dispose() {
    this.group.traverse((o) => { if (o.geometry) o.geometry.dispose(); if (o.material) { (Array.isArray(o.material) ? o.material : [o.material]).forEach((mt) => { if (mt.map) mt.map.dispose(); mt.dispose(); }); } });
  }
}
/** the figure of a spawned object (an aeon, a weapon): obj/<stem>.gmo with its own motions; nothing in it loops */
export async function createObjectRig(stem) {
  if (!parsed.has(stem)) parsed.set(stem, (async () => { const objx = await isoGet(`obj/${stem}.objx`); return { gmo: parseGMO(await isoGet(`obj/${stem}.gmo`)), map: motionMapOf(objx), tl: weaponTimelines(objx), phases: new Map(), charId: 0 }; })().catch((e) => { parsed.delete(stem); throw e; }));
  const r = new IsoRig(await parsed.get(stem)); r.loops = new Set(); return r;
}
export async function createIsoRig(charId, costume, assist) { return new IsoRig(await load(charId, costume, assist)); }
