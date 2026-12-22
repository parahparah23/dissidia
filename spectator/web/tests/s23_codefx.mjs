// EX Bursts: the effects the game's prompt code starts, the blasts after a burst, the forms, the weapons' models and the order of the debug page.   ISO=<disc.iso> node tests/s23_codefx.mjs
import assert from 'node:assert/strict'; import * as THREE from 'three';
import { needIso } from './iso_node.mjs'; await needIso();
import { CHARS } from '../src/protocol.js'; import { loadFxBank } from '../src/iso/fxbank.js'; import { createIsoRig, rigAvailable } from '../src/iso/rigs.js';
import { CODE_FX, codeHeld, PRESS_FX, RING, orbAt, spearAt, afterIds } from '../src/fx/burstfx.js'; import { SpawnedLayer } from '../src/view3d/spawned.js'; import { burstScripts, burstReplay, VERSIONS } from '../src/debug/burstreplay.js'; import { Session } from '../src/session.js';
// ---- every effect named in the table is on the disc, and so is its script
for (const [c, scripts] of Object.entries(CODE_FX)) { const b = await loadFxBank(+c); for (const [s, L] of Object.entries(scripts)) { assert.ok(b.map.has(+s), `${c}: script ${s}`); for (const [at, id] of L) { assert.ok(b.fx.byId.has(id), `${c}: effect ${id}`); assert.ok(at >= 0 && at < 260); } } }
for (const [c, id] of Object.entries(PRESS_FX)) assert.ok((await loadFxBank(+c)).fx.byId.has(id));
assert.deepEqual(afterIds(12, 8500), { self: [9000, 9001], foe: [9002, 9003] }); assert.deepEqual(afterIds(12, 8502).foe, [9004, 9005]); assert.deepEqual(afterIds(8, 8700).foe, [9002, 9003]); assert.equal(afterIds(32, 8502), null); assert.equal(afterIds(12, 8101), null);
// ---- Prishe's ring: five orbs come down in a spiral to the points she jumps to, and each one she hits flies to the middle as a spear. Gilgamesh holds eight swords, one of them real
for (let k = 0; k < 5; k++) { const a = orbAt(k, 0), b = orbAt(k, 58), c = orbAt(k, 300), p = RING[k + 1], d = (q) => Math.hypot(q.x, q.z); assert.ok(Math.abs(a.y - 10) < 1e-6 && Math.abs(d(a) - 2) < 1e-6, 'from above'); assert.ok(Math.hypot(b.x - p[0], b.z - p[2]) < 1e-6 && Math.abs(b.y) < 1e-6 && Math.abs(d(b) - 6.4) < .05); assert.deepEqual(b, c);
  const s = spearAt(k, 0), e = spearAt(k, 6); assert.ok(Math.hypot(s.x - p[0], s.z - p[2]) < 1e-6); assert.ok(d(e) < 1e-6 && d(spearAt(k, 99)) < 1e-6); assert.ok(Math.sin(s.yaw) * p[0] + Math.cos(s.yaw) * p[2] < -6, 'points at the middle'); }
for (const s of [8101, 8102]) { const L = codeHeld(25, s); assert.equal(L.length, 8); assert.equal(L.filter((x) => x[1] === 15).length, 1); assert.equal(new Set(L.map((x) => x[0])).size, 8); }
// after the choice the chosen sword is in his right hand to the end; the wrong one comes down on the victim in 8502
{ const hand = (...a) => codeHeld(25, ...a).map((x) => x.slice(0, 2)); for (const s of [8105, 8107, 8109, 8111, 8501, 8500]) assert.deepEqual(hand(s), [[61, 15]], 'real ' + s); for (const s of [8104, 8106, 8108, 8110, 8503]) assert.deepEqual(hand(s), [[61, 16]], 'fake ' + s);
  assert.deepEqual(hand(8103, { next: 8105 }), [[61, 15]]); assert.deepEqual(hand(8103, { next: 8104 }), [[61, 16]]); assert.deepEqual(hand(8600, { prev: 8500 }), [[61, 15]]); assert.deepEqual(hand(8600, { prev: 8502 }), []); assert.deepEqual(hand(1), []); assert.deepEqual(codeHeld(9, 8101), []);
  const [, row, at] = codeHeld(25, 8502)[0]; assert.equal(row, 16); assert.ok(at(100) > 20 && Math.abs(at(150) - 9) < 1.5 && Math.abs(at(200) - 3) < .3, 'falls'); }
