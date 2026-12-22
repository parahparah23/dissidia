// Screenshots of attacks in REAL replays (JSON from the server's public API): node tests/shots_attacks.mjs REPLAY.json
// [tag]; ISO=/path (read-only, optional) uses the game models. Shoots a few frames before / at each BRV and HP hit.
import { start, page, shot } from './lib.mjs';
import fs from 'node:fs';
const file = process.argv[2], tag = process.argv[3] || 'a'; if (!file) { console.error('usage: shots_attacks.mjs REPLAY.json [tag]'); process.exit(2); }
const iso = process.env.ISO, env = await start();
const wait = (p, ms) => p.evaluate((m) => new Promise((r) => setTimeout(r, m)), ms);
try {
  const p = await page(env, { w: 1280, h: 720 });
  await p.addInitScript((s) => localStorage.setItem('dissidia-spectator-settings', JSON.stringify(s)), { fx: 'full' });
  await p.goto(env.url); await p.waitForSelector('.mcard');
  await p.setInputFiles('#replay-file', file);
  await p.waitForFunction(() => location.hash === '#/file' && window.__spectator.view && window.__spectator.view.viewer && window.__spectator.view.session.frames.length > 100, null, { timeout: 90000 });
  if (iso) {
    await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
    await p.setInputFiles('#__iso', iso);
    await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
    await p.waitForFunction(() => document.querySelector('.stage').dataset.models === 'iso', null, { timeout: 180000 });
  }
  const hits = await p.evaluate(() => { const s = window.__spectator.view.session; return s.eventLog.filter((e) => e.k === 'hit').map((e) => ({ t: e.t, kind: e.kind, src: e.src, dst: e.dst })); });
  console.log('hit events', hits.length, 'hp', hits.filter((h) => h.kind === 'hp').length);
  const pick = [...hits.filter((h) => h.kind === 'hp').slice(0, 3), ...hits.filter((h) => h.kind === 'brv' && h.src >= 0).filter((_, i) => i % 9 === 0).slice(0, 4)];
  let n = 0;
  for (const h of pick) {
    await p.evaluate((t) => { const v = window.__spectator.view; v.session.paused = false; v.session.seek(t); v.session.speed = 0.25; }, h.t - 0.5);
    await wait(p, 2200);
    const el = await p.$('.stage'); const f = `${process.env.SHOTS || 'shots'}/atk_${tag}_${String(++n).padStart(2, '0')}_${h.kind}_t${Math.round(h.t)}.png`; await el.screenshot({ path: f }); console.log('shot', f);
  }
  // motion stats: how many attack frames resolve to a clip with the ISO rigs
  if (iso) console.log('rig misses', await p.evaluate(() => window.__spectator.view.viewer.fighters.map((f) => f.rig && f.rig.misses)));
  console.log(p.errs);
} finally { await env.stop(); }
