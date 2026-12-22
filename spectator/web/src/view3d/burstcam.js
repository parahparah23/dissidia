// The game's own EX Burst camera: a bone of the burster's animation is the eye (it looks down -Z, +Y up) and its Z scale is the vertical field of view.
import * as THREE from 'three';
import { CHARS } from '../protocol.js';
import { isoHas } from '../iso/isofs.js';
import { createObjectRig } from '../iso/rigs.js';
const CAM_EVENT = 0x030C, BONES = ['camera_include', 'camera2_include'];
export const GAME_ASPECT = 480 / 272;
const S = new THREE.Vector3();
function boneShot(rig, name, mi, tick) {
  const i = rig.boneIndex(name); if (i < 0) return null; const pos = new THREE.Vector3(), quat = new THREE.Quaternion();
  rig.poseAt(mi, tick / 2)[i].decompose(pos, quat, S); const fov = Math.abs(S.z); return fov > 1.001 && fov < 170 ? { pos, quat, fov } : null;   // (a scale of 1 = the bone is not a camera now)
}
/** the shot a script's animation asks for at timeline tick `tick`, relative to the burster: {pos, quat, fov, preset}, or null (the script uses the normal camera) */
export function burstShot(rig, bank, motion, tick) {
  const tl = bank && bank.timelines.get(motion); if (!tl || !rig.c.motions[motion]) return null;
  let ev = null; for (const e of tl.ranged) if (e.op === CAM_EVENT && e.start <= tick && e.end >= tick) ev = e; if (!ev) return null;
  const k = ev.args[1] === 1 ? 1 : 0, s = boneShot(rig, BONES[k], motion, tick) || boneShot(rig, BONES[1 - k], motion, tick); return s && { ...s, preset: ev.args[0] };
}
/** whether a script's motion brings its own shots */
export const ownShots = (bank, script) => { const tl = bank && bank.timelines.get(bank.map.get(script)); return !!tl && tl.ranged.some((e) => e.op === CAM_EVENT); };
const PROMPT_CAM = 10000, cams = new Map();
/** the camera of a character's button prompts, which bring no shots of their own: animation 10000 of the camera object `d_<code>`; null for who has none */
export function loadPromptCam(charId) {
  const stem = 'd_' + (CHARS[charId] || [])[1]; if (!isoHas(`obj/${stem}.gmo`) || !isoHas(`obj/${stem}.objx`)) return Promise.resolve(null);
  if (!cams.has(charId)) cams.set(charId, createObjectRig(stem).then((rig) => { const mi = rig.motionOf(PROMPT_CAM, -1), m = mi == null ? null : rig.c.motions[mi]; return m ? { rig, mi, len: (m.end - m.start) * 2 } : null; }).catch((e) => { cams.delete(charId); throw e; }));
  return cams.get(charId);
}
/** its shot `tick` ticks after the prompts began, relative to the middle of the burst's own floor */
export const promptShot = (cam, tick) => boneShot(cam.rig, BONES[0], cam.mi, Math.min(Math.max(0, tick), cam.len));
/** vertical field of view (degrees) that shows the game's whole picture on a screen of this aspect: unchanged on wide screens, wider on tall ones */
export const fitFov = (fov, aspect) => (aspect >= GAME_ASPECT ? fov : Math.min(150, 2 * Math.atan(Math.tan(fov * Math.PI / 360) * GAME_ASPECT / aspect) * 180 / Math.PI));
/** the camera for moments without an authored shot, and the steady one of reduced motion: both bodies from the side */
export function pairShot(a, b, aspect) {
  const dx = b.x - a.x, dz = b.z - a.z, sep = Math.hypot(dx, dz), side = sep > .3 ? Math.atan2(dz, dx) + Math.PI / 2 : Math.PI, look = new THREE.Vector3().addVectors(a, b).multiplyScalar(.5);
  const d = Math.max(5.5, a.distanceTo(b) * 1.1 + 4) * Math.max(1, 1.2 / aspect); return { look, pos: new THREE.Vector3(look.x + Math.cos(side) * d, look.y + d * .12, look.z + Math.sin(side) * d) };
}
