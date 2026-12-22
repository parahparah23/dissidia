// EX Burst effects and overlay: shots fired by the burst's own timelines, the victim's fades, the running count, and the stand-in shots without a disc.
//   node tests/s23_burstfx.mjs (the count needs RP=<replays>, the effects ISO=<disc>)
import assert from 'node:assert/strict'; import fs from 'node:fs'; import os from 'node:os'; import path from 'node:path'; import * as THREE from 'three';
import { cineShot } from '../src/fx/cine.js'; import { parseReplay } from '../src/protocol.js'; import { Session } from '../src/session.js';
// ---- without a disc: both fighters are in the picture, on any screen, and every new script is a new angle
{ const cam = new THREE.PerspectiveCamera(42, 1, .1, 400), v = new THREE.Vector3(); let n = 0;
  for (const aspect of [.5, .75, 1, 16 / 9, 2.3]) for (const sep of [0, 1.4, 2.1, 6, 12]) for (const phase of [1, 2]) for (const cut of [0, 1, 2, 3]) for (const yaw of [0, 1.1, 4]) {
    const fov = aspect >= 16 / 9 ? 42 : Math.min(100, 2 * Math.atan(Math.tan(21 * Math.PI / 180) * 16 / 9 / aspect) * 180 / Math.PI), A = { x: 5, y: -3, z: 7, yaw }, B = { x: 5 + Math.sin(yaw) * sep, y: -3, z: 7 + Math.cos(yaw) * sep, yaw: yaw + Math.PI };
    const s = cineShot(A, B, { phase, cut, a: 0 }, { fov, aspect }); cam.fov = fov; cam.aspect = aspect; cam.updateProjectionMatrix(); cam.position.copy(s.pos); cam.lookAt(s.look); cam.updateMatrixWorld(true); n++;
    for (const f of [A, B]) for (const h of [0, 1.9]) { v.set(f.x, f.y + h, f.z).project(cam); assert.ok(v.z < 1 && Math.abs(v.x) < 1 && Math.abs(v.y) < 1, JSON.stringify({ aspect, sep, phase, cut, h, x: v.x, y: v.y })); }
  }
  const at = (phase, cut) => cineShot({ x: 0, y: 0, z: 0, yaw: 0 }, { x: 0, y: 0, z: 2.1, yaw: 3.14 }, { phase, cut, a: 0 }, { fov: 42, aspect: 16 / 9 }); assert.ok(at(1, 0).pos.distanceTo(at(1, 1).pos) > 3, 'a cut changes the angle'); assert.ok(at(0, 0).pos.y < 1 && at(0, 0).pos.length() < 5, 'the lead-in is low and close'); console.log('ok', n, 'stand-in shots'); }
const RP = process.env.RP, ISO = process.env.ISO; if (!RP) { console.log('s23_burstfx ok (no replays: RP=)'); process.exit(0); }
// ---- the running count equals the hits so far, at any time
const raw = (n) => JSON.parse(fs.readFileSync(path.join(RP, n)));
{ const r = parseReplay(raw('rp_4.json')), S = new Session(r.match); S.load(r.frames); const w = S.bursts[0], E = S.eventLog.filter((e) => e.k === 'hit' && e.src === w.a && e.dst === w.b && e.t >= w.t0);
  for (const t of [w.t1 - .1, w.t0 + 7, w.t0 + 1, w.t0 + 9.3]) { const c = S.sample(t).cine, H = E.filter((e) => e.t <= t); assert.equal(c.hits, H.length, 'hits at ' + t); assert.equal(c.brv, H.filter((e) => e.kind !== 'hp').reduce((q, e) => q + e.amount, 0), 'BRV at ' + t); }
  const c = S.sample(w.t1 - .1).cine; assert.equal(c.hits, 12); assert.equal(c.brv, 562); assert.equal(Math.round(c.dmg), 562); }
