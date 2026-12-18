// Dissidia Move Studio: every fighter model of the mods folder at once (header > All models). One group per model mod
// (an NT model build, ntview.js), its costumes side by side: obj/p_<code>_1p/2p/3p.gmo and the new looks its
// <folder>-looks DLC folder holds (build.dlc_looks: dlc/<dhash of obj/p_<code>_<N>p.gmo>.edat, a plain GMO).
// A costume that is the same file as one before it is not drawn twice; its label says which it matches.
// Drawn in a scene of its own on the viewport's renderer and camera, so the character's hitboxes, effects, dummy and
// labels stay with the character. With the game ISO set, their parts are the ones the game shows at the start of a fight
// (objentry.bin, app.js gameVisTable), without it the body alone.
// Animation (the bar's menu): the moves every fighter has, by their script ids (motion_map: script -> motion of the
// model). The fighter's own map comes from the ISO (p_<code>.objx, ARC type 7); without it the one the retail cast shares
// (Gabranth's is shifted by one, so his needs the ISO). 012 has no walk: on the ground a fighter runs (script 2).
'use strict';
const LU = { on: false, scene: null, job: 0, cam: null, ents: [], anim: '', t: 0 };
const LU_ANIMS = [['', 'Bind pose', []], ['idle', 'Idle', [1]], ['run', 'Run', [2]], ['jump', 'Jump', [100, 101, 102]], ['airdash', 'Air dash', [103]], ['dash', 'Dash', [240]]];
const LU_MM_SHARED = new Map([[1, 0], [2, 1], [100, 2], [101, 3], [102, 4], [103, 5], [240, 37]]);   // the retail cast's (Warrior of Light ... Tifa)
async function luMotionMap(code) {                    // script id -> motion index for one fighter
  try {
    if (!(ISO.index && ISO.index.size) || !isoHas(`obj/p_${code}.objx`)) return LU_MM_SHARED;
    const e = arcRead(await isoGet(`obj/p_${code}.objx`)).find((x) => x.type === 7); if (!e) return LU_MM_SHARED;
    const dv = DV(e.data), out = new Map();
    for (let i = 0, n = dv.getUint32(4, true); i < n; i++) { const sc = dv.getUint16(8 + 8 * i, true); if (!out.has(sc)) out.set(sc, dv.getUint16(10 + 8 * i, true)); }
    return out;
  } catch (e) { console.warn('lineup: motion map', code, e); return LU_MM_SHARED; }
}
const LU_SKINS = [['1p', 'Costume 1'], ['2p', 'Costume 2'], ['3p', 'Costume 3']];
const LU_GAP = 1.8, LU_GROUP_GAP = 1.2, LU_PER_ROW = 5, LU_ROW = 3.4;   // metres: between costumes, between fighters, between rows

function luLabel(text, size, color) {                 // a text sprite, `size` metres high
  const c = document.createElement('canvas'), g = c.getContext('2d'), px = 64;
  g.font = `600 ${px}px "IBM Plex Sans", sans-serif`;
  c.width = Math.ceil(g.measureText(text).width) + 24; c.height = px + 24;
  g.font = `600 ${px}px "IBM Plex Sans", sans-serif`; g.fillStyle = color; g.textBaseline = 'middle'; g.fillText(text, 12, c.height / 2);
  const tx = new THREE.CanvasTexture(c); tx.encoding = THREE.sRGBEncoding;
  const sp = new THREE.Sprite(new THREE.SpriteMaterial({ map: tx, transparent: true, depthWrite: false }));
  sp.scale.set(size * c.width / c.height, size, 1); return sp;
}

async function luSkins(m) {                            // [{label, path}] the costume files of one model mod
  let code = ''; try { code = ((await FS.json(m.name + '/mod.json')).character || {}).code || ''; } catch (e) { /* none */ }
  if (!code) return { code, skins: [] };
  const skins = [];
  for (const [s, label] of LU_SKINS) { const p = `${m.name}/install/obj/p_${code}_${s}.gmo`; if (await FS.exists(p)) skins.push({ label, path: p }); }
  for (let n = 4; n <= 12; n++) {                      // the DLC looks (the game's DLC costume N is look N + 3)
    const p = `${m.name}-looks/dlc/${dhash(`obj/p_${code}_${n}p.gmo`).toString(16).padStart(8, '0')}.edat`;
    if (await FS.exists(p)) skins.push({ label: `Look ${n}`, path: p });
  }
  return { code, skins };
}

