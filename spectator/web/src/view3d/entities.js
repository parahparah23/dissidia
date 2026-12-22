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
const TRAIL = 14, tmpV = new THREE.Vector3(), tmpQ = new THREE.Quaternion(), FWD = new THREE.Vector3(0, 0, 1);
/** the body of each shape, 1 = the size of the effect in the game, forward = +z; and the width of its halo */
const BODY = {
  orb: [() => new THREE.IcosahedronGeometry(.45, 2), 2.4], crystal: [() => new THREE.OctahedronGeometry(.7).scale(.6, 1.3, .6), 2.6], bolt: [() => new THREE.TetrahedronGeometry(.8).scale(.5, .5, 1.8), 2.8],
  slash: [() => new THREE.TorusGeometry(1, .12, 6, 20, Math.PI * 1.1), 2.2], blade: [() => new THREE.OctahedronGeometry(1).scale(.14, .3, 1), 1.6], beam: [() => new THREE.CylinderGeometry(.09, .09, 2, 10).rotateX(Math.PI / 2), 1.2],
  ring: [() => new THREE.TorusGeometry(.9, .07, 6, 32).rotateX(Math.PI / 2), 1.6], pillar: [() => new THREE.CylinderGeometry(.16, .24, 2, 12), 1.6], burst: [() => new THREE.IcosahedronGeometry(.5, 0), 2.6],
};
const MOVING = new Set(['orb', 'crystal', 'bolt', 'slash', 'blade', 'beam']);
/** light from above, baked into the vertices: it reads as a solid thing in any stage */
function shade(geo, col, core) { geo.computeVertexNormals(); const n = geo.attributes.normal, c = new Float32Array(n.count * 3), k = new THREE.Color(); for (let i = 0; i < n.count; i++) { const l = n.getY(i) * .5 + .5; k.copy(col).multiplyScalar(.55 + l * .45).lerp(core, l * l * .55).toArray(c, i * 3); } geo.setAttribute('color', new THREE.BufferAttribute(c, 3)); }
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
    } else {   // a projectile: a solid body with an outline that points along its flight, a soft halo of its real size and a tail
      const s = it.s = entSize(e, st), [solid, wide] = BODY[st.shape] || BODY.orb, geo = solid(); shade(geo, col, core);
      const body = it.body = add(new THREE.Mesh(geo, new THREE.MeshBasicMaterial({ vertexColors: true, transparent: s > 1.2, opacity: s > 1.2 ? .6 : 1 })));   // (a big one must not hide a fighter)
      body.scale.setScalar(s);
      const rim = new THREE.Mesh(geo, new THREE.MeshBasicMaterial({ color: col.clone().multiplyScalar(.35), side: THREE.BackSide })); rim.scale.setScalar(1.16); body.add(rim);
      it.glow = add(spr(col, s * wide, .5)); it.glowS = s * wide;
      if (MOVING.has(st.shape)) { it.tail = add(new THREE.Mesh(new THREE.ConeGeometry(1, 1, 10, 1, true).translate(0, .5, 0).rotateX(-Math.PI / 2), mat(col, .45))); it.tail.visible = false; it.tailR = s * (st.shape === 'orb' ? .4 : .2); }
    }
    this.group.add(g); return it;
  }
  /** ents: [{id, kind, type, owner, x, y, z (scene metres), yaw, pitch, state, life, scale}], ownerChar(owner) -> charId; skip = ids that something else draws */
  update(ents, dt, ownerChar, skip) {
    this.t += dt; const seen = new Set();
    for (const e of ents) {
      if (skip && skip.has(e.id)) continue;
      seen.add(e.id); let it = this.items.get(e.id);
      if (e.type === 65535 && (e.kind === EK.BULLET || e.kind === EK.BEAM)) { if (!it) continue; }   // its last ticks carry no record
      else if (it && it.type !== e.type) { this.remove(e.id, it); it = null; }   // the slot fires another record now
      if (!it) { const st = entStyle(e, ownerChar(e.owner)); if (!st) continue; it = this.make(e, st); it.type = e.type; this.items.set(e.id, it); }
      it.e = e; const g = it.g; g.position.set(e.x, e.y, e.z); g.rotation.order = 'YXZ'; g.rotation.y = e.yaw; g.rotation.x = it.body && it.s ? -(e.pitch || 0) : 0;
      const fade = e.state === 2 ? .5 : 1; g.scale.setScalar(fade);
      if (it.body) { const sh = it.st.shape; if (sh === 'bolt' || sh === 'slash') it.body.rotation.z += dt * 12; else if (!MOVING.has(sh) || sh === 'orb' || sh === 'crystal') it.body.rotation.y += dt * 4; if (sh === 'burst') it.body.scale.setScalar(it.s * (1 + Math.sin(this.t * 18) * .12)); }
      if (it.ring) it.ring.scale.setScalar(1 + Math.sin(this.t * 5) * .06);
      if (it.pillar) it.pillar.rotation.y += dt;
      if (it.glow) it.glow.scale.setScalar(it.glowS * (1 + Math.sin(this.t * 14 + e.id) * .06));
      if (it.si) { it.si.update({ x: e.x, y: 0, z: e.z, script: e.script || 1, mt: e.mt || 0, air: false, ko: false, speed: 0 }, dt); if (it.holder) it.holder.position.y = 0; }
      if (it.tail) {   // from where it was a moment ago; none after a jump (slot reuse, teleport)
        const tr = it.trail; if (tr.length && Math.hypot(tr[0][0] - e.x, tr[0][1] - e.y, tr[0][2] - e.z) > 6) tr.length = 0;
        if (!tr.length || Math.hypot(tr[0][0] - e.x, tr[0][1] - e.y, tr[0][2] - e.z) > .05) tr.unshift([e.x, e.y, e.z]); if (tr.length > TRAIL) tr.pop();
        const p = tr[tr.length - 1], v = tmpV.set(p[0] - e.x, p[1] - e.y, p[2] - e.z), len = Math.min(6, v.length()); it.tail.visible = len > .3;
        if (it.tail.visible) { it.tail.quaternion.setFromUnitVectors(FWD, v.normalize().negate()).premultiply(tmpQ.copy(g.quaternion).invert()); it.tail.scale.set(it.tailR, it.tailR, len); }
      }
    }
    for (const [id, it] of this.items) if (!seen.has(id)) this.remove(id, it);
  }
  remove(id, it) { it.dead = true; this.group.remove(it.g); if (it.body && it.s) it.g.traverse((o) => { if (o.isMesh) { o.geometry.dispose(); o.material.dispose(); } }); if (it.si) it.si.dispose(); this.items.delete(id); }
  dispose() { this.update([], 0, () => 0); this.scene.remove(this.group); }
}
