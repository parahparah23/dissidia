// BANTER close-ups (refs #179): lines the game loaded but did not play (BANTER b bit 7), the intro motion
// (BANTER_ANIM), the 3D cinematic (close-up camera, intro pose, letterbox) and the tag-in picture-in-picture. Fixtures
// are real, anonymised recordings (banter_1v1_real.json, banter_2v2_real.json).
//   node tests/s17_banter_cine.mjs        (ISO=<disc.iso> also checks the real model plays the game's intro motion; screenshots in SHOTS)
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { start, page, shot } from './lib2.mjs';
import { mergeBanter, fromWireEvent, toWireEvent } from '../src/protocol.js';
import { collectLines, introOf, layoutLines, lineLength } from '../src/banter/lines.js';
const here = path.dirname(fileURLToPath(import.meta.url)), fx = (n) => JSON.parse(fs.readFileSync(path.join(here, 'fixtures', n)));
const ISO = process.env.ISO, env = await start(); let fail = 0;
const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
// ---- pure checks: protocol + ordering
{
  const evs = [{ t: 100, k: 'banter', a: 0, b: 128 | (13 << 1), v: 104, x: 'cl_battle_25' }, { t: 100, k: 'banter_text', a: 0, b: 0, v: 104, x: 'Unplayed caption.' }, { t: 100, k: 'banter_anim', a: 0, b: 0, v: 104, x: '1100,3899,120' },
    { t: 100, k: 'banter', a: 1, b: 14 << 1, v: 1, x: 'sf_battle_65' }, { t: 100, k: 'banter_anim', a: 1, b: 0, v: 1, x: '1100,3900' }, { t: 100, k: 'banter_anim', a: 1, b: 0, v: 7, x: 'garbage' }].map(fromWireEvent).filter(Boolean);
  const m = mergeBanter(evs), u = m[0], pl = m[1];
  ok(m.length === 2 && u.unplayed === true && u.charId === 13 && u.kindId === 0 && u.text === 'Unplayed caption.' && u.anim.script === 1100 && u.anim.motion === 3899, 'BANTER bit 7 = unplayed, char id 13 kept, caption + BANTER_ANIM merged');
  ok(pl.unplayed === false && pl.charId === 14 && pl.anim.motion === 3900, 'a played line has no flag and its own anim');
  const w = [].concat(toWireEvent({ ...u, f: 100 }));
  ok(w[0].b === (128 | 26) && w[1].k === 'banter_text' && w[2].k === 'banter_anim' && w[2].x === '1100,3899', 'replay export writes the flag and the anim back');
  const lines = collectLines(m.map((e) => ({ ...e, t: 100 / 30 }))), L = layoutLines(lines);
  ok(L[0].line === 'cl_battle_25' && L[1].line === 'sf_battle_65' && L[0].ts < L[1].ts, 'ordering: the unplayed line first, then the retail line');
  const gap = L[1].ts - (L[0].ts + lineLength(L[0])); ok(Math.abs(gap - 0.5) < 1e-6, 'unplayed line packed 0.5 s before the played one (estimated length): gap ' + gap.toFixed(3));
  const L2 = layoutLines(lines, new Map([['cl_battle_25', 1.5]])); ok(Math.abs(L2[1].ts - (L2[0].ts + 1.5) - 0.5) < 1e-6 && L2[0].ts > L[0].ts, 'a decoded clip packs the line against the played one with its real length');
  const fz = new Map([['cl_battle_25@' + lines[0].ts.toFixed(2), L[0].ts]]); ok(layoutLines(lines, new Map([['cl_battle_25', 1.5]]), -Infinity, fz)[0].ts === L[0].ts, 'a started line keeps its place when its clip is decoded');
  ok(layoutLines(lines, null, L[0].ts + 1)[0].ts >= L[0].ts + 1, 'never earlier than the playback start');
  ok(introOf(L, 0) && introOf(L, 0).lines.length === 2, 'both lines are in the intro');
}
const openFile = async (p, rep, name) => {
  await p.evaluate(async ([rep, name]) => { const mm = await import('/src/memory.js'), pr = await import('/src/protocol.js'); mm.memory.file = { ...pr.parseReplay(rep), name }; location.hash = '#/file'; }, [rep, name]);
  await p.waitForSelector('.stage[data-viewer]', { timeout: 60000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 50 && window.__spectator.view.viewer, null, { timeout: 60000 });
};
const useIso = async (p) => {
  await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
  await p.setInputFiles('#__iso', ISO); await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
  await p.waitForFunction(() => window.__spectator.view.viewer.stage.dataset.models === 'iso', null, { timeout: 300000 });
};
const stageShot = async (p, name) => { const f = path.join(process.env.SHOTS || path.join(here, '..', 'shots'), name + '.png'); fs.mkdirSync(path.dirname(f), { recursive: true }); await p.locator('.stage').screenshot({ path: f }); console.log('shot', f); };
const seek = async (p, t) => { await p.evaluate((t) => { const s = window.__spectator.view.session; s.paused = true; s.seek(t); }, t); await p.waitForFunction((t) => Math.abs(window.__spectator.view.session.clock - t) < 0.05, t); await p.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))); };
const cam = (p) => p.evaluate(() => {   // where the speaker is on the screen, from the viewer's own camera
  const v = window.__spectator.view.viewer, bs = v._bshot; if (!bs) return null; const fi = v.fighters[bs.fid], g = fi.group.position, c = v.cam, P = (y) => { const q = v.tmp.set(g.x, g.y + y, g.z).project(c); return { x: q.x, y: q.y }; };
  const head = P(fi.height * 0.74), feet = P(0), vis = bs.vis || 1;
  return { fid: bs.fid, mode: bs.mode, k: v._bK, headX: head.x, headY: head.y, span: head.y - feet.y, vis, pose: fi.rig && (fi.rig.pose === 'intro' || fi.rig.mi != null ? { standin: fi.kind === 'standin' ? fi.rig.pose : null, mi: fi.kind === 'iso' ? fi.rig.mi : null, map: fi.kind === 'iso' ? (fi.rig.map.get(bs.anim && bs.anim.motion) ?? fi.rig.map.get(bs.anim && bs.anim.script)) : null, viaMotion: fi.kind === 'iso' ? fi.rig.map.has(bs.anim && bs.anim.motion) : null, mf: fi.rig.mf } : null), kind: fi.kind, anim: bs.anim, hudHidden: getComputedStyle(document.querySelector('.stage .hud')).opacity };
});
try {
  // ================= 1v1: both lines, order, close-up, animation
  const p = await page(env, { w: 1280, h: 720 });
  await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d' })));
  await p.goto(env.url); await p.waitForSelector('.mcard');
  await openFile(p, fx('banter_1v1_real.json'), 'banter-1v1');
  if (ISO) await useIso(p);
  const st = await p.evaluate(() => ({ b: window.__banter, t0: window.__spectator.view.session.t0, kind: window.__spectator.view.viewer.kind }));
  ok(st.kind === '3d' && st.b.lines === 2 && st.b.order.join() === 'cl_battle_25*,sf_battle_65', 'real 1v1 recording: both lines arrive, the recording player\'s (flagged *) first: ' + st.b.order.join());
  await p.evaluate(() => { const s = window.__spectator.view.session; s.paused = true; });
  // the intro timeline of this recording
  const lines = await p.evaluate(() => { const b = window.__spectator.view.banter; return b.lines.filter((l) => l.kindId === 0).map((l) => ({ line: l.line, ts: l.ts, text: l.text, unplayed: !!l.unplayed, src: l.src, anim: l.anim, len: 0 })); });
  ok(lines.length === 2 && lines[0].unplayed && lines[0].text && lines[1].text && lines[0].anim && lines[1].anim && lines[0].src === 0 && lines[1].src === 1, 'captions from the player\'s own text bank and the intro motion ids of both speakers: ' + JSON.stringify(lines.map((l) => [l.line, l.text, l.anim])));
  const t1 = lines[0].ts + 1.1, t2 = lines[1].ts + 1.1;
  await seek(p, t1); let c = await cam(p);
  ok(c && c.mode === 'full' && c.fid === 0, 'close-up on the first speaker (the unplayed line): ' + JSON.stringify(c && [c.mode, c.fid]));
  ok(Math.abs(c.headX) < 0.2 && c.headY > -0.1 && c.headY < 0.75 * c.vis + 0.1, 'speaker is centred (head at ' + c.headX.toFixed(2) + ', ' + c.headY.toFixed(2) + ' in NDC)');
  ok(c.span > 1.0, 'speaker fills the frame (feet-to-head spans ' + c.span.toFixed(2) + ' of the 2.0 screen height)');
  ok(c.k > 0.95 && parseFloat(c.hudHidden) < 0.1, 'camera fully in the close-up, HUD gives way (opacity ' + c.hudHidden + ')');
  if (ISO) ok(c.kind === 'iso' && c.pose && c.pose.mi != null && c.pose.mi === c.pose.map && c.pose.mf > 5, 'the real model plays the game\'s intro motion ' + c.anim.motion + ' (' + (c.pose && c.pose.viaMotion ? 'by motion id' : 'by the script row') + ') -> animation ' + (c.pose && c.pose.mi) + ' at frame ' + (c.pose && c.pose.mf));
  else ok(c.kind === 'standin' && c.pose && c.pose.standin === 'intro', 'the stand-in plays its intro stance: ' + JSON.stringify(c.pose));
  ok(await p.evaluate(() => /Cloud/i.test(document.querySelector('.banter-plate .bn-name').textContent) && document.querySelector('.banter-plate .bn-text').textContent.length > 5), 'caption plate shows the speaker and caption');
  await stageShot(p, 's17_1v1_' + (ISO ? 'iso' : 'standin') + '_line1');
  const pose1 = ISO ? c.pose.mf : null;
  await seek(p, t1 + 0.8); const c1b = await cam(p); if (ISO) ok(c1b.pose.mf > pose1 + 5, 'the motion advances with the clock (frame ' + pose1 + ' -> ' + c1b.pose.mf + ')');
  await seek(p, t2); c = await cam(p);
  ok(c && c.fid === 1 && c.mode === 'full', 'cut to the second speaker (the retail line): fid ' + (c && c.fid));
  ok(Math.abs(c.headX) < 0.2 && c.span > 1.0, 'second speaker centred and filling (' + c.headX.toFixed(2) + ', span ' + c.span.toFixed(2) + ')');
  await stageShot(p, 's17_1v1_' + (ISO ? 'iso' : 'standin') + '_line2');
  // pull back after the intro
  const endT = await p.evaluate(() => window.__spectator.view.banter.intro.end);
  await seek(p, endT + 0.3); await p.waitForTimeout(900);
  ok(await p.evaluate(() => window.__spectator.view.viewer._bshot === null && window.__spectator.view.viewer._bK < 0.05), 'after the intro the camera pulls back to the fight camera');
  await stageShot(p, 's17_1v1_' + (ISO ? 'iso' : 'standin') + '_pullback');
  // seek into the middle of the fight: nothing; back to the start: the close-up again
  await seek(p, endT + 3); ok(await p.evaluate(() => window.__spectator.view.viewer._bshot === null && document.querySelector('.banter-plate').hidden), 'a seek into the fight shows no close-up: ' + JSON.stringify(await p.evaluate(() => ({ bs: !!window.__spectator.view.viewer._bshot, hid: document.querySelector('.banter-plate').hidden, c: window.__spectator.view.session.clock, d: window.__spectator.view.session.duration, e: window.__spectator.view.banter.intro.end, s: window.__banter.lastShot, sk: window.__spectator.view.banter.skipped }))));
  await seek(p, t1); ok((await cam(p)) !== null, 'seek back: the close-up again');
  // skip
  await p.click('.banter-skip');
  const sk = await p.evaluate(() => ({ t: window.__spectator.view.session.clock, shot: window.__spectator.view.viewer._bshot, bars: document.querySelector('.banter-layer').classList.contains('cine3d'), plateHidden: document.querySelector('.banter-plate').hidden, intro: window.__spectator.view.banter.intro.end }));
  ok(sk.shot === null && !sk.bars && sk.plateHidden && sk.t >= sk.intro - 0.2, 'Skip intro: close-up and bars gone, clock past the intro');
  // free camera: no camera takeover
  await p.evaluate(() => window.__spectator.view.setCam('free')); await seek(p, lines[0].ts + 0.2); await seek(p, t1);
  ok(await p.evaluate(() => window.__spectator.view.viewer._bshot === null), 'Free camera: the viewer\'s own camera is left alone');
  // 2D view: plate only
  await p.evaluate(() => window.__spectator.view.setCam('follow'));
  await p.evaluate(() => { document.querySelector('[aria-label="Switch between 3D and 2D view"]').click(); }); await p.waitForFunction(() => window.__spectator.view.viewer && window.__spectator.view.viewer.kind === '2d');
  await seek(p, lines[0].ts + 0.2); await seek(p, t1); await p.waitForSelector('.banter-plate:not([hidden])');
  ok(await p.evaluate(() => !document.querySelector('.banter-layer').classList.contains('cine3d') && /Cloud/i.test(document.querySelector('.banter-plate .bn-name').textContent)), '2D view keeps the plain caption plate');
  await stageShot(p, 's17_1v1_2d_plate');
  ok(!p.errs.filter((e) => !/403/.test(e)).length, 'no page errors ' + p.errs.filter((e) => !/403/.test(e)).join('|'));
  await p.close();
  // ================= tag 2v2: intro lines of every start-of-battle fighter, tag-in line = picture-in-picture
  if (fs.existsSync(path.join(here, 'fixtures', 'banter_2v2_real.json'))) {
    const q = await page(env, { w: 1280, h: 720 });
    await q.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d' })));
    await q.goto(env.url); await q.waitForSelector('.mcard');
    const rep2 = fx('banter_2v2_real.json'); await openFile(q, rep2, 'banter-2v2');
    if (ISO) await useIso(q);
    const all = await q.evaluate(() => window.__spectator.view.banter.lines.map((l) => ({ line: l.line, ts: l.ts, kind: l.kindId, unplayed: !!l.unplayed, src: l.src, text: l.text, anim: l.anim })));
    console.log(JSON.stringify(all.map((l) => [l.line, +l.ts.toFixed(2), l.kind, l.unplayed ? 'UNPLAYED' : '', l.src])));
    ok(all.filter((l) => l.kind === 0).length >= 3 && all.some((l) => l.unplayed), '2v2: the intro has every fighter\'s line, the loaded-but-silent one flagged');
    const ent = all.find((l) => l.kind === 1); ok(!!ent, '2v2: a tag-in (entrance) line is in the stream: ' + (ent && ent.line));
    const opens = all.filter((l) => l.kind === 0); await seek(q, opens[0].ts + 1.0); await q.waitForFunction(() => window.__spectator.view.viewer._bK > 0.95); const c0 = await cam(q);
    ok(c0 && c0.mode === 'full' && c0.fid === opens[0].src, '2v2: intro close-up on the first speaker');
    await stageShot(q, 's17_2v2_' + (ISO ? 'iso' : 'standin') + '_intro');
    if (ent) {
      await seek(q, ent.ts + 0.8); await q.waitForTimeout(1800); const cp = await cam(q);
      ok(await q.evaluate(() => !!window.__spectator.view.viewer._bshot.rect), 'the inset has a rectangle (the second pass draws it)'); ok(cp && cp.mode === 'pip' && cp.fid === ent.src && cp.k < 0.05, 'tag-in: picture-in-picture close-up of the incoming fighter, the main camera is not moved (k ' + (cp && cp.k) + ')');
      const geo = await q.evaluate(() => { const e = document.querySelector('.banter-pip'), r = e.getBoundingClientRect(), s = document.querySelector('.stage').getBoundingClientRect(), b = document.querySelector('.banter-bubble'); return { hidden: e.hidden, inside: r.left >= s.left && r.right <= s.right && r.top >= s.top && r.bottom <= s.bottom, w: r.width / s.width, bubble: !b.hidden && b.textContent.length > 3, hud: getComputedStyle(document.querySelector('.stage .hud')).opacity }; });
      ok(!geo.hidden && geo.inside && geo.w < 0.4 && geo.bubble && parseFloat(geo.hud) > 0.9, 'the inset sits inside the stage (' + (geo.w * 100).toFixed(0) + '% wide), caption on its lower edge, HUD stays: ' + JSON.stringify(geo));
      await stageShot(q, 's17_2v2_' + (ISO ? 'iso' : 'standin') + '_tagin_pip');
      await seek(q, ent.ts + 3.2); ok(await q.evaluate(() => window.__spectator.view.viewer._bshot === null && document.querySelector('.banter-pip').hidden), 'the inset is brief: gone after 2.4 s');
    }
    ok(!q.errs.filter((e) => !/403/.test(e)).length, 'no page errors (2v2) ' + q.errs.filter((e) => !/403/.test(e)).join('|'));
    await q.close();
  } else console.log('(no banter_2v2_real.json fixture: tag part skipped)');
} finally { await env.stop(); }
console.log(fail ? 'FAILED ' + fail : 'ALL OK'); process.exit(fail ? 1 : 0);
