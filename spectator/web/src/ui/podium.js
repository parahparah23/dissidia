// The Players page podium (lazy chunk: three.js is fetched only with a top three and WebGL). Each player's most-used
// character and costume: the real model with the viewer's ISO, else a stand-in (else a crystal). Capped for phones (30
// fps, only while visible). `solo`: one gold pedestal. Reduced motion: one still frame.
import * as THREE from 'three';
import { crystalPoint } from '../view3d/crystal.js';
import { RoomEnvironment } from 'three/examples/jsm/environments/RoomEnvironment.js';
import { createIsoRig, rigAvailable } from '../iso/rigs.js';
import { isoState } from '../iso/state.js';
import { createStandIn } from '../view3d/standins.js';
import { ISO_BODY_H } from '../view3d/standin_data.js';
import { reducedMotion } from '../settings.js';

const PLACES = [   // x, pedestal height, colour (metal), emissive trim
  { x: 0, h: 1.25, metal: 0xe8c45c, trim: 0xffe9a0 },        // 1 gold
  { x: -2.35, h: 0.85, metal: 0xc9d4e6, trim: 0xeaf4ff },    // 2 silver
  { x: 2.35, h: 0.6, metal: 0xc98a52, trim: 0xffc99a },      // 3 bronze
];
const DUEL = [   // two rivals, one at each side of a wide plate (x is set in resize())
  { x: -3, h: 0.2, metal: 0xe8c45c, trim: 0xffe9a0 },
  { x: 3, h: 0.2, metal: 0x4f9fd0, trim: 0xbfeaff },
];
const PLAIN = { metal: 0x2a3360, trim: 0x56629e, matte: true };   // a pedestal that says nothing about rank: dark slate stone, not a metal (a light or shiny one reads as silver)
/** medal colours mean rank: 1 gold, 2 silver, 3 bronze; any other rank, or none, is plain */
export const rankMetal = (rank) => PLACES[rank - 1] || PLAIN;
const FIG_H = 1.9;
/** how tall a fighter is drawn: a real body height (m) -> podium height. The fighters keep their relative sizes (Shantotto is small, Golbez a giant), squeezed so the tallest still fits the frame */
const dispH = (h) => FIG_H * Math.min(1.45, Math.max(0.55, Math.pow(h / 1.95, 0.75)));
/** a short cross-fade between two animations: the bones' pose just before a switch is kept and mixed into the new pose over `dur` s */
function blender(bones, dur = 0.3) {
  let key = null, t0 = 0, snap = null;
  return {
    before(k, t) { if (k === key) return; if (key !== null) { const b = bones(); snap = b.map((o) => [o.position.clone(), o.quaternion.clone(), o.scale.clone()]); t0 = t; } key = k; },
    after(t) {
      if (!snap) return; const u = (t - t0) / dur; if (u >= 1) { snap = null; return; }
      const w = 1 - u * u * (3 - 2 * u), b = bones();   // 1 = still the old pose
      for (let i = 0; i < b.length && i < snap.length; i++) { b[i].position.lerp(snap[i][0], w); b[i].quaternion.slerp(snap[i][1], w); b[i].scale.lerp(snap[i][2], w); }
    },
  };
}

