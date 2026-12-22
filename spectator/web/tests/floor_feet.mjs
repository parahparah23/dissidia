// Floors: REPLAY=<real replay> (stage with a blockout). Played fast in the 3D view; checks that the median gap between
// standing fighters' feet and the drawn slab top, once the real floor height is learned, is small, and screenshots.
import { start, page, shot } from './lib2.mjs';
const REPLAY = process.env.REPLAY; if (!REPLAY) { console.log('skip: set REPLAY'); process.exit(0); }
const env = await start(); let fails = 0;
try {
  const p = await page(env, { w: 1280, h: 720 });
  await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d', fx: 'off' })));
  await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' }); await p.setInputFiles('#replay-file', REPLAY);
  await p.waitForSelector('.stage[data-viewer="3d"]', { timeout: 120000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100 && window.__spectator.view.viewer.bo, null, { timeout: 120000 });
  const res = await p.evaluate(async () => {
    const v = window.__spectator.view, vw = v.viewer, s = v.session; s.paused = true; const gaps = []; const bo = vw.bo;
    const floorAt = (x, y, z) => { for (let i = bo.walk.length - 1; i >= 0; i--) { const l = bo.walk[i]; if (l.y > y + 1.2) continue; for (const bx of l.boxes) if (x >= bx[0] - 1 && x <= bx[2] + 1 && z >= bx[1] - 1 && z <= bx[3] + 1) return l.y; } return null; };
    const wait = () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
    for (let t = s.t0 + 5; t < Math.min(s.duration, s.t0 + 140); t += 0.6) {
      s.seek(t); for (let k = 0; k < 3; k++) await wait();
      const smp = s.sample();
      smp.fighters.forEach((f, i) => { if (f.out || f.ko || f.air || f.down || f.script >= 100) return; const L = floorAt(f.x, f.y, f.z); if (L == null) return; const off = (bo.off && bo.off.get(L)) || 0; gaps.push([+(f.y - (L + off)).toFixed(2), L, +(f.y - L).toFixed(2), t > s.t0 + 40]); });
    }
    return gaps;
  });
  const late = res.filter((g) => g[3]).map((g) => Math.abs(g[0])).sort((a, b) => a - b), raw = res.map((g) => Math.abs(g[2])).sort((a, b) => a - b);
  const med = (a) => a.length ? a[a.length >> 1] : NaN, p90 = (a) => a.length ? a[Math.floor(a.length * .9)] : NaN;
  console.log(`standing samples ${res.length}; raw |y - level| median ${med(raw)} p90 ${p90(raw)}; after learning: median ${med(late)} p90 ${p90(late)}`);
  if (!(med(late) <= 0.3)) { fails++; console.log('FAIL feet gap to the slab'); }
  await p.evaluate(() => { const s = window.__spectator.view.session; s.seek(s.t0 + 60); });
  await p.waitForTimeout(800); await shot(p, 'floor_feet');
} finally { await env.stop(); }
process.exit(fails ? 1 : 0);
