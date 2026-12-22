// Per-stage blockouts: coarse original layouts (floor levels as boxes, bounds, centre) measured at development time (psprecomp/games/dissidia/tools/stage_blockout.py).
// public/stages/<stage id>.json; a stage without a file keeps the lower-envelope ground heuristic and the round arena.
import * as THREE from 'three';

import { loadBlockout, floorAt, floorProbe, segmentSlabs, mergeBoxes, SLAB_T } from '../blockout_data.js';
export { loadBlockout, floorAt, floorProbe, segmentSlabs };
/** Slab groups: consecutive levels (low to high) within GROUP_SPAN metres of the group's lowest one share their draw calls and their fade (a stage can have 70 levels / ramps; one group = 2 draws: the slab mesh with vertex colours, the rim + wall lines). */
const GROUP_SPAN = 4.0;
export function groupLevels(b) {
  const groups = []; let cur = null;
  for (const l of b.walk) { if (!cur || l.y - cur.y > GROUP_SPAN) { cur = { y: l.y, levels: [] }; groups.push(cur); } cur.levels.push(l); }
  return groups;
}
/** A material patched so every vertex carries its level group id (`gid`): the group's fade (uFade) and height offset
 * (uOff) are uniform arrays, so the WHOLE stage is a handful of draw calls whatever the number of level groups, and a
 * fade / floor-offset update is two small uniform arrays, no per-group object, material or matrix. Groups faded below
 * `uMin` are clipped in the vertex shader. */
function groupMaterial(mat, n, uniforms, minFade) {
  mat.onBeforeCompile = (sh) => {
    sh.uniforms.uFade = uniforms.uFade; sh.uniforms.uOff = uniforms.uOff;
    sh.vertexShader = `attribute float gid; uniform float uFade[${n}]; uniform float uOff[${n}]; varying float vFade;\n` + sh.vertexShader
      .replace('#include <begin_vertex>', `#include <begin_vertex>\n int gi = int(gid + 0.5); transformed.y += uOff[gi]; vFade = uFade[gi];`)
      .replace('#include <project_vertex>', `#include <project_vertex>\n if (vFade < ${minFade.toFixed(3)}) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);`);
    sh.fragmentShader = 'varying float vFade;\n' + sh.fragmentShader.replace('#include <opaque_fragment>', 'diffuseColor.a *= vFade;\n#include <opaque_fragment>');
  };
  mat.customProgramCacheKey = () => 'blockout' + n + ':' + minFade;
  return mat;
}
/** Platform meshes (original look: dark crystal slabs with a lit rim) in scene coordinates (y - baseY): top faces
 * (greedy-merged rectangles) and the outline side faces of the flat levels, triangles of the sloped ones,
 * collision-only plates, faint outlines of the big walls; the grind rails are separate (never fade, never block the
 * camera). All levels are one slab mesh, one rim-line mesh and one wall-line mesh (told apart by `gid`). */