const gv = new THREE.Vector3();
const FOOT = /^[lr]_(foot|toe)$/, BODY = /^(hip|waist|chest|neck|head|[lr]_(femur|tibia|foot|toe|uparm|foarm|hand))$/;   // bone names, the same in every fighter's model
/** the points that tell where a figure stands: the vertices of its feet, and for a real model also its joints (it can land on its hands). Never cloth, hair or weapons: a cape that swings below the soles must not lift the fighter */
function soles(f) {
  const out = [];
  if (f.iso) {
    const r = f.rig.active(), names = r.c.bones.map((b) => b.name);
    f.joints = r.view.bones.filter((b) => BODY.test(b.name));
    r.view.root.traverse((o) => {
      if (!o.isMesh) return;
      const si = o.geometry.attributes.skinIndex, v = [];
      for (let i = 0; i < si.count; i++) if (FOOT.test(names[si.getX(i)])) v.push(i);
      if (v.length) out.push([o, v]);
    });
  } else {
    const m = f.rig.mesh, feet = new Set(['footR', 'footL'].map((n) => m.skeleton.bones.indexOf(f.rig.Bn[n]))), si = m.geometry.attributes.skinIndex, v = [];
    for (let i = 0; i < si.count; i++) if (feet.has(si.getX(i))) v.push(i);
    out.push([m, v]);
  }
  return out;
}
/** lowest point (world y) of the posed soles */
function floorOf(f) {
  let min = Infinity;
  f.root.updateMatrixWorld(true);
  for (const [o, v] of f.soles) { if (!o.visible) continue; for (const i of v) { o.getVertexPosition(i, gv); gv.applyMatrix4(o.matrixWorld); if (gv.y < min) min = gv.y; } }
  for (const b of f.joints || []) min = Math.min(min, b.matrixWorld.elements[13]);
  return min;
}
const TURN = 0.12, FACE = 0.55, VIEW = Math.tan(7 * Math.PI / 180) * 13.4;   // duel plate: the two stand turned towards each other (FACE) and turn slowly a little each way (TURN), radians; VIEW = half the visible height, world units
/** duel plate: the figure's points around its place, at full size and not turned (x, y, z triples), taken at `poses` moments of its idle pose (it sways: Garland's cape by a few px), each with the soles put back on the pedestal as frame() does.
 *  fitPair() works on these, so a resize needs no new pose. */
function shape(f, poses = 1) {
  const r = f.root, rot = r.rotation.y, sc = r.scale.x, pts = [], from = [], far = [], idle = f.iso && f.rig.c.motions[f.rig.idle], len = idle ? Math.max(1, idle.end - idle.start) : 120; r.rotation.y = 0; r.scale.setScalar(1);
  if (poses > 1) { poses = Math.max(poses, Math.ceil(len / 3)); f.calm = null; } const step = Math.ceil(poses / 24);   // (the disc's idle motion is measured every 3 frames of its whole loop. Longer loops take every step-th point, a different one each time, so the work stays the same)
  for (let m = 0; m < poses; m++) { if (poses > 1) { f.pose(m * len / poses / 30, 0.1); ground(f); } r.updateMatrixWorld(true); from.push(pts.length); let d = 0;
    f.object.traverse((o) => { if (!o.isMesh || !o.geometry.attributes.position) return; for (let v = o; v && v !== r; v = v.parent) if (!v.visible) return;   // (a hidden weapon set or form does not count)
      for (let k = m % step, n = o.geometry.attributes.position.count; k < n; k += step) { o.getVertexPosition(k, gv); gv.applyMatrix4(o.matrixWorld); const x = gv.x - r.position.x; pts.push(x, gv.y - r.position.y, gv.z); d = Math.max(d, x * x + gv.z * gv.z); } }); far.push(d); }
  r.rotation.y = rot; r.scale.setScalar(sc); r.updateMatrixWorld(true);
  // Feral Chaos throws his wings out for 28 of his 235 frames, far past his corner: the plate shows such a figure only in the longest calm part of its loop (pose() plays it back and forth)
  const lim = [...far].sort((x, y) => x - y)[poses >> 1] * 1.9; let a = 0, b = 0;
  if (f.iso && far.some((d) => d > lim)) { for (let m = 0, s = 0; m <= poses; m++) if (m === poses || far[m] > lim) { if (m - s > b - a) { a = s; b = m; } s = m + 1; }
    if (b - a > 8) { a += 2; b -= 2; f.calm = [Math.round(a * len / poses), Math.round((b - 1) * len / poses)]; return new Float32Array(pts.slice(from[a], from[b] ?? pts.length)); } }
  return new Float32Array(pts);
}
/** how far those points are drawn to the left (lo) and right (hi) of the place x when the figure stands at `yaw` and turns slowly each way (world units in the plane of the pedestals: what is nearer to the camera is drawn larger) */
function span(pts, yaw, x) {
  let lo = 0, hi = 0;
  for (const a of [yaw - TURN, yaw, yaw + TURN]) { const c = Math.cos(a), sn = Math.sin(a);
    for (let k = 0; k < pts.length; k += 3) { const u = (x + pts[k] * c + pts[k + 2] * sn) * 13.4 / (13.4 + pts[k] * sn - pts[k + 2] * c) - x; if (u > hi) hi = u; else if (-u > lo) lo = -u; } }   // (13.4 = the camera's distance)
  return { lo, hi };
}
/** stand the figure on its pedestal. A real model at rest needs nothing: the disc's idle motions already have the floor at 0 (and some fighters hover). Its attacks travel up and down, so there the lowest point goes to the floor, blended in and out over 0.2 s */
export function ground(f, dt = 0) {
  if (!f.rig || !f.root) return;
  f.soles = f.soles || soles(f);
  if (f.iso) { f.held = Math.min(1, Math.max(0, (f.held || 0) + (f.acting ? dt : -dt) * 5)); f.object.position.y = 0; if (!f.held) return; }
  const y = floorOf(f); if (!isFinite(y)) return;
  f.object.position.y -= (y - f.root.position.y) / f.root.scale.y * (f.iso ? f.held : 1);
}
/** idle for a moment, then one of `moves` once, and so on; never the same move twice in a row, and none that `taken(move)` says another figure is on. at(t) -> {move (null = idle), age (s)} */
function showreel(moves, seconds, taken) {
  let move = null, from = null, dur = 0.5 + Math.random() * 2, last = null;
  const at = (t) => {
    if (from == null) from = t;
    if (t - from >= dur) {
      from = t;
      if (move != null || !moves.length) { move = null; dur = 1 + Math.random() * 1.5; }
      else {
        let rest = moves.filter((m) => m !== last && !taken(m)); if (!rest.length) rest = moves;
        move = last = rest[Math.floor(Math.random() * rest.length)]; dur = seconds(move) + 0.25;
      }
    }
    return { move, age: t - from };
  };
  at.playing = () => move;
  return at;
}

