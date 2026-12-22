// EX Bursts: the black screen of the lead-in breaks like glass, in the pieces and with the timing of the character's own file.
//   ISO=<disc.iso> RP=<dir with rec_s20.json> node tests/s23_glass.mjs
import assert from 'node:assert/strict'; import path from 'node:path';
import { needIso } from './iso_node.mjs'; await needIso();
import { CHARS } from '../src/protocol.js'; import { loadFxBank } from '../src/iso/fxbank.js'; import { rigAvailable } from '../src/iso/rigs.js'; import { Glass, glassVariant } from '../src/view3d/glass.js';
const RELEASE = { 1: 73, 7: 33, 9: 85, 13: 49, 16: 25 };   // the tick the big break starts, read from the files
let n = 0;
for (const id of Object.keys(CHARS).map(Number)) {
  if (!rigAvailable(id, 1)) continue; n++; const all = (await loadFxBank(id)).glass; assert.ok(all && all.length, id + ': has its glass'); const v = all[0], g = new Glass(v, 7);
  let area = 0; for (const p of v.pieces) p.tri.forEach((_, k) => { if (k % 3) return; const [a, b, c] = [0, 1, 2].map((q) => v.verts[p.out[p.tri[k + q]]]); area += Math.abs((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])) / 2; });
  assert.ok(Math.abs(area / (4 * v.halfW * v.halfH) - 1) < .03, id + ': the pieces cover the screen, ' + area / (4 * v.halfW * v.halfH));
  g.at(-1); assert.equal(g.gone(), 0, id + ': whole before it starts'); assert.equal(g.state.filter((s) => s.off.some(Boolean)).length, 0);
  g.at(v.end + 120); assert.ok(g.done, id + ': over'); const count = g.geometry.drawRange.count; assert.equal(count, 0);
  if (RELEASE[id]) { const loose = (T) => { g.at(T); return g.state.filter((s) => s.off.some(Boolean)).length; }; assert.equal(loose(RELEASE[id] - 2) > 20, false, id + ' too early'); assert.ok(loose(RELEASE[id] + 60) > 40, id + ' breaks'); }
}
assert.equal(n, 31);
{ const v = (await loadFxBank(9)).glass[0], a = new Glass(v, 3), b = new Glass(v, 3); for (let T = 0; T <= 120; T++) a.at(T); a.at(100); b.at(100); assert.deepEqual(a.state, b.state, 'a seek shows the same picture');
  a.at(58); assert.equal(a.gone(), 5, 'Bartz: five holes before it breaks'); }
{ const onion = (await loadFxBank(5)).glass, seph = (await loadFxBank(14)).glass; assert.deepEqual([...new Set([0, 1, 2, 3, 4, 5].map((s) => glassVariant(onion, s)))].sort(), [0, 1]); assert.deepEqual([...new Set([0, 1, 2, 3].map((s) => glassVariant(seph, s)))], [0], 'the second one is for later'); }
if (!process.env.RP) { console.log('s23_glass ok (no replays: RP=)'); process.exit(0); }
const { start } = await import('./lib2.mjs'), { openReplay, seekTick } = await import('./lib3.mjs'); const env = await start(), file = path.join(process.env.RP, 'rec_s20.json');
const look = (p) => p.evaluate(() => { const v = window.__spectator.view.viewer, g = v._glass; return { own: !!v._own, back: !!(v._bstage && v._bstage.group.visible), T: g && g.T, n: g && g.geometry.drawRange.count, gone: g && g.gone() }; });
const dark = (p) => p.evaluate(() => { const v = window.__spectator.view.viewer, c = document.createElement('canvas'), x = c.getContext('2d'); c.width = 64; c.height = 36; v.draw(); x.drawImage(v.renderer.domElement, 0, 0, 64, 36); const d = x.getImageData(0, 0, 64, 36).data; let k = 0; for (let i = 0; i < d.length; i += 4) if (d[i] + d[i + 1] + d[i + 2] < 24) k++; return k / (64 * 36); });
try {
  const p = await openReplay(env, { replay: file, iso: process.env.ISO });
  await seekTick(p, 3500, 1500); await p.waitForFunction(() => !!window.__spectator.view.viewer._own, null, { timeout: 60000 }); await seekTick(p, 3503, 400);
  const whole = await look(p), d0 = await dark(p); assert.ok(whole.own && whole.n > 0 && whole.gone === 0, JSON.stringify(whole)); assert.ok(d0 > .6, 'black behind the fighters: ' + d0);
  await seekTick(p, 3600, 400); const after = await look(p), d1 = await dark(p); assert.ok(after.n === 0 && d1 < .3, 'broken: ' + JSON.stringify([after, d1]));
  for (const size of [{ width: 430, height: 900 }, { width: 1800, height: 700 }]) { await p.setViewportSize(size); await seekTick(p, 3503, 700); const d = await dark(p); assert.ok(d > .55, JSON.stringify(size) + ' covered: ' + d); }
  await seekTick(p, 3400, 400); assert.equal((await look(p)).own, false); assert.deepEqual(p.errs, []);
} finally { await env.stop(); }
console.log(`s23_glass ok (${n} characters)`); process.exit(0);
