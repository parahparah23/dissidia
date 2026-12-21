// Procedural low-poly stand-in figures (ORIGINAL art, no game assets): turns one row of standin_data.js (palette,
// proportions, hair / helm / outfit, cape / wings / tail, weapon) into ONE vertex-coloured, rigidly skinned geometry:
// every primitive is bound with weight 1 to one bone of a small skeleton (hips, spine, chest, head, hair, shoulders /
// elbows / hands / weapons, thighs / knees / feet, cape, skirt, coat, tail, wings, scarf).
import * as THREE from 'three';
import { mergeGeometries } from 'three/addons/utils/BufferGeometryUtils.js';

// ---------------------------------------------------------------------------------------------------------------- skeleton
// name, parent, offset from the parent (bind pose: no rotations, units of a 1.8 m figure before the row's scale). A row can stretch legs / torso / arms (o.leg, o.torso, o.arm).
export const HIP = 0.95;
export const BONE_NAMES = ['root', 'hips', 'spine', 'chest', 'head', 'hair', 'armR', 'foreR', 'handR', 'wpnR', 'armL', 'foreL', 'handL', 'wpnL', 'legR', 'shinR', 'footR', 'legL', 'shinL', 'footL',
  'cape', 'skirt', 'coat', 'tail', 'wingR', 'wingL', 'scarf'];
export const B = Object.fromEntries(BONE_NAMES.map((n, i) => [n, i]));
export function skeletonLayout(def) {
  const w = def.w || 1, o = def.o || {}, leg = o.leg || 1, tor = o.torso || 1, arm = o.arm || 1, sw = (0.165 * w + 0.045) * (o.shoulder || 1), hip = HIP * leg;
  const L = { thigh: 0.44 * leg, shin: 0.42 * leg, upper: 0.28 * arm, fore: 0.26 * arm, hand: 0.075 };
  const off = {
    root: [null, [0, 0, 0]], hips: ['root', [0, hip, 0]], spine: ['hips', [0, 0.1 * tor, 0]], chest: ['spine', [0, 0.22 * tor, 0]], head: ['chest', [0, 0.27 * tor, 0]], hair: ['head', [0, 0.07, -0.1]],
    armR: ['chest', [-sw, 0.17 * tor, 0]], foreR: ['armR', [0, -L.upper, 0]], handR: ['foreR', [0, -L.fore, 0]], wpnR: ['handR', [0, -L.hand, 0.0]],
    armL: ['chest', [sw, 0.17 * tor, 0]], foreL: ['armL', [0, -L.upper, 0]], handL: ['foreL', [0, -L.fore, 0]], wpnL: ['handL', [0, -L.hand, 0.0]],
    legR: ['hips', [-0.095 * w, -0.03, 0]], shinR: ['legR', [0, -L.thigh, 0]], footR: ['shinR', [0, -L.shin, 0]],
    legL: ['hips', [0.095 * w, -0.03, 0]], shinL: ['legL', [0, -L.thigh, 0]], footL: ['shinL', [0, -L.shin, 0]],
    cape: ['chest', [0, 0.22 * tor, -0.13 * w]], skirt: ['hips', [0, 0.04, 0]], coat: ['hips', [0, 0.06, -0.05]], tail: ['hips', [0, 0.0, -0.13 * w]],
    wingR: ['chest', [-0.08, 0.16 * tor, -0.14 * w]], wingL: ['chest', [0.08, 0.16 * tor, -0.14 * w]], scarf: ['chest', [0, 0.25 * tor, -0.06]],
  };
  const world = {}; for (const n of BONE_NAMES) { const [p, v] = off[n]; world[n] = p ? world[p].map((x, i) => x + v[i]) : v.slice(); }
  return { off, world, L, sw, w, hip };
}

// ---------------------------------------------------------------------------------------------------------------- mesh kit
const _m = new THREE.Matrix4(), _q = new THREE.Quaternion(), _e = new THREE.Euler(), _p = new THREE.Vector3(), _s = new THREE.Vector3();
class Part {
  constructor(pal, bone) { this.pal = pal; this.bone = bone; this.gs = []; }
  col(c) { const v = typeof c === 'string' ? this.pal[c] : c; return new THREE.Color(v === undefined ? 0xff00ff : v); }
  add(g, c, p = [0, 0, 0], r = [0, 0, 0], s = [1, 1, 1]) {
    g = g.index ? g.toNonIndexed() : g; g.deleteAttribute('uv'); g.deleteAttribute('normal');
    _m.compose(_p.set(...p), _q.setFromEuler(_e.set(r[0], r[1], r[2], 'YXZ')), _s.set(...s)); g.applyMatrix4(_m);
    const col = this.col(c), n = g.attributes.position.count, a = new Float32Array(n * 3);
    for (let i = 0; i < n; i++) { a[i * 3] = col.r; a[i * 3 + 1] = col.g; a[i * 3 + 2] = col.b; }
    g.setAttribute('color', new THREE.BufferAttribute(a, 3)); this.gs.push(g); return this;
  }
  box(w, h, d, c, p, r, s) { return this.add(new THREE.BoxGeometry(w, h, d), c, p, r, s); }
  cyl(rt, rb, h, seg, c, p, r, s, open = false) { return this.add(new THREE.CylinderGeometry(rt, rb, h, seg, 1, open), c, p, r, s); }
  cone(rad, h, seg, c, p, r, s) { return this.add(new THREE.ConeGeometry(rad, h, seg, 1), c, p, r, s); }
  sph(rad, c, p, r, s, ws = 7, hs = 5) { return this.add(new THREE.SphereGeometry(rad, ws, hs), c, p, r, s); }
  dome(rad, c, p, r, s, ws = 8, hs = 3, cut = 0.55) { return this.add(new THREE.SphereGeometry(rad, ws, hs, 0, Math.PI * 2, 0, Math.PI * cut), c, p, r, s); }
  oct(rad, c, p, r, s) { return this.add(new THREE.OctahedronGeometry(rad), c, p, r, s); }
  /** a limb segment hanging down from the origin: radius top, radius bottom, length */
  seg(rt, rb, len, c, n = 6, p = [0, 0, 0], s = [1, 1, 1]) { return this.cyl(rt, rb, len, n, c, [p[0], p[1] - len / 2, p[2]], [0, 0, 0], s); }
  /** a thin tapered slab hanging down from p (cape / sash / hair lock / tail / coat flap): width top, width bottom, length, thickness; r tilts it */
  slab(wt, wb, len, th, c, p = [0, 0, 0], r = [0, 0, 0]) { const g = new THREE.CylinderGeometry(wt / 1.4142, wb / 1.4142, len, 4, 1); g.rotateY(Math.PI / 4); g.scale(1, 1, th / Math.max(wt, 0.01)); g.translate(0, -len / 2, 0); return this.add(g, c, p, r); }
  /** a curved spike / lock: a cone pointing along dir (x, y, z) from p */
  spike(rad, len, c, p, dir, seg = 4, flat = 1) { const d = new THREE.Vector3(...dir).normalize(), g = new THREE.ConeGeometry(rad, len, seg, 1); g.scale(1, 1, flat); g.translate(0, len / 2, 0); g.applyQuaternion(_q.setFromUnitVectors(new THREE.Vector3(0, 1, 0), d)); return this.add(g, c, p); }
}
export const shared = { mat: null, glow: null };
export function figureMaterial() { return shared.mat || (shared.mat = new THREE.MeshStandardMaterial({ vertexColors: true, roughness: 0.74, metalness: 0.06, flatShading: true })); }

