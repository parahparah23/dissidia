// Dissidia Move Studio: the grip editor for an NT model build shown in the viewport (ntview.js). The builder copies
// retail's hand pose onto the NT fingers (ntmod/build.py _grip_to_retail) and writes the fitted joints to
// <mod>/grip_rig.json; here the fingers and the thumb are bent live about those joints, with the builder's own maths
// (_chain_x), and Save writes <mod>/grip.json, which the next NT build turns on (nt_mod.py install keeps the file).
'use strict';
const GRIP = { rig: null, set: null, dir: null, file: null, saved: {}, edit: {}, hand: 'LeftHand' };
const GRIP_KEYS = [['fingers', 0, 'Knuckle'], ['fingers', 1, 'Middle joint'], ['fingers', 2, 'End joint'],
  ['thumb', 0, 'Thumb turn X'], ['thumb', 1, 'Thumb turn Y'], ['thumb', 2, 'Thumb turn Z'], ['thumb', 3, 'Thumb bend']];
const gripZero = () => ({ fingers: [0, 0, 0], thumb: [0, 0, 0, 0] });

async function gripSetup() {                        // ntview.js, after a model shows: is it an NT build with grip data?
  const v = S.ntv, btn = $('gripBtn');
  GRIP.rig = null; btn.hidden = true;
  if (!v || v.shown < 0) { gripClose(); return; }
  const o = v.opts[v.shown], dir = o.path.split('/install/')[0], file = o.path.split('/').pop();
  let rig = null, saved = {};
  try { rig = (await FS.json(dir + '/grip_rig.json'))[file]; } catch (e) { rig = null; }
  if (!rig || S.ntv !== v || v.opts[v.shown] !== o) { gripClose(); return; }
  try { saved = await FS.json(dir + '/grip.json'); } catch (e) { saved = {}; }
  Object.assign(GRIP, { rig, set: rig.set, dir, file, saved });
  if (!GRIP.edit[dir + '|' + rig.set]) {             // the panel's values: grip.json's, else what the build turned on
    const e = {};
    for (const h of Object.keys(rig.hands)) e[h] = JSON.parse(JSON.stringify((saved[rig.set] || {})[h] || rig.hands[h].adjust || gripZero()));
    GRIP.edit[dir + '|' + rig.set] = e;
  }
  if (!rig.hands[GRIP.hand]) GRIP.hand = Object.keys(rig.hands)[0];
  btn.hidden = false;
  gripApply();
  if (!$('gripPanel').hidden) gripRender();
}
const gripVals = () => GRIP.rig && GRIP.edit[GRIP.dir + '|' + GRIP.set];

/* the builder's _rot_about / _chain_x (build.py), on THREE matrices */
function gripRotAbout(J, axis, deg) {
  const a = axis.clone().normalize(), M = new THREE.Matrix4().makeRotationAxis(a, THREE.MathUtils.degToRad(deg));
  const t = J.clone().sub(J.clone().applyMatrix4(new THREE.Matrix4().extractRotation(M)));
  return M.setPosition(t);
}
const gripTip = (J, ch) => ch.length > 1 ? J[ch.length - 1].clone().add(J[ch.length - 1].clone().sub(J[ch.length - 2]).multiplyScalar(0.8)) : J[0].clone();
function gripChainX(J, N, degs, M0) {                // J: the chain's joints (Vector3); -> a Matrix4 per joint
  let M = M0 ? M0.clone() : new THREE.Matrix4(); const out = [];
  for (let k = 0; k < J.length; k++) {
    const d = (k + 1 < J.length ? J[k + 1] : gripTip(J, J)).clone().sub(J[k]);
    let L = d.clone().cross(N); if (L.length() < 1e-9) L = d.clone().cross(new THREE.Vector3(0, 0, 1));
    const Jk = J[k].clone().applyMatrix4(M), R3 = new THREE.Matrix3().setFromMatrix4(M);
    M = gripRotAbout(Jk, L.applyMatrix3(R3), degs[Math.min(k, degs.length - 1)]).multiply(M);
    out.push(M.clone());
  }
  return out;
}
function gripThumbX(J, N, p) {                       // p: root turn (x, y, z deg about the root joint) + bend
  const r = new THREE.Vector3(...p.slice(0, 3)).multiplyScalar(Math.PI / 180), a = r.length();
  let M0 = new THREE.Matrix4();
  if (a > 1e-9) { M0 = new THREE.Matrix4().makeRotationAxis(r.clone().normalize(), a); M0.setPosition(J[0].clone().sub(J[0].clone().applyMatrix4(new THREE.Matrix4().extractRotation(M0)))); }
  return [M0, ...(J.length > 1 ? gripChainX(J.slice(1), N, [p[3]], M0) : [])];
}