export function buildPlatforms(b, pal) {
  const g = new THREE.Group(); g.userData.levels = [];
  const hsl = (l, sat) => new THREE.Color().setHSL(pal.hue / 360, sat, l), cTop = hsl(.16, .35), cSide = hsl(.08, .4), cRim = hsl(.62, .85), cWall = hsl(.2, .5), cGhost = hsl(.05, .3);   // vertex colours: top faces lighter than sides, wall outlines faint
  const groups = groupLevels(b), by = b.baseY, t = SLAB_T, n = Math.max(1, groups.length);
  const U = { uFade: { value: new Float32Array(n).fill(1) }, uOff: { value: new Float32Array(n) } };
  const mSlab = groupMaterial(new THREE.MeshStandardMaterial({ color: 0xffffff, vertexColors: true, roughness: .75, metalness: .1, emissive: hsl(.05, .45), emissiveIntensity: .6, side: THREE.DoubleSide }), n, U, .02);
  const mLines = groupMaterial(new THREE.LineBasicMaterial({ vertexColors: true, transparent: true, opacity: .8 }), n, U, .02), mWall = groupMaterial(new THREE.LineBasicMaterial({ vertexColors: true, transparent: true, opacity: .8 }), n, U, .3);
  const P = [], N = [], I = [], C = [], G = [], LP = [], LC = [], LG = [], WP = [], WC = [], WG = [];
  let gi = 0;
  const quad = (col, a, b, c, d, nn) => { const k = P.length / 3; P.push(...a, ...b, ...c, ...d); for (let q = 0; q < 4; q++) { N.push(...nn); C.push(col.r, col.g, col.b); G.push(gi); } I.push(k, k + 1, k + 2, k, k + 2, k + 3); };
  const edge = (A, B, col) => { LP.push(A[0], A[1], A[2], B[0], B[1], B[2]); LC.push(col.r, col.g, col.b, col.r, col.g, col.b); LG.push(gi, gi); };
  const wedge = (A, B) => { WP.push(A[0], A[1], A[2], B[0], B[1], B[2]); WC.push(cWall.r, cWall.g, cWall.b, cWall.r, cWall.g, cWall.b); WG.push(gi, gi); };
  const geo = (P, N, I, C, G) => { const gg = new THREE.BufferGeometry(); gg.setAttribute('position', new THREE.Float32BufferAttribute(P, 3)); if (N) gg.setAttribute('normal', new THREE.Float32BufferAttribute(N, 3)); gg.setAttribute('color', new THREE.Float32BufferAttribute(C, 3)); gg.setAttribute('gid', new THREE.Float32BufferAttribute(G, 1)); if (I) gg.setIndex(I); gg.computeBoundingSphere(); return gg; };
  const walls = (b.walls || []).slice(), wallOf = new Map();   // wall -> the group it belongs to: the highest group whose lowest level is at or below the wall's foot (+1.5 m), else the lowest
  for (const w of walls) { let k = 0; for (let i = 0; i < groups.length; i++) if (groups[i].y <= w[4] + 1.5) k = i; (wallOf.get(k) || wallOf.set(k, []).get(k)).push(w); }
  groups.forEach((G0, i) => {
    gi = i; g.userData.levels.push({ y: G0.y - by, ly: G0.y, lys: G0.levels.map((l) => l.y), fade: 1, show: true, off: 0 });
    for (const l of G0.levels) {
      if (!l.ramp) {   // (a ramp level's boxes are only its footprint for the 2D map / camera; its triangles are drawn instead)
        // greedy-merged: one top quad per merged rectangle, side faces + rim lines only along the OUTLINE of the level's floor (no bottom face: the slab material is double sided)
        const y1 = l.y - by, y0 = y1 - t, M = mergeBoxes(l.boxes), corner = new Set();
        for (const r of M.rects) quad(cTop, [r[0], y1, r[3]], [r[2], y1, r[3]], [r[2], y1, r[1]], [r[0], y1, r[1]], [0, 1, 0]);
        for (const e of M.edges) {
          quad(cSide, [e[0], y0, e[1]], [e[2], y0, e[3]], [e[2], y1, e[3]], [e[0], y1, e[1]], [e[4], 0, e[5]]);
          edge([e[0], y1, e[1]], [e[2], y1, e[3]], cRim); edge([e[0], y0, e[1]], [e[2], y0, e[3]], cRim);
          for (const [x, z] of [[e[0], e[1]], [e[2], e[3]]]) { const ck = x + ',' + z; if (!corner.has(ck)) { corner.add(ck); edge([x, y0, z], [x, y1, z], cRim); } }
        }
      }
      if (l.ghost) { const y1 = l.y - by - 0.02; for (const bx of mergeBoxes(l.ghost).rects) quad(cGhost, [bx[0], y1, bx[3]], [bx[2], y1, bx[3]], [bx[2], y1, bx[1]], [bx[0], y1, bx[1]], [0, 1, 0]); }   // collision-only floor: a dim plate, no sides / rim
      if (l.tris) {   // sloped floor: top triangles (drawn double sided) + their boundary edges as the rim
        const T = l.tris, eds = new Map(), vk = (x, y, z) => Math.round(x * 10) + ',' + Math.round(y * 10) + ',' + Math.round(z * 10);
        for (let k = 0; k < T.length; k += 9) {
          const v = [[T[k], T[k + 1] - by, T[k + 2]], [T[k + 3], T[k + 4] - by, T[k + 5]], [T[k + 6], T[k + 7] - by, T[k + 8]]], i0 = P.length / 3;
          const ux = v[1][0] - v[0][0], uy = v[1][1] - v[0][1], uz = v[1][2] - v[0][2], wx = v[2][0] - v[0][0], wy = v[2][1] - v[0][1], wz = v[2][2] - v[0][2];
          let nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx; const nl = Math.hypot(nx, ny, nz) || 1; nx /= nl; ny /= nl; nz /= nl;
          for (const q of v) { P.push(q[0], q[1], q[2]); N.push(nx, ny, nz); C.push(cTop.r, cTop.g, cTop.b); G.push(gi); } I.push(i0, i0 + 1, i0 + 2);
          for (let e = 0; e < 3; e++) { const A = v[e], B = v[(e + 1) % 3], ka = vk(A[0], A[1], A[2]), kb = vk(B[0], B[1], B[2]), key = ka < kb ? ka + '|' + kb : kb + '|' + ka, en = eds.get(key); if (en) en.n++; else eds.set(key, { n: 1, A, B }); }
        }
        for (const e of eds.values()) if (e.n === 1) edge(e.A, e.B, cRim);
      }
    }
    for (const w of wallOf.get(i) || []) { const A0 = [w[0], w[4] - by, w[1]], B0 = [w[2], w[4] - by, w[3]], A1 = [w[0], w[5] - by, w[1]], B1 = [w[2], w[5] - by, w[3]]; wedge(A0, B0); wedge(A1, B1); wedge(A0, A1); wedge(B0, B1); }   // faint outline of a wall segment (foot, top, the two ends)
  });
  const add = (o) => { o.frustumCulled = false; g.add(o); return o; };   // (one big mesh: culling it as a whole buys nothing, and the vertex shader moves levels)
  if (P.length) g.userData.slab = add(new THREE.Mesh(geo(P, N, I, C, G), mSlab));
  if (LP.length) g.userData.rim = add(new THREE.LineSegments(geo(LP, null, null, LC, LG), mLines));
  if (WP.length) g.userData.walls = add(new THREE.LineSegments(geo(WP, null, null, WC, WG), mWall));
  g.userData.U = U; g.userData.mats = [mSlab, mLines, mWall];
  if (b.rails && b.rails.length) g.add(buildRails(b, pal));
  return g;
}
/** The game's grind rails (map meshes grind*, stage 7 Planet's Core): one merged tube mesh along every centre line, bright and opaque so they read at any distance. */
export function buildRails(b, pal) {
  const P = [], N = [], I = [], SEG = 8, by = b.baseY;
  for (const r of b.rails) {
    const pts = r.pts.map((p) => new THREE.Vector3(p[0], p[1] - by, p[2])); if (pts.length < 2) continue;
    const rad = Math.max(0.16, Math.min(0.4, r.r || 0.2)), ring0 = P.length / 3; let prevN = null;
    pts.forEach((p, i) => {
      const t = (pts[Math.min(i + 1, pts.length - 1)].clone().sub(pts[Math.max(i - 1, 0)])).normalize(); if (!isFinite(t.x)) t.set(0, 1, 0);
      let n = prevN ? prevN.clone().sub(t.clone().multiplyScalar(prevN.dot(t))) : new THREE.Vector3(0, 1, 0).sub(t.clone().multiplyScalar(t.y)); if (n.lengthSq() < 1e-6) n = new THREE.Vector3(1, 0, 0).sub(t.clone().multiplyScalar(t.x)); n.normalize(); prevN = n;
      const bn = new THREE.Vector3().crossVectors(t, n).normalize();
      for (let k = 0; k < SEG; k++) { const a = (k / SEG) * Math.PI * 2, c = Math.cos(a), s = Math.sin(a), nx = n.x * c + bn.x * s, ny = n.y * c + bn.y * s, nz = n.z * c + bn.z * s; P.push(p.x + nx * rad, p.y + ny * rad, p.z + nz * rad); N.push(nx, ny, nz); }
    });
    for (let i = 0; i + 1 < pts.length; i++) for (let k = 0; k < SEG; k++) { const a = ring0 + i * SEG + k, c = ring0 + i * SEG + (k + 1) % SEG, d = ring0 + (i + 1) * SEG + k, e = ring0 + (i + 1) * SEG + (k + 1) % SEG; I.push(a, d, c, c, d, e); }
  }
  const gg = new THREE.BufferGeometry(); gg.setAttribute('position', new THREE.Float32BufferAttribute(P, 3)); gg.setAttribute('normal', new THREE.Float32BufferAttribute(N, 3)); gg.setIndex(I);
  const m = new THREE.Mesh(gg, new THREE.MeshStandardMaterial({ color: new THREE.Color().setHSL(.12, .9, .55), emissive: new THREE.Color().setHSL(.12, .95, .45), emissiveIntensity: .8, roughness: .35, metalness: .3 }));
  m.name = 'grind-rails'; m.frustumCulled = false; m.userData.rails = true; return m;
}

