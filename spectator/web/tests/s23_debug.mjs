// Debug page "EX Bursts": every character's burst (and any move or projectile) as a small local replay in the real viewer.   [ISO=<disc.iso>] node tests/s23_debug.mjs
import assert from 'node:assert/strict'; import { Session } from '../src/session.js'; import { burstReplay, moveReplay, shotReplay, burstScripts } from '../src/debug/burstreplay.js'; import { CHARS } from '../src/protocol.js';
const ids = Object.keys(CHARS).map(Number);
for (const id of ids) {   // without a disc: the plain order, a full burst window with hits, back on the stage at the end
  const r = burstReplay(id, id === 1 ? 2 : 1, burstScripts(null)), S = new Session(r.match); S.load(r.frames); const w = S.bursts[0];
  assert.equal(S.bursts.length, 1); assert.ok(w.t1 > w.t0 + 5, 'length'); assert.ok(S.sample(w.t1 - .1).cine.hits > 3); assert.equal(r.match.fighters[0].charId, id); assert.ok(r.marks.length >= 5 && r.marks.every((m, i) => !i || m.t > r.marks[i - 1].t));
}
{ const r = burstReplay(32, 1, burstScripts(null, null, 32)), S = new Session(r.match); S.load(r.frames);   // Feral Chaos: Regnum Dei, the battlefield, Nexus Ultimus
  assert.equal(S.bursts.length, 2); const f = S.fieldAt(S.bursts[0].t1 + 1); assert.ok(f && f.a === 0 && f.b === 1); assert.ok(S.bursts[1].t0 - S.bursts[0].t1 > 3); assert.equal(S.fieldAt(S.bursts[1].t1 + .1), null); }
{ const r = moveReplay(31, 1, 10000, 60); assert.ok(r.frames.some((f) => f.fighters[0].script === 10000)); const s = shotReplay(16, 1, 471); assert.ok(s.frames.some((f) => f.ents.some((e) => e.type === 471 && e.kind === 1 && e.owner === 0))); }
const ISO = process.env.ISO; const { start, page, shot } = await import('./lib2.mjs'), { loadIso, wait } = await import('./lib3.mjs'); const env = await start();
try {
  const p = await page(env, { w: 1440, h: 900 }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ quality: 'high', fx: 'full' })));   // (automatic quality drops under load and hides effects)
  await p.goto(env.url + '#/debug/bursts?char=16'); await p.waitForSelector('#eb-char'); await p.waitForSelector('.stage[data-viewer]', { timeout: 120000 });
  const H = (f, a) => p.evaluate(([f, a]) => window.__dbgBursts[f](a), [f, a]);
  assert.equal(await p.$$eval('#eb-char option', (o) => o.length), ids.length); assert.equal((await H('state')).char, 16);
  await p.click('#eb-next'); await p.waitForFunction(() => window.__dbgBursts.state().char === 17 && window.__dbgBursts.state().ready); assert.match(await p.evaluate(() => location.hash), /char=17/); await p.click('#eb-prev'); await p.waitForFunction(() => window.__dbgBursts.state().char === 16 && window.__dbgBursts.state().ready);
  // play all: the end of one starts the next
  await p.check('#eb-all'); await H('seekEnd'); await p.waitForFunction(() => window.__dbgBursts.state().char === 17, null, { timeout: 60000 }); await p.uncheck('#eb-all');
  if (ISO) {
    await loadIso(p, ISO); const bad = [];
    await p.waitForFunction(() => { const s = window.__spectator.isoState, idle = !s.busy && !(s.progress >= 0); window.__idle = idle ? window.__idle || Date.now() : 0; return idle && Date.now() - window.__idle > 4000; }, null, { timeout: 300000, polling: 250 });   // saving the disc's files reloads the models once more
    for (const id of ids) {
      await H('set', { char: id, kind: 'burst' }); if (id !== 33) await p.waitForFunction(() => window.__dbgBursts.state().disc, null, { timeout: 60000 });
      const st = await H('state'), seen = { own: 0, cam: 0, fx: 0, victim: 0 };
      for (const m of st.marks.filter((m) => m.script < 8600)) for (const k of [.3, .6]) { await H('seek', m.t + m.len * k); await p.waitForFunction(() => window.__dbgBursts.state().disc || window.__dbgBursts.state().char === 33); await wait(p, 250); const s = await H('state'); seen.own += s.own; seen.cam += s.cam; seen.fx += s.fx > 0; }
      console.log(id, st.name, st.marks.map((m) => m.script).join(), JSON.stringify(seen)); if (id !== 33 && (!seen.own || !seen.cam || !seen.fx)) bad.push(id + JSON.stringify(seen));
      if (process.env.SHOTS) { await H('seek', st.marks[Math.max(1, st.marks.length - 2)].t + 1); await wait(p, 400); await shot(p, 's23_debug_' + id); }
    }
    assert.deepEqual(bad, []);
    await H('set', { char: 31, kind: 'move', id: 10000 }); assert.ok((await H('state')).ready); await H('set', { char: 16, kind: 'shot' }); const s = await H('state'); assert.ok(s.ids > 5); await H('seek', 1.6); await wait(p, 500); assert.ok((await H('state')).fx > 0, 'a projectile is drawn');
  }
  assert.deepEqual(p.errs, []);
} finally { await env.stop(); }
console.log('s23_debug ok'); process.exit(0);
