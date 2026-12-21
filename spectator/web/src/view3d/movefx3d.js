// Draws the move-effect primitives (fx/movefx.js) in the three.js scene: additive, thin, hollow shapes with capped
// alpha so the fighters stay readable.
import * as THREE from 'three';

const tex = {};
function haloTex() {   // a soft ring-like halo (transparent in the middle, so a burst never covers the target)
  if (tex.halo) return tex.halo; const c = document.createElement('canvas'); c.width = c.height = 128; const g = c.getContext('2d'), gr = g.createRadialGradient(64, 64, 0, 64, 64, 64);
  gr.addColorStop(0, 'rgba(255,255,255,0)'); gr.addColorStop(.35, 'rgba(255,255,255,.25)'); gr.addColorStop(.62, 'rgba(255,255,255,.9)'); gr.addColorStop(1, 'rgba(255,255,255,0)'); g.fillStyle = gr; g.fillRect(0, 0, 128, 128);
  return (tex.halo = new THREE.CanvasTexture(c));
}
function fadeTex() {   // alpha gradient along the length (bright in the middle, fading at both ends): beams, pillars
  if (tex.fade) return tex.fade; const c = document.createElement('canvas'); c.width = 4; c.height = 64; const g = c.getContext('2d'), gr = g.createLinearGradient(0, 0, 0, 64);
  gr.addColorStop(0, 'rgba(255,255,255,0)'); gr.addColorStop(.25, 'rgba(255,255,255,.9)'); gr.addColorStop(.75, 'rgba(255,255,255,.9)'); gr.addColorStop(1, 'rgba(255,255,255,0)'); g.fillStyle = gr; g.fillRect(0, 0, 4, 64);
  return (tex.fade = new THREE.CanvasTexture(c));
}
const geo = {};
const G = {
  crescent() { if (geo.cr) return geo.cr; const s = new THREE.Shape(), n = 20; for (let i = 0; i <= n; i++) { const a = -1.05 + 2.1 * i / n; const x = Math.cos(a), y = Math.sin(a); i ? s.lineTo(x, y) : s.moveTo(x, y); }
    for (let i = n; i >= 0; i--) { const a = -1.05 + 2.1 * i / n, tp = 1 - Math.abs(a) / 1.05; const r = 1 - .16 * Math.pow(tp, .8); s.lineTo(Math.cos(a) * r, Math.sin(a) * r); } return (geo.cr = new THREE.ShapeGeometry(s)); },
  ring() { return geo.ring || (geo.ring = new THREE.RingGeometry(.9, 1, 48)); },
  plane() { return geo.pl || (geo.pl = new THREE.PlaneGeometry(1, 1)); },
  cyl() { return geo.cy || (geo.cy = new THREE.CylinderGeometry(1, 1, 1, 14, 1, true).translate(0, .5, 0)); },
  cone() { return geo.co || (geo.co = new THREE.ConeGeometry(.5, 1, 5).translate(0, .5, 0)); },
  bolt(v) { const key = 'b' + v; if (geo[key]) return geo[key]; let seed = 17 + v * 31; const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647; const pts = []; let x = 0, z = 0; for (let i = 0; i <= 9; i++) { pts.push([x, 7 - i * .75, z]); x += (rnd() - .5) * .9; z += (rnd() - .5) * .9; }
    const pos = [], idx = []; pts.forEach(([px, py, pz], i) => { const w = .09 * (1 - i / 14); pos.push(px - w, py, pz, px + w, py, pz); if (i) { const b = (i - 1) * 2; idx.push(b, b + 1, b + 2, b + 1, b + 3, b + 2); } });
    const g = new THREE.BufferGeometry(); g.setAttribute('position', new THREE.Float32BufferAttribute(pos, 3)); g.setIndex(idx); return (geo[key] = g); },
};
const mkMat = (map) => new THREE.MeshBasicMaterial({ color: 0xffffff, map: map || null, transparent: true, opacity: 0, depthWrite: false, blending: THREE.AdditiveBlending, side: THREE.DoubleSide, toneMapped: false, fog: false });

