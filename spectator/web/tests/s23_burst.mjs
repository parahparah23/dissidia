// EX Bursts in 3D with the viewer's disc: the game's own camera shots and backdrop, and nothing left behind afterwards.
//   ISO=<disc.iso> RP=<dir with rec_s20.json> node tests/s23_burst.mjs
import assert from 'node:assert/strict'; import fs from 'node:fs'; import path from 'node:path'; import * as THREE from 'three';
import { needIso } from './iso_node.mjs'; await needIso();
import { CHARS, parseReplay } from '../src/protocol.js'; import { Session } from '../src/session.js';
import { loadFxBank } from '../src/iso/fxbank.js'; import { createIsoRig, rigAvailable } from '../src/iso/rigs.js';
import { burstShot } from '../src/view3d/burstcam.js'; import { stageFile } from '../src/view3d/burststage.js';
const RP = process.env.RP;
// ---- every character on the disc: a script that asks for the burst camera has a usable shot at any moment
let chars = 0, shots = 0;
for (const id of Object.keys(CHARS).map(Number)) {
  if (!rigAvailable(id, 1)) continue; chars++; const bank = await loadFxBank(id), rig = await createIsoRig(id, 1), forms = rig.altData ? [rig, rig.slot(true)] : [rig];
  for (const [script, mi] of bank.map) {
    if (script < 8000 || script > 8503 || !rig.c.motions[mi]) continue; const tl = bank.timelines.get(mi), len = (rig.c.motions[mi].end - rig.c.motions[mi].start) * 2;
    for (const k of [0, .25, .5, .75]) {
      if (!tl || !tl.ranged.some((e) => e.op === 0x030C && e.start <= len * k && e.end >= len * k)) { assert.equal(burstShot(forms[forms.length - 1], bank, mi, len * k), null, `${id} ${script}: no event, no shot`); continue; }
      const s = burstShot(forms[forms.length - 1], bank, mi, len * k); assert.ok(s && s.fov > 1 && s.fov < 170, `${id} script ${script} at ${k}: ${JSON.stringify(s)}`); shots++;
    }
  }
}
assert.equal(chars, 31); assert.ok(shots > 400, 'authored shots: ' + shots);
// the button prompts have no shot in the burster's own motion: the game plays animation 10000 of the character's camera object there
{ const { loadPromptCam, promptShot } = await import('../src/view3d/burstcam.js'), have = [];
  for (const id of Object.keys(CHARS).map(Number)) { const cam = rigAvailable(id, 1) ? await loadPromptCam(id) : null; if (cam) have.push(id); }
  assert.deepEqual(have, [4, 6, 17, 21, 26, 29]);
  const cod = promptShot(await loadPromptCam(6), 60); assert.equal(Math.round(cod.fov), 16); assert.deepEqual(cod.pos.toArray().map((x) => +x.toFixed(1)), [-2.4, 1.3, 1.7]); assert.deepEqual(promptShot(await loadPromptCam(6), 9999), promptShot(await loadPromptCam(6), 240), 'it stops at its end');
  const b = await loadFxBank(17), r = await createIsoRig(17, 1); assert.equal(burstShot(r, b, b.map.get(8101), 10), null); }
assert.deepEqual([4, 20, 16, 32, 31, 13, 33].map(stageFile), ['org98.gmo', 'org98.gmo', 'org98.gmo', 'org97.gmo', 'org99.gmo', 'org99.gmo', 'org99.gmo']);   // the villains have their own; seen in the game for 16, 20, 31, 13
{ // the backdrops keep the see-through of their vertices: Feral Chaos' floor and light pillars are faint
  const { loadBurstStage } = await import('../src/view3d/burststage.js'); const mean = async (id) => (await loadBurstStage(id)).group.children.map((m) => { const a = m.geometry.attributes.color; assert.equal(a.itemSize, 4); let s = 0; for (let i = 3; i < a.array.length; i += 4) s += a.array[i]; return s / a.count; });
  const f = await mean(32); console.log('org97 alpha', f.map((x) => x.toFixed(2)).join(), 'org98', (await mean(4)).map((x) => x.toFixed(2)).join(), 'org99', (await mean(31)).map((x) => x.toFixed(2)).join()); assert.ok(f.some((x) => x < .7)); }
