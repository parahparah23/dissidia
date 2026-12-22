// The effect banks read from the disc: counts of the US disc, what a projectile record shows, the burst camera event.
import assert from 'node:assert/strict';
import { needIso } from './iso_node.mjs';
import { loadFxBank, visualOf } from '../src/iso/fxbank.js';
await needIso();
const lightning = await loadFxBank(31), wol = await loadFxBank(1), yuna = await loadFxBank(28);
assert.equal(lightning.magi.size, 55); assert.equal(lightning.fx.fepa.length, 120);
assert.equal(wol.magi.size, 54); assert.equal([...wol.magi.keys()].filter((t) => visualOf(wol, t) === 'visible').length, 51);
assert.equal(yuna.magi.size, 0);
assert.equal(visualOf(lightning, 1462), 'hidden');
assert.equal(visualOf(lightning, 60000), 'unknown');
assert.equal(await loadFxBank(33), null);                       // Aerith: not on the disc
assert.equal(await loadFxBank(31), lightning);                  // one load per character
const tl = lightning.timelines.get(lightning.map.get(8000));
assert.deepEqual(tl.ranged.find((e) => e.op === 0x030C).args, [5, 0, 0]);
assert.ok([...lightning.hits.values()].some((h) => h.hit_effect_bit > 0));
{ // flat-coloured pieces (texture id 0) are drawn, not taken for a missing texture: Feral Chaos' flying swords (5d) and dark ground (63), and everybody's
  const { fxMdl } = await import('../src/fx/disc/fxcore.js'); let flat = 0; for (let c = 1; c < 33; c++) { const b = await loadFxBank(c).catch(() => null); if (!b || !b.fx) continue; const R = b.fx.fep.res.MDL; for (let i = 0; i < R.length; i++) { const m = fxMdl(b.fx.fep, i); for (const p of m ? m.parts : []) if (p.tex === 0) { flat++; assert.ok(!p.texMissing && !p.tx, `char ${c} mesh ${i}`); } } } assert.ok(flat > 100, 'flat pieces ' + flat); }
console.log('s23_fxbank ok');
