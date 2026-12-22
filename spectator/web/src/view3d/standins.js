// Stand-in figures for viewers without an ISO: original low-poly fighters (standin_data.js, figures.js), animated by
// key poses with two-bone IK. Attack contact times are learned from hit events per (character, script). Streams with
// motion >= 0 use retail script numbers (10000-19999 attacks); mock streams (-1) use 100-399.
import * as THREE from 'three';
import { scriptClass, attackKind, isRealStream } from '../protocol.js';
import { STANDINS, GENERIC } from './standin_data.js';
import { buildTemplate, figureMaterial, BONE_NAMES, B, WEAPONS } from './figures.js';

const SOMETIMES_ARMED = new Set([9, 11, 30]);   // Bartz, Terra, Vaan
const templates = new Map();
function template(charId, costume) {
  const key = charId + ':' + costume; let t = templates.get(key);
  if (!t) { t = buildTemplate(STANDINS[charId] || GENERIC, costume); templates.set(key, t); }
  return t;
}
const clamp01 = (x) => Math.min(1, Math.max(0, x));
const smooth = (x) => { x = clamp01(x); return x * x * (3 - 2 * x); };
const easeIn = (x) => { x = clamp01(x); return x * x * (1.4 - 0.4 * x); };      // accelerating into the contact
const easeOut = (x) => { x = clamp01(x); return 1 - (1 - x) * (1 - x) * (1 - x); };   // decelerating follow-through

// ---------------------------------------------------------------------------------------------------------------- pose channels
// body: root translation (px py pz) / rotation (rx ry rz), hips (hx hy hz), spine (sx sy sz), chest (cx cy cz), head (nx ny nz),
// legs: thigh forward (lrx / llx) + outward (lrz / llz), knee bend (kr / kl), foot (frx / flx); ik = off hand on the weapon grip; trail / glow / glowL / flash = effects.
export const CH = ['px', 'py', 'pz', 'rx', 'ry', 'rz', 'hx', 'hy', 'hz', 'sx', 'sy', 'sz', 'cx', 'cy', 'cz', 'nx', 'ny', 'nz', 'lrx', 'lrz', 'kr', 'frx', 'llx', 'llz', 'kl', 'flx', 'ik', 'trail', 'glow', 'glowL', 'wspin'];
const C = Object.fromEntries(CH.map((n, i) => [n, i])), NCH = CH.length;
const V = (a) => new THREE.Vector3(a[0], a[1], a[2]);
class Pose {
  constructor() { this.ch = new Float32Array(NCH); this.R = { p: new THREE.Vector3(), d: new THREE.Vector3(0, 0, 1), z: new THREE.Vector3(0, 1, 0), pole: new THREE.Vector3(-1, -1, -0.4) }; this.L = { p: new THREE.Vector3(), d: new THREE.Vector3(0, 0, 1), z: new THREE.Vector3(0, 1, 0), pole: new THREE.Vector3(1, -1, -0.4) }; }
  copy(o) { this.ch.set(o.ch); for (const h of ['R', 'L']) { this[h].p.copy(o[h].p); this[h].d.copy(o[h].d); this[h].z.copy(o[h].z); this[h].pole.copy(o[h].pole); } return this; }
}
/** key: { b: {channel: value}, R: [hx,hy,hz, dx,dy,dz], L: [...] | 'grip', Rpole, Lpole } over a base pose -> a full Pose */
function resolve(key, base) {
  const p = new Pose().copy(base);
  if (key.b) for (const k in key.b) { if (!(k in C)) throw new Error('unknown channel ' + k); p.ch[C[k]] = key.b[k]; }
  if (key.R) { p.R.p.set(key.R[0], key.R[1], key.R[2]); if (key.R.length > 3) p.R.d.set(key.R[3], key.R[4], key.R[5]).normalize(); }
  if (key.L === 'grip') p.ch[C.ik] = 1; else if (key.L) { p.L.p.set(key.L[0], key.L[1], key.L[2]); if (key.L.length > 3) p.L.d.set(key.L[3], key.L[4], key.L[5]).normalize(); if (!key.b || key.b.ik === undefined) p.ch[C.ik] = 0; }
  if (key.Rpole) p.R.pole.set(...key.Rpole); if (key.Lpole) p.L.pole.set(...key.Lpole);
  for (const h of ['R', 'L']) if (key[h] && key[h].length > 3) defaultRoll(p[h]);
  return p;
}
const _a = new THREE.Vector3(), _b = new THREE.Vector3(), _c = new THREE.Vector3();
/** the blade's flat-face normal z (X = Y x Z is the edge side): default keeps the edge sideways (chest x) */
function defaultRoll(H) { _a.set(1, 0, 0); if (Math.abs(H.d.x) > 0.97) _a.set(0, 0, 1); H.z.crossVectors(_a, H.d).normalize(); }
function slerpV(a, b, u, out) {
  const d = Math.min(1, Math.max(-1, a.dot(b)));
  if (d > 0.9995) return out.copy(a).lerp(b, u).normalize();
  if (d < -0.9) { _c.set(0, 1, 0).addScaledVector(a, -a.y); if (_c.lengthSq() < 0.04) _c.set(0, 0, 1).addScaledVector(a, -a.z); if (_c.lengthSq() < 0.04) _c.set(1, 0, 0); _c.normalize();   // (nearly) opposite: sweep OVER the top, in the vertical plane through both, not out sideways
    if (d > -0.995 && Math.abs(a.x - b.x) > 0.3) { /* clearly different planes: ordinary slerp below is fine */ } else { const h = u < 0.5 ? u * 2 : (u - 0.5) * 2; return u < 0.5 ? slerpV(a, _c, h, out) : slerpV(_c, b, h, out); } }
  const th = Math.acos(d), s = Math.sin(th), k0 = Math.sin((1 - u) * th) / s, k1 = Math.sin(u * th) / s;
  return out.set(a.x * k0 + b.x * k1, a.y * k0 + b.y * k1, a.z * k0 + b.z * k1).normalize();
}
/** hands travel on arcs around their shoulder (so a swing sweeps, never cuts through the body) */
function lerpPose(a, b, u, out, shR, shL) {
  for (let i = 0; i < NCH; i++) out.ch[i] = a.ch[i] + (b.ch[i] - a.ch[i]) * u;
  for (const [h, sh] of [['R', shR], ['L', shL]]) {
    const A = a[h], Bb = b[h], O = out[h];
    _a.copy(A.p).sub(sh); _b.copy(Bb.p).sub(sh); const la = _a.length(), lb = _b.length();
    if (la > 1e-4 && lb > 1e-4) { slerpV(_a.divideScalar(la), _b.divideScalar(lb), u, _c); O.p.copy(_c).multiplyScalar(la + (lb - la) * u).add(sh); } else O.p.copy(A.p).lerp(Bb.p, u);
    slerpV(A.d, Bb.d, u, O.d); O.z.copy(A.z).lerp(Bb.z, u); if (O.z.lengthSq() < 1e-6) O.z.copy(A.z); O.z.normalize(); O.pole.copy(A.pole).lerp(Bb.pole, u);
  }
  return out;
}

