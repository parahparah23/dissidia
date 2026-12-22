// BREAK label follows the game's own break state: on from the break until it is finished (the stream's broken flag),
// never dropping early while BRV is still low. REPLAY=<replay json of a real match with a break>. Desktop + phone,
// screenshots in $SHOTS.
import { start, page, shot } from './lib2.mjs';
const REPLAY = process.env.REPLAY; if (!REPLAY) { console.error('Set REPLAY=...'); process.exit(2); }
const env = await start(); let fails = 0; const ok = (c, m) => { if (!c) { fails++; console.log('FAIL', m); } else console.log('ok  ', m); };
try {
  for (const [name, w, h, mobile] of [['desktop', 1280, 760, false], ['phone', 412, 880, true]]) {
    const p = await page(env, { w, h, mobile }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '2d', fx: 'off' })));
    await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' }); await p.setInputFiles('#replay-file', REPLAY);
    await p.waitForSelector('.stage[data-viewer]', { timeout: 90000 }); await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100, null, { timeout: 90000 });
    const span = await p.evaluate(() => { const fr = window.__spectator.view.session.frames; let slot = -1, t0 = 0, t1 = 0; fr.forEach((f) => f.fighters.forEach((s, i) => { if (s.broken && slot < 0) { slot = i; t0 = f.t; } })); if (slot < 0) return null;
      for (const f of fr) if (f.t > t0 && !f.fighters[slot].broken) { t1 = f.t; break; } const base = window.__spectator.view.match.fighters[slot].brvMax; return { slot, t0, t1, base, n: fr.length }; });
    ok(!!span && span.t1 > span.t0 + 3, `${name}: the stream has a break that lasts (${span && (span.t1 - span.t0).toFixed(1)} s)`); if (!span) break;
    await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.syncPlay && v.syncPlay(); });
    for (const [label, t, want] of [['just broken', span.t0 + 0.2, true], ['mid break', (span.t0 + span.t1) / 2, true], ['just before the end', span.t1 - 0.25, true], ['after the break', span.t1 + 0.6, false]]) {
      await p.evaluate((t) => window.__spectator.view.session.seek(t), t); await p.evaluate(() => new Promise((r) => setTimeout(r, 700)));
      const r = await p.evaluate((slot) => { const pl = window.__spectator.view.hud.plates[slot]; const s = window.__spectator.view.session.sample(); return { cls: pl.el.className, tag: getComputedStyle(pl.breakTag).display, brv: Math.round(s.fighters[slot].brv) }; }, span.slot);
      ok((r.tag === 'block') === want, `${name}: ${label}: BREAK label ${want ? 'shown' : 'hidden'} (BRV ${r.brv}, base ${span.base})`);
      if (label !== 'just broken') await shot(p, `s5_break_${name}_${label.replace(/ /g, '_')}`);
    }
    await p.context().close();
  }
  console.log(fails ? `${fails} FAILED` : 'all break label checks passed'); process.exitCode = fails ? 1 : 0;
} finally { await env.stop(); }
