// Aerith in the roster + the #/debug hub (every section mounts, stand-in controls drive the figures, screenshots desktop + phone).   node tests/s10_debug.mjs
import { start, page, shot } from './lib2.mjs';
const env = await start(); let fail = 0;
const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
try {
  const p = await page(env, { w: 1440, h: 900 });
  await p.goto(env.url + '#/'); await p.waitForSelector('footer.foot');
  // ---- Aerith everywhere CHARS is used
  const a = await p.evaluate(async () => {
    const P = await import('/src/protocol.js'), S = await import('/src/view3d/standins.js'), D = await import('/src/view3d/standin_data.js'), M = await import('/src/fx/movefx.js'), E = await import('/src/fx/entstyle.js'), sim = await import('/mock/sim.js');
    const out = { name: P.charName(33), code: P.charCode(33), ini: P.charInitial(33), row: !!D.STANDINS[33], prof: !!M.PROFILES[33], col: E.charColor(33), h: [], sim: false };
    for (const c of [0, 1, 2, 3]) { const si = await S.createStandIn(33, c); si.update({ x: 0, y: 0, z: 0, script: 1, ko: false }, 0.016); const T = (await import('/src/view3d/three_export.js')).THREE; out.h.push(+new T.Box3().setFromObject(si.object, true).getSize(new T.Vector3()).y.toFixed(2)); }
    for (let s = 1; s < 200 && !out.sim; s++) { const i = sim.makeInfo({ mode: 'ffa', seed: s }); if (i.fighters.some((f) => f.char === 33)) out.sim = true; }
    return out;
  });
  ok(a.name === 'Aerith' && a.code === 'sev120' && a.ini === 'Ae', `Aerith: name / code / initial (${a.name} ${a.code} ${a.ini})`);
  ok(a.row && a.prof && /^#f0/.test(a.col), 'Aerith: stand-in row, fx profile, colour');
  ok(a.h.every((x) => x > 1.3 && x < 2.8), 'Aerith stand-in builds in every costume, heights ' + a.h.join(' '));
  ok(a.sim, 'the mock simulator can pick Aerith');
  ok(await p.$('footer.foot a[href="#/debug"]') !== null, 'footer has the small debug link');
  // ---- the hub
  await p.goto(env.url + '#/debug'); await p.waitForSelector('.dbg-card');
  ok((await p.$$('.dbg-cards .dbg-card')).length === 7, 'overview lists 7 sections');
  await shot(p, 's10_debug_overview');
  // stand-ins
  await p.goto(env.url + '#/debug/standins?char=33&anim=brv:0&t=0.3'); await p.waitForSelector('#si-info[data-ready="1"]', { timeout: 60000 });
  const st = await p.evaluate(async () => {
    const H = window.__dbgStandins, r = {};
    r.a = await H.set({ char: 13, anim: 'brv:0', t: 0.3, playing: false });
    const si = H.figs()[0].si; const c0 = si.act.contacts[0]; si.landed(false); r.pulled = si.act.contacts[0] < c0;
    r.script = await H.set({ anim: 'script', script: 10000, t: 0.2 }); r.fall = (await H.set({ anim: 'script', script: 101, t: 0.2 })).pose;
    r.hp = (await H.set({ anim: 'hp:leap', t: 0.5 })).act; r.gal = (await H.set({ mode: 'gallery', anim: 'idle', t: 0.1 })).figs;
    r.names = H.figs()[0].si.playNames().length; r.n = Object.keys((await import('/src/protocol.js')).CHARS).length; return r;
  });
  ok(st.a.act && st.a.act.kind === 'brv' && st.a.act.contacts.length >= 1, 'stand-ins: a BRV move plays with contact times ' + JSON.stringify(st.a.act));
  ok(st.pulled, 'a hit event pulls the next swing onto it');
  ok(st.script.act && st.script.act.kind === 'brv', 'stream script 10000 (real numbering) = BRV attack');
  ok(st.fall === 'fall', 'stream script 101 (real numbering) = falling, not an attack (' + st.fall + ')');
  ok(st.hp && st.hp.kind === 'hp', 'HP move plays'); ok(st.gal === st.n, 'gallery shows every character (' + st.gal + ' of ' + st.n + ')'); ok(st.names >= 20, 'animation list: ' + st.names);
  await p.evaluate(() => window.__dbgStandins.set({ mode: 'single', char: 31, anim: 'brv:1', t: 0.5 })); await shot(p, 's10_debug_standins');
  await p.evaluate(() => window.__dbgStandins.set({ mode: 'gallery', anim: 'idle', costume: 2, t: 0.2 })); await shot(p, 's10_debug_gallery');
  // stand-in basic-correctness hooks on the debug page: Lightning's run cycle moves the planted foot backward, Cloud's cut sweeps toward the target (+Z) edge first
  const chk = await p.evaluate(async () => {
    const A = await import('/src/view3d/standin_audit.js'), S = await import('/src/view3d/standins.js'), D = await import('/src/view3d/standin_data.js'), T = (await import('/src/view3d/three_export.js')).THREE;
    const r = await A.runAudit(S.createStandIn, T, D.STANDINS, [31, 13, 14], {}); return { n: r.findings.length, f: r.findings.slice(0, 3).map((x) => x.name + ' ' + x.anim + ' ' + x.msg), run: r.stats.run };
  });
  ok(chk.n === 0, 'audit of Lightning / Cloud / Sephiroth (run direction, cut direction, edge, floor, grip): ' + chk.f.join(' | ')); ok(chk.run[31].backFrac >= 0.65, 'Lightning run: planted foot travels backward relative to the body (' + chk.run[31].backFrac + ' of ground contact)');
  // ---- with a disc (ISO=...): the gallery of the REAL models, rest weapon sets, side-by-side gallery
  if (process.env.ISO) {
    await p.goto(env.url + '#/'); await p.waitForSelector('.mcard', { timeout: 30000 });
    await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
    await p.setInputFiles('#__iso', process.env.ISO); await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
    await p.goto(env.url + '#/debug/standins?mode=realgallery&anim=idle&costume=1'); await p.waitForSelector('#si-info[data-ready="1"]', { timeout: 120000 });
    const rg = await p.evaluate(async () => { const H = window.__dbgStandins, n = Object.keys((await import('/src/protocol.js')).CHARS).length; await H.set({ mode: 'realgallery', anim: 'idle', t: 0.3, playing: false });
      const L = H.reals().find((g) => g.id === 31), C = H.reals().find((g) => g.id === 13), vis = (g) => g.rig.rest.parts.filter((q) => g.rig.view.partMeshes[q.pi].mesh.visible).map((q) => q.name).join('+');
      const out = { n, reals: H.reals().length, light: vis(L), cloud: vis(C) }; await H.set({ anim: 'hp:spin', t: 0.4 }); out.lightHp = vis(H.reals().find((g) => g.id === 31)); await H.set({ anim: 'idle', t: 0.3 }); return out; });
    ok(rg.reals >= rg.n - 4, `real-model gallery: ${rg.reals} of ${rg.n} characters (rest without a player model on the disc)`);
    ok(rg.light === 'wep0', 'Lightning draws only her gunblade (wep0) at rest, not all nine weapon parts: ' + rg.light); ok(rg.cloud === 'wep0', 'Cloud draws only the Buster Sword at rest: ' + rg.cloud);
    ok(rg.lightHp === 'wep5', 'Lightning HP script switches to her HP form (wep5): ' + rg.lightHp);
    await p.evaluate(() => window.__dbgStandins.set({ mode: 'realgallery', anim: 'idle', t: 0.3, cam: { pos: [0, 5, 13], target: [0, 1.0, -3.5] } })); await shot(p, 's10_debug_iso_gallery');
    await p.evaluate(() => window.__dbgStandins.set({ mode: 'gallery', real: true, anim: 'brv:0', t: 0.35, cam: { pos: [0, 5, 13], target: [0, 1.0, -3.5] } })); const sb = await p.evaluate(() => window.__dbgStandins.state().reals); ok(sb >= 28, 'gallery + real models side by side: ' + sb + ' real models'); await shot(p, 's10_debug_iso_gallery_side');
  }
  // the other sections
  for (const [sec, sel] of [['audio', '#au-sfx .btn'], ['disc', '#disc-kv b'], ['demos', '#demo-flags table'], ['protocol', '#pi-synth']]) { await p.goto(env.url + '#/debug/' + sec); await p.waitForSelector(sel, { timeout: 30000 }); ok(true, sec + ' section mounts'); }
  await p.click('#pi-synth'); await p.waitForSelector('#pi-events tr:nth-child(3)', { timeout: 60000 });
  const tl = (await p.$$('#pi-tl i')).length, rc = (await p.$$('#pi-runs .dbg-card')).length; ok(tl > 10 && rc === 4, `protocol inspector: timeline (${tl} marks) + script runs (${rc} fighters) for a synthetic tag match`); await shot(p, 's10_debug_protocol');
  await p.goto(env.url + '#/debug/fx'); await p.waitForSelector('.stage[data-viewer]', { timeout: 90000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.clock > 1.5, null, { timeout: 90000 });
  for (const b of ['#fx-hpmove', '#fx-break', '#fx-exburst', '#fx-chase', '#fx-hit']) await p.click(b);
  await p.evaluate(() => new Promise((r) => setTimeout(r, 600))); await shot(p, 's10_debug_fx'); ok(true, 'fx triggers fire');
  ok(p.errs.length === 0, 'desktop: no page errors ' + p.errs.join(' | '));
  // phone
  const m = await page(env, { w: 390, h: 844, mobile: true });
  await m.goto(env.url + '#/debug'); await m.waitForSelector('.dbg-card'); await shot(m, 's10_debug_overview_phone', { fullPage: true });
  await m.goto(env.url + '#/debug/standins?char=13&anim=brv:0&t=0.5'); await m.waitForSelector('#si-info[data-ready="1"]', { timeout: 60000 }); await shot(m, 's10_debug_standins_phone', { fullPage: true });
  const ov = await m.evaluate(() => document.scrollingElement.scrollWidth <= innerWidth + 1); ok(ov, 'phone: no horizontal overflow');
  ok(m.errs.length === 0, 'phone: no page errors ' + m.errs.join(' | '));
} finally { await env.stop(); }
if (fail) { console.log(fail + ' FAILED'); process.exit(1); } console.log('ALL OK');