/* the shown NT mesh, bent by (the panel's values - what the build turned on), about the joints grip_rig.json has */
function gripApply() {
  if (!GRIP.rig || !view.partMeshes) return;
  const vals = gripVals(), names = S.gmo.bones.map((b) => b.name);
  const work = [];                                    // [bone index, chains: [{J, X}]]
  for (const [hand, h] of Object.entries(GRIP.rig.hands)) {
    const s_ = hand === 'LeftHand' ? 'l_' : 'r_', e = vals[hand] || gripZero(), b0 = h.adjust || gripZero();
    const df = e.fingers.map((x, i) => x - (b0.fingers[i] || 0)), dt = e.thumb.map((x, i) => x - (b0.thumb[i] || 0));
    const N = new THREE.Vector3(...h.palm), V = (ps) => ps.map((p) => new THREE.Vector3(...p));
    const fch = h.fingers.map(V), th = V(h.thumb);
    work.push([names.indexOf(s_ + 'fing3b'), fch.map((J) => ({ J, X: df.some((x) => x) ? gripChainX(J, N, df) : null }))]);
    work.push([names.indexOf(s_ + 'fing1a'), [{ J: th, X: dt.some((x) => x) ? gripThumbX(th, N, dt) : null }]]);
  }
  const p = new THREE.Vector3(), q = new THREE.Vector3(), seg = new THREE.Line3(), c = new THREE.Vector3();
  for (const pm of view.partMeshes) {
    if (!pm) continue;
    const g = pm.mesh.geometry, pos = g.getAttribute('position'), si = g.getAttribute('skinIndex'), sw = g.getAttribute('skinWeight');
    if (!g.userData.gripBase) g.userData.gripBase = Float32Array.from(pos.array);
    const base = g.userData.gripBase;
    pos.array.set(base);
    for (let v = 0; v < pos.count; v++) {
      for (const [bi, chains] of work) {
        if (bi < 0) continue;
        let w = 0; for (let k = 0; k < 4; k++) if (si.array[v * 4 + k] === bi) w += sw.array[v * 4 + k];
        if (w <= 0 || chains.every((ch) => !ch.X)) continue;
        p.fromArray(base, v * 3);
        let best = Infinity, X = null;                // the nearest segment's joint (the vertex follows that bone)
        for (const ch of chains) {
          const pts = [...ch.J, gripTip(ch.J, ch.J)];
          for (let k = 0; k + 1 < pts.length; k++) { seg.set(pts[k], pts[k + 1]); seg.closestPointToPoint(p, true, c); const d = c.distanceToSquared(p); if (d < best) { best = d; X = ch.X && ch.X[k]; } }
        }
        if (!X) continue;
        q.copy(p).applyMatrix4(X); p.lerp(q, Math.min(1, w));
        pos.setXYZ(v, p.x, p.y, p.z);
      }
    }
    pos.needsUpdate = true;
  }
}

function gripRender() {
  const P = $('gripPanel'), vals = gripVals();
  if (!vals) { P.hidden = true; return; }
  const e = vals[GRIP.hand];
  P.innerHTML = `<div class="grip-head"><b>Grip</b><span class="grip-file">${esc(GRIP.file)} (${esc(GRIP.set)})</span><button type="button" class="mini" id="gripX" aria-label="Close the grip editor">✕</button></div>
    <div class="grip-hands" role="radiogroup" aria-label="Hand">${Object.keys(GRIP.rig.hands).map((h) => `<label><input type="radio" name="gripHand" value="${h}"${h === GRIP.hand ? ' checked' : ''}> ${h === 'LeftHand' ? 'Left hand' : 'Right hand'}</label>`).join('')}</div>
    ${GRIP_KEYS.map(([k, i, label], n) => { const lim = k === 'thumb' && i < 3 ? 90 : 60; return `<label class="grip-row"><span>${label}</span><input type="range" min="${-lim}" max="${lim}" step="1" value="${e[k][i]}" data-n="${n}" aria-label="${label} (degrees)"><output>${e[k][i]}°</output></label>`; }).join('')}
    <p class="grip-help">On top of the retail pose the build copies, in degrees. The preview bends the shown model; <b>Save</b> writes grip.json into the mod folder, and the next NT build (the installer, or nt_mod.py install) bakes it in.</p>
    <div class="grip-btns"><button type="button" class="mini" id="gripReset">Reset hand</button><button type="button" id="gripSave">Save</button></div>`;
  P.querySelectorAll('input[name=gripHand]').forEach((r) => { r.onchange = () => { GRIP.hand = r.value; gripRender(); }; });
  P.querySelectorAll('input[type=range]').forEach((r) => {
    r.oninput = () => { const [k, i] = GRIP_KEYS[+r.dataset.n]; e[k][i] = +r.value; r.nextElementSibling.textContent = r.value + '°'; gripApply(); };
  });
  $('gripX').onclick = gripClose;
  $('gripReset').onclick = () => { vals[GRIP.hand] = gripZero(); gripRender(); gripApply(); };
  $('gripSave').onclick = gripSave;
}
function gripClose() { $('gripPanel').hidden = true; $('gripBtn').setAttribute('aria-expanded', 'false'); }

async function gripSave() {
  const vals = gripVals(); if (!vals) return;
  let cur = {};
  try { cur = await FS.json(GRIP.dir + '/grip.json'); } catch (e) { cur = {}; }
  cur[GRIP.set] = vals;
  try { await FS.write(GRIP.dir + '/grip.json', JSON.stringify(cur, null, 1) + '\n'); }
  catch (e) { toast('Could not save grip.json: ' + e.message, 'bad'); return; }
  GRIP.saved = cur;
  toast(`Saved ${GRIP.dir}/grip.json. Rebuild this NT model (the installer, or nt_mod.py install) to see it in the game.`);
}

$('gripBtn').onclick = () => {
  const P = $('gripPanel'), open = P.hidden;
  P.hidden = !open; $('gripBtn').setAttribute('aria-expanded', String(open));
  if (open) gripRender();
};
