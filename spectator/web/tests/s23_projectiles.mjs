// Real projectiles in the 3D view (view3d/discfx.js): the disc's effect replaces the glowing stand-in, hidden hit volumes draw nothing, unknown records keep the stand-in.
// ISO=<disc> RP=<folder of saved replays> node tests/s23_projectiles.mjs
import assert from 'node:assert/strict'; import path from 'node:path';
import { start } from './lib2.mjs'; import { openReplay, seekTick } from './lib3.mjs';
const { ISO, RP } = process.env; if (!ISO || !RP) { console.log('skip s23_projectiles (set ISO= and RP=)'); process.exit(0); }
const env = await start();
const look = (p) => p.evaluate(() => { const v = window.__spectator.view.viewer, d = v.discfx, s = v.session, t = s.playT ?? s.t; return { handled: [...d.handled], drawn: d.view.fxv ? d.view.fxv.drawn : 0, items: [...v.entLayer.items.values()].filter((i) => i.e.kind <= 2).map((i) => i.id) }; });
try {
  const p = await openReplay(env, { replay: path.join(RP, 'rp_4.json'), iso: ISO });
  await p.waitForFunction(() => window.__spectator.view.viewer.discfx, null, { timeout: 5000 });
  // the first tick of each kind of projectile, from the session's own history
  const at = await p.evaluate(async () => { const v = window.__spectator.view.viewer, out = {}, s = v.session;
    for (const sh of s.shots.all()) { if ((sh.t1 ?? 1e9) - sh.t0 < .4) continue; const k = await v.discfx.kindOf(sh); if (!out[k]) out[k] = { id: sh.id, key: sh.key, type: sh.type, f: s.frames.find((x) => x.t >= sh.t0 + .2).f }; if (out.visible && out.hidden && out.unknown) break; } return out; });
  console.log('moments', JSON.stringify(at)); assert.ok(at.visible && at.hidden, 'the replay has shown and hidden projectiles');
  await seekTick(p, at.visible.f, 900); const a = await look(p); console.log('visible', JSON.stringify(a));
  assert.ok(a.handled.includes(at.visible.id)); assert.ok(a.drawn > 0, 'the effect is drawn'); assert.ok(!a.items.includes(at.visible.id), 'no stand-in light beside it');
  await seekTick(p, at.hidden.f, 900); const b = await look(p); console.log('hidden', JSON.stringify(b));
  assert.ok(b.handled.includes(at.hidden.id)); assert.ok(!b.items.includes(at.hidden.id), 'an invisible hit area shows nothing');
  if (at.unknown) { await seekTick(p, at.unknown.f, 900); const c = await look(p); assert.ok(c.items.includes(at.unknown.id), 'an unknown record keeps its stand-in'); assert.ok(!c.handled.includes(at.unknown.id)); }
  await seekTick(p, at.visible.f, 900); assert.equal((await look(p)).drawn, a.drawn, 'the same picture after a seek');
  // a disc effect that fails to draw goes back to the stand-in, for that object only
  await p.evaluate((k) => window.__spectator.view.viewer.discfx.bad.add(k), at.visible.key); await seekTick(p, at.visible.f, 400); const d = await look(p); assert.ok(d.items.includes(at.visible.id)); assert.ok(!d.handled.includes(at.visible.id));
  assert.deepEqual(p.errs, []); console.log('s23_projectiles ok');
} finally { await env.stop(); }
process.exit(0);
