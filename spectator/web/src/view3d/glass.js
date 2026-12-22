// The black screen at the start of an EX Burst breaks like glass. The pieces, their times and their motion come from the burster's own file on the viewer's disc
// ('hibg', section 9 of the .objx). A pure function of the tick: the same burst breaks the same way after a seek.
import * as THREE from 'three';
import { DV } from '../iso/objx.js';
const REC = 36, GROUP = 144, G60 = 9.8 / 60;
/** -> [{later, halfW, halfH, dist, thick, end, verts, pieces: [{c, mask, out, tri}], groups}], one entry per variant */
export function parseGlass(u) {
  const d = DV(u), u32 = (o) => d.getUint32(o, true), f = (o) => d.getFloat32(o, true), v3 = (o) => new THREE.Vector3(f(o), f(o + 4), f(o + 8)), out = [];
  for (let i = 0; i < u[4]; i++) {
    const o = 8 + REC * i, link = d.getInt8(o + 14), src = link < 0 ? o : 8 + REC * link, gb = u32(o), vb = u32(src + 4), pb = u32(src + 8);
    const groups = Array.from({ length: u32(gb) }, (_, k) => { const g = gb + 4 + GROUP * k; return { t0: u32(g), t1: u32(g + 4), from: v3(g + 8), mode: u[g + 20], noSub: u[g + 21], a: v3(g + 24), b: v3(g + 36), k: f(g + 48), jit: f(g + 52), fade: u[g + 57], fadeT: f(g + 60), dir: v3(g + 64), dirR: v3(g + 76), radial: f(g + 88), speed: f(g + 92), speedR: f(g + 96), grav: f(g + 100), accel: f(g + 104), axis: v3(g + 108), axisR: v3(g + 120), axisCross: f(g + 132), spin: f(g + 136), spinR: f(g + 140) }; });
    const verts = Array.from({ length: u32(vb) }, (_, k) => [f(vb + 4 + 8 * k), f(vb + 8 + 8 * k)]);
    const pieces = Array.from({ length: u32(pb) }, (_, k) => { const p = pb + 4 + 20 * k, at = u32(p + 12), n = (u32(p + 32) - at) / 2, tri = u32(p + 16), u16 = (b, m) => Array.from({ length: m }, (_, j) => d.getUint16(pb + b + 2 * j, true)); return { c: new THREE.Vector3(f(p), f(p + 4), 0), mask: u32(p + 8), out: u16(at, n), tri: u16(tri, 3 * (n - 2)) }; });
    out.push({ later: d.getUint16(o + 12, true), halfW: f(o + 16), halfH: f(o + 20), dist: f(o + 24), thick: u[o + 15] / 100, end: Math.max(...groups.map((g) => g.t1)), verts, pieces, groups });
  }
  return out;
}
/** the variant a burst starts with (`later` ones belong to a moment inside the burst) */
export function glassVariant(all, seed) { const first = all.map((v, i) => i).filter((i) => !all[i].later); return first.length ? first[seed % first.length] : 0; }
const random = (seed) => { let s = Math.imul(seed + 1, 0x9E3779B1) >>> 0; return () => { s = (Math.imul(s, 0x343FD) + 0x269EC3) >>> 0; return ((s >>> 16) & 0x7FFF) / 32767; }; };
const A = new THREE.Vector3(), Q = new THREE.Quaternion();
const toSegment = (p, a, b) => { A.subVectors(b, a); const l = A.lengthSq(), k = l ? Math.min(1, Math.max(0, (p.clone().sub(a)).dot(A) / l)) : 0; return p.distanceTo(A.multiplyScalar(k).add(a)); };

