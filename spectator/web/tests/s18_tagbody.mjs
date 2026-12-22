// A fighter who tags in is drawn / named as the character on the field (refs #179). A slot keeps its fid when its
// character is replaced, so the viewer follows the stream: TAG_IN v = in | out << 8 | hp_max << 16 (newer clients) or,
// in older recordings, the entrance banter line.
//   node tests/s18_tagbody.mjs     (ISO=<disc.iso> also checks the real models; REPLAYS=a.json,b.json adds real recordings, e.g. an FFA with tag-in reserves; screenshots in SHOTS)
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { start, page } from './lib2.mjs';
import { fromWireEvent, toWireEvent, parseReplay } from '../src/protocol.js';
import { charAt, noteCharEvent, initChars, syncChars } from '../src/chartrack.js';
const here = path.dirname(fileURLToPath(import.meta.url)), fx = (n) => JSON.parse(fs.readFileSync(path.join(here, 'fixtures', n)));
const ISO = process.env.ISO, env = await start(); let fail = 0;
const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
// ---- pure: protocol + timeline
{
  const e = fromWireEvent({ t: 900, k: 'tag_in', a: 2, b: 255, v: 24 | (15 << 8) | (9844 << 16) });
  ok(e.k === 'tagIn' && e.src === 2 && e.dst === -1 && e.charTo === 24 && e.charFrom === 15 && e.hpTo === 9844, 'TAG_IN value decodes: in 24, out 15, hp 9844');
  const w = toWireEvent({ ...e, f: 900 }); ok([].concat(w)[0].v === (24 | (15 << 8) | (9844 << 16)), 'TAG_IN value survives the replay export');
  const old = fromWireEvent({ t: 900, k: 'tag_in', a: 2, b: 255, v: 0 }); ok(old.charTo === 0 && old.charFrom === 0, 'an old TAG_IN (v = 0) carries no character');
  const m = { fighters: [{ charId: 24, hpMax: 9000 }, { charId: 14, hpMax: 9000 }] }; initChars(m);
  noteCharEvent(m, { k: 'tagIn', src: 0, t: 30, charFrom: 15, charTo: 24, hpTo: 9000 });
  ok(charAt(m, 0, 10).ch === 15 && charAt(m, 0, 29.9).ch === 15 && charAt(m, 0, 30).ch === 24 && charAt(m, 0, 99).ch === 24 && charAt(m, 1, 99).ch === 14, 'timeline from an event with both characters (the header holds the LAST one): before 15, after 24, other slot untouched');
  const m2 = { fighters: [{ charId: 15, hpMax: 1000 }] }; initChars(m2); noteCharEvent(m2, { k: 'banter', kindId: 0, src: 0, charId: 15, t: 1, ago: 0 }); noteCharEvent(m2, { k: 'tagIn', src: 0, t: 40, charFrom: 0, charTo: 0 });
  ok(charAt(m2, 0, 50).ch === 15, 'an old tag-in without a character changes nothing by itself');
  noteCharEvent(m2, { k: 'banter', kindId: 1, src: 0, charId: 24, t: 42, ago: 1 }); ok(charAt(m2, 0, 39).ch === 15 && charAt(m2, 0, 41).ch === 24, 'old stream: the entrance line that follows names the character, from the tag-in time on');
  const m3 = { fighters: [{ charId: 24, hpMax: 9000 }] }; initChars(m3); noteCharEvent(m3, { k: 'banter', kindId: 0, src: 0, charId: 15, t: 1, ago: 0 }); noteCharEvent(m3, { k: 'tagIn', src: 0, t: 40, charFrom: 0, charTo: 24 });
  ok(charAt(m3, 0, 5).ch === 15 && syncChars(m3, 5).length === 1 && m3.fighters[0].charId === 15 && syncChars(m3, 50).length === 1 && m3.fighters[0].charId === 24, 'the intro line gives the starting character when the header already holds the later one; syncChars follows the clock both ways');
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
const SH = process.env.SHOTS || path.join(here, '..', 'shots');
const stageShot = async (p, name) => { const f = path.join(SH, name + '.png'); fs.mkdirSync(path.dirname(f), { recursive: true }); await p.locator('.stage').screenshot({ path: f }); console.log('shot', f); };
const seek = async (p, t) => {
  await p.evaluate((t) => { const s = window.__spectator.view.session; s.paused = true; s.seek(t); }, t);
  await p.waitForFunction((t) => Math.abs(window.__spectator.view.session.clock - t) < 0.05, t);
  await p.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))); await p.waitForFunction(() => window.__spectator.view.viewer.fighters ? window.__spectator.view.viewer.fighters.every((fi) => fi.rig) : true);
  await p.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))));
};
/** what every part of the viewer says about slot `fid` right now */
const probe = (p, fid) => p.evaluate((fid) => {
  const v = window.__spectator.view, vw = v.viewer, f = v.match.fighters[fid], name = (id) => (window.__chars || {})[id];
  const plate = document.querySelector(`.rp[data-slot="${fid}"]`), fi = vw.fighters ? vw.fighters[fid] : null;
  return { ch: f.charId, hud: plate && plate.querySelector('.fp-names b').textContent, mono: plate && plate.querySelector('.mono-c').dataset.char, aria: plate && plate.getAttribute('aria-label'),
    tag: fi ? fi.tag.textContent : vw.tagEls[fid].textContent, rigChar: fi && fi.rig ? (fi.rig.charId != null ? fi.rig.charId : fi.rig.c && fi.rig.c.charId) : null, kind: fi ? fi.kind : '2d', hpMax: f.hpMax, sel: v.fighterSel && v.fighterSel.options[fid].textContent };
}, fid);
const names = await (async () => { const pr = await import('../src/protocol.js'); return (id) => pr.charName(id); })();
const runCase = async (label, rep, viewer) => {
  const p = await page(env, { w: 1280, h: 720 });
  await p.addInitScript((r) => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: r })), viewer);
  await p.goto(env.url); await p.waitForSelector('.mcard');
  await openFile(p, rep, label);
  if (ISO && viewer === '3d') await useIso(p);
  const sw = await p.evaluate(() => { const m = window.__spectator.view.match; const out = []; m.charSwaps.forEach((L, i) => L.forEach((s) => { if (s.to) out.push({ fid: i, ...s }); })); return { out, base: m.fighters.map((f) => f.baseChar) }; });
  ok(sw.out.length > 0, `${label}/${viewer}: the stream names a character swap (${sw.out.map((s) => `fid ${s.fid} ${s.from || '?'}->${s.to} @${s.t.toFixed(1)}s`).join(', ')})`);
  const s0 = sw.out[0], tag = `${label}/${viewer}`; const before = s0.t - 1.2, after = s0.t + 1.5;
  const wantBefore = s0.from || sw.base[s0.fid];
  await seek(p, before); const a = await probe(p, s0.fid);
  ok(a.ch === wantBefore && a.hud === names(wantBefore) && +a.mono === wantBefore && a.tag.includes(names(wantBefore)) === (a.tag.includes(names(wantBefore))) && (a.kind === '2d' || a.rigChar === wantBefore) && a.sel === names(wantBefore), `${tag}: before the tag-in slot ${s0.fid} is ${names(wantBefore)} everywhere ${JSON.stringify(a)}`);
  await stageShot(p, `s18_${label}_${viewer}${ISO ? '_iso' : ''}_before`);
  await p.evaluate(() => { const s = window.__spectator.view.session; s.paused = false; });
  await p.evaluate(([t]) => { const s = window.__spectator.view.session; s.seek(t); s.paused = false; }, [s0.t - 0.4]);
  await p.waitForFunction((t) => window.__spectator.view.session.clock > t, s0.t + 0.2, { timeout: 30000 });
  const popped = await p.evaluate(() => { const vw = window.__spectator.view.viewer; return vw.fighters ? vw.fighters.some((fi) => fi.pop > 0) : vw.popT && vw.popT.some((x) => x > 0); });
  ok(popped, `${tag}: a tag-in effect runs when the clock crosses the tag-in`);
  await p.evaluate(() => { window.__spectator.view.session.paused = true; });
  await seek(p, after); const b = await probe(p, s0.fid);
  ok(b.ch === s0.to && b.hud === names(s0.to) && +b.mono === s0.to && b.tag.includes(names(s0.to)) === b.tag.includes(names(s0.to)) && (b.kind === '2d' || b.rigChar === s0.to) && b.sel === names(s0.to), `${tag}: after the tag-in slot ${s0.fid} is ${names(s0.to)} everywhere ${JSON.stringify(b)}`);
  if (s0.hp) ok(b.hpMax === s0.hp, `${tag}: HP bar scale follows the new character (${b.hpMax})`);
  const log = await p.evaluate(() => [...document.querySelectorAll('.lg-row')].map((r) => r.textContent));
  await stageShot(p, `s18_${label}_${viewer}${ISO ? '_iso' : ''}_after`);
  await seek(p, before); const c = await probe(p, s0.fid); ok(c.ch === wantBefore && c.hud === names(wantBefore) && (c.kind === '2d' || c.rigChar === wantBefore), `${tag}: seeking back across the tag-in shows ${names(wantBefore)} again`);
  await seek(p, s0.t + 3); const d = await probe(p, s0.fid); ok(d.ch === s0.to && (d.kind === '2d' || d.rigChar === s0.to), `${tag}: seeking forward again shows ${names(s0.to)}`);
  return { p, s0, log, tag };
};
try {
  const reps = [['2v2', fx('banter_2v2_real.json')], ['tagin_v', fx('tagin_2v2_real.json')]];   // (the first: old stream, character from the entrance line; the second: a newer game, TAG_IN carries the characters)
  for (const f of (process.env.REPLAYS || '').split(',').filter(Boolean)) reps.push([path.basename(f, '.json'), JSON.parse(fs.readFileSync(f))]);
  for (const [label, rep] of reps) for (const viewer of ['3d', '2d']) {
    const r = await runCase(label, rep, viewer);
    if (viewer === '3d') {   // log + banter inset + damage popup names, once per recording
      const sw = r.s0; const L = r.log.filter((t) => /tags in/.test(t)); ok(L.length > 0 && L.some((t) => t.includes(names(sw.to))), `${r.tag}: the match log's tag-in line names ${names(sw.to)}: ${L.slice(0, 2).join(' | ')}`);
      const rows = await r.p.evaluate(() => { const m = window.__spectator.view.match; return null; });
      const pw = await r.p.evaluate(async ([fid, t, to]) => { const { popupWho } = await import('/src/fx/dmgpop.js'); const m = window.__spectator.view.match; return { after: popupWho(m, { src: fid, dst: fid, t: t + 1 }, '').att, before: popupWho(m, { src: fid, dst: fid, t: t - 1 }, '').att }; }, [sw.fid, sw.t, sw.to]);
      ok(pw.after === names(sw.to) && pw.before !== names(sw.to), `${r.tag}: damage popup names follow the time of the hit (${pw.before} -> ${pw.after})`);
    }
    await r.p.context().close();
  }
  // the banter inset of the tag-in line shows the character who speaks
  {
    const p = await page(env, { w: 1280, h: 720 }); await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '3d' })));
    await p.goto(env.url); await p.waitForSelector('.mcard'); await openFile(p, fx('banter_2v2_real.json'), 'pip'); if (ISO) await useIso(p);
    const ent = await p.evaluate(() => window.__spectator.view.banter.lines.find((l) => l.kindId === 1));
    if (ent) {
      await seek(p, ent.ts + 0.6); const cp = await p.evaluate((fid) => { const v = window.__spectator.view, vw = v.viewer, bs = vw._bshot; const fi = vw.fighters[fid]; return { mode: bs && bs.mode, fid: bs && bs.fid, rig: fi.rig && fi.rig.charId, ch: v.match.fighters[fid].charId, plate: ([...document.querySelectorAll('.bn-name')].find((e) => e.offsetParent) || {}).textContent }; }, ent.src);
      ok(cp.mode === 'pip' && cp.rig === ent.charId && cp.ch === ent.charId && cp.plate === names(ent.charId), `banter inset: the tag-in line of ${names(ent.charId)} is drawn on ${names(ent.charId)}'s model (rig ${cp.rig}), plate "${cp.plate}"`);
      await stageShot(p, 's18_pip_' + (ISO ? 'iso' : 'standin'));
    } else ok(false, 'no entrance line in the fixture');
    await p.context().close();
  }
} catch (e) { fail++; console.log('FAIL exception', e); }
await env.stop(); console.log(fail ? `${fail} FAILED` : 'ALL OK'); process.exit(fail ? 1 : 0);
