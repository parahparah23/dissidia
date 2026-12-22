// EX Burst camera where the game's own shots are not there (no disc, a character that is not on it): a new angle on every new script of the burster.
import * as THREE from 'three';
const cam = new THREE.PerspectiveCamera(), V = new THREE.Vector3();
/** A = the burster, B = the victim (scene coordinates); cine = {phase, cut, a}; the screen {fov, aspect} -> {pos, look}. Phase 0 = lead-in: a low close-up of the burster; 1 = prompts: three-quarter shots of both; 2 = finisher: low and wide */
export function cineShot(A, B, cine, { fov, aspect }) {
  const sep = Math.hypot(B.x - A.x, B.z - A.z), dir = sep > .1 ? Math.atan2(B.x - A.x, B.z - A.z) : A.yaw || 0, side = cine.a % 2 ? 1 : -1;
  if (cine.phase === 0) { const a = dir + side * .85, d = 3.1 * Math.max(1, 1 / aspect); return { pos: new THREE.Vector3(A.x + Math.sin(a) * d, A.y + .6, A.z + Math.cos(a) * d), look: new THREE.Vector3(A.x, A.y + 1.15, A.z) }; }
  const odd = cine.cut % 2, wide = cine.phase === 2, a = dir + side * (odd ? -1 : 1) * (Math.PI / 2 - (wide ? .2 : .55 + .12 * (cine.cut % 3))), look = new THREE.Vector3((A.x + B.x) / 2, (A.y + B.y) / 2 + 1.05, (A.z + B.z) / 2), pos = new THREE.Vector3();
  cam.fov = fov; cam.aspect = aspect; cam.near = .1; cam.updateProjectionMatrix();
  for (let d = wide ? 6 : 4.2, i = 0; i < 40; i++, d *= 1.12) {   // back until both stand inside the picture
    pos.set(look.x + Math.sin(a) * d, look.y + (wide ? -.65 : odd ? .9 : -.25), look.z + Math.cos(a) * d); cam.position.copy(pos); cam.lookAt(look); cam.updateMatrixWorld(true);
    if ([A, B].every((f) => [0, 1.9].every((h) => { V.set(f.x, f.y + h, f.z).project(cam); return V.z < 1 && Math.abs(V.x) < .82 && Math.abs(V.y) < .8; }))) break;
  }
  return { pos, look };
}
