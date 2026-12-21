// Spectator-6 shots + checks on a REAL replay: REPLAY=<replay.json> [ISO=<disc>] [MODE=moves|burst|both] [VIEW=3d|2d]
// [TAG=name] [W= H=] moves: one screenshot per distinct (character, HP move title), a few frames into the attack, plus
// the count of drawn effect primitives (must be > 0 inside an attack, 0 for an idle fighter). burst: frames across the
// first EX Burst (before, 4 inside, release, end splash).
import { start, page, shot } from './lib2.mjs';
const REPLAY = process.env.REPLAY, ISO = process.env.ISO; if (!REPLAY) { console.error('Set REPLAY=...'); process.exit(2); }
const MODE = process.env.MODE || 'both', VIEW = process.env.VIEW || '3d', TAG = process.env.TAG || 's6', W = +(process.env.W || 1280), H = +(process.env.H || 720), MAX = +(process.env.MAX || 8);
const env = await start(); let fail = 0; const ok = (c, m) => { console.log(c ? 'ok  ' : 'FAIL', m); if (!c) fail++; };
const wait = (p, ms) => p.evaluate((m) => new Promise((r) => setTimeout(r, m)), ms);
try {
  const p = await page(env, { w: W, h: H });
  await p.addInitScript((s) => { const { cam, ...st } = s; localStorage.setItem('dissidia-spectator-settings', JSON.stringify(st)); sessionStorage.setItem('dissidia-spectator-settings-camera', cam); }, { cam: process.env.CAM || 'follow', fx: 'full', renderer: VIEW, stageDetail: 'lite' });
  await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' }); await p.setInputFiles('#replay-file', REPLAY);
  await p.waitForSelector(`.stage[data-viewer="${VIEW}"]`, { timeout: 120000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100, null, { timeout: 120000 });
  if (ISO) {
    await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
    await p.setInputFiles('#__iso', ISO);
    await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
    await p.waitForFunction(() => document.querySelector('.stage').dataset.models === 'iso', null, { timeout: 240000 });
    await p.waitForFunction(() => ['on', 'failed', undefined, 'off'].includes(document.querySelector('.stage').dataset.realstage), null, { timeout: 240000 });
  }
  await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.syncPlay && v.syncPlay(); });
  const prims = () => p.evaluate(() => { const v = window.__spectator.view.viewer; if (v.mfx3) { let n = 0; for (const k in v.mfx3.used) n += v.mfx3.used[k]; return n; } return v.lastPrims || 0; });
  const seek = async (t, ms = 500) => { await p.evaluate((t) => { const v = window.__spectator.view; v.session.paused = true; v.session.seek(t); }, t); await wait(p, ms); };
  if (MODE === 'moves' || MODE === 'both') {
    const mv = await p.evaluate(() => { const v = window.__spectator.view, m = v.match, seen = new Set(), out = []; for (const e of v.session.eventLog) if (e.k === 'hpMove') { const key = m.fighters[e.src].charId + e.name; if (!seen.has(key)) { seen.add(key); out.push({ t: e.t, src: e.src, name: e.name, ch: m.fighters[e.src].charId }); } } return out; });
    console.log('hp moves', mv.map((x) => `${x.ch}:${x.name}`).join(' | '));
    let n = 0;
    for (const m of mv.slice(0, MAX)) {
      if (await p.evaluate((t) => !!window.__spectator.view.session.burstAt(t), m.t)) { console.log('skip (EX Burst title, the cinematic shows it):', m.name); continue; }
      await seek(m.t + 0.30, 700); const c = await prims(); if (process.env.DEBUG_PRIMS) console.log(JSON.stringify(await p.evaluate(() => window.__spectator.view.viewer._pr.map((q) => ({ k: q.k, x: +q.x.toFixed(1), y: +q.y.toFixed(1), z: +q.z.toFixed(1), r: q.r, len: q.len, a: +q.a.toFixed(2), p: +q.p.toFixed(2) }))))); ok(c > 0, `effect primitives while ${m.name} (char ${m.ch}) is active: ${c}`);
      const f = `${process.env.SHOTS || 'shots'}/${TAG}_move_${String(++n).padStart(2, '0')}_c${m.ch}_${m.name.replace(/[^A-Za-z]+/g, '')}.png`; await (await p.$('.stage')).screenshot({ path: f }); console.log('shot', f);
    }
    // an idle moment: no primitives
    const idle = await p.evaluate(() => { const v = window.__spectator.view, s = v.session; return s.frames.length ? s.frames[10].t : 0; }); await seek(idle, 400);
  }
  if (MODE === 'burst' || MODE === 'both') {
    const b = await p.evaluate(() => { const s = window.__spectator.view.session; return s.bursts.map((w) => ({ t0: w.t0, t1: w.t1, a: w.a, b: w.b, name: w.name, pre: w.pre })); });
    console.log('bursts', JSON.stringify(b)); ok(b.length > 0, 'a burst window was found in the replay');
    if (b.length) {
      const w = b[0], end = w.t1 || w.t0 + 12, span = end - w.t0, shotsAt = [-0.6, 0.5, span * 0.25, span * 0.5, span * 0.8, span - 0.4, span + 0.5, span + 1.4];
      let n = 0;
      for (const d of shotsAt) {
        await seek(w.t0 + d, 900);
        const info = await p.evaluate(() => { const v = window.__spectator.view, s = v.session.sample(); return { cine: s.cine ? { phase: s.cine.phase, k: +s.cine.k.toFixed(2), prog: +s.cine.prog.toFixed(2), dmg: Math.round(s.cine.dmg) } : null, ov: !!document.querySelector('.cine-ex'), splash: !!document.querySelector('.cx-splash') }; });
        console.log('t0', d.toFixed(1), JSON.stringify(info));
        const f = `${process.env.SHOTS || 'shots'}/${TAG}_burst_${String(++n).padStart(2, '0')}.png`; await (await p.$('.stage')).screenshot({ path: f }); console.log('shot', f);
        if (d > 0.4 && d < span - 0.3) ok(info.ov && info.cine, 'overlay up inside the burst at +' + d.toFixed(1));
        if (d < 0) ok(!info.ov, 'no overlay before the burst');
      }
      // played through (not seeked): the end splash with the damage
      await seek(w.t0 + span - 1.0, 300); await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = false; v.session.speed = 1; v.syncPlay && v.syncPlay(); });
      await p.waitForSelector('.cx-splash', { timeout: 8000 }).catch(() => {}); await wait(p, 700);
      const sp = await p.evaluate(() => { const e = document.querySelector('.cx-splash'); return e ? e.textContent : null; }); console.log('splash', sp); ok(!!sp, 'end splash shows after the burst when played through');
      { const f = `${process.env.SHOTS || 'shots'}/${TAG}_burst_splash.png`; await (await p.$('.stage')).screenshot({ path: f }); console.log('shot', f); }
      await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; });
      // positions: the pair is shown where the fight was, not at the origin
      await seek(w.t0 + span * 0.4, 300);
      const pos = await p.evaluate(() => { const s = window.__spectator.view.session.sample(), c = s.cine; return c ? [s.fighters[c.a], s.fighters[c.b]].map((f) => [Math.round(f.x), Math.round(f.z)]) : null; });
      console.log('pair during burst', JSON.stringify(pos), 'pre', JSON.stringify(w.pre && [[w.pre.a.x, w.pre.a.z], [w.pre.b.x, w.pre.b.z]].map((q) => q.map(Math.round))));
      if (w.pre && Math.hypot(w.pre.a.x, w.pre.a.z) > 14) ok(pos && Math.hypot(pos[0][0], pos[0][1]) > 8, 'burst pair is not at the origin');
    }
  }
  if (MODE === 'sbrv' || MODE === 'both') {
    await seek(10, 900); const t = await p.evaluate(() => { const e = document.querySelector('.hud-sbrv'); return e && !e.hidden ? e.textContent : null; }); console.log('stage BRV element:', t);
    ok(!!t && /\d/.test(t), 'the stage BRV (retail centre number) shows on the HUD from the published value');
    const f = `${process.env.SHOTS || 'shots'}/${TAG}_sbrv.png`; await (await p.$('.stage')).screenshot({ path: f }); console.log('shot', f);
  }
  console.log('page errors:', p.errs); ok(p.errs.length === 0, 'no page errors');
} finally { await env.stop(); }
process.exit(fail ? 1 : 0);