if (!RP) { console.log('s23_burst ok (no replays: RP=)'); process.exit(0); }
// ---- Lightning's burst: she is in the picture
const file = path.join(RP, 'rec_s20.json'), rep = parseReplay(JSON.parse(fs.readFileSync(file))), S = new Session(rep.match); S.load(rep.frames); const w = S.bursts[0];
{ const f = rep.match.fighters[w.a], bank = await loadFxBank(f.charId), rig = await createIsoRig(f.charId, f.costume); let seen = 0, all = 0;
  for (const fr of rep.frames) { if (fr.f < 3526 || fr.f > 3782) continue; const A = fr.fighters[w.a], mi = rig.motionOf(A.script, A.motion), s = burstShot(rig, bank, mi, A.mt * 2); all++; assert.ok(s, 'shot at ' + fr.f);
    const body = new THREE.Vector3().setFromMatrixPosition(rig.poseAt(mi, A.mt)[rig.boneIndex('root')]).sub(s.pos), look = new THREE.Vector3(0, 0, -1).applyQuaternion(s.quat); if (look.angleTo(body) * 180 / Math.PI < s.fov) seen++; }
  assert.ok(seen / all > .9, `in frame ${seen}/${all}`); }
// ---- a stream that starts in the middle of a burst still knows the burst; one that never ends does not stick
{ const mid = new Session(rep.match); for (const fr of rep.frames) if (fr.f >= 3600) mid.push({ ...fr, ev: [...fr.ev] }); const m = mid.bursts[0]; assert.ok(m && m.a === w.a && m.b === w.b, 'burst found without its start event'); assert.ok(Math.abs(m.t1 - w.t1) < 1e-6, 'and its end'); }
// ---- the browser
const { start } = await import('./lib2.mjs'), { openReplay, seekTick, wait } = await import('./lib3.mjs'); const env = await start();
const state = (p) => p.evaluate(() => { const v = window.__spectator.view.viewer, s = window.__spectator.view.session, w = v._own; return { own: !!w, space: s.burstSpace, fov: +v.cam.fov.toFixed(3), base: +v.baseFov.toFixed(3), shot: v._shot ? +v._shot.fov.toFixed(3) : null, back: !!(v._bstage && v._bstage.group.visible), stage: v.real ? v.real.main.visible : v.arena.group.visible, arena: v.arena.group.visible, platforms: v.platforms ? v.platforms.visible : null,
  shown: v.fighters.map((f) => f.group.visible), rings: v.fighters.map((f) => f.ring.visible), pos: v.cam.position.toArray().map((x) => +x.toFixed(3)), at: w ? v.fighters[w.a].group.position.toArray() : null }; });