// ---------------------------------------------------------------------------------------------------------------- stances + move sets (per weapon family)
// Hand targets are in the chest frame (x = the figure's left, y up, z forward; the right shoulder sits at about (-0.21, 0.17, 0)). Blade directions likewise.
const LEGS_LUNGE = { llx: 0.55, kl: 0.55, lrx: -0.45, kr: 0.3, py: -0.12 }, LEGS_WIDE = { llx: 0.2, lrx: -0.15, kl: 0.25, kr: 0.25, llz: 0.12, lrz: 0.12, py: -0.05 };
const REST_L = [0.25, -0.36, 0.1, 0, -0.2, 1];
export const STANCES = {
  sword: { b: { ...LEGS_WIDE, cy: -0.25, hy: -0.15 }, R: [-0.19, -0.26, 0.25, 0.15, 0.55, 1], L: REST_L },
  great: { b: { llx: 0.28, lrx: -0.22, kl: 0.35, kr: 0.35, llz: 0.15, lrz: 0.15, py: -0.08, cy: -0.3, hy: -0.2, cx: 0.06 }, R: [-0.22, -0.3, 0.24, 0.05, -0.35, 1], L: REST_L },
  katana: { b: { ...LEGS_WIDE, cy: -0.15 }, R: [-0.3, -0.38, 0.06, -0.35, -0.5, -1], L: REST_L },
  spear: { b: { ...LEGS_WIDE, cy: -0.2 }, R: [-0.25, -0.14, 0.2, 0.0, 1, 0.12], L: REST_L },
  staff: { b: { llx: 0.1, lrx: -0.05, kl: 0.1, kr: 0.1 }, R: [-0.25, -0.18, 0.2, 0.0, 1, 0.1], L: [0.25, -0.3, 0.14, 0, -0.2, 1] },
  magic: { b: { llx: 0.1, lrx: -0.05, kl: 0.1, kr: 0.1, cx: -0.03 }, R: [-0.33, -0.22, 0.2, -0.2, 0.3, 1], L: [0.33, -0.22, 0.2, 0.2, 0.3, 1] },
  dagger: { b: { llx: 0.35, lrx: 0.05, kl: 0.6, kr: 0.55, py: -0.12, cx: 0.2, cy: -0.2 }, R: [-0.22, -0.16, 0.3, 0.3, 0.2, 1], L: [0.24, -0.22, 0.24, -0.3, -0.5, 1] },
  gun: { b: { ...LEGS_WIDE, cy: -0.2 }, R: [-0.24, -0.3, 0.2, 0, -0.4, 1], L: [0.24, -0.3, 0.2, 0, -0.4, 1] },
  rifle: { b: { ...LEGS_WIDE, cy: -0.35, hy: -0.2 }, R: [-0.15, -0.3, 0.16, 0.1, 0.15, 1], L: 'grip' },
  fist: { b: { llx: 0.28, lrx: -0.22, kl: 0.38, kr: 0.38, py: -0.07, cy: -0.3, hy: -0.15, cx: 0.1, ny: 0.25 }, R: [-0.1, 0.06, 0.26, 0, 0.3, 1], L: [0.08, 0.1, 0.3, 0, 0.3, 1], Rpole: [-1, -1.2, -0.6], Lpole: [1, -1.2, -0.6] },
};
// strike = { w: wind key, h: contact key, f: follow-through key, m?: mid-swing key, S: swing s, F: follow s, step: m, trail: 0..1, glow: 0..1, flash: bool }
const st = (w, h, f, o = {}) => ({ w, h, f, S: 0.13, F: 0.22, ...o });
export const MOVESETS = {
  sword: {
    brv: [
      // diagonal down cut (right shoulder -> left hip)
      [st({ b: { cy: -0.7, sy: -0.2, hy: -0.3, cx: -0.08, py: -0.04 }, R: [-0.3, 0.42, -0.05, 0.25, 0.6, -0.9] }, { b: { cy: 0.45, sy: 0.2, hy: 0.25, cx: 0.25, pz: 0.22, ...LEGS_LUNGE }, R: [0.0, 0.0, 0.52, 0.55, -0.35, 0.8] }, { b: { cy: 0.75, sy: 0.25, hy: 0.35, cx: 0.32, pz: 0.26, ...LEGS_LUNGE }, R: [0.22, -0.32, 0.36, 0.6, -0.75, 0.2] })],
      // horizontal sweep right -> left
      [st({ b: { cy: -0.95, hy: -0.35, sy: -0.15, py: -0.06 }, R: [-0.5, 0.05, -0.05, -0.6, 0.1, -0.8] }, { b: { cy: 0.35, hy: 0.2, sy: 0.15, cx: 0.15, pz: 0.2, ...LEGS_LUNGE }, R: [-0.05, 0.02, 0.56, 0.2, 0.05, 1] }, { b: { cy: 0.95, hy: 0.35, sy: 0.25, cx: 0.15, pz: 0.22, ...LEGS_LUNGE }, R: [0.42, 0.0, 0.3, 0.9, 0.05, 0.1] })],
      // rising backhand (left hip -> right shoulder)
      [st({ b: { cy: 0.6, hy: 0.3, py: -0.14, cx: 0.2, kl: 0.6, kr: 0.6 }, R: [0.22, -0.32, 0.3, 0.4, -0.7, 0.4] }, { b: { cy: -0.25, hy: -0.15, cx: 0.0, pz: 0.18, py: -0.02 }, R: [-0.15, 0.12, 0.52, -0.35, 0.7, 0.6] }, { b: { cy: -0.55, hy: -0.25, cx: -0.12, pz: 0.2, py: 0.04 }, R: [-0.36, 0.45, 0.1, -0.3, 0.9, -0.3] })],
      // thrust
      [st({ b: { cy: -0.7, hy: -0.3, pz: -0.08, py: -0.08, cx: 0.0 }, R: [-0.3, -0.05, -0.12, 0.05, 0.05, 1] }, { b: { cy: 0.25, hy: 0.2, cx: 0.25, pz: 0.4, ...LEGS_LUNGE }, R: [-0.05, 0.05, 0.6, 0.0, 0.0, 1] }, { b: { cy: 0.3, hy: 0.2, cx: 0.28, pz: 0.42, ...LEGS_LUNGE }, R: [-0.05, 0.05, 0.58, 0.0, -0.05, 1] }, { S: 0.1, F: 0.16 })],
    ],
    hp: 'spin',
  },
  great: {   // two-handed heavy arcs: big wind-up, slow-then-fast swing, long follow-through
    brv: [
      // overhead cleave
      [st({ b: { cx: -0.22, cy: -0.2, py: 0.0, pz: -0.05, llx: 0.15, kl: 0.1 }, R: [-0.08, 0.5, -0.12, 0.0, 0.3, -1], L: 'grip' }, { b: { cx: 0.42, cy: 0.05, py: -0.2, pz: 0.32, ...LEGS_LUNGE, kl: 0.75 }, R: [-0.04, -0.16, 0.5, 0.0, -0.55, 0.85], L: 'grip' }, { b: { cx: 0.55, cy: 0.1, py: -0.26, pz: 0.34, ...LEGS_LUNGE, kl: 0.85 }, R: [-0.04, -0.38, 0.32, 0.0, -1, 0.15], L: 'grip' }, { S: 0.17, F: 0.3 })],
      // horizontal two-handed sweep
      [st({ b: { cy: -1.15, hy: -0.4, sy: -0.2, py: -0.1, cx: 0.05 }, R: [-0.42, -0.05, -0.18, -0.8, 0.15, -0.6], L: 'grip' }, { b: { cy: 0.3, hy: 0.25, sy: 0.15, cx: 0.15, pz: 0.25, ...LEGS_LUNGE }, R: [-0.04, -0.06, 0.5, 0.1, 0.0, 1], L: 'grip' }, { b: { cy: 1.05, hy: 0.4, sy: 0.25, cx: 0.15, pz: 0.28, ...LEGS_LUNGE }, R: [0.35, -0.1, 0.3, 1, 0.0, 0.1], L: 'grip' }, { S: 0.18, F: 0.32 })],
      // rising upper-cut
      [st({ b: { cy: 0.35, hy: 0.25, py: -0.2, cx: 0.3, kl: 0.8, kr: 0.8 }, R: [0.1, -0.4, 0.22, 0.2, -0.6, 0.6], L: 'grip' }, { b: { cy: -0.1, cx: -0.05, py: 0.0, pz: 0.2 }, R: [-0.08, 0.15, 0.45, -0.05, 0.55, 0.83], L: 'grip' }, { b: { cy: -0.25, cx: -0.18, py: 0.06, pz: 0.22 }, R: [-0.1, 0.5, 0.05, -0.1, 0.9, -0.4], L: 'grip' }, { S: 0.16, F: 0.3 })],
    ],
    hp: 'leap',
  },
  katana: {   // long draws: the blade starts low behind, the whole body uncoils
    brv: [
      // iaido draw: hand at the left hip, blade back, one fast horizontal draw
      [st({ b: { cy: 0.5, hy: 0.25, py: -0.14, cx: 0.22, kl: 0.6, kr: 0.6, llx: 0.4 }, R: [0.12, -0.3, 0.12, -0.1, -0.15, -1] }, { b: { cy: -0.35, hy: -0.2, cx: 0.12, pz: 0.35, ...LEGS_LUNGE }, R: [-0.25, 0.02, 0.56, -0.25, 0.05, 1] }, { b: { cy: -0.9, hy: -0.4, cx: 0.1, pz: 0.38, ...LEGS_LUNGE }, R: [-0.6, 0.06, 0.05, -0.85, 0.05, -0.3] }, { S: 0.1, F: 0.34 })],
      // long diagonal from high right
      [st({ b: { cy: -0.75, hy: -0.3, cx: -0.12 }, R: [-0.32, 0.45, 0.02, 0.35, 0.7, -0.7] }, { b: { cy: 0.45, hy: 0.25, cx: 0.28, pz: 0.3, ...LEGS_LUNGE }, R: [0.02, -0.02, 0.55, 0.5, -0.4, 0.8] }, { b: { cy: 0.9, hy: 0.4, cx: 0.32, pz: 0.32, ...LEGS_LUNGE }, R: [0.3, -0.38, 0.25, 0.4, -0.85, -0.3] }, { S: 0.12, F: 0.32 })],
      // one-handed lunge thrust (long reach)
      [st({ b: { cy: -0.9, hy: -0.4, pz: -0.1, py: -0.1 }, R: [-0.3, 0.02, -0.18, 0.0, 0.05, 1] }, { b: { cy: 0.4, hy: 0.25, cx: 0.3, pz: 0.5, ...LEGS_LUNGE, kl: 0.7 }, R: [0.02, 0.06, 0.62, 0.0, 0.0, 1] }, { b: { cy: 0.45, hy: 0.25, cx: 0.32, pz: 0.52, ...LEGS_LUNGE }, R: [0.0, 0.05, 0.6, 0.05, -0.05, 1] }, { S: 0.09, F: 0.2 })],
    ],
    hp: 'flurry',
  },
  spear: {
    brv: [
      // two-handed thrust
      [st({ b: { cy: -0.8, hy: -0.35, pz: -0.1, py: -0.08 }, R: [-0.22, -0.12, -0.15, 0.0, 0.08, 1], L: 'grip' }, { b: { cy: 0.15, hy: 0.15, cx: 0.22, pz: 0.45, ...LEGS_LUNGE }, R: [-0.12, -0.06, 0.28, 0.0, 0.0, 1], L: 'grip' }, { b: { cy: 0.15, hy: 0.15, cx: 0.24, pz: 0.47, ...LEGS_LUNGE }, R: [-0.12, -0.06, 0.3, 0.0, -0.04, 1], L: 'grip' }, { S: 0.1, F: 0.18 })],
      // twirl: the spear spins in the hand, then a wide sweep
      [st({ b: { cy: -0.4, wspin: 0 }, R: [-0.3, 0.05, 0.3, -1, 0.1, 0.2] }, { b: { cy: 0.5, hy: 0.25, cx: 0.15, pz: 0.25, wspin: 1, ...LEGS_LUNGE }, R: [-0.02, 0.02, 0.5, 0.8, 0.0, 0.6] }, { b: { cy: 0.8, hy: 0.35, cx: 0.15, pz: 0.25, wspin: 1, ...LEGS_LUNGE }, R: [0.3, 0.0, 0.32, 1, 0.0, -0.1] }, { S: 0.22, F: 0.25, spin: 1 })],
      // downward strike from above
      [st({ b: { cx: -0.2, py: 0.02 }, R: [-0.22, 0.45, 0.05, 0.0, 0.6, 1], L: 'grip' }, { b: { cx: 0.4, py: -0.18, pz: 0.3, ...LEGS_LUNGE }, R: [-0.06, -0.1, 0.45, 0.0, -0.45, 1], L: 'grip' }, { b: { cx: 0.45, py: -0.22, pz: 0.3, ...LEGS_LUNGE }, R: [-0.06, -0.18, 0.4, 0.0, -0.6, 1], L: 'grip' }, { S: 0.13, F: 0.22 })],
    ],
    hp: 'dive',
  },
  staff: {   // casts: raise, then push the focus at the target with a glow
    brv: [
      [st({ b: { cx: -0.12, cy: -0.25, glow: 0.4 }, R: [-0.22, 0.4, 0.05, 0.0, 1, 0.2], L: [0.22, 0.05, 0.25, 0, 0.5, 1] }, { b: { cx: 0.15, cy: 0.15, pz: 0.12, glow: 1, llx: 0.35, kl: 0.3, lrx: -0.2 }, R: [-0.08, 0.1, 0.5, 0.0, 0.35, 1], L: [0.26, -0.05, 0.34, 0.2, 0.3, 1] }, { b: { cx: 0.18, cy: 0.18, pz: 0.14, glow: 0.7, llx: 0.35, kl: 0.3, lrx: -0.2 }, R: [-0.08, 0.08, 0.5, 0.0, 0.3, 1], L: [0.28, -0.1, 0.3, 0.2, 0.2, 1] }, { S: 0.16, F: 0.35, trail: 0.4 })],
      // staff swing (melee)
      [st({ b: { cy: -0.8, hy: -0.3 }, R: [-0.45, 0.1, -0.05, -0.6, 0.6, -0.5] }, { b: { cy: 0.4, hy: 0.2, cx: 0.15, pz: 0.2, ...LEGS_LUNGE }, R: [-0.02, 0.02, 0.52, 0.5, 0.2, 0.8] }, { b: { cy: 0.85, hy: 0.35, cx: 0.15, pz: 0.22, ...LEGS_LUNGE }, R: [0.35, 0.0, 0.3, 0.9, 0.1, 0.0] }, { S: 0.15, F: 0.25 })],
      // overhead raise -> point
      [st({ b: { cx: -0.18, glow: 0.6 }, R: [-0.2, 0.55, 0.1, 0.0, 1, 0.0], L: [0.2, 0.5, 0.1, 0, 1, 0] }, { b: { cx: 0.12, pz: 0.1, glow: 1 }, R: [-0.12, 0.2, 0.5, 0.0, 0.5, 1], L: [0.2, 0.15, 0.45, 0, 0.4, 1] }, { b: { cx: 0.12, pz: 0.1, glow: 0.6 }, R: [-0.12, 0.18, 0.48, 0.0, 0.4, 1], L: [0.22, 0.1, 0.42, 0, 0.3, 1] }, { S: 0.16, F: 0.4, trail: 0.3 })],
    ],
    hp: 'cast',
  },
  magic: {   // empty-handed casters: both hands push / raise, glow at the hands
    brv: [
      [st({ b: { cy: -0.4, cx: -0.1, glow: 0.4, glowL: 0.2 }, R: [-0.3, 0.12, -0.12, 0, 0.5, -1], L: [0.1, 0.0, 0.25, 0, 0, 1] }, { b: { cy: 0.3, cx: 0.15, pz: 0.12, glow: 1, glowL: 0.3, llx: 0.3, kl: 0.25 }, R: [-0.05, 0.12, 0.58, 0, 0.2, 1], L: [0.3, -0.1, 0.2, 0, 0, 1] }, { b: { cy: 0.35, cx: 0.15, pz: 0.12, glow: 0.6, llx: 0.3, kl: 0.25 }, R: [-0.04, 0.1, 0.56, 0, 0.2, 1], L: [0.3, -0.12, 0.2, 0, 0, 1] }, { S: 0.12, F: 0.32, trail: 0 })],
      [st({ b: { cy: 0.4, cx: -0.1, glowL: 0.4, glow: 0.2 }, L: [0.3, 0.12, -0.12, 0, 0.5, -1], R: [-0.1, 0.0, 0.25, 0, 0, 1] }, { b: { cy: -0.3, cx: 0.15, pz: 0.12, glowL: 1, glow: 0.3, lrx: 0.3, kr: 0.25 }, L: [0.05, 0.12, 0.58, 0, 0.2, 1], R: [-0.3, -0.1, 0.2, 0, 0, 1] }, { b: { cy: -0.35, cx: 0.15, pz: 0.12, glowL: 0.6, lrx: 0.3, kr: 0.25 }, L: [0.04, 0.1, 0.56, 0, 0.2, 1], R: [-0.3, -0.12, 0.2, 0, 0, 1] }, { S: 0.12, F: 0.32, trail: 0 })],
      [st({ b: { cx: -0.2, glow: 0.6, glowL: 0.6, py: 0.02 }, R: [-0.3, 0.45, 0.1, 0, 1, 0], L: [0.3, 0.45, 0.1, 0, 1, 0] }, { b: { cx: 0.2, glow: 1, glowL: 1, pz: 0.1 }, R: [-0.12, 0.1, 0.55, 0, 0, 1], L: [0.12, 0.1, 0.55, 0, 0, 1] }, { b: { cx: 0.2, glow: 0.6, glowL: 0.6, pz: 0.1 }, R: [-0.14, 0.08, 0.52, 0, 0, 1], L: [0.14, 0.08, 0.52, 0, 0, 1] }, { S: 0.14, F: 0.4, trail: 0 })],
    ],
    hp: 'cast',
  },
  dagger: {   // fast alternating flurries
    brv: [
      [st({ b: { cy: -0.5, py: -0.1 }, R: [-0.35, 0.15, 0.05, -0.3, 0.6, -0.4] }, { b: { cy: 0.35, cx: 0.25, pz: 0.25, py: -0.12, ...LEGS_LUNGE }, R: [0.02, -0.05, 0.5, 0.6, -0.2, 0.8] }, { b: { cy: 0.55, cx: 0.25, pz: 0.27, py: -0.12, ...LEGS_LUNGE }, R: [0.2, -0.15, 0.36, 0.7, -0.4, 0.1] }, { S: 0.07, F: 0.12 }),
       st({ b: { cy: 0.5, py: -0.1 }, L: [0.35, 0.15, 0.05, 0.3, 0.6, -0.4] }, { b: { cy: -0.35, cx: 0.25, pz: 0.32, py: -0.12, ...LEGS_LUNGE }, L: [-0.02, -0.05, 0.5, -0.6, -0.2, 0.8] }, { b: { cy: -0.55, cx: 0.25, pz: 0.34, py: -0.12, ...LEGS_LUNGE }, L: [-0.2, -0.15, 0.36, -0.7, -0.4, 0.1] }, { S: 0.07, F: 0.12 })],
      // spin slash (both blades out)
      [st({ b: { cy: 0.5, py: -0.15, ry: 0 }, R: [-0.4, 0.05, 0.05, -1, 0.1, 0.2], L: [0.4, 0.05, 0.05, 1, 0.1, 0.2] }, { b: { ry: -3.14, cy: 0.2, py: -0.05, pz: 0.25 }, R: [-0.45, 0.08, 0.15, -1, 0.0, 0.3], L: [0.45, 0.08, 0.15, 1, 0.0, 0.3] }, { b: { ry: -6.28, cy: 0.0, py: -0.08, pz: 0.3 }, R: [-0.4, 0.0, 0.25, -0.6, 0.0, 0.8], L: [0.4, 0.0, 0.25, 0.6, 0.0, 0.8] }, { S: 0.18, F: 0.2, spin: 1 })],
      // double stab
      [st({ b: { cy: 0.0, pz: -0.1, py: -0.15 }, R: [-0.18, -0.05, -0.05, 0, 0.1, 1], L: [0.18, -0.05, -0.05, 0, 0.1, 1] }, { b: { cx: 0.3, pz: 0.4, py: -0.12, ...LEGS_LUNGE }, R: [-0.08, 0.02, 0.56, 0.1, 0, 1], L: [0.08, 0.02, 0.56, -0.1, 0, 1] }, { b: { cx: 0.3, pz: 0.42, py: -0.12, ...LEGS_LUNGE }, R: [-0.09, 0.0, 0.54, 0.1, -0.1, 1], L: [0.09, 0.0, 0.54, -0.1, -0.1, 1] }, { S: 0.08, F: 0.14 })],
    ],
    hp: 'flurry',
  },
  gun: {   // aim at the target, recoil kick at the contact
    brv: [
      [st({ b: { cy: -0.3 }, R: [-0.15, 0.08, 0.5, 0, 0.0, 1] }, { b: { cy: -0.3, flash: 1 }, R: [-0.15, 0.16, 0.42, 0, 0.6, 1] }, { b: { cy: -0.3 }, R: [-0.15, 0.08, 0.5, 0, 0.05, 1] }, { S: 0.05, F: 0.18, trail: 0, shot: 1 })],
      [st({ b: { cy: 0.3 }, L: [0.15, 0.08, 0.5, 0, 0.0, 1] }, { b: { cy: 0.3 }, L: [0.15, 0.16, 0.42, 0, 0.6, 1] }, { b: { cy: 0.3 }, L: [0.15, 0.08, 0.5, 0, 0.05, 1] }, { S: 0.05, F: 0.18, trail: 0, shot: 2 })],
    ],
    hp: 'rapid',
  },
  rifle: {
    brv: [
      [st({ b: { cy: -0.2, hy: -0.2 }, R: [-0.12, 0.12, 0.18, 0, 0.0, 1], L: 'grip' }, { b: { cy: -0.2, hy: -0.2, cx: -0.08, pz: -0.05 }, R: [-0.12, 0.18, 0.1, 0, 0.35, 1], L: 'grip' }, { b: { cy: -0.2, hy: -0.2 }, R: [-0.12, 0.12, 0.16, 0, 0.05, 1], L: 'grip' }, { S: 0.05, F: 0.2, trail: 0, shot: 1 })],
      [st({ b: { cy: -0.3, py: -0.12, kl: 0.6, kr: 0.9 }, R: [-0.12, 0.12, 0.2, 0, 0.1, 1], L: 'grip' }, { b: { cy: -0.3, py: -0.12, kl: 0.6, kr: 0.9, cx: -0.1, pz: -0.06 }, R: [-0.12, 0.2, 0.1, 0, 0.5, 1], L: 'grip' }, { b: { cy: -0.3, py: -0.12, kl: 0.6, kr: 0.9 }, R: [-0.12, 0.12, 0.18, 0, 0.1, 1], L: 'grip' }, { S: 0.05, F: 0.22, trail: 0, shot: 1 })],
    ],
    hp: 'rapid',
  },
  fist: {   // jab / cross / hook / uppercut / kick
    brv: [
      [st({ b: { cy: -0.35 }, R: [-0.1, 0.06, 0.2, 0, 0.3, 1] }, { b: { cy: 0.35, hy: 0.2, cx: 0.15, pz: 0.25, ...LEGS_LUNGE }, R: [-0.02, 0.1, 0.6, 0, 0, 1] }, { b: { cy: 0.35, hy: 0.2, cx: 0.15, pz: 0.25, ...LEGS_LUNGE }, R: [-0.03, 0.08, 0.56, 0, 0, 1] }, { S: 0.07, F: 0.1, trail: 0.5 }),
       st({ b: { cy: 0.3 }, L: [0.1, 0.1, 0.2, 0, 0.3, 1] }, { b: { cy: -0.45, hy: -0.2, cx: 0.15, pz: 0.3, ...LEGS_LUNGE }, L: [0.02, 0.1, 0.6, 0, 0, 1] }, { b: { cy: -0.45, hy: -0.2, cx: 0.15, pz: 0.3, ...LEGS_LUNGE }, L: [0.03, 0.08, 0.56, 0, 0, 1] }, { S: 0.07, F: 0.12, trail: 0.5 })],
      // hook + uppercut
      [st({ b: { cy: -0.6, py: -0.1 }, R: [-0.35, 0.05, 0.12, 0, 0.3, 1] }, { b: { cy: 0.5, hy: 0.25, pz: 0.2 }, R: [0.0, 0.08, 0.45, 0.6, 0, 1] }, { b: { cy: 0.6, hy: 0.25, pz: 0.2 }, R: [0.1, 0.06, 0.38, 0.6, 0, 1] }, { S: 0.08, F: 0.12, trail: 0.5 }),
       st({ b: { cy: 0.2, py: -0.2, kl: 0.7, kr: 0.7, cx: 0.25 }, L: [0.12, -0.25, 0.2, 0, 0.3, 1] }, { b: { cy: -0.2, py: 0.05, cx: -0.15, pz: 0.25 }, L: [0.02, 0.45, 0.35, 0, 1, 0.3] }, { b: { cy: -0.25, py: 0.08, cx: -0.2, pz: 0.25 }, L: [0.02, 0.55, 0.25, 0, 1, 0] }, { S: 0.09, F: 0.16, trail: 0.5 })],
      // roundhouse kick (the right leg)
      [st({ b: { cy: 0.4, hy: 0.5, lrx: 0.5, kr: 1.4, py: -0.05 }, R: [-0.1, 0.06, 0.24, 0, 0.3, 1] }, { b: { cy: -0.2, hy: -0.6, lrx: 1.35, lrz: 0.5, kr: 0.1, rz: 0.15, pz: 0.2 }, R: [-0.3, 0.0, 0.05, 0, 0.3, 1] }, { b: { cy: -0.3, hy: -0.8, lrx: 1.1, lrz: 0.4, kr: 0.4, rz: 0.12, pz: 0.22 }, R: [-0.3, 0.0, 0.05, 0, 0.3, 1] }, { S: 0.1, F: 0.2, trail: 0, kick: 1 })],
    ],
    hp: 'fists',
  },
};
// HP-attack styles (picked from the weapon family, or from the HP_MOVE name through the fx recipe)
const HP_STYLE = { combo: 'flurry', dashslash: 'dashslash', dive: 'leap', spin: 'spin', rain: 'cast', pillar: 'cast', beam: 'cast', burst: 'cast', wave: 'cast', fists: 'fists', thrust: 'dashslash' };
function hpMove(cls, style) {
  const set = MOVESETS[cls] || MOVESETS.sword, brv = set.brv.flat();
  const big = (k, o) => ({ ...k, ...o, b: { ...(k.b || {}), ...(o.b || {}) } });
  switch (style) {
    case 'spin': return [st(big(brv[0].w, { b: { py: -0.15, ry: 0 } }), big(brv[1 % brv.length].h, { b: { ry: -3.14, pz: 0.3 } }), big(brv[1 % brv.length].f, { b: { ry: -6.28, pz: 0.35 } }), { S: 0.3, F: 0.3, spin: 1 }), ...brv.slice(0, 2).map((s) => ({ ...s, S: s.S * 0.8 }))];
    case 'leap': return [st(big(brv[0].w, { b: { py: -0.25, kl: 0.9, kr: 0.9, cx: 0.2 } }), big(brv[0].w, { b: { py: 1.1, kl: 1.0, kr: 1.2, cx: -0.15, pz: 0.3 } }), big(brv[0].h, { b: { py: -0.25, pz: 0.6 } }), { S: 0.35, F: 0.2, pre: 1 }), { ...brv[0], S: 0.12, F: 0.35 }];
    case 'dive': return [st(big(brv[0].w, { b: { py: 0.9, kl: 1.2, kr: 1.2, rx: -0.2 } }), big(brv[0].h, { b: { py: 0.3, rx: 0.5, pz: 0.5 } }), big(brv[0].f, { b: { py: -0.15, rx: 0.1, pz: 0.6 } }), { S: 0.18, F: 0.3 }), ...brv.slice(0, 1)];
    case 'dashslash': return [st(big(brv[0].w, { b: { pz: -0.2, py: -0.2, cx: 0.3 } }), big(brv[0].h, { b: { pz: 0.9 } }), big(brv[0].f, { b: { pz: 1.0 } }), { S: 0.12, F: 0.4 })];
    case 'flurry': case 'fists': case 'rapid': return [...brv, ...brv, ...brv].map((s, i) => ({ ...s, S: s.S * 0.8, F: s.F * 0.6, shot: s.shot }));
    default: { const c = MOVESETS.magic.brv[2][0], s0 = MOVESETS[cls] && cls !== 'magic' ? set.brv[set.brv.length - 1][0] : null;   // cast: both arms up, glow, then thrust at the target
      return [st(big(c.w, { b: { glow: 1, glowL: 1 } }), big(c.h, { b: { glow: 1, glowL: 1 } }), big(c.f, { b: { glow: 0.8, glowL: 0.8 } }), { S: 0.3, F: 0.6, trail: 0, hold: 0.6 }), ...(s0 ? [] : [])]; }
  }
}

