// Multi-kills (refs #179): match 8's REAL tick 688 (two KOs by Lightning in one tick; fixture
// tests/fixtures/multiko_match8.json, names replaced) must give BOTH KOs a log row, both fighters their effects / HUD
// flash, and ONE "DOUBLE KO" presentation (banner with both victims, camera hint, summary log row).
// different attackers (both shown, staggered, no multi title), a resend. Replay seek: no old banners, seeking to just before plays them.   node tests/s20_multiko.mjs   (screenshots in shots/)
import fs from 'node:fs';
import { parseReplay } from '../src/protocol.js';
import { Session } from '../src/session.js';
import { LogModel } from '../src/ui/eventlog.js';
import { annotateKos, multiTitle } from '../src/fx/multiko.js';
let fail = 0; const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
const fx = JSON.parse(fs.readFileSync(new URL('./fixtures/multiko_match8.json', import.meta.url), 'utf8'));
const wire = { format: 'dissidia-spectator-replay', version: 1, match: fx.match, frames: fx.frames };

// ---- data: the real tick
{
  const r = parseReplay(JSON.parse(JSON.stringify(wire))), s = new Session(r.match); s.load(r.frames);
  const kos = s.eventLog.filter((e) => e.k === 'ko');
  ok(kos.length === 2 && kos.some((e) => e.dst === 0) && kos.some((e) => e.dst === 3) && kos.every((e) => e.src === 1), 'real t=688: both KOs reach the session (Golbez fid 0, Cloud fid 3, by fid 1)');
  const lead = kos.filter((e) => e.multi), mem = kos.filter((e) => e.member);
  ok(lead.length === 1 && mem.length === 1 && lead[0].multi.n === 2 && lead[0].multi.title === 'DOUBLE KO' && lead[0].multi.victims.join() === '0,3' && lead[0].multi.att === 1, 'one double-KO presentation event (both victims), the other KO is a member');
  const m = new LogModel(r.match); m.sync(s.eventLog, 99);
  const rows = m.entries.filter((e) => e.kind === 'ko'), sum = m.entries.filter((e) => e.kind === 'multiko');
  ok(rows.length === 2 && new Set(rows.map((e) => e.dst)).size === 2 && sum.length === 1 && sum[0].title === 'DOUBLE KO' && sum[0].src === 1, 'log: one row per KO plus one DOUBLE KO summary row');
}
// ---- synthetic grouping
const run = (specs) => { const log = []; let n = 0; const out = []; for (const [t, ...kos] of specs) { const ev = kos.map(([src, dst]) => ({ k: 'ko', src, dst })); annotateKos(ev, log, t); ev.forEach((e) => { e.t = t; log.push(e); out.push(e); }); n++; } return out; };
{
  let e = run([[10, [0, 1], [0, 2], [0, 3]]]);
  ok(e[2].multi && e[2].multi.n === 3 && e[2].multi.title === 'TRIPLE KO' && e[2].multi.tier === 3 && e[0].member && e[1].member && !e[0].multi && !e[1].multi, 'three KOs by one attacker in one tick: one TRIPLE KO, two members');
  e = run([[10, [0, 1]], [11.2, [0, 2]], [12.4, [0, 3]]]);
  ok(!e[0].multi && e[1].multi && e[1].multi.n === 2 && e[2].multi && e[2].multi.n === 3 && e[2].multi.victims.join() === '1,2,3', 'chained KOs (gap 1.2 s each): double, then upgraded to triple');
  e = run([[10, [0, 1]], [12.0, [0, 2]]]);
  ok(e.every((x) => !x.multi && !x.member), 'KOs 2.0 s apart are not a multi-kill');
  e = run([[10, [0, 1], [4, 2]]]);
  ok(e.every((x) => !x.multi && !x.member), 'simultaneous KOs by different attackers: no multi title, none suppressed');
  e = run([[10, [0, 1], [0, 2]], [10.5, [0, 1]]]);
  ok(!e[2].multi && !e[2].member, 'a resend of a KO already seen does not start a group');
  e = run([[10, [-1, 1], [-1, 2]]]);
  ok(e.every((x) => !x.multi && !x.member), 'unknown attackers never group');
  e = run([[10, [0, 1], [0, 2], [0, 3], [0, 4]]]);
  ok(e[3].multi.title === 'QUADRA KO' && multiTitle(5) === 'PENTA KO', 'four = QUADRA KO');
}
// ---- the app
const { start, openReplay, prepare, settle, SIZES, shot } = await import('./layout_lib.mjs');
const env = await start();
const T0 = 688 / 30;   // the KO tick, seconds
const open = async (size, view, { reduced = false, quality = null } = {}) => {
  const p = await env.browser.newContext({ viewport: { width: size.w, height: size.h }, reducedMotion: reduced ? 'reduce' : 'no-preference', ...(size.mobile ? { isMobile: true, hasTouch: true, deviceScaleFactor: 2 } : {}) }).then((c) => c.newPage());
  p.errs = []; p.on('pageerror', (e) => p.errs.push(e.message));
  await p.addInitScript(([v, q]) => { localStorage.setItem('dissidia-isobanner-never', '1'); localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: v, fx: 'full', ...(q ? { quality: q } : {}) })); }, [view, quality]);
  await p.goto(env.url); await p.waitForSelector('.mcard');
  await p.evaluate(async (rep) => { const mm = await import('/src/memory.js'), pr = await import('/src/protocol.js'); mm.memory.file = { ...pr.parseReplay(rep), name: 'x.json' }; location.hash = '#/file'; }, wire);
  await p.waitForSelector(`.stage[data-viewer="${view}"]`, { timeout: 90000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 50, null, { timeout: 90000 });
  await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.session.seek(v.session.tMin + 1); });
  return p;
};
/** record the HUD flashes and the banner titles from now on */
const spy = (p) => p.evaluate(() => { const v = window.__spectator.view; const add = v.fx.add.bind(v.fx); v.fx.add = (el, ms) => add(el, ms * 40); /* test: effects stay up while the page is inspected */ window.__flash = []; window.__titles = []; const f = v.hud.flash.bind(v.hud); v.hud.flash = (i, k) => { window.__flash.push(i); f(i, k); };
  new MutationObserver((ms) => ms.forEach((m) => m.addedNodes.forEach((n) => { if (n.classList && n.classList.contains('fx-banner')) window.__titles.push(n.textContent); if (n.classList && n.classList.contains('fx-mk')) window.__titles.push(n.querySelector('.mk-title').textContent); })))
    .observe(v.stage.querySelector('.fx-top'), { childList: true }); });
