// three.js viewer. Loaded lazily (code-split): stand-in figures by default, real rigs from the viewer's own ISO when one is loaded.
import * as THREE from 'three';
import { playerBits } from '../art.js';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { h } from '../ui/dom.js';
import { fighterColor, charName } from '../protocol.js';
import { buildArena, ARENA_M } from './arena.js';
import { createStandIn, preloadBodies } from './standins.js';
import { charsOf } from '../chartrack.js';
import { createIsoRig, rigAvailable } from '../iso/rigs.js';
import { isoState, onDisc } from '../iso/state.js';
import { fxLevel, settings, onSettings } from '../settings.js';
import { stageModelAvailable } from '../iso/stageavail.js';
import { buildRealStage } from './realstage.js';
import { gameDt } from '../gdt.js';
import { FacingTracker } from '../facing.js';
import { EntityLayer } from './entities.js';
import { DiscFxLayer } from './discfx.js';
import { knobs } from '../quality.js';
import { loadBlockout, floorProbe, segmentSlabs, buildPlatforms, updatePlatforms } from './blockout.js';
import { MoveFxPlayer, charElement, recipeForHp } from '../fx/movefx.js';
import { MoveFx3D } from './movefx3d.js';
import { cineShot } from '../fx/cine.js';
import { burstShot, ownShots, loadPromptCam, promptShot, fitFov, pairShot, GAME_ASPECT } from './burstcam.js';
import { loadBurstStage, stageFile } from './burststage.js';
import { Glass, glassVariant } from './glass.js';
import { MT_TO_ANIM } from '../protocol.js';

const CM = 1;   // positions are metres
const AURA_VS = `varying vec2 vUv; void main(){ vUv = uv; gl_Position = projectionMatrix * modelViewMatrix * vec4(position,1.0); }`;
const AURA_FS = `varying vec2 vUv; uniform float t; uniform vec3 col;
 float h(vec2 p){ return fract(sin(dot(p, vec2(12.9898,78.233))) * 43758.5453); }
 float n(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.-2.*f); return mix(mix(h(i),h(i+vec2(1,0)),f.x), mix(h(i+vec2(0,1)),h(i+vec2(1,1)),f.x), f.y); }
 void main(){ float fall = pow(1.0 - vUv.y, 1.4); float flame = n(vec2(vUv.x*10.0, vUv.y*4.0 - t*2.2)); float a = fall * smoothstep(0.15, 0.85, flame + 0.35) * (0.35 + 0.65*(1.0-vUv.y)); gl_FragColor = vec4(col * (0.8 + flame), a); }`;

/** the name tag over a fighter: the player (with their icon), or the character for a CPU */
const tagKids = (f) => (f.human && f.player ? playerBits(f) : [charName(f.charId)]);

export async function create3D(stage, match, { camera = 'follow', session } = {}) {
  const v = new Viewer3D(stage, match, camera, session); v.bo = await loadBlockout(match.stage); await v.init(); return v;
}