function luFreeCpu(root) {                             // the geometry lives on the GPU once drawn: drop the JS copies
  root.traverse((o) => { if (!o.geometry) return; const g = o.geometry; for (const k in g.attributes) g.attributes[k].onUpload(function () { this.array = null; }); if (g.index) g.index.onUpload(function () { this.array = null; }); });
}

function luClear() {
  if (!LU.scene) return;
  LU.scene.traverse((o) => {
    if (o.geometry) o.geometry.dispose();
    for (const m of [].concat(o.material || [])) { if (m.map) m.map.dispose(); m.dispose(); }
  });
  LU.scene = null;
}

async function luOpen() {
  if (!S.modelMods || !S.modelMods.length) { toast('No model mods in this mods folder (an NT model build makes one).', 'bad'); return; }
  const job = ++LU.job;
  luClear();
  const scene = new THREE.Scene(); scene.background = view.scene.background;
  const grid = new THREE.GridHelper(80, 80, 0x4a4a52, 0x2f2f35); grid.material.transparent = true; grid.material.opacity = 0.35; scene.add(grid);
  LU.scene = scene; LU.on = true; LU.ents = []; $('luMouthTag').hidden = true;
  LU.cam = LU.cam || { p: view.camera.position.clone(), t: view.controls.target.clone() };
  $('luBar').hidden = false; $('luBtn').setAttribute('aria-pressed', 'true'); $('empty').dataset.luWas = $('empty').hidden ? '1' : ''; $('empty').hidden = true; $('fxLabels').hidden = true;   // the character's own tags
  const vis = await (async () => { try { return ISO.index && ISO.index.size ? await gameVisTable() : null; } catch (e) { return null; } })();
  const mods = [...S.modelMods].sort((a, b) => a.label.localeCompare(b.label));
  const status = (t) => { if (job === LU.job) $('luInfo').textContent = t; };
  const plans = [];
  for (const m of mods) { if (job !== LU.job) return; plans.push({ m, ...(await luSkins(m)) }); }
  const total = plans.reduce((a, p) => a + p.skins.length, 0);
  let done = 0, x0 = 0, row = 0, col = 0, rowW = 0, widest = 0, shown = 0;
  for (const p of plans) {
    if (!p.skins.length) continue;
    if (col === LU_PER_ROW) { widest = Math.max(widest, x0 - LU_GROUP_GAP); row++; col = 0; x0 = 0; }
    const z = -row * LU_ROW, seen = [], name = p.m.label.replace(/: Dissidia NT model$/, '');
    const mm = await luMotionMap(p.code), want = new Set(LU_ANIMS.flatMap((a) => a[2]).map((sc) => mm.get(sc)).filter((i) => i != null));
    let k = 0;
    for (const s of p.skins) {
      if (job !== LU.job) return;
      status(`Loading ${++done} / ${total}: ${name}, ${s.label}`);
      let u8; try { u8 = await FS.read(s.path); } catch (e) { continue; }
      const same = seen.find((o) => o.u8.length === u8.length && o.u8.every((b, i) => b === u8[i]));
      if (same) { same.tag.push(s.label); continue; }
      let c; try { c = parseGMO(u8); } catch (e) { console.warn('lineup', s.path, e); continue; }
      const fv = { scene, root: null, bonesHelper: null };
      try { buildCharacter(c, fv); } catch (e) { console.warn('lineup', s.path, e); continue; }
      scene.remove(fv.bonesHelper);
      const g = vis && vis.get(p.code);
      fv.partMeshes.forEach((pm, pi) => { if (pm) pm.mesh.visible = pi === 0 || (!!g && !g.hidden.has(pm.draw) && !g.exOn.has(pm.draw)); });
      fv.root.position.set(x0 + k * LU_GAP, 0, z);
      luFreeCpu(fv.root);
      const motions = []; for (const i of want) if (c.motions[i]) motions[i] = c.motions[i];   // only these: the rest of the file can go
      const ent = { u8, tag: [s.label], x: x0 + k * LU_GAP, z, bones: fv.bones, c: { animBones: c.animBones, motions }, mm, mouthMats: fv.mouthMats };
      luMouth(ent); if (fv.mouthMats.length) $('luMouthTag').hidden = false;
      LU.ents.push(ent);
      seen.push(ent); k++; shown++;
      await new Promise((r) => setTimeout(r, 0));     // let it draw as it goes
    }
    for (const o of seen) o.u8 = null;
    for (const o of seen) { const l = luLabel(o.tag.join(' = '), 0.12, '#a9adb6'); l.position.set(o.x, 0.08, o.z + 0.5); scene.add(l); }
    const w = Math.max(0, k - 1) * LU_GAP, t = luLabel(name, 0.24, '#e6e7ea'); t.position.set(x0 + w / 2, 2.3, z); scene.add(t);
    x0 += w + LU_GAP + LU_GROUP_GAP; col++;
    if (row === 0 && col === 1) luFrame(x0, 1);
  }
  widest = Math.max(widest, x0 - LU_GROUP_GAP);
  if (job !== LU.job) return;
  luFrame(widest, row + 1);
  status(`${shown} models of ${plans.filter((p) => p.skins.length).length} fighters` + (vis ? '' : ' · bodies only: set the game ISO to show the weapons they start a fight with'));
}