export function createPodium(host, { onReady, solo, duel } = {}) {
  const places = duel ? DUEL : solo ? [PLACES[0]] : PLACES;
  const mobile = matchMedia('(pointer: coarse)').matches || innerWidth < 760, still = reducedMotion();
  const canvas = document.createElement('canvas'); canvas.className = 'podium-canvas'; canvas.setAttribute('aria-hidden', 'true'); host.append(canvas);
  const renderer = new THREE.WebGLRenderer({ canvas, antialias: true, alpha: true, powerPreference: 'default' });
  renderer.setPixelRatio(Math.min(devicePixelRatio || 1, mobile ? 2 : 2.5)); renderer.toneMapping = THREE.ACESFilmicToneMapping; renderer.toneMappingExposure = 1.05; renderer.setClearColor(0x000000, 0);
  const scene = new THREE.Scene(), cam = new THREE.PerspectiveCamera(36, 1, 0.1, 60); cam.position.set(0, solo ? 2.7 : 2.6, solo ? 6.7 : 7.1); cam.lookAt(0, solo ? 1.75 : 1.95, 0);
  if (duel) { cam.position.set(0, 1.9, 13.4); cam.lookAt(0, 1.36, 0); }   // a long lens: figures far from the middle are not stretched
  { const pm = new THREE.PMREMGenerator(renderer); scene.environment = pm.fromScene(new RoomEnvironment(), 0.04).texture; scene.environmentIntensity = 0.55; pm.dispose(); }   // reflections for the metal
  scene.add(new THREE.HemisphereLight(0xbcd0ff, 0x10163f, 1.5));
  const key = new THREE.DirectionalLight(0xfff0c8, 2.6); key.position.set(3, 7, 6); scene.add(key);
  const rim = new THREE.DirectionalLight(0x7fd8ff, 1.4); rim.position.set(-6, 4, -5); scene.add(rim);

  // pedestals: hexagonal crystal plinths with a glowing trim ring and a floor disc
  const ped = [], figs = [null, null, null];
  places.forEach((p, i) => {
    const g = new THREE.Group(); g.position.x = p.x;
    const mats = [], mat = (k = 1) => { const m = new THREE.MeshStandardMaterial({ color: p.metal, metalness: 0.85, roughness: 0.3 * k, emissive: p.metal, emissiveIntensity: 0.06 }); m.userData.k = k; mats.push(m); return m; };
    const body = new THREE.Mesh(new THREE.CylinderGeometry(0.95, 1.05, p.h, 6, 1), mat()); body.position.y = p.h / 2; g.add(body);
    const foot = new THREE.Mesh(new THREE.CylinderGeometry(1.2, 1.32, 0.16, 6), mat(1.3)); foot.position.y = 0.08; g.add(foot);
    const collar = new THREE.Mesh(new THREE.CylinderGeometry(1.08, 0.97, 0.12, 6), mat(0.8)); collar.position.y = p.h - 0.06; g.add(collar);
    const band = new THREE.Mesh(new THREE.CylinderGeometry(1.0, 1.0, 0.05, 6), new THREE.MeshBasicMaterial({ color: p.trim })); band.position.y = p.h * 0.62; g.add(band);
    for (let k = 0; k < 6; k++) { const a = k / 6 * Math.PI * 2 + Math.PI / 6, r = new THREE.Mesh(new THREE.BoxGeometry(0.05, p.h - 0.3, 0.05), mat(0.7)); r.position.set(Math.cos(a) * 1.02, p.h / 2, Math.sin(a) * 1.02); g.add(r); }   // corner ribs
    const top = new THREE.Mesh(new THREE.CylinderGeometry(0.98, 0.98, 0.06, 6), new THREE.MeshBasicMaterial({ color: p.trim })); top.position.y = p.h + 0.03; g.add(top);
    const ring = new THREE.Mesh(new THREE.RingGeometry(1.15, 1.28, 6), new THREE.MeshBasicMaterial({ color: p.trim, transparent: true, opacity: 0.8, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide })); ring.rotation.x = -Math.PI / 2; ring.position.y = 0.02; g.add(ring);
    const gem = new THREE.Mesh(new THREE.OctahedronGeometry(0.22), new THREE.MeshBasicMaterial({ color: p.trim })); gem.scale.set(0.7, 1.2, 0.7); gem.position.set(0, p.h * 0.5, 1.02); g.add(gem);
    scene.add(g); ped.push({ g, p, gem, top: p.h + 0.06, metal: p.metal, mats, trims: [band, top, ring, gem].map((o) => o.material) });
  });
  const floor = new THREE.Mesh(new THREE.CircleGeometry(6.5, 48), new THREE.MeshBasicMaterial({ color: 0x1b2a86, transparent: true, opacity: 0.35 })); floor.rotation.x = -Math.PI / 2; scene.add(floor);
  // the large crystal behind the winner + light rays + floating shards + sparks
  const big = new THREE.Mesh(new THREE.OctahedronGeometry(1.5), new THREE.MeshStandardMaterial({ color: 0x7fd8ff, emissive: 0x3a86d8, emissiveIntensity: 0.9, roughness: 0.15, metalness: 0.2, transparent: true, opacity: 0.55 })); big.scale.set(0.8, 1.9, 0.8); big.position.set(0, 3.9, -2.2); scene.add(big);
  big.add(new THREE.LineSegments(new THREE.EdgesGeometry(new THREE.OctahedronGeometry(1.5)), new THREE.LineBasicMaterial({ color: 0xe9f6ff })));
  const rays = new THREE.Group(), rm = new THREE.MeshBasicMaterial({ color: 0xffe6a0, transparent: true, opacity: 0.07, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide });
  const nr = mobile ? 5 : 8; for (let i = 0; i < nr; i++) { const a = i / nr * Math.PI - Math.PI / 2, c = new THREE.Mesh(new THREE.ConeGeometry(1.1, 12, 10, 1, true), rm); c.position.set(Math.sin(a) * 1.2, 5.8, -1.5); c.rotation.z = -a * 0.55; c.userData.a = a; rays.add(c); } scene.add(rays);
  const ns = mobile ? 7 : 14, shards = new THREE.InstancedMesh(new THREE.OctahedronGeometry(0.16), new THREE.MeshStandardMaterial({ color: 0x9ad8ff, emissive: 0x4a9ae8, emissiveIntensity: 0.9, roughness: 0.2 }), ns), sd = [];
  for (let i = 0; i < ns; i++) sd.push({ a: i / ns * 6.283, r: 3.4 + (i % 3) * 0.7, y: 1.2 + (i * 0.37) % 3.2, s: 0.7 + (i % 4) * 0.35 }); scene.add(shards);
  const nsp = mobile ? 40 : 90, sp = new Float32Array(nsp * 3), spd = new Float32Array(nsp);
  for (let i = 0; i < nsp; i++) { sp[i * 3] = (Math.random() - 0.5) * 7; sp[i * 3 + 1] = Math.random() * 4.5; sp[i * 3 + 2] = (Math.random() - 0.5) * 3 - 0.5; spd[i] = 0.2 + Math.random() * 0.4; }
  const sparks = new THREE.Points(new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(sp, 3)), new THREE.PointsMaterial({ color: 0xffe9a0, map: crystalPoint(), size: 0.1, transparent: true, opacity: 0.8, blending: THREE.AdditiveBlending, depthWrite: false })); scene.add(sparks);

  if (duel) { floor.visible = big.visible = rays.visible = shards.visible = sparks.visible = false; ped.forEach((p) => { p.gem.visible = false; p.g.scale.set(0.62, 1, 0.62); }); }   // (text stands between the two)

  // figures --------------------------------------------------------------------------------------------------------------------------
  const m4 = new THREE.Matrix4(), q = new THREE.Quaternion(), e = new THREE.Euler(), v3 = new THREE.Vector3(), one = new THREE.Vector3();
  let risen = [false, false, false], first = [false, false, false], leaving = [], tNow = 0, alive = true, visible = true, raf = 0, last = 0, acc = 0, want = [null, null, null], tokens = [0, 0, 0];
  function clearFig(i, animate) {   // a figure that is replaced sinks behind its pedestal (0.45 s) instead of vanishing; still frames / first fill: at once
    const f = figs[i]; if (!f) return;
    if (animate && !still && f.root) { leaving.push({ f, i, t0: tNow }); figs[i] = null; return; }
    scene.remove(f.root); if (f.rig && f.rig.dispose) f.rig.dispose(); f.root.traverse((o) => { if (o.geometry && f.owns) o.geometry.dispose(); }); figs[i] = null; }
  const now = ['idle', 'idle', 'idle'];   // what each figure plays (host data-move: tests)
  const note = (i, move) => { now[i] = move == null ? 'idle' : move; host.dataset.move = now.slice(0, places.length).join(' '); };
  const taken = (i, char) => (move) => figs.some((o, j) => j !== i && o && o.reel && o.char === char && o.reel.playing() === move);
  // duel plate: both figures get the smaller of their two factors, and neither is shown (or reported to onReady) before both are there: no change of size on screen
  const pairDone = () => !places.some((_, k) => want[k] && !figs[k]);
  // Each stands at the angle nearest to facing its rival at which it fits its corner: a long blade then points at the viewer and not across the plate or out of it.
  // Where no angle is enough the pair is made smaller together, so their sizes stay true to each other. Measured again on every resize (a turned phone).
  const YAWS = [0, -0.2, 0.2, -0.4, 0.4, -0.6, 0.6, 0.8, 1, 1.2];   // away from FACE, in the order they are tried (less = more towards the viewer; FACE + 1 = in profile, looking at the rival)
  const fitPair = () => {
    const all = pairDone(), edge = VIEW * cam.aspect, narrow = host.clientWidth < 740, two = figs.slice(0, 2).map((f, i) => (f && f.pts ? { f, x: places[i].x, left: places[i].x < 0 } : null));
    // out = towards the plate's edge, inn = towards its middle. On a wide plate the score stands in the middle: a figure keeps to its corner on both sides.
    // On a narrow one the score is above, so a blade may point across the middle as far as the rival leaves room (Sephiroth at Cloud).
    const io = (o, yaw) => { const sp = span(o.f.pts, yaw, o.x); return o.left ? { out: sp.lo, inn: sp.hi } : { out: sp.hi, inn: sp.lo }; };
    two.forEach((o) => { if (o) o.at = io(o, o.left ? FACE : -FACE); });
    two.forEach((o, i) => { if (!o) return; const room = (edge - Math.abs(o.x)) * 0.92, other = two[1 - i], mid = narrow ? Math.abs(o.x) * 1.84 - Math.min(other ? other.at.inn : 0, Math.abs(o.x) * 0.92) : room; let best = null;   // (0.92: the idle pose sways a little more than the moments that were measured)
      for (const d of YAWS) { const yaw = (o.left ? 1 : -1) * (FACE + d), r = io(o, yaw), need = Math.max(r.out / room, r.inn / mid); if (!best || need < best.need) best = { yaw, need, r }; if (need <= 1) break; }
      o.f.yaw = best.yaw; o.r = best.r; o.need = Math.max(best.r.out / room, o.f.top / ((1.36 + VIEW - ped[i].top) * 0.92), narrow ? 0 : best.r.inn / room); });
    const on = two.filter(Boolean), fit = Math.min(1, ...on.map((o) => 1 / o.need), narrow && on.length ? Math.abs(on[0].x) * 1.84 / on.reduce((n, o) => n + o.r.inn, 0) : 1);
    host.dataset.fit = fit.toFixed(2);
    figs.forEach((f) => { if (!f || !f.root) return; f.fit = fit; if (f.rise < 0) f.root.scale.setScalar(fit); if (f.yaw != null) f.root.rotation.y = f.yaw; f.root.visible = all && !f.crystal; });   // (no stand-in crystal either: the plate keeps its initials there)
  };
  async function setFig(i, pl) {   // i = podium index (0 gold, 1 silver, 2 bronze); pl = player json (top_costume {char, costume}) or null
    const tc = pl && pl.top_costume, sig = tc ? pl.id + ':' + tc.char + ':' + tc.costume + ':' + (isoState.ready ? 'iso' : 'si') : '';
    if ((want[i] || '') === sig) return; want[i] = sig; const tok = ++tokens[i]; clearFig(i, !!first[i]); first[i] = true; if (!tc) { draw(); return; }
    let f = null;
    try {
      if (isoState.ready && rigAvailable(tc.char, tc.costume)) {
        const rig = await createIsoRig(tc.char, tc.costume), reel = still || duel ? null : showreel(rig.attackMotions(), (mi) => rig.c.motions[mi].end / 30, taken(i, tc.char));
        const bl = blender(() => rig.view.bones), ex = i === 0 && !solo && !duel;   // first place stands in its EX Mode form (the EX weapon set)
        f = { rig, object: rig.object, height: rig.height, iso: true, pose(t) { const r = reel && reel(t); f.acting = !!(r && r.move != null); bl.before(r && r.move != null ? r.move : 'idle', t); if (r && r.move != null) rig.playMotion(r.move, Math.floor(r.age * 30), ex); else { const c = f.calm, n = Math.floor(t * 30); rig.pose({ script: 1, motion: -1, mt: c ? c[0] + Math.abs((n + c[1] - c[0]) % (2 * (c[1] - c[0])) - (c[1] - c[0])) : n, air: false, exMode: ex }); } bl.after(t); note(i, r && r.move); } };
        f.reel = reel; f.char = tc.char;
      }
      else {
        const si = await createStandIn(tc.char, tc.costume), names = still || duel ? [] : si.playNames().filter((n) => n.startsWith('brv:') || (n.startsWith('hp:') && n !== 'hp:fists')), reel = still || duel ? null : showreel(names, (m) => { si.play(m); return si.actLength() + 0.2; }, taken(i, tc.char));   // every move of the figure's set (play() starts it; the figure fades into it itself)
        f = { rig: si, object: si.object, height: ISO_BODY_H[tc.char] || 1.8 * si.scale, pose(t, dt) { const r = reel && reel(t), on = r && r.move != null; if (!on && si.forced) { si.forced = null; } si.update({ x: 0, y: 0, z: 0, script: 1, mt: 0, ko: false }, dt); note(i, on ? r.move : null); } }; f.reel = reel; f.char = tc.char; }
    } catch (err) { f = null; }
    if (tok !== tokens[i] || !alive) { if (f && f.rig && f.rig.dispose) f.rig.dispose(); return; }
    const root = new THREE.Group();
    if (f) { f.object.scale.multiplyScalar(dispH(f.height) / f.height); root.add(f.object); }
    else { const c = new THREE.Mesh(new THREE.OctahedronGeometry(0.55), new THREE.MeshStandardMaterial({ color: ped[i].metal, emissive: ped[i].metal, emissiveIntensity: 0.6, roughness: 0.2 })); c.scale.set(0.8, 1.5, 0.8); c.position.y = 1; root.add(c); f = { crystal: c, pose() {} }; f.owns = true; }
    root.position.set(places[i].x, ped[i].top, 0); root.rotation.y = duel ? (i ? -0.55 : 0.55) : i === 1 ? 0.25 : i === 2 ? -0.25 : 0; scene.add(root); f.root = root; f.rise = (!still && f.fresh !== false && risen[i]) ? tNow : -1; risen[i] = true; figs[i] = f; if (f.pose) f.pose(0, 0.016); if (duel) { if (f.object) { f.pts = shape(f, 12); f.pose(0, 0.016); f.top = 0.1; for (let k = 1; k < f.pts.length; k += 3) if (f.pts[k] > f.top) f.top = f.pts[k]; } fitPair(); } ground(f); draw();
  }

  function resize() { const w = Math.max(10, host.clientWidth), h = Math.max(10, host.clientHeight); renderer.setSize(w, h, false); cam.aspect = w / h; cam.fov = duel ? 14 : w / h < 1.1 ? 50 : w / h < 1.6 ? 42 : 36;
    if (duel) places.forEach((p, i) => { p.x = (i ? 1 : -1) * VIEW * cam.aspect * (w < 740 ? 0.5 : cam.aspect > 2.2 ? 0.76 : 0.66); ped[i].g.position.x = p.x; if (figs[i] && figs[i].root) figs[i].root.position.x = p.x; });   // (a narrow plate has the score above the figures: each stands in the middle of its half)
    cam.updateProjectionMatrix(); if (duel) fitPair(); draw(); }
  function frame(t, dt) {
    tNow = t;
    if (!still) {
      rays.rotation.y = Math.sin(t * 0.12) * 0.25; rays.children.forEach((c, i) => { c.rotation.x = Math.sin(t * 0.3 + i) * 0.04; });
      big.rotation.y = t * 0.35; big.position.y = 3.9 + Math.sin(t * 0.8) * 0.12;
      for (let i = 0; i < ns; i++) { const s = sd[i], a = s.a + t * 0.2 * s.s; v3.set(Math.cos(a) * s.r, s.y + Math.sin(t + i) * 0.25, Math.sin(a) * s.r - 1.2); e.set(t * s.s, t * 0.6 * s.s, 0); q.setFromEuler(e); m4.compose(v3, q, one.set(1, 1, 1)); shards.setMatrixAt(i, m4); } shards.instanceMatrix.needsUpdate = true;
      for (let i = 0; i < nsp; i++) { sp[i * 3 + 1] += spd[i] * dt; if (sp[i * 3 + 1] > 4.6) sp[i * 3 + 1] = 0; } sparks.geometry.attributes.position.needsUpdate = true;
      ped.forEach((p, i) => { p.gem.rotation.y = t * 1.2; p.gem.position.y = p.p.h * 0.5 + Math.sin(t * 1.5 + i) * 0.03; });
    } else {   // a still frame: a pleasing fixed arrangement
      for (let i = 0; i < ns; i++) { const s = sd[i], a = s.a; v3.set(Math.cos(a) * s.r, s.y, Math.sin(a) * s.r - 1.2); e.set(0.4 * s.s, 0.7 * s.s, 0); q.setFromEuler(e); m4.compose(v3, q, one.set(1, 1, 1)); shards.setMatrixAt(i, m4); } shards.instanceMatrix.needsUpdate = true;
    }
    const ease = (k) => 1 - Math.pow(1 - Math.min(1, Math.max(0, k)), 3);
    figs.forEach((f, i) => { if (f && f.root) { const k = f.rise >= 0 ? (t - f.rise) / 0.9 : 1; if (k < 1) { f.root.position.y = ped[i].top - (1 - ease(k)) * (FIG_H + 0.4); f.root.scale.setScalar((0.85 + 0.15 * ease(k)) * (f.fit || 1)); } else if (f.rise >= 0) { f.rise = -1; f.root.position.y = ped[i].top; f.root.scale.setScalar(f.fit || 1); } } });
    leaving = leaving.filter((l) => { const k = (t - l.t0) / 0.45; if (k >= 1) { scene.remove(l.f.root); if (l.f.rig && l.f.rig.dispose) l.f.rig.dispose(); return false; } l.f.root.position.y = ped[l.i].top - ease(k) * (FIG_H + 0.4); return true; });
    figs.forEach((f, i) => { if (f && f.pose) { f.pose(t, dt); ground(f, dt); } if (f && f.crystal && !still) f.crystal.rotation.y = t; if (duel && f && !still) f.root.rotation.y = (f.yaw ?? (i ? -FACE : FACE)) + Math.sin(t * 0.8 + i * 2) * TURN; });   // (duel plate: no attacks, the two only stand and turn a little towards each other, so they stay on their pedestals)
    host.dataset.floor = figs.slice(0, places.length).map((f, i) => (f && f.soles && f.rise < 0 ? (floorOf(f) - ped[i].top).toFixed(2) : '-')).join(' ');   // soles above the pedestal (tests)
    renderer.render(scene, cam);
    if (!duel || pairDone()) figs.forEach((f, i) => { if (f && !f.told) { f.told = true; if (onReady) onReady(i, !!f.iso, !f.crystal); } });   // told only now: the figure is on screen (real = not the crystal that stands in for a figure that failed)
  }
  function draw() { if (alive && still) frame(tNow, 0.016); }
  function loop(ts) {
    raf = 0; if (!alive || still) return;
    if (visible && !document.hidden) { const dt = (ts - last) / 1000; last = ts; acc += dt; if (!mobile || acc >= 1 / 30) { frame(ts / 1000, Math.min(0.1, acc)); acc = 0; } }
    else last = ts;
    raf = requestAnimationFrame(loop);
  }
  const io = typeof IntersectionObserver === 'function' ? new IntersectionObserver((en) => { visible = en[0].isIntersecting; }) : null; if (io) io.observe(host);
  const ro = new ResizeObserver(resize); ro.observe(host); resize();
  if (!still) raf = requestAnimationFrame(loop); else draw();
  canvas.addEventListener('webglcontextlost', (ev) => { ev.preventDefault(); alive = false; });
  const api = {
    still, canvas, get frames() { return tNow; },
    /** players: the ranked top three in order (index 0 = first place) */
    set(players) {
      // the rivalry plate and a player's own page: the pedestal takes the colour of the player's rank (the podium of three is in rank order already)
      if (duel || solo) ped.forEach((d, i) => { const c = rankMetal(players[i] && players[i].rank); d.metal = c.metal; d.mats.forEach((m) => { m.color.set(c.metal); m.emissive.set(c.metal); m.metalness = c.matte ? 0.05 : 0.85; m.roughness = c.matte ? 0.95 : 0.3 * m.userData.k; }); d.trims.forEach((m) => m.color.set(c.trim)); host.dataset['ped' + i] = c.metal.toString(16); });
      return Promise.all(places.map((_, i) => setFig(i, players[i] || null))); },
    /** duel plate (tests): each figure's drawn box inside the stage over its slow turn, CSS px (l, r, t), with its size factor and angle; fresh = from the pose of this moment */
    reach(fresh) { const px = host.clientHeight / (2 * VIEW), W = host.clientWidth; return figs.slice(0, places.length).map((f, i) => { if (!f || !f.pts) return null;
      const pts = fresh ? shape(f) : f.pts, sp = span(pts, f.yaw, places[i].x), cx = W / 2 + places[i].x * px; let top = 0; for (let k = 1; k < pts.length; k += 3) if (pts[k] > top) top = pts[k];
      return { l: cx - sp.lo * f.fit * px, r: cx + sp.hi * f.fit * px, t: host.clientHeight / 2 - (ped[i].top + top * f.fit - 1.36) * px, fit: f.fit, yaw: f.yaw, w: W, h: host.clientHeight }; }); },
    /** the viewer's ISO became ready / went away: rebuild the figures with real models */
    refresh(players) { want = [null, null, null]; api.set(players); },
    dispose() { alive = false; if (raf) cancelAnimationFrame(raf); if (io) io.disconnect(); ro.disconnect(); for (let i = 0; i < 3; i++) clearFig(i); leaving.forEach((l) => scene.remove(l.f.root)); renderer.dispose(); canvas.remove(); },
  };
  return api;
}
