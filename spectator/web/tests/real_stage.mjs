// Real stage check: REPLAY=<replay.json> ISO=<your iso, read-only via a test-only file input> [DETAIL=full|lite|simple]
// [W=1280 H=720] [TIMES=0.1,0.5,0.8] [TAG=name] [CAM=follow|fighter|arena|free] Waits for the stage load, logs the
// draw-call count (renderer.info) and saves screenshots with real fighters standing on the real floor.
import { start, page, shot } from './lib2.mjs';
const ISO = process.env.ISO, REPLAY = process.env.REPLAY; if (!ISO || !REPLAY) { console.error('Set ISO=... and REPLAY=...'); process.exit(2); }
const W = +(process.env.W || 1280), H = +(process.env.H || 720), DETAIL = process.env.DETAIL || 'full', TAG = process.env.TAG || 'stage', mobile = !!process.env.MOBILE;
const TIMES = (process.env.TIMES || '0.15,0.45,0.75').split(',').map(Number);
const env = await start();
try {
  const p = await page(env, { w: W, h: H, mobile });
  p.on('console', (c) => { if (/stage|GMO|ISO/i.test(c.text())) console.log('page:', c.text().slice(0, 200)); });
  await p.addInitScript((s) => { const { cam, ...st } = s; localStorage.setItem('dissidia-spectator-settings', JSON.stringify(st)); sessionStorage.setItem('dissidia-spectator-settings-camera', cam); }, { cam: process.env.CAM || 'follow', fx: 'off', renderer: '3d', stageDetail: DETAIL });
  await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' });
  await p.setInputFiles('#replay-file', REPLAY);
  await p.waitForSelector('.stage[data-viewer="3d"]', { timeout: 120000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100, null, { timeout: 120000 });
  await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
  await p.setInputFiles('#__iso', ISO);
  const t0 = Date.now();
  await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
  await p.waitForFunction(() => ['on', 'failed'].includes(document.querySelector('.stage').dataset.realstage), null, { timeout: 180000 });
  await p.waitForFunction(() => document.querySelector('.stage').dataset.models === 'iso', null, { timeout: 180000 });
  const st = await p.evaluate(() => { const d = document.querySelector('.stage').dataset; return { realstage: d.realstage, calls: d.stagecalls, models: d.models }; });
  console.log('stage', st, 'ready in', Date.now() - t0, 'ms');
  const dur = await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.syncPlay(); return v.session.duration; });
  if (process.env.FREE) { const f = process.env.FREE.split(',').map(Number); await p.evaluate((f) => { const v = window.__spectator.view.viewer; v.setCamera('free'); v.cam.position.set(f[0], f[1], f[2]); v.controls.target.set(f[3], f[4], f[5]); v.controls.update(); }, f); }
  if (process.env.HIDE) await p.evaluate((h) => { const v = window.__spectator.view.viewer; v.real.main.children.forEach((m, i) => { if (h.split(',').includes(String(i))) m.visible = false; }); if (h.includes('sky')) v.real.sky.visible = false; }, process.env.HIDE);
  for (const k of TIMES) {
    await p.evaluate((t) => window.__spectator.view.session.seek(t), dur * k);
    await p.evaluate(() => new Promise((r) => setTimeout(r, 1800)));
    const info = await p.evaluate(() => { const r = window.__spectator.view.viewer.renderer.info; return { calls: r.render.calls, tris: r.render.triangles, tex: r.memory.textures, geos: r.memory.geometries }; });
    console.log('t', k, 'renderer.info', JSON.stringify(info));
    await shot(p, `${TAG}_${Math.round(k * 100)}`);
  }
  console.log('errors:', p.errs);
} finally { await env.stop(); }
