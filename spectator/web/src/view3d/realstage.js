// The real stage from the viewer's own disc: static meshes in game coordinates (the same frame as the fighters), far sky that follows the camera,
// transparent / cut-out parts, scrolling surfaces. detail 'full' = everything, 'lite' = fewer draws for phones (no sky mesh, no blending, no scrolling, far scenery trimmed).
import * as THREE from 'three';
import { loadStageData } from '../iso/stageload.js';
import { loadStageObjects } from '../iso/stageobjects.js';

// Scenery between the camera and a fighter is dithered away (screen-door) so fighters stay visible on real stages:
// gears, pillars and railings in front of a fighter fade to a ghost while they cover it. One cheap test per fragment
// against at most 4 fighter rays.
const FADE_MAX = 4;
function fadeMaterial(mat, U) {
  mat.onBeforeCompile = (sh) => {
    Object.assign(sh.uniforms, U);
    sh.vertexShader = sh.vertexShader.replace('#include <common>', '#include <common>\nvarying vec3 vWp;').replace('#include <fog_vertex>', '#include <fog_vertex>\nvWp = (modelMatrix * vec4(transformed, 1.0)).xyz;');
    sh.fragmentShader = sh.fragmentShader.replace('#include <common>', '#include <common>\nvarying vec3 vWp; uniform vec4 uFp[' + FADE_MAX + ']; uniform vec3 uCam; uniform int uN;')
      .replace('#include <clipping_planes_fragment>', `#include <clipping_planes_fragment>
      { vec3 rv = vWp - uCam; for (int i = 0; i < ${FADE_MAX}; i++) { if (i >= uN) break; vec3 f = uFp[i].xyz - uCam; float fl = length(f); float t = dot(rv, f) / fl;
        if (t > 0.4 && t < fl - 0.9) { float ang = length(rv - f / fl * t) / max(t, 0.001); if (ang < uFp[i].w) { float hh = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453); if (hh > 0.2) discard; } } } }`);
  };
  mat.customProgramCacheKey = () => 'rsfade' + FADE_MAX;
}
const SCROLL = 0.045;   // uv units per second for scrolling surfaces (the game scrolls them from script; a calm guess)

