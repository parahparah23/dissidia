// Cost of the disc's effects on a real match: frame time against effects off, what Low quality leaves out, and nothing piling up in memory.
//   GL=gpu ISO=<disc.iso> RP=<dir with rp_4.json> node tests/s23_perf.mjs
import assert from 'node:assert/strict'; import fs from 'node:fs'; import path from 'node:path'; import { start } from './lib2.mjs'; import { openReplay, seekTick } from './lib3.mjs';
const { RP, ISO, GL } = process.env, file = RP && path.join(RP, 'rp_4.json'); if (!ISO || !file || !fs.existsSync(file) || GL !== 'gpu') { console.log('skip s23_perf (needs GL=gpu ISO= RP=)'); process.exit(0); }
const env = await start(), med = (a) => [...a].sort((x, y) => x - y)[a.length >> 1], out = {};
/** renders `n` frames from session time a to b as fast as they go and waits for the GPU each time: [ms] and the memory at the end */
const run = (p, a, b, n) => p.evaluate(([a, b, n]) => { const { view, session: s0 } = window.__spectator, v = view.viewer, s = s0 || view.session, gl = v.renderer.getContext(), px = new Uint8Array(4), ms = []; let drawn = 0, kinds = new Set();
  for (let i = 0; i < n; i++) { s.clock = a + (b - a) * i / n; const t = performance.now(); v.render(s.sample(), 1 / 30); gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, px); ms.push(performance.now() - t); const d = v.discfx; drawn += d && d.view.fxv ? d.view.fxv.drawn : 0; if (d) for (const x of d.list) kinds.add(x.of + ':' + x.type); }
  return { ms, drawn, kinds: [...kinds], geo: v.renderer.info.memory.geometries, tex: v.renderer.info.memory.textures }; }, [a, b, n]);
try {
  for (const [name, settings] of [['off', { fx: 'off' }], ['high', {}], ['low', { quality: 'low' }]]) {
    const p = await openReplay(env, { replay: file, iso: ISO, w: 1280, h: 720, settings }); await seekTick(p, 1700, 2500); const end = await p.evaluate(() => (window.__spectator.session || window.__spectator.view.session).duration);
    await run(p, 5, end - 1, 900); const a = await run(p, 5, end - 1, 900), b = name === 'high' ? await run(p, 5, end - 1, 900) : a; out[name] = { med: med(a.ms), p95: [...a.ms].sort((x, y) => x - y)[855], drawn: a.drawn, kinds: a.kinds, geo: [a.geo, b.geo], tex: [a.tex, b.tex] };
    console.log(name, JSON.stringify(out[name])); assert.deepEqual(p.errs, []); await p.context().close();
  }
  assert.ok(out.high.drawn > 1000, 'effects were drawn'); assert.ok(out.high.med <= out.off.med * 1.3 + .3, `median ${out.high.med} ms with effects, ${out.off.med} without`);
  assert.ok(!out.low.kinds.includes('run:fx'), 'Low draws no trails or casts: ' + out.low.kinds); for (const k of ['geo', 'tex']) assert.ok(out.high[k][1] <= out.high[k][0] * 1.05, `${k} grow: ${out.high[k]}`);
} finally { await env.stop(); }
console.log('s23_perf ok'); process.exit(0);
