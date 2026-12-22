// Projectile lives and script runs (fx/shots.js, fx/runs.js) kept by the session: the same whether frames are pushed live or loaded, and at any seek.
import assert from 'node:assert/strict'; import fs from 'node:fs'; import path from 'node:path';
import { ShotTracker, shotPose } from '../src/fx/shots.js';
import { RunTracker, runTick } from '../src/fx/runs.js';
import { Session } from '../src/session.js';
import { blankState, parseReplay } from '../src/protocol.js';

const mkMatch = () => ({ limit: 0, teams: [{}, {}], fighters: [31, 1].map((charId, i) => ({ slot: i, team: i, charId, hpMax: 9000, brvMax: 1000 })) });
const near = (a, b, m) => assert.ok(Math.abs(a - b) < 1e-6, `${m || ''} ${a} != ${b}`);
const bullet = (type, x, o = {}) => ({ id: 7 * 256 + 1, slot: 7, owner: type === 65535 ? -1 : 0, kind: 1, type, x, y: 1, z: 0, yaw: 0, pitch: 0, state: 1, life: 0, scale: 32, ...o });
const mk = (n, f) => { const m = mkMatch(), base = m.fighters.map((q) => ({ ...blankState(q), out: false })); return Array.from({ length: n }, (_, k) => ({ f: k + 30, t: (k + 30) / 30, timer: 0, fighters: base.map((b, i) => ({ ...b, ...(f(k).fighters || [])[i] })), ents: f(k).ents || [], ev: f(k).ev || [] })); };
const session = (frames) => { const s = new Session(mkMatch()); s.load(frames); return s; };
const T = (k) => (k + 30) / 30;

/* ---- shots */
{ const s = session(mk(12, (k) => ({ ents: k >= 2 && k < 5 ? [bullet(2211, k)] : k >= 5 && k < 7 ? [bullet(65535, k)] : [] }))), shots = s.shots.at(T(4));
  assert.equal(shots.length, 1); assert.equal(shots[0].type, 2211); assert.equal(shots[0].owner, 0); assert.equal(shots[0].char, 31);
  assert.equal(s.shots.at(T(6)).length, 1); near(shots[0].t0, T(2)); near(shots[0].t1, T(5));
  near(shotPose(shots[0], (T(2) + T(3)) / 2).x, 2.5); near(shotPose(shots[0], 0).x, 2); near(shotPose(shots[0], 99).x, 4);
  assert.equal(s.shots.at(T(11) + 2).length, 0, 'gone after the tail'); }
{ const orphan = session(mk(8, (k) => ({ ents: k > 2 ? [bullet(65535, k)] : [] }))).shots.at(T(5)); assert.equal(orphan.length, 0); }
{ const reused = session(mk(20, (k) => ({ ents: k < 3 || k > 9 ? [bullet(2211, k)] : [] }))).shots.at(T(12)); assert.equal(reused.length, 2); assert.notEqual(reused[0].key, reused[1].key); }
{ const next = session(mk(20, (k) => ({ ents: k < 6 ? [bullet(2211, k)] : k < 9 ? [bullet(2212, k)] : [] }))).shots; assert.equal(next.at(T(15), .1).length, 0, 'a new record in the same slot ends the shot before it'); near(next.all()[0].t1, T(6)); }
{ const gap = session(mk(9, (k) => ({ ents: k !== 4 ? [bullet(2211, k)] : [] }))).shots.at(T(8)); assert.equal(gap.length, 1, 'one lost tick is the same shot'); assert.equal(gap[0].t1, null); }
{ const f = mk(9, (k) => ({ ents: [bullet(2211, k)] })).map((x) => ({ ...x, t: x.t * 5 })), s = session(f).shots.all(); assert.equal(s.length, 1, 'a stream with gaps: in both neighbouring frames = the same shot'); }
{ const f = mk(9, (k) => ({ ents: [bullet(2211, k)] })); f.forEach((x, k) => { if (k > 4) x.t += 30; }); assert.equal(session(f).shots.all().length, 2, 'after a long cut it is another shot'); }
{ const tagged = session(mk(12, (k) => ({ ents: k > 1 ? [bullet(2211, k)] : [], ev: k === 6 ? [{ k: 'tagIn', src: 0, dst: -1, charTo: 5, charFrom: 31, hpTo: 9000, f: 36, t: T(6) }] : [] }))).shots.at(T(10)); assert.equal(tagged[0].char, 31); }
{ const a = session(mk(5, () => ({ ents: [bullet(2211, 1), { id: 9, kind: 4, owner: 0, type: 28, x: 1, y: 0, z: 1, yaw: 0, pitch: 0, state: 1, life: 0, scale: 1 }] }))).shots.at(T(3)); assert.deepEqual(a[0].assists, [28]); }