// ---------------------------------------------------------------------------------------------------------------- palettes / costumes
const hsl = (hex, f) => { const c = new THREE.Color(hex), o = {}; c.getHSL(o); f(o); return c.setHSL((o.h + 1) % 1, Math.min(1, Math.max(0, o.s)), Math.min(1, Math.max(0, o.l))).getHex(); };
const BASE_PAL = { skin: 0xf0c8a8, hair: 0x4a3a2a, main: 0x777788, sub: 0x444455, acc: 0xccaa44, metal: 0xb8bec8, blade: 0xe4e8f0, boot: 0x3a3028, glove: 0x3a3028, grip: 0x3a2a20, eye: 0x1e1e26, gold: 0xe0b040, hat: 0x6a2a90, hc: 0xe0d0b0, hornc: 0xc8c0a0, cape: 0x555566, wing: 0x333344, lip: 0xc07070 };
/** costume 1 = the row's palette; 2 / 3 = the row's hand-picked c2 / c3 overrides (alternate outfits as colour reference), else a generic recolour; 0 = grey manikin */
export function costumePalette(def, costume) {
  const pal = { ...BASE_PAL, ...def.pal };
  if (costume === 2 || costume === 3) {
    const own = def['c' + costume]; if (own) return { ...pal, ...own };
    if (costume === 2) { const o = { ...pal, main: pal.sub, sub: pal.main }; o.acc = hsl(pal.acc, (h) => { h.h += 0.5; }); return o; }
    const o = {}; for (const k of Object.keys(pal)) o[k] = (k === 'skin' || k === 'metal' || k === 'blade' || k === 'eye') ? pal[k] : hsl(pal[k], (h) => { h.h -= 0.31; }); return o;
  }
  if (costume === 0) { const o = {}; for (const k of Object.keys(pal)) o[k] = hsl(pal[k], (h) => { h.s = 0; h.l = 0.25 + h.l * 0.5; }); return o; }
  return pal;
}

