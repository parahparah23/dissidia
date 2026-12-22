// The no-disc look of projectiles (fx/fxstyle_data.js, entStyle): hidden records are not drawn, the rest have a shape, a colour and a size measured from the game.
import assert from 'node:assert/strict'; import fs from 'node:fs';
import { HIDDEN, SHAPES } from '../src/fx/fxstyle_data.js';
import { EK, entStyle } from '../src/fx/entstyle.js';
const all = Object.entries(SHAPES).flatMap(([s, l]) => l.map((x) => [s, ...x]));
assert.ok(all.length > 800 && HIDDEN.length > 100); assert.equal(new Set([...all.map((x) => x[1]), ...HIDDEN]).size, all.length + HIDDEN.length, 'one entry per record');
for (const [s, id, col, r] of all) { assert.ok(['orb', 'crystal', 'bolt', 'slash', 'beam', 'blade', 'ring', 'pillar', 'burst'].includes(s)); assert.ok(Number.isInteger(id)); assert.match(col, /^[0-9a-f]{6}$/); assert.ok(r >= .15 && r <= 3); }
assert.ok(fs.statSync(new URL('../src/fx/fxstyle_data.js', import.meta.url)).size < 40960);
assert.ok(HIDDEN.includes(1462)); assert.equal(entStyle({ kind: EK.BULLET, type: 1462 }, 31), null, 'a hit area without an effect is not drawn');
const [s, id, col, r] = all.find((x) => x[0] === 'blade'), st = entStyle({ kind: EK.BULLET, type: id, scale: 64 }, 31); assert.equal(st.shape, s); assert.equal(st.col, '#' + col); assert.equal(st.r, r);
const old = entStyle({ kind: EK.BULLET, type: 60000 }, 11); assert.ok(old.col && old.shape, 'an unknown record keeps the old look'); assert.equal(entStyle({ kind: EK.SUMMON, type: 1462 }, 28).shape, 'summon');
console.log('s23_fxstyle ok');
