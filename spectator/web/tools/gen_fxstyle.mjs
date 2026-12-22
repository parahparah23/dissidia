// Writes src/fx/fxstyle_data.js: for every projectile record the shape, colour and size of its effect in the game, so viewers without a disc can tell attacks apart.
// Only these measured numbers are kept, no game files. ISO=<disc> node tools/gen_fxstyle.mjs
import fs from 'node:fs';
import * as THREE from 'three';
import { needIso } from '../tests/iso_node.mjs';
import { CHARS } from '../src/protocol.js';
await needIso();
const { loadFxBank } = await import('../src/iso/fxbank.js'), { fxUpdate, projVisuals } = await import('../src/fx/disc/fxcore.js');
const view = { scene: new THREE.Scene(), camera: new THREE.PerspectiveCamera(42, 1.6, .1, 400), renderer: null }; view.camera.position.set(14, 6, 0); view.camera.lookAt(0, 0, 0);
const val = (r, n) => { const v = r.values[n]; const x = v ? (v[0] + v[1]) / 2 : 0; return isFinite(x) ? x : 0; }, med = (a) => { a.sort((x, y) => x - y); return a[a.length >> 1]; };
const means = new Map();
function mean(tx) {   // alpha-weighted mean colour of a texture, 0..1
  if (!tx || !tx.fxImg) return [1, 1, 1, 1]; if (means.has(tx)) return means.get(tx); const d = tx.fxImg.rgba, s = [0, 0, 0, 0]; for (let i = 0; i < d.length; i += 4) { const a = d[i + 3]; s[0] += d[i] * a; s[1] += d[i + 1] * a; s[2] += d[i + 2] * a; s[3] += a; }
  const m = s[3] ? [s[0] / s[3] / 255, s[1] / s[3] / 255, s[2] / s[3] / 255, s[3] / (d.length / 4) / 255] : [0, 0, 0, 0]; means.set(tx, m); return m;
}
/** {box: half sizes [across, up, along], col} of what a record draws */
function measure(bank, r, recs) {
  const speed = Math.min(1, Math.max(0, val(r, 'speed'))), life = val(r, 'lifetime') || 90, boxes = [], col = [0, 0, 0, 0], v = new THREE.Vector3();
  const at = (T) => new THREE.Matrix4().makeTranslation(0, 0, speed * Math.max(0, T));
  for (const age of [4, 8, 14, 22, 34]) {
    if (age > life && age > 8) break; fxUpdate(view, [{ type: 'proj', tick: 0, proj: r, recs, simShot: { life: Infinity, at }, ctx: { fx: bank.fx, tick: age, poseAt: (T) => ({ root: at(T), bones: [] }), boneIndex: () => -1, boneOk: () => false } }], { flash: false });
    const box = new THREE.Box3(); for (const m of view.fxv.pool.mesh.slice(0, view.fxv.used.mesh)) {
      const u = m.material.uniforms, P = m.geometry.attributes.position, c = m.geometry.attributes.fxcol, a2 = u.A2.value * u.aMul.value; if (!P || a2 < .08 || u.screen.value > .5) continue;
      const b = new THREE.Box3(); let vc = [0, 0, 0, 0]; const n = P.count, step = Math.max(1, n >> 7); let k = 0; for (let i = 0; i < n; i += step, k++) { b.expandByPoint(v.fromBufferAttribute(P, i).applyMatrix4(m.matrix)); vc[0] += c.getX(i); vc[1] += c.getY(i); vc[2] += c.getZ(i); vc[3] += c.getW(i); } vc = vc.map((x) => x / k);
      if (!isFinite(b.min.x) || vc[3] < .02) continue; box.union(b); const t = mean(u.useMap.value > .5 ? u.map.value : null), C = u.C.value, rgb = [C.x * vc[0] * t[0], C.y * vc[1] * t[1], C.z * vc[2] * t[2]].map((x) => Math.min(1, 4 * x)), hi = Math.max(...rgb), lo = Math.min(...rgb), s = b.getSize(v);
      const w = Math.min(16, s.length()) * a2 * vc[3] * t[3] * (.15 + (hi ? (hi - lo) / hi : 0)); for (let q = 0; q < 3; q++) col[q] += rgb[q] * w; col[3] += w;
    }
    if (!box.isEmpty()) { const s = box.getSize(v); boxes.push([s.x / 2, s.y / 2, s.z / 2]); }
  }
  if (!boxes.length) return null; const box = [0, 1, 2].map((i) => med(boxes.map((b) => b[i]))); let rgb = col[3] ? col.slice(0, 3).map((x) => x / col[3]) : [1, 1, 1]; const hi = Math.max(...rgb, .01); rgb = rgb.map((x) => Math.min(1, x / hi * Math.max(hi, .8)));
  return { box, speed, life, col: '#' + rgb.map((x) => Math.round(x * 255).toString(16).padStart(2, '0')).join('') };
}
function shapeOf({ box: [x, y, z], speed, life }) {
  const side = Math.max(x, y, .01); if (y > 2 * Math.max(x, z)) return ['pillar', y]; if (y < .3 * Math.min(x, z)) return ['ring', Math.max(x, z)]; if (speed < .02 && life <= 60) return ['burst', Math.max(x, y, z)];
  if (z > 2.2 * side) return z > 3 ? ['beam', z] : ['blade', z]; if (x > 2.2 * Math.max(y, z)) return ['slash', x]; return ['orb', Math.max(x, y)];
}
const out = [], count = {};
for (const c of Object.keys(CHARS).map(Number)) for (const assist of [false, true]) {
  const bank = await loadFxBank(c, assist); if (!bank) continue;
  for (const [id, r] of [...bank.magi].sort((a, b) => a[0] - b[0])) {
    if (out.some((x) => x[0] === id)) continue; const recs = bank.fx ? projVisuals(bank.fx, r) : [], body = recs.filter((x) => !x._once); const m = recs.length ? measure(bank, r, body.length ? body : recs) : null;
    const [shape, rad] = m ? shapeOf(m) : [0]; count[shape] = (count[shape] || 0) + 1; out.push([id, recs.length ? (m ? [shape, m.col, +Math.max(.15, Math.min(3, rad)).toFixed(2)] : ['orb', '#ffffff', .3]) : 0]);
  }
}
out.sort((a, b) => a[0] - b[0]); const groups = {}; for (const [id, v] of out) if (v) (groups[v[0]] ||= []).push(`[${id},'${v[1].slice(1)}',${v[2]}]`);
fs.writeFileSync(new URL('../src/fx/fxstyle_data.js', import.meta.url), `// Generated by tools/gen_fxstyle.mjs: how each projectile record looks in the game, as numbers measured from its effect. Do not edit.
// {shape: [[record, colour, size in metres], ..]}; HIDDEN = records without any effect in the game
export const HIDDEN = [${out.filter((x) => !x[1]).map((x) => x[0]).join(',')}];
export const SHAPES = {\n${Object.entries(groups).map(([k, v]) => `  ${k}: [${v.join(',')}],`).join('\n')}\n};\n`);
console.log(out.length, count, 'bytes', fs.statSync(new URL('../src/fx/fxstyle_data.js', import.meta.url)).size); process.exit(0);
