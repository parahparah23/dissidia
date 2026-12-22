// Feral Chaos' EX Burst has three parts: Regnum Dei (a burst), about 20 s of normal fighting on his own field, Nexus Ultimus (a second burst).
//   RP=<dir with feral_141.json> [ISO=<disc.iso>] node tests/s23_feral.mjs
import assert from 'node:assert/strict'; import fs from 'node:fs'; import path from 'node:path';
import { parseReplay } from '../src/protocol.js'; import { Session } from '../src/session.js';
const RP = process.env.RP, ISO = process.env.ISO, file = RP && path.join(RP, 'feral_141.json'); if (!file || !fs.existsSync(file)) { console.log('skip s23_feral (RP=)'); process.exit(0); }
const rep = parseReplay(JSON.parse(fs.readFileSync(file))), S = new Session(rep.match); S.load(rep.frames); const T = (f) => rep.frames.find((x) => x.f >= f).t + 1e-4;
assert.equal(S.bursts.length, 2); for (const f of [3573, 3800, 4228]) { const w = S.fieldAt(T(f)); assert.ok(w && w.a === 5 && w.b === 3, 'field at ' + f); assert.equal(S.sample(T(f)).cine, null); }
for (const f of [3350, 3450, 3560, 4235, 4400, 4416, 4500]) assert.equal(S.fieldAt(T(f)), null, 'no field at ' + f);
{ const o = parseReplay(JSON.parse(fs.readFileSync(path.join(RP, 'rec_s20.json')))), s = new Session(o.match); s.load(o.frames); assert.equal(s.fieldAt(s.bursts[0].t1 + .5), null, 'nobody else has one'); }
{ const m = new Session(rep.match); for (const f of rep.frames) if (f.f >= 3700) m.push({ ...f, ev: [...f.ev] }); assert.ok(!m.fieldAt(T(3800)) || m.fieldAt(T(3800)).a === 5, 'joined in the middle: no wrong pair'); }
const { start } = await import('./lib2.mjs'), { openReplay, seekTick } = await import('./lib3.mjs'); const env = await start();
try {
  for (const iso of ISO ? [null, ISO] : [null]) {
    const p = await openReplay(env, { replay: file, iso }), st = () => p.evaluate(() => { const v = window.__spectator.view.viewer, V = v.cam.position.constructor, vis = v.fighters.map((f) => f.group.visible), scr = [5, 3].map((i) => { const q = v.fighters[i].group.position.clone(); q.y += 1; q.project(v.cam); return [q.x, q.y, q.z]; });
      return { field: !!v._field, own: !!v._own, stage: v.real ? v.real.main.visible : v.arena.group.visible, back: !!(v._bstage && v._bstage.group.visible), vis: vis.map((x, i) => (x ? i : -1)).filter((i) => i >= 0), scr, y: v.fighters[3].group.position.y, tags: v.tags.style.display, fov: v.cam.fov === v.baseFov }; });
    await seekTick(p, 3350, 900); let s = await st(); assert.ok(!s.field && s.stage);
    for (const f of [3580, 3800, 4100, 4220]) { await seekTick(p, f, 1500); s = await st(); assert.deepEqual([s.field, s.stage, s.vis, s.fov], [true, false, [3, 5], true], f + JSON.stringify(s)); assert.ok(s.scr.every((q) => Math.abs(q[0]) < 1 && Math.abs(q[1]) < 1 && q[2] < 1), 'both in the picture at ' + f + JSON.stringify(s.scr)); if (iso) assert.ok(s.back, 'his field is drawn'); assert.notEqual(s.tags, 'none'); }
    await seekTick(p, 4300, 900); s = await st(); assert.ok(!s.field && !s.stage); if (iso) assert.ok(s.own);
    await seekTick(p, 4440, 900); s = await st(); assert.ok(!s.field && !s.own && s.stage && s.vis.length > 2, JSON.stringify(s)); await seekTick(p, 3800, 900); assert.ok((await st()).field, 'seek back');
    if (iso) {   // his last script: TV noise over the close-up, then the picture collapses to a line, a dot and black like an old CRT
      const at = (T) => rep.frames.find((x) => x.fighters[5].script === 8500 && x.fighters[5].mt * 2 >= T).f, look = async (T) => { await seekTick(p, at(T), 700); return p.evaluate(() => { const v = window.__spectator.view.viewer, c = document.createElement('canvas'), W = c.width = 320, H = c.height = 180, x = c.getContext('2d', { willReadFrequently: true }); v.draw(); x.drawImage(v.canvas, 0, 0, W, H);
        const q = x.getImageData(0, 0, W, H).data, lum = (i, j) => (q[(j * W + i) * 4] + q[(j * W + i) * 4 + 1] + q[(j * W + i) * 4 + 2]) / 3, row = (j) => { let n = 0; for (let i = 0; i < W; i++) n += lum(i, j); return n / W; }; let n = 0; for (let j = 20; j < H - 20; j++) n += row(j) / (H - 40); return { mean: n, mid: row(H / 2), up: row(35), own: !!v._own }; }); };
      const tint = () => p.evaluate(() => { const v = window.__spectator.view.viewer, c = []; for (const i of [5, 3]) v.fighters[i].model.traverse((n) => { if (n.isMesh && !n.userData.xray) for (const m of [].concat(n.material)) if (m.color) c.push(m.color.r + m.color.g + m.color.b); }); return Math.max(...c); });
      await seekTick(p, rep.frames.find((x) => x.fighters[5].script === 8104 && x.fighters[5].mt * 2 >= 100).f, 700); assert.equal(await tint(), 0, 'both are black shapes'); { const o = await p.evaluate(() => window.__spectator.view.viewer.discfx.list.filter((x) => x.of === 'run').map((x) => x.recs[0].effect)); assert.ok(o.indexOf(72) >= 0 && o.indexOf(72) < o.indexOf(66), 'ground before swords ' + o); }
      const held = (T) => seekTick(p, at(T), 700).then(() => p.evaluate(() => { const d = window.__spectator.view.viewer.discfx; return d.list.filter((x) => x.recs[0].effect === 66).map((x) => x.end); }));
      assert.ok((await held(20)).every((e) => e > 100 && e < 400), 'the swords end with their motion: ' + JSON.stringify(await held(20)));
      const a = await look(60), l = await look(122), z = await look(150); assert.ok(a.own && a.mean > 30, 'close-up ' + JSON.stringify(a)); assert.ok(await tint() > 1, 'lit again'); assert.ok(l.mid > 60 && l.up < 25, 'a bright line on black ' + JSON.stringify(l)); assert.ok(z.mean < 6, 'black ' + JSON.stringify(z));
    }
    assert.deepEqual(p.errs, []); await p.context().close();
  }
} finally { await env.stop(); }
console.log('s23_feral ok'); process.exit(0);