function luFrame(w, rows) {                            // the camera on the whole lineup: its width and depth fill the view
  const c = view.camera, t = view.controls.target, depth = (rows - 1) * LU_ROW;
  t.set(w / 2 - LU_GAP / 2, 0.9, -depth / 2);
  const tv = Math.tan(c.fov * Math.PI / 360), th = tv * c.aspect;
  const dist = Math.max((w / 2 + 0.6) / th, (depth / 2 + 1.4) / tv) + depth / 2 + 1;
  c.position.set(t.x, t.y + dist * 0.6, t.z + dist * 0.85); view.controls.update();
}

function luTick(dt) {                                  // app.js tick, while the lineup is shown
  if (!LU.anim) return;
  LU.t += dt;
  const scripts = (LU_ANIMS.find((a) => a[0] === LU.anim) || [])[2] || [];
  for (const e of LU.ents) {
    const seq = scripts.map((sc) => e.mm.get(sc)).filter((i) => i != null && e.c.motions[i]);
    if (!seq.length) { poseBind(e); continue; }
    const lens = seq.map((i) => Math.max(1, Math.ceil(e.c.motions[i].end))), total = lens.reduce((a, b) => a + b, 0);
    let f = (LU.t * 30) % total, k = 0;
    while (k < seq.length - 1 && f >= lens[k]) f -= lens[k++];
    poseMotion(e.c, e, seq[k], f);
  }
}
function luMouth(e) {                                  // an NT model's mouth copies (gmo.js view.mouthMats): the shape the bar picks
  const k = Number($('luMouth').value);
  for (const m of e.mouthMats || []) m.visible = m.userData.mouth === k;
}
function luSetAnim(a) {
  LU.anim = a; LU.t = 0;
  if (!a) for (const e of LU.ents) poseBind(e);
}

function luClose() {
  LU.job++; LU.on = false; luClear(); LU.ents = [];
  $('luBar').hidden = true; $('luBtn').setAttribute('aria-pressed', 'false');
  $('empty').hidden = $('empty').dataset.luWas === '1'; $('fxLabels').hidden = false;
  if (LU.cam) { view.camera.position.copy(LU.cam.p); view.controls.target.copy(LU.cam.t); view.controls.update(); LU.cam = null; }
}

function luSync() { $('luBtn').hidden = !(S.modelMods && S.modelMods.length); if (LU.on && $('luBtn').hidden) luClose(); }   // after a mods folder is read

$('luBtn').onclick = () => (LU.on ? luClose() : luOpen());
$('luClose').onclick = () => luClose();
$('luAnim').innerHTML = LU_ANIMS.map(([v, l]) => `<option value="${v}">${l}</option>`).join('');
$('luAnim').onchange = (e) => luSetAnim(e.target.value);
$('luMouth').onchange = () => { for (const e of LU.ents) luMouth(e); };
document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && LU.on && !isTyping()) luClose(); });