export async function buildRealStage(stageId, { detail = 'full', baseY = 0, centre = [0, 0], radius = 40, onProgress = () => {} } = {}) {
  const { data, texs, anchors } = await loadStageData(stageId, onProgress);
  const simple = detail === 'lite';
  const main = new THREE.Group(), sky = new THREE.Group(), anim = [], mats = [], geos = [], owned = [];
  const U = { uFp: { value: Array.from({ length: FADE_MAX }, () => new THREE.Vector4()) }, uCam: { value: new THREE.Vector3() }, uN: { value: 0 } };
  const cullR = simple ? Math.max(radius * 2.4, 90) : Infinity;
  let calls = 0, tris = 0; const skyCol = new THREE.Color(0, 0, 0); let skyW = 0;
  for (const g of data.groups) {
    if (simple && g.layer === 'sky') { // average colour of the sky texture only
      const t = texs[g.tex]; if (t && t.tx.image) { const a = t.tx.image.data; let r = 0, gg = 0, b = 0, n = 0; for (let i = 0; i < a.length; i += 16) { r += a[i]; gg += a[i + 1]; b += a[i + 2]; n++; } const w = g.idx.length / 3; skyCol.r += r / n / 255 * w; skyCol.g += gg / n / 255 * w; skyCol.b += b / n / 255 * w; skyW += w; }
      continue;
    }
    const t = g.tex >= 0 ? texs[g.tex] : null, blend = !simple && (g.alphaFlag || (t && t.blend)), cut = !blend && (g.alphaFlag || (t && t.cut));
    if (simple && (g.glow || (g.alphaFlag && t && t.blend))) continue;   // soft transparent surfaces (glass, mist) are skipped in the simple look
    let pos = g.pos, uv = g.uv, col = g.col, idx = g.idx;
    if (cullR < Infinity) {   // trim far scenery: keep triangles whose first vertex is within cullR of the stage centre
      const keep = []; for (let i = 0; i < idx.length; i += 3) { const a = idx[i] * 3; if (Math.hypot(pos[a] - centre[0], pos[a + 2] - centre[1]) <= cullR) keep.push(idx[i], idx[i + 1], idx[i + 2]); }
      if (!keep.length) continue; idx = new Uint32Array(keep);
    }
    const geo = new THREE.BufferGeometry();
    geo.setAttribute('position', new THREE.BufferAttribute(pos, 3)); geo.setAttribute('uv', new THREE.BufferAttribute(uv, 2)); geo.setAttribute('color', new THREE.BufferAttribute(col, 3));
    geo.setIndex(new THREE.BufferAttribute(idx, 1)); geo.computeBoundingSphere(); geos.push(geo);
    let map = t ? t.tx.clone() : null;   // own copy: the cached decode is shared between viewers / detail levels
    const scroll = !simple && g.layer === 'uv' && map;
    if (map) { if (simple) { map.generateMipmaps = false; map.minFilter = THREE.LinearFilter; } map.needsUpdate = true; owned.push(map); }
    const add = g.glow && !simple;   // light effects add onto the scene instead of covering it
    const mat = new THREE.MeshBasicMaterial({ map, vertexColors: true, side: (blend || cut || add) ? THREE.DoubleSide : THREE.FrontSide, transparent: !!blend || add, blending: add ? THREE.AdditiveBlending : THREE.NormalBlending, alphaTest: cut && !add ? 0.4 : 0, depthWrite: !blend && !add, fog: false, toneMapped: false, color: map ? 0xffffff : 0x8890b8 });
    if (g.layer !== 'sky') fadeMaterial(mat, U);
    mats.push(mat);
    const mesh = new THREE.Mesh(geo, mat); mesh.frustumCulled = true;
    mesh.renderOrder = g.layer === 'sky' ? -100 : add ? 11 : blend ? 10 : 0;
    if (g.layer === 'sky') { mat.depthTest = false; mat.depthWrite = false; mesh.frustumCulled = false; mesh.renderOrder = blend ? 1 : 0; sky.add(mesh); }
    else main.add(mesh);
    if (scroll) anim.push(map);
    calls++; tris += idx.length / 3;
  }
  if (!simple) { try { for (const o of await loadStageObjects(stageId, anchors)) { main.add(o); owned.push({ dispose() { o.traverse((m) => { if (m.geometry) m.geometry.dispose(); if (m.material) (Array.isArray(m.material) ? m.material : [m.material]).forEach((q) => { if (q.map) q.map.dispose(); q.dispose(); }); }); } }); } } catch (e) { /* the stage works without them */ } }
  main.position.y = -baseY;
  sky.position.y = -baseY;
  if (skyW) skyCol.multiplyScalar(1 / skyW);
  /** highest walkable surface at or below y under (x, z) in game coordinates (tests / diagnostics; scans the main layer's triangles) */
  const floorBelow = (x, z, y) => {
    let best = -Infinity;
    for (const g of data.groups) {
      if (g.layer === 'sky') continue; const P = g.pos, I = g.idx;
      for (let i = 0; i < I.length; i += 3) {
        const a = I[i] * 3, b = I[i + 1] * 3, c = I[i + 2] * 3, ax = P[a], az = P[a + 2], bx = P[b], bz = P[b + 2], cx = P[c], cz = P[c + 2];
        const d0 = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz); if (Math.abs(d0) < 1e-9) continue;
        const l1 = ((bz - cz) * (x - cx) + (cx - bx) * (z - cz)) / d0, l2 = ((cz - az) * (x - cx) + (ax - cx) * (z - cz)) / d0, l3 = 1 - l1 - l2; if (l1 < 0 || l2 < 0 || l3 < 0) continue;
        const hy = l1 * P[a + 1] + l2 * P[b + 1] + l3 * P[c + 1]; if (hy <= y + 0.3 && hy > best) best = hy;
      }
    }
    return best === -Infinity ? null : best;
  };
  return {
    floorBelow, main, sky, calls, tris, stats: { groups: data.groups.length, tris: data.tris }, skyColor: skyW ? skyCol : null, hasSky: sky.children.length > 0, bounds: data.bounds,
    /** fighters (scene metres, body centre) the scenery must not hide, and the camera */
    setFocus(pts, camPos) { const n = Math.min(FADE_MAX, pts.length); U.uN.value = n; U.uCam.value.copy(camPos); for (let i = 0; i < n; i++) { const p = pts[i], d = Math.max(1, Math.hypot(p.x - camPos.x, p.y - camPos.y, p.z - camPos.z)); U.uFp.value[i].set(p.x, p.y, p.z, 1.5 / d); } },
    update(dt, camPos) { sky.position.set(camPos.x, -baseY + Math.max(0, camPos.y) * 0.2, camPos.z); for (const m of anim) { m.offset.y = (m.offset.y - SCROLL * dt) % 1; } },
    dispose() { geos.forEach((g) => g.dispose()); mats.forEach((m) => m.dispose()); owned.forEach((m) => m.dispose()); },
  };
}
