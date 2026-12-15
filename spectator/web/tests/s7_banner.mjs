// "No disc loaded" banner: shown after the restore attempt, hidden by Not now (session) / an older Don't show again (localStorage) / a loaded disc; opens the ISO popup. Screenshots desktop + phone.
import { start, page, shot } from './lib2.mjs';
const env = await start(); let fail = 0;
const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
try {
  const p = await page(env, { w: 1280, h: 800, banner: true });
  await p.goto(env.url); await p.waitForSelector('#iso-banner:not([hidden])');
  ok(true, 'banner shown without a disc');
  await shot(p, 's7_banner_desktop');
  await p.click('#iso-banner-load'); await p.waitForSelector('#iso-help'); ok(true, 'Load your game disc opens the Game ISO popup'); await p.click('#iso-notnow');
  await p.click('#iso-banner-no'); ok(await p.$eval('#iso-banner', (e) => e.hidden), 'Not now hides it');
  await p.reload(); await p.waitForSelector('#app header'); await p.waitForFunction(() => window.__spectator.isoState.restored);
  ok(await p.$eval('#iso-banner', (e) => e.hidden), 'still hidden after reload in the same session (sessionStorage)');
  const q = await page(env, { w: 390, h: 844, mobile: true, banner: true });
  await q.goto(env.url + '#/history'); await q.waitForSelector('#iso-banner:not([hidden])'); await q.waitForSelector('.hrow');
  const box = await q.$eval('#iso-banner', (e) => { const r = e.getBoundingClientRect(); return [r.height, e.scrollWidth <= e.clientWidth]; });
  ok(box[0] < 60, 'compact on phones (' + box[0] + ' px)'); await shot(q, 's7_banner_phone');
  // (15 Dec: the banner matches the homepage's, without "Don't show again"; the choice an older version stored is still honoured)
  await q.evaluate(() => localStorage.setItem('dissidia-isobanner-never', '1'));
  await q.reload(); await q.waitForFunction(() => window.__spectator.isoState.restored);
  ok(await q.$eval('#iso-banner', (e) => e.hidden), "an older Don't show again (localStorage) is still honoured");
  await q.evaluate(() => { localStorage.removeItem('dissidia-isobanner-never'); sessionStorage.clear(); });
  await q.reload(); await q.waitForSelector('#iso-banner:not([hidden])');
  await q.evaluate(() => { const s = window.__spectator.isoState; s.ready = true; s.emit(); });
  ok(await q.$eval('#iso-banner', (e) => e.hidden), 'hidden as soon as a disc is loaded');
  await p.close();
} finally { await env.stop(); }
console.log(fail ? 'FAILED ' + fail : 'ALL OK'); process.exit(fail ? 1 : 0);