try {
  const p = await openReplay(env, { replay: file, iso: process.env.ISO }), a = w.a, b = w.b, want = rep.match.fighters.map((_, i) => i === a || i === b);
  await seekTick(p, 3400, 900); const before = await state(p); assert.equal(before.own, false); assert.equal(before.stage, true); assert.equal(before.fov, before.base);
  await seekTick(p, 3600, 1500); await p.waitForFunction(() => !!window.__spectator.view.viewer._own, null, { timeout: 60000 }); await wait(p, 500);
  const inB = await state(p); assert.ok(inB.own && inB.back && !inB.stage && !inB.arena && !inB.platforms, 'only the backdrop: ' + JSON.stringify(inB)); assert.equal(inB.space, 'own'); assert.deepEqual(inB.shown, want); assert.ok(inB.rings.every((x, i) => !x || !want[i]), 'no floor rings'); assert.ok(inB.shot && Math.abs(inB.fov - inB.shot) < .01, 'the shot\'s field of view'); assert.ok(Math.abs(inB.at[0]) < .01 && Math.abs(inB.at[2]) < .01, 'over the origin'); assert.ok(Math.abs(inB.at[1] - 1.23) < .1, 'at the height the stream gives: ' + inB.at[1]);
  // played up to the same moment = the same picture
  await seekTick(p, 3560, 300); await p.evaluate(() => { const s = window.__spectator.view.session; s.paused = false; }); await p.waitForFunction((t) => window.__spectator.view.session.clock >= t, w.t0 + (3600 - 3494) / 30, { timeout: 30000 }); await seekTick(p, 3600, 400); assert.deepEqual((await state(p)).pos, inB.pos);
  // black until the glass breaks (s23_glass.mjs)
  await seekTick(p, 3500, 400); const lead = await state(p); assert.ok(lead.own, 'the lead-in is in the burst already'); 
  // out: by a seek, by playing over the end
  const same = async (what) => { const s = await state(p); assert.ok(!s.own && s.stage && !s.back, what + ' ' + JSON.stringify(s)); assert.equal(s.space, 'stage'); assert.equal(s.fov, s.base); assert.equal(s.arena, before.arena); assert.equal(s.platforms, before.platforms); assert.ok(s.rings.every(Boolean)); };
  await seekTick(p, 3400, 400); await same('seek out');
  await seekTick(p, 3870, 400); assert.ok((await state(p)).own); await p.evaluate(() => { window.__spectator.view.session.paused = false; }); await wait(p, 1500); await same('played over the end');
  // a burst that is cut short (its window closes early)
  await seekTick(p, 3650, 400); assert.ok((await state(p)).own); await p.evaluate(() => { const s = window.__spectator.view.session; s.bursts[0]._t1 = s.bursts[0].t1; s.bursts[0].t1 = s.clock - .01; }); await wait(p, 400); await same('cancelled'); await p.evaluate(() => { const b = window.__spectator.view.session.bursts[0]; b.t1 = b._t1; });
  // the viewer's own camera stays theirs, and comes back where it was
  await seekTick(p, 3400, 300); await p.evaluate(() => { const v = window.__spectator.view.viewer; v.setCamera('free'); }); await wait(p, 600); const f0 = await state(p);
  await seekTick(p, 3650, 500); const f1 = await state(p); assert.ok(f1.own && f1.fov === f1.base, 'free camera: no shot'); await seekTick(p, 3400, 500); assert.deepEqual((await state(p)).pos, f0.pos, 'free camera restored');
  await p.evaluate(() => window.__spectator.view.viewer.setCamera('follow'));
  // free camera chosen in the middle of a burst: a normal lens around the pair, and back on the stage afterwards
  await seekTick(p, 3600, 500); assert.ok((await state(p)).shot); await p.evaluate(() => window.__spectator.view.viewer.setCamera('free')); await wait(p, 300);
  const free = () => p.evaluate(() => { const v = window.__spectator.view.viewer; return { fov: v.cam.fov === v.baseFov, near: v.cam.near, target: v.controls.target.toArray(), dist: v.cam.position.distanceTo(v.controls.target) }; });
  { const x = await free(); assert.ok(x.fov && x.near >= .1 && Math.hypot(x.target[0], x.target[2]) < 3 && x.dist >= 3.9 && x.dist <= 12.1, 'free in mid-burst ' + JSON.stringify(x)); }
  await seekTick(p, 3400, 500); { const x = await free(), m = [w.pre.a.x + w.pre.b.x, w.pre.a.z + w.pre.b.z].map((q) => q / 2); assert.ok(Math.hypot(x.target[0] - m[0], x.target[2] - m[1]) < 3 && x.fov, 'back where the two fought ' + JSON.stringify([x, m])); }
  await p.evaluate(() => window.__spectator.view.viewer.setCamera('follow'));
  // the character of a slot changes while its model is faded and black: the old model gets its look back
  await seekTick(p, 3600, 500); const left = await p.evaluate((b) => { const v = window.__spectator.view.viewer, fi = v.fighters[b], old = fi.rig, C = v._bscene.constructor; v.fadeFoe(b, 0); v.shade([v._own.a, b], .001);
    v.swap(fi, { object: new C(), _xr: true }, 'standin', 1.9); let dark = 0, clear = 0; old.object.traverse((n) => { if (n.isMesh && !n.userData.xray) for (const m of [].concat(n.material)) { if (m.color && m.color.r + m.color.g + m.color.b < .1) dark++; if (m.opacity < .01) clear++; } }); const shown = fi.model.visible; v.swap(fi, old, 'iso', fi.height); return { dark, clear, shown }; }, b);
  assert.deepEqual(left, { dark: 0, clear: 0, shown: true });
  // portrait: the whole 480:272 picture fits across
  await p.setViewportSize({ width: 430, height: 900 }); await seekTick(p, 3600, 900); const po = await p.evaluate(() => { const v = window.__spectator.view.viewer, t = (d) => Math.tan(d * Math.PI / 360); return { wide: t(v.cam.fov) * v.cam.aspect, need: t(v._shot.fov) * 480 / 272, aspect: v.cam.aspect }; }); assert.ok(po.aspect > 480 / 272 || po.wide >= po.need - 1e-3, JSON.stringify(po));
  assert.deepEqual(p.errs, []); await p.context().close();
  // reduced motion: one steady wide shot, no cuts
  const q = await openReplay(env, { replay: file, iso: process.env.ISO, settings: { fx: 'calm' }, reduced: true }); await seekTick(q, 3600, 2500); const c = await state(q); assert.ok(c.own && c.back && c.shot === null && c.fov === c.base, 'calm: ' + JSON.stringify(c)); assert.deepEqual(q.errs, []);
} finally { await env.stop(); }
console.log(`s23_burst ok (${chars} characters, ${shots} shots)`); process.exit(0);
