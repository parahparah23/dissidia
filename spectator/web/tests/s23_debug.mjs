// Debug page "EX Bursts": every character's burst (and any move or projectile) as a small local replay in the real viewer.   [ISO=<disc.iso>] node tests/s23_debug.mjs
import assert from 'node:assert/strict'; import { Session } from '../src/session.js'; import { burstReplay, burstMarks, moveReplay, shotReplay, burstScripts } from '../src/debug/burstreplay.js'; import { CHARS, parseReplay } from '../src/protocol.js';
import { readdirSync, readFileSync } from 'node:fs'; import { gunzipSync } from 'node:zlib';
const ids = Object.keys(CHARS).map(Number);
for (const id of ids) {   // without a disc: the plain order, a full burst window with hits, back on the stage at the end
  const r = burstReplay(id, id === 1 ? 2 : 1, burstScripts(null)), S = new Session(r.match); S.load(r.frames); const w = S.bursts[0];
  assert.equal(S.bursts.length, 1); assert.ok(w.t1 > w.t0 + 5, 'length'); assert.ok(S.sample(w.t1 - .1).cine.hits > 3); assert.equal(r.match.fighters[0].charId, id); assert.ok(r.marks.length >= 5 && r.marks.every((m, i) => !i || m.t > r.marks[i - 1].t));
}
// the recordings of the real game: one burst each (Feral Chaos two, with the battlefield between), each script once unless the game repeats it, nobody's name or message in them
for (const file of readdirSync('public/bursts')) {
  const text = gunzipSync(readFileSync('public/bursts/' + file)).toString(), raw = JSON.parse(text), id = parseInt(file, 10), r = parseReplay(raw), S = new Session(r.match); S.load(r.frames);
  assert.ok(raw.match.fighters.some((f) => f.char === id), file); assert.ok(raw.match.fighters.every((f) => !f.name) && raw.match.players.every((p) => !p.name) && !text.includes('banter'), file + ': private');
  assert.equal(S.bursts.length, id === 32 ? 2 : 1, file); assert.ok(S.bursts.every((w) => !/[?]/.test(w.name)), file + ': the apostrophe of the name'); assert.ok(S.bursts.every((w) => w.t1 != null && w.own0 != null && w.t1 - w.t0 > 5), file); const own = S.bursts[0].a, m = burstMarks(r.frames, own); assert.equal(m[m.length - 1].script, 8600, file);
  if (id === 32) { const f = S.fieldAt(S.bursts[0].t1 + 1); assert.ok(f && f.a === own); assert.ok(S.bursts[1].t0 - S.bursts[0].t1 > 3); assert.equal(S.fieldAt(S.bursts[1].t1 + .1), null); }
  if (id === 5) assert.equal(m.some((x) => x.script === 8103), file.includes('ninja'), file);
}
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
    // Low quality (Auto drops to it on a slow moment and stays there) keeps the burst's effects
    await H('set', { char: 12, kind: 'burst' }); await p.waitForFunction(() => window.__dbgBursts.state().disc); const fxAt = async (q) => { await p.evaluate(async (q) => { const m = await import('/src/settings.js'); m.set({ quality: q }); }, q); const m = (await H('state')).marks.find((x) => x.script === 8500), o = []; for (const k of [.2, .6, .7]) { await H('seek', m.t + m.len * k); await wait(p, 400); o.push((await H('state')).fx); } return o; };
    { const hi = await fxAt('high'), lo = await fxAt('low'); await fxAt('high'); console.log('Kefka high', hi, 'low', lo); assert.ok(lo.every((n, i) => n > hi[i] * .5), 'Low keeps the burst: ' + JSON.stringify([hi, lo])); }
    // the effects the game's code starts, and the blast after the burst
    await H('set', { char: 14, kind: 'burst' }); await p.waitForFunction(() => window.__dbgBursts.state().disc); { const m = (await H('state')).marks, t = (s) => m.find((x) => x.script === s).t, codeAt = async (x) => { await H('seek', x); await wait(p, 400); return (await H('state')).code; };
      assert.deepEqual(await codeAt(t(8101) + 2.1), [36, 37, 38]); assert.ok((await codeAt(t(8102) + .5)).includes(41)); assert.deepEqual(await codeAt(t(8600) + .3), [9002]); assert.deepEqual(await codeAt(t(8000) + .5), []); }
    // an effect on the bone `root` goes with the body, metres away from where the burster stands: Bartz's four elements are around him
    await H('set', { char: 9, kind: 'burst' }); await p.waitForFunction(() => window.__dbgBursts.state().disc); await H('seek', (await H('state')).marks.find((x) => x.script === 8101).t + 1.2); await wait(p, 600);
    { const far = await p.evaluate(() => { const d = window.__dbgBursts.fx(), x = d.list.find((x) => x.recs[0].id === 80), b = x.ctx.poseAt(x.ctx.tick), i = x.ctx.boneIndex(x.recs[0].bone), at = i < 0 ? b.root : b.bones[i]; return Math.abs(at.elements[14] - b.root.elements[14]); }); assert.ok(far > 10, 'on his body, not at the origin: ' + far); }
    // Prishe's orbs hang on their ring until she hits them; Gilgamesh holds his eight swords
    await H('set', { char: 29, kind: 'burst' }); await p.waitForFunction(() => window.__dbgBursts.state().disc); { const m = (await H('state')).marks, t = (s) => m.find((x) => x.script === s).t, orbs = (x) => H('seek', x).then(() => wait(p, 400)).then(() => p.evaluate(() => window.__dbgBursts.fx().list.filter((x) => x.of === 'code' && (x.end == null || x.end > x.ctx.tick)).map((x) => { const e = x.ctx.poseAt(x.ctx.tick).bones; return [x.recs[0].id, e.length ? Math.round(Math.hypot(e[0].elements[12], e[0].elements[14]) * 10) / 10 : 0]; })));
      const ring = await orbs(t(8101) + 1.3); assert.equal(ring.filter((x) => x[0] === 102 && Math.abs(x[1] - 6.4) < .1).length, 5, JSON.stringify(ring)); assert.ok(ring.some((x) => x[0] === 124)); const later = await orbs(t(8105) + .55); assert.equal(later.filter((x) => x[0] === 102).length, 2); assert.equal(later.filter((x) => x[0] === 104).length, 3);
      const end = (await orbs(t(8500) + .6)).map((x) => x[0]); assert.deepEqual(end.sort(), [108, 110, 111, 112, 113, 114]); }
    await H('set', { char: 25, kind: 'burst' }); await p.waitForFunction(() => window.__dbgBursts.state().disc); await H('seek', (await H('state')).marks.find((x) => x.script === 8102).t + .5); await wait(p, 600); assert.equal(await p.evaluate(() => window.__dbgBursts.fx().spawned.live.length), 8);
    await H('set', { char: 31, kind: 'move', id: 10000 }); assert.ok((await H('state')).ready); await H('set', { char: 16, kind: 'shot' }); const s = await H('state'); assert.ok(s.ids > 5); await H('seek', 1.6); await wait(p, 500); assert.ok((await H('state')).fx > 0, 'a projectile is drawn');
  }
  assert.deepEqual(p.errs, []);
} finally { await env.stop(); }
console.log('s23_debug ok'); process.exit(0);
