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
console.log('s23_fxbank ok');