// ---------------------------------------------------------------------------------------------------------------- weapons (bone wpnR / wpnL: grip at the origin, the business end along +Y)
// cls = move-set family (standins.js MOVESETS); two = the off hand's grip point on the weapon for two-handed moves; tip = trail tip distance; glow = cast glow point
export const WEAPONS = {
  sword: { cls: 'sword', two: [0, -0.1, 0], build(P, o) { const L = o.len || 0.95, W = o.wid || 0.1; P.cyl(0.026, 0.026, 0.22, 5, 'grip', [0, -0.02, 0]); P.sph(0.035, o.guard || 'acc', [0, -0.14, 0]); P.box(W * 2.4 + 0.06, 0.045, 0.07, o.guard || 'acc', [0, 0.1, 0]); P.box(W, L, 0.028, o.blade || 'blade', [0, 0.12 + L / 2, 0]); P.box(W * 0.25, L * 0.92, 0.036, o.fuller || o.blade || 'blade', [0, 0.12 + L * 0.47, 0]); P.cone(W * 0.72, 0.2, 4, o.blade || 'blade', [0, 0.12 + L + 0.1, 0], [0, Math.PI / 4, 0], [1, 1, 0.3]); }, tip: (o) => 0.2 + (o.len || 0.95) },
  big: { cls: 'great', two: [0, -0.13, 0], build(P, o) { const L = o.len || 1.3, W = o.wid || 0.24; P.cyl(0.032, 0.032, 0.36, 5, 'grip', [0, -0.02, 0]); P.box(W + 0.08, 0.07, 0.1, o.guard || 'acc', [0, 0.18, 0]); P.box(W, L, 0.045, o.blade || 'blade', [0, 0.21 + L / 2, 0]);
      if (o.spine) P.box(W * 0.22, L * 0.98, 0.06, o.spine, [W * 0.39, 0.21 + L / 2, 0]);
      if (o.holes) for (let i = 0; i < 2; i++) P.cyl(0.03, 0.03, 0.06, 6, 'grip', [-W * 0.18, 0.32 + i * 0.12, 0], [Math.PI / 2, 0, 0]);
      if (o.tip === 'flat') P.box(W, 0.05, 0.045, o.blade || 'blade', [0, 0.21 + L + 0.02, 0]);
      else if (o.tip === 'jag') { for (let i = 0; i < 4; i++) P.cone(0.05, 0.14, 3, o.blade || 'blade', [-W * 0.55, 0.45 + i * L * 0.22, 0], [0, 0, 1.4]); P.cone(W * 0.7, 0.3, 4, o.blade || 'blade', [0, 0.21 + L + 0.14, 0], [0, Math.PI / 4, 0], [1, 1, 0.3]); }
      else if (o.tip === 'slant') P.add(new THREE.CylinderGeometry(0, W * 0.72, 0.28, 3, 1), o.blade || 'blade', [-W * 0.12, 0.21 + L + 0.13, 0], [0, 0, 0], [1, 1, 0.12]);
      else P.cone(W * 0.72, 0.3, 4, o.blade || 'blade', [0, 0.21 + L + 0.14, 0], [0, Math.PI / 4, 0], [1, 1, 0.3]); }, tip: (o) => 0.35 + (o.len || 1.3) },
  katana: { cls: 'katana', two: [0, -0.12, 0], build(P, o) { const L = o.len || 1.6, c = o.curve || 0.05; P.cyl(0.022, 0.022, 0.3, 5, 'grip', [0, 0, 0]); P.cyl(0.06, 0.06, 0.02, 6, o.guard || 'acc', [0, 0.16, 0]);
      for (let i = 0; i < 4; i++) { const y0 = 0.17 + (i * L) / 4, x0 = c * Math.pow(i / 4, 2) * 4; P.box(0.034, L / 4 + 0.01, 0.016, o.blade || 'blade', [x0 + c * 0.5, y0 + L / 8, 0], [0, 0, -c * 0.8]); }
      P.cone(0.022, 0.14, 4, o.blade || 'blade', [c * 4 + 0.01, 0.17 + L + 0.06, 0], [0, Math.PI / 4, -0.15], [1, 1, 0.5]); }, tip: (o) => 0.25 + (o.len || 1.6) },
  gunblade: { cls: 'sword', two: [0, -0.12, 0], recoil: 1, build(P, o) { const L = o.len || 0.9; P.box(0.06, 0.24, 0.1, 'grip', [0, -0.02, 0], [0.25, 0, 0]); P.cyl(0.055, 0.055, 0.11, 7, o.drum || 'metal', [0, 0.14, 0.0], [0, 0, Math.PI / 2]); P.box(0.04, 0.06, 0.08, 'metal', [0, 0.05, 0.06]);
      P.box(0.11, L, 0.035, o.blade || 'blade', [0, 0.2 + L / 2, 0]); P.box(0.05, L * 0.6, 0.05, o.back || 'metal', [-0.045, 0.2 + L * 0.3, 0]); P.cone(0.08, 0.22, 4, o.blade || 'blade', [0, 0.2 + L + 0.1, 0], [0, Math.PI / 4, 0], [1, 1, 0.3]); if (o.chain) P.box(0.015, 0.22, 0.015, 'metal', [0, -0.22, 0]); }, tip: (o) => 0.32 + (o.len || 0.9) },
  blitz: { cls: 'sword', two: [0, -0.1, 0], build(P, o) { const L = o.len || 1.0; P.cyl(0.024, 0.024, 0.22, 5, 'grip', [0, -0.02, 0]); P.box(0.18, 0.05, 0.06, o.guard || 'acc', [0, 0.1, 0]);
      for (let i = 0; i < 3; i++) P.box(0.12 - i * 0.02, L / 3 + 0.02, 0.03, i === 1 ? (o.blade2 || o.blade || 'blade') : (o.blade || 'blade'), [0.015 * i * i, 0.12 + L / 6 + (i * L) / 3, 0], [0, 0, -0.05 * i]);
      P.cone(0.06, 0.24, 4, o.blade || 'blade', [0.07, 0.12 + L + 0.08, 0], [0, Math.PI / 4, -0.25], [1, 1, 0.35]); P.box(0.03, L * 0.8, 0.04, o.edge || 'acc', [-0.06, 0.12 + L * 0.45, 0]); }, tip: (o) => 0.24 + (o.len || 1.0) },
  saber: { cls: 'sword', two: [0, -0.1, 0], recoil: 1, build(P, o) { const L = o.len || 0.85; P.box(0.05, 0.2, 0.08, 'grip', [0, -0.02, 0], [0.3, 0, 0]); P.box(0.07, 0.16, 0.08, 'metal', [0, 0.13, 0.01]); P.box(0.04, 0.05, 0.12, 'metal', [0, 0.2, 0.06]);
      P.box(0.07, L, 0.03, o.blade || 'blade', [0.01, 0.21 + L / 2, 0]); P.box(0.03, L * 0.85, 0.04, o.edge || 'acc', [-0.03, 0.21 + L * 0.45, 0]); P.add(new THREE.CylinderGeometry(0, 0.06, 0.2, 3, 1), o.blade || 'blade', [0.01, 0.21 + L + 0.09, 0], [0, 0, 0], [1, 1, 0.3]); }, tip: (o) => 0.3 + (o.len || 0.85) },
  spear: { cls: 'spear', two: [0, 0.3, 0], build(P, o) { const L = o.len || 2.1; P.cyl(0.024, 0.024, L, 6, o.shaft || 'grip', [0, L * 0.25, 0]); P.cone(0.07, 0.42, 4, o.blade || 'blade', [0, L * 0.75 + 0.21, 0], [0, Math.PI / 4, 0], [1, 1, 0.4]);
      P.box(0.28, 0.045, 0.05, 'acc', [0, L * 0.75 - 0.02, 0]); P.spike(0.045, 0.2, 'acc', [-0.14, L * 0.75 - 0.02, 0], [-0.4, -1, 0]); P.spike(0.045, 0.2, 'acc', [0.14, L * 0.75 - 0.02, 0], [0.4, -1, 0]); P.cone(0.035, 0.16, 5, 'acc', [0, -L * 0.25 - 0.08, 0], [Math.PI, 0, 0]); }, tip: (o) => (o.len || 2.1) * 0.75 + 0.4 },
  staff: { cls: 'staff', two: [0, 0.35, 0], glow: (o) => [0, (o.len || 1.6) * 0.7 + 0.12, 0], build(P, o) { const L = o.len || 1.6, top = L * 0.7; P.cyl(0.022, 0.028, L, 6, o.shaft || 'grip', [0, L * 0.2, 0]);
      if (o.head === 'ring') { const g = new THREE.TorusGeometry(0.14, 0.022, 4, 10); P.add(g, o.ring || 'gold', [0, top + 0.16, 0]); P.add(new THREE.TorusGeometry(0.085, 0.016, 4, 8), o.ring || 'gold', [0, top + 0.16, 0], [0, Math.PI / 2, 0]); P.oct(0.05, 'acc', [0, top + 0.16, 0]); }
      else { P.oct(0.1, 'acc', [0, top + 0.1, 0]); P.spike(0.035, 0.24, o.prong || 'gold', [-0.07, top - 0.02, 0], [-0.5, 1, 0]); P.spike(0.035, 0.24, o.prong || 'gold', [0.07, top - 0.02, 0], [0.5, 1, 0]); } }, tip: (o) => (o.len || 1.6) * 0.7 + 0.2 },
  rod: { cls: 'staff', two: [0, 0.2, 0], glow: (o) => [0, (o.len || 0.75) * 0.8 + 0.08, 0], build(P, o) { const L = o.len || 0.75; P.cyl(0.02, 0.024, L, 6, o.shaft || 'grip', [0, L * 0.3, 0]); P.oct(o.orb || 0.08, 'acc', [0, L * 0.8 + 0.08, 0]); P.cyl(0.04, 0.03, 0.05, 6, o.cap || 'gold', [0, L * 0.8 - 0.01, 0]); if (o.wings) for (const s of [-1, 1]) P.spike(0.03, 0.16, o.cap || 'gold', [s * 0.04, L * 0.8 + 0.02, 0], [s, 0.8, 0]); }, tip: (o) => (o.len || 0.75) * 0.8 + 0.14 },
  orb: { cls: 'magic', glow: () => [0, 0.08, 0.06], build(P, o) { P.sph(o.orb || 0.12, 'acc', [0, 0.08, 0.06], undefined, undefined, 8, 6); }, tip: () => 0.12 },
  dagger: { cls: 'dagger', build(P, o) { const L = o.len || 0.42, c = o.curve || 0; P.cyl(0.022, 0.022, 0.13, 5, 'grip', [0, 0, 0]); P.box(0.12, 0.028, 0.05, o.guard || 'acc', [0, 0.075, 0]);
      for (let i = 0; i < 3; i++) P.box(0.06 - i * 0.008, L / 3 + 0.01, 0.018, o.blade || 'blade', [c * i * i * 0.5, 0.09 + L / 6 + (i * L) / 3, 0], [0, 0, -c * i]); P.cone(0.035, 0.12, 4, o.blade || 'blade', [c * 2.2, 0.09 + L + 0.05, 0], [0, Math.PI / 4, -c * 2.5], [1, 1, 0.3]); }, tip: (o) => 0.12 + (o.len || 0.42) },
  axe: { cls: 'great', two: [0, -0.1, 0], build(P, o) { const L = o.len || 1.0; P.cyl(0.026, 0.026, L, 5, 'grip', [0, L * 0.3, 0]); P.box(0.32, 0.24, 0.04, o.blade || 'blade', [0.14, L * 0.75, 0]); P.cone(0.08, 0.2, 4, 'acc', [-0.03, L * 0.8 + 0.12, 0]); }, tip: (o) => (o.len || 1.0) * 0.8 },
  gun: { cls: 'gun', zfwd: 1, build(P, o) { const L = o.len || 0.3; P.box(0.05, 0.14, 0.07, 'grip', [0, 0, 0], [0.25, 0, 0]); P.box(0.055, 0.07, L, o.blade || 'metal', [0, 0.08, L / 2 - 0.03]); P.box(0.03, 0.03, 0.05, 'acc', [0, 0.12, 0.02]); }, tip: () => 0.12, muzzle: (o) => [0, (o.len || 0.3) - 0.02, -0.08] },
  rifle: { cls: 'rifle', zfwd: 1, two: [0, 0.42, -0.07], build(P, o) { P.box(0.06, 0.16, 0.07, 'grip', [0, 0, 0], [0.25, 0, 0]); P.box(0.08, 0.1, 0.5, o.body || 'metal', [0, 0.1, 0.18]); P.box(0.05, 0.05, 0.5, 'metal', [0, 0.11, 0.66]); P.box(0.07, 0.08, 0.24, o.stock || 'acc', [0, 0.06, -0.18]);
      P.box(0.05, 0.16, 0.06, 'metal', [0, -0.02, 0.28]); P.cyl(0.035, 0.035, 0.12, 6, 'metal', [0, 0.11, 0.95], [Math.PI / 2, 0, 0]); }, tip: () => 0.15, muzzle: () => [0, 1.0, -0.11] },
  fist: { cls: 'fist', build(P, o) { P.sph(0.075, o.blade || 'glove', [0, 0.0, 0.01], undefined, [1.1, 1.05, 1.15]); P.cyl(0.07, 0.065, 0.1, 6, o.cuff || 'acc', [0, 0.09, 0]); if (o.spikes) for (let i = -1; i <= 1; i++) P.spike(0.02, 0.08, 'metal', [i * 0.04, 0.0, 0.07], [0, 0, 1]); }, tip: () => 0.05 },
  claw: { cls: 'fist', build(P, o) { P.sph(0.09, o.blade || 'skin', [0, -0.02, 0], undefined, [1.1, 1, 1.1]); for (let i = -1; i <= 1; i++) P.spike(0.025, 0.3, o.claw || 'hornc', [i * 0.05, -0.05, 0.06], [0, -1, 0.5]); }, tip: () => 0.3 },
  none: { cls: 'magic', glow: () => [0, 0.0, 0.08], build() {}, tip: () => 0.05 },
};

