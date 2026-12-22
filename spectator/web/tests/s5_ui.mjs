// Spectator-5 UI checks in a real browser, desktop + phone, 2D and 3D: assist gauge under the HP bar, HP move banner
// above the name tag, stage BRV in the HUD, 2D anchors (icon = ground point), and a paused replay changes nothing over
// 10 s. REPLAY=<replay json> (a real 4 fighter match), else the mock server.
import { start, page, shot } from './lib2.mjs';
const REPLAY = process.env.REPLAY;
const env = await start(); let fails = 0; const ok = (c, m) => { if (!c) { fails++; console.log('FAIL', m); } else console.log('ok  ', m); };
try {
  for (const [name, w, h, mobile] of [['desktop', 1280, 760, false], ['phone', 412, 880, true]]) for (const renderer of ['2d', '3d']) {
    const tag = `${name} ${renderer}`;
    const p = await page(env, { w, h, mobile }); await p.addInitScript((r) => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: r, fx: 'full' })), renderer);
    if (REPLAY) { await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' }); await p.setInputFiles('#replay-file', REPLAY); }
    else { await p.goto(env.url + '#/'); await p.waitForSelector('.mcard'); const hr = await p.$$eval('.mcard', (els) => els.map((e) => [e.getAttribute('href'), e.textContent])); const t = hr.find((x) => /2 vs 2|tag/i.test(x[1])) || hr[0]; await p.goto(env.url + t[0]); }
    await p.waitForSelector(`.stage[data-viewer="${renderer}"]`, { timeout: 120000 });
    await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100 && window.__spectator.view.session.clock > 1, null, { timeout: 120000 });
    await p.evaluate(() => { const v = window.__spectator.view; v.session.seek(Math.max(3, v.session.duration * 0.4)); v.session.paused = true; v.syncPlay && v.syncPlay(); });
    await p.evaluate(() => new Promise((r) => setTimeout(r, 2500)));
    // 3: assist gauge under the HP bar, two sections with a gap, mirrored
    const g = await p.evaluate(() => window.__spectator.view.hud.plates.map((pl) => { const R = (el) => el.getBoundingClientRect(), bar = R(pl.hpBar), segs = [...pl.asDots.children].map(R); return { mirror: pl.el.classList.contains('mirror'), barBottom: bar.bottom, top: R(pl.asDots).top, s0: segs[0], s1: segs[1], barL: bar.left, barR: bar.right }; }));
    ok(g.every((x) => x.top >= x.barBottom - 2 && x.top - x.barBottom < 8), `${tag}: assist gauge sits directly under the HP bar`);
    ok(g.every((x) => Math.abs(x.s1.left - x.s0.right) > 2 && x.s0.width > 8 && Math.abs(x.s0.width - x.s1.width) < 2), `${tag}: two equal sections with a gap`);
    ok(g.every((x) => (x.mirror ? x.s0.left > x.s1.left : x.s0.left < x.s1.left) && x.s0.left >= x.barL - 1 && x.s1.right <= x.barR + 1), `${tag}: mirrored for the right side, inside the bar's width`);
    // 2: stage BRV
    const sb = await p.evaluate(() => { const v = window.__spectator.view, s = { ...v.session.sample(), ents: [{ kind: 7, type: 1984, id: 99, x: 0, y: 0, z: 0 }] }; v.hud.update(s, 0.016); const el = document.querySelector('.hud-sbrv'); return { shown: !el.hidden, text: el.textContent, top: el.getBoundingClientRect().top, clock: document.querySelector('.hud-clock').getBoundingClientRect().bottom }; });
    ok(sb.shown && /1,?984/.test(sb.text) && sb.top >= sb.clock - 2, `${tag}: stage BRV shown under the timer ("${sb.text}")`);
    await p.evaluate(() => window.__spectator.view.hud.update({ ...window.__spectator.view.session.sample(), ents: [] }, 0.016)); ok(await p.evaluate(() => document.querySelector('.hud-sbrv').hidden), `${tag}: hidden when the stream has none`);
    // 5: move banner above the user's name tag
    const slot = await p.evaluate(() => { const s = window.__spectator.view.session.sample(); return s.fighters.findIndex((f) => !f.out && !f.ko); });
    await p.evaluate((slot) => window.__spectator.view.fx.on_hpMove({ k: 'hpMove', src: slot, name: 'Final Requiem' }), slot); await p.evaluate(() => new Promise((r) => setTimeout(r, 400)));
    const bn = await p.evaluate((slot) => { const b = document.querySelector('.fx-move'), t = window.__spectator.view.viewer.tags ? document.querySelectorAll('.wtag')[slot] : null; const rb = b.getBoundingClientRect(), rt = t.getBoundingClientRect(); return { bBottom: rb.bottom, bCx: rb.left + rb.width / 2, tTop: rt.top, tCx: rt.left + rt.width / 2, vis: getComputedStyle(b).visibility }; }, slot);
    ok(bn.vis !== 'hidden' && bn.bBottom <= bn.tTop + 3 && bn.tTop - bn.bBottom < 40 && Math.abs(bn.bCx - bn.tCx) < 30, `${tag}: move banner right above the fighter's name tag (gap ${(bn.tTop - bn.bBottom).toFixed(0)} px, dx ${(bn.bCx - bn.tCx).toFixed(0)})`);
    await shot(p, `s5_ui_${name}_${renderer}_banner`);
    // 2D anchors: the icon IS the ground point; lines and effects use the same
    if (renderer === '2d') { const an = await p.evaluate(() => { const v = window.__spectator.view, s = v.session.sample(), vw = v.viewer; return s.fighters.map((f, i) => { if (f.out) return 0; const q = vw.toScreen(f.x, f.z); return Math.hypot(q.x - vw.pos[i].x, q.y - vw.pos[i].y); }); }); ok(an.every((d) => d < 0.5), `${tag}: every fighter's anchor is its ground point (max off ${Math.max(...an).toFixed(2)} px)`); }
    // paused for 10 s: nothing moves (fighters, ground settling), 3D world positions / 2D screen anchors
    const snap = () => p.evaluate((r) => { const v = window.__spectator.view, vw = v.viewer; return r === '3d' ? vw.fighters.map((f) => [f.group.position.x, f.group.position.y, f.group.position.z, f.model.rotation.y]) : vw.pos.map((q) => [q.x, q.y]); }, renderer);
    await p.evaluate(() => new Promise((r) => setTimeout(r, 2500))); const A = await snap(); await p.evaluate(() => new Promise((r) => setTimeout(r, 10000))); const B = await snap();
    const dmax = Math.max(...A.flatMap((a, i) => a.map((x, k) => Math.abs(x - B[i][k]))));
    ok(dmax < 0.005, `${tag}: paused for 10 s, positions unchanged (max move ${dmax.toExponential(1)})`);
    await p.context().close();
  }
  console.log(fails ? `${fails} FAILED` : 'all spectator-5 UI checks passed'); process.exitCode = fails ? 1 : 0;
} finally { await env.stop(); }
