// Game pictures (src/art.js): stage pictures and fighter faces in the lists, friend-card player icons, select portraits behind the player pages, and the live page with nothing live.
// GitHub is not contacted: every picture request gets a 1x1 stand-in (or fails, for the fallback check).
import { start, page, shot } from './lib2.mjs';
const PNG = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==', 'base64');
const env = await start({ art: true }); let fails = 0; const ok = (c, m) => { console.log((c ? 'PASS ' : 'FAIL ') + m); if (!c) fails++; };
const api = async (u) => (await fetch(`http://127.0.0.1:${env.mockPort}${u}`)).json();
async function open(hash, { broken = false, live = true, w = 1440, h = 900, disc = true, menu = true } = {}) {
  const p = await page(env, { w, h, mobile: w < 700 }); p.asked = [];
  // the game's pictures need the viewer's own disc (src/art.js): a disc record as /watch saves it
  if (disc) await p.addInitScript(() => localStorage.setItem('dissidia-disc', JSON.stringify({ name: 'test.iso', size: 1, id: 't' })));
  await p.route('https://raw.githubusercontent.com/**', (r) => { p.asked.push(r.request().url()); return broken ? r.fulfill({ status: 404 }) : r.fulfill({ status: 200, contentType: 'image/png', body: PNG }); });
  // give every human player of the mock a friend-card icon, as a game that sends one would
  await p.route('**/api/**', async (r) => {
    if (!live && /\/api\/live(\?|$)/.test(r.request().url())) return r.fulfill({ json: { matches: [] } });
    const res = await r.fetch(); let j; try { j = await res.json(); } catch { return r.fulfill({ response: res }); }
    const walk = (o) => { if (!o || typeof o !== 'object') return; if (Array.isArray(o.players)) o.players.forEach((x) => { if (x && typeof x === 'object') x.icon = 5; }); Object.values(o).forEach(walk); if (o.top_costume !== undefined) Object.assign(o, { icon: 5, msg: 'Sweet Meats', play_s: 840885 }); };
    walk(j); return r.fulfill({ response: res, json: j });
  });
  if (!live) await p.routeWebSocket(/\/ws\/lobby/, () => {});
  await p.goto(env.url + hash);
  // the select-screen pictures as a disc leaves them in this browser (src/menuart.js: IndexedDB 'dissidia-art'): 1x1 stand-ins, then a reload picks them up
  if (disc && menu) {
    await p.evaluate(async (b64) => { const blob = await (await fetch('data:image/png;base64,' + b64)).blob(); const keys = [];
      for (let c = 1; c <= 32; c++) if (c !== 23) keys.push('portrait/' + c, 'face/' + c, 'strip/' + c);
      for (const s of ['1', '2', '3', '4', '5', '6', '7', '8', '9', 'x', '11', '12', '13']) keys.push('logo/' + s + '/w', 'logo/' + s + '/d');
      keys.push('v/2');
      await new Promise((res, rej) => { const r = indexedDB.open('dissidia-art', 1); r.onupgradeneeded = () => r.result.createObjectStore('img');
        r.onsuccess = () => { const t = r.result.transaction('img', 'readwrite'); keys.forEach((k) => t.objectStore('img').put(blob, k)); t.oncomplete = () => { r.result.close(); res(); }; t.onerror = rej; }; r.onerror = rej; });
    }, PNG.toString('base64'));
    await p.reload();
  }
  return p;
}
try {
  // no disc: original art only (stand-in figures behind the pages), nothing from the packs, no pack credit
  let p = await open('#/players', { disc: false }); await p.waitForSelector('.bg-art img.bg-standin'); await p.waitForSelector('.pr-name');
  ok(p.asked.length === 0, 'no disc: no picture is asked from GitHub (' + p.asked.length + ')');
  ok(await p.$eval('.bg-art img', (e) => /\/fighters\/\d+\.webp$/.test(e.src)), 'no disc: the stand-in figures are behind the page');
  await shot(p, 'art_nodisc_players'); await p.context().close();
  p = await open('#/history'); await p.waitForSelector('.hrow .stage-art');
  ok((await p.$$('.hrow .stage-art')).length > 0, 'history rows have the stage picture');
  ok((await p.$$('.hrow img.picon')).length > 0, "history rows show the players' icons");
  await p.waitForSelector('.hrow .ci-s[data-icon="hd"] img'); ok(true, 'fighter faces without a disc');
  ok(p.asked.every((u) => /\/schindlershadow\/dissidia-hd-textures\/[0-9a-f]{40}\//.test(u)), 'pictures from GitHub come only from our upscales, at a pinned commit (the fighters are from the disc)');
  await p.context().close();
  p = await open('#/history', { w: 390, h: 800 }); await p.waitForSelector('.hrow .stage-art');
  ok(await p.$eval('.hrow .ci-s img', (e) => e.getBoundingClientRect().width > 10), 'phone: the faces are shown in the list');
  await shot(p, 'art_history_phone'); await p.context().close();
  p = await open('#/history', { broken: true }); await p.waitForSelector('.hrow'); await p.waitForFunction(() => !document.querySelector('.hrow .stage-art, .hrow img.picon'));
  ok(true, 'a picture that cannot be loaded leaves nothing behind'); await p.context().close();
  const pl = (await api('/api/players?limit=1')).players[0];
  p = await open('#/player/' + encodeURIComponent(pl.id || pl.name)); await p.waitForSelector('.bg-art img'); await p.waitForSelector('.pl-title img.picon');
  const card = await p.$eval('.pl-card', (e) => e.textContent);
  ok(card.includes('Sweet Meats') && card.includes('Play time 233 h 34 min'), 'player page: the friend card message and play time (' + card + ')');
  ok(await p.evaluate(() => { const m = document.querySelector('main'); return getComputedStyle(m).zIndex === '0' && getComputedStyle(m).position === 'relative'; }), 'the portraits are painted above the page background, below its content');
  ok(true, 'player page: portraits behind it and the player icon by the name'); await shot(p, 'art_player'); await p.context().close();
  p = await open('#/players'); await p.waitForSelector('.bg-art img'); await p.waitForSelector('.pr-name img.picon');
  ok(true, 'players page: portraits and icons'); await p.context().close();
  p = await open('#/', { live: false }); await p.waitForSelector('.idle .hrow'); await p.waitForSelector('.idle-pick');
  const mid = await p.$eval('.grid > .quiet', (e) => { const a = e.getBoundingClientRect(), b = e.parentElement.getBoundingClientRect(); return Math.abs((a.left + a.right) / 2 - (b.left + b.right) / 2); });
  ok(mid < 2, `the quiet tile is centred (off by ${mid.toFixed(1)} px)`);
  ok((await p.$$('.idle-player')).length > 0, 'nothing live: latest battles, top players and most picked fighters');
  ok((await p.$$('.bg-art')).length === 1 && (await p.$$('.bg-art img')).length === 2, 'nothing live: one backdrop, not one per panel'); await shot(p, 'art_lobby_quiet', { fullPage: true });
  ok(p.errs.length === 0, 'no page errors ' + p.errs.join(';')); await p.context().close();
  p = await open('#/'); await p.waitForSelector('.mcard .stage-art'); ok(await p.$eval('.idle', (e) => e.hidden), 'live cards have the stage picture; no quiet panel while matches are live'); await p.context().close();
  // the series logos, versus strips, match intro, name tags and result lettering
  p = await open('#/history'); await p.waitForSelector('.hrow .series img'); ok(true, 'history: series logos'); await p.context().close();
  p = await open('#/'); await p.waitForSelector('.mcard .mc-vs .strip img'); ok(await p.$$eval('.bg-art img', (e) => e.length) === 2, 'live page: versus strips, and two random portraits behind it');
  for (const w of [1920, 1280, 1000, 901]) {
    await p.setViewportSize({ width: w, height: 900 });
    const gap = await p.$$eval('.bg-art img', (e) => { const [a, b] = e.map((i) => i.getBoundingClientRect()).sort((x, y) => x.left - y.left); return b.left - a.right; });
    ok(gap >= 0 && await p.$$eval('.bg-art', (e) => e.length) === 1, `${w} px wide: the two portraits do not overlap (gap ${gap.toFixed(0)} px)`);
  }
  const hrefs = await p.$$eval('.mcard', (els) => els.map((e) => e.getAttribute('href'))); await p.context().close();
  p = await open(hrefs[0], { w: 390, h: 800 }); await p.waitForSelector('.intro .intro-f');
  const fit = await p.$eval('.intro', (e) => { const a = e.getBoundingClientRect(); return [...e.querySelectorAll('.intro-f')].every((f) => { const b = f.getBoundingClientRect(); return b.left >= a.left - 1 && b.right <= a.right + 1 && b.top >= a.top - 1 && b.bottom <= a.bottom + 1; }); });
  ok(fit, 'match intro: every fighter fits on the stage'); await p.waitForSelector('.intro', { state: 'detached' }); ok(true, 'the intro goes away by itself');
  await p.context().close();
  const sm = (await api('/api/matches?limit=1')).matches[0];
  p = await open('#/match/' + encodeURIComponent(sm.id)); await p.waitForSelector('.wtag img.picon', { state: 'attached', timeout: 60000 }); ok(true, 'name tags over the fighters have the player icon');
  await p.waitForSelector('.rp .fp-names small img.picon', { state: 'attached' }); ok(true, 'and so does the HUD');
  await p.evaluate(() => window.__spectator.view.fx.showResult({ winner: 0, reason: 'ko', duration: 60, stats: [] }, {})); await p.waitForSelector('.result h2 .lt-win img'); ok(await p.$eval('.result h2', (e) => e.textContent) === 'VICTORY', 'result screen: WIN lettering, still read as VICTORY');
  ok(await p.$eval('.result h2', (e) => getComputedStyle(e).backgroundImage === 'none' && getComputedStyle(e).color === 'rgba(0, 0, 0, 0)'), 'the word VICTORY is not painted under the WIN picture');
  ok(p.errs.length === 0, 'no page errors ' + p.errs.join(';')); await p.context().close();
  p = await open('#/players'); await p.waitForSelector('.pod-lt .lt-rank img'); ok(true, 'podium: rank lettering'); await p.context().close();
  // moving between pages never piles backdrops up
  p = await open('#/', { live: false }); const layers = [];
  for (const hash of ['#/history', '#/players', '#/', '#/history?char=13', '#/me', '#/']) { await p.evaluate((x) => { location.hash = x; }, hash); await p.waitForSelector('main .bg-art img', { state: 'attached' }); layers.push(await p.$$eval('.bg-art', (e) => e.length)); }
  ok(layers.every((n) => n === 1), 'one backdrop on every page (' + layers.join() + ')'); await p.context().close();
  // the website's front page: the logo wall and two fighters that do not overlap
  p = await page(env, { w: 1440, h: 900 }); await p.route('https://raw.githubusercontent.com/**', (r) => r.fulfill({ status: 200, contentType: 'image/png', body: PNG }));
  await p.goto(new URL('../../../psprecomp/tools/spectate_server/deploy/homepage/index.html', import.meta.url).href); await p.waitForSelector('.wall .tile img'); await p.waitForSelector('.fighter.r');
  for (const w of [1440, 1000]) {
    await p.setViewportSize({ width: w, height: 900 });
    const gap = await p.evaluate(() => document.querySelector('.fighter.r').getBoundingClientRect().left - document.querySelector('.fighter.l').getBoundingClientRect().right);
    ok(gap >= 0 && await p.$$eval('.fighter', (e) => e.length) === 2, `front page ${w} px: two fighters, no overlap`);
  }
  for (const [w, h] of [[1440, 900], [2560, 1440], [3840, 2160], [3440, 900], [1080, 1920], [412, 915], [915, 412]]) {
    await p.setViewportSize({ width: w, height: h });
    const bare = () => p.evaluate(() => { const bg = document.getElementById('bg'); bg.style.pointerEvents = 'auto'; document.querySelector('main').style.visibility = 'hidden';
      const out = []; for (const x of [2, innerWidth / 2, innerWidth - 3]) for (const y of [2, innerHeight / 2, innerHeight - 3]) if (!document.elementsFromPoint(x, y).some((e) => e.id === 'wall')) out.push(Math.round(x) + ',' + Math.round(y));
      bg.style.pointerEvents = ''; document.querySelector('main').style.visibility = ''; return out.join(' '); });
    await p.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))));   // the page has handled the resize
    const miss = await bare() || await p.evaluate(() => { const w = document.getElementById('wall').offsetWidth; return [...document.querySelectorAll('.row')].some((r) => r.offsetWidth / 2 < w) ? 'a row is shorter than the wall' : ''; }); ok(!miss, `front page ${w} x ${h}: the logo wall covers the whole screen ${miss}`);
  }
  await p.setViewportSize({ width: 1440, height: 900 });
  const at = () => p.$$eval('.row', (r) => r.slice(0, 2).map((e) => e.getBoundingClientRect().left));
  const a0 = await at(); await p.waitForTimeout(1500); const a1 = await at();
  ok(a1[0] < a0[0] && a1[1] > a0[1], 'front page: the logo rows slide, neighbours in opposite directions');
  await p.emulateMedia({ reducedMotion: 'reduce' }); ok(await p.$$eval('.row', (r) => r.every((e) => getComputedStyle(e).animationName === 'none')), 'front page: no motion for visitors who ask for none'); await p.emulateMedia({ reducedMotion: 'no-preference' });
  ok(await p.$eval('.btn.main', (e) => { const r = e.getBoundingClientRect(); return document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2).closest('.btn') === e; }), 'front page: the background does not cover the buttons');
  await p.context().close();
  // names and messages are typed by players: markup in them is shown as text, and long ones do not widen the page
  const EVIL = '<img src=x onerror="window.__xss=1"><script>window.__xss=2</script>', LONG = 'W'.repeat(200);
  for (const [label, hash, text, w] of [['history', '#/history', EVIL, 1440], ['players', '#/players', EVIL, 390], ['player', '#/player/' + encodeURIComponent(pl.id || pl.name), EVIL, 390], ['player, long words', '#/player/' + encodeURIComponent(pl.id || pl.name), LONG, 390], ['quiet lobby', '#/', EVIL, 390]]) {
    p = await page(env, { w, h: 800, mobile: w < 700 }); await p.route('https://raw.githubusercontent.com/**', (r) => r.fulfill({ status: 200, contentType: 'image/png', body: PNG }));
    await p.route('**/api/**', async (r) => {
      if (/\/api\/live(\?|$)/.test(r.request().url())) return r.fulfill({ json: { matches: [] } });
      const res = await r.fetch(); let j; try { j = await res.json(); } catch { return r.fulfill({ response: res }); }
      const walk = (o) => { if (!o || typeof o !== 'object') return; if (typeof o.name === 'string') o.name = text; if (typeof o.player === 'string' && o.player) o.player = text; if (o.top_costume !== undefined) o.msg = text; Object.values(o).forEach(walk); };
      walk(j); return r.fulfill({ response: res, json: j });
    });
    await p.routeWebSocket(/\/ws\/lobby/, () => {});
    await p.goto(env.url + hash); await p.waitForFunction((t) => document.body.textContent.includes(t), text);
    const r = await p.evaluate(() => ({ xss: window.__xss, injected: document.querySelectorAll('img[src="x"], #app script').length, wide: document.documentElement.scrollWidth - innerWidth }));
    ok(!r.xss && !r.injected, `${label}: markup in a name or message stays text`); ok(r.wide <= 1, `${label}: the page is not widened (${r.wide} px)`);
    await p.context().close();
  }
} finally { await env.stop(); }
console.log(fails ? fails + ' FAILED' : 'ALL PASSED'); process.exit(fails ? 1 : 0);
