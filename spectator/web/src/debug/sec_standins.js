// Debug: the stand-in figures, single (orbit camera, target dummy to check aim) or a gallery, optionally with the real
// models from the loaded disc. Any pose / move / EX burst / script id; playback controls and weapon trail. With a disc
// the real model plays the same script id beside the stand-in (nothing stored).
// URL: #/debug/standins?char=13&costume=1&anim=brv:0&t=0.4&mode=single|gallery|realgallery&speed=0.25&real=1   Test hook: window.__dbgStandins
import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { h } from '../ui/dom.js';
import { CHARS, charName, costumeLabel } from '../protocol.js';
import { createStandIn, standInCost, TIMING, POSE_NAMES } from '../view3d/standins.js';
import { isoState } from '../iso/state.js';

const POSE_STATE = { ko: { script: 520, ko: true }, hit: { script: 500 }, blow: { script: 700 }, guard: { script: 400 }, evade: { script: 440 }, jump: { script: 100 }, fall: { script: 101 }, land: { script: 102 }, dash: { script: 220 }, run: { script: 2 }, cheer: { script: 1, exBurst: true }, idle: { script: 1 } };
const SPEEDS = [0.05, 0.1, 0.25, 0.5, 1, 2];

export default {
  async mount(el, { params }) {
    const ids = Object.keys(CHARS).map(Number);
    const S = { mode: params.get('mode') || 'single', char: +(params.get('char') || 13), costume: +(params.get('costume') || 1), anim: params.get('anim') || 'brv:0', script: +(params.get('script') || 10000),
      hits: params.get('hits') || '', speed: +(params.get('speed') || 1), loop: params.get('loop') !== '0', trail: params.get('trail') !== '0', real: params.get('real') !== '0', t: +(params.get('t') || 0), playing: !params.get('t'), len: 2.5 };
    // ---- layout
    const view = h('div', { class: 'dbg-view' }), cv = h('canvas', { class: 'dbg-canvas' }), info = h('div', { class: 'dbg-info', id: 'si-info' }), labels = h('div', { class: 'dbg-labels' });
    view.append(cv, labels, info);
    const sel = (id, opts, val, on) => { const s = h('select', { id, onchange: () => on(s.value) }, opts.map(([v, t]) => h('option', { value: v, selected: String(v) === String(val) ? true : null }, t))); return s; };
    const charSel = sel('si-char', ids.map((i) => [i, `${i} ${charName(i)}`]), S.char, (v) => { S.char = +v; rebuild(); });
    const costSel = sel('si-cost', [0, 1, 2, 3].map((c) => [c, costumeLabel(c)]), S.costume, (v) => { S.costume = +v; rebuild(); });
    const modeSel = sel('si-mode', [['single', 'Single figure'], ['gallery', 'Gallery (all stand-ins)'], ['realgallery', 'Gallery (real models, disc)']], S.mode, (v) => { S.mode = v; rebuild(); });
    const animSel = h('select', { id: 'si-anim', onchange: () => { S.anim = animSel.value; restart(); } });
    const scriptIn = h('input', { id: 'si-script', type: 'number', value: S.script, min: 0, max: 65535, style: { width: '7em' }, onchange: () => { S.script = +scriptIn.value; if (S.anim === 'script') restart(); } });
    const realSel = h('select', { id: 'si-realscript', onchange: () => { S.script = +realSel.value; scriptIn.value = S.script; if (S.anim === 'script') restart(); } });
    const hitsIn = h('input', { id: 'si-hits', type: 'text', value: S.hits, placeholder: 'e.g. 0.55,0.8', style: { width: '9em' }, onchange: () => { S.hits = hitsIn.value; restart(); } });
    const playBtn = h('button', { class: 'btn small', type: 'button', id: 'si-play', onclick: () => { S.playing = !S.playing; sync(); } });
    const stepB = h('button', { class: 'btn small', type: 'button', id: 'si-back', onclick: () => { S.playing = false; seek(Math.max(0, S.t - 1 / 30)); } }, '◀ 1/30');
    const stepF = h('button', { class: 'btn small', type: 'button', id: 'si-step', onclick: () => { S.playing = false; advance(1 / 30); } }, '1/30 ▶');
    const speedSel = sel('si-speed', SPEEDS.map((v) => [v, v + 'x']), S.speed, (v) => { S.speed = +v; });
    const scrub = h('input', { id: 'si-scrub', type: 'range', min: 0, max: 1000, value: 0, oninput: () => { S.playing = false; seek(scrub.value / 1000 * S.len); sync(); } });
    const tOut = h('output', { id: 'si-time' }, '0.00 s');
    const chk = (id, label, key, on) => { const c = h('input', { type: 'checkbox', id, checked: S[key] ? true : null, onchange: () => { S[key] = c.checked; on && on(); } }); return h('label', { class: 'dbg-chk' }, c, ' ', label); };
    const side = h('div', { class: 'dbg-side' },
      h('label', null, 'View ', modeSel), h('label', null, 'Character ', charSel), h('label', null, 'Costume ', costSel), h('label', null, 'Animation ', animSel),
      h('div', { class: 'dbg-row', id: 'si-scriptrow' }, h('label', null, 'Script id ', scriptIn), h('label', null, 'Real moveset ', realSel)), h('label', null, 'Hit events at (s) ', hitsIn),
      h('div', { class: 'dbg-row' }, playBtn, stepB, stepF, h('label', null, 'Speed ', speedSel)), h('div', { class: 'dbg-row' }, scrub, tOut),
      h('div', { class: 'dbg-row' }, chk('si-loop', 'Loop', 'loop'), chk('si-trail', 'Weapon trail', 'trail', () => figs.forEach((f) => { f.si.trailOn = S.trail; })), chk('si-real', 'Real models (disc)', 'real', () => rebuild())),
      h('p', { class: 'dbg-note', id: 'si-realnote' }), h('p', { class: 'dbg-note' }, 'Drag to orbit, wheel to zoom. The red ring is the target the moves aim at (+Z). Learned contact times from watched matches: ', h('span', { id: 'si-timing' }, '-')));
    el.append(h('div', { class: 'dbg-si' }, side, view));
    // ---- three
    const renderer = new THREE.WebGLRenderer({ canvas: cv, antialias: true, stencil: true, preserveDrawingBuffer: true }); renderer.setClearColor(0x161d44);
    const scene = new THREE.Scene(); scene.add(new THREE.HemisphereLight(0xcfdcff, 0x202850, 1.9)); const key = new THREE.DirectionalLight(0xfff0d0, 2.6); key.position.set(3, 6, 6); scene.add(key); const rim = new THREE.DirectionalLight(0x8fd8ff, 1.2); rim.position.set(-4, 3, -5); scene.add(rim);
    const grid = new THREE.GridHelper(40, 40, 0x3a4a9a, 0x26306a); scene.add(grid);
    const ring = new THREE.Mesh(new THREE.RingGeometry(0.35, 0.45, 32), new THREE.MeshBasicMaterial({ color: 0xff5a5a, side: THREE.DoubleSide })); ring.rotation.x = -Math.PI / 2; ring.position.set(0, 0.02, 2.6); scene.add(ring);
    const cam = new THREE.PerspectiveCamera(35, 1, 0.05, 200), orbit = new OrbitControls(cam, cv); orbit.enableDamping = true;
    let figs = [], tok = 0, raf = 0, last = performance.now(), real = null, realLen = 0, gal = [];
    const animOptions = (si) => {
      const names = si ? si.playNames() : POSE_NAMES; animSel.replaceChildren();
      const grp = (label, list) => h('optgroup', { label }, list.map((n) => h('option', { value: n, selected: n === S.anim ? true : null }, n)));
      animSel.append(grp('Poses', names.filter((n) => !n.includes(':') && n !== 'ex')), grp('BRV moves', names.filter((n) => n.startsWith('brv:'))), grp('HP moves', names.filter((n) => n.startsWith('hp:'))), grp('Other', ['ex', 'script'].map(String)));
      animSel.value = S.anim;
    };
    async function rebuild() {
      const my = ++tok; for (const f of figs) { scene.remove(f.obj); f.si.dispose(); } figs = []; if (real) { scene.remove(real.object); real.dispose(); real = null; } for (const g of gal) { scene.remove(g.rig.object); g.rig.dispose(); } gal = []; labels.replaceChildren();
      const isGal = S.mode !== 'single', list = isGal ? ids : [S.char], cols = isGal ? 8 : 1, W = 1.9;
      for (let i = 0; i < list.length; i++) {
        const si = await createStandIn(list[i], S.costume); if (my !== tok) return si.dispose();
        si.trailOn = S.trail; const obj = new THREE.Group(); obj.add(si.object); const col = i % cols, row = Math.floor(i / cols);
        obj.position.set(isGal ? (col - (cols - 1) / 2) * W : 0, 0, isGal ? -row * 2.6 : 0); scene.add(obj); figs.push({ si, obj, id: list[i] });
        if (isGal) labels.append(h('span', { class: 'dbg-lab', 'data-i': i }, charName(list[i])));
      }
      animOptions(figs[0] && figs[0].si);
      // gallery of the REAL models from the loaded disc (reference only: rendered in this browser, nothing stored): next to each stand-in, or alone in "real models" mode
      const galNote = el.querySelector('#si-realnote');
      if (isGal && (S.mode === 'realgallery' || S.real) && isoState.ready) {
        const R = await import('../iso/rigs.js'); let n = 0, miss = 0; const only = S.mode === 'realgallery';
        for (const f of figs) {
          try { if (!R.rigAvailable(f.id, S.costume)) { miss++; continue; } const rig = await R.createIsoRig(f.id, S.costume); if (my !== tok) { rig.dispose(); return; }
            const sc = Math.min(1.25, 1.75 / Math.max(0.5, rig.height)); rig.object.scale.setScalar(sc); rig.object.position.set(f.obj.position.x + (only ? 0 : 0.5), 0, f.obj.position.z); scene.add(rig.object); if (!only) f.obj.position.x -= 0.4; f.obj.visible = !only; gal.push({ rig, id: f.id }); n++;
          } catch (e) { miss++; }
        }
        galNote.textContent = `Real models from your disc: ${n} of ${figs.length} characters${miss ? ` (${miss} without a player model)` : ''}${only ? '' : ', right of each stand-in'}; animation = the stand-in's choice mapped onto the real script ids. Rendered in this browser only.`;
      } else if (isGal && S.mode === 'realgallery') galNote.textContent = 'Load your game disc (header) to see the real models.';
      // the real model (reference only) next to a single stand-in
      const note = el.querySelector('#si-realnote'); realSel.replaceChildren(h('option', { value: S.script }, 'custom'));
      if (S.mode === 'single' && S.real && isoState.ready) {
        try {
          const R = await import('../iso/rigs.js');
          if (R.rigAvailable(S.char, S.costume)) { real = await R.createIsoRig(S.char, S.costume); if (my !== tok) { real.dispose(); real = null; return; } scene.add(real.object); real.object.position.set(1.0, 0, 0); figs[0].obj.position.x = -0.8;
            const scripts = [...real.map.keys()].filter((k) => k >= 10000 && k < 30000).sort((a, b) => a - b); realSel.replaceChildren(...scripts.map((k) => h('option', { value: k, selected: k === S.script ? true : null }, k + (k >= 10070 && k < 10100 ? ' (HP)' : ''))));
            note.textContent = 'Right: the real model from your disc playing the script id; left: the stand-in. Rendered in this browser only.'; }
          else note.textContent = 'No player model for this character on the loaded disc.';
        } catch (e) { note.textContent = 'Real model failed: ' + e.message; }
      } else if (S.mode === 'single') note.textContent = isoState.ready ? '' : 'Load your game disc (header) to see the real model next to the stand-in.';
      frameCam(); restart(); info.dataset.ready = '1';
    }
    function frameCam() {
      if (S.mode !== 'single') { cam.position.set(0, 9, 12); orbit.target.set(0, 0.8, -4.5); }
      else { const s = figs[0] ? figs[0].si.scale : 1; cam.position.set(2.6 * s + 1.2, 1.6 * s + 0.4, 4.2 * s + 1.4); orbit.target.set(real ? 0.1 : 0, 0.95 * s, 0.5); }
      orbit.update();
    }
    const hitTimes = () => S.hits.split(/[ ,]+/).map(Number).filter((x) => x > 0).sort((a, b) => a - b);
    function stateAt(t) {
      const a = S.anim; if (a === 'script') return { x: 0, y: 0, z: 0, script: S.script, motion: 0, mt: Math.round(t * 60), ko: S.script >= 520 && S.script < 530 && false };
      const ps = POSE_STATE[a]; return { x: 0, y: 0, z: 0, motion: 0, mt: Math.round(t * 60), ...(ps || { script: 1 }) };
    }
    function restart() {
      S.t = 0; for (const f of figs) { f.si.forced = null; f.si.act = null; f.si.loopPlay = false; f.si.timeScale = 1; f.hitIdx = 0;
        if (S.anim !== 'script') f.si.play(S.anim); f.si.update(stateAt(0), 0); }
      const si = figs[0] && figs[0].si; realLen = 0;
      if (real) { const mi = real.map.get(S.anim === 'script' ? S.script : +realSel.value || S.script); const m = mi != null && real.c.motions[mi]; realLen = m ? (m.end - m.start) / 30 : 0; }
      S.len = S.anim === 'script' ? Math.max(1.5, realLen || 2.5) : si && si.act ? si.actLength() + 0.4 : 2.0;
      el.querySelector('#si-scriptrow').style.opacity = S.anim === 'script' || real ? 1 : 0.5;
      sync();
    }
    /** the real script id that plays the chosen stand-in animation (poses -> their stream scripts; BRV i -> the i-th attack script of the moveset; HP / EX -> the HP / EX scripts) */
    function realScript(rig) {
      const a = S.anim, ks = [...rig.map.keys()]; if (a === 'script') return S.script; if (POSE_STATE[a] && POSE_STATE[a].script != null) return POSE_STATE[a].script; if (a === 'run') return 2;
      if (a.startsWith('brv:')) { const sc = ks.filter((k) => k >= 10000 && k < 10070).sort((x, y) => x - y); return sc.length ? sc[+a.slice(4) % sc.length] : 1; }
      if (a.startsWith('hp:')) return ks.find((k) => k >= 10070 && k < 10100) ?? 10070; if (a === 'ex') return ks.filter((k) => k >= 20000 && k < 30000).sort((x, y) => x - y)[0] ?? 10070; return 1;
    }
    function advance(dt) {
      const hits = hitTimes();
      for (const f of figs) {
        const t0 = S.t; f.si.update(stateAt(t0 + dt), dt);
        while (f.hitIdx < hits.length && hits[f.hitIdx] <= t0 + dt) { f.si.landed(false); f.hitIdx++; }
      }
      S.t += dt;
      if (S.t > S.len) { if (S.loop) restart(); else { S.t = S.len; S.playing = false; } }
      if (real) real.pose({ script: S.anim === 'script' ? S.script : +realSel.value || S.script, motion: -1, mt: Math.round(S.t * 60) });
      for (const g of gal) g.rig.pose({ script: realScript(g.rig), motion: -1, mt: Math.round(S.t * 60), exMode: false });
      sync();
    }
    function seek(t) { const keep = S.playing; restart(); const n = Math.round(t * 60); for (let i = 0; i < n; i++) advance(1 / 60); S.playing = keep; sync(); }
    function sync() {
      playBtn.textContent = S.playing ? '❚❚ Pause' : '▶ Play'; tOut.textContent = S.t.toFixed(2) + ' / ' + S.len.toFixed(2) + ' s'; scrub.value = Math.round(S.t / Math.max(0.01, S.len) * 1000);
      const f = figs[0]; if (!f) return; const c = standInCost(f.id, S.costume), a = f.si.act;
      info.textContent = `${charName(f.id)} · ${costumeLabel(S.costume)} · ${f.si.cls} moves · pose ${f.si.pose}${a ? ` · ${a.kind} ${a.strikes.length} strike(s), contacts ${a.contacts.map((x) => x.toFixed(2)).join(' ')} s` : ''} · ${c.tris} tris, ${c.bones} bones, 1 mesh${realLen ? ` · real motion ${realLen.toFixed(2)} s` : ''}`;
      const tm = el.querySelector('#si-timing'); if (tm) tm.textContent = TIMING.size ? [...TIMING].slice(0, 8).map(([k, v]) => `${k}: ${v.c0 != null ? v.c0.toFixed(2) : '-'} s`).join(', ') : 'none yet (watch a match first)';
    }
    function resize() { const r = view.getBoundingClientRect(); renderer.setPixelRatio(Math.min(2, devicePixelRatio || 1)); renderer.setSize(r.width, r.height, false); cam.aspect = r.width / Math.max(1, r.height); cam.updateProjectionMatrix(); }
    const ro = new ResizeObserver(resize); ro.observe(view);
    function loop(now) {
      raf = requestAnimationFrame(loop); const dt = Math.min(0.05, (now - last) / 1000); last = now;
      if (S.playing && figs.length) advance(dt * S.speed);
      orbit.update(); renderer.render(scene, cam);
      if (S.mode !== 'single') for (const lab of labels.children) { const f = figs[+lab.dataset.i]; if (!f) continue; const v = new THREE.Vector3().setFromMatrixPosition(f.obj.matrixWorld).project(cam), r = view.getBoundingClientRect(); lab.style.transform = `translate(${(v.x * 0.5 + 0.5) * r.width}px, ${(-v.y * 0.5 + 0.5) * r.height + 6}px) translateX(-50%)`; }
    }
    resize(); await rebuild(); if (S.t > 0) seek(S.t); raf = requestAnimationFrame(loop);
    // test hook: deterministic frames for screenshots
    window.__dbgStandins = {
      async set(o) { Object.assign(S, o); if (o.char != null) charSel.value = S.char; if (o.costume != null) costSel.value = S.costume; if (o.mode) modeSel.value = S.mode; if ('trail' in o) figs.forEach((f) => { f.si.trailOn = S.trail; });
        if (o.char != null || o.costume != null || o.mode || 'real' in o) await rebuild(); animSel.value = S.anim; restart(); if (o.t != null) seek(o.t); if (o.cam) { cam.position.set(...o.cam.pos); orbit.target.set(...o.cam.target); orbit.update(); } renderer.render(scene, cam); return this.state(); },
      state() { const f = figs[0]; return { reals: gal.length, t: S.t, len: S.len, pose: f && f.si.pose, act: f && f.si.act ? { kind: f.si.act.kind, contacts: f.si.act.contacts.slice() } : null, figs: figs.length, real: !!real, realLen }; },
      figs: () => figs, reals: () => gal, render: () => renderer.render(scene, cam), renderer, scene, cam,
    };
    return () => { cancelAnimationFrame(raf); ro.disconnect(); orbit.dispose(); for (const f of figs) f.si.dispose(); if (real) real.dispose(); for (const g of gal) g.rig.dispose(); renderer.dispose(); delete window.__dbgStandins; };
  },
};
