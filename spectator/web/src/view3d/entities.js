// Non-fighter objects in the 3D view: glowing orbs / crystals / bolts / beams with trails (projectiles), a pillar +
// ring marker (summons), a translucent stand-in figure (assists), a spinning crystal (EX cores). Created and removed as
// the stream's entity list changes (slot + generation = identity).
import * as THREE from 'three';
import { EK, entStyle, entSize } from '../fx/entstyle.js';
import { createStandIn } from './standins.js';
import { createIsoRig, rigAvailable } from '../iso/rigs.js';
import { isoState } from '../iso/state.js';
import { CHARS } from '../protocol.js';

let glowTex = null;
function glow() {
  if (glowTex) return glowTex; const c = document.createElement('canvas'); c.width = c.height = 64; const x = c.getContext('2d'), g = x.createRadialGradient(32, 32, 0, 32, 32, 32);
  g.addColorStop(0, 'rgba(255,255,255,1)'); g.addColorStop(.25, 'rgba(255,255,255,.55)'); g.addColorStop(1, 'rgba(255,255,255,0)'); x.fillStyle = g; x.fillRect(0, 0, 64, 64);
  glowTex = new THREE.CanvasTexture(c); return glowTex;
}
const TRAIL = 14;
export class EntityLayer {
  constructor(scene) { this.scene = scene; this.group = new THREE.Group(); scene.add(this.group); this.items = new Map(); this.t = 0; }
  make(e, st) {
    const g = new THREE.Group(), col = new THREE.Color(st.col), core = new THREE.Color(st.core).lerp(col, .3), it = { g, e, st, trail: [], id: e.id };
    const add = (m) => { g.add(m); return m; };
    const spr = (c, s, o = 1) => { const m = new THREE.Sprite(new THREE.SpriteMaterial({ map: glow(), color: c, transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, opacity: o })); m.scale.setScalar(s); return m; };
    const mat = (c, o = 1) => new THREE.MeshBasicMaterial({ color: c, transparent: true, opacity: o, blending: THREE.AdditiveBlending, depthWrite: false });
    if (e.kind === EK.ASSIST) {   // a translucent figure
      // an assist is the assist character: a translucent copy of that character's own model when the disc is loaded, else the stand-in in the character's colour. Never a humanoid for an unknown id.
      it.holder = add(new THREE.Group());
      const ghost = (obj, emissive) => obj.traverse((n) => { if (n.material) { const ms = (Array.isArray(n.material) ? n.material : [n.material]).map((m) => { const c = m.clone(); c.transparent = true; c.opacity = .5; c.depthWrite = false; if (emissive && 'emissive' in c) { c.emissive = col; c.emissiveIntensity = .3; } return c; }); n.material = Array.isArray(n.material) ? ms : ms[0]; } });
      if (CHARS[e.type]) {
        const wantIso = isoState.ready && rigAvailable(e.type, 1);
        (wantIso ? createIsoRig(e.type, 1, true).then((r) => ({ object: r.object, update(s) { r.pose({ script: s.script, motion: -1, mt: s.mt || 0, air: false }); }, dispose: () => r.dispose() })).catch(() => createStandIn(e.type)) : createStandIn(e.type))
          .then((si) => { if (it.dead) return si.dispose(); ghost(si.object, !wantIso); it.holder.add(si.object); it.si = si; });
      }
      it.ring = add(new THREE.Mesh(new THREE.RingGeometry(.55, .75, 32), mat(col, .7))); it.ring.rotation.x = -Math.PI / 2; it.ring.position.y = .05;
    } else if (e.kind === EK.SUMMON) {
      const p = add(new THREE.Mesh(new THREE.CylinderGeometry(.6, .9, 5, 24, 1, true), mat(col, .35))); p.position.y = 2.5; it.pillar = p;
      it.ring = add(new THREE.Mesh(new THREE.RingGeometry(1.2, 1.5, 40), mat(col, .8))); it.ring.rotation.x = -Math.PI / 2; it.ring.position.y = .06; add(spr(col, 3.2, .8)).position.y = 1.6;
    } else if (e.kind === EK.CORE) {   // the EX Core: a faceted crystal (tall double pyramid, bright edges, soft halo)
      const geo = new THREE.OctahedronGeometry(.36), m = new THREE.Mesh(geo, new THREE.MeshBasicMaterial({ color: col, transparent: true, opacity: .55, blending: THREE.AdditiveBlending, depthWrite: false }));
      m.add(new THREE.LineSegments(new THREE.EdgesGeometry(geo), new THREE.LineBasicMaterial({ color: core }))); m.scale.set(.7, 1.5, .7); m.position.y = .7; it.body = add(m); add(spr(col, 1.6, .55)).position.y = .7;
    } else if (st.shape === 'beam') {
      const l = add(new THREE.Mesh(new THREE.CylinderGeometry(.08, .08, 6, 8, 1, true), mat(col, .7))); l.rotation.x = Math.PI / 2; l.position.z = 0; add(spr(col, 1.2, .9)); it.beam = l;
    } else {
      const s = entSize(e); it.s = s;
      it.glow = add(spr(col, s * 4.2 * st.glow, .85)); it.core = add(spr(core, s * 1.7, 1));
      if (st.shape === 'crystal') { it.body = add(new THREE.Mesh(new THREE.OctahedronGeometry(s * .8), mat(core, .9))); it.body.scale.set(.6, 1.3, .6); }
      else if (st.shape === 'bolt') { it.body = add(new THREE.Mesh(new THREE.TetrahedronGeometry(s * .9), mat(core, .95))); it.body.scale.set(.5, .5, 1.8); }
      else if (st.shape === 'slash') { it.body = add(new THREE.Mesh(new THREE.TorusGeometry(s * 1.1, s * .09, 6, 20, Math.PI * 1.1), mat(col, .85))); }
      else if (st.shape === 'orb') { it.body = add(new THREE.Mesh(new THREE.IcosahedronGeometry(s * .55, 1), mat(col, .7))); }
      const pts = new Float32Array(TRAIL * 3), geo = new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(pts, 3));
      it.line = new THREE.Line(geo, new THREE.LineBasicMaterial({ color: col, transparent: true, opacity: .75, blending: THREE.AdditiveBlending, depthWrite: false })); it.line.frustumCulled = false; this.scene.add(it.line); it.pts = pts;
    }
    this.group.add(g); return it;
  }
  /** ents: [{id, kind, type, owner, x, y, z (scene metres), yaw, pitch, state, life, scale}], ownerChar(owner) -> charId; skip = ids that something else draws */
  update(ents, dt, ownerChar, skip) {
    this.t += dt; const seen = new Set();
    for (const e of ents) {
      if (skip && skip.has(e.id)) continue;
      seen.add(e.id); let it = this.items.get(e.id);
      if (!it) { it = this.make(e, entStyle(e, ownerChar(e.owner))); this.items.set(e.id, it); }
      it.e = e; const g = it.g; g.position.set(e.x, e.y, e.z); g.rotation.order = 'YXZ'; g.rotation.y = e.yaw; g.rotation.x = it.beam ? -(e.pitch || 0) : 0;
      const fade = e.state === 2 ? .5 : 1; g.scale.setScalar(fade);
      if (it.body) { it.body.rotation.y += dt * 4; if (it.st && it.st.shape === 'bolt') it.body.rotation.z += dt * 12; }
      if (it.ring) it.ring.scale.setScalar(1 + Math.sin(this.t * 5) * .06);
      if (it.pillar) it.pillar.rotation.y += dt;
      if (it.glow) it.glow.scale.setScalar(it.s * 4.2 * it.st.glow * (1 + Math.sin(this.t * 14 + e.id) * .08) * fade);
      if (it.beam) { const l = Math.min(10, Math.max(1, e.scale / 32 * 6)); it.beam.scale.y = l / 6; it.beam.position.z = l / 2; }
      if (it.si) { it.si.update({ x: e.x, y: 0, z: e.z, script: e.script || 1, mt: e.mt || 0, air: false, ko: false, speed: 0 }, dt); if (it.holder) it.holder.position.y = 0; }
      if (it.line) {
        const tr = it.trail; if (tr.length && Math.hypot(tr[0][0] - e.x, tr[0][1] - e.y, tr[0][2] - e.z) > 6) tr.length = 0;   // a jump (slot reuse, teleport): no streak across the stage
        if (!tr.length || Math.hypot(tr[0][0] - e.x, tr[0][1] - e.y, tr[0][2] - e.z) > .05) tr.unshift([e.x, e.y, e.z]); if (tr.length > TRAIL) tr.pop();
        for (let k = 0; k < TRAIL; k++) { const p = tr[Math.min(k, tr.length - 1)]; it.pts[k * 3] = p[0]; it.pts[k * 3 + 1] = p[1]; it.pts[k * 3 + 2] = p[2]; } it.line.geometry.attributes.position.needsUpdate = true;
      }
    }
    for (const [id, it] of this.items) if (!seen.has(id)) { it.dead = true; this.group.remove(it.g); if (it.line) { this.scene.remove(it.line); it.line.geometry.dispose(); } if (it.si) it.si.dispose(); this.items.delete(id); }
  }
  dispose() { this.update([], 0, () => 0); this.scene.remove(this.group); }
}