// ---- forms: Cecil is the Paladin only while the stream says so, whatever his EX Mode; each form holds its own weapon. Onion Knight is Ninja or Sage by the burst's scripts
const shown = (r) => r.active().rest.parts.filter((p) => r.active().view.partMeshes[p.pi].mesh.visible).map((p) => p.name).filter((n) => /^wep[01]$/.test(n));
{ const r = await createIsoRig(7, 1), at = (o) => { r.pose({ script: 1, motion: -1, mt: 0, exMode: true, form: false, ...o }); return r.active() === r ? 'dark' : 'paladin'; };
  assert.equal(at({}), 'dark'); assert.deepEqual(shown(r), ['wep0']); assert.equal(at({ form: true }), 'paladin'); assert.deepEqual(shown(r), ['wep1']); assert.equal(at({ form: true, exMode: false }), 'paladin'); assert.equal(at({ exMode: false }), 'dark'); }
{ const r = await createIsoRig(5, 1), body = (script, exMode = true) => { r.pose({ script, motion: -1, mt: 0, exMode }); return r.active(); }, ninja = body(8000), sage = body(8001);
  assert.ok(ninja !== r && sage !== r && ninja !== sage); assert.equal(body(8103), ninja); assert.equal(body(8104), sage); assert.equal(body(1), sage, 'keeps the job until EX Mode ends'); assert.equal(body(1, false), r); }
// ---- the weapons a fighter can call are loaded before the first one shows
{ const L = new SpawnedLayer(new THREE.Scene(), {}); L.begin(); while (L.busy) await new Promise((r) => setTimeout(r, 20)); L.preload(9); while (L.busy) await new Promise((r) => setTimeout(r, 20));
  for (const s of ['w_fiv101', 'w_fiv102', 'w_fiv103', 'w_fiv104', 'w_fiv105', 'w_fiv106']) { assert.ok(L.pool.get(s) && L.pool.get(s)[0].rig, s); assert.ok(L.banks.get(s), s + ' effects'); } L.reset(); }
// ---- the debug page's "Every script" plays them all, each long enough for its last effect
const order = async (c) => { const b = await loadFxBank(c), r = await createIsoRig(c, 1); return burstScripts(b, (mi) => { const m = r.c.motions[mi]; return m ? (m.end - m.start) * 2 : 0; }, c); }, ids = async (c) => (await order(c)).map((s) => s.script);
assert.deepEqual(await ids(12), [8000, 8101, 8500, 8501, 8502, 8503, 8600]); assert.deepEqual(VERSIONS(5).map((v) => v[0]), ['ninja', 'sage', 'all']); assert.deepEqual(VERSIONS(12).map((v) => v[0]), ['game', 'all']);
{ const o = await order(5); assert.equal(o.find((s) => s.script === 8103).len, 180, 'the shurikens fly at tick 48 of a 32 tick motion'); }
for (const c of Object.keys(CHARS).map(Number)) if (rigAvailable(c, 1)) { const o = await order(c); assert.ok(o.length >= 4 && o[o.length - 1].script === 8600, c + ': ' + o.map((s) => s.script)); }
{ const r = burstReplay(7, 1, await order(7)), S = new Session(r.match); S.load(r.frames); const m = Object.fromEntries(r.marks.map((x) => [x.script, x.t])), f = (s, k) => S.sample(m[s] + k / 60).fighters[0].form; assert.deepEqual([f(8000, 10), f(8101, 4), f(8101, 40), f(8102, 50), f(8103, 80), f(8500, 100), f(8500, 200)], [false, false, true, true, false, false, true]); }
{ const r = burstReplay(29, 31, await order(29)), S = new Session(r.match); S.burstSpace = 'own'; S.load(r.frames); const at = (s) => { const f = S.sample(r.marks.find((x) => x.script === s).t + .3).fighters[0]; return [f.x, f.z].map((v) => +v.toFixed(2)); };
  assert.deepEqual(at(8101), [0, -5.19], 'Prishe goes round the ring'); assert.deepEqual(at(8104), [6.09, 1.99]); assert.deepEqual(at(8109), [0, 0]); }
{ // Kain: one sky for the three stages, the clouds only for the last climb, with the moon when all three went well (08A47CA8)
  const K = CODE_FX[24], ids = (s, seen) => (K[s] || []).filter(([, , o]) => !o.when || o.when(seen)).map((x) => x[1]); assert.deepEqual(ids(8101, []), [107, 101], 'the dark layer lies behind the light'); assert.deepEqual([8102, 8103].flatMap((s) => ids(s, [])), []);
  assert.deepEqual(K[8101][1][2].until, [8104]); assert.ok(K[8101][0][2].sky, 'behind his own effects, and gone at once when the finisher begins'); assert.deepEqual(ids(8104, [8000, 8101, 8102, 8103]), [100, 113]); assert.deepEqual(ids(8104, [8000, 8101]), [112]); }
{ // what began in the burst's own space stays there: Feral Chaos' last screen effect must not cover the stage once the picture is back
  const { DiscFxLayer } = await import('../src/view3d/discfx.js'), w = { own0: 10, t1: 20 }, here = (t, own, t0) => DiscFxLayer.prototype.here.call({ t, own, session: { bursts: [w] } }, t0);
  assert.equal(here(20.5, null, 18), false, 'left over from the burst'); assert.equal(here(20.5, null, 20), true, 'his landing on the stage'); assert.equal(here(9, null, 8), true); assert.equal(here(15, w, 8), false); assert.equal(here(15, w, 12), true); assert.equal(here(15, null, 12), true, 'free camera: the burst plays on the stage'); }
console.log('s23_codefx ok'); process.exit(0);