// ---------------------------------------------------------------------------------------------------------------- learned timing (per character x script, from the stream's own hit events)
// first contact (s after the script started) and the gap between hits; exported for the debug page
export const TIMING = new Map();
const DEF_CONTACT = { brv: 0.55, hp: 0.8, mock: 0.28, ex: 0.35 }, DEF_GAP = 0.28;
const learnKey = (c, s) => c + ':' + s;
function learn(c, s, k, v) { const key = learnKey(c, s), r = TIMING.get(key) || { c0: null, gap: null, n: 0, len: null }; if (k === 'len') r.len = r.len == null ? v : r.len * 0.6 + v * 0.4; else if (k === 'c0') { r.c0 = r.c0 == null ? v : r.c0 * 0.6 + v * 0.4; r.n++; } else r.gap = r.gap == null ? v : r.gap * 0.7 + v * 0.3; TIMING.set(key, r); }

// ---------------------------------------------------------------------------------------------------------------- trail + glow (shared resources)
let glowTex = null;
function glowTexture() {
  if (glowTex) return glowTex; if (typeof document === 'undefined') return null; const c = document.createElement('canvas'); c.width = c.height = 64; const x = c.getContext('2d'), g = x.createRadialGradient(32, 32, 0, 32, 32, 32);
  g.addColorStop(0, 'rgba(255,255,255,1)'); g.addColorStop(0.25, 'rgba(255,255,255,.65)'); g.addColorStop(1, 'rgba(255,255,255,0)'); x.fillStyle = g; x.fillRect(0, 0, 64, 64);
  glowTex = new THREE.CanvasTexture(c); glowTex.colorSpace = THREE.SRGBColorSpace; return glowTex;
}
const TRAIL_N = 18, TRAIL_LIFE = 0.16;
class Trail {
  constructor(color) {
    const n = TRAIL_N; this.pos = new Float32Array(n * 2 * 3); this.col = new Float32Array(n * 2 * 4); this.hist = []; this.color = color;
    const idx = []; for (let i = 0; i < n - 1; i++) { const a = i * 2; idx.push(a, a + 1, a + 2, a + 1, a + 3, a + 2); }
    const g = new THREE.BufferGeometry(); g.setAttribute('position', new THREE.BufferAttribute(this.pos, 3)); g.setAttribute('color', new THREE.BufferAttribute(this.col, 4)); g.setIndex(idx);
    this.mesh = new THREE.Mesh(g, new THREE.MeshBasicMaterial({ vertexColors: true, transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide, fog: false }));
    this.mesh.frustumCulled = false; this.mesh.userData.noXray = true; this.mesh.renderOrder = 25; this.mesh.visible = false; this.mesh.matrixAutoUpdate = false;
  }
  /** a, b: world positions of the blade base / tip; k: emission strength 0..1 */
  push(a, b, k, t) { if (k > 0.04) this.hist.unshift({ a: a.clone(), b: b.clone(), k, t }); while (this.hist.length > TRAIL_N || (this.hist.length && t - this.hist[this.hist.length - 1].t > TRAIL_LIFE)) this.hist.pop(); }
  draw(t, enabled) {
    const H = this.hist, n = H.length; if (!enabled || n < 2) { this.mesh.visible = false; return; }
    this.mesh.visible = true; const c = this.color;
    for (let i = 0; i < TRAIL_N; i++) { const h = H[Math.min(i, n - 1)], age = clamp01((t - h.t) / TRAIL_LIFE), al = i >= n ? 0 : (1 - age) * (1 - i / TRAIL_N) * h.k * 0.5;
      this.pos.set([h.a.x, h.a.y, h.a.z], i * 6); this.pos.set([h.b.x, h.b.y, h.b.z], i * 6 + 3); this.col.set([c.r, c.g, c.b, al * 0.15], i * 8); this.col.set([c.r, c.g, c.b, al], i * 8 + 4); }
    this.mesh.geometry.attributes.position.needsUpdate = true; this.mesh.geometry.attributes.color.needsUpdate = true;
  }
}

