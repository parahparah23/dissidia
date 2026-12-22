// Performance regression budget (headless, phone viewport, 4x CPU throttle) on the mock server's live 1v1 and FFA
// matches, 3D and 2D, plus the Auto governor. Draw calls and main-thread time are deterministic enough; frame p95 is
// only judged with a real GPU (GL=gpu). Budgets:
import { start, page, openLive } from './lib2.mjs';
import { measure, openReplay } from './perf_lib.mjs';
import fs from 'node:fs';
import { prepareBlockout, floorProbe, segmentSlabs } from '../src/blockout_data.js';
import { buildPlatforms } from '../src/view3d/blockout.js';
const BUDGET = { calls: 150, script4x: 480, p95: 24, dom: 800 };
// Simple (generated) stage budgets: guards against per-level draw calls, linear floor / camera queries over thousands
// of boxes and a full 2D map redraw every frame. The 2D background is cached off-screen; static geometry is at most 4
// objects per stage.
const SIMPLE = { objs: 5, slabVerts: 25000, lineVerts: 30000, probe2000: 60, seg600: 40, calls: 80, script3d: 470, script2d: 240, render2d: 5, repaints2d: 30 };
const env = await start(); let fails = 0; const ok = (c, m) => { console.log((c ? 'PASS ' : 'FAIL ') + m); if (!c) fails++; };
try {
  for (const [mode, idx] of [['1v1', 0], ['ffa', 2]]) for (const view of ['3d', '2d']) {
    const p = await page(env, { w: 412, h: 915, mobile: true });
    await openLive(env, p, { mode: idx, settings: { renderer: view, fx: 'full' } });
    const r = await measure(p, { seconds: 6, cpu: 4 }); console.log(' ', mode, view, JSON.stringify(r));
    if (view === '3d') ok(r.callsMax <= BUDGET.calls, `${mode} 3d: draw calls ${r.callsMax} <= ${BUDGET.calls}`);
    ok(r.msPerSec.script <= BUDGET.script4x, `${mode} ${view}: script ${r.msPerSec.script} ms per s at 4x CPU <= ${BUDGET.script4x}`);
    ok(r.dom <= BUDGET.dom, `${mode} ${view}: DOM nodes ${r.dom} <= ${BUDGET.dom}`);
    if (process.env.GL === 'gpu') ok(r.p95 <= BUDGET.p95, `${mode} ${view}: frame p95 ${r.p95} ms <= ${BUDGET.p95}`);
    if (mode === '1v1' && view === '3d') {   // governor: a stuttering stretch lowers the level at once, Low/High settings are honoured
      await p.evaluate(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ ...JSON.parse(localStorage.getItem('dissidia-spectator-settings')), quality: 'auto' })));
      const q = await p.evaluate(() => { const v = window.__spectator.view; v.gov.frame; const s = (k) => +document.querySelector('.stage').dataset.quality; const a = s(); for (let i = 0; i < 60; i++) v.gov.frame(60, 0.06); return [a, s(), v.viewer.renderer.getPixelRatio()]; });
      ok(q[1] > q[0] || q[0] === 2, `governor: slow frames lower the quality level (${q[0]} -> ${q[1]})`);
    }
    await p.context().close();
  }
  // static, per stage file (no browser): geometry size, number of drawn objects, spatial-index query cost
  const dir = new URL('../public/stages/', import.meta.url);
  for (const f of fs.readdirSync(dir).filter((x) => x.endsWith('.json')).sort((a, b) => parseInt(a) - parseInt(b))) {
    const b = prepareBlockout(JSON.parse(fs.readFileSync(new URL(f, dir)))), g = buildPlatforms(b, { hue: 240 }); let objs = 0, sv = 0, lv = 0;
    g.traverse((o) => { if (!o.geometry) return; objs++; const n = o.geometry.attributes.position.count; if (o.isLineSegments) lv += n; else if (!(o.userData && o.userData.rails)) sv += n; });
    const [x0, z0, x1, z1] = b.bounds, ys = b.walk.map((l) => l.y); let seed = 3; const r = () => (seed = (seed * 1664525 + 1013904223) >>> 0) / 4294967296;
    const t0 = performance.now(); for (let i = 0; i < 2000; i++) floorProbe(b, x0 + r() * (x1 - x0), ys[i % ys.length] + 1, z0 + r() * (z1 - z0)); const t1 = performance.now();
    for (let i = 0; i < 600; i++) { const px = x0 + r() * (x1 - x0), pz = z0 + r() * (z1 - z0), py = ys[i % ys.length] - b.baseY + 2; segmentSlabs(b, px, py, pz, px + (r() - .5) * 30, py + (r() - .5) * 15, pz + (r() - .5) * 30); } const t2 = performance.now();
    ok(objs <= SIMPLE.objs && sv <= SIMPLE.slabVerts && lv <= SIMPLE.lineVerts, `stage ${parseInt(f)}: ${objs} objects (<= ${SIMPLE.objs}), ${sv} slab / ${lv} line vertices`);
    ok(t1 - t0 <= SIMPLE.probe2000 && t2 - t1 <= SIMPLE.seg600, `stage ${parseInt(f)}: 2000 floor probes ${(t1 - t0).toFixed(1)} ms (<= ${SIMPLE.probe2000}), 600 camera segments ${(t2 - t1).toFixed(1)} ms (<= ${SIMPLE.seg600})`);
  }
  // Simple stage in the browser: committed replay windows of stages 16 (most boxes), 10, 7 (rails) and 8, 3D and 2D, quality Auto (Medium on a phone)
  for (const [id, file] of [[16, 'rails_s16'], [10, 'rails_s10'], [7, 'rails_s7'], [8, 'ultimecia_m7_cam']]) for (const view of ['3d', '2d']) {
    const p = await page(env, { w: 412, h: 915, mobile: true });
    const go = await openReplay(p, new URL(`./fixtures/${file}.json`, import.meta.url).pathname, { settings: { stageDetail: 'simple', quality: 'auto' }, seekK: 0.4, viewer: view }); await go(env.url);
    if (view === '2d') await p.evaluate(() => { const v = window.__spectator.view.viewer, o = v.render.bind(v); window.__rt = { ms: 0, n: 0, paint: 0 }; const pb = v.paintBlockout.bind(v); v.paintBlockout = (...a) => { window.__rt.paint++; return pb(...a); }; v.render = (...a) => { const t = performance.now(); o(...a); window.__rt.ms += performance.now() - t; window.__rt.n++; }; });
    const r = await measure(p, { seconds: 5, cpu: 4 }); const rt = view === '2d' ? await p.evaluate(() => window.__rt.ms / Math.max(1, window.__rt.n)) : 0, paints = view === '2d' ? await p.evaluate(() => window.__rt.paint) : 0; console.log(' simple', id, view, JSON.stringify(r), rt ? 'render ms ' + rt.toFixed(2) : '');
    if (view === '3d') ok(r.callsMax <= SIMPLE.calls, `simple stage ${id} 3d: draw calls ${r.callsMax} <= ${SIMPLE.calls}`);
    ok(r.msPerSec.script <= (view === '3d' ? SIMPLE.script3d : SIMPLE.script2d), `simple stage ${id} ${view}: script ${r.msPerSec.script} ms per s at 4x CPU <= ${view === '3d' ? SIMPLE.script3d : SIMPLE.script2d}`);
    if (view === '2d') ok(paints <= SIMPLE.repaints2d, `simple stage ${id} 2d: background repainted ${paints} times in ~7 s (cached off-screen, <= ${SIMPLE.repaints2d})`);
    if (view === '2d') ok(rt <= SIMPLE.render2d, `simple stage ${id} 2d: canvas render ${rt.toFixed(2)} ms per frame at 4x CPU <= ${SIMPLE.render2d}`);
    if (process.env.GL === 'gpu') ok(r.p95 <= BUDGET.p95, `simple stage ${id} ${view}: frame p95 ${r.p95} ms <= ${BUDGET.p95}`);
    await p.context().close();
  }
} finally { await env.stop(); }
process.exit(fails ? 1 : 0);
