// The real stage must load on every ISO path and follow the Stage detail setting at once: file input (phones), OPFS
// copy (next visit), saved handle (Chromium desktop). ISO=<your iso> REPLAY=<replay with a real map, e.g. stage 8>.
// Read only. Phone = 412x880 touch (default detail simple), desktop 1280x760.
import { start, page, shot } from './lib2.mjs';
const ISO = process.env.ISO, REPLAY = process.env.REPLAY; if (!ISO || !REPLAY) { console.error('Set ISO=... and REPLAY=...'); process.exit(2); }
const env = await start(); let fails = 0; const ok = (c, m) => { if (!c) { fails++; console.log('FAIL', m); } else console.log('ok  ', m); };
const state = (p) => p.evaluate(() => { const d = document.querySelector('.stage').dataset, st = document.querySelector('.stage-status'); return { real: d.realstage, calls: +d.stagecalls || 0, detail: d.detail || '', models: d.models, status: st ? st.textContent : '', err: d.stageerror || '' }; });
const openReplay = async (p) => { await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' }); await p.setInputFiles('#replay-file', REPLAY); await p.waitForSelector('.stage[data-viewer="3d"]', { timeout: 120000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100, null, { timeout: 120000 }); await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.syncPlay && v.syncPlay(); }); };
const waitReal = (p, v, t = 180000) => p.waitForFunction((v) => document.querySelector('.stage').dataset.realstage === v, v, { timeout: t });
const addInput = async (p) => { await p.evaluate(() => { if (!document.getElementById('__iso')) document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); }); await p.setInputFiles('#__iso', ISO); };
try {
  for (const [name, w, h, mobile] of [['phone', 412, 880, true], ['desktop', 1280, 760, false]]) {
    // 1. file input path + the setting
    const p = await page(env, { w, h, mobile }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d', fx: 'off' })));
    await openReplay(p); let s0 = await state(p); ok(s0.real === 'off' && !s0.status, `${name}: no disc, no stage status (${s0.real})`);
    await addInput(p); await p.evaluate(() => window.__spectator.useIsoFile(document.getElementById('__iso').files[0]));
    await p.waitForFunction(() => ['loading', 'on', 'failed'].includes(document.querySelector('.stage').dataset.realstage)); const sl = await state(p); ok(!!sl.status || sl.real === 'on', `${name}: a visible status while the stage loads ("${sl.status}")`);
    await waitReal(p, 'on'); const a = await state(p); ok(a.real === 'on' && a.calls > 0, `${name}: real stage on via the file input (detail ${a.detail || 'default'}, ${a.calls} draw calls)`);
    const want = mobile ? 'lite' : 'full'; ok(await p.evaluate(() => JSON.parse(localStorage.getItem('dissidia-spectator-settings')).stageDetail ?? null) === null, `${name}: nothing stored, the default is used`);
    await shot(p, `s5_stage_${name}_${want}`);
    const other = want === 'lite' ? 'full' : 'lite';
    await p.click('button[aria-label=Settings]'); await p.selectOption('select[aria-label=stageDetail]', other);
    await p.waitForFunction((o) => document.querySelector('.stage').dataset.detail === o && document.querySelector('.stage').dataset.realstage === 'loading' || (document.querySelector('.stage').dataset.detail === o && document.querySelector('.stage').dataset.realstage === 'on'), other, { timeout: 30000 });
    await waitReal(p, 'on'); const b = await state(p); ok(b.detail === other && b.real === 'on', `${name}: changing Stage detail to ${other} reloads the real stage at once (${a.calls} -> ${b.calls} draw calls)`); ok(b.calls !== a.calls, `${name}: the two modes differ`);
    await shot(p, `s5_stage_${name}_${other}`);
    // a stage the disc has no map for: status says so
    await p.evaluate(() => { const v = window.__spectator.view.viewer; v.match.stage = 13; v.removeStage(); v.ensureStage(true); });
    await p.waitForFunction(() => document.querySelector('.stage').dataset.realstage === 'nodisc'); ok((await state(p)).status === "Stage not on disc", `${name}: "Stage not on disc" for a stage without a map`);
    await p.context().close();
  }
  // 2. OPFS copy (phone path, next visit)
  { const p = await page(env, { w: 412, h: 880, mobile: true }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d', fx: 'off' })));
    await openReplay(p); await addInput(p); const t0 = Date.now();
    await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); await window.__spectator.keepCopy(document.getElementById('__iso').files[0]); });
    ok(await p.evaluate(() => window.__spectator.isoState.via) === 'opfs', `OPFS: the copy was kept (${((Date.now() - t0) / 1000).toFixed(0)} s)`);
    await openReplay(p);   // a fresh visit: the disc comes back by itself
    await p.waitForFunction(() => window.__spectator.isoState.ready, null, { timeout: 120000 }); ok(await p.evaluate(() => window.__spectator.isoState.via) === 'opfs', 'OPFS: the next visit loads the copy with no picking');
    await waitReal(p, 'on'); const o = await state(p); ok(o.real === 'on' && o.models === 'iso', `OPFS: real stage and real models from the OPFS copy (${o.calls} draw calls)`); await shot(p, 's5_stage_phone_opfs');
    await p.evaluate(() => window.__spectator.persist.forgetSaved()); await p.context().close(); }
  // 3. saved handle (an OPFS file handle stands in for the File System Access handle: same structured-clone / queryPermission / getFile path)
  { const p = await page(env, { w: 1280, h: 760 }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d', fx: 'off' })));
    await openReplay(p); await addInput(p);
    await p.evaluate(async () => { const f = document.getElementById('__iso').files[0], dir = await navigator.storage.getDirectory(), fh = await dir.getFileHandle('h.iso', { create: true }), w = await fh.createWritable(); const rd = f.stream().getReader(); for (;;) { const { value, done } = await rd.read(); if (done) break; await w.write(value); } await w.close(); await window.__spectator.persist.saveHandle(fh); });
    await openReplay(p); await p.waitForFunction(() => window.__spectator.isoState.ready, null, { timeout: 120000 }); ok(await p.evaluate(() => window.__spectator.isoState.via) === 'handle', 'handle: the next visit loads the saved handle');
    await waitReal(p, 'on'); const o = await state(p); ok(o.real === 'on', `handle: real stage via the saved handle (${o.calls} draw calls)`); await shot(p, 's5_stage_desktop_handle');
    await p.evaluate(async () => { await navigator.storage.getDirectory().then((d) => d.removeEntry('h.iso')); await window.__spectator.persist.forgetSaved(); }); await p.context().close(); }
  console.log(fails ? `${fails} FAILED` : 'all stage path checks passed'); process.exitCode = fails ? 1 : 0;
} finally { await env.stop(); }
