// Blockout vs the real stage, top-down, one image per stage id (left: the real map from your disc, upper surfaces cut
// at the top level + 3 m; right: public/stages/<id>.json boxes by level, colour = height) plus a coverage figure: how
// much of the real upward-facing floor area lies under a box.
import fs from 'node:fs'; import path from 'node:path';
import { start, page, SHOTS } from './lib.mjs';
const ISO = process.env.ISO; if (!ISO) { console.error('Set ISO=...'); process.exit(2); }
const env = await start();
try {
  const p = await page(env, { w: 900, h: 700 }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '2d', fx: 'off' })));
  p.on('console', (c) => { if (/stage sheet/.test(c.text())) console.log(c.text()); });
  await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' });
  await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); }); await p.setInputFiles('#__iso', ISO);
  await p.evaluate(() => window.__spectator.useIsoFile(document.getElementById('__iso').files[0]));
  const ids = process.env.IDS ? process.env.IDS.split(',').map(Number) : [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 15, 16, 17, 18, 19, 20, 21];
  for (const id of ids) {
    const r = await p.evaluate(async (id) => {
      const { THREE } = await import('/src/view3d/three_export.js'), { buildRealStage } = await import('/src/view3d/realstage.js'), { STAGES } = await import('/src/stages.js');
      const bo = await (await fetch(`/stages/${id}.json`)).json(), rs = await buildRealStage(id, { detail: 'simple', baseY: 0, centre: bo.centre, radius: 9999 });
      const [x0, z0, x1, z1] = bo.bounds, pad = 10, S = 480, span = Math.max(x1 - x0, z1 - z0) + pad * 2, cx = (x0 + x1) / 2, cz = (z0 + z1) / 2, top = Math.max(...bo.levels.map((l) => l.y)) + 3;
      const cv = document.createElement('canvas'); cv.width = cv.height = S; const rd = new THREE.WebGLRenderer({ canvas: cv, preserveDrawingBuffer: true, antialias: true }); rd.setSize(S, S, false); rd.localClippingEnabled = false;
      rd.clippingPlanes = [new THREE.Plane(new THREE.Vector3(0, -1, 0), top)]; rd.setClearColor(0x05060f);
      const sc = new THREE.Scene(); sc.add(rs.main); const cam = new THREE.OrthographicCamera(-span / 2, span / 2, span / 2, -span / 2, 0.1, 5000); cam.position.set(cx, 1500, cz); cam.up.set(0, 0, -1); cam.lookAt(cx, 0, cz); rd.render(sc, cam);
      // coverage: upward floor area of the real map (inside the box bounds) under a box of the matching level
      let tot = 0, cov = 0; const E = 1;
      for (const g of (await import('/src/iso/stageload.js')).loadStageData ? [] : []) { /* (placeholder) */ }
      const { loadStageData } = await import('/src/iso/stageload.js'), sd = await loadStageData(id);
      for (const g of sd.data.groups) { if (g.layer === 'sky') continue; const P = g.pos, I = g.idx;
        for (let i = 0; i < I.length; i += 3) { const a = I[i] * 3, b = I[i + 1] * 3, c = I[i + 2] * 3, ux = P[b] - P[a], uy = P[b + 1] - P[a + 1], uz = P[b + 2] - P[a + 2], vx = P[c] - P[a], vy = P[c + 1] - P[a + 1], vz = P[c + 2] - P[a + 2];
          const nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, len = Math.hypot(nx, ny, nz); if (len < 1e-6 || ny / len < .75) continue; const ar = ny / 2; if (ar < .05) continue;
          const mx = (P[a] + P[b] + P[c]) / 3, mz = (P[a + 2] + P[b + 2] + P[c + 2]) / 3, my = (P[a + 1] + P[b + 1] + P[c + 1]) / 3; if (mx < x0 || mx > x1 || mz < z0 || mz > z1) continue;
          if (!bo.levels.some((l) => Math.abs(l.y - my) < 1.6)) { /* not on any level: counted as uncovered only if big */ }
          tot += ar; let hit = false; for (const l of bo.levels) { if (Math.abs(l.y - my) > 1.6) continue; for (const q of l.boxes) if (mx >= q[0] - E && mx <= q[2] + E && mz >= q[1] - E && mz <= q[3] + E) { hit = true; break; } if (hit) break; } if (hit) cov += ar; } }
      const out = document.createElement('canvas'); out.width = S * 2 + 10; out.height = S + 24; const c = out.getContext('2d'); c.fillStyle = '#0a0d20'; c.fillRect(0, 0, out.width, out.height); c.drawImage(cv, 0, 24);
      const ys = bo.levels.map((l) => l.y), lo = Math.min(...ys), hi = Math.max(...ys), k = S / span; c.save(); c.translate(S + 10, 24); c.fillStyle = '#05060f'; c.fillRect(0, 0, S, S);
      for (const l of [...bo.levels].sort((a, b) => a.y - b.y)) { const t = hi > lo ? (l.y - lo) / (hi - lo) : .5; c.fillStyle = `hsla(${220 - t * 200},70%,${35 + t * 25}%,.75)`; c.strokeStyle = `hsl(${220 - t * 200},80%,70%)`; for (const q of l.boxes) { const X = (q[0] - cx + span / 2) * k, Y = (q[1] - cz + span / 2) * k, w = (q[2] - q[0]) * k, h = (q[3] - q[1]) * k; c.fillRect(X, Y, w, h); c.strokeRect(X, Y, w, h); } }
      c.restore(); c.fillStyle = '#fff'; c.font = '14px sans-serif'; c.fillText(`${id} ${STAGES[id] || ''}: real map (cut at y ${top.toFixed(0)})`, 6, 16); c.fillText(`blockout: ${bo.levels.length} levels, ${bo.levels.reduce((s, l) => s + l.boxes.length, 0)} boxes, floor coverage ${(100 * cov / Math.max(1, tot)).toFixed(0)} %`, S + 16, 16);
      rs.dispose(); rd.dispose(); console.log(`stage sheet ${id}: coverage ${(100 * cov / Math.max(1, tot)).toFixed(1)} % of ${tot.toFixed(0)} m2`);
      return out.toDataURL('image/png');
    }, id);
    fs.writeFileSync(path.join(SHOTS, `blockout_${id}.png`), Buffer.from(r.split(',')[1], 'base64'));
  }
  console.log('errors:', p.errs);
} finally { await env.stop(); }
