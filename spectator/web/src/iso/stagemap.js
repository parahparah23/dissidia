// The real stage as a 2D map: the stage model from the viewer's own disc rendered ONCE from straight above
// (orthographic), textured and lit, height tinted (lower floors darker and bluer, upper floors warm and bright;
// ceilings and props above the highest floor are cut away, scenery below the lowest floor too), into an image used as
// the 2D view's background.
import * as THREE from 'three';
import { loadStageData } from './stageload.js';

const cache = new Map();
export const MAP_MAX_PX = 1536;
/** -> { canvas, bounds: [x0, z0, x1, z1] (game metres, the map's extent), lo, hi } ; opts.bo = the stage blockout (levels / bounds), opts.px = longest side in pixels */
export function stageMap(stageId, { bo = null, px = MAP_MAX_PX, onProgress } = {}) {
  const key = stageId + ':' + px;
  if (!cache.has(key)) cache.set(key, render(stageId, bo, px, onProgress).catch((e) => { cache.delete(key); throw e; }));
  return cache.get(key);
}
export const dropStageMaps = () => cache.clear();

const TINT_VS = (sh) => sh.vertexShader.replace('#include <common>', '#include <common>\nvarying vec3 vWp;').replace('#include <begin_vertex>', '#include <begin_vertex>\nvWp = (modelMatrix * vec4(transformed, 1.0)).xyz;');
async function render(stageId, bo, px, onProgress) {
  const { data, texs } = await loadStageData(stageId, onProgress);
  const walk = bo && bo.walk && bo.walk.length ? bo.walk : null, ys = walk ? walk.map((l) => l.y) : null;
  // extent: the blockout's bounds (the playfield) plus a margin, else the model's own bounds
  let [x0, z0, x1, z1] = bo && bo.bounds ? bo.bounds : [data.bounds.min[0], data.bounds.min[2], data.bounds.max[0], data.bounds.max[2]];
  const mg = Math.max(6, (x1 - x0 + z1 - z0) * .06); x0 -= mg; z0 -= mg; x1 += mg; z1 += mg;
  const lo = ys ? Math.min(...ys.filter((y) => y > Math.max(...ys) - 60)) - 2.5 : -1e4, hi = ys ? Math.max(...ys) + 3 : 1e4, top = ys ? Math.max(...ys) + 2.2 : 1e4;   // cut: above the highest floor + 2.2 m, below the lowest real floor - 2.5 m
  const w = x1 - x0, hgt = z1 - z0, k = px / Math.max(w, hgt), W = Math.max(64, Math.round(w * k)), H = Math.max(64, Math.round(hgt * k));
  const canvas = document.createElement('canvas'); canvas.width = W; canvas.height = H;
  const r = new THREE.WebGLRenderer({ canvas, antialias: true, preserveDrawingBuffer: true, alpha: false }); r.setSize(W, H, false); r.setPixelRatio(1); r.outputColorSpace = THREE.SRGBColorSpace; r.setClearColor(0x050a1e, 1);
  r.clippingPlanes = [new THREE.Plane(new THREE.Vector3(0, -1, 0), top), new THREE.Plane(new THREE.Vector3(0, 1, 0), -lo)];
  const scene = new THREE.Scene(), geos = [], mats = [], owned = [], U = { uLo: { value: lo + 2 }, uHi: { value: hi } };
  for (const g of data.groups) {
    if (g.layer === 'sky') continue;
    if (g.glow) continue;
    const t = g.tex >= 0 ? texs[g.tex] : null, blend = g.alphaFlag || (t && t.blend), cut = !blend && (g.alphaFlag || (t && t.cut)); if (blend && t && t.blend) continue;   // soft transparent parts (mist, glass) stay out of a floor plan
    const geo = new THREE.BufferGeometry(); geo.setAttribute('position', new THREE.BufferAttribute(g.pos, 3)); geo.setAttribute('uv', new THREE.BufferAttribute(g.uv, 2)); geo.setAttribute('color', new THREE.BufferAttribute(g.col, 3)); geo.setIndex(new THREE.BufferAttribute(g.idx, 1)); geos.push(geo);
    const map = t ? t.tx.clone() : null; if (map) { map.needsUpdate = true; owned.push(map); }
    const mat = new THREE.MeshBasicMaterial({ map, vertexColors: true, side: THREE.DoubleSide, alphaTest: cut ? .4 : 0, fog: false, toneMapped: false, color: map ? 0xffffff : 0x8890b8 });
    mat.onBeforeCompile = (sh) => {   // a light from above and the left (flat shading from the screen-space derivatives) and the height tint
      Object.assign(sh.uniforms, U); sh.vertexShader = TINT_VS(sh);
      sh.fragmentShader = sh.fragmentShader.replace('#include <common>', '#include <common>\nvarying vec3 vWp; uniform float uLo; uniform float uHi;')
        .replace('#include <dithering_fragment>', `#include <dithering_fragment>
        { vec3 n = normalize(cross(dFdx(vWp), dFdy(vWp))); if (n.y < 0.0) n = -n; float up = clamp(n.y, 0.0, 1.0); float dl = .55 + .45 * clamp(dot(n, normalize(vec3(-.4, 1.0, -.3))), 0.0, 1.0);
          float hh = clamp((vWp.y - uLo) / max(1.0, uHi - uLo), 0.0, 1.0); vec3 tint = mix(vec3(.46, .56, .86), vec3(1.0, .96, .86), hh);
          gl_FragColor.rgb *= dl * tint * (.7 + .3 * hh); gl_FragColor.rgb = mix(gl_FragColor.rgb * .8, gl_FragColor.rgb, up); }`);
    };
    mat.customProgramCacheKey = () => 'stagemap'; mats.push(mat); scene.add(new THREE.Mesh(geo, mat));
  }
  const cx = (x0 + x1) / 2, cz = (z0 + z1) / 2, cam = new THREE.OrthographicCamera(-w / 2, w / 2, hgt / 2, -hgt / 2, 1, 2000);   // looking straight down; screen right = +x, screen up = -z (z grows downwards, like the 2D view)
  cam.position.set(cx, 1000, cz); cam.up.set(0, 0, -1); cam.lookAt(cx, 0, cz); cam.updateProjectionMatrix();
  r.render(scene, cam);
  const out = document.createElement('canvas'); out.width = W; out.height = H; out.getContext('2d').drawImage(canvas, 0, 0);
  geos.forEach((g) => g.dispose()); mats.forEach((m) => m.dispose()); owned.forEach((m) => m.dispose()); r.dispose(); r.forceContextLoss();
  return { canvas: out, bounds: [x0, z0, x1, z1], lo, hi, w: W, h: H };
}