// ---------------------------------------------------------------------------------------------------------------- hair (bone head = H, bone hair = Q (sways), all in head space: head centre at y 0.11)
const HC = 0.11, HR = 0.118;   // head centre height above the neck pivot, head radius
const cap = (H, c, o = {}) => { H.dome(HR * (o.r || 1.08), c, [0, HC + (o.y || 0.01), -(o.back || 0.012)], [o.tilt ?? -0.5, 0, 0], [1.02, o.h || 1.05, 1.08], 9, 4, o.cut || 0.5); H.sph(HR * 0.98, c, [0, HC - 0.01, -0.035], undefined, [1.02, 1.0, 0.9], 8, 5); };
const bangs = (H, c, n = 5, len = 0.09, spread = 0.16, o = {}) => { for (let i = 0; i < n; i++) { const x = (i / Math.max(1, n - 1) - 0.5) * spread; H.spike(0.026, len + (i % 2) * 0.02, c, [x, HC + 0.09, HR * 0.86], [x * 1.4 + (o.side || 0), -1, 0.35], 4, 0.55); } };
export const HAIR = {
  /** short neat cap with fringe */
  short(H, Q, o) { cap(H, 'hair', o); bangs(H, 'hair', 5, 0.07); },
  /** big spikes up and back (Cloud-like): n spikes, len */
  spiky(H, Q, o) { cap(H, 'hair', { h: 1.0 }); const n = o.n || 7, len = o.len || 0.2, up = o.up ?? 0.5;
    for (let i = 0; i < n; i++) { const a = -1.3 + (i / (n - 1)) * 2.6; H.spike(0.05, len * (0.8 + 0.3 * Math.cos(a)), 'hair', [Math.sin(a) * 0.08, HC + 0.08, -0.03 + Math.cos(a) * 0.02], [Math.sin(a) * 0.9, up + 0.3, -0.7], 4, 0.8); }
    for (let i = 0; i < 3; i++) H.spike(0.035, 0.12, 'hair', [(i - 1) * 0.06, HC + 0.08, 0.1], [(i - 1) * 0.5, -0.6, 1], 4, 0.6); },
  /** shaggy medium (Squall / Bartz): side locks over the ears, nape */
  shaggy(H, Q, o) { cap(H, 'hair', { h: 1.0, r: 1.1 }); bangs(H, 'hair', 6, o.bang || 0.1, 0.18); for (const s of [-1, 1]) H.spike(0.04, 0.14, 'hair', [s * 0.11, HC + 0.02, 0.0], [s * 0.3, -1, 0.1], 4, 0.6); H.slab(0.2, 0.12, o.len || 0.14, 0.06, 'hair', [0, HC + 0.03, -0.1], [0.2, 0, 0]); },
  /** long straight hair to the back (Sephiroth / Kuja / Tifa): len, tip width, front locks */
  long(H, Q, o) { cap(H, 'hair', o); bangs(H, 'hair', o.bn ?? 4, 0.08, 0.14); Q.slab(o.wid || 0.26, o.tip || 0.16, o.len || 0.7, 0.07, 'hair', [0, 0.0, 0.0], [0.08, 0, 0]);
    if (o.locks) for (const s of [-1, 1]) H.slab(0.05, 0.03, o.locks, 0.03, 'hair', [s * 0.1, HC + 0.06, 0.07], [0.0, 0, s * 0.05]); },
  /** ponytail from the crown / nape */
  pony(H, Q, o) { cap(H, 'hair', o); bangs(H, 'hair', 5, 0.08, 0.15); Q.sph(0.04, o.tie || 'acc', [0, o.high ? 0.08 : 0.0, -0.02]); Q.slab(0.1, 0.04, o.len || 0.45, 0.07, 'hair', [0, o.high ? 0.08 : 0.0, -0.02], [0.35, 0, 0]); if (o.locks) for (const s of [-1, 1]) H.slab(0.04, 0.025, o.locks, 0.03, 'hair', [s * 0.1, HC + 0.05, 0.07]); },
  /** bob / chin-length (Yuna / Prishe) with an optional long tail (Yuna's back tail) */
  bob(H, Q, o) { cap(H, 'hair', { ...o, r: 1.1 }); bangs(H, 'hair', 5, 0.09, 0.16); for (const s of [-1, 1]) H.slab(0.07, 0.06, o.side || 0.16, 0.05, 'hair', [s * 0.11, HC + 0.05, 0.01], [0, 0, s * 0.12]); H.slab(0.22, 0.18, 0.16, 0.05, 'hair', [0, HC + 0.05, -0.1]); if (o.tail) Q.slab(0.06, 0.04, o.tail, 0.05, 'hair', [0, -0.04, 0], [0.12, 0, 0]); },
  /** side-swept (Lightning): long lock over one shoulder */
  side(H, Q, o) { cap(H, 'hair', { ...o, r: 1.1 }); bangs(H, 'hair', 5, 0.1, 0.16, { side: 0.3 }); H.slab(0.08, 0.05, o.len || 0.3, 0.05, 'hair', [0.11, HC + 0.05, 0.05], [0.1, 0, 0.15]); H.slab(0.2, 0.15, 0.14, 0.05, 'hair', [0, HC + 0.05, -0.1]); },
  /** messy wild (Jecht / Laguna-free): spikes back + long shag */
  wild(H, Q, o) { HAIR.spiky(H, Q, { n: 6, len: 0.15, up: 0.1 }); Q.slab(0.26, 0.24, o.len || 0.3, 0.08, 'hair', [0, 0, 0]); },
  /** twin buns / pigtails (Shantotto) */
  twin(H, Q, o) { cap(H, 'hair', { r: 1.12 }); bangs(H, 'hair', 5, 0.08, 0.18); for (const s of [-1, 1]) { H.sph(0.07, 'hair', [s * 0.15, HC + 0.06, -0.03]); H.slab(0.05, 0.03, o.len || 0.14, 0.04, 'hair', [s * 0.17, HC + 0.02, -0.03], [0, 0, s * 0.4]); } },
  /** long braid with a ribbon and bangs (Aerith) */
  braid(H, Q, o) { cap(H, 'hair', { r: 1.1 }); bangs(H, 'hair', 5, 0.09, 0.17); for (const s of [-1, 1]) H.slab(0.05, 0.03, 0.2, 0.04, 'hair', [s * 0.115, HC + 0.04, 0.03], [0, 0, s * 0.08]);
    H.slab(0.18, 0.14, 0.14, 0.05, 'hair', [0, HC + 0.06, -0.1]); Q.box(0.2, 0.08, 0.04, o.ribbon || 'acc', [0, 0.02, 0.0]); for (let i = 0; i < 4; i++) Q.sph(0.045 - i * 0.004, 'hair', [0, -0.05 - i * 0.09, -0.02], undefined, [1, 1.25, 0.9]); Q.cone(0.03, 0.08, 4, 'hair', [0, -0.42, -0.02], [Math.PI, 0, 0]); },
  /** long wild silver hair with tendrils (Cloud of Darkness / Kuja) */
  mane(H, Q, o) { cap(H, 'hair', { r: 1.12 }); bangs(H, 'hair', 4, 0.1, 0.15); for (let i = 0; i < (o.n || 6); i++) { const a = (i / ((o.n || 6) - 1) - 0.5) * 2.4; Q.spike(0.05, o.len || 0.6, 'hair', [Math.sin(a) * 0.1, 0.02, 0], [Math.sin(a) * 0.6, -1, -0.25], 4, 0.5); } },
  none() {},
};
export const HELM = {
  /** closed knight helm (WoL / Cecil / Garland / Golbez / Gabranth): visor slit, optional plume, horns, crest, wings */
  helm(H, Q, o) { const c = o.hc || 'metal'; H.sph(HR * 1.18, c, [0, HC + 0.01, 0], undefined, [1, 1.12, 1.1], 9, 6);
    if (o.face) { H.box(0.16, 0.08, 0.05, 'skin', [0, HC - 0.01, HR * 1.02]); H.box(0.17, 0.03, 0.06, c, [0, HC + 0.045, HR * 1.04]); for (const s of [-1, 1]) H.box(0.02, 0.016, 0.02, 'eye', [s * 0.035, HC + 0.01, HR * 1.25]); }
    else { H.box(0.17, 0.025, 0.05, 'eye', [0, HC + 0.02, HR * 1.14]); H.box(0.025, 0.08, 0.05, 'eye', [0, HC - 0.025, HR * 1.16]); }
    if (o.crest) H.box(0.03, 0.08, 0.26, o.crest, [0, HC + 0.14, -0.01]);
    if (o.plume) Q.slab(0.06, 0.1, o.plume, 0.05, o.plumeC || 'acc', [0, 0.1, 0.06], [0.6, 0, 0]);
    if (o.horn) for (const s of [-1, 1]) { H.spike(0.045, o.horn, o.hornc || 'hornc', [s * 0.12, HC + 0.06, 0], [s * (o.spread || 1.2), o.up ?? 0.6, 0.1], 5); if (o.horn2) H.spike(0.03, o.horn2, o.hornc || 'hornc', [s * (0.12 + o.horn * 0.6), HC + 0.06 + o.horn * 0.4, 0], [s * 0.15, 1, 0.1], 4); }
    if (o.tall) for (const s of [-1, 1]) H.spike(0.022, o.tall, o.tallC || 'gold', [s * 0.04, HC + 0.12, 0.04], [s * 0.12, 1, -0.05], 4, 0.6);
    if (o.wing) for (const s of [-1, 1]) H.spike(0.06, o.wing, o.wc || 'acc', [s * 0.13, HC + 0.05, -0.02], [s * 0.6, 0.7, -0.6], 3, 0.25);
    if (o.fins) for (let i = 0; i < o.fins; i++) H.spike(0.04, 0.2 + i * 0.04, o.wc || c, [0, HC + 0.12 - i * 0.03, -0.02 - i * 0.04], [0, 0.7 - i * 0.25, -1], 3, 0.3); },
  /** dragoon (Kain): pointed helm with a face opening and dorsal fins */
  dragoon(H, Q, o) { const c = o.hc || 'metal'; H.sph(HR * 1.16, c, [0, HC + 0.01, -0.01], undefined, [1, 1.1, 1.12], 9, 6); H.box(0.13, 0.08, 0.04, 'skin', [0, HC - 0.02, HR * 1.06]); H.spike(0.04, 0.16, c, [0, HC + 0.1, 0.08], [0, 0.3, 1], 4, 0.6);
    for (let i = 0; i < 4; i++) H.spike(0.035, 0.22 - i * 0.03, o.wc || c, [0, HC + 0.12 - i * 0.04, -0.04 - i * 0.04], [0, 0.6 - i * 0.2, -1], 3, 0.3); for (const s of [-1, 1]) H.spike(0.04, 0.2, o.wc || c, [s * 0.12, HC + 0.08, -0.02], [s * 0.6, 0.8, -0.5], 3, 0.3); },
  /** the Onion Knight's round helm with a top spike */
  onion(H, Q, o) { H.dome(HR * 1.2, o.hc || 'metal', [0, HC + 0.01, 0], [0, 0, 0], [1, 1.1, 1.05], 9, 4, 0.55); H.box(0.25, 0.035, 0.05, 'acc', [0, HC + 0.02, 0.1]); H.cone(0.035, 0.13, 5, 'acc', [0, HC + 0.19, 0]); for (const s of [-1, 1]) H.spike(0.05, 0.16, o.wc || 'acc', [s * 0.12, HC + 0.06, -0.02], [s * 0.6, 0.6, -0.4], 3, 0.3); },
  /** wizard hat (Shantotto) */
  hat(H, Q, o) { H.cyl(0.24, 0.24, 0.02, 9, 'hat', [0, HC + 0.08, 0]); H.cone(0.13, o.h || 0.4, 7, 'hat', [0, HC + 0.08 + (o.h || 0.4) / 2, -0.02], [-0.2, 0, 0.12]); },
  /** crown + long hair (Emperor) */
  crown(H, Q, o) { HAIR.long(H, Q, { len: o.len || 0.55, tip: 0.18, locks: 0.18 }); H.cyl(0.13, 0.12, 0.05, 8, 'gold', [0, HC + 0.1, 0]); for (let i = 0; i < 7; i++) { const a = -1.3 + (i / 6) * 2.6; H.spike(0.025, 0.08 + (i === 3 ? 0.18 : i % 2 ? 0.04 : 0.1), 'gold', [Math.sin(a) * 0.12, HC + 0.12, Math.cos(a) * 0.1], [Math.sin(a) * 0.5, 1, Math.cos(a) * 0.3], 4, 0.6); } },
  /** jester (Kefka): hair tied up in a tall plume with feathers */
  jester(H, Q, o) { cap(H, 'hair', { r: 1.05 }); H.cyl(0.04, 0.05, 0.1, 6, 'acc', [0, HC + 0.16, -0.02]); for (let i = 0; i < 5; i++) { const a = (i - 2) * 0.35; H.spike(0.03, 0.18 + (i % 2) * 0.06, i % 2 ? 'hair' : 'gold', [0, HC + 0.2, -0.02], [Math.sin(a), 1, -0.4], 4, 0.4); } H.spike(0.04, 0.2, 'sub', [0.03, HC + 0.18, -0.02], [0.8, 0.4, -0.5], 4, 0.3); },
  /** Ultimecia: tall silver-white hair swept up into a two-horned headdress */
  sorceress(H, Q, o) { HAIR.long(H, Q, { len: o.len || 0.7, tip: 0.2, wid: 0.3, locks: 0.3 }); H.cyl(0.11, 0.13, 0.08, 8, o.hc || 'acc', [0, HC + 0.13, -0.01]); for (const s of [-1, 1]) { H.spike(0.035, 0.3, o.hornc || 'hornc', [s * 0.1, HC + 0.14, 0], [s * 1, 0.9, -0.2], 5); H.spike(0.025, 0.14, o.hornc || 'hornc', [s * 0.3, HC + 0.33, -0.05], [s * 0.1, 1, 0], 4); } },
  /** Exdeath: huge horned great helm */
  exdeath(H, Q, o) { H.sph(HR * 1.35, o.hc || 'metal', [0, HC + 0.02, 0], undefined, [1.05, 1.2, 1.1], 9, 6); H.box(0.2, 0.03, 0.05, 'eye', [0, HC + 0.02, HR * 1.4]); H.cone(0.08, 0.3, 4, 'gold', [0, HC + 0.25, 0.03], [-0.1, 0, 0]); for (const s of [-1, 1]) { H.spike(0.06, 0.45, 'hornc', [s * 0.15, HC + 0.08, 0], [s * 1, 0.8, -0.2], 5); H.spike(0.04, 0.2, 'gold', [s * 0.1, HC + 0.15, 0.1], [s * 0.4, 1, 0.3], 4, 0.5); } },
  /** Gilgamesh: red kabuto-like helm with a crest and a skull mouthpiece */
  kabuto(H, Q, o) { H.sph(HR * 1.18, o.hc || 'main', [0, HC + 0.01, 0], undefined, [1, 1.1, 1.08], 9, 6); H.box(0.16, 0.06, 0.06, 'eye', [0, HC + 0.01, HR * 1.12]); H.box(0.14, 0.06, 0.08, o.mouth || 'hc', [0, HC - 0.07, HR * 1.05]); for (const s of [-1, 1]) H.spike(0.04, 0.32, 'gold', [s * 0.08, HC + 0.12, 0.08], [s * 0.7, 1, 0.3], 4, 0.4); H.spike(0.03, 0.2, 'hair', [0, HC + 0.14, -0.04], [0, 1, -0.4], 4, 0.6); },
  /** Feral Chaos: horned beast head */
  beast(H, Q, o) { H.sph(0.17, 'skin', [0, HC, 0.02], undefined, [1.1, 1, 1.2], 9, 6); H.box(0.2, 0.04, 0.06, 'eye', [0, HC + 0.03, 0.19]); H.box(0.16, 0.08, 0.12, 'skin', [0, HC - 0.1, 0.15]); for (let i = -2; i <= 2; i++) H.spike(0.015, 0.05, 'hornc', [i * 0.03, HC - 0.07, 0.21], [0, -1, 0.2]);
    for (const s of [-1, 1]) { H.spike(0.07, 0.5, 'hornc', [s * 0.13, HC + 0.12, -0.02], [s * 0.9, 0.6, -0.6], 5); H.spike(0.045, 0.3, 'hornc', [s * 0.18, HC - 0.02, 0.0], [s, -0.3, -0.2], 4); } for (let i = 0; i < 5; i++) Q.spike(0.05, 0.3, 'hair', [(i - 2) * 0.07, 0.0, 0], [(i - 2) * 0.3, 0.3, -1], 4, 0.5); },
  /** Golbez: dark horned helm with a wide crown fin */
  golbez(H, Q, o) { HELM.helm(H, Q, { hc: 'metal' }); for (const s of [-1, 1]) { H.spike(0.05, 0.36, o.hornc || 'gold', [s * 0.13, HC + 0.1, 0], [s * 1.0, 1, 0.1], 4, 0.6); H.spike(0.035, 0.22, o.hornc || 'gold', [s * 0.1, HC + 0.04, 0.1], [s * 1, -0.2, 0.3], 4, 0.5); } H.box(0.06, 0.12, 0.05, o.hornc || 'gold', [0, HC + 0.1, 0.14]); },
  /** Garland: huge horned helm */
  garland(H, Q, o) { H.sph(HR * 1.3, 'metal', [0, HC + 0.02, 0], undefined, [1.05, 1.12, 1.15], 9, 6); H.box(0.18, 0.05, 0.05, 'eye', [0, HC + 0.02, HR * 1.4]); for (let i = -2; i <= 2; i++) H.box(0.012, 0.08, 0.03, 'metal', [i * 0.03, HC - 0.04, HR * 1.42]);
    for (const s of [-1, 1]) { H.spike(0.06, 0.55, o.hornc || 'hornc', [s * 0.16, HC + 0.1, 0], [s * 1.4, 0.35, 0.2], 5); H.spike(0.04, 0.25, o.hornc || 'hornc', [s * 0.13, HC + 0.18, 0.02], [s * 0.4, 1, 0.1], 4); } },
  /** headband / bandana with tails (Firion / Jecht / Laguna-like) over a hair style */
  band(H, Q, o) { (HAIR[o.hair || 'short'])(H, Q, o); H.cyl(HR * 1.1, HR * 1.12, 0.045, 9, o.bandC || 'acc', [0, HC + 0.05, -0.005], [-0.18, 0, 0]); Q.slab(0.05, 0.035, o.tails || 0.24, 0.025, o.bandC || 'acc', [0.03, -0.01, 0.01], [0.3, 0, 0.15]); },
  none() {},
};