/** freeze the presentation for inspection: no fade-out, camera hint kept, clock paused */
const hold = (p) => p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; if (v.viewer._ko) v.viewer._ko.ms = 1e9; v.fx.mk && (v.fx.mk.until = 1e15);
  if (!document.getElementById('__hold')) document.head.insertAdjacentHTML('beforeend', '<style id="__hold">.fx-mk { animation: none !important; opacity: 1 !important; }</style>'); });
const play = (p, t) => p.evaluate((t) => { const s = window.__spectator.view.session; s.paused = true; s.ended = false; s.seek(t); s.paused = false; window.__spectator.view.syncPlay && window.__spectator.view.syncPlay(); }, t);
try {
  for (const view of ['3d', '2d']) {
    const p = await open({ w: 1280, h: 720 }, view);
    await spy(p);
    await play(p, T0 - 0.4);
    await p.waitForSelector('.fx-mk .mk-title', { timeout: 20000 }); await hold(p);
    const d = await p.evaluate(() => { const b = document.querySelector('.fx-mk'); return { n: document.querySelectorAll('.fx-mk').length, title: b.querySelector('.mk-title').textContent, vics: [...b.querySelectorAll('.mk-v b')].map((x) => x.textContent), by: b.querySelector('.mk-by b').textContent, banners: document.querySelectorAll('.fx-banner').length }; });
    ok(d.n === 1 && d.title === 'DOUBLE KO' && d.vics.length === 2 && d.banners === 0, `${view}: one DOUBLE KO presentation naming both victims (${d.vics.join(' + ')} by ${d.by}), no extra K.O. banner`);
    await p.waitForFunction(() => window.__flash.includes(0) && window.__flash.includes(3));
    ok(true, `${view}: both victims' HUD cards flashed`);
    await p.waitForFunction(() => { const v = window.__spectator.view.viewer; return v && v._ko ? (v._koK || 0) > 0.5 : false; }, null, { timeout: 8000 }); ok(true, `${view}: the camera hint is applied (both victims framed)`);
    ok(await p.evaluate(() => window.__spectator.view.session.scaleTarget < 0.5), `${view}: combined slow motion on`); await settle(p, 70);
    await shot(p, `multiko_double_${view}`);
    // log rows
    const rows = await p.evaluate(() => [...document.querySelectorAll('.lg-row')].filter((r) => /K\.O\.|KO/.test(r.textContent)).map((r) => r.dataset.kind));
    ok(rows.filter((k) => k === 'ko').length === 2 && rows.filter((k) => k === 'multiko').length === 1, `${view}: log rows ${rows}`);
    // layout: the band stays clear of the HUD cards / clock
    const hit = await p.evaluate(() => { const b = document.querySelector('.fx-mk .mk-band').getBoundingClientRect(), bad = []; for (const el of document.querySelectorAll('.rp, .hud-clock, .hud-sbrv')) { const r = el.getBoundingClientRect(); if (r.width && b.left < r.right - 1 && b.right > r.left + 1 && b.top < r.bottom - 1 && b.bottom > r.top + 1 && getComputedStyle(el).visibility !== 'hidden') bad.push(el.className); } return bad; });
    ok(hit.length === 0, `${view}: DOUBLE KO band does not overlap the HUD ${hit}`);
    // seek away: nothing replays, nothing stays
    await p.evaluate(() => window.__spectator.view.session.seek(35));
    ok(await p.evaluate(() => document.querySelectorAll('.fx-mk, .fx-banner').length === 0), `${view}: a seek clears the banner`);
    await p.evaluate(() => { window.__titles.length = 0; });
    await settle(p, 30); ok(await p.evaluate(() => window.__titles.length === 0), `${view}: seeking past the KO does not play it`);
    await play(p, T0 - 0.3); await p.waitForSelector('.fx-mk .mk-title', { timeout: 20000 }); ok(true, `${view}: seeking to just before plays the double KO again`);
    p.errs.length ? ok(false, 'page errors ' + p.errs) : ok(true, `${view}: no page errors`);
    // synthetic triple (the same tick's events pushed through the viewer's session)
    await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.session.seek(v.session.tMin + 1); });
    await p.evaluate(() => { const s = window.__spectator.view.session; s.emit({ k: 'ko', src: 1, dst: 0, member: true }); s.emit({ k: 'ko', src: 1, dst: 3, member: true }); s.emit({ k: 'ko', src: 1, dst: 2, multi: { n: 3, victims: [0, 3, 2], att: 1, tier: 3, title: 'TRIPLE KO' } }); });
    await p.waitForSelector('.fx-mk.t3 .mk-title'); await hold(p);
    await p.waitForFunction(() => (window.__spectator.view.viewer._koK || 0) > 0.6, null, { timeout: 8000 });
    await settle(p, 70); await shot(p, `multiko_triple_${view}`);
    ok(await p.evaluate(() => document.querySelector('.fx-mk .mk-title').textContent === 'TRIPLE KO' && document.querySelectorAll('.fx-mk .mk-v').length === 3), `${view}: triple KO presentation`);
    // different attackers: two banners one after the other
    await p.evaluate(() => { window.__spectator.view.fx.clear(); window.__titles.length = 0; const s = window.__spectator.view.session; s.emit({ k: 'ko', src: 1, dst: 0 }); s.emit({ k: 'ko', src: 2, dst: 3 }); });
    await p.waitForFunction(() => window.__titles.length >= 2, null, { timeout: 8000 });
    ok(await p.evaluate(() => window.__titles.every((t) => /K\.O\./.test(t) && !/DOUBLE/.test(t)) && !document.querySelector('.fx-mk') && window.__flash.slice(-2).sort().join() === '0,3'), `${view}: simultaneous KOs by different attackers: two staggered K.O. banners, both HUD flashes`);
    await p.context().close();
  }
  // reduced motion: calm
  { const p = await open({ w: 1280, h: 720 }, '3d', { reduced: true }); await play(p, T0 - 0.4); await p.waitForSelector('.fx-mk .mk-title', { timeout: 20000 });
    ok(await p.evaluate(() => { const v = window.__spectator.view; return !document.querySelector('.mk-rays') && v.session.scaleTarget === 1 && (!v.viewer._ko || v.viewer._ko.calm) && v.stage.classList.contains('calm'); }), 'reduced motion: banner only (no rays, no slow-mo, no camera move)'); await p.context().close(); }
  // quality Low: simplified (no rays, no link lines)
  { const p = await open({ w: 1280, h: 720 }, '2d', { quality: 'low' }); await play(p, T0 - 0.4); await p.waitForSelector('.fx-mk .mk-title', { timeout: 20000 });
    ok(await p.evaluate(() => !document.querySelector('.mk-rays') && !document.querySelector('.fx-mk-links') && document.querySelector('.fx-mk').classList.contains('low')), 'quality Low: simplified presentation'); await p.context().close(); }
  // phones: landscape + portrait, double and triple do not cover the HUD
  for (const [name, size] of [['phone-wide-landscape', SIZES['phone-wide-landscape']], ['phone-portrait', SIZES['phone-portrait']]]) {
    const p = await open(size, '3d'); await spy(p); await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; if (v.setFs) { /* keep inline */ } });
    await play(p, T0 - 0.4); await p.waitForSelector('.fx-mk .mk-title', { timeout: 20000 }); await hold(p); await p.waitForFunction(() => (window.__spectator.view.viewer._koK || 0) > 0.5); await settle(p, 70); await shot(p, `multiko_double_${name}`);
    const hit = await p.evaluate(() => { const b = document.querySelector('.fx-mk .mk-band').getBoundingClientRect(), st = document.querySelector('.stage').getBoundingClientRect(), bad = []; for (const el of document.querySelectorAll('.rp, .hud-clock, .hud-sbrv')) { const r = el.getBoundingClientRect(); if (r.width && b.left < r.right - 1 && b.right > r.left + 1 && b.top < r.bottom - 1 && b.bottom > r.top + 1) bad.push(el.className); } return { bad, inside: b.top >= st.top - 1 && b.bottom <= st.bottom + 1 }; });
    ok(hit.bad.length === 0 && hit.inside, `${name}: double KO band inside the stage, clear of the HUD ${hit.bad}`);
    await p.evaluate(() => { const v = window.__spectator.view; v.fx.clear(); const s = v.session; s.emit({ k: 'ko', src: 1, dst: 0, member: true }); s.emit({ k: 'ko', src: 1, dst: 3, member: true }); s.emit({ k: 'ko', src: 1, dst: 2, multi: { n: 3, victims: [0, 3, 2], att: 1, tier: 3, title: 'TRIPLE KO' } }); });
    await p.waitForSelector('.fx-mk.t3 .mk-title'); await hold(p); await settle(p, 70); await shot(p, `multiko_triple_${name}`);
    const h3 = await p.evaluate(() => { const b = document.querySelector('.fx-mk .mk-band').getBoundingClientRect(), st = document.querySelector('.stage').getBoundingClientRect(), bad = []; for (const el of document.querySelectorAll('.rp, .hud-clock, .hud-sbrv')) { const r = el.getBoundingClientRect(); if (r.width && b.left < r.right - 1 && b.right > r.left + 1 && b.top < r.bottom - 1 && b.bottom > r.top + 1) bad.push(el.className); } return { bad, inside: b.top >= st.top - 1 && b.bottom <= st.bottom + 1 }; });
    ok(h3.bad.length === 0 && h3.inside, `${name}: triple KO band inside the stage, clear of the HUD ${h3.bad}`);
    await p.context().close();
  }
} finally { await env.stop(); }
console.log(fail ? 'FAILED ' + fail : 'ALL OK'); process.exit(fail ? 1 : 0);