export class Glass {
  constructor(v, seed = 0) {
    this.v = v; this.seed = seed; let n = 0; for (const p of v.pieces) { p.at = n; n += p.out.length * 2; }
    const idx = v.pieces.map((p) => { const m = p.out.length, f = p.at, i = [...p.tri.map((k) => f + k), ...p.tri.map((k) => f + m + k)]; for (let j = 0; j < m; j++) { const a = f + j, b = f + (j + 1) % m; i.push(a, a + m, b, b, a + m, b + m); } return i; });
    this.idx = idx; const g = this.geometry = new THREE.BufferGeometry(); this.pos = new THREE.BufferAttribute(new Float32Array(n * 3), 3); this.col = new THREE.BufferAttribute(new Float32Array(n * 4), 4);
    g.setAttribute('position', this.pos); g.setAttribute('color', this.col); g.setIndex(new THREE.BufferAttribute(new Uint32Array(idx.reduce((s, x) => s + x.length, 0)), 1));
    this.material = new THREE.MeshBasicMaterial({ vertexColors: true, transparent: true, side: THREE.DoubleSide, forceSinglePass: true, fog: false, toneMapped: false });   // (the game puts its last picture on the pieces: it is black)
    this.scene = new THREE.Scene(); const mesh = new THREE.Mesh(g, this.material); mesh.frustumCulled = false; this.scene.add(mesh); this.cam = new THREE.PerspectiveCamera(40, 1, 1, 1000); this.reset();
  }
  reset() {
    this.T = -1; this.rnd = random(this.seed); this.fired = new Set(); this.parts = []; this.done = false; this.dirty = true;
    this.state = this.v.pieces.map(() => ({ off: [0, 0, 0], rot: [0, 0, 0, 1], vy: 0, alpha: 255 }));
  }
  gone() { return this.state.filter((s) => !s.alpha).length; }
  /** `calm`: the pieces that come loose just disappear */
  at(T, calm = false) {
    T = Math.floor(T); if (T < this.T) this.reset(); while (this.T < T && !this.done) this.step(++this.T); if (this.dirty || calm !== this.calm) { this.calm = calm; this.write(); }
  }
  step(time) {
    const { v, rnd } = this, U = (m) => (rnd() * 2 - 1) * m;
    v.groups.forEach((g, k) => {
      if (this.fired.has(k) || time < g.t0) return; this.fired.add(k);
      v.pieces.forEach((p, i) => {
        if (!((p.mask >>> k) & 1)) return; const delay = g.mode === 1 ? p.c.distanceTo(g.a) * g.k : g.mode === 2 ? toSegment(p.c, g.a, g.b) * g.k : g.mode === 3 ? rnd() * 10 * g.k : 0;
        const life = Math.max(0, g.t1 - g.t0 - rnd() * g.jit - (g.noSub ? 0 : delay)), rad = p.c.clone().sub(g.from).normalize();
        const dir = g.dir.clone().normalize().add(A.set(U(g.dirR.x), U(g.dirR.y), U(g.dirR.z))).addScaledVector(rad, g.radial).normalize(), speed = g.speed + U(g.speedR);
        const axis = A.set(-rad.y, rad.x, 0).multiplyScalar(g.axisCross).add(g.axis).clone(); axis.x += U(g.axisR.x); axis.y += U(g.axisR.y); axis.z += U(g.axisR.z); axis.normalize();
        this.parts.push({ g, i, delay, life, dir, speed, axis, w: (g.spin + U(g.spinR)) * Math.PI / 180 });
      });
    });
    for (const p of this.parts) {
      if (p.delay > 0) { p.delay--; continue; } const s = this.state[p.i], g = p.g;
      p.speed = Math.max(0, p.speed + g.accel); s.vy += G60 * g.grav; s.off[0] += p.dir.x * p.speed; s.off[1] += p.dir.y * p.speed - s.vy; s.off[2] += p.dir.z * p.speed;
      if (p.w > 0) new THREE.Quaternion(...s.rot).multiply(Q.setFromAxisAngle(p.axis, p.w)).toArray(s.rot);
      p.life--; if (g.fade) s.alpha = Math.min(s.alpha, g.fadeT === 0 ? (p.life <= 0 ? 0 : 255) : p.life <= g.fadeT ? Math.max(0, Math.trunc(p.life / g.fadeT * 255)) : 255);
    }
    this.parts = this.parts.filter((p) => p.life >= 0); this.done = time > v.end && !this.parts.length; this.dirty = true;
  }
  write() {
    const { v, pos, col } = this, index = this.geometry.index, P = new THREE.Vector3(); let n = 0; this.dirty = false;
    if (!this.done) v.pieces.forEach((p, i) => {
      const s = this.state[i], m = p.out.length; if (!s.alpha || (this.calm && s.off.some(Boolean))) return; Q.set(...s.rot); index.array.set(this.idx[i], n); n += this.idx[i].length;
      for (let side = 0; side < 2; side++) p.out.forEach((o, j) => { const at = p.at + side * m + j; P.set(v.verts[o][0], v.verts[o][1], side ? -v.thick : v.thick).sub(p.c).applyQuaternion(Q).add(p.c); pos.setXYZ(at, P.x + s.off[0], P.y + s.off[1], P.z + s.off[2] - v.dist); col.setXYZW(at, 0, 0, 0, s.alpha / 255); });
    });
    this.geometry.setDrawRange(0, n); pos.needsUpdate = col.needsUpdate = index.needsUpdate = true;
  }
  /** stuck to the screen, over the backdrop and behind the fighters; the pieces cover the picture whatever its shape */
  draw(renderer, aspect) {
    if (!this.geometry.drawRange.count) return; const { v, cam } = this, near = v.dist - v.thick; cam.fov = Math.atan(Math.min(v.halfH, v.halfW / aspect) / (near + 2 * v.thick) * .995) * 360 / Math.PI; cam.aspect = aspect; cam.updateProjectionMatrix();
    renderer.clearDepth(); renderer.render(this.scene, cam);
  }
  dispose() { this.geometry.dispose(); this.material.dispose(); }
}
