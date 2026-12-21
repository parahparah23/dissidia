// Character face icons (refs #179): every character id resolves the game's icon with a disc and falls back to initials
// without one (the game's HUD portrait, per costume; Aerith from her name strip), the HUD card and the 2D marker use
// them and swap on a tag-in.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { start, page } from './lib2.mjs';
const here = path.dirname(fileURLToPath(import.meta.url)), SH = process.env.SHOTS || path.join(here, '..', 'shots'), ISO = process.env.ISO;
const fx = (n) => JSON.parse(fs.readFileSync(path.join(here, 'fixtures', n)));
const env = await start(); let fail = 0; const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
try {
  const p = await page(env, { w: 1280, h: 720 }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d' })));
  await p.goto(env.url); await p.waitForSelector('.mcard');
  const open = async (rep, name) => { await p.evaluate(async ([rep, name]) => { const mm = await import('/src/memory.js'), pr = await import('/src/protocol.js'); mm.memory.file = { ...pr.parseReplay(rep), name }; location.hash = '#/file'; }, [rep, name]);
    await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 50 && window.__spectator.view.viewer, null, { timeout: 60000 }); };
  const sheet = async () => p.evaluate(async () => {
    const ci = await import('/src/charicon.js'), pr = await import('/src/protocol.js'); const ids = Object.keys(pr.CHARS).map(Number), res = { ids: ids.length, bad: [], src: {}, uniq: new Set() };
    document.getElementById('__sheet')?.remove(); const box = document.createElement('div'); box.id = '__sheet'; box.style.cssText = 'position:fixed;inset:0;z-index:99999;background:#14183a;display:grid;grid-template-columns:repeat(11,1fr);gap:6px;padding:10px;overflow:hidden';
    for (const id of ids) for (const cs of [1, 2, 3]) {
      const c = ci.iconFor(id, cs), src = ci.iconSource(id, cs); res.src[src] = (res.src[src] || 0) + 1;
      if (c) { const t = document.createElement('canvas'); t.width = t.height = 64; t.getContext('2d').drawImage(c, 0, 0, 64, 64); const d = t.getContext('2d').getImageData(0, 0, 64, 64).data; let n = 0; for (let i = 3; i < d.length; i += 4) if (d[i] > 40) n++; if (n < 150) res.bad.push(id + ':' + cs + ' (' + n + ')'); if (cs === 1) res.uniq.add(t.toDataURL()); }
      const el = ci.iconEl(() => [id, cs], 'ci', true); el.style.cssText = 'display:grid;place-items:center;width:64px;height:64px;color:#fff;font:900 20px serif'; box.append(el);
    }
    document.body.append(box); return { ...res, uniq: res.uniq.size };
  });
  await open(fx('banter_2v2_real.json'), 'icons');
  let r = await sheet();
  ok(r.ids === 32 && r.src.disc == null && r.src.initials === 96, `without a disc: no icon for any of ${r.ids} ids (incl. Aerith 33), every badge keeps its initials ${JSON.stringify(r)}`);
  await p.screenshot({ path: path.join(SH, 's19_icons_sheet_nodisc.png') });
  await p.evaluate(() => document.getElementById('__sheet').remove());
  await p.waitForSelector('.rp .mono-c .ci'); await p.screenshot({ path: path.join(SH, 's19_hud_nodisc.png') });
  ok(await p.evaluate(() => [...document.querySelectorAll('.rp .mono-c .ci')].every((c) => c.dataset.icon === 'initials' && c.textContent.length === 2)), 'HUD cards show the initials (e.g. Cl) without a disc');
  if (ISO) {
    await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
    await p.setInputFiles('#__iso', ISO); await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
    await p.waitForFunction(async () => (await import('/src/charicon.js')).discIconsLoaded() >= 90, null, { timeout: 300000 });
    r = await sheet();
    ok(r.bad.length === 0 && r.src.disc === 96 && !r.src.initials && r.uniq === 32, `with the disc: every id x costume is the game's own portrait (disc ${r.src.disc}) ${JSON.stringify(r)}`);
    await p.screenshot({ path: path.join(SH, 's19_icons_sheet_disc.png') });
    await p.evaluate(() => document.getElementById('__sheet').remove());
    await p.waitForFunction(() => [...document.querySelectorAll('.rp .mono-c .ci')].every((c) => c.dataset.icon === 'disc'));
    // tag-in swap: the badge follows the slot's character
    const swap = await p.evaluate(() => { const v = window.__spectator.view, m = v.match; const L = m.charSwaps.flatMap((l, i) => l.filter((s) => s.to).map((s) => ({ ...s, fid: i }))); return L[0]; });
    await p.evaluate((t) => { const s = window.__spectator.view.session; s.paused = true; s.seek(t); }, swap.t - 1); await p.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))));
    const a = await p.evaluate((fid) => document.querySelector(`.rp[data-slot="${fid}"] .mono-c .ci`).dataset.char, swap.fid);
    await p.screenshot({ path: path.join(SH, 's19_hud_disc_before.png') });
    await p.evaluate((t) => window.__spectator.view.session.seek(t), swap.t + 1.5); await p.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))));
    const b = await p.evaluate((fid) => document.querySelector(`.rp[data-slot="${fid}"] .mono-c .ci`).dataset.char, swap.fid);
    await p.screenshot({ path: path.join(SH, 's19_hud_disc_after.png') });
    ok(+a === (swap.from || +a) && +b === swap.to && a !== b, `the HUD face badge swaps with the tag-in (${a} -> ${b})`);
    await p.evaluate(() => { window.__spectator.view.mountViewer && window.__spectator.view.mountViewer('2d'); }); await p.evaluate(() => new Promise((r) => setTimeout(r, 600)));
    await p.screenshot({ path: path.join(SH, 's19_2d_disc_after.png') });
  }
  ok(p.errs.filter((e) => !/Vite serving|woff|403/.test(e)).length === 0, 'no page errors ' + JSON.stringify(p.errs.slice(0, 3)));
} catch (e) { fail++; console.log('FAIL exception', e); }
await env.stop(); console.log(fail ? `${fail} FAILED` : 'ALL OK'); process.exit(fail ? 1 : 0);