/** a dark, slightly blue gradient behind a burst when the game's backdrop is not there */
function darkBackdrop() {
  const c = document.createElement('canvas'); c.width = 4; c.height = 256; const x = c.getContext('2d'), g = x.createLinearGradient(0, 0, 0, 256); g.addColorStop(0, '#04050f'); g.addColorStop(.55, '#1a2048'); g.addColorStop(1, '#05060f'); x.fillStyle = g; x.fillRect(0, 0, 4, 256);
  const t = new THREE.CanvasTexture(c); t.colorSpace = THREE.SRGBColorSpace; return t;
}
class Viewer3D {
  constructor(stage, match, camera, session) {
    this.facing = new FacingTracker(); this.kind = '3d'; this.stage = stage; this.match = match; this.mode = camera; this.focus = 0; this.session = session;
    this.canvas = h('canvas', { class: 'view', 'aria-label': '3D view of the battle', role: 'img', tabindex: '0' });
    stage.prepend(this.canvas);
    const mobile = matchMedia('(pointer: coarse)').matches;
    this.renderer = new THREE.WebGLRenderer({ canvas: this.canvas, antialias: !mobile, stencil: true, powerPreference: 'high-performance' });
    this.renderer.setPixelRatio(Math.min(devicePixelRatio || 1, knobs().dpr));
    this.renderer.info.autoReset = false; this.renderer.outputColorSpace = THREE.SRGBColorSpace; this.renderer.toneMapping = THREE.ACESFilmicToneMapping; this.renderer.toneMappingExposure = 1.1;
    this.scene = new THREE.Scene(); this.cam = new THREE.PerspectiveCamera(42, 16 / 9, 0.1, 400); this.cam.position.set(0, 9, 16);
    this.arena = buildArena(this.scene, match.stage, { quality: mobile ? .5 : 1 });
    this.controls = new OrbitControls(this.cam, this.canvas); this.controls.enableDamping = true; this.controls.maxPolarAngle = Math.PI * 0.49; this.controls.minDistance = 3; this.controls.maxDistance = 70; this.controls.enabled = false;
    this.tags = h('div', { class: 'tags', 'aria-hidden': 'true' }); stage.append(this.tags);
    this.arenaR = ARENA_M; this.az = Math.PI * 0.5; this.look = new THREE.Vector3(); this.cpos = new THREE.Vector3(0, 9, 16); this.shake = 0; this.t = 0; this._stageTok = 0;
    this.fighters = match.fighters.map((f, i) => this.makeFighter(f, i));
    this.sparks = this.makeSparks(); this.shards = this.makeShards(); this.lockRing = this.makeLockRing(); this.entLayer = new EntityLayer(this.scene); if (session) this.discfx = new DiscFxLayer(this.scene, this.renderer, session);
    this.tmp = new THREE.Vector3(); this.mfx = new MoveFxPlayer(match); this.mfx3 = new MoveFx3D(this.scene); this._koK = 0; this._ckk = 0; this._ko = null; this._ls = null; this._bshot = null; this._bK = 0; this._bCut = null; this._own = this._dark = this._field = null; this._foeAlpha = 1; this._shot = null; this._bstages = new Map(); this._pcams = new Map(); this.baseFov = 42;
    this._ro = new ResizeObserver(() => this.resize()); this._ro.observe(stage); this.resize();
    this._isoKey = isoState.ready ? isoState.name : 'err:' + isoState.error;
    this.unIso = isoState.on(() => { const k = isoState.ready ? isoState.name : 'err:' + isoState.error; if (k === this._isoKey) return; this._isoKey = k; if (isoState.ready) this.upgradeAll(); this.ensureStage(); });   // (only when the disc changes: keepCopy's progress ticks emit hundreds of times)
    this.unDisc = onDisc(() => this._bstages.forEach((p, k) => { if (p.got === null) this._bstages.delete(k); }));   // a backdrop a saved copy lacked: try again with the disc
    this._detail = settings().stageDetail; this.unSet = onSettings((st) => { if (st.stageDetail !== this._detail) { this._detail = st.stageDetail; this._loadingStage = false; this.ensureStage(true); } });   // a change reloads the stage in the new mode at once
    this.canvas.addEventListener('webglcontextlost', (e) => { e.preventDefault(); this.lost = true; });
  }
  /** fighters added to the match since the viewer was built (a reserve called into a live match) */
  grow() {
    for (let i = this.fighters.length; i < this.match.fighters.length; i++) {
      const fi = this.makeFighter(this.match.fighters[i], i); this.fighters.push(fi);
      preloadBodies([fi.f.charId]).then(() => this.disposed || this.loadFighter(fi)).then(() => this.disposed || this.preloadReserves(fi)).catch((e) => console.warn('fighter load failed:', e));
    }
  }
  async init() {
    await preloadBodies(this.match.fighters.map((f) => f.charId));
    await Promise.all(this.fighters.map((fi) => this.loadFighter(fi)));
    this.fighters.forEach((fi) => this.preloadReserves(fi));   // the characters that tag into a slot later: ready before the swap, so it is instant
    if (this.bo) this.applyBlockout();
    this.setCamera(this.mode, this.focus);
    this.ensureStage();
  }
  /** The real stage (viewer's own ISO): loads in the background with a progress bar; the blockout slabs stay as the ground (hidden), the generated arena goes away. */
  async ensureStage(force) {
    const id = this.match.stage;
    this.stage.dataset.detail = this._detail;
    if (this._detail === 'simple') {   // Stage detail "Simple": the generated stage (blockout slabs + arena), the disc's stage is neither loaded nor drawn; switches at once, in either direction
      this._stageTok++; this._loadingStage = false; clearTimeout(this._stTimer); this.stage.querySelector('.stage-load')?.remove(); this.removeStage(); this.setStageStatus(null);
      this.stage.dataset.realstage = 'simple'; delete this.stage.dataset.stagecalls; return;
    }
    if (!isoState.ready) { if (!this.real) { this.stage.dataset.realstage = 'off'; if (isoState.error) this.setStageStatus('error', 'Error: ' + isoState.error.slice(0, 120)); else this.setStageStatus(null); } return; }   // no disc: nothing to say, the generated arena is the look
    if (!stageModelAvailable(id)) { if (!this.real) { this.stage.dataset.realstage = 'nodisc'; this.setStageStatus('warn', 'Stage not on disc'); } return; }
    if (!this.bo) { if (!this.real) { this.stage.dataset.realstage = 'failed'; this.setStageStatus('warn', 'Stage not on disc: no floor data for stage ' + id); } return; }
    if ((this.real || this._loadingStage) && !force) return;
    this._loadingStage = true;
    const my = ++this._stageTok; this._stageTok = my;
    const bar = this.progressBar(); this.stage.dataset.realstage = 'loading'; this.stage.dataset.detail = this._detail; this.setStageStatus('busy', 'Loading stage… (' + (this._detail === 'lite' ? 'reduced' : 'full') + ')');
    try {
      const rs = await buildRealStage(id, { detail: this._detail, baseY: this.bo.baseY, centre: this.bo.centre, radius: this.bo.radius, onProgress: (p) => bar.set(p) });
      if (my !== this._stageTok || this.disposed) { rs.dispose(); return; }
      this.removeStage(); this.real = rs; this.scene.add(rs.main); this.skyScene = new THREE.Scene(); if (rs.hasSky) this.skyScene.add(rs.sky);
      this.arena.group.visible = false; this.savedFog = this.savedFog || this.scene.fog; this.scene.fog = null;
      this.skyScene.background = rs.skyColor ? rs.skyColor.clone().multiplyScalar(0.9) : new THREE.Color(0x0a0c14); this.savedBg = this.savedBg || this.scene.background; this.scene.background = null;
      if (this.platforms) this.platforms.visible = false;
      this.cam.far = 2000; this.cam.near = 0.2; this.cam.updateProjectionMatrix();
      this.stage.dataset.realstage = 'on'; this.stage.dataset.stagecalls = String(rs.calls); this.setStageStatus('info', 'Stage from your disc: ' + (this._detail === 'lite' ? 'reduced' : 'full') + ' detail'); clearTimeout(this._stTimer); this._stTimer = setTimeout(() => { const el = this.stage.querySelector('.stage-status[data-kind=info]'); if (el) el.remove(); }, 2600);
    } catch (e) {
      console.warn('real stage failed', e);
      if (my === this._stageTok) { this.stage.dataset.realstage = 'failed'; this.stage.dataset.stageerror = String(e && e.message || e); this.setStageStatus('error', 'Error: ' + String(e && e.message || e).slice(0, 120)); }
    } finally { bar.done(); if (my === this._stageTok) this._loadingStage = false; }
  }
  /** visible status of the real stage load: kind busy | warn | error, null removes it */
  setStageStatus(kind, text) {
    let el = this.stage.querySelector('.stage-status');
    if (!kind) { if (el) el.remove(); return; }
    if (!el) { el = h('div', { class: 'stage-status', role: 'status' }); this.stage.append(el); }
    el.dataset.kind = kind; el.textContent = text;
  }
  removeStage() {
    if (!this.real) return; this.scene.remove(this.real.main); this.skyScene = null; this.real.dispose(); this.real = null; if (this.savedBg) this.scene.background = this.savedBg; if (this.savedFog) this.scene.fog = this.savedFog;
    this.arena.group.visible = true; if (this.platforms) this.platforms.visible = true; this.cam.far = 400; this.cam.near = 0.1; this.cam.updateProjectionMatrix();
  }
  progressBar() {
    this.stage.querySelector('.stage-load')?.remove();
    const fill = h('i'), el = h('div', { class: 'stage-load', role: 'progressbar', 'aria-label': 'Loading the stage from your disc', 'aria-valuemin': '0', 'aria-valuemax': '100' }, h('span', null, 'Loading stage from your disc'), h('b', null, fill));
    this.stage.append(el);
    return { set: (p) => { fill.style.width = (p * 100).toFixed(0) + '%'; el.setAttribute('aria-valuenow', (p * 100).toFixed(0)); }, done: () => { el.classList.add('done'); setTimeout(() => el.remove(), 400); } };
  }
  applyBlockout() {
    const b = this.bo; this.arena.hideFloor(); this.platforms = buildPlatforms(b, this.arena.pal); this.scene.add(this.platforms);
    this.arenaR = Math.max(12, b.radius * 1.15); this.arena.setRadius(this.arenaR); this.arena.group.position.set(b.centre[0], 0, b.centre[1]);
    this.cpos.set(b.centre[0], 9, b.centre[1] + 20); this.look.set(b.centre[0], 0, b.centre[1]);
  }
  makeFighter(f, i) {
    const group = new THREE.Group(), tc = new THREE.Color(fighterColor(this.match, f));
    const ring = new THREE.Mesh(new THREE.RingGeometry(0.75, 0.95, 40), new THREE.MeshBasicMaterial({ color: tc, transparent: true, opacity: .9, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide, fog: false }));
    ring.rotation.x = -Math.PI / 2; ring.position.y = 0.04; group.add(ring);
    const disc = new THREE.Mesh(new THREE.CircleGeometry(0.9, 24), new THREE.MeshBasicMaterial({ color: 0x000000, transparent: true, opacity: .35, depthWrite: false })); disc.rotation.x = -Math.PI / 2; disc.position.y = 0.02; group.add(disc);
    const aura = new THREE.Group(); aura.visible = false;
    const mat = new THREE.ShaderMaterial({ vertexShader: AURA_VS, fragmentShader: AURA_FS, uniforms: { t: { value: 0 }, col: { value: new THREE.Color('#ffd25a') } }, transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide, fog: false });
    const cone = new THREE.Mesh(new THREE.CylinderGeometry(0.7, 1.3, 3.2, 24, 1, true), mat); cone.position.y = 1.6; aura.add(cone); group.add(aura);
    const pts = new Float32Array(30 * 3), pg = new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(pts, 3));
    const motes = new THREE.Points(pg, new THREE.PointsMaterial({ color: 0xffe28a, size: .1, transparent: true, opacity: .9, blending: THREE.AdditiveBlending, depthWrite: false })); aura.add(motes);
    const line = new THREE.Line(new THREE.BufferGeometry().setFromPoints([new THREE.Vector3(), new THREE.Vector3(0, 0, 1)]), new THREE.LineBasicMaterial({ color: tc, transparent: true, opacity: .25 })); line.visible = false; this.scene.add(line);
    const model = new THREE.Group(); group.add(model); this.scene.add(group);
    const tag = h('div', { class: 'wtag', style: { '--tc': fighterColor(this.match, f) } }, ...tagKids(f)); this.tags.append(tag);
    return { f, i, group, model, ring, disc, aura, mat, motes, line, tag, rig: null, kind: 'none', height: 1.8, flash: 0, token: 0 };
  }
  /** the rig of a character for a slot (cached per slot: a tag-in back and forth, a seek across it, and the preload all reuse it) */
  rigFor(fi, charId, costume, forceIso) {
    const key = charId + ':' + costume; if (!fi.cache) fi.cache = new Map();
    if (!forceIso && fi.cache.has(key)) return fi.cache.get(key);
    const p = (async () => {
      try { if ((forceIso || isoState.ready) && rigAvailable(charId, costume)) { const rig = await createIsoRig(charId, costume); return { rig, kind: 'iso', height: rig.height }; } }
      catch (e) { console.warn('ISO rig failed for', charName(charId), e); }
      return { rig: await createStandIn(charId, costume), kind: 'standin', height: 1.9 };
    })();
    fi.cache.set(key, p); return p;
  }
  async loadFighter(fi, forceIso) {
    const my = ++fi.token; const f = fi.f, ch = f.charId;
    if (forceIso && fi.cache) { const old = fi.cache; fi.cache = new Map(); old.forEach((p) => p.then((x) => { if (x.rig === fi.rig) x.rig._stale = true; else if (x.rig.dispose) x.rig.dispose(); })); }
    const r = await this.rigFor(fi, ch, f.costume, forceIso); if (my !== fi.token) return;
    this.swap(fi, r.rig, r.kind, r.height); fi.shownChar = ch;
  }
  /** build (in the background) the models of every character a slot will show, from the tag-ins known so far */
  preloadReserves(fi) { for (const ch of charsOf(this.match, fi.i)) if (ch !== fi.f.charId) this.rigFor(fi, ch, fi.f.costume).catch(() => {}); }
  /** the character in slot `i` changed with the clock (Session.onChar): new model, name tag, and a short tag-in effect unless the viewer jumped (seek) */
  charChanged(i, ch, jump) {
    const fi = this.fighters[i]; if (!fi) return; const f = fi.f;
    fi.tag.replaceChildren(...tagKids(f));
    if (!jump) fi.pop = 1; this.loadFighter(fi); this.preloadReserves(fi);
  }
  swap(fi, rig, kind, height) {
    if (this._faded === fi.i) this.fadeFoe(null, 1); if (this._own) this.shade([this._own.a, this._own.b], 1);   // the model that leaves gets its look back; the next frame fades the new one
    if (fi.rig && fi.rig !== rig) { fi.model.remove(fi.rig.object); if (fi.rig._stale && fi.rig.dispose) fi.rig.dispose(); }   // (cached rigs stay for a later swap back)
    fi.rig = rig; fi.kind = kind; fi.height = height; fi.model.add(rig.object); if (!rig._xr) { rig._xr = true; this.addXray(fi); } fi.aura.scale.setScalar(Math.max(.8, height / 1.8));
    this.stage.dataset.models = this.fighters.some((x) => x.kind === 'iso') ? 'iso' : 'standin';
  }
  /** The occlusion ghost: a faint NEUTRAL white edge-glow drawn only where scenery (or another fighter) is in front of the fighter (depth test GREATER).
   *  The model itself is never tinted: its own surfaces write stencil 1 and the ghost refuses to draw on stencil 1, so a limb in front of the torso
   *  (self occlusion, z-noise) cannot show it either. Team / player colour is only on the tags and the ring. */
  addXray(fi) {
    if (!fi.xmat) {
      fi.xmat = new THREE.MeshNormalMaterial({ depthFunc: THREE.GreaterDepth, depthWrite: false, transparent: true, fog: false, stencilWrite: true, stencilFunc: THREE.NotEqualStencilFunc, stencilRef: 1, stencilZPass: THREE.KeepStencilOp });
      fi.xmat.onBeforeCompile = (sh) => { const f = 'gl_FragColor = vec4( packNormalToRGB( normal ), diffuseColor.a );'; if (!sh.fragmentShader.includes(f)) throw new Error('ghost shader hook not found (three changed)'); sh.fragmentShader = sh.fragmentShader.replace(f, 'gl_FragColor = vec4(vec3(0.92, 0.94, 0.98), 0.16 + 0.6 * pow(1.0 - abs(normalize(normal).z), 2.0));'); };
    }
    const meshes = []; fi.rig.object.traverse((n) => { if (n.isMesh && !n.userData.xray && !n.userData.noXray) meshes.push(n); });
    for (const m of meshes) {
      if (!m.geometry.attributes.normal) m.geometry.computeVertexNormals();
      for (const mt of (Array.isArray(m.material) ? m.material : [m.material])) { mt.stencilWrite = true; mt.stencilRef = 1; mt.stencilFunc = THREE.AlwaysStencilFunc; mt.stencilZPass = THREE.ReplaceStencilOp; }
      let x; if (m.isSkinnedMesh) { x = new THREE.SkinnedMesh(m.geometry, fi.xmat); x.bind(m.skeleton, m.bindMatrix); } else x = new THREE.Mesh(m.geometry, fi.xmat);
      x.userData.xray = true; x.frustumCulled = false; x.renderOrder = 30; x.visible = this.xrayOn !== false && knobs().xray; m.add(x); }
  }
  /** quality level changed (Auto governor or the Performance setting): canvas resolution and the occlusion ghost (it doubles the draw calls of every figure) */
  applyQuality() { const k = knobs(); this.resize(); this.setXray(k.xray); }
  /** debug / test: switch the occlusion ghost on or off */
  setXray(on) { this.xrayOn = on; for (const fi of this.fighters) if (fi.rig) fi.rig.object.traverse((n) => { if (n.userData.xray) n.visible = on; }); }
  upgradeAll() { if (isoState.ready) this.fighters.forEach((fi) => this.loadFighter(fi, true)); }
  /** The lock-on ring of the followed fighter's target (original art: a thin double ring with four corner ticks and a slow spin, like the retail reticle's idea, drawn here). */
  makeLockRing() {
    const c = document.createElement('canvas'); c.width = c.height = 128; const x = c.getContext('2d'); x.translate(64, 64); x.lineCap = 'round';
    x.strokeStyle = '#ff6a5a'; x.shadowColor = '#ff3a2a'; x.shadowBlur = 8; x.lineWidth = 4; x.beginPath(); x.arc(0, 0, 44, 0, 7); x.stroke(); x.lineWidth = 2; x.beginPath(); x.arc(0, 0, 54, 0, 7); x.stroke();
    x.lineWidth = 5; for (let k = 0; k < 4; k++) { x.rotate(Math.PI / 2); x.beginPath(); x.moveTo(30, -10); x.lineTo(30, 10); x.moveTo(58, -9); x.lineTo(58, 9); x.stroke(); }
    const tex = new THREE.CanvasTexture(c); tex.colorSpace = THREE.SRGBColorSpace;
    const spr = new THREE.Sprite(new THREE.SpriteMaterial({ map: tex, transparent: true, depthTest: false, depthWrite: false, opacity: .95 })); spr.renderOrder = 20; spr.visible = false; this.scene.add(spr); return spr;
  }
  makeSparks() {
    const N = 120, pos = new Float32Array(N * 3), g = new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(pos, 3));
    const pts = new THREE.Points(g, new THREE.PointsMaterial({ color: 0xfff0c0, size: .22, transparent: true, opacity: 1, blending: THREE.AdditiveBlending, depthWrite: false })); pts.frustumCulled = false; this.scene.add(pts);
    return { pts, N, pos, vel: new Float32Array(N * 3), life: new Float32Array(N), n: 0 };
  }
  makeShards() {
    const N = 48, mesh = new THREE.InstancedMesh(new THREE.TetrahedronGeometry(.16), new THREE.MeshBasicMaterial({ color: 0xbfe0ff, transparent: true, opacity: .9, blending: THREE.AdditiveBlending, depthWrite: false }), N);
    mesh.frustumCulled = false; this.scene.add(mesh); mesh.count = 0;
    return { mesh, N, p: new Float32Array(N * 3), v: new Float32Array(N * 3), life: new Float32Array(N), live: 0, m: new THREE.Matrix4() };
  }
  chest(slot, out = new THREE.Vector3()) { const fi = this.fighters[slot]; return out.set(fi.group.position.x, fi.group.position.y + fi.height * 0.6, fi.group.position.z); }
  /** multi-kill camera hint from the fx engine (null clears it); see frameCamera */
  koShot(sh) { const L = this._ls; this._ko = sh ? { ...sh, victims: sh.slots.map((i) => { const f = L && L.fighters[i]; return f && !f.out ? { x: f.x, y: f.y, z: f.z } : null; }).filter(Boolean), t0: performance.now() } : null; if (!sh) this._koK = 0; }
  event(e) {
    // stand-ins learn the attack's contact time from their own hits and restyle HP attacks by the move name (standins.js)
    if (e.k === 'hit') { const fi = this.fighters[e.src]; if (fi && fi.rig) { if (e.kind === 'hp') fi.rig.hpHint = 0.9; if (fi.kind === 'standin' && fi.rig.landed) fi.rig.landed(e.kind === 'hp'); } }
    if (e.k === 'hpMove') { const fi = this.fighters[e.src]; if (fi && fi.kind === 'standin' && fi.rig && fi.rig.hpMove) fi.rig.hpMove(e.name, recipeForHp(fi.f.charId, e.name).kind); }
    if (e.k === 'hpMove') this.mfx.hpMove(e, this._ls);
    else if (e.k === 'hit' && this._cine && e.src === this._cine.a && e.dst === this._cine.b && this.match.fighters[e.src] && !(this.discfx && this.discfx.owns(e.src))) this.mfx.impact(e.dst, e.src, charElement(this.match.fighters[e.src].charId), e.kind === 'hp', e.t);   // EX Burst hits get a themed impact
  }
  recentHp(i, t) { const log = this.session && this.session.eventLog; if (!log) return null; for (let k = log.length - 1; k >= 0 && k > log.length - 400; k--) { const e = log[k]; if (e.k === 'hpMove' && e.src === i && t - e.t >= 0 && t - e.t < 5) return e.name; } return null; }
  hitSpark(slot, hp) {
    if (fxLevel() !== 'full') return; const s = this.sparks, c = this.chest(slot), n = this.discfx && this.discfx.hitOn(slot) ? 0 : hp ? 26 : 10;   // (the disc's contact effect shows it)
    for (let k = 0; k < n; k++) { const i = (s.n++) % s.N; s.pos.set([c.x, c.y, c.z], i * 3); const a = Math.random() * 6.28, u = Math.random() * 2 - .5, sp = (hp ? 7 : 4) * (.4 + Math.random()); s.vel.set([Math.cos(a) * sp, u * sp + 2, Math.sin(a) * sp], i * 3); s.life[i] = .5 + Math.random() * .3; }
    this.fighters[slot].flash = hp ? .25 : .12; if (hp) this.shake = Math.max(this.shake, .5);
  }
  shatter(slot) {
    if (fxLevel() !== 'full') return; const s = this.shards, c = this.chest(slot);
    for (let k = 0; k < 32; k++) { const i = (s.live++) % s.N; s.p.set([c.x, c.y, c.z], i * 3); const a = Math.random() * 6.28, sp = 3 + Math.random() * 6; s.v.set([Math.cos(a) * sp, 3 + Math.random() * 5, Math.sin(a) * sp], i * 3); s.life[i] = 1.2 + Math.random() * .5; }
    s.mesh.count = s.N;
  }
  setCamera(mode, slot = 0) {
    this.mode = mode; this.focus = slot; this.controls.enabled = mode === 'free';
    if (mode !== 'free') return; this.controls.target.copy(this.look);
    if (this._own) { this.freeAtBurst(4, 12); this.cam.fov = this.baseFov; this.cam.near = this._near; this.cam.updateProjectionMatrix(); }   // (a burst's own shot has its own lens and does not move `look`)
    this.controls.update();
  }
  /** The banter close-up (banter/ui.js): shot = { fid, t (s into the line), len, mode: 'full' | 'pip', cut (id of the shot: a new id = a hard cut), side, vis (visible fraction of the height: letterbox bars), rect (pip: {x,y,w,h} px from the top left), anim: { script, motion, mt } } or null */
  setBanterShot(shot) { this._bshot = shot || null; }
  /** the speaker's own state during his line: the game's intro pose motion from the line's start (iso rigs map the motion id, the stand-in plays its intro gesture) */
  introState(st, bs) { if (bs.victory) return { ...st, intro: false, summon: true, exBurst: false, script: 1, motion: -1, mt: bs.t * 30, ko: false, air: false, down: false, broken: false, guard: false }; const a = bs.anim; return { ...st, intro: true, script: a ? a.script : st.script, motion: a ? a.motion : -1, mt: bs.t * 30, ko: false, air: false, down: false, broken: false }; }
  /** camera position / target for a close-up of fighter bs.fid: in front of him (the way he faces), head and shoulders filling the picture, a slow push-in and drift */
  introShot(bs, fov, vis) {
    const fi = this.fighters[bs.fid]; if (!fi || !fi.group.visible) return null;
    const g = fi.group.position, yaw = fi.model.rotation.y, hh = fi.height || 1.8, u = Math.min(1, Math.max(0, bs.t / Math.max(1.5, bs.len || 2))), e = u * u * (3 - 2 * u);
    const half = Math.tan(fov * Math.PI / 360), V = hh * 0.56 / Math.max(.3, vis), d = Math.max(0.7, V / 2 / half * (1.1 - .16 * e)), a = yaw + (bs.side || 1) * (0.42 - 0.26 * e);
    const pos = new THREE.Vector3(g.x + Math.sin(a) * d, g.y + hh * 0.66, g.z + Math.cos(a) * d), look = new THREE.Vector3(g.x, g.y + hh * 0.74, g.z);
    return { pos, look };
  }
  resize() {
    const r = this.stage.getBoundingClientRect(); if (!r.width || !r.height) return;
    this.renderer.setPixelRatio(Math.min(devicePixelRatio || 1, knobs().dpr)); this.renderer.setSize(r.width, r.height, false);
    const aspect = r.width / r.height; this.cam.aspect = aspect;
    // a tall view keeps the horizontal field of view of the 16:9 one (so the fighters fit across the screen): the vertical FOV widens
    const hf = 2 * Math.atan(Math.tan(42 * Math.PI / 360) * 16 / 9); this.cam.fov = this.baseFov = aspect >= 16 / 9 ? 42 : Math.min(100, 2 * Math.atan(Math.tan(hf / 2) / aspect) * 180 / Math.PI);
    this.portraitK = aspect < 1 ? Math.min(1.5, 1 / Math.max(.5, aspect) * .75) : 1;   // pull back a little in portrait
    this.cam.updateProjectionMatrix(); this.w = r.width; this.h = r.height;
  }
  /** top of the name tag over a fighter (px in the stage box), null when behind the camera */
  tagAnchor(slot) {
    const fi = this.fighters[slot]; if (!fi || fi.f.out) return null; const g = fi.group.position, v = this.tmp.set(g.x, g.y + fi.height + .35, g.z).project(this.cam); if (v.z >= 1) return null;
    return { x: (v.x * .5 + .5) * this.w, y: (-v.y * .5 + .5) * this.h - 26 };
  }
  /** distance in metres from the camera to a fighter (audio: distance volume) */
  distanceTo(slot) { const fi = this.fighters[slot]; return fi ? this.cam.position.distanceTo(fi.group.position) : null; }
  project(slot) {
    const fi = this.fighters[slot]; if (!fi) return null; const v = this.tmp.set(fi.group.position.x, fi.group.position.y + fi.height * 0.6, fi.group.position.z).project(this.cam);
    return { x: (v.x * .5 + .5) * this.w, y: (-v.y * .5 + .5) * this.h };
  }
  /** The game's y is absolute (a stage floor sits at y = 12 or -20, with ledges): a per-fighter lower envelope (drops at once, rises at 1.5 m/s) is the ground, so fighters
   *  stand on the drawn floor and jumps still show; positions saturated at the wire limit (+-1024 = parked / off-stage) are hidden. */
  groundSample(s, dt0) {
    const env = this.env || (this.env = []), bo = this.bo, gd = gameDt(this, s, dt0), dt = Math.max(0, gd), snap = gd < 0; this.dtGame = dt; this.snapGame = snap; { const w = this._own || this._field; if (w) return { ...s, fighters: s.fighters.map((f, i) => (i === w.a || i === w.b ? f : { ...f, out: true })) }; } if (this._dark) s = { ...s, fighters: s.fighters.map((f, i) => (i === this._dark.a || i === this._dark.b ? f : { ...f, out: true })) };   // game time, not wall clock: a paused replay changes nothing, a seek snaps
    return { ...s, fighters: s.fighters.map((f, i) => {
      const far = !isFinite(f.x) || Math.abs(f.x) > 1000 || Math.abs(f.z) > 1000 || Math.abs(f.y) > 1000 || f.y < -300;   // (parked fighters of a tag swap)
      if (far) return { ...f, out: true };
      if (bo) {   // the blockout is the ground; each level learns the real floor height from the fighters that stand on it
        const P = floorProbe(bo, f.x, f.y, f.z), L = P ? P.level : null, H = P ? P.h : 0, bo_off = bo.off || (bo.off = new Map());   // L = the slab group's key, H = the surface height (differs from L on a ramp)
        if (L != null) { const cur = bo_off.get(L) || 0; if (!f.air && !f.down && f.script < 100 && Math.abs(f.y - H) < 1.8) bo_off.set(L, Math.max(-1.5, Math.min(1.5, cur + (f.y - H - cur) * Math.min(1, dt * 2)))); return { ...f, y: f.y - bo.baseY, onLevel: true }; }
        return { ...f, y: f.y - bo.baseY };   // over no known level: still the true height, relative to the same base as the slabs
      }
      let e = env[i]; if (snap || e === undefined || f.y < e || f.y - e > 25) e = f.y; else e = Math.min(f.y, e + 1.5 * dt);   // fallback: lower envelope
      env[i] = e; return { ...f, y: Math.max(0, f.y - e) + (bo && env[i] != null ? 0 : 0) };
    }) };
  }
  /** The fighter the per-fighter camera follows: the chosen one while it is on the field and alive, else the one that replaced it (same team, then anybody alive), never an empty view. */
  followIdx(s) {
    const F = s.fighters, ok = (i) => F[i] && !F[i].out && !F[i].ko; if (ok(this.focus)) return this.focus;
    const team = this.match.fighters[this.focus] ? this.match.fighters[this.focus].team : -1, mates = F.map((_, i) => i).filter((i) => ok(i) && this.match.fighters[i].team === team);
    if (mates.length) return mates[0]; const any = F.map((_, i) => i).filter(ok); return any.length ? any[0] : this.focus;
  }
  /** Battle-style camera: frames ALL living fighters (low angle, zooms out with the spread, keeps them inside the screen margins), eased, clamped to the stage bounds. */
  frameCamera(s, dt) {
    const act = s.fighters.map((f, i) => (f.out ? -1 : i)).filter((i) => i >= 0); if (!act.length) return;
    const F = s.fighters, bo = this._field ? null : this.bo, tmp = this._tc || (this._tc = { c: new THREE.Vector3(), p: new THREE.Vector3(), l: new THREE.Vector3(), cam: new THREE.PerspectiveCamera(), v: new THREE.Vector3() });
    const living = act.filter((i) => !F[i].ko), pool = living.length ? living : act;
    let tpos, tlook;
    if (this.mode === 'fighter') {
      const me = F[this.followIdx(s)] || F[pool[0]], tgI = me.target, tg = F[tgI] && !F[tgI].out && F[tgI] !== me ? F[tgI] : null;
      let yaw = me.yaw; if (tg) yaw = Math.atan2(tg.x - me.x, tg.z - me.z);
      // behind the fighter, on the line from its lock target through it, looking at the target
      this.yawF = this.yawF == null ? yaw : this.yawF + Math.atan2(Math.sin(yaw - this.yawF), Math.cos(yaw - this.yawF)) * Math.min(1, dt * 5); yaw = this.yawF;
      const back = tg ? Math.min(7.5, 4.6 + Math.hypot(tg.x - me.x, tg.z - me.z) * .12) : 5.2;
      tpos = new THREE.Vector3(me.x - Math.sin(yaw) * back, me.y + 2.5 + back * .08, me.z - Math.cos(yaw) * back);
      tlook = new THREE.Vector3(me.x, me.y + 1.5, me.z); if (tg) tlook.lerp(new THREE.Vector3(tg.x, tg.y + 1.3, tg.z), Math.min(.62, 14 / Math.max(1, Math.hypot(tg.x - me.x, tg.z - me.z))));   // far targets pull the view less: the fighter stays on screen else tlook.add(new THREE.Vector3(Math.sin(yaw) * 4, 0, Math.cos(yaw) * 4));
      // a lock target on another level (above / below) must not tilt the view away from the fighter: the look point stays within a band of his own height
      { const hd = Math.hypot(tpos.x - tlook.x, tpos.z - tlook.z); tlook.y = Math.min(tpos.y - hd * .12, me.y + 1.6 + hd * .22, Math.max(me.y + .9, tlook.y)); }
    } else {
      let cx = 0, cy = 0, cz = 0, minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9, minY = 1e9, maxY = -1e9;
      pool.forEach((i) => { const f = F[i]; cx += f.x; cy += f.y; cz += f.z; minX = Math.min(minX, f.x); maxX = Math.max(maxX, f.x); minZ = Math.min(minZ, f.z); maxZ = Math.max(maxZ, f.z); minY = Math.min(minY, f.y); maxY = Math.max(maxY, f.y); });
      const n = pool.length; cx = (minX + maxX) / 2 * .5 + cx / n * .5; cz = (minZ + maxZ) / 2 * .5 + cz / n * .5; cy = (minY + maxY) / 2;
      const spread = Math.hypot(maxX - minX, maxZ - minZ);
      // the side of the action: perpendicular to the spread axis, changes slowly and only when there is an axis (fighters apart)
      if (spread > 4) {
        let a = pool[0], b = pool[0], best = 0; pool.forEach((i) => pool.forEach((j) => { const d = Math.hypot(F[i].x - F[j].x, F[i].z - F[j].z); if (d > best) { best = d; a = i; b = j; } }));
        const ang = Math.atan2(F[b].z - F[a].z, F[b].x - F[a].x) + Math.PI / 2; let d = Math.atan2(Math.sin(ang - this.az), Math.cos(ang - this.az)); if (Math.abs(d) > Math.PI / 2) d -= Math.sign(d) * Math.PI;
        this.az += Math.max(-.6 * dt, Math.min(.6 * dt, d * dt * .8)) * Math.min(1, (spread - 4) / 8);
      }
      const asp = this.cam.aspect, tv = Math.tan(this.cam.fov * Math.PI / 360), th = tv * asp;
      const rl = !!this.real, half = Math.max(2.8, spread / 2 + (rl ? 1.5 : 2.6)), hy = Math.max(2.2, (maxY - minY) / 2 + (rl ? 1.9 : 2.4));   // real stages: tighter framing (the scenery fills the picture, the fighters are small otherwise)
      let dist = Math.max(8, half / th * 1.02, hy / tv * 1.1);   // the whole spread (plus margin) across the screen width, the height range down it
      dist = Math.min(95, dist);
      const lowAngle = Math.min(.26, .13 + dist * .004);   // low like the game's battle camera
      tlook = new THREE.Vector3(cx, cy + 1.3, cz);
      tpos = new THREE.Vector3(cx + Math.cos(this.az) * dist, cy + 1.3 + Math.sin(lowAngle) * dist + 0.4, cz + Math.sin(this.az) * dist);
      // verify with the target camera: every living fighter (feet and head) inside the screen margins, else pull back
      const cc = tmp.cam; cc.fov = this.cam.fov; cc.aspect = asp; cc.near = .1; cc.far = 400; cc.updateProjectionMatrix();
      for (let it = 0; it < 3; it++) {
        cc.position.copy(tpos); cc.lookAt(tlook); cc.updateMatrixWorld(true); let m = 1;
        pool.forEach((i) => { const f = F[i]; for (const hh of [0, 2.2]) { tmp.v.set(f.x, f.y + hh, f.z).project(cc); m = Math.max(m, Math.abs(tmp.v.x) / (this.real ? .9 : .8), Math.abs(tmp.v.y) / (this.real ? .84 : .72)); } });
        if (m <= 1.001) break; const dir = tpos.clone().sub(tlook); dir.multiplyScalar(Math.min(1.5, m)); tpos = tlook.clone().add(dir);
      }
    }
    // multi-kill shot (fx/multiko_fx.js -> koShot): both victims and the attacker framed from the side (double) / orbiting (triple and up), blended in and out; not in free mode or with reduced motion
    { const ko = this._ko, now = performance.now(), on = ko && this.mode !== 'free' && !ko.calm && now - ko.t0 < ko.ms;
      this._koK += ((on ? 1 : 0) - this._koK) * Math.min(1, dt * 5); if (this._koK < .002) { this._koK = 0; if (ko && now - ko.t0 >= ko.ms) this._ko = null; }
      if (ko && this._koK > .01) {
        const pts = ko.victims.slice(), A = F[ko.att]; if (A && !A.out && !A.ko) pts.push({ x: A.x, y: A.y, z: A.z });
        if (pts.length) {
          let cx = 0, cy = 0, cz = 0, span = 0; pts.forEach((q) => { cx += q.x; cy += q.y; cz += q.z; }); cx /= pts.length; cy /= pts.length; cz /= pts.length;
          pts.forEach((p1) => pts.forEach((p2) => { span = Math.max(span, Math.hypot(p1.x - p2.x, p1.z - p2.z)); }));
          const el = (now - ko.t0) / 1000, ang0 = Math.atan2(pts[pts.length - 1].z - pts[0].z, pts[pts.length - 1].x - pts[0].x) + Math.PI / 2, a = ang0 + (ko.tier >= 3 ? el * .55 - .4 : Math.sin(el * .8) * .25);
          const tv = Math.tan(this.cam.fov * Math.PI / 360), th = tv * this.cam.aspect, dist = Math.min(60, Math.max(ko.tier >= 3 ? 9.5 : 7.5, (span / 2 + 3) / th * 1.05) * (1 - Math.min(.12, el * .04))), hh = 1.3 + dist * .1 + (ko.tier >= 3 ? Math.min(1.8, el * .7) : 0) + (this.real ? 2.2 + dist * .22 : 0);   // (real stages have walls and pillars: look down over them)
          tpos = tpos.clone().lerp(new THREE.Vector3(cx + Math.cos(a) * dist, cy + hh, cz + Math.sin(a) * dist), this._koK); tlook = tlook.clone().lerp(new THREE.Vector3(cx, cy + 1.2 + dist * tv * .3, cz), this._koK);   // (looking a little above the victims: they sit below the banner)
        }
      }
      this._ckk = this._koK; }
    // banter close-up (banter/ui.js): a hard cut to the speaker (the eased camera is snapped), blended in / out by `_bK`
    { const bs = this._bshot, full = bs && bs.mode === 'full' && this.mode !== 'free', sh = full ? this.introShot(bs, this.cam.fov, bs.vis || 1) : null;
      this._bK += ((sh ? 1 : 0) - this._bK) * Math.min(1, dt * (sh ? 9 : 5)); if (this._bK < .002) this._bK = 0;
      if (sh && this._bCut !== bs.cut) { this._bCut = bs.cut; this._bK = 1; this.cpos.copy(sh.pos); this.look.copy(sh.look); }   // a hard cut (also from the establishing camera)
      if (sh && this._bK > .01) { tpos = tpos.clone().lerp(sh.pos, this._bK); tlook = tlook.clone().lerp(sh.look, this._bK); }
      if (!sh && !bs) this._bCut = null; }
    // keep the camera inside the stage (plus a margin), never under the lowest floor
    if (bo && this._ckk < .5 && this._bK < .02) { const mg = 14, [x0, z0, x1, z1] = bo.bounds; tpos.x = Math.min(x1 + mg, Math.max(x0 - mg, tpos.x)); tpos.z = Math.min(z1 + mg, Math.max(z0 - mg, tpos.z)); tlook.x = Math.min(x1, Math.max(x0, tlook.x)); tlook.z = Math.min(z1, Math.max(z0, tlook.z)); }
    else if (this._koK < .05) { const wall = this.arenaR * 1.5, rr = Math.hypot(tpos.x, tpos.z); if (rr > wall) { tpos.x *= wall / rr; tpos.z *= wall / rr; } }
    // height: relative to the LOWEST living fighter (a multi-level stage has floors at any height: a fixed minimum threw the camera above the upper levels and made it look straight down)
    const fl = pool.reduce((m, i) => Math.min(m, F[i].y), 1e9), minH = bo ? fl + .9 : 1.4; this._camDbg = { fl, minH, pull: 1 };
    if (this._bK < .05) tpos.y = Math.max(tpos.y, minH);
    // collision: a slab (floor of an upper level = ceiling of this one) between the look target and the camera pulls the camera in along the same line (never up, never through)
    if (bo && this._bK < .05 && this._ckk < .5) { const h = segmentSlabs(bo, tlook.x, tlook.y, tlook.z, tpos.x, tpos.y, tpos.z);
      if (h.t < 1) { const f = Math.max(.3, h.t - .08 / Math.max(1, tpos.distanceTo(tlook))); tpos.lerpVectors(tlook, tpos, f); this._camDbg.pull = f; } }
    const k = 1 - Math.exp(-dt * (this._bK > .05 ? 14 : this._ckk > .05 ? 6 : this.mode === 'fighter' ? 5 : 2.2));   // eased: no jitter
    if (!this._camInit) { this.cpos.copy(tpos); this.look.copy(tlook); this._camInit = true; }
    this.cpos.lerp(tpos, k); this.look.lerp(tlook, Math.min(1, k * 1.4));
    this.cam.position.copy(this.cpos);
    if (this.shake > 0.001 && fxLevel() === 'full') { this.cam.position.x += (Math.random() - .5) * this.shake * .25; this.cam.position.y += (Math.random() - .5) * this.shake * .25; this.shake *= Math.exp(-dt * 9); }
    if (this._bK < .05) this.cam.position.y = Math.max(bo ? fl + .8 : 1.3, this.cam.position.y);
    this.cam.lookAt(this.look);
    if (this.mode !== 'fighter' && this._ckk < .4 && this._bK < .02) {   // the eased camera may lag behind a fast fighter: pull straight back until everybody is inside the screen margin
      for (let it = 0; it < 2; it++) {
        this.cam.updateMatrixWorld(true); let m = 1;
        pool.forEach((i) => { const f = F[i]; for (const hh of [0, 2.2]) { tmp.v.set(f.x, f.y + hh, f.z).project(this.cam); m = Math.max(m, Math.abs(tmp.v.x) / .9, Math.abs(tmp.v.y) / .85); } });
        if (m <= 1.001) break; this.cpos.sub(this.look).multiplyScalar(Math.min(1.6, m)).add(this.look); this.cam.position.copy(this.cpos); this.cam.lookAt(this.look);
      }
    }
  }
  // ---- EX Bursts in their own space (needs the viewer's disc): the game's backdrop and camera shots, only the two fighters
  /** the backdrop of a burster: undefined while loading, null when it failed */
  burstStage(charId) {
    const k = stageFile(charId); let p = this._bstages.get(k); if (!p) { this._bstages.set(k, p = loadBurstStage(charId).catch((e) => { console.warn('burst backdrop failed', e); return null; })); p.then((b) => { p.got = b; }); } return p.got;
  }
  /** the camera of his button prompts: undefined while loading, null when he has none */
  promptCam(charId) {
    let p = this._pcams.get(charId); if (!p) { this._pcams.set(charId, p = loadPromptCam(charId).catch((e) => { console.warn('burst camera failed', e); return null; })); p.then((c) => { p.got = c; }); } return p.got;
  }
  /** the shot of a prompt stage: one camera animation from the first script without shots of its own to the last */
  promptStage(w, s) {
    const id = this.fighters[w.a].f.charId, cam = this.promptCam(id), L = cam && this.session.runs.lists[w.a], bank = this.discfx.bank(id); if (!L) return null;
    let k = L.length - 1; while (k >= 0 && L[k].t0 > s.t + 1e-6) k--; const pass = (r) => r && r.script > 8001 && r.script < 8500 && !ownShots(bank, r.script); if (!pass(L[k])) return null;
    while (pass(L[k - 1])) k--; return promptShot(cam, (s.t - L[k].t0) * 60);
  }
  /** switches between the stage and the burst's own space; the sample in the space that is shown */
  burstSpace(s) {
    const S = this.session; if (!S || !this.discfx) return s; const ok = (i) => { const fi = this.fighters[i]; return fi && fi.kind === 'iso' && [this.discfx.ready(fi.f.charId), this.burstStage(fi.f.charId), this.promptCam(fi.f.charId) !== undefined].every(Boolean); };
    s.fighters.forEach((f, i) => { if (f.exMode) ok(i); });   // loaded while a burst is possible, so it starts without a hitch
    const w = S.ownBurst(s.t), own = w && ok(w.a) ? w : null, was = S.burstSpace, c = s.cine; S.burstSpace = own ? 'own' : 'stage';
    const dark = !own && c && this.mode !== 'free' && !(ok(c.a) && s.t - c.t0 < .5) ? c.w : null;   // (the first moments of a burst are still on the stage)
    const field = S.fieldAt(s.t), iso = !!field && !!ok(field.a);
    if (own !== this._own || dark !== this._dark || field !== this._field || (field && iso !== this._fieldIso)) { if (this._own || this._dark || this._field) this.leaveBurst(); if (own || dark) this.enterBurst(own, dark); else if (field) this.enterField(field, iso); }
    return S.burstSpace === was ? s : S.sample(s.t);
  }
  enterBurst(own, dark) {
    this._own = own; this._dark = dark; this._near = this.cam.near; this._bscene = new THREE.Scene(); this._camInit = false; this.tags.style.display = 'none';
    if (dark) { this._bscene.background = this.darkSky || (this.darkSky = darkBackdrop()); return; }
    this._bstage = this.burstStage(this.fighters[own.a].f.charId); this._bscene.background = new THREE.Color(0); this._bscene.add(this._bstage.group); this._glass = this.burstGlass(own, this.fighters[own.a].f.charId);
    if (this.mode === 'free') { this._freeAt = [this.cam.position.clone(), this.controls.target.clone()]; this.freeAtBurst(4, 12); }   // the viewer keeps the angle, around the burst
  }
  /** the viewer's own camera, moved to the two fighters of a burst (they stand around the origin): same angle, a sane distance */
  freeAtBurst(min, max) { const d = this.cam.position.clone().sub(this.controls.target).clampLength(min, max); this.controls.target.set(0, 1.2, 0); this.cam.position.copy(this.controls.target).add(d); }
  /** Feral Chaos' battlefield: normal fighting with the normal camera, on his own field instead of the stage */
  enterField(w, iso) {
    this._field = w; this._fieldIso = iso; this._bscene = new THREE.Scene(); this._camInit = false; this._bstage = null;
    if (iso) { this._bstage = this.burstStage(this.fighters[w.a].f.charId); this._bscene.background = new THREE.Color(0); this._bscene.add(this._bstage.group); this._bstage.group.visible = true; }
    else { this._bscene.background = this.darkSky || (this.darkSky = darkBackdrop()); this._bscene.add(this.fieldGrid || (this.fieldGrid = new THREE.PolarGridHelper(26, 12, 6, 96, 0xb04a6a, 0x4a2a5a))); }
    if (this.mode === 'free') { this._freeAt = [this.cam.position.clone(), this.controls.target.clone()]; this.freeAtBurst(8, 24); }
  }
  fieldScene(s) {
    this.arena.group.visible = false; if (this.platforms) this.platforms.visible = false; if (this.real) this.real.main.visible = false; if (this._bstage) this._bstage.update(s.t * 60); for (const i of [this._field.a, this._field.b]) this.fighters[i].aura.visible = false;
  }
  leaveBurst() {
    const own = this._own || this._field, pre = own && own.pre, by = this.bo ? this.bo.baseY : 0; this._own = this._dark = this._field = this._shot = null; if (this._glass) { this._glass.dispose(); this._glass = null; } if (own && this._bstage) this._bstage.group.visible = false; this.fadeFoe(this._faded, 1); if (own) this.shade([own.a, own.b], 1); this._camInit = false; this.yawF = null; this.tags.style.display = ''; this.cam.fov = this.baseFov; this.cam.near = this.real ? .2 : .1; this.cam.updateProjectionMatrix();
    this.arena.group.visible = !this.real; if (this.platforms) this.platforms.visible = !this.real; if (this.real) this.real.main.visible = true; this.fighters.forEach((fi) => { fi.ring.visible = fi.disc.visible = true; });
    if (own && this.mode === 'free') { if (this._freeAt) { this.cam.position.copy(this._freeAt[0]); this.controls.target.copy(this._freeAt[1]); } else if (pre) { const m = new THREE.Vector3((pre.a.x + pre.b.x) / 2, Math.min(pre.a.y, pre.b.y) - by, (pre.a.z + pre.b.z) / 2); this.cam.position.add(m); this.controls.target.add(m); } } this._freeAt = null;
  }
  /** what is drawn inside the burst: no stage, no rings, tags or auras; black until the lead-in's glass breaks */
  burstScene(s) {
    const w = this._own || this._dark, st = s.fighters[w.a], fi = this.fighters[w.a];
    this.arena.group.visible = false; if (this.platforms) this.platforms.visible = false; if (this.real) this.real.main.visible = false;
    for (const i of [w.a, w.b]) { const f = this.fighters[i]; f.ring.visible = f.disc.visible = f.aura.visible = f.line.visible = false; }
    if (this._dark) return; const tick = st.mt * 2; this.fadeFoe(w.b, this.discfx.foeAlpha(w, s.t)); this.shade([w.a, w.b], fi.f.charId === 32 && st.script === 8104 ? Math.max(0, 1 - Math.max(0, tick - 22) / 10) : 1);
    this._bstage.group.visible = true; this._bstage.update(s.t * 60); if (this._glass) this._glass.at((s.t - this._glass.t0) * 60 - 1, fxLevel() !== 'full');   // (the game starts it one tick after the lead-in)
  }
  /** the black screen that breaks at the start of a burst; null when the stream began after its lead-in */
  burstGlass(w, charId) {
    const all = this.discfx.bank(charId).glass, r = this.session.runs.lists[w.a].find((r) => r.t0 >= w.own0 - .5 && (r.script === 8000 || r.script === 8001)); if (!all || !r) return null;
    const seed = Math.round(r.t0 * 30), g = new Glass(all[glassVariant(all, seed)], seed); g.t0 = r.t0 - r.samples[0].mt / 30; return g;
  }
  /** the victim's see-through ramp of some bursts */
  fadeFoe(i, a) {
    if (this._foeAlpha === a && this._faded === i) return; const was = this._faded; this._foeAlpha = a; this._faded = i; if (was != null && was !== i) this.setAlpha(was, 1); if (i != null) this.setAlpha(i, a);
  }
  /** Nexus Ultimus shows the two as black shapes (from tick 22 of script 8104 on, measured in pictures of the game): k = 1 normal .. 0 black */
  shade(ids, k) {
    if ((this._shade ?? 1) === k) return; this._shade = k; for (const i of ids) this.fighters[i].model.traverse((n) => { if (!n.isMesh || n.userData.xray) return; for (const m of Array.isArray(n.material) ? n.material : [n.material]) if (m.color) m.color.copy(m.userData.lit || (m.userData.lit = m.color.clone())).multiplyScalar(k); });
  }
  setAlpha(i, a) {
    const fi = this.fighters[i]; if (!fi) return; fi.model.visible = a > .01;
    fi.model.traverse((n) => { if (!n.isMesh || n.userData.xray) return; for (const m of Array.isArray(n.material) ? n.material : [n.material]) { const o = m.userData.solid || (m.userData.solid = { transparent: m.transparent, opacity: m.opacity, alphaTest: m.alphaTest }), t = a < .99 || o.transparent; if (m.transparent !== t) { m.transparent = t; m.needsUpdate = true; } m.opacity = o.opacity * a; m.alphaTest = o.alphaTest * a; } });
  }
  /** the middle of a fighter's body (the animation carries it away from where the fighter stands) */
  bodyAt(i) { const fi = this.fighters[i], rig = fi.kind === 'iso' ? fi.rig.active() : null, b = rig ? rig.view.bones[rig.boneIndex('root')] : null; if (!b) return this.chest(i); fi.group.updateMatrixWorld(true); return b.getWorldPosition(new THREE.Vector3()); }
  burstCamera(s, dt) {
    const w = this._own || this._dark, fi = this.fighters[w.a], st = s.fighters[w.a], full = fxLevel() === 'full', rig = this._own && fi.rig.active(), mine = full && rig ? burstShot(rig, this.discfx.bank(fi.f.charId), rig.mi, st.mt * 2) : null, shot = mine || (full && rig ? this.promptStage(w, s) : null); this._shot = shot; const half = (f) => Math.tan(f * Math.PI / 360);
    const fov = shot ? fitFov(shot.fov, this.cam.aspect) : this.baseFov; const near = shot ? .01 : this._near; if (this.cam.fov !== fov || this.cam.near !== near) { this.cam.fov = fov; this.cam.near = near; this.cam.updateProjectionMatrix(); }   // (some effects sit 4 cm in front of the lens)
    if (shot) { shot.screen = [half(fov) * this.cam.aspect / (half(shot.fov) * GAME_ASPECT), half(fov) / half(shot.fov)];   // what is stuck to the screen covers the viewer's picture whatever its shape
      fi.model.updateWorldMatrix(true, false); if (!mine) { this.cam.position.copy(shot.pos); this.cam.position.y += fi.group.position.y; this.cam.quaternion.copy(shot.quat); return; }
      const q = new THREE.Quaternion().setFromRotationMatrix(fi.model.matrixWorld); this.cam.position.copy(shot.pos).applyMatrix4(fi.model.matrixWorld); this.cam.quaternion.copy(q.multiply(shot.quat)); return; }
    const at = (i) => ({ x: this.fighters[i].group.position.x, y: this.fighters[i].group.position.y, z: this.fighters[i].group.position.z, yaw: s.fighters[i].yaw });
    const p = this._dark && full && s.cine ? cineShot(at(w.a), at(w.b), s.cine, { fov, aspect: this.cam.aspect }) : pairShot(this.bodyAt(w.a), this.bodyAt(w.b), this.cam.aspect), k = full || !this._camInit ? 1 : 1 - Math.exp(-dt * 2.2); this._camInit = true;   // reduced motion: one wide shot that follows gently
    this.cpos.lerp(p.pos, k); this.look.lerp(p.look, k); this.cam.position.copy(this.cpos); this.cam.lookAt(this.look);
  }
  render(s, dt) {
    if (!s || this.lost) return; this.t += dt; s = this.groundSample(this.burstSpace(s), dt); const reduced = fxLevel() !== 'full';
    let maxR = 0; s.fighters.forEach((f) => { if (!f.out) maxR = Math.max(maxR, Math.hypot(f.x, f.z)); });
    if (!this.bo && maxR > this.arenaR * 0.9) { this.arenaR = maxR * 1.12; this.arena.setRadius(this.arenaR); }
    this.arena.update(dt, reduced); if (this.real) this.real.update(dt, this.cam.position);
    if (this.platforms) { let top = -1e9; const occl = new Set(); s.fighters.forEach((f) => { if (f.out) return; top = Math.max(top, f.y); const c = this.cam.position, h = segmentSlabs(this.bo, c.x, c.y, c.z, f.x, f.y + 1, f.z); h.levels.forEach((y) => occl.add(y)); }); updatePlatforms(this.platforms, this.bo, top, dt, occl, knobs().level); }
    s.fighters.forEach((st, i) => {
      const fi = this.fighters[i], g = fi.group;
      g.visible = !st.out; fi.tag.classList.toggle('out', !!st.out); if (st.out) return;
      g.position.set(st.x * CM, this.bo || this._own || this._field ? st.y * CM : Math.max(0, st.y * CM), st.z * CM); fi.model.rotation.y = fi.kind === 'standin' ? this.facing.yaw(i, st, s.fighters, this.match, this.dtGame, this.snapGame, !!(fi.rig && fi.rig.attacking)) : st.yaw;
      fi.ring.scale.setScalar(1 + Math.sin(this.t * 4 + i) * .04); fi.ring.material.opacity = st.ko ? .25 : .9;
      if (fi.rig) { const bs = this._bshot, stp = bs && bs.fid === i && (bs.anim || bs.mode) ? this.introState(st, bs) : st; if (fi.kind === 'iso') fi.rig.pose(stp); else fi.rig.update(stp, dt); }
      // aura
      fi.pop = Math.max(0, (fi.pop || 0) - dt / .9); fi.aura.visible = !!st.exMode || fi.pop > 0; if (fi.aura.visible) {   // (the aura doubles as the tag-in light column)
        fi.mat.uniforms.t.value = this.t; const a = fi.motes.geometry.attributes.position;
        for (let k = 0; k < 30; k++) { const ph = (this.t * .6 + k / 30) % 1, an = k * 2.4 + this.t * .5; a.setXYZ(k, Math.cos(an) * (.7 - ph * .3), ph * 3, Math.sin(an) * (.7 - ph * .3)); } a.needsUpdate = true;
      }
      // lock-on line
      const tg = s.fighters[st.target], ok = tg && !tg.out && !tg.ko && !st.ko && st.target !== i && this.match.fighters[st.target].team !== fi.f.team;
      fi.line.visible = !!ok; if (ok) { const p = fi.line.geometry.attributes.position; const th = this.fighters[st.target], far = Math.hypot(tg.x - st.x, tg.z - st.z) > 60; fi.line.visible = !far; p.setXYZ(0, st.x * CM, st.y * CM + fi.height * .55, st.z * CM); p.setXYZ(1, tg.x * CM, tg.y * CM + th.height * .55, tg.z * CM); p.needsUpdate = true; }   // chest to chest, never to a far-off point
      // name tag
      const v = this.tmp.set(st.x * CM, st.y * CM + fi.height + .35, st.z * CM).project(this.cam);
      fi.tag.style.transform = `translate(${(v.x * .5 + .5) * this.w}px, ${(-v.y * .5 + .5) * this.h}px) translate(-50%, -100%)`; fi.tag.style.opacity = v.z < 1 ? 1 : 0;
    });
    if (this._own || this._dark) this.burstScene(s); else if (this._field) this.fieldScene(s);
    // objects: projectiles / summons / assists / cores (y relative to the same base as the fighters: the blockout base, else the lowest fighter ground)
    { const own = this._own, raw = own || this._field, base = raw ? 0 : this.bo ? this.bo.baseY : (this.env && this.env.length ? Math.min(...this.env.filter((v) => v != null)) : 0), list = (s.ents || []).filter((e) => !(own && (e.kind > 3 || e.type === 65535)) && !(e.kind === 6 && e.type === 65535) && e.kind !== 7 && !(e.kind === 4 && e.x === 0 && e.y === 0 && e.z === 0) && Math.abs(e.x) < 400 && Math.abs(e.z) < 400 && (!this.bo || raw || Math.hypot(e.x - this.bo.centre[0], e.z - this.bo.centre[1]) < this.bo.radius * 2.5 + 40)).slice(0, 32).map((e) => ({ ...e, y: this.bo || raw ? e.y - base : Math.max(0, e.y - base) }));
      if (this.discfx) this.discfx.plan(s.t, (y) => (this.bo || raw ? y - base : Math.max(0, y - base)), { fx: fxLevel(), low: knobs().level === 2, sample: s, fighters: this.fighters });
      this.entLayer.update(list, dt, (o) => (o >= 0 && this.match.fighters[o] ? this.match.fighters[o].charId : 0), this.discfx && this.discfx.handled); }
    // lock-on ring on the lock target of the followed fighter (fighter camera only)
    { const fi0 = this.followIdx(s), me = this.mode === 'fighter' && !this._own && !this._dark ? s.fighters[fi0] : null, tg = me && !me.out ? s.fighters[me.target] : null, spr = this.lockRing;
      if (tg && !tg.out && !tg.ko && me.target !== fi0) { const fi = this.fighters[me.target]; spr.position.set(tg.x * CM, tg.y * CM + fi.height * 0.55, tg.z * CM); const d = spr.position.distanceTo(this.cam.position); spr.scale.setScalar(Math.max(1.1, d * 0.07)); spr.material.rotation = this.t * 0.8; spr.material.opacity = .8 + Math.sin(this.t * 6) * .15; spr.visible = true; } else spr.visible = false; }
    this._ls = s; this._cine = s.cine || null;
    this.mfx3.update(this._pr = this.mfx.frame(s, (i) => (this.fighters[i] && !s.fighters[i].out ? this.fighters[i].group.position : null), fxLevel(), (i, t) => this.recentHp(i, t), (i) => !!this.discfx && this.discfx.owns(i)), this.cam);
    this.updateParticles(dt);
    if (this.mode === 'free') this.controls.update(); else if (this._own || this._dark) this.burstCamera(s, dt); else this.frameCamera(s, dt); if (this.discfx) this.discfx.screen = this.mode !== 'free' && this._own && this._shot ? this._shot.screen : null;
    if (this.discfx) this.discfx.draw(this.cam);
    this.renderer.info.reset();
    if (this.real) { const pts = []; s.fighters.forEach((st, i) => { if (!st.out && !st.ko) { const g = this.fighters[i].group.position; pts.push({ x: g.x, y: g.y + this.fighters[i].height * .55, z: g.z }); } }); this.real.setFocus(pts, this.cam.position); }
    this.draw();
  }
  /** picture-in-picture close-up (tag-in lines): a second pass of the same scene from a tight camera into a scissored rectangle */
  drawPip(bs) {
    const r = this.renderer, rc = bs.rect; if (!rc || !(rc.w > 8)) return;
    const cam = this.pipCam || (this.pipCam = new THREE.PerspectiveCamera(30, 1, .05, 400)); cam.aspect = rc.w / rc.h; cam.near = .05; cam.far = this.cam.far; cam.updateProjectionMatrix();
    const sh = this.introShot(bs, cam.fov, 1); if (!sh) return; cam.position.copy(sh.pos); cam.lookAt(sh.look); cam.updateMatrixWorld(true);
    const y = this.h - rc.y - rc.h; r.autoClear = false; r.setScissorTest(true); r.setViewport(rc.x, y, rc.w, rc.h); r.setScissor(rc.x, y, rc.w, rc.h); r.clear();
    if (this.real && this.skyScene) { r.render(this.skyScene, cam); r.clearDepth(); }
    r.render(this.scene, cam); r.setScissorTest(false); r.setViewport(0, 0, this.w, this.h); r.autoClear = true;
  }
  draw() {
    const bs = this._bshot; this.tags.style.visibility = bs && bs.mode === 'full' && this._bK > .3 ? 'hidden' : '';
    this.draw0(); if (bs && bs.mode === 'pip') this.drawPip(bs);
  }
  draw0() {
    if (this._own || this._dark || this._field) { const r = this.renderer, S = this.scene, bg = S.background, fog = S.fog; S.background = S.fog = null; r.autoClear = false; r.clear(); r.render(this._bscene, this.cam); if (this._glass) this._glass.draw(r, this.cam.aspect); r.clearDepth(); r.render(S, this.cam); r.autoClear = true; S.background = bg; S.fog = fog; return; }
    if (this.real && this.skyScene) { const r = this.renderer; r.autoClear = false; r.clear(); r.render(this.skyScene, this.cam); r.clearDepth(); r.render(this.scene, this.cam); r.autoClear = true; }   // the far sky is its own pass (it never covers the stage)
    else this.renderer.render(this.scene, this.cam);
  }
  updateParticles(dt) {
    const s = this.sparks; let any = false;
    for (let i = 0; i < s.N; i++) { if (s.life[i] > 0) { s.life[i] -= dt; s.vel[i * 3 + 1] -= 9 * dt; s.pos[i * 3] += s.vel[i * 3] * dt; s.pos[i * 3 + 1] += s.vel[i * 3 + 1] * dt; s.pos[i * 3 + 2] += s.vel[i * 3 + 2] * dt; any = true; } else s.pos[i * 3 + 1] = -50; }
    if (any || this._sp) { s.pts.geometry.attributes.position.needsUpdate = true; this._sp = any; }
    const q = this.shards; let live = false;
    for (let i = 0; i < q.N; i++) { if (q.life[i] > 0) { q.life[i] -= dt; q.v[i * 3 + 1] -= 9 * dt; q.p[i * 3] += q.v[i * 3] * dt; q.p[i * 3 + 1] += q.v[i * 3 + 1] * dt; q.p[i * 3 + 2] += q.v[i * 3 + 2] * dt; live = true; const sc = Math.max(.01, q.life[i]); q.m.makeRotationFromEuler(new THREE.Euler(q.life[i] * 6, q.life[i] * 4, 0)); q.m.scale(new THREE.Vector3(sc, sc, sc)); q.m.setPosition(q.p[i * 3], q.p[i * 3 + 1], q.p[i * 3 + 2]); q.mesh.setMatrixAt(i, q.m); } else { q.m.makeScale(0, 0, 0); q.mesh.setMatrixAt(i, q.m); } }
    if (live || this._sh) { q.mesh.instanceMatrix.needsUpdate = true; this._sh = live; }
  }
  dispose() {
    this.disposed = true; if (this._glass) this._glass.dispose(); if (this.darkSky) this.darkSky.dispose(); if (this.fieldGrid) this.fieldGrid.dispose(); this._bstages.forEach((p) => p.then((b) => b && b.dispose())); if (this.session) this.session.burstSpace = 'stage'; this._ro.disconnect(); this.unIso(); this.unDisc(); this.unSet && this.unSet(); this.removeStage(); this.fighters.forEach((fi) => { fi.rig && fi.rig.dispose && fi.rig.dispose(); if (fi.cache) fi.cache.forEach((p) => p.then((x) => { if (x.rig !== fi.rig && x.rig.dispose) x.rig.dispose(); }).catch(() => {})); });
    this.mfx3.dispose(); if (this.discfx) this.discfx.dispose(); this.entLayer.dispose(); this.controls.dispose(); this.arena.dispose(); this.renderer.dispose(); this.renderer.forceContextLoss(); this.canvas.remove(); this.tags.remove();
  }
}
