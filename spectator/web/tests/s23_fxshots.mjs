// Contact sheet of attack-effect / EX Burst moments: REPLAY=<replay.json> AT=<tick,tick,..> OUT=<dir> [ISO=<disc>] [CAM=follow] [WAIT=ms] node tests/s23_fxshots.mjs
// -> OUT/<tick>.png and OUT/sheet.png. The pictures hold game art from the disc: keep OUT outside the repository.
import fs from 'node:fs'; import path from 'node:path';
import { start } from './lib2.mjs'; import { openReplay, seekTick } from './lib3.mjs';
const { REPLAY, ISO, OUT, AT } = process.env; if (!REPLAY || !OUT || !AT) { console.error('Set REPLAY=, AT=, OUT='); process.exit(2); }
const ticks = AT.split(',').map(Number); fs.mkdirSync(OUT, { recursive: true });
const env = await start(); let errs = [];
try {
  const p = await openReplay(env, { replay: REPLAY, iso: ISO, w: 960, h: 600, cam: process.env.CAM || 'follow' }); const cells = [];
  for (const t of ticks) {
    await seekTick(p, t, +(process.env.WAIT || 1200));
    const buf = await (await p.$('.stage')).screenshot(); fs.writeFileSync(path.join(OUT, t + '.png'), buf); cells.push([t, buf.toString('base64')]);
  }
  errs = p.errs; const q = await (await env.browser.newContext({ viewport: { width: 1500, height: 400 } })).newPage();
  await q.setContent(`<body style="margin:0;background:#111;color:#fff;font:14px sans-serif;display:grid;grid-template-columns:repeat(4,1fr);gap:4px">${cells.map(([t, b]) => `<figure style="margin:0"><img style="width:100%" src="data:image/png;base64,${b}"><figcaption>${t}</figcaption></figure>`).join('')}</body>`);
  await q.screenshot({ path: path.join(OUT, 'sheet.png'), fullPage: true }); console.log('sheet', path.join(OUT, 'sheet.png'), 'page errors', errs);
} finally { await env.stop(); }
process.exit(errs.length ? 1 : 0);