// ---------------------------------------------------------------------------------------------------------------- the humanoid
/** builds the shared skinned geometry of one character (costume applied through the palette) */
/** which side (+1 = +x, -1 = -x) of a weapon model is its cutting edge; 0 = no edge (guns, staffs, fists ...) */
const EDGED = new Set(['sword', 'big', 'katana', 'gunblade', 'blitz', 'saber', 'dagger', 'axe']);
function edgeSide(wd, o) { const k = Object.keys(WEAPONS).find((n) => WEAPONS[n] === wd); return EDGED.has(k) ? (k === 'big' && o.spine ? -1 : 1) : 0; }
export function buildTemplate(def, costume) {
  const pal = costumePalette(def, costume), lay = skeletonLayout(def), { w, L, sw } = lay;
  const parts = {}; const P = (bone) => parts[bone] || (parts[bone] = new Part(pal, B[bone]));
  const o = def.o || {}, sleeve = def.sleeves || 'long', legs = def.legs || 'pants', skin = def.bodySkin || 'skin', fem = !!def.fem, tor = o.torso || 1;
  const chestC = def.chest || 'main', armC = sleeve === 'metal' ? 'metal' : sleeve === 'bare' ? skin : def.sleeveC || 'main', bulk = def.bulk || 1;
  // ---- pelvis, abdomen, chest
  const pw = (fem ? 0.165 : 0.15) * w;
  P('hips').cyl(pw * 0.95, pw, 0.17, 8, legs === 'bare' ? skin : def.pelvis || 'sub', [0, -0.02, 0], [0, 0, 0], [1, 1, 0.72]);
  P('hips').cyl(pw * 1.03, pw * 1.05, 0.055, 8, def.belt || 'acc', [0, 0.06, 0], [0, 0, 0], [1, 1, 0.75]);
  if (def.buckle) P('hips').box(0.07, 0.06, 0.03, def.buckle, [0, 0.06, pw * 0.75]);
  P('spine').cyl(0.135 * w * bulk, (fem ? 0.125 : 0.14) * w, 0.2, 8, def.abs || def.waist || chestC, [0, 0.1, 0], [0, 0, 0], [1, 1, 0.7]);
  const cw = (fem ? 0.175 : 0.195) * w * bulk;
  P('chest').cyl(cw, 0.14 * w * bulk, 0.29 * tor, 8, chestC, [0, 0.13 * tor, 0], [0, 0, 0], [1, 1, 0.66]);
  P('chest').cyl(0.06, 0.065, 0.1, 6, skin, [0, 0.29 * tor, 0]);
  if (fem) for (const s of [-1, 1]) P('chest').sph(0.05 * w, def.bust || chestC, [s * 0.055 * w, 0.15 * tor, cw * 0.42], undefined, [1, 0.85, 0.75], 6, 4);
  if (def.bare === 'v') P('chest').box(0.07 * w, 0.2, 0.04, skin, [0, 0.17 * tor, cw * 0.62], [0.15, 0, 0]);
  else if (def.bare) P('chest').box(cw * 1.0, 0.18, 0.04, skin, [0, 0.16 * tor, cw * 0.6]);
  if (def.vest) for (const s of [-1, 1]) P('chest').box(cw * 0.55, 0.3 * tor, 0.03, def.vest, [s * cw * 0.5, 0.13 * tor, cw * 0.63], [0, s * 0.15, 0]);
  if (def.collar) { const fur = def.collar === 'fur'; P('chest').cyl(fur ? 0.17 : 0.12, fur ? 0.2 : 0.14, fur ? 0.11 : 0.08, fur ? 9 : 7, fur ? (def.collarC || 0xf2efe8) : (def.collarC || 'acc'), [0, 0.28 * tor, -0.01], [0, 0, 0], [1.1, 1, 1]); }
  if (def.tabard) { P('hips').box(0.17 * w, 0.48, 0.02, def.tabard, [0, -0.28, pw * 0.74]); P('hips').box(0.17 * w, 0.5, 0.02, def.tabard, [0, -0.28, -pw * 0.74]); }
  if (def.sash) P('hips').slab(0.08, 0.06, def.sash.len || 0.4, 0.02, def.sash.c || 'acc', [0.08 * w, 0.05, pw * 0.7], [0, 0, 0.1]);
  if (def.plate) { P('chest').cyl(cw * 1.08, cw * 0.84, 0.3 * tor, 8, def.plateC || 'metal', [0, 0.15 * tor, 0.01], [0, 0, 0], [1, 1, 0.78]); if (def.plateTrim) P('chest').box(cw * 1.3, 0.04, 0.04, def.plateTrim, [0, 0.27 * tor, cw * 0.55]); }
  if (def.gem) P('chest').oct(0.045, def.gem, [0, 0.12 * tor, cw * 0.72]);
  // shoulder armour
  const padC = def.padC || 'metal';
  for (const s of [-1, 1]) {
    const side = s < 0 ? 'armR' : 'armL', A = P(side);
    if (def.pads === 'round' || (def.pads === 'one' && s > 0) || def.plate) A.sph(0.1 * Math.max(1, w * 0.9) * (def.padS || 1), padC, [s * 0.02, 0.0, 0], undefined, [1.15, 0.8, 1.1], 7, 4);
    if (def.pads === 'spiked') { A.sph(0.1 * Math.max(1, w * 0.9) * (def.padS || 1), padC, [s * 0.02, 0.0, 0], undefined, [1.2, 0.8, 1.15], 7, 4); A.spike(0.05, 0.22 * (def.padS || 1), def.spikeC || padC, [s * 0.06, 0.05, 0], [s * 0.6, 1, 0]); A.spike(0.04, 0.16 * (def.padS || 1), def.spikeC || padC, [s * 0.1, 0.0, -0.03], [s * 1, 0.4, -0.2]); }
    if (def.pads === 'tall') { A.box(0.16 * (def.padS || 1), 0.06, 0.16, padC, [s * 0.04, 0.05, 0], [0, 0, s * 0.35]); A.box(0.03, 0.22 * (def.padS || 1), 0.13, def.spikeC || padC, [s * 0.08, 0.14, 0], [0, 0, -s * 0.1]); }
  }
  // ---- legs (thigh / shin / foot bones)
  const lw = (def.baggy ? 1.35 : 1) * (fem ? 0.075 : 0.078) * w * (def.legBulk || 1);
  for (const s of [-1, 1]) {
    const R = s < 0 ? 'R' : 'L', T = P('leg' + R), K = P('shin' + R), F = P('foot' + R), lc = legs === 'bare' ? skin : def.legC || 'sub', short = legs === 'shorts' || (o.shortLeg === R);
    T.seg(lw * 1.08, lw * 0.82, L.thigh + 0.02, lc, 7, [0, 0.02, 0]);
    K.sph(lw * 0.8, legs === 'armor' ? 'metal' : lc, [0, 0, 0.01], undefined, [1, 1, 1], 6, 4);
    K.seg(lw * 0.82, lw * 0.6, L.shin, short || legs === 'tights' ? (def.shinC || skin) : (legs === 'armor' ? 'metal' : lc), 7);
    if (legs === 'armor') { K.box(lw * 1.5, L.shin * 0.75, 0.05, def.greaveC || 'metal', [0, -L.shin * 0.42, lw * 0.72]); K.cone(lw * 0.7, 0.12, 4, def.greaveC || 'metal', [0, 0.04, lw * 0.6], [0.4, 0, 0]); }
    if (def.boots) { const bh = def.boots === 'tall' ? L.shin * 0.8 : def.boots === 'mid' ? L.shin * 0.45 : 0.12; K.seg(lw * 0.78, lw * 0.7, bh, 'boot', 7, [0, -L.shin + bh, 0.0]); if (def.bootCuff) K.cyl(lw * 0.85, lw * 0.82, 0.04, 7, def.bootCuff, [0, -L.shin + bh, 0]); }
    if (legs !== 'barefoot') { F.box(0.085 * w, 0.075, 0.13, 'boot', [0, -0.035, 0.025]); F.box(0.08 * w, 0.055, 0.1, 'boot', [0, -0.045, 0.12], [0.25, 0, 0]); }
    else { F.box(0.07 * w, 0.05, 0.18, skin, [0, -0.04, 0.05]); }
  }
  // ---- arms (upper / fore / hand); index R = the weapon arm at -X
  const wide = def.wideSleeves || 0, aw = 0.052 * Math.max(0.85, w * 0.92) * (def.armBulk || 1);
  for (const s of [-1, 1]) {
    const R = s < 0 ? 'R' : 'L', U = P('arm' + R), Fo = P('fore' + R), Hn = P('hand' + R);
    U.seg(aw * 1.05, aw * 0.9, L.upper + 0.03, armC, 6, [0, 0.02, 0]);
    const foreC = sleeve === 'short' || sleeve === 'bare' ? skin : armC;
    Fo.sph(aw * 0.85, foreC, [0, 0, 0], undefined, [1, 1, 1], 6, 4); Fo.seg(aw * 0.88, aw * 0.68, L.fore, foreC, 6);
    if (wide) Fo.cyl(aw * 0.9, aw * (1.2 + wide), L.fore * 0.7, 7, def.wideC || armC, [0, -L.fore * 0.6, 0], [0, 0, 0], [1, 1, 1], true);
    if (def.glove) Fo.seg(aw * 0.78, aw * 0.74, L.fore * (def.glove === 'long' ? 0.75 : 0.35), 'glove', 6, [0, -L.fore * (def.glove === 'long' ? 0.25 : 0.65), 0]);
    if (def.cuffs) Fo.cyl(aw * 0.85, aw * 0.85, 0.04, 6, def.cuffs === 1 ? 'acc' : def.cuffs, [0, -L.fore * 0.7, 0]);
    if (def.bracers) Fo.seg(aw * 0.92, aw * 0.85, L.fore * 0.55, def.bracers === 1 ? 'metal' : def.bracers, 6, [0, -L.fore * 0.4, 0]);
    Hn.box(0.065, 0.085, 0.045, def.glove ? 'glove' : skin, [0, -0.04, 0.005]);
    Hn.box(0.025, 0.05, 0.03, def.glove ? 'glove' : skin, [s * -0.035, -0.025, 0.02], [0, 0, s * 0.4]);
  }
  // ---- head (+ face) / hair / helm
  const Hd = P('head'), Q = P('hair');
  if (!def.noHead) {
    Hd.sph(HR, def.face || skin, [0, HC, 0.005], undefined, [0.92, 1.1, 1.0], 9, 7);
    Hd.sph(0.075, def.face || skin, [0, HC - 0.065, 0.03], undefined, [1.0, 0.75, 0.95], 7, 4);   // jaw
    if (def.ears) for (const s of [-1, 1]) Hd.spike(0.03, def.ears, def.face || skin, [s * 0.1, HC + 0.01, -0.01], [s, 0.35, -0.2], 3, 0.4);
    if (!def.helm || HELM[def.helm] === HELM.band || def.helm === 'crown' || def.helm === 'jester' || def.helm === 'sorceress' || def.helm === 'hat' || def.helm === 'dragoon') {
      for (const s of [-1, 1]) { Hd.box(0.032, 0.022, 0.02, 'eye', [s * 0.042, HC + 0.005, HR * 0.95]); if (def.eyeC) Hd.box(0.014, 0.014, 0.02, def.eyeC, [s * 0.042, HC + 0.005, HR * 0.97]); }
      if (def.paint) { Hd.box(0.17, 0.05, 0.03, def.paint, [0, HC + 0.04, HR * 0.9]); }
      if (def.mask) Hd.box(0.2, 0.06, 0.04, def.mask, [0, HC - 0.04, HR * 0.9]);
      if (def.beard) Hd.box(0.14, 0.07, 0.06, 'hair', [0, HC - 0.09, 0.075]);
    }
  }
  const ho = def.ho || {};
  if (def.helm && HELM[def.helm]) HELM[def.helm](Hd, Q, { ...ho, hair: def.hair });
  else if (def.hair && HAIR[def.hair]) HAIR[def.hair](Hd, Q, ho);
  if (def.helm && def.hair && def.helm !== 'band' && def.helm !== 'crown' && def.helm !== 'sorceress' && HAIR[def.hair] && def.hairUnder) HAIR[def.hair](Hd, Q, ho);
  if (def.headAcc) def.headAcc(Hd, Q);
  // ---- skirts / coats / capes / wings / tails / scarves
  const sk = def.skirt;
  if (sk) { const S = P('skirt'), len = sk.len || 0.4, r0 = (sk.r0 || 0.17) * w, r1 = (sk.r1 || 0.26) * w; S.cyl(r0, r1, len, sk.seg || 8, sk.c || 'main', [0, -len / 2, 0], [0, 0, 0], [1, 1, sk.z || 0.8], true);
    S.cyl(r0 * 0.98, r1 * 0.98, len, sk.seg || 8, sk.c2 || sk.c || 'main', [0, -len / 2, 0], [0, Math.PI / (sk.seg || 8), 0], [1, 1, sk.z || 0.8], true);
    if (sk.trim) S.cyl(r1 * 1.01, r1 * 1.03, 0.05, sk.seg || 8, sk.trim, [0, -len + 0.025, 0], [0, 0, 0], [1, 1, sk.z || 0.8], true);
    if (sk.belt) S.cyl(r0 * 1.04, r0 * 1.04, 0.05, sk.seg || 8, sk.belt, [0, -0.02, 0], [0, 0, 0], [1, 1, sk.z || 0.8]); }
  if (def.coat) { const c = def.coat, len = c.len || 0.8, cc = c.c || 'main'; P('coat').slab(0.3 * w, (c.flare || 0.44) * w, len, 0.035, cc, [0, 0, -0.06], [0.05, 0, 0]); if (c.trim) P('coat').slab(0.34 * w, (c.flare || 0.44) * w, 0.05, 0.04, c.trim, [0, -len + 0.03, -0.065]);
    if (c.front !== false) for (const s of [-1, 1]) { const T = P(s < 0 ? 'legR' : 'legL'); T.slab(0.13 * w, 0.17 * w, len * 0.92, 0.03, cc, [s * 0.025, 0.06, 0.075 * w], [-0.06, 0, s * 0.06]); if (c.trim) T.slab(0.14 * w, 0.17 * w, 0.04, 0.035, c.trim, [s * 0.025, 0.06 - len * 0.88, 0.078 * w]); }
    if (c.sides) for (const s of [-1, 1]) { const T = P(s < 0 ? 'legR' : 'legL'); T.slab(0.06, 0.12, len * 0.9, 0.03, cc, [s * 0.09 * w, 0.06, -0.01], [0, 0, s * 0.12]); } }
  if (def.loin) { const l = def.loin; P('skirt').slab(0.16 * w, 0.18 * w, l.len || 0.4, 0.025, l.c || 'acc', [0, -0.02, pw * 0.76], [-0.05, 0, 0]); if (l.back) P('coat').slab(0.2 * w, 0.24 * w, l.back, 0.025, l.c2 || l.c || 'acc', [0, -0.06, 0.0]); }
  if (def.cape) { const c = def.cape, len = c.len || 0.9, C = P('cape'); C.slab((c.w || 0.42) * w, (c.w2 || 0.62) * w, len, 0.03, 'cape', [0, 0, 0], [0.08, 0, 0]); if (c.lining) C.slab((c.w || 0.42) * w * 0.97, (c.w2 || 0.62) * w * 0.97, len * 0.98, 0.02, c.lining, [0, -0.01, 0.018], [0.08, 0, 0]);
    if (c.trim) C.box((c.w || 0.42) * w * 1.05, 0.05, 0.06, c.trim, [0, 0.01, 0.02]);
    if (c.rag) for (let i = -1; i <= 1; i++) C.cone(0.07, 0.16, 3, 'cape', [i * 0.18 * w * (c.w2 || 0.62) / 0.62, -len - 0.04, 0.03], [Math.PI, 0, 0]);
    if (c.half) C.slab(0.2, 0.3, len * 0.6, 0.03, c.half, [0.15 * w, 0, 0.02], [0.1, 0, -0.2]); }
  if (def.wings) { const wg = def.wings; for (const s of [-1, 1]) { if (wg.one && s !== wg.one) continue; const Wg = P(s < 0 ? 'wingR' : 'wingL'), n = wg.n || 4;
    for (let i = 0; i < n; i++) { const Ln = (wg.len || 1) * (1 - i * 0.12), a = 0.35 + i * (wg.fan || 0.28); Wg.spike(0.07 * (wg.fat || 1), Ln, i % 2 && wg.c2 ? wg.c2 : 'wing', [s * 0.04, 0.02 - i * 0.03, 0], [s * Math.cos(a), Math.sin(a) * (wg.up ?? 1), -0.25], 4, 0.35); }
    Wg.box(0.07, 0.07, 0.07, 'wing', [s * 0.04, 0.02, 0]); } }
  if (def.tail) { const t = def.tail; P('tail').slab(t.w || 0.05, 0.03, t.len || 0.6, 0.05, t.c || 'hair', [0, 0, 0], [0.3, 0, 0]); if (t.tip) P('tail').cone(0.06, 0.14, 5, t.tip, [0, -(t.len || 0.6) * 0.95 - 0.06, -(t.len || 0.6) * 0.3], [Math.PI + 0.3, 0, 0]); }
  if (def.scarf) { const S = P('scarf'); S.cyl(0.11, 0.12, 0.07, 7, def.scarfC || 'acc', [0, 0.0, 0.06]); S.slab(0.08, 0.1, def.scarf, 0.025, def.scarfC || 'acc', [0.04, -0.02, 0.0], [0.15, 0, 0]); }
  if (def.tendrils) { const S = P('cape'); for (let i = 0; i < def.tendrils; i++) { const a = (i - (def.tendrils - 1) / 2) * 0.55; S.spike(0.035, 0.9 + (i % 2) * 0.35, i % 2 ? 'acc' : 'sub', [Math.sin(a) * 0.12, -0.05, 0], [Math.sin(a) * 1.1, 0.25 - Math.abs(a) * 0.35, -0.6], 4, 0.5); } }
  if (def.backSwords) { const S = P('chest'); def.backSwords.forEach((c, i) => { const a = (i - (def.backSwords.length - 1) / 2) * 0.5; S.box(0.06, 0.9, 0.02, c, [Math.sin(a) * 0.35, 0.3 + Math.cos(a) * 0.3, -0.2], [0, 0, -a]); S.box(0.16, 0.035, 0.04, 'gold', [Math.sin(a) * 0.1, -0.08 + Math.cos(a) * 0.12, -0.19], [0, 0, -a]); }); }
  if (def.shield) { const sd = def.shield, F = P('foreL'); F.cyl(sd.r || 0.24, sd.r2 || sd.r || 0.24, 0.05, sd.seg || 7, sd.c || 'metal', [0.07, -L.fore * 0.55, 0.0], [0, 0, Math.PI / 2], [sd.tall || 1.3, 1, 1]); F.cyl((sd.r || 0.24) * 0.45, (sd.r || 0.24) * 0.45, 0.06, 6, sd.c2 || 'acc', [0.08, -L.fore * 0.55, 0.0], [0, 0, Math.PI / 2], [sd.tall || 1.3, 1, 1]); if (sd.rim) F.cyl((sd.r || 0.24) * 1.04, (sd.r || 0.24) * 1.04, 0.035, sd.seg || 7, sd.rim, [0.062, -L.fore * 0.55, 0], [0, 0, Math.PI / 2], [sd.tall || 1.3, 1, 1]); }
  if (def.extra) def.extra(P, pal, lay);
  // ---- weapons
  const wd = WEAPONS[def.weapon && def.weapon.t || 'sword'], od = def.off && def.off.t ? WEAPONS[def.off.t] : null;
  const zf = (pt, d) => { if (d && d.zfwd) for (const g of pt.gs) g.rotateX(-Math.PI / 2); };   // guns are modelled barrel-forward (+Z): turn the barrel onto the weapon axis (+Y)
  wd.build(P('wpnR'), def.weapon || {}); zf(P('wpnR'), wd); if (od) { const before = P('wpnL').gs.length; od.build(P('wpnL'), def.off); if (od.zfwd) P('wpnL').gs.slice(before).forEach((g) => g.rotateX(-Math.PI / 2)); }
  // ---- merge into one skinned geometry: every primitive moved from its bone's space to the bind (model) space, skin index = its bone, weight 1
  const gs = [];
  for (const name of Object.keys(parts)) { const pt = parts[name], wpos = lay.world[name]; for (const g of pt.gs) { g.translate(wpos[0], wpos[1], wpos[2]); const n = g.attributes.position.count, si = new Uint16Array(n * 4), sw2 = new Float32Array(n * 4); for (let i = 0; i < n; i++) { si[i * 4] = pt.bone; sw2[i * 4] = 1; } g.setAttribute('skinIndex', new THREE.Uint16BufferAttribute(si, 4)); g.setAttribute('skinWeight', new THREE.BufferAttribute(sw2, 4)); gs.push(g); } }
  const geo = mergeGeometries(gs, false); for (const g of gs) g.dispose(); geo.computeVertexNormals(); geo.computeBoundingBox(); geo.computeBoundingSphere();
  const wo = def.weapon || {}, oo = def.off || {};
  return { def, wd, od, pal, w, lay, geo, tris: geo.attributes.position.count / 3,
    edgeR: edgeSide(wd, wo), edgeL: od ? edgeSide(od, oo) : 0,
    tipR: wd.tip ? wd.tip(wo) : 0.8, tipL: od && od.tip ? od.tip(oo) : 0, glowR: wd.glow ? wd.glow(wo) : null, glowL: od && od.glow ? od.glow(oo) : null, muzzle: wd.muzzle ? wd.muzzle(wo) : null,
    trailC: new THREE.Color(def.trail || pal[wo.blade] || (typeof wo.blade === 'number' ? wo.blade : pal.blade)), glowC: new THREE.Color(def.glow || pal.acc) };
}
