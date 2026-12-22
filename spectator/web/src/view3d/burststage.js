// The EX Burst backdrop from the viewer's disc: nested sky shells around the two fighters whose textures scroll, in place of the stage.
import * as THREE from 'three';
import { isoGet } from '../iso/isofs.js';
import { mpkNamed } from '../iso/objx.js';
import { parseGMO } from '../iso/gmo.js';
import { buildStageData, decodeTextures } from '../iso/stagemodel.js';
// the villains' backdrop is org98 (the side byte of the game's character table), Feral Chaos has his own
const CHAOS = [2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25];
export const BURST_STAGE = { ...Object.fromEntries(CHAOS.map((id) => [id, 'org98.gmo'])), 32: 'org97.gmo' };
export const stageFile = (charId) => BURST_STAGE[charId] || 'org99.gmo';
// texture scroll per 60 Hz tick (UVSCROLL in the models), by bone
const SCROLL = {
  'org99.gmo': { polySurface14: [.00064, .006], polySurface13: [-.004, .015], polySurface27: [.0007, .025] },
  'org98.gmo': { polySurface14: [.00064, .006], polySurface13: [-.004, .01], polySurface27: [.0007, .02] },
  'org97.gmo': { '00A_sky-0000': [-.001, .006], '00B_sky-0000': [0, .01], '00C_sky-0000': [.001, .002] },
};
const SUBTRACT = ['org98.gmo' + 'polySurface27', 'org97.gmo' + '00B_sky-0000'];
const GLASS = 100078;   // the sound of the breaking glass
/** the tick of the lead-in at which the black breaks and the backdrop appears: the glass sound, else right after the last hit window opens */
export function glassTick(tl) {
  const s = tl && tl.keyed.find((e) => e.op === 0x0303 && e.args[0] === GLASS); if (s) return s.frame;
  const hits = tl ? tl.ranged.filter((e) => e.op === 0x0200).map((e) => e.start) : []; return hits.length ? Math.max(...hits) + 6 : 30;
}
/** -> {group, update(tick), dispose}: the backdrop of the burster `charId` */
export async function loadBurstStage(charId) {
  const file = stageFile(charId), raw = mpkNamed(await isoGet('general_archive/field/field.bin'))[file]; if (!raw) throw new Error(file + ' is not on the disc');
  const c = parseGMO(raw), data = await buildStageData(c, { tagOwner: true }), texs = decodeTextures(c), group = new THREE.Group(), own = [], maps = [];
  const order = Object.keys(SCROLL[file]);
  for (const g of data.groups) {
    const shell = order.indexOf(g.bone), t = texs[g.tex], map = t ? t.tx.clone() : null; if (map) { map.needsUpdate = true; maps.push([map, SCROLL[file][g.bone] || [.001, .005]]); own.push(map); }
    const geo = new THREE.BufferGeometry(); geo.setAttribute('position', new THREE.BufferAttribute(g.pos, 3)); geo.setAttribute('uv', new THREE.BufferAttribute(g.uv, 2)); geo.setAttribute('color', new THREE.BufferAttribute(Float32Array.from({ length: g.al.length * 4 }, (_, i) => (i % 4 === 3 ? g.al[i >> 2] : g.col[(i >> 2) * 3 + i % 4] ** 2.2)), 4)); geo.setIndex(new THREE.BufferAttribute(g.idx, 1));
    const mat = new THREE.MeshBasicMaterial({ map, vertexColors: true, side: THREE.DoubleSide, transparent: g.alphaFlag, depthWrite: shell < 0, depthTest: shell < 0, fog: false, toneMapped: false });
    if (g.alphaFlag) { mat.blending = THREE.CustomBlending; mat.blendSrc = THREE.SrcAlphaFactor; mat.blendDst = THREE.OneFactor; mat.blendEquation = SUBTRACT.includes(file + g.bone) ? THREE.ReverseSubtractEquation : THREE.AddEquation; }   // the shells add up; some take light away (material blend 2)
    const mesh = new THREE.Mesh(geo, mat); mesh.frustumCulled = false; mesh.renderOrder = shell < 0 ? 10 : shell; group.add(mesh); own.push(geo, mat);
  }
  texs.forEach((t) => t && t.tx.dispose());
  return { group, update(tick) { for (const [m, [u, v]] of maps) m.offset.set((u * tick) % 1, (v * tick) % 1); }, dispose() { own.forEach((o) => o.dispose()); } };
}
