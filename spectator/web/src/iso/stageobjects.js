// Separate objects a stage places at its INS_<name> dummy bones: models are f_<stage>NNN.gmo inside
// map/maparc_<stage>_1.mpk. The INS name -> file link is in undecoded code / tables, so it is a small table checked by
// eye.
import * as THREE from 'three';
import { isoGet, isoHas } from './isofs.js';
import { parseGMO, buildCharacter, poseBind } from './gmo.js';
import { STAGE_MAP } from '../stages.js';

export const STAGE_OBJECTS = {
  ele00: [{ ins: 'INS_mother', file: 'f_ele130.gmo' }],
};

function member(mpk, name) {
  const dv = new DataView(mpk.buffer, mpk.byteOffset, mpk.byteLength), n = dv.getUint32(8, true), nm = (o) => { let s = ''; while (mpk[o]) s += String.fromCharCode(mpk[o++]); return s; };
  for (let i = 0; i < n; i++) { const b = 16 + i * 16; if (nm(dv.getUint32(b, true)) === name) { const o = dv.getUint32(b + 4, true); return mpk.subarray(o, o + dv.getUint32(b + 8, true)); } }
  return null;
}
/** -> [THREE.Group] placed in game coordinates (the same frame as the stage meshes) */
export async function loadStageObjects(stageId, anchors) {
  const name = STAGE_MAP[stageId], spec = name && STAGE_OBJECTS[name], arcName = `map/maparc_${name}_1.mpk`; if (!spec || !anchors || !isoHas(arcName)) return [];
  const mpk = await isoGet(arcName), out = [];
  for (const o of spec) {
    const raw = member(mpk, o.file), at = anchors.filter((a) => a.root === o.ins); if (!raw || !at.length) continue;
    const gmo = parseGMO(raw);
    for (const a of at.filter((x) => x.bone !== o.ins)) {   // the dummies under the INS_ root (the root itself is a transform group)
      const view = { scene: new THREE.Group() }; buildCharacter(gmo, view); poseBind(view);
      const g = new THREE.Group(); g.add(view.scene); g.matrixAutoUpdate = false; g.matrix.fromArray(a.m); g.matrixWorldNeedsUpdate = true; out.push(g);
    }
  }
  return out;
}