/* ---- a connection that was lost over the start of a burst */
{ const f = mk(200, (k) => ({ fighters: k < 60 ? [{ x: 60 }, { x: 65 }] : [{ script: 8000 + (k > 90 ? 101 : 0), mt: k - 60, x: 0 }, { x: 2 }], ev: k === 60 ? [{ k: 'exBurst', src: 0, dst: 1, f: 90, t: T(60) }] : [] })), cut = f.filter((_, k) => k < 40 || k >= 100);
  const s = session(cut); assert.equal(s.bursts.length, 1, 'the burst is found after the gap'); assert.equal(s.bursts[0].a, 0); assert.equal(s.bursts[0].b, 1); assert.ok(s.ownBurst(T(120))); assert.equal(session(f).bursts.length, 1); }

/* ---- a burst that puts both on one spot (Exdeath): apart without the disc's animation, wherever on the stage the fight was */
for (const x0 of [3, 60]) { const s = session(mk(120, (k) => ({ fighters: k < 30 ? [{ x: x0 }, { x: x0 + 2 }] : [{ script: k < 60 ? 8000 : 8101, mt: k % 30, x: 0 }, { x: 0 }], ev: k === 30 ? [{ k: 'exBurst', src: 0, dst: 1, f: 60, t: T(30) }] : [] })));
  const d = (q) => Math.hypot(q[0].x - q[1].x, q[0].z - q[1].z); assert.ok(d(s.sample(T(80)).fighters) > 1.4, 'apart at ' + x0); assert.ok(d([s.rootAt(0, T(80)), s.rootAt(1, T(80))]) > 1.4); s.burstSpace = 'own'; near(d(s.sample(T(80)).fighters), 0, 'with the disc: as streamed'); }

/* ---- runs */
const act = (k) => ({ fighters: [{ script: 10001, motion: 40, mt: k < 6 ? k : k - 6 }] });
{ const s = session(mk(12, act)), runs = s.runs.at(0, T(8)); assert.equal(runs.length, 2); near(runs[0].t1, T(6));
  const endTick = runTick(runs[0], runs[0].t1); near(endTick, 12); near(runTick(runs[0], runs[0].t1 + 0.5), endTick + 30); near(runTick(runs[1], T(8)), 4); near(runTick(runs[1], (T(8) + T(9)) / 2), 5);
  assert.equal(runs[1].t1, null); assert.equal(s.runs.at(0, T(11) + 9).length, 1); assert.equal(runs[0].char, 31); }
{ const s = session(mk(10, (k) => ({ fighters: [{ script: 10001, motion: 40, mt: Math.min(k, 4) }] }))); near(runTick(s.runs.at(0, T(9))[0], T(9)), 8, 'hit stop holds the tick'); assert.equal(s.runs.at(0, T(9)).length, 1); }
{ const s = session(mk(10, (k) => ({ fighters: [{ script: 10001, motion: 40, mt: k, out: k > 4 }] }))); near(s.runs.at(0, T(5))[0].t1, T(5), 'tagging out ends the run'); }

/* ---- pushed = loaded, seek changes nothing, load resets */
{ const f = () => mk(200, (k) => ({ ents: k % 40 < 20 ? [bullet(2211 + (k % 3 === 5 ? 1 : 0), k % 40)] : [], fighters: [{ x: k / 10, yaw: k / 100, script: 10001 + Math.floor(k / 30), motion: 40, mt: k % 30 }] }));
  const loaded = session(f()), pushed = new Session(mkMatch()); f().forEach((x) => pushed.push(x));
  for (const t of [2, 5, 6.5]) { assert.deepEqual(loaded.shots.at(t), pushed.shots.at(t)); assert.deepEqual(loaded.runs.at(0, t), pushed.runs.at(0, t)); }
  const before = loaded.rootAt(0, 5.01); const smp = loaded.sample(5.01).fighters[0]; near(before.x, smp.x); near(before.yaw, smp.yaw); loaded.rootAt(0, 2); near(loaded._buf.fighters[0].x, smp.x, 'rootAt leaves the sample buffer alone');
  loaded.load(f()); assert.deepEqual(loaded.shots.at(5), pushed.shots.at(5)); }

/* ---- the real replays: most projectiles have a picture on the disc */
if (process.env.ISO && process.env.RP) {
  const { needIso } = await import('./iso_node.mjs'); await needIso(); const { loadFxBank, visualOf } = await import('../src/iso/fxbank.js'), { bankOfShot } = await import('../src/fx/shots.js');
  const n = { visible: 0, hidden: 0, unknown: 0 };
  for (const f of fs.readdirSync(process.env.RP).filter((x) => x.endsWith('.json'))) {
    const r = parseReplay(JSON.parse(fs.readFileSync(path.join(process.env.RP, f), 'utf8'))), s = new Session(r.match); s.load(r.frames);
    for (const sh of s.shots.all()) { const b = await bankOfShot(sh, loadFxBank); n[b ? visualOf(b, sh.type) : 'unknown']++; }
  }
  const all = n.visible + n.hidden + n.unknown; console.log('shots', all, n); assert.ok(all > 3000); assert.ok(n.visible / all >= .7); assert.ok(n.unknown / all <= .05);
} else console.log('skip the replays (set ISO= and RP=)');
console.log('s23_history ok');