export class MoveFx3D {
  constructor(scene) { this.scene = scene; this.group = new THREE.Group(); this.group.renderOrder = 20; scene.add(this.group); this.pool = {}; this.used = {}; this.tmp = new THREE.Vector3(); this.cam = null; }
  /** returns a pooled object of a kind; make() builds it the first time */
  get(kind, make) {
    const pl = this.pool[kind] || (this.pool[kind] = []), n = this.used[kind] || 0; this.used[kind] = n + 1;
    if (n >= 28) return null; if (!pl[n]) { pl[n] = make(); this.group.add(pl[n].o); } pl[n].o.visible = true; return pl[n];
  }
  update(prims, camera) {
    this.cam = camera; for (const k in this.pool) { this.used[k] = 0; }
    for (const p of prims) { try { this['d_' + p.k] && this['d_' + p.k](p); } catch { /* one bad primitive must not stop the frame */ } }
    for (const k in this.pool) { const pl = this.pool[k]; for (let i = this.used[k]; i < pl.length; i++) pl[i].o.visible = false; }
  }
  set(it, p, a) { const m = it.mat; m.color.set(p.col); m.opacity = Math.max(0, Math.min(.85, a)); }
  d_arc(p) {   // crescent swing: a billboard (always fully visible) centred on the attacker's chest, bulging toward its facing as seen from the camera, swinging through the move's sweep
    const it = this.get('arc', () => { const m = mkMat(), m2 = mkMat(); const o = new THREE.Group(), me = new THREE.Mesh(G.crescent(), m), c2 = new THREE.Mesh(G.crescent(), m2); c2.scale.setScalar(.93); c2.position.z = .01; me.add(c2); o.add(me); return { o, mat: m, mat2: m2, me }; }); if (!it) return;
    it.o.position.set(p.x - Math.sin(p.yaw) * .2, p.y, p.z - Math.cos(p.yaw) * .2); const cam = this.cam; if (cam) it.o.quaternion.copy(cam.quaternion);
    const fv = this.tmp.set(Math.sin(p.yaw), 0, Math.cos(p.yaw)); if (cam) fv.applyQuaternion(cam.quaternion.clone().invert()); const base = Math.atan2(fv.y, fv.x) * .55 + (fv.x < 0 ? Math.PI * .3 : 0);   // toward the facing on screen (damped: a slash straight at the camera still shows)
    it.me.rotation.z = base + p.tilt + (p.p - .5) * p.sweep * 2.4; it.o.scale.setScalar(p.r * (1 + p.p * .25) * 1.15); this.set(it, p, p.a * 1.1); it.mat2.color.set(p.core); it.mat2.opacity = Math.min(.8, p.a);
  }
  d_ring(p) {
    const it = this.get('ring', () => { const m = mkMat(); const me = new THREE.Mesh(G.ring(), m); return { o: me, mat: m, me }; }); if (!it) return;
    it.o.position.set(p.x, p.y, p.z); if (p.bb && this.cam) { it.o.quaternion.copy(this.cam.quaternion); } else { it.o.quaternion.identity(); it.o.rotation.x = -Math.PI / 2; }
    it.o.scale.setScalar(Math.max(.05, p.r)); this.set(it, p, p.a);
  }
  d_glow(p) {
    const it = this.get('glow', () => { const m = new THREE.SpriteMaterial({ map: haloTex(), transparent: true, depthWrite: false, blending: THREE.AdditiveBlending, toneMapped: false, fog: false }); const o = new THREE.Sprite(m); return { o, mat: m }; }); if (!it) return;
    it.o.position.set(p.x, p.y, p.z); it.o.scale.setScalar(p.r * 2.2); it.mat.color.set(p.col); it.mat.opacity = Math.min(.7, p.a);
  }
  d_streak(p) {
    const it = this.get('streak', () => { const m = mkMat(fadeTex()); const o = new THREE.Mesh(G.plane(), m); return { o, mat: m }; }); if (!it) return;
    const fx = Math.sin(p.yaw), fz = Math.cos(p.yaw); it.o.position.set(p.x - fx * p.len / 2, p.y, p.z - fz * p.len / 2); it.o.rotation.set(0, p.yaw, 0); it.o.rotateZ(Math.PI / 2); it.o.scale.set(.05, p.len, 1);   // long axis along the facing, thin
    this.set(it, p, p.a);
  }
  d_beam(p) {
    const it = this.get('beam', () => { const m = mkMat(fadeTex()), m2 = mkMat(fadeTex()); const o = new THREE.Group(); const a = new THREE.Mesh(G.cyl(), m), b = new THREE.Mesh(G.cyl(), m2); o.add(a, b); return { o, mat: m, mat2: m2, a, b }; }); if (!it) return;
    const A = this.tmp.set(p.x, p.y, p.z), dx = p.x1 - p.x, dy = p.y1 - p.y, dz = p.z1 - p.z, len = Math.max(.05, Math.hypot(dx, dy, dz));
    it.o.position.copy(A); it.o.quaternion.setFromUnitVectors(new THREE.Vector3(0, 1, 0), new THREE.Vector3(dx / len, dy / len, dz / len)); it.o.scale.set(p.w, len, p.w);
    it.mat.color.set(p.col); it.mat.opacity = Math.min(.6, p.a); it.mat2.color.set(p.core); it.mat2.opacity = Math.min(.7, p.a); it.b.scale.set(.4, 1, .4);
  }
  d_pillar(p) {
    const it = this.get('pillar', () => { const m = mkMat(fadeTex()); const o = new THREE.Mesh(G.cyl(), m); return { o, mat: m }; }); if (!it) return;
    it.o.position.set(p.x, p.y, p.z); it.o.scale.set(p.r * (1 - .35 * p.p), p.h, p.r * (1 - .35 * p.p)); this.set(it, p, p.a);
  }
  d_bolt(p) {
    const v = (p.seed | 0) % 4, it = this.get('bolt' + v, () => { const m = mkMat(); const o = new THREE.Mesh(G.bolt(v), m); return { o, mat: m }; }); if (!it) return;
    it.o.position.set(p.x, p.y, p.z); it.o.scale.set(p.r, 1, p.r); this.set(it, p, p.a * (.6 + .4 * Math.sin(p.p * 60)));
  }
  d_shards(p) {
    const it = this.get('shards', () => { const m = mkMat(), o = new THREE.Group(); for (let i = 0; i < 7; i++) { const c = new THREE.Mesh(G.cone(), m); const a = i / 7 * Math.PI * 2; c.position.set(Math.cos(a) * .7, 0, Math.sin(a) * .7); c.rotation.set(Math.sin(a) * .5, 0, -Math.cos(a) * .5); c.userData.h = .7 + (i * 37 % 10) / 14; o.add(c); } return { o, mat: m }; }); if (!it) return;
    it.o.position.set(p.x, p.y, p.z); it.o.children.forEach((c) => c.scale.set(.28 * p.r, c.userData.h * p.r * Math.min(1, p.p * 4 + .15), .28 * p.r)); it.o.scale.setScalar(p.r); this.set(it, p, p.a * .8);
  }
  d_cross(p) {   // holy / steel: crossed thin vertical blades of light, slowly turning
    const it = this.get('cross', () => { const m = mkMat(fadeTex()), o = new THREE.Group(); for (let i = 0; i < 2; i++) { const c = new THREE.Mesh(G.plane(), m); c.rotation.y = i * Math.PI / 2; o.add(c); } return { o, mat: m }; }); if (!it) return;
    it.o.position.set(p.x, p.y + 1, p.z); it.o.rotation.y = p.p * 2.2; it.o.scale.set(p.r * .5, p.r * 2.6, p.r * .5); this.set(it, p, p.a * .8);
  }
  d_swirl(p) {   // wind / water / charge: three rings rising and turning
    const it = this.get('swirl', () => { const m = mkMat(), o = new THREE.Group(); for (let i = 0; i < 3; i++) { const c = new THREE.Mesh(G.ring(), m); c.rotation.x = -Math.PI / 2; o.add(c); } return { o, mat: m }; }); if (!it) return;
    it.o.position.set(p.x, p.y, p.z); it.o.children.forEach((c, i) => { const ph = (p.p * 1.3 + i / 3) % 1; c.position.y = .2 + ph * 2.2; c.scale.setScalar(p.r * (.7 + .35 * Math.sin(ph * Math.PI))); c.rotation.z = p.p * 6 + i; }); this.set(it, p, p.a * .8);
  }
  d_flame(p) {
    const it = this.get('flame', () => { const o = new THREE.Group(), mats = []; for (let i = 0; i < 5; i++) { const m = new THREE.SpriteMaterial({ map: haloTex(), transparent: true, depthWrite: false, blending: THREE.AdditiveBlending, toneMapped: false, fog: false }); const s = new THREE.Sprite(m); o.add(s); mats.push(m); } return { o, mats }; }); if (!it) return;
    it.o.position.set(p.x, p.y, p.z); it.o.children.forEach((s, i) => { const ph = (p.p * 1.2 + i / 5) % 1, a = i * 2.4; s.position.set(Math.cos(a) * .55 * p.r, .3 + ph * 1.9 * p.r, Math.sin(a) * .55 * p.r); s.scale.setScalar(p.r * (.75 - ph * .4)); it.mats[i].color.set(i % 2 ? p.core : p.col); it.mats[i].opacity = Math.min(.7, p.a * (1 - ph) * .9); });
  }
  d_void(p) {   // dark: a hollow violet halo that draws inward plus a dark ring on the ground
    const it = this.get('void', () => { const m = new THREE.SpriteMaterial({ map: haloTex(), transparent: true, depthWrite: false, blending: THREE.AdditiveBlending, toneMapped: false, fog: false }); const o = new THREE.Sprite(m); return { o, mat: m }; }); if (!it) return;
    it.o.position.set(p.x, p.y + 1, p.z); it.o.scale.setScalar(p.r * 2.8 * (1.15 - p.p * .35)); it.mat.color.set(p.col); it.mat.opacity = Math.min(.65, p.a);
  }
  dispose() { this.scene.remove(this.group); this.group.traverse((o) => { if (o.material && o.material.dispose) o.material.dispose(); }); }
}
