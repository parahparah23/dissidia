// History on a phone is a STATIC list: no content-visibility (its late placeholders flashed the plate's gold frame), no per-row gradients / clip-paths, rows as tall as their fighters,
// live inserts held behind a "N new matches" pill while scrolled down, ?perf=1 overlay.   node tests/s8_history.mjs
import { start, page, shot } from './lib2.mjs';
const env = await start(); let fail = 0;
const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
const goldPixels = (p, buf) => p.evaluate(async (u) => {
  const i = await new Promise((r) => { const im = new Image(); im.onload = () => r(im); im.src = u; }), c = document.createElement('canvas'); c.width = i.width; c.height = i.height; const x = c.getContext('2d', { willReadFrequently: true }); x.drawImage(i, 0, 0);
  const d = x.getImageData(0, 0, c.width, c.height).data; let n = 0, tot = 0; for (let y = Math.floor(c.height * .12); y < c.height; y++) for (let xx = 0; xx < c.width; xx++) { const k = (y * c.width + xx) * 4, r = d[k], g = d[k + 1], b = d[k + 2]; tot++; if (r > 150 && g > 110 && b < 120 && r > b + 80) n++; }
  return n / tot;
}, 'data:image/png;base64,' + buf.toString('base64'));
try {
  const p = await page(env, { w: 390, h: 844, mobile: true });
  await p.goto(env.url + '#/history?perf=1'); await p.waitForSelector('.hrow');
  const cs = await p.$$eval('.hrow', (e) => e.map((x) => { const c = getComputedStyle(x), i = getComputedStyle(x.firstChild); return { cv: c.contentVisibility, h: Math.round(x.getBoundingClientRect().height), clip: c.clipPath, bg: c.backgroundImage, ibg: i.backgroundImage, shadow: c.boxShadow + c.filter }; }));
  ok(cs.length >= 6, `${cs.length} history rows`);
  ok(cs.every((c) => c.cv === 'visible'), 'no content-visibility on rows (' + [...new Set(cs.map((c) => c.cv))] + ')');
  const clipped = await p.$$eval('.hrow', (rows) => rows.filter((r) => { const b = r.getBoundingClientRect().bottom; return [...r.querySelectorAll('.side, .btn')].some((e) => e.getBoundingClientRect().bottom > b + 1) || [...r.querySelectorAll('.sides')].some((e) => e.scrollHeight > e.clientHeight + 1); }).length);
  ok(clipped === 0, 'every fighter of every row is visible (' + clipped + ' rows cut off), heights ' + [...new Set(cs.map((c) => c.h))]);
  ok(cs.every((c) => c.clip === 'none' && c.bg === 'none' && c.ibg === 'none' && /^none(none)?$/.test(c.shadow.replace(/\s/g, '')) || c.shadow.startsWith('none')), 'no per-row gradient / clip-path / shadow: ' + JSON.stringify(cs[0]));
  ok(await p.$$eval('.rows img, .rows canvas', (e) => e.every((x) => getComputedStyle(x).display === 'none')), 'no images / canvases in the list');
  // fast scroll: screenshots right after big jumps never show a gold flash (a gold frame where a row has no content yet)
  const H = await p.evaluate(() => document.scrollingElement.scrollHeight); let worst = 0;
  for (const y of [0, 700, 150, 1100, 300, 900, 40, H]) { await p.evaluate((yy) => window.scrollTo(0, yy), y); const g = await goldPixels(p, await p.screenshot()); worst = Math.max(worst, g); }
  ok(worst < 0.03, `no gold placeholder flash during fast scroll (worst gold-pixel share ${(worst * 100).toFixed(2)} %)`);
  // frame times of a scroll at 4x CPU slowdown
  const cdp = await p.context().newCDPSession(p); await cdp.send('Emulation.setCPUThrottlingRate', { rate: 4 });
  const ft = await p.evaluate(() => new Promise((res) => { const f = []; let last = 0, y = 0, dir = 1, t0 = 0; const el = document.scrollingElement; const step = (t) => { if (!t0) t0 = last = t; else f.push(t - last); last = t; y += dir * 30; const mx = el.scrollHeight - innerHeight; if (y > mx || y < 0) { dir = -dir; y = Math.max(0, Math.min(y, mx)); } el.scrollTop = y; if (t - t0 < 2500) requestAnimationFrame(step); else res(f); }; requestAnimationFrame(step); }));
  ft.sort((a, b) => a - b); const p95 = ft[Math.floor(ft.length * .95)]; ok(p95 < 34, `scroll frame time p95 ${p95.toFixed(1)} ms at 4x CPU slowdown (${ft.length} frames)`);
  await cdp.send('Emulation.setCPUThrottlingRate', { rate: 1 });
  // perf overlay
  await p.waitForSelector('#perfhud'); const hud = await p.$eval('#perfhud', (e) => e.textContent); ok(/fps/.test(hud) && /p95/.test(hud) && /longtasks/.test(hud), 'perf overlay (?perf=1) shows fps, frame p95, long tasks: ' + hud.replace(/\n/g, ' ').slice(0, 90));
  // live batching: scrolled down -> pill, list untouched; at the top -> inserted at once
  await p.evaluate(() => window.scrollTo(0, 400)); const ids0 = await p.$$eval('.hrow', (e) => e.map((x) => x.getAttribute('href')));
  const fin = () => p.evaluate(async (port) => { const r = await fetch(`http://127.0.0.1:${port}/__test/start`, { method: 'POST' }).then((x) => x.json()); await fetch(`http://127.0.0.1:${port}/__test/finish?id=${r.id}`, { method: 'POST' }); return r.id; }, env.mockPort);
  const id1 = await fin(); await p.waitForSelector('#newpill:not([hidden])', { timeout: 20000 });
  ok((await p.$$eval('.hrow', (e) => e.map((x) => x.getAttribute('href')))).join() === ids0.join(), 'scrolled down: list not touched, pill: ' + await p.$eval('#newpill', (e) => e.textContent));
  await p.click('#newpill'); await p.waitForFunction((id) => document.querySelector('.hrow').getAttribute('href').includes(id), id1);
  ok(await p.$eval('#newpill', (e) => e.hidden) && await p.evaluate(() => scrollY) < 5, 'pill click: new match inserted on top, pill gone, scrolled to top');
  const id2 = await fin(); await p.waitForFunction((id) => document.querySelector('.hrow').getAttribute('href').includes(id), id2, { timeout: 20000 });
  ok(await p.$eval('#newpill', (e) => e.hidden), 'at the top a live match is inserted at once (no pill)');
  // the event filter: only battles with that event, kept in the address; no Finish filter (this game has no time up)
  const total = () => p.$eval('.pager', (e) => parseInt(e.textContent.replace('Prev', ''), 10)), all = await total();
  ok(!(await p.$('select[aria-label="Finish"]')), 'no Finish filter');
  await p.selectOption('select[aria-label="Event"]', 'exb_start'); await p.waitForFunction((n) => parseInt(document.querySelector('.pager').textContent.replace('Prev', ''), 10) !== n, all);
  const want = await p.evaluate(async (port) => (await fetch(`http://127.0.0.1:${port}/api/matches?limit=500`).then((r) => r.json())).matches.filter((m) => m.event_kinds.includes('exb_start')).length, env.mockPort);
  ok(await total() === want && want > 0 && want < all, `EX Burst filter: ${want} of ${all} battles`); ok(/event=exb_start/.test(p.url()), 'the filter is in the address');
  ok(p.errs.length === 0, 'no page errors ' + p.errs.join('|'));
  await shot(p, 's8_history_phone'); await p.context().close();
} finally { await env.stop(); }
console.log(fail ? 'FAILED ' + fail : 'ALL OK'); process.exit(fail ? 1 : 0);
