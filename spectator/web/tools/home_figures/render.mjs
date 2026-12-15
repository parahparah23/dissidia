// Renders every stand-in to deploy/homepage/fighters/<id>.webp (the homepage's no-disc fighters). POSE=idle T=1.2 OUT=dir IDS=1,2 node tools/home_figures/render.mjs
import { start, page } from '../../tests/lib.mjs';
import fs from 'node:fs'; import path from 'node:path'; import { execFileSync } from 'node:child_process';
const out = process.env.OUT || path.resolve('../../psprecomp/tools/spectate_server/deploy/homepage/fighters'); fs.mkdirSync(out, { recursive: true });
const env = await start();
try {
  const p = await page(env, { w: 700, h: 950 });
  await p.goto(env.url + 'tools/home_figures/index.html'); await p.waitForFunction(() => window.ready, null, { timeout: 60000 });
  const ids = process.env.IDS ? process.env.IDS.split(',').map(Number) : await p.evaluate(() => window.ids);
  for (const id of ids) {
    const url = await p.evaluate(([id, pose, t]) => window.render(id, pose, t), [id, process.env.POSE || 'idle', +(process.env.T || 1.2)]);
    const png = path.join(out, id + '.png'); fs.writeFileSync(png, Buffer.from(url.split(',')[1], 'base64'));
    execFileSync('cwebp', ['-quiet', '-q', '82', '-alpha_q', '90', png, '-o', png.replace(/png$/, 'webp')]); fs.unlinkSync(png);
  }
  console.log('rendered', ids.length, 'errors', p.errs.slice(0, 5));
} finally { await env.stop(); }