// ---------------------------------------------------------------------------------------------------------------- the figure
const _m1 = new THREE.Matrix4(), _m2 = new THREE.Matrix4(), _q1 = new THREE.Quaternion(), _q2 = new THREE.Quaternion(), _q3 = new THREE.Quaternion(), _v1 = new THREE.Vector3(), _v2 = new THREE.Vector3(), _v3 = new THREE.Vector3(), _v4 = new THREE.Vector3();
const _m3 = new THREE.Matrix4(), _m4 = new THREE.Matrix4(), _q4 = new THREE.Quaternion(), _q5 = new THREE.Quaternion();
const _Y = new THREE.Vector3(0, 1, 0), _NY = new THREE.Vector3(0, -1, 0), _e = new THREE.Euler();
const RUN_A = 0.72;   // run thigh swing amplitude (rad)
const LOOPS = { idle: 1, run: 1, air: 1, fall: 1, dash: 1, guard: 1 };
export const POSE_NAMES = ['idle', 'run', 'jump', 'fall', 'dash', 'land', 'guard', 'evade', 'hit', 'blow', 'ko', 'cheer', 'intro'];

export class StandIn {
  constructor(tpl, costume, charId = 0) {
    this.tpl = tpl; this.charId = charId; this.body = tpl.def === GENERIC ? 'generic' : 'procedural'; this.scale = tpl.def.s || 1; this.costume = costume;
    const cls = tpl.wd.cls, st0 = STANCES[cls] || STANCES.sword, own = tpl.def.idle || {}, stance = { ...st0, ...own, b: { ...(st0.b || {}), ...(own.b || {}) } }; this.cls = cls;
    // the off-hand weapon family overrides the stance's left hand (dual daggers / guns already do)
    this.base = resolve(stance, new Pose());
    this.object = new THREE.Group(); this.object.scale.set(tpl.def.lefty ? -this.scale : this.scale, this.scale, this.scale);   // left-handed fighters are mirrored
    const lay = tpl.lay; this.bones = BONE_NAMES.map((n) => { const b = new THREE.Bone(); b.name = n; return b; });
    BONE_NAMES.forEach((n, i) => { const [p, v] = lay.off[n]; this.bones[i].position.set(v[0], v[1], v[2]); if (p) this.bones[B[p]].add(this.bones[i]); });
    for (const b of this.bones) b.rotation.order = 'YXZ';
    const inv = BONE_NAMES.map((n) => new THREE.Matrix4().makeTranslation(-lay.world[n][0], -lay.world[n][1], -lay.world[n][2]));
    const mesh = this.mesh = new THREE.SkinnedMesh(tpl.geo, figureMaterial()); mesh.frustumCulled = false; mesh.add(this.bones[0]);
    mesh.bind(new THREE.Skeleton(this.bones, inv), new THREE.Matrix4()); this.object.add(mesh);
    this.Bn = Object.fromEntries(BONE_NAMES.map((n, i) => [n, this.bones[i]])); if (tpl.def.headS) this.Bn.head.scale.setScalar(tpl.def.headS);
    const tor = (tpl.def.o && tpl.def.o.torso) || 1; this.shR = new THREE.Vector3(-lay.sw, 0.17 * tor, 0); this.shL = new THREE.Vector3(lay.sw, 0.17 * tor, 0);
    this.reach = lay.L.upper + lay.L.fore + lay.L.hand;
    this.trail = new Trail(tpl.trailC); this.trailL = tpl.od && tpl.od.cls !== 'magic' ? new Trail(tpl.trailC) : null; this.object.add(this.trail.mesh); if (this.trailL) this.object.add(this.trailL.mesh);
    const gm = () => new THREE.Sprite(new THREE.SpriteMaterial({ map: glowTexture(), color: tpl.glowC, transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, fog: false }));
    this.glowR = gm(); this.glowL = gm(); this.flashS = gm(); this.flashS.material.color.set(0xfff0c0); for (const g of [this.glowR, this.glowL, this.flashS]) { g.visible = false; g.renderOrder = 26; }
    this.Bn.wpnR.add(this.glowR); this.Bn.wpnL.add(this.glowL); this.Bn.wpnR.add(this.flashS);
    if (tpl.glowR) this.glowR.position.set(...tpl.glowR); if (tpl.glowL) this.glowL.position.set(...tpl.glowL); else if (!tpl.od) this.glowL.position.set(0, 0, 0.08);
    if (tpl.muzzle) this.flashS.position.set(...tpl.muzzle);
    this.out = new Pose().copy(this.base); this.from = new Pose().copy(this.base); this.cur = new Pose(); this.tmpA = new Pose(); this.tmpB = new Pose();
    this.fade = 1; this.fadeDur = 0.15; this.src = 'idle';
    this.t = 0; this.ph = 0; this.script = -1; this.koT = 0; this.hitT = 0; this.hitT2 = 0; this.act = null; this.speed = 0; this.px = null; this.pz = null; this.py = null; this.vy = 0; this.hpHint = 0; this.pose = 'idle'; this.lastMt = null;
    this.trailOn = true; this.forced = null; this.spring = { cape: [0, 0], hair: [0, 0], coat: [0, 0], tail: [0, 0], skirt: [0, 0], scarf: [0, 0] }; this.prevCy = 0; this.timeScale = 1;
    this.tc = { Rp: new THREE.Vector3(), Lp: new THREE.Vector3(), Rd: new THREE.Vector3(), Ld: new THREE.Vector3(), Rz: new THREE.Vector3(), Lz: new THREE.Vector3(), up: new THREE.Vector3() };
    this.apply(this.base, 0);
  }
  get ready() { return true; }
  /** leg-cycle rate (rad / s): the planted foot travels back relative to the body at the body's own speed (no foot sliding) */
  stride() { const r = Math.min(1.5, Math.max(0.8, this.speed / 5)), L = this.tpl.lay.L; return Math.min(26, Math.max(4.5, (0.9 * this.speed) / (RUN_A * r * (L.thigh + L.shin) * this.scale * 0.9))); }
  get attacking() { return !!this.act && this.act.end == null; }
  // ---------------------------------------------------------------- actions
  /** start an attack: kind 'brv' | 'hp' | 'ex', script (selects the move), t0 = attack time already elapsed */
  startAttack(kind, script, t0 = 0, mock = false) {
    const set = MOVESETS[this.cls] || MOVESETS.sword, idx = Math.abs(((script * 2654435761) >>> 0) % 9973) % set.brv.length;
    let strikes = kind === 'hp' ? hpMove(this.cls, set.hp) : kind === 'ex' ? hpMove(this.cls, 'flurry') : set.brv[idx];
    const lr = TIMING.get(learnKey(this.charId, script)), c0 = lr && lr.c0 != null ? lr.c0 : mock ? DEF_CONTACT.mock : DEF_CONTACT[kind] || DEF_CONTACT.brv, gap = lr && lr.gap != null ? lr.gap : DEF_GAP;
    this.beginAct({ kind, script, strikes, c0, gap, mock, t0 });
  }
  beginAct({ kind, script, strikes, c0, gap, mock, t0 = 0, name = '' }) {
    this.fadeFrom(0.08);
    const act = this.act = { kind, script, name, strikes: strikes.map((s) => ({ ...s })), t: t0, end: null, hits: 0, contacts: [], keys: null, mock, loop: kind === 'ex' };
    let c = Math.max(c0, (act.strikes[0].S || 0.13) + 0.08);
    for (let i = 0; i < act.strikes.length; i++) { act.contacts.push(c); c += Math.max(gap, act.strikes[i].S + act.strikes[i].F * 0.6 + (act.strikes[i].hold || 0)); }
    act.keys = act.strikes.map((s) => ({ w: resolve(s.w, this.base), h: resolve(s.h, this.base), f: resolve(s.f, this.base) }));
    for (const k of act.keys) this.edgeRoll(k);
  }
  /** roll the striking blade so its sharp side leads the cut: Z (flat-face normal) from the cut direction (mid-blade travel just before the contact) and the blade axis */
  edgeRoll(k) {
    for (const [hn, edge, tipLen] of [['R', this.tpl.edgeR, this.tpl.tipR], ['L', this.tpl.edgeL, this.tpl.tipL]]) {
      if (!edge) continue;
      const mid = (pose, u, o) => { lerpPose(k.w, k.h, u, this.tmpA, this.shR, this.shL); const H = this.tmpA[hn]; return o.copy(H.d).multiplyScalar(tipLen * 0.6).add(H.p); };
      const m0 = mid(k, 0, new THREE.Vector3()), m1 = mid(k, 1, new THREE.Vector3()), ma = mid(k, 0.8, new THREE.Vector3()), mb = new THREE.Vector3();
      if (m0.distanceTo(m1) + k.w[hn].p.distanceTo(k.h[hn].p) < 0.4) continue;           // this hand does not strike
      lerpPose(k.w, k.h, 0.9, this.tmpA, this.shR, this.shL); const dm = mb.copy(this.tmpA[hn].d), v = m1.clone().sub(ma);
      const vp = v.clone().addScaledVector(dm, -v.dot(dm)), D = m1.clone().sub(m0), dmean = k.w[hn].d.clone().add(k.h[hn].d).normalize(), Dp = D.clone().addScaledVector(dmean, -D.dot(dmean));
      if (Dp.length() < 0.5 * D.length() || vp.length() < 0.01) continue;                 // a thrust: the default roll (edge sideways) stays
      const z = vp.normalize().multiplyScalar(edge).cross(dm).normalize();
      for (const key of [k.w, k.h, k.f]) key[hn].z.copy(z);
    }
  }
  /** an HP_MOVE event for this fighter: restyle the running attack by the move's fx recipe */
  hpMove(name, recipe) {
    this.hpHint = 0.9; const style = HP_STYLE[recipe] || (MOVESETS[this.cls] || MOVESETS.sword).hp;
    if (this.act && this.act.end == null && this.act.t < 0.5) { const t0 = this.act.t, sc = this.act.script; this.beginAct({ kind: 'hp', script: sc, strikes: hpMove(this.cls, style), c0: (TIMING.get(learnKey(this.charId, sc)) || {}).c0 ?? DEF_CONTACT.hp, gap: DEF_GAP, mock: this.act.mock, t0, name }); }
    else this.pendingHp = { style, name, t: 0 };
  }
  /** this fighter's attack connected (a hit event with src = this fighter): learn the contact, pull the next swing onto it, chain more */
  landed(hp = false) {
    if (hp) this.hpHint = 0.9; const a = this.act; if (!a || a.end != null) return;
    if (a.hits === 0) learn(this.charId, a.script, 'c0', a.t); else if (a.lastHit != null) learn(this.charId, a.script, 'gap', a.t - a.lastHit);
    a.lastHit = a.t; a.hits++;
    // the strike whose contact is next: pull it to now (compress its swing), or append another strike if the list ran out
    let k = a.contacts.findIndex((c) => c > a.t - 0.02);
    if (k < 0) { const src = a.strikes[a.strikes.length % Math.max(1, a.strikes.length >= 2 ? a.strikes.length - 0 : 1) === 0 ? 0 : 0]; const base = a.strikes[(a.hits) % a.strikes.length] || src; a.strikes.push({ ...base, S: Math.min(base.S, 0.1) }); a.keys.push(a.keys[(a.hits) % a.keys.length]); a.contacts.push(a.t + 0.08); return; }
    if (a.contacts[k] - a.t > 0.1) { const shift = a.contacts[k] - (a.t + 0.08); for (let i = k; i < a.contacts.length; i++) a.contacts[i] -= shift; a.strikes[k].S = Math.min(a.strikes[k].S, 0.08); }
  }
  /** debug page: force a pose or play an attack by name (see playNames()) */
  play(name, opts = {}) {
    this.forced = name; this.act = null; this.fadeFrom(0.1); this.hitT = 0; this.hitT2 = 0.35; this.koT = 0;
    if (name.startsWith('brv:')) { const set = MOVESETS[this.cls] || MOVESETS.sword, i = +name.slice(4) % set.brv.length; this.beginAct({ kind: 'brv', script: 10000 + i, strikes: set.brv[i], c0: opts.contact ?? DEF_CONTACT.brv, gap: opts.gap ?? DEF_GAP, mock: false }); }
    else if (name.startsWith('hp:')) this.beginAct({ kind: 'hp', script: 10070, strikes: hpMove(this.cls, name.slice(3)), c0: opts.contact ?? DEF_CONTACT.hp, gap: DEF_GAP, mock: false });
    else if (name === 'ex') this.beginAct({ kind: 'ex', script: 20000, strikes: hpMove(this.cls, 'flurry'), c0: DEF_CONTACT.ex, gap: 0.3, mock: false });
  }
  playNames() { const set = MOVESETS[this.cls] || MOVESETS.sword; return [...POSE_NAMES, ...set.brv.map((_, i) => 'brv:' + i), ...['spin', 'leap', 'dive', 'dashslash', 'flurry', 'fists', 'rapid', 'cast'].map((s) => 'hp:' + s), 'ex']; }
  actLength() { const a = this.act; if (!a) return 0; const n = a.strikes.length - 1; return a.contacts[n] + a.strikes[n].F + (a.strikes[n].hold || 0) + 0.2; }
  fadeFrom(d) { this.from.copy(this.out); this.fade = 0; this.fadeDur = d; }
  // ---------------------------------------------------------------- sampling
  sampleAct(a, out) {
    const t = a.t, K = a.keys, S = a.strikes, n = S.length, shR = this.shR, shL = this.shL;
    let prev = this.base, prevT = 0;
    for (let i = 0; i < n; i++) {
      const c = a.contacts[i], s = S[i], k = K[i], wT = c - s.S;
      if (t < wT) { const span = Math.max(0.01, wT - prevT), reach = Math.min(span, i === 0 ? 0.24 : Math.max(0.08, span)), u = smooth((t - prevT) / reach);
        lerpPose(prev, k.w, u, out, shR, shL); if (i === 0 && t > reach) { out.ch[C.py] -= Math.min(0.04, (t - reach) * 0.05); } out.ch[C.trail] = 0; return out; }   // anticipation (held while closing in)
      if (t < c) { const u = easeIn((t - wT) / s.S); lerpPose(k.w, k.h, u, out, shR, shL); out.ch[C.trail] = s.trail ?? 1; return out; }                    // the swing
      if (t < c + s.F) { const u = easeOut((t - c) / s.F); lerpPose(k.h, k.f, u, out, shR, shL); out.ch[C.trail] = (s.trail ?? 1) * (1 - u); if (s.shot && t - c < 0.06) out.ch[C.wspin] = out.ch[C.wspin]; return out; }   // follow-through
      prev = k.f; prevT = c + s.F;
      if (s.hold && t < prevT + s.hold) { out.copy(k.f); out.ch[C.trail] = 0; return out; }
      if (s.hold) prevT += s.hold;
    }
    out.copy(prev); out.ch[C.trail] = 0; return out;
  }
  locomotion(s, cls, out) {
    const T = out.copy(this.base), ch = T.ch, br = Math.sin(this.t * 2.2);
    ch[C.cx] += br * 0.015; ch[C.py] += br * 0.006; T.R.p.y += br * 0.006; T.L.p.y += br * 0.006;
    const p = this.pose;
    if (p === 'ko') { const k = smooth(this.koT / 0.6); ch[C.rx] = -1.5 * k; ch[C.py] = 0.12 * k; ch[C.pz] = -0.3 * k; ch[C.kr] = 0.4 * k; ch[C.kl] = 0.2 * k; ch[C.nx] = 0.2 * k; T.R.p.set(-0.42, -0.1, -0.05); T.L.p.set(0.42, -0.05, -0.05); T.R.d.set(-0.4, -0.2, -1).normalize(); ch[C.ik] = 0; return T; }
    if (p === 'hit' || p === 'blow') { const big = p === 'blow', k = Math.min(1, this.hitT / 0.12) * (big ? 1 : clamp01(this.hitT2 / 0.35)); ch[C.cx] = -0.45 * k; ch[C.rx] = (big ? -0.5 : -0.15) * k; ch[C.nx] = -0.35 * k; ch[C.pz] = -0.12 * k; ch[C.py] -= 0.05 * k;
      T.R.p.lerp(_v1.set(-0.38, 0.05, 0.1), k); T.L.p.lerp(_v2.set(0.38, 0.05, 0.1), k); ch[C.kr] = 0.3; ch[C.kl] = 0.5; ch[C.ik] = 0; if (big) { ch[C.lrx] = 0.6 * k; ch[C.kl] = 1.0 * k; } return T; }
    if (p === 'intro') {   // the retail intro's stance: a half turn to the foe, the weapon raised, a slow sway while he speaks (per weapon family)
      const tt = this.introT || 0, u = smooth(clamp01(tt / 0.9)), sw = Math.sin(tt * 1.7) * 0.035, c = this.cls;
      ch[C.cy] += -0.3 * u + sw; ch[C.hy] = 0.16 * u - sw; ch[C.nx] = 0.04 * u; ch[C.cx] += 0.04 * u + sw * 0.5; ch[C.py] += -0.02 * u + Math.sin(tt * 1.7) * 0.008;
      const to = (R, Rd, L, Ld, ik) => { T.R.p.lerp(_v1.set(...R), u); T.R.d.lerp(_v2.set(...Rd).normalize(), u).normalize(); if (L) { T.L.p.lerp(_v3.set(...L), u); if (Ld) T.L.d.lerp(_v4.set(...Ld).normalize(), u).normalize(); } ch[C.ik] = ik ? u : 0; };
      if (c === 'gun') to([-0.14, 0.2, 0.34], [0, 0.5, 1], [0.24, -0.3, 0.2], [0, -0.4, 1], 0);
      else if (c === 'rifle') to([-0.15, 0.1, 0.3], [0, 0.7, 1], null, null, 1);
      else if (c === 'magic') { to([-0.24, 0.2, 0.3], [-0.2, 0.4, 1], [0.24, 0.2, 0.3], [0.2, 0.4, 1], 0); ch[C.glow] = 0.5 * u; ch[C.glowL] = 0.5 * u; }
      else if (c === 'staff') to([-0.2, 0.3, 0.28], [0.05, 1, 0.15], [0.26, 0.05, 0.22], [0, 0.3, 1], 0);
      else if (c === 'fist') to([-0.2, 0.16, 0.32], [0, 0.2, 1], [0.2, 0.1, 0.32], [0, 0.2, 1], 0);
      else if (c === 'dagger') { to([-0.3, 0.02, 0.32], [0, 0.7, 1], [0.28, 0.0, 0.3], [0, 0.6, 1], 0); ch[C.py] -= 0.08 * u; ch[C.kl] += 0.2 * u; ch[C.kr] += 0.2 * u; }
      else to([-0.2, 0.36, 0.26], [0.15, 1, 0.25], c === 'great' || c === 'spear' ? [0.18, 0.05, 0.2] : null, c === 'great' || c === 'spear' ? [0, 0.4, 1] : null, c === 'great' || c === 'spear');
      return T;
    }
    if (p === 'cheer') { const b = Math.abs(Math.sin(this.t * 5)); ch[C.py] += b * 0.05; T.R.p.set(-0.2, 0.62, 0.1); T.R.d.set(0, 1, 0.15).normalize(); T.L.p.set(0.32, 0.4, 0.15); ch[C.ik] = 0; ch[C.cx] = -0.12; ch[C.nx] = -0.25; ch[C.glow] = 0.6; return T; }
    if (p === 'guard') { ch[C.py] = -0.12; ch[C.kr] = 0.5; ch[C.kl] = 0.5; ch[C.cx] = 0.15; T.R.p.set(-0.12, 0.12, 0.34); T.R.d.set(0.9, 0.5, 0.2).normalize(); T.L.p.set(0.14, 0.05, 0.34); ch[C.ik] = this.cls === 'great' || this.cls === 'spear' || this.cls === 'rifle' ? 1 : 0; ch[C.glow] = 0.3; ch[C.glowL] = 0.3; return T; }
    if (p === 'evade') { ch[C.py] = -0.3; ch[C.kr] = 1.3; ch[C.kl] = 1.2; ch[C.lrx] = 0.8; ch[C.llx] = 0.9; ch[C.cx] = 0.6; ch[C.nx] = -0.3; return T; }
    if (p === 'land') { ch[C.py] = -0.18; ch[C.kr] = 0.9; ch[C.kl] = 0.9; ch[C.lrx] = 0.45; ch[C.llx] = 0.45; ch[C.cx] = 0.25; return T; }
    if (p === 'jump' || p === 'fall' || p === 'air') { const up = p === 'jump' ? 1 : 0; ch[C.lrx] = up ? 0.9 : 0.35; ch[C.kr] = up ? 1.5 : 0.5; ch[C.llx] = up ? 0.2 : 0.1; ch[C.kl] = up ? 0.6 : 0.3; ch[C.cx] = up ? 0.1 : -0.05; ch[C.py] = 0.03;
      T.R.p.x -= 0.12; T.R.p.y += up ? 0.12 : 0.2; T.L.p.set(0.4, up ? -0.05 : 0.08, 0.05); ch[C.ik] = 0; return T; }
    if (p === 'dash') { ch[C.rx] = 0.45; ch[C.cx] = 0.2; ch[C.lrx] = -0.5; ch[C.kr] = 0.9; ch[C.llx] = 0.4; ch[C.kl] = 0.5; ch[C.nx] = -0.4; T.R.p.set(-0.3, -0.25, -0.2); T.R.d.set(-0.1, -0.3, -1).normalize(); T.L.p.set(0.3, -0.25, -0.2); ch[C.ik] = 0; return T; }
    if (p === 'run') {
      const sn = Math.sin(this.ph), cs = Math.cos(this.ph), kc = Math.cos(this.ph - 0.2), r = this.runK;
      ch[C.lrx] = sn * RUN_A * r; ch[C.llx] = -sn * RUN_A * r; ch[C.kr] = (0.2 + Math.max(0, kc) * 1.5) * r; ch[C.kl] = (0.2 + Math.max(0, -kc) * 1.5) * r;   // knee folds through the forward swing and stays folded a little past the leg's furthest reach, so the foot lands while it already moves BACK
      ch[C.cx] = 0.22 * Math.min(1.2, r) + 0.05; ch[C.cy] = -sn * 0.18; ch[C.hy] = sn * 0.12; ch[C.py] = Math.abs(cs) * 0.05 - 0.03; ch[C.lrz] = ch[C.llz] = 0; ch[C.nx] = -0.15;
      // arms pump opposite to the legs; a held weapon trails back-down, two-handed families keep both hands on it
      T.L.p.set(0.24, -0.24, 0.05 + sn * 0.22); T.L.d.set(0, -0.3, 1).normalize();
      if (this.cls === 'rifle') { T.R.p.set(-0.15, -0.25, 0.12); T.R.d.set(0, 0.6, 1).normalize(); ch[C.ik] = 1; }
      else if (this.cls === 'fist') { T.R.p.set(-0.18, -0.05, 0.12 - sn * 0.18); T.L.p.set(0.18, -0.05, 0.12 + sn * 0.18); }
      else if (this.cls === 'magic') { T.R.p.set(-0.26, -0.3, -0.05 - sn * 0.15); T.L.p.set(0.26, -0.3, -0.05 + sn * 0.15); }
      else if (this.cls === 'dagger') { T.R.p.set(-0.25, -0.28, -0.1 - sn * 0.1); T.R.d.set(-0.1, -0.2, -1).normalize(); T.L.p.set(0.25, -0.28, -0.1 + sn * 0.1); T.L.d.set(0.1, -0.2, -1).normalize(); }
      else { T.R.p.set(-0.27, -0.32, -0.08 - sn * 0.12); T.R.d.set(-0.15, this.cls === 'spear' || this.cls === 'staff' ? 0.3 : -0.35, -1).normalize(); ch[C.ik] = 0; }
      return T;
    }
    return T;
  }
  // ---------------------------------------------------------------- apply a pose to the bones (FK body, IK arms)
  apply(P, dt) {
    const ch = P.ch, Bn = this.Bn;
    Bn.root.position.set(ch[C.px], ch[C.py], ch[C.pz]); Bn.root.rotation.set(ch[C.rx], ch[C.ry], ch[C.rz]);
    Bn.hips.rotation.set(ch[C.hx], ch[C.hy], ch[C.hz]); Bn.spine.rotation.set(ch[C.sx], ch[C.sy], ch[C.sz]); Bn.chest.rotation.set(ch[C.cx], ch[C.cy], ch[C.cz]);
    Bn.head.rotation.set(ch[C.nx] - ch[C.cx] * 0.4 - ch[C.rx] * 0.15, ch[C.ny] - (ch[C.cy] + ch[C.sy] + ch[C.hy] + ch[C.ry] % 6.2832) * 0.6, ch[C.nz]);
    Bn.legR.rotation.set(-ch[C.lrx], 0, -ch[C.lrz]); Bn.legL.rotation.set(-ch[C.llx], 0, ch[C.llz]); Bn.shinR.rotation.x = ch[C.kr]; Bn.shinL.rotation.x = ch[C.kl];
    Bn.footR.rotation.x = ch[C.frx] - ch[C.kr] * 0.3 + ch[C.lrx] * 0.4; Bn.footL.rotation.x = ch[C.flx] - ch[C.kl] * 0.3 + ch[C.llx] * 0.4;
    // feet stay on the floor: lowering / raising the body comes from the knees, the root is moved so the lower ankle sits at its bind height (not when airborne / KO)
    const plant = this.pose === 'ko' ? 0 : clamp01(1 - (ch[C.py] - 0.06) / 0.14) * (this.pose === 'jump' || this.pose === 'fall' ? 0 : 1);
    if (plant > 0) {
      for (const n of ['root', 'hips', 'legR', 'shinR', 'footR', 'legL', 'shinL', 'footL']) Bn[n].updateMatrix();
      const ay = (l, k, f) => _v1.setFromMatrixPosition(_m2.copy(Bn.root.matrix).multiply(Bn.hips.matrix).multiply(Bn[l].matrix).multiply(Bn[k].matrix).multiply(Bn[f].matrix)).y;
      const aR = ay('legR', 'shinR', 'footR'), aL = ay('legL', 'shinL', 'footL'), low = this.pose === 'run' ? (Math.cos(this.ph - 0.2) < 0 ? aR : aL) : Math.min(aR, aL), bind = this.tpl.lay.world.footR[1];
      Bn.root.position.y += (this.pose === 'run' ? Math.max(bind - low, bind - Math.min(aR, aL)) : bind - low) * plant;
    }
    if (this.pose === 'ko') {   // lying down: lift the whole body so nothing is below the floor
      let low = 9; for (const n of ['head', 'chest', 'hips', 'footR', 'footL', 'shinR', 'shinL', 'handR', 'handL']) { _m2.identity(); for (let b = Bn[n]; b && b !== this.mesh; b = b.parent) { b.updateMatrix(); _m2.premultiply(b.matrix); } low = Math.min(low, _v1.setFromMatrixPosition(_m2).y - (n.startsWith('foot') ? 0.07 : n === 'head' ? 0.1 : n === 'chest' ? 0.14 : 0.06)); }
      Bn.root.position.y += Math.max(0, -low);
    }
    // chest frame in rig space; hand targets and blade directions are authored in the UNTWISTED chest frame (the chest frame without the hips / spine / chest yaw), so a blade aimed
    // "forward" really points at the target however far the torso is wound / uncoiled; they are converted into the real chest frame for the IK
    for (const n of ['root', 'hips', 'spine', 'chest']) Bn[n].updateMatrix();
    const M = _m1.copy(Bn.root.matrix).multiply(Bn.hips.matrix).multiply(Bn.spine.matrix).multiply(Bn.chest.matrix);
    const qC = _q3.setFromRotationMatrix(M);
    const Mu = _m3.copy(Bn.root.matrix);
    for (const [n, x, z] of [['hips', ch[C.hx], ch[C.hz]], ['spine', ch[C.sx], ch[C.sz]], ['chest', ch[C.cx], ch[C.cz]]]) Mu.multiply(_m4.compose(Bn[n].position, _q4.setFromEuler(_e.set(x, 0, z, 'YXZ')), _v4.set(1, 1, 1)));
    const qCu = _q4.setFromRotationMatrix(Mu), Mi = _m4.copy(M).invert(), qCi = _q5.copy(qC).invert(), tc = this.tc;
    tc.Rp.copy(P.R.p).applyMatrix4(Mu).applyMatrix4(Mi); tc.Lp.copy(P.L.p).applyMatrix4(Mu).applyMatrix4(Mi);
    for (const [k, v] of [['Rd', P.R.d], ['Ld', P.L.d], ['Rz', P.R.z], ['Lz', P.L.z]]) tc[k].copy(v).applyQuaternion(qCu).applyQuaternion(qCi);
    // right arm -> its hand target, blade direction (+ edge roll for edged weapons)
    this.ik(Bn.armR, Bn.foreR, M, qC, tc.Rp, P.R.pole, 0);
    this.aim(Bn.wpnR, Bn.armR, Bn.foreR, Bn.handR, qC, tc.Rd, this.tpl.edgeR ? tc.Rz : null);
    if (ch[C.wspin] > 0) Bn.wpnR.rotateOnAxis(_v4.set(0, 0, 1), ch[C.wspin] * Math.PI * 4);
    tc.up.set(0, 1, 0).applyQuaternion(qCi); this.floorClear('R', M, tc.Rd, this.tpl.edgeR ? tc.Rz : null, this.tpl.tipR, tc.up, ch[C.wspin] > 0);
    // left arm: its own target, blended onto the right weapon's grip point (two-handed)
    let tgt = tc.Lp, ik = ch[C.ik], two = this.tpl.wd.two;
    if (ik > 0.001 && two) {
      for (const n of ['armR', 'foreR', 'handR', 'wpnR']) Bn[n].updateMatrix();
      _m2.copy(M).multiply(Bn.armR.matrix).multiply(Bn.foreR.matrix).multiply(Bn.handR.matrix).multiply(Bn.wpnR.matrix);
      _v3.set(two[0], two[1], two[2]).applyMatrix4(_m2);              // rig space
      _v4.copy(_v3).applyMatrix4(_m2.copy(M).invert());                 // -> chest space
      tgt = _v1.copy(tc.Lp).lerp(_v4, ik);
    }
    this.ik(Bn.armL, Bn.foreL, M, qC, tgt, P.L.pole, 1);
    this.aim(Bn.wpnL, Bn.armL, Bn.foreL, Bn.handL, qC, tc.Ld, this.tpl.edgeL ? tc.Lz : null);
    if (this.tpl.od && this.tpl.tipL > 0.25) this.floorClear('L', M, tc.Ld, this.tpl.edgeL ? tc.Lz : null, this.tpl.tipL, tc.up, false);
    this.secondary(P, dt);
  }
  /** a weapon's tip (and the point 60 % up the blade) never goes below the floor: the blade direction is lifted just enough (rest poses, follow-throughs, KO) */
  floorClear(side, M, d, z, tip, up, spin) {
    const arm = this.Bn['arm' + side], fore = this.Bn['fore' + side], hand = this.Bn['hand' + side], wpn = this.Bn['wpn' + side];
    for (let it = 0; it < 12; it++) {
      for (const b of [arm, fore, hand, wpn]) b.updateMatrix();
      _m2.copy(M).multiply(arm.matrix).multiply(fore.matrix).multiply(hand.matrix).multiply(wpn.matrix);
      const y = Math.min(_v3.set(0, tip, 0).applyMatrix4(_m2).y, _v3.set(0, tip * 0.6, 0).applyMatrix4(_m2).y);
      if (y >= 0.04) return;
      d.addScaledVector(up, 0.18 * (1 + it * 0.4)).normalize(); this.aim(wpn, arm, fore, hand, null, d, z); if (spin) return;
    }
  }
  /** two-bone IK in the chest frame: arm (shoulder) + fore (elbow); the target is the hand's grip point */
  ik(arm, fore, M, qC, target, pole, side) {
    const sh = side ? this.shL : this.shR, l1 = fore.position.length(), l2 = this.Bn.handR.position.length() + this.Bn.wpnR.position.length(), max = (l1 + l2) * 0.999;
    const d = _v1.copy(target).sub(sh); let dist = d.length(); if (dist < 1e-4) { d.set(0, -1, 0); dist = 1e-4; } d.divideScalar(dist); dist = Math.min(max, Math.max(Math.abs(l1 - l2) + 0.02, dist));
    const cosA = clamp01((l1 * l1 + dist * dist - l2 * l2) / (2 * l1 * dist) * 0.5 + 0.5) * 2 - 1, sinA = Math.sqrt(Math.max(0, 1 - cosA * cosA));
    const pl = _v2.copy(pole).normalize(), perp = pl.sub(_v3.copy(d).multiplyScalar(pl.dot(d))); if (perp.lengthSq() < 1e-6) perp.set(0, -1, 0); perp.normalize();
    const elbow = _v3.copy(d).multiplyScalar(cosA * l1).addScaledVector(perp, sinA * l1);   // relative to the shoulder (chest frame)
    const handP = _v4.copy(d).multiplyScalar(dist);
    // upper arm: chest-local rotation taking -Y onto the elbow direction
    _q1.setFromUnitVectors(_NY, _v2.copy(elbow).normalize()); arm.quaternion.copy(_q1);
    // forearm: in the upper arm's frame
    const fd = handP.sub(elbow).normalize(); _q2.copy(_q1).invert(); fd.applyQuaternion(_q2); fore.quaternion.setFromUnitVectors(_NY, fd);
  }
  /** point a weapon bone's +Y along dir (chest frame); the hand keeps the forearm's frame. With z (the
   * blade's flat-face normal, chest frame) the roll is fixed too: local X = Y x Z is the model's sharp side. */
  aim(wpn, arm, fore, hand, qC, dir, z) {
    hand.quaternion.identity();
    _q1.copy(arm.quaternion).multiply(fore.quaternion);   // chest -> hand frame
    _q2.copy(_q1).invert();
    if (z) {
      const Y = _v1.copy(dir).normalize(), Z = _v2.copy(z); Z.addScaledVector(Y, -Z.dot(Y)); if (Z.lengthSq() < 1e-4) { Z.crossVectors(_v3.set(1, 0, 0), Y); if (Z.lengthSq() < 1e-4) Z.set(0, 0, 1); } Z.normalize();
      const X = _v3.crossVectors(Y, Z);
      _m2.makeBasis(X, Y, Z); wpn.quaternion.setFromRotationMatrix(_m2).premultiply(_q2); return;
    }
    _v1.copy(dir).applyQuaternion(_q2);
    wpn.quaternion.setFromUnitVectors(_Y, _v1.normalize());
  }
  /** cape / hair / skirt / coat / tail / wings / scarf follow the body with damped springs */
  secondary(P, dt) {
    const Bn = this.Bn, ch = P.ch, run = this.pose === 'run' ? this.runK : 0, t = this.t, sp = this.spring, k = dt > 0 ? Math.min(1, dt * 14) : 1;
    const twistV = dt > 0 ? (ch[C.cy] - this.prevCy) / dt : 0; this.prevCy = ch[C.cy];
    const lean = Math.max(0, ch[C.cx]) + ch[C.rx] * 0.5, air = this.pose === 'jump' || this.pose === 'fall' ? 1 : 0, atk = this.act && this.act.end == null ? 1 : 0;
    const want = { cape: 0.08 + run * 0.7 + lean * 0.6 + air * 0.5 + Math.sin(t * 2.6) * 0.03 + Math.min(0.6, Math.abs(twistV) * 0.05), hair: 0.06 + run * 0.4 + air * 0.3 + Math.sin(t * 2.2 + 1) * 0.04, coat: 0.03 + run * 0.35 + lean * 0.2 + air * 0.2, tail: 0.3 + run * 0.6 + Math.sin(t * 4) * 0.12, scarf: 0.2 + run * 0.9 + air * 0.4 + Math.sin(t * 5) * 0.08, skirt: 0 };
    for (const n in want) { const s = sp[n]; s[0] += (want[n] - s[0]) * k; }
    Bn.cape.rotation.set(sp.cape[0], 0, Math.sin(t * 1.7) * 0.03 - twistV * 0.01); Bn.hair.rotation.set(sp.hair[0] - ch[C.nx] * 0.5, 0, Math.sin(t * 1.9) * 0.04); Bn.coat.rotation.x = sp.coat[0];
    Bn.tail.rotation.set(sp.tail[0], Math.sin(t * 3.1) * 0.25, 0); Bn.scarf.rotation.set(sp.scarf[0], 0, Math.sin(t * 6) * 0.1);
    const sc = 1 + run * 0.08 + Math.abs(ch[C.lrx] - ch[C.llx]) * 0.12; Bn.skirt.scale.set(sc, 1, sc); Bn.skirt.rotation.x = (ch[C.lrx] + ch[C.llx]) * 0.25;
    for (const [n, s] of [['wingR', -1], ['wingL', 1]]) { Bn[n].rotation.set(0.1 + air * 0.2, s * 0.25, s * (Math.sin(t * 2.5) * 0.08 + air * 0.3 + atk * 0.15)); }
  }
  /** effects: weapon trails (world space history), cast glow, muzzle flash */
  effects(P, dt) {
    const ch = P.ch, k = this.trailOn ? ch[C.trail] : 0, t = this.t, tpl = this.tpl;
    this.object.updateMatrixWorld(true);
    const inv = _m2.copy(this.object.matrixWorld).invert();
    const emit = (tr, wpn, tip) => { if (!tr) return; const a = _v1.set(0, tip * 0.3, 0).applyMatrix4(wpn.matrixWorld), b = _v2.set(0, tip, 0).applyMatrix4(wpn.matrixWorld); tr.push(a, b, k, t); tr.draw(t, this.trailOn); if (tr.mesh.visible) tr.mesh.matrix.copy(inv); };
    const leftAct = this.cls === 'dagger' || this.cls === 'fist';
    if (tpl.tipR) emit(this.trail, this.Bn.wpnR, this.cls === 'fist' ? 0.12 : tpl.tipR); if (this.trailL) emit(this.trailL, this.Bn.wpnL, tpl.tipL || 0.4);
    if (!leftAct && this.trailL && this.act && this.act.end == null) { /* the off hand trails too when it moves */ }
    const g = Math.max(ch[C.glow], 0), gl = Math.max(ch[C.glowL], 0);
    this.glowR.visible = g > 0.03; if (this.glowR.visible) { const s = (0.25 + g * 0.45) * (1 + Math.sin(t * 20) * 0.06) / this.scale; this.glowR.scale.set(s, s, s); this.glowR.material.opacity = Math.min(1, g); }
    this.glowL.visible = gl > 0.03; if (this.glowL.visible) { const s = (0.25 + gl * 0.45) * (1 + Math.sin(t * 23) * 0.06) / this.scale; this.glowL.scale.set(s, s, s); this.glowL.material.opacity = Math.min(1, gl); }
    this.flash = Math.max(0, (this.flash || 0) - dt * 8); this.flashS.visible = this.flash > 0.02 && !!tpl.muzzle; if (this.flashS.visible) { const s = 0.5 * this.flash / this.scale; this.flashS.scale.set(s, s, s); this.flashS.material.opacity = this.flash; }
  }
  // ---------------------------------------------------------------- the stream -> pose
  classify(s) {
    const real = isRealStream(s), sc = s.script, ak = attackKind(sc, real);
    if (s.intro) return 'intro';   // the banter close-up (view3d introState): the intro pose, time = s.mt / 30
    if (s.ko) return 'ko';
    if (ak && sc >= 10000) return ak;
    if (sc >= 20000 && sc < 30000) return 'ex';
    if (sc >= 500 && sc <= 798) return sc === 700 || sc === 701 || sc === 750 || sc === 751 ? 'blow' : 'hit';
    if (sc >= 400 && sc <= 471) return sc >= 440 ? 'evade' : 'guard';
    if (sc >= 100 && sc < 400) {
      if (ak) return ak;   // mock / demo streams: the spec's fallback (100-299 attacks, 300+ HP)
      if (sc === 102) return 'land'; if (sc === 100 || sc === 103) return 'jump'; if (sc === 101) return 'fall'; if (sc >= 220 && sc < 260) return 'dash'; if (sc >= 200) return 'jump'; return 'idle';
    }
    const c = scriptClass(sc); return c === 'run' ? 'run' : 'idle';
  }
  update(s, dt) {
    dt = Math.max(0, dt) * this.timeScale;
    if (this.px != null && dt > 0) { this.speed += (Math.hypot(s.x - this.px, s.z - this.pz) / dt - this.speed) * Math.min(1, dt * 8); this.vy += (((s.y || 0) - this.py) / dt - this.vy) * Math.min(1, dt * 8); }
    this.px = s.x; this.pz = s.z; this.py = s.y || 0;
    this.t += dt; this.ph += dt * this.stride();
    const k = this.forced && !this.forced.includes(':') && this.forced !== 'ex' ? this.forced : this.classify(s), changed = s.script !== this.script || (s.mt != null && this.lastMt != null && s.mt + 2 < this.lastMt);
    this.script = s.script;
    const mockS = !(s.motion != null && s.motion >= 0);
    if (!this.forced) {
      if (k === 'brv' || k === 'hp' || k === 'ex' || (s.exBurst && (k === 'brv' || k === 'hp'))) {
        if (changed || !this.act || this.act.end != null) { const kind = s.exBurst ? 'ex' : this.pendingHp ? 'hp' : k; this.startAttack(kind, s.script, 0, mockS); if (this.pendingHp) { const ph = this.pendingHp; this.pendingHp = null; this.hpMove(ph.name, null); } }
      } else if (this.act && this.act.end == null) { this.act.end = this.act.t; learn(this.charId, this.act.script, 'len', this.act.t); }
    }
    if (this.pendingHp) { this.pendingHp.t += dt; if (this.pendingHp.t > 0.4) this.pendingHp = null; }
    if (this.act) {
      const a = this.act; const mt = s.mt;
      if (!this.forced && mt != null && this.lastMt != null && a.end == null) { const dm = (mt - this.lastMt) / 60; a.t += dm > 0 && dm < 0.5 ? dm * (this.timeScale) : dt; } else a.t += dt;
      if (a.loop && a.t > a.contacts[a.contacts.length - 1] + 0.1) { const n = a.strikes.length; for (let i = 0; i < n; i++) { a.strikes.push(a.strikes[i]); a.keys.push(a.keys[i]); a.contacts.push(a.contacts[a.contacts.length - 1] + 0.3); } }
      for (let i = 0; i < a.contacts.length; i++) { const c = a.contacts[i]; if (a.t - dt < c && a.t >= c && a.strikes[i].shot) this.flash = 1; }
      if (this.forced && a.t > this.actLength() + 0.35) { if (this.loopPlay) { this.play(this.forced); } else a.end = a.end ?? a.t; }
    }
    this.lastMt = s.mt;
    if (k === 'hit' || k === 'blow') { if (changed) { this.hitT = 0; this.hitT2 = 0.35; } this.hitT += dt; this.hitT2 = Math.max(0, this.hitT2 - dt); }
    if (s.ko || k === 'ko') this.koT += dt; else this.koT = 0;
    // which source drives the pose
    let pose = 'idle';
    this.runK = Math.min(1.5, Math.max(0.8, this.speed / 5));
    if (k === 'ko') pose = 'ko';
    else if (k === 'intro') { pose = 'intro'; this.introT = (s.mt || 0) / 30; }
    else if (this.act && (this.act.end == null || this.act.t - this.act.end < 0.3)) pose = 'attack';
    else if (k === 'hit' || k === 'blow') pose = k;
    else if (s.exBurst || s.summon || k === 'cheer') pose = 'cheer';
    else if (k === 'guard' || s.guard) pose = 'guard';
    else if (k === 'evade' || k === 'land' || k === 'jump' || k === 'fall' || k === 'dash') pose = k;
    else if (s.air) pose = this.vy > 0.5 ? 'jump' : 'fall';
    else if (k === 'run' || this.speed > 1.6 || (this.forced === 'run')) pose = 'run';
    if (pose !== this.src) { this.fadeFrom(pose === 'attack' ? 0.06 : pose === 'hit' || pose === 'blow' ? 0.05 : 0.16); this.src = pose; }
    this.pose = pose;
    let P;
    if (pose === 'attack') { const a = this.act; P = this.sampleAct(a, this.tmpA); if (a.end != null) { const u = smooth((a.t - a.end) / 0.3); P = lerpPose(P, this.locomotion(s, k, this.tmpB), u, this.cur, this.shR, this.shL); } }
    else P = this.locomotion(s, k, this.tmpA);
    if (this.act && this.act.end != null && this.act.t - this.act.end >= 0.3) this.act = null;
    // cross-fade from the previous output
    if (this.fade < 1) { this.fade = Math.min(1, this.fade + (this.fadeDur > 0 ? dt / this.fadeDur : 1)); P = lerpPose(this.from, P, smooth(this.fade), this.cur, this.shR, this.shL); }
    this.out.copy(P);
    this.hpHint = Math.max(0, this.hpHint - dt);
    // Bartz, Terra and Vaan do not hold a weapon all the time (the real models draw it with their moves): the weapon is folded away to nothing between attacks
    if (SOMETIMES_ARMED.has(this.charId)) { const sc = pose === 'attack' || pose === 'cheer' ? 1 : 0.0001; for (const n of ['wpnR', 'wpnL']) this.Bn[n].scale.setScalar(sc); }
    this.apply(this.out, dt); this.effects(this.out, dt);
  }
  dispose() { this.trail.mesh.geometry.dispose(); this.trail.mesh.material.dispose(); if (this.trailL) { this.trailL.mesh.geometry.dispose(); this.trailL.mesh.material.dispose(); } for (const g of [this.glowR, this.glowL, this.flashS]) g.material.dispose(); this.mesh.skeleton.dispose(); }
}

/** costume: 1 = the character's own palette, 2 / 3 = alternates, 0 = grey manikin */
export async function createStandIn(charId, costume = 1) {
  const c = [0, 1, 2, 3].includes(costume) ? costume : 1;
  return new StandIn(template(charId, c), c, charId);
}
export const preloadBodies = () => Promise.resolve();
export const STANDIN_IDS = Object.keys(STANDINS).map(Number);
export { WEAPONS };
/** draw-call / triangle cost of one figure (for tests, the docs and the debug page) */
export function standInCost(charId, costume = 1) { const tpl = template(charId, costume); return { meshes: 1, tris: Math.round(tpl.tris), bones: BONE_NAMES.length }; }
