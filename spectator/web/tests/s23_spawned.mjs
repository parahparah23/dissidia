// Aeons and thrown / held weapons from the disc (view3d/spawned.js). ISO=<disc> RP=<folder of saved replays> node tests/s23_spawned.mjs
import assert from 'node:assert/strict'; import path from 'node:path';
import { start } from './lib2.mjs'; import { openReplay, seekTick } from './lib3.mjs';
const { ISO, RP } = process.env; if (!ISO || !RP) { console.log('skip s23_spawned (set ISO= and RP=)'); process.exit(0); }
const env = await start();
const look = (p) => p.evaluate(() => { const v = window.__spectator.view.viewer, sp = v.discfx.spawned; return { live: sp.live.map((x) => [x.stem, x.rig.object.visible, x.rig.object.getWorldPosition(v.tmp.clone()).toArray().map((n) => +n.toFixed(2)), x.rig.mi]), pillars: [...v.entLayer.items.values()].filter((i) => i.e.kind === 3).length, ents: v.session.sample().ents.filter((e) => e.kind === 3).map((e) => [e.id, e.type]), fx: v.discfx.list.filter((x) => x.of === 'spawn').length }; });
const settle = (p) => p.waitForFunction(() => { const v = window.__spectator.view.viewer; return v.discfx.spawned.tables && !v.discfx.spawned.busy; }, null, { timeout: 30000 });
try {
  const p = await openReplay(env, { replay: path.join(RP, 'rp_6.json'), iso: ISO });   // Yuna
  await settle(p); const T = await p.evaluate(() => { const t = window.__spectator.view.viewer.discfx.spawned.tables; return t.rows.map((r) => [r.char, r.stem]); });
  for (let i = 32; i <= 76; i++) assert.equal(T[i][0], 28); for (let i = 15; i <= 22; i++) assert.equal(T[i][0], 25); for (let i = 77; i <= 82; i++) assert.equal(T[i][0], 9);
  for (const f of [850, 1055, 1130, 3790]) { await seekTick(p, f, 300); await settle(p); await seekTick(p, f, 300); const a = await look(p); console.log(f, JSON.stringify(a)); assert.ok(a.live.length && a.live.every((x) => x[1]), 'an aeon stands there'); assert.equal(a.pillars, 0, 'no pillar'); }
  await seekTick(p, 1000, 300); assert.equal((await look(p)).live.filter((x) => x[1]).length, 0, 'gone afterwards'); assert.deepEqual(p.errs, []); await p.close();
  const q = await openReplay(env, { replay: path.join(RP, 'rec_s21.json'), iso: ISO });   // Gilgamesh: a weapon in each hand
  await seekTick(q, 900, 500); await settle(q); await seekTick(q, 900, 500); const g = await look(q); console.log('gilgamesh', JSON.stringify(g)); assert.equal(g.live.length, 2); assert.equal(g.pillars, 0);
  const near = await q.evaluate(() => { const v = window.__spectator.view.viewer, i = v.match.fighters.findIndex((f) => f.charId === 25), c = v.fighters[i].group.position; return v.discfx.spawned.live.map((x) => x.rig.object.getWorldPosition(v.tmp.clone()).distanceTo(c)); }); assert.ok(near.every((d) => d < 3), 'in his hands ' + near);
  assert.deepEqual(q.errs, []); await q.close();
  // a saved copy without the models: the stand-ins stay
  const cut = async (x) => { const n = await x.evaluate(async () => { const { ISO, dhash } = await import('/src/iso/isofs.js'), { extractGroups } = await import('/src/iso/extract_manifest.js'); let n = 0; const g = extractGroups().find((x) => x.id === 'objects'); if (g.lazy) throw new Error('the objects group must be saved with the disc data'); for (const f of g.names()) if (ISO.index.delete(dhash(f))) n++; window.__spectator.view.viewer.discfx.spawned.reset(); return n; }); assert.ok(n > 20, 'files taken away ' + n); };
  const y = await openReplay(env, { replay: path.join(RP, 'rp_6.json'), iso: ISO }); await cut(y);
  for (const f of [850, 1055]) { await seekTick(y, f, 300); await settle(y); await seekTick(y, f, 300); const a = await look(y); assert.equal(a.live.length, 0); assert.ok(a.pillars > 0, 'the pillar stays ' + JSON.stringify(a)); } await y.close();
  const z = await openReplay(env, { replay: path.join(RP, 'rec_s21.json'), iso: ISO }); await cut(z); await seekTick(z, 900, 500); await settle(z); await seekTick(z, 900, 500);
  assert.equal(await z.evaluate(() => window.__spectator.view.viewer.discfx.noProps.size), 0, 'held weapons keep their stand-in'); await z.close();
  console.log('s23_spawned ok');
} finally { await env.stop(); }
process.exit(0);
