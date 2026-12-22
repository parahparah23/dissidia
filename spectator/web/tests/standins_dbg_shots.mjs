// Close-ups / frame strips through the debug page's stand-in section (local tuning tool; with ISO=... the real model
// stands next to the stand-in: such PNGs stay in shots/). Args: IDS, ANIM, CAM, T, SCRIPT, HITS, ISO, COSTUME (env
// vars); run with node tests/standins_dbg_shots.mjs.
import { start, page, shot } from './lib2.mjs';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
const env = await start();
const ids = (process.env.IDS || '13').split(',').map(Number), anim = process.env.ANIM || 'idle', camP = process.env.CAM || 'full', ts = (process.env.T || '0').split(',').map(Number), costume = +(process.env.COSTUME || 1);
try {
  const p = await page(env, { w: 900, h: 760 });
  await p.goto(env.url + '#/debug/standins?t=0.001&real=' + (process.env.ISO ? 1 : 0)); await p.waitForSelector('#si-info[data-ready="1"]', { timeout: 60000 });
  if (process.env.ISO) {
    await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
    await p.setInputFiles('#__iso', process.env.ISO); await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
  }
  for (const id of ids) {
    const files = [];
    for (const t of ts) {
      const st = await p.evaluate(async ([id, anim, t, camP, costume, script, hits, real]) => {
        const H = window.__dbgStandins; await H.set({ mode: 'single', char: id, costume, anim, script, hits, real, playing: false, trail: true });
        const s = H.figs()[0].si.scale, cams = { full: [[2.4 * s + 0.4, 1.3 * s, 3.4 * s + 0.6], [real ? 0.1 : 0, 0.95 * s, 0.4]], head: [[0.35 * s, 1.62 * s, 0.95 * s], [0, 1.58 * s, 0]], side: [[4.2 * s, 1.2 * s, 0.6], [0, 0.95 * s, 0.6]], top: [[0.01, 6 * s, 1.2], [0, 0.5, 1.2]], front: [[0, 1.2 * s, 4.4 * s], [real ? 0.1 : 0, 0.95 * s, 0]] };
        return H.set({ t, cam: { pos: cams[camP][0], target: cams[camP][1] } });
      }, [id, anim, t, camP, costume, +(process.env.SCRIPT || 10000), process.env.HITS || '', !!process.env.ISO]);
      const f = await shot(p, `dbg_${id}_${anim.replace(/[:]/g, '-')}_${camP}_t${t}`, { clip: await p.evaluate(() => { const r = document.querySelector('.dbg-view').getBoundingClientRect(); return { x: r.x, y: r.y, width: r.width, height: r.height }; }) });
      files.push(f); console.log(id, t, JSON.stringify(st));
    }
    if (files.length > 1) { const out = path.join(path.dirname(files[0]), `strip_${id}_${anim.replace(/[:]/g, '-')}_${camP}.png`); execFileSync('montage', [...files, '-tile', files.length + 'x1', '-geometry', '+2+0', '-background', '#000', out]); console.log('strip', out); }
  }
  console.log('errors', p.errs.slice(0, 5));
} finally { await env.stop(); }
