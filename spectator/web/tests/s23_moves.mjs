// Weapon trails, casts and contact effects from the disc (view3d/discfx.js). ISO=<disc> RP=<folder of saved replays> node tests/s23_moves.mjs
import assert from 'node:assert/strict'; import path from 'node:path';
import { start } from './lib2.mjs'; import { openReplay, seekTick, loadIso } from './lib3.mjs';
const { ISO, RP } = process.env; if (!ISO || !RP) { console.log('skip s23_moves (set ISO= and RP=)'); process.exit(0); }
const env = await start();
const look = (p) => p.evaluate(() => { const v = window.__spectator.view.viewer, d = v.discfx; return { all: d.list.map((x) => [x.of, x.recs[0].id, x.tick, x.ctx.tick, x.end, x.key].join()), runs: d.list.filter((x) => x.of === 'run').map((x) => ({ i: x.i, id: x.recs[0].id, trail: !!x.trail })), hits: d.list.filter((x) => x.of === 'hit' && x.ctx.tick - x.tick < 9).map((x) => ({ dst: x.dst, foe: x.foe, g: v.fighters[x.dst].group.position.toArray() })), drawn: d.view.fxv ? d.view.fxv.drawn : 0, old: (v._pr || []).length }; });
try {
  // no disc first: the generic move effects; then the disc is loaded in the middle of the match
  const p = await openReplay(env, { replay: path.join(RP, 'rec_s20.json') });
  const at = await p.evaluate(() => { const s = window.__spectator.view.session, r = s.runs.lists[0].concat(s.runs.lists[1]).filter((x) => x.script >= 10000 && x.t1 - x.t0 > .5); const still = (e) => { const a = s.rootAt(e.dst, e.t), b = s.rootAt(e.dst, e.t + .1); return Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z) < 2; }; const hp = s.eventLog.filter((e) => e.k === 'hit' && e.kind === 'hp' && !s.burstAt(e.t) && still(e)); const f = (t) => s.frames.find((x) => x.t >= t).f; return { runs: r.slice(0, 40).map((x) => f(x.t0 + .3)), hp: hp.map((e) => f(e.t + .1)) }; });
  let oldAt = 0; for (const f of at.runs) { await seekTick(p, f, 150); if ((await look(p)).old) { oldAt = f; break; } } assert.ok(oldAt, 'without a disc the generic effects draw');
  await loadIso(p, ISO); await p.waitForFunction(() => { const v = window.__spectator.view.viewer; return v.fighters.every((f) => f.kind === 'iso' && v.discfx.ready(f.f.charId)); }, null, { timeout: 60000 });
  await seekTick(p, oldAt, 400); let a = await look(p); assert.equal(a.old, 0, 'the disc effects replace the generic ones');
  let trail = null; for (const f of at.runs) { await seekTick(p, f, 150); a = await look(p); if (a.runs.some((x) => x.trail) && a.drawn) { trail = { f, a }; break; } } console.log('trail', JSON.stringify(trail)); assert.ok(trail, 'a sword attack shows its trail');
  let hit = 0, on = 0; for (const f of at.hp) { await seekTick(p, f, 150); a = await look(p); if (a.hits.length) hit++; if (a.hits.length && a.hits.every((h) => Math.hypot(h.foe[0] - h.g[0], h.foe[1] - h.g[1], h.foe[2] - h.g[2]) < 2.5)) on++; }
  console.log('hp hits with a contact effect', hit, '/', at.hp.length, 'on the victim', on); assert.ok(hit >= at.hp.length * .5 && hit > 0); assert.ok(on === hit, 'the contact effect is on the victim');
  await seekTick(p, trail.f, 400); a = await look(p); if (a.drawn !== trail.a.drawn) console.log(trail.a.all, a.all); assert.equal(a.drawn, trail.a.drawn, 'the same picture after a seek');
  // a bank that failed keeps the generic effects
  await p.evaluate(() => { const d = window.__spectator.view.viewer.discfx; for (const k of d.banks.keys()) d.banks.set(k, null); }); await seekTick(p, oldAt, 300); assert.ok((await look(p)).old > 0, 'no bank: generic effects');
  assert.deepEqual(p.errs, []); console.log('s23_moves ok');
} finally { await env.stop(); }
process.exit(0);