if (!ISO) { console.log('s23_burstfx ok (no disc: ISO=)'); process.exit(0); }
// ---- Kuja in Lightning's place: his burst throws its projectiles from the timeline (the stream has none)
const d = raw('rec_s20.json'), dir = fs.mkdtempSync(path.join(os.tmpdir(), 's23-')); { for (const fr of d.frames) if (fr.e) fr.e = fr.e.filter((e) => e.k !== 'banter' || e.a !== 1);   // (its entrance line would bring Lightning back)
  const f = d.match.fighters[1]; f.char = f.char_id = 18;
  for (const fr of d.frames) for (const x of fr.f) if (x.i === 1 && x.s >= 8000 && x.s < 8600) x.mo = 65535; fs.writeFileSync(path.join(dir, 'kuja.json'), JSON.stringify(d)); }
{ const f = d.match.fighters[1]; f.char = f.char_id = 14; let n = 0; for (const fr of d.frames) for (const x of fr.f) if (x.i === 1 && x.s === 8500) x.mt = n++ * 3.2; fs.writeFileSync(path.join(dir, 'sephiroth.json'), JSON.stringify(d)); }
const { start } = await import('./lib2.mjs'), { openReplay, seekTick } = await import('./lib3.mjs'); const env = await start();
try {
  let p = await openReplay(env, { replay: path.join(dir, 'kuja.json'), iso: ISO }); await seekTick(p, 3560, 1500); await p.waitForFunction(() => !!window.__spectator.view.viewer._own, null, { timeout: 60000 });
  const shots = () => p.evaluate(() => { const v = window.__spectator.view.viewer; return v.discfx.list.filter((x) => x.type === 'proj').map((x) => ({ of: x.of || 'stream', type: [...v.discfx.bank(18).magi].find(([, r]) => r === x.proj)?.[0] })); });
  await seekTick(p, 3560, 600); const own = await shots(); assert.ok(own.some((x) => x.of === 'burst' && x.type === 53) && !own.some((x) => x.type === 1111), 'timeline shots: ' + JSON.stringify(own)); assert.ok(await p.evaluate(() => window.__spectator.view.viewer.discfx.view.fxv.drawn > 0));
  // the same shot in the stream: drawn once
  await p.evaluate(() => { const v = window.__spectator.view.viewer, S = window.__spectator.view.session, w = v._own; const t0 = S.runs.at(w.a, S.clock, 0).pop().t0 + 8 / 30; S.shots.list.push({ key: 'x1', id: 9999, owner: w.a, char: 18, assists: [], kind: 1, type: 53, t0, t1: null, path: [{ t: t0, x: 0, y: 1, z: 0, yaw: 0, pitch: 0, scale: 32 }] }); });
  await seekTick(p, 3560, 900); const both = (await shots()).filter((x) => x.type === 53); assert.deepEqual([...new Set(both.map((x) => x.of))], ['stream'], JSON.stringify(both));
  // overlay: the name, hits and damage; nothing invented
  const ov = await p.evaluate(() => { const e = document.querySelector('.cine-ex'); return { text: e.textContent, real: e.classList.contains('real'), segs: !!e.querySelector('.cx-segs'), vig: getComputedStyle(e.querySelector('.cx-vig')).display, exp: window.__spectator.view.viewer.renderer.toneMappingExposure, rings: window.__spectator.view.viewer.mfx.imp.length }; });
  assert.ok(!/%/.test(ov.text) && !ov.segs, 'no invented gauge: ' + ov.text); assert.match(ov.text, /1 hit/i); assert.ok(ov.real && ov.vig === 'none' && ov.exp === 1.1, JSON.stringify(ov)); assert.deepEqual(p.errs, []); await p.context().close();
  // Sephiroth's finisher hides the victim and brings them back
  p = await openReplay(env, { replay: path.join(dir, 'sephiroth.json'), iso: ISO }); const alpha = () => p.evaluate(() => { const v = window.__spectator.view.viewer; return +v._foeAlpha.toFixed(2); });
  const ticks = d.frames.filter((fr) => fr.f.some((x) => x.i === 1 && x.s === 8500)).map((fr) => [fr.t, fr.f.find((x) => x.i === 1).mt]), tickAt = (T) => ticks.find(([, m]) => m >= T)[0];
  await seekTick(p, tickAt(120), 1500); await p.waitForFunction(() => !!window.__spectator.view.viewer._own, null, { timeout: 60000 }); await seekTick(p, tickAt(120), 400); assert.equal(await alpha(), 1); await seekTick(p, tickAt(250), 500); assert.ok(await alpha() < .05, 'faded out: ' + await alpha()); await seekTick(p, 3400, 500); assert.equal(await alpha(), 1, 'restored'); assert.deepEqual(p.errs, []); await p.context().close();
  // Ultimecia: the ring of arrows (children at the points of a list, channel 26) stands around the victim and stays through the hits
  p = await openReplay(env, { replay: path.join(RP, 'rp_4.json'), iso: ISO }); await seekTick(p, 4700, 1500); await p.waitForFunction(() => !!window.__spectator.view.viewer._own, null, { timeout: 60000 });
  for (const t of [4720, 4750, 4790]) { await seekTick(p, t, 500); const n = await p.evaluate(() => window.__spectator.view.viewer.discfx.view.fxv.drawn); assert.ok(n >= 8, `arrows at ${t}: ${n}`); }
  assert.deepEqual(p.errs, []); await p.context().close();
  // no disc: a dark backdrop, the pair where the fight was, and the stage back afterwards
  p = await openReplay(env, { replay: path.join(RP, 'rec_s20.json') }); await seekTick(p, 3600, 900);
  const st = () => p.evaluate(() => { const v = window.__spectator.view.viewer; return { dark: !!v._dark, arena: v.arena.group.visible, plat: v.platforms && v.platforms.visible, shown: v.fighters.filter((f) => f.group.visible).length, fov: v.cam.fov === v.baseFov, z: Math.round(v.fighters[1].group.position.z) }; });
  const a = await st(); assert.deepEqual({ ...a, plat: !!a.plat }, { dark: true, arena: false, plat: false, shown: 2, fov: true, z: a.z }); assert.ok(a.z > 20); await seekTick(p, 3400, 500); const b = await st(); assert.ok(!b.dark && b.arena && b.fov && b.shown > 2, JSON.stringify(b)); assert.deepEqual(p.errs, []);
  await p.context().close();
  // small screens: the counts stay clear of the corner buttons, and nothing is counted before the first hit
  for (const w of [360, 640, 1000, 1280]) {
    p = await openReplay(env, { replay: path.join(RP, 'rec_s20.json'), w, h: 720 }); await seekTick(p, 3510, 700); assert.equal(await p.evaluate(() => document.querySelector('.cx-stats').textContent), '', 'no count yet');
    await seekTick(p, 3860, 700);
    const o = await p.evaluate(() => { const R = (e) => { const r = e.getBoundingClientRect(); return [r.left, r.top, r.right, r.bottom].map(Math.round); }, st = document.querySelector('.stage'), bs = [...st.parentElement.querySelectorAll('button')].filter((b) => b.offsetParent && !b.closest('.cx-stats')).map((b) => [b.className, ...R(b)]);
      const sp = [...document.querySelectorAll('.cx-stats span')].map(R); return { stage: R(st), sp, hit: bs.filter(([, l, t, r, b]) => sp.some((s) => s[0] < r && s[2] > l && s[1] < b && s[3] > t)) }; });
    const cover = await p.evaluate(() => { const R = (e) => e.getBoundingClientRect(), bars = [...document.querySelectorAll('.cx-bar')].map(R); return [...document.querySelectorAll('.hud .fplate, .hud .hud-clock')].filter((e) => e.offsetParent && bars.some((b) => { const r = R(e); return r.top < b.bottom - 1 && r.bottom > b.top + 1; })).map((e) => e.className); });
    assert.deepEqual(cover, [], w + ': the HUD is out from behind the black bars');
    assert.equal(o.sp.length, 3); assert.deepEqual(o.hit, [], w + ': ' + JSON.stringify(o)); assert.ok(o.sp.every((s) => s[0] >= o.stage[0] && s[2] <= o.stage[2]), JSON.stringify(o));
  }
} finally { await env.stop(); fs.rmSync(dir, { recursive: true, force: true }); }
console.log('s23_burstfx ok'); process.exit(0);
