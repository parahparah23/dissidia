// The Players page podium (lazy chunk: three.js is only fetched when the page has a top three and WebGL works). The
// winners stand on top: the real model of each player's most-played character in the costume they use most when the
// viewer's own ISO is loaded, else the original per-character stand-in figure in that costume's alternate palette (and
// a crystal when even that cannot load).
import * as THREE from 'three';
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
/** the vertices that tell where a figure stands: real model = its body (weapons left out: a blade resting below the soles must not lift the fighter), stand-in = the vertices of its feet */
function soles(f) {
  const out = [];
  if (f.iso) {
    const skip = new Set(f.rig.rest.parts.map((p) => f.rig.view.partMeshes[p.pi] && f.rig.view.partMeshes[p.pi].mesh));
    f.object.traverse((o) => {
      if (!o.isMesh || skip.has(o)) return;
      const ix = o.geometry.index, n = ix ? ix.count : o.geometry.attributes.position.count, step = Math.max(1, Math.floor(n / 500));
      const v = []; for (let k = 0; k < n; k += step) v.push(ix ? ix.getX(k) : k);
      out.push([o, v]);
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
  return min;
}
/** keep a figure's feet on its pedestal in whatever pose it is in (the animations move the body, so bounds taken once would leave it floating) */
function ground(f) {
  if (!f.rig || !f.root) return;
  f.soles = f.soles || soles(f);
  const y = floorOf(f); if (!isFinite(y)) return;
  f.object.position.y -= (y - f.root.position.y) / f.root.scale.y;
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

export function createPodium(host, { onReady, solo } = {}) {
  const places = solo ? [PLACES[0]] : PLACES;
  const mobile = matchMedia('(pointer: coarse)').matches || innerWidth < 760, still = reducedMotion();
  const canvas = document.createElement('canvas'); canvas.className = 'podium-canvas'; canvas.setAttribute('aria-hidden', 'true'); host.append(canvas);
  const renderer = new THREE.WebGLRenderer({ canvas, antialias: true, alpha: true, powerPreference: 'default' });
  renderer.setPixelRatio(Math.min(devicePixelRatio || 1, mobile ? 2 : 2.5)); renderer.toneMapping = THREE.ACESFilmicToneMapping; renderer.toneMappingExposure = 1.05; renderer.setClearColor(0x000000, 0);
  const scene = new THREE.Scene(), cam = new THREE.PerspectiveCamera(36, 1, 0.1, 60); cam.position.set(0, solo ? 2.7 : 2.6, solo ? 6.7 : 7.1); cam.lookAt(0, solo ? 1.75 : 1.95, 0);
  { const pm = new THREE.PMREMGenerator(renderer); scene.environment = pm.fromScene(new RoomEnvironment(), 0.04).texture; scene.environmentIntensity = 0.55; pm.dispose(); }   // reflections for the metal
  scene.add(new THREE.HemisphereLight(0xbcd0ff, 0x10163f, 1.5));
  const key = new THREE.DirectionalLight(0xfff0c8, 2.6); key.position.set(3, 7, 6); scene.add(key);
  const rim = new THREE.DirectionalLight(0x7fd8ff, 1.4); rim.position.set(-6, 4, -5); scene.add(rim);

  // pedestals: hexagonal crystal plinths with a glowing trim ring and a floor disc
  const ped = [], figs = [null, null, null];
  places.forEach((p, i) => {
    const g = new THREE.Group(); g.position.x = p.x;
    const mat = (k = 1) => new THREE.MeshStandardMaterial({ color: p.metal, metalness: 0.85, roughness: 0.3 * k, emissive: p.metal, emissiveIntensity: 0.06 });
    const body = new THREE.Mesh(new THREE.CylinderGeometry(0.95, 1.05, p.h, 6, 1), mat()); body.position.y = p.h / 2; g.add(body);
    const foot = new THREE.Mesh(new THREE.CylinderGeometry(1.2, 1.32, 0.16, 6), mat(1.3)); foot.position.y = 0.08; g.add(foot);
    const collar = new THREE.Mesh(new THREE.CylinderGeometry(1.08, 0.97, 0.12, 6), mat(0.8)); collar.position.y = p.h - 0.06; g.add(collar);
    const band = new THREE.Mesh(new THREE.CylinderGeometry(1.0, 1.0, 0.05, 6), new THREE.MeshBasicMaterial({ color: p.trim })); band.position.y = p.h * 0.62; g.add(band);
    for (let k = 0; k < 6; k++) { const a = k / 6 * Math.PI * 2 + Math.PI / 6, r = new THREE.Mesh(new THREE.BoxGeometry(0.05, p.h - 0.3, 0.05), mat(0.7)); r.position.set(Math.cos(a) * 1.02, p.h / 2, Math.sin(a) * 1.02); g.add(r); }   // corner ribs
    const top = new THREE.Mesh(new THREE.CylinderGeometry(0.98, 0.98, 0.06, 6), new THREE.MeshBasicMaterial({ color: p.trim })); top.position.y = p.h + 0.03; g.add(top);
    const ring = new THREE.Mesh(new THREE.RingGeometry(1.15, 1.28, 6), new THREE.MeshBasicMaterial({ color: p.trim, transparent: true, opacity: 0.8, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide })); ring.rotation.x = -Math.PI / 2; ring.position.y = 0.02; g.add(ring);
    const gem = new THREE.Mesh(new THREE.OctahedronGeometry(0.22), new THREE.MeshBasicMaterial({ color: p.trim })); gem.scale.set(0.7, 1.2, 0.7); gem.position.set(0, p.h * 0.5, 1.02); g.add(gem);
    scene.add(g); ped.push({ g, p, gem, top: p.h + 0.06 });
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
  const sparks = new THREE.Points(new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(sp, 3)), new THREE.PointsMaterial({ color: 0xffe9a0, size: 0.06, transparent: true, opacity: 0.8, blending: THREE.AdditiveBlending, depthWrite: false })); scene.add(sparks);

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
  async function setFig(i, pl) {   // i = podium index (0 gold, 1 silver, 2 bronze); pl = player json (top_costume {char, costume}) or null
    const tc = pl && pl.top_costume, sig = tc ? pl.id + ':' + tc.char + ':' + tc.costume + ':' + (isoState.ready ? 'iso' : 'si') : '';
    if ((want[i] || '') === sig) return; want[i] = sig; const tok = ++tokens[i]; clearFig(i, !!first[i]); first[i] = true; if (!tc) { draw(); return; }
    let f = null;
    try {
      if (isoState.ready && rigAvailable(tc.char, tc.costume)) {
        const rig = await createIsoRig(tc.char, tc.costume), reel = still ? null : showreel(rig.attackMotions(), (mi) => (rig.c.motions[mi].end - rig.c.motions[mi].start) / 30, taken(i, tc.char));
        const bl = blender(() => rig.view.bones), ex = i === 0 && !solo;   // first place stands in its EX Mode form (the EX weapon set)
        f = { rig, object: rig.object, height: rig.height, iso: true, pose(t) { const r = reel && reel(t); bl.before(r && r.move != null ? r.move : 'idle', t); if (r && r.move != null) rig.playMotion(r.move, Math.floor(r.age * 30), ex); else rig.pose({ script: 1, motion: -1, mt: Math.floor(t * 30), air: false, exMode: ex }); bl.after(t); note(i, r && r.move); } };
        f.reel = reel; f.char = tc.char;
      }
      else {
        const si = await createStandIn(tc.char, tc.costume), names = still ? [] : si.playNames().filter((n) => n.startsWith('brv:') || (n.startsWith('hp:') && n !== 'hp:fists')), reel = still ? null : showreel(names, (m) => { si.play(m); return si.actLength() + 0.2; }, taken(i, tc.char));   // every move of the figure's set (play() starts it; the figure fades into it itself)
        f = { rig: si, object: si.object, height: ISO_BODY_H[tc.char] || 1.8 * si.scale, pose(t, dt) { const r = reel && reel(t), on = r && r.move != null; if (!on && si.forced) { si.forced = null; } si.update({ x: 0, y: 0, z: 0, script: 1, mt: 0, ko: false }, dt); note(i, on ? r.move : null); } }; f.reel = reel; f.char = tc.char; }
    } catch (err) { f = null; }
    if (tok !== tokens[i] || !alive) { if (f && f.rig && f.rig.dispose) f.rig.dispose(); return; }
    const root = new THREE.Group();
    if (f) { f.object.scale.multiplyScalar(dispH(f.height) / f.height); root.add(f.object); }
    else { const c = new THREE.Mesh(new THREE.OctahedronGeometry(0.55), new THREE.MeshStandardMaterial({ color: PLACES[i].metal, emissive: PLACES[i].metal, emissiveIntensity: 0.6, roughness: 0.2 })); c.scale.set(0.8, 1.5, 0.8); c.position.y = 1; root.add(c); f = { crystal: c, pose() {} }; f.owns = true; }
    root.position.set(places[i].x, ped[i].top, 0); root.rotation.y = i === 1 ? 0.25 : i === 2 ? -0.25 : 0; scene.add(root); f.root = root; f.rise = (!still && f.fresh !== false && risen[i]) ? tNow : -1; risen[i] = true; figs[i] = f; if (f.pose) f.pose(0, 0.016); ground(f); draw(); if (onReady) onReady(i, !!f.iso);
  }

  function resize() { const w = Math.max(10, host.clientWidth), h = Math.max(10, host.clientHeight); renderer.setSize(w, h, false); cam.aspect = w / h; cam.fov = w / h < 1.1 ? 50 : w / h < 1.6 ? 42 : 36; cam.updateProjectionMatrix(); draw(); }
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
    figs.forEach((f, i) => { if (f && f.root) { const k = f.rise >= 0 ? (t - f.rise) / 0.9 : 1; if (k < 1) { f.root.position.y = ped[i].top - (1 - ease(k)) * (FIG_H + 0.4); f.root.scale.setScalar(0.85 + 0.15 * ease(k)); } else if (f.rise >= 0) { f.rise = -1; f.root.position.y = ped[i].top; f.root.scale.setScalar(1); } } });
    leaving = leaving.filter((l) => { const k = (t - l.t0) / 0.45; if (k >= 1) { scene.remove(l.f.root); if (l.f.rig && l.f.rig.dispose) l.f.rig.dispose(); return false; } l.f.root.position.y = ped[l.i].top - ease(k) * (FIG_H + 0.4); return true; });
    figs.forEach((f) => { if (f && f.pose) { f.pose(t, dt); ground(f); } if (f && f.crystal && !still) f.crystal.rotation.y = t; });
    host.dataset.floor = figs.slice(0, places.length).map((f, i) => (f && f.soles && f.rise < 0 ? (floorOf(f) - ped[i].top).toFixed(2) : '-')).join(' ');   // soles above the pedestal (tests)
    renderer.render(scene, cam);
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
    set(players) { for (let i = 0; i < places.length; i++) setFig(i, players[i] || null); },
    /** the viewer's ISO became ready / went away: rebuild the figures with real models */
    refresh(players) { want = [null, null, null]; api.set(players); },
    dispose() { alive = false; if (raf) cancelAnimationFrame(raf); if (io) io.disconnect(); ro.disconnect(); for (let i = 0; i < 3; i++) clearFig(i); leaving.forEach((l) => scene.remove(l.f.root)); renderer.dispose(); canvas.remove(); },
  };
  return api;
}
