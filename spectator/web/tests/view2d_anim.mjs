// 2D view: it must keep animating (20 s, canvas hashed every second; a thrown draw error used to stop the loop for
// good: a negative ellipse radius when the game's absolute y was large), survive a state with a high y, and take
// two-finger pinch / pan, one-finger pan and the mouse wheel.
import { start, page, openLive } from './lib2.mjs';
const REPLAY = process.env.REPLAY;
const env = await start(); let fails = 0; const ok = (c, m) => { if (!c) { fails++; console.log('FAIL', m); } else console.log('ok  ', m); };
try {
  const p = await page(env, { w: 1000, h: 700, mobile: true });
  await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '2d', fx: 'full' })));
  if (REPLAY) { await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' }); await p.setInputFiles('#replay-file', REPLAY); }
  else { await p.goto(env.url); await p.waitForSelector('.mcard'); await p.click('.mcard'); }
  await p.waitForSelector('.stage[data-viewer="2d"]', { timeout: 90000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.clock > 2.5 && window.__spectator.view.session.frames.length > 60, null, { timeout: 90000 });
  // a sample with a large absolute y must not throw
  const thrown = await p.evaluate(() => { const v = window.__spectator.view, s = v.session.sample(); const t = { ...s, fighters: s.fighters.map((f) => ({ ...f, y: f.y + 40 })) }; try { v.viewer.render(t, 0.016); v.viewer.render(t, 0.016); return null; } catch (e) { return e.message; } });
  ok(!thrown, '2D render with y = +40 does not throw ' + (thrown || ''));
  const hash = () => p.evaluate(() => { const v = window.__spectator.view, c = v.viewer.canvas, d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; let h = 0; for (let i = 0; i < d.length; i += 97) h = (h * 31 + d[i]) | 0; return { h, clock: v.session.clock }; });
  const seen = new Set(); let c0 = null, c1 = null;
  for (let i = 0; i < 20; i++) { await p.waitForTimeout(1000); const r = await hash(); seen.add(r.h); if (c0 == null) c0 = r.clock; c1 = r.clock; }
  ok(seen.size >= 8, `canvas keeps changing over 20 s (${seen.size} distinct frames, clock ${c0.toFixed(1)} -> ${c1.toFixed(1)})`);
  ok(c1 - c0 > 10, 'session clock advanced');
  // gestures
  const cam = () => p.evaluate(() => { const v = window.__spectator.view.viewer; return { r: v.cam.free.r, x: v.cam.free.x, z: v.cam.free.z, mode: v.mode, ta: getComputedStyle(v.canvas).touchAction }; });
  const box = await p.$eval('canvas.view', (e) => { const r = e.getBoundingClientRect(); return { x: r.x, y: r.y, w: r.width, h: r.height }; });
  const cx = box.x + box.w / 2, cy = box.y + box.h / 2;
  ok((await cam()).ta === 'none', 'touch-action: none on the canvas');
  const cdp = await p.context().newCDPSession(p);
  const touch = (type, pts) => cdp.send('Input.dispatchTouchEvent', { type, touchPoints: pts.map(([x, y], id) => ({ x, y, id })) });
  await p.evaluate(() => window.__spectator.view.setCam('follow')); await p.waitForTimeout(300);
  const r0 = await p.evaluate(() => window.__spectator.view.viewer.cam.r);
  await touch('touchStart', [[cx - 60, cy], [cx + 60, cy]]);
  for (let k = 1; k <= 10; k++) await touch('touchMove', [[cx - 60 - k * 12, cy], [cx + 60 + k * 12, cy]]);
  await touch('touchEnd', []); await p.waitForTimeout(200);
  const a = await cam(); ok(a.mode === 'free', 'a gesture switches the camera to free'); const zin = a.r;
  await touch('touchStart', [[cx - 200, cy], [cx + 200, cy]]);
  for (let k = 1; k <= 10; k++) await touch('touchMove', [[cx - 200 + k * 12, cy], [cx + 200 - k * 12, cy]]);
  await touch('touchEnd', []); await p.waitForTimeout(200);
  const b = await cam(); ok(a.r < r0 && b.r > a.r * 1.15, `spreading two fingers zooms in, pinching zooms out (r ${r0.toFixed(1)} -> ${a.r.toFixed(1)} -> ${b.r.toFixed(1)})`);
  await touch('touchStart', [[cx - 40, cy], [cx + 40, cy]]);
  for (let k = 1; k <= 10; k++) await touch('touchMove', [[cx - 40 + k * 15, cy + k * 6], [cx + 40 + k * 15, cy + k * 6]]);
  await touch('touchEnd', []); await p.waitForTimeout(200);
  const c = await cam(); ok(Math.abs(c.x - b.x) > 1 && Math.abs(c.z - b.z) > 0.3, `two-finger pan moves the map (${b.x.toFixed(1)},${b.z.toFixed(1)} -> ${c.x.toFixed(1)},${c.z.toFixed(1)})`);
  await touch('touchStart', [[cx, cy]]); for (let k = 1; k <= 8; k++) await touch('touchMove', [[cx - k * 15, cy]]); await touch('touchEnd', []); await p.waitForTimeout(200);
  const d = await cam(); ok(d.x > c.x + 1, 'one-finger drag pans'); 
  await p.mouse.move(cx, cy); await p.mouse.wheel(0, -300); await p.waitForTimeout(200);
  const e = await cam(); ok(e.r < d.r, `mouse wheel zooms (${d.r.toFixed(1)} -> ${e.r.toFixed(1)})`);
  await p.screenshot({ path: (process.env.SHOTS || 'shots') + '/2d_gestures.png' });
  ok(p.errs.length === 0, 'no page errors ' + p.errs.join('|'));
} finally { await env.stop(); }
process.exit(fails ? 1 : 0);