/** Per frame: levels above the action fade out (with hysteresis: they hide 2.5 m above the highest fighter and come back at 1 m, so a jump never makes them flicker),
 *  and each level follows the real floor under the standing fighters (`off`, game metres) so feet stand ON the slab. Only the two uniform arrays change; nothing is rebuilt. */
export function updatePlatforms(g, b, top, dt, occl, quality = 0) {
  const faint = quality >= 1 ? 0 : 0.07, U = g.userData.U, F = U.uFade.value, O = U.uOff.value; let partial = false;   // Medium / Low: levels above the action disappear entirely, no wall outlines
  g.userData.levels.forEach((u, gi) => {
    const y = u.y;
    if (u.show && y > top + 2.5) u.show = false; else if (!u.show && y <= top + 1.0) u.show = true;
    let hid = false; if (occl && occl.size) for (const v of u.lys) if (occl.has(v)) { hid = true; break; }   // a slab between the camera and a fighter turns translucent (like retail)
    const target = u.show ? (hid ? .12 : 1) : faint, k = 1 - Math.exp(-dt * 4);
    u.fade += (target - u.fade) * k; if (Math.abs(target - u.fade) < 0.004) u.fade = target;
    F[gi] = u.fade; if (u.fade > 0.02 && u.fade < 0.995) partial = true;
    let off = 0, no = 0; if (b.off) for (const v of u.lys) { const o = b.off.get(v); if (o != null) { off += o; no++; } } off = no ? off / no : 0; u.off += (off - u.off) * (1 - Math.exp(-dt * 3)); O[gi] = u.off;
  });
  const mSlab = g.userData.mats[0]; if (mSlab.transparent !== partial) { mSlab.transparent = partial; }   // opaque (early-z, no blending) while every visible level is at full opacity
  if (g.userData.walls) g.userData.walls.visible = quality === 0;
}
