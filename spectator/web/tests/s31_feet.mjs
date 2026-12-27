// Pedestal figures stand still: a cape, coat or hair below the soles must not lift them (Firion's cape made him bob).   ISO=<disc> node tests/s31_feet.mjs
import * as THREE from 'three';
import { needIso } from './iso_node.mjs';
await needIso();
const { createIsoRig, rigAvailable } = await import('../src/iso/rigs.js'), { ground } = await import('../src/ui/podium.js');
let fail = 0, n = 0; const FEET = /^[lr]_(foot|toe)$/;
for (let id = 1; id < 60; id++) for (const cs of [1, 2, 3]) {
  if (!rigAvailable(id, cs)) continue;
  const rig = await createIsoRig(id, cs), root = new THREE.Group(), f = { rig, root, object: rig.object, iso: true }; root.position.y = 1; root.add(rig.object); n++;
  const feet = () => { root.updateMatrixWorld(true); return Math.min(...rig.view.bones.filter((b) => FEET.test(b.name)).map((b) => b.matrixWorld.elements[13])); };
  const m = rig.c.motions[rig.idle], err = [];
  for (let k = 0; k <= m.end - m.start; k += 4) { rig.pose({ script: 1, motion: -1, mt: k }); rig.object.position.y = 0; const own = feet(); ground(f, 1 / 30); err.push(Math.abs(feet() - own)); }
  if (Math.max(...err) > 1e-6) { fail++; console.log('FAIL', id, cs, 'moved', Math.max(...err).toFixed(3), 'by the pedestal code while idle'); }
  // an attack: blended in, nothing of the body under the floor, no jump when it ends
  f.acting = true; const mi = rig.attackMotions()[0]; for (let k = 0; k < 12; k++) { rig.playMotion(mi, k); ground(f, 1 / 30); }
  if (feet() < 1 - 0.02 * rig.height) { fail++; console.log('FAIL', id, cs, 'feet under the floor in an attack', feet().toFixed(3)); }
  f.acting = false; const y0 = rig.object.position.y; ground(f, 1 / 30); if (Math.abs(rig.object.position.y - y0) > Math.abs(y0) * 0.2 + 1e-6) { fail++; console.log('FAIL', id, cs, 'jump after an attack'); }
  rig.dispose();
}
console.log(fail ? fail + ' failed' : 'ok', n, 'figures'); process.exit(fail ? 1 : 0);
