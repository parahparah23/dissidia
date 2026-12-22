// BANTER (refs #179): the intro at the match start and the tag-in line. Synthetic lines (nothing of the game's text): a
// stored 1v1 replay of the mock server and a tag team one get BANTER / BANTER_TEXT events injected, are opened as a
// local replay file and checked:
//   * protocol: the caption chunks merge into the line, the replay round-trips through serialiseReplay / parseReplay
//   * 1v1: the intro plate (speaker name + caption) shows at the match start, the camera frames the speaker, Skip intro seeks past it, a seek past the intro shows none, back to the start shows it again
//   * tag team: the entrance line of an incoming fighter shows a small bubble near him mid-match
//   * the line's voice: with a test decoder (no ATRAC3 encoder exists to make a fixture) and a fake disc entry the voice is started once per line, and not after the seek past it
//   * a replay without BANTER events shows nothing    node tests/s15_banter.mjs     (screenshots in SHOTS)
import { start, page, shot } from './lib2.mjs';
import { mergeBanter, fromWireEvent, toWireEvent } from '../src/protocol.js';
import { collectLines, introOf, lineAt } from '../src/banter/lines.js';
const env = await start(); let fail = 0;
const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
// ---- pure checks
{
  const evs = ['banter', 'banter_text', 'banter_text'].map((k, i) => fromWireEvent({ t: 100, k, a: 1, b: i === 0 ? 0 : i - 1, v: 3, x: i === 0 ? 'zz_battle_9' : i === 1 ? 'Hello there, ' : 'second part' }));
  const m = mergeBanter(evs); ok(m.length === 1 && m[0].k === 'banter' && m[0].text === 'Hello there, second part' && m[0].line === 'zz_battle_9' && m[0].ago === 3, 'caption chunks merge into the BANTER event');
  const w = [].concat(toWireEvent({ ...m[0], f: 100, text: 'x'.repeat(40) })); ok(w.length === 3 && w[0].k === 'banter' && w[1].k === 'banter_text' && w[2].b === 1, 'replay export writes the line and its chunks');
  const l = collectLines([{ ...m[0], t: 100 / 30 }]); ok(Math.abs(l[0].ts - 97 / 30) < 1e-9, 'start = event time minus ago');
  ok(introOf(l, 0) && introOf(l, 0).end > l[0].ts + 2 && introOf([{ ...l[0], kindId: 1 }]) === null && lineAt(l, l[0].ts + 0.5) && !lineAt(l, l[0].ts + 20), 'intro window / lineAt');
}
try {
  const p = await page(env, { w: 1280, h: 760 });
  await p.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '2d' })));
  await p.goto(env.url); await p.waitForSelector('.mcard');
  const replayOf = async (mode) => p.evaluate(async (mode) => {
    const list = await (await fetch('/api/matches?limit=60&mode=' + mode)).json(); const id = list.matches[0].id;
    return (await fetch('/api/matches/' + id + '/replay')).json();
  }, mode);
  // inject: opening lines of fighter 0 then 1 at ticks 20 / 120 (fighter ids are the match's), an entrance line of fighter 1 at tick 600
  const inject = (rep, { enter = false, none = false } = {}) => {
    if (none) return rep;
    const add = (tick, a, b, ago, x, text) => { const fr = rep.frames.find((f) => f.t >= tick) || rep.frames[0]; fr.e = (fr.e || []).concat([{ q: 0, t: fr.t, k: 'banter', a, b, v: ago, x }, ...(text ? [{ q: 0, t: fr.t, k: 'banter_text', a, b: 0, v: ago, x: text }] : [])]); };
    const t0 = rep.frames[0].t;
    add(t0 + 5, 0, 0, 0, 'aa_battle_1', 'Test line one, spoken by the first fighter.');
    add(t0 + 105, 1, 0, 2, 'bb_battle_2', 'Test line two, the reply.');
    if (enter) add(t0 + 600, 1, 1, 0, 'bb_battle_3', 'Test entrance line.');
    return rep;
  };
  const open = async (rep) => {
    await p.evaluate(async (rep) => { const m = await import('/src/memory.js'), pr = await import('/src/protocol.js'); m.memory.file = { ...pr.parseReplay(rep), name: 'banter-test' }; location.hash = '#/file'; }, rep);
    await p.waitForSelector('.stage[data-viewer]', { timeout: 60000 });
    await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100, null, { timeout: 60000 });
  };
  const rep1 = inject(await replayOf('duel'));
  await open(rep1);
  await p.evaluate(() => { const s = window.__spectator.view.session; s.paused = true; s.seek(s.t0); });
  ok(await p.evaluate(() => window.__banter.lines) === 2 && await p.evaluate(() => window.__banter.intro), 'the stream\'s two opening lines are found, an intro exists');
  const t0 = await p.evaluate(() => window.__spectator.view.session.t0);
  // voice: fake disc + decoder; the audio context needs a gesture
  await p.evaluate(() => { const v = window.__banterVoice; v.setLineSource(async () => new Uint8Array(128)); v.setLineDecoder(async () => ({ rate: 22050, channels: [new Float32Array(22050 * 2.5)] })); });
  await p.mouse.click(5, 5);
  await p.evaluate(() => { const s = window.__spectator.view.session; s.paused = false; s.seek(s.t0); });
  await p.waitForFunction(() => (window.__banter.voiceLog || []).length >= 1, null, { timeout: 20000 });
  ok(await p.evaluate(() => window.__banter.voiceLog[0] === 'aa_battle_1'), 'the first line\'s voice starts (decoded by the test decoder from the fake disc entry)');
  await p.waitForFunction(() => (window.__banter.voiceLog || []).length >= 2, null, { timeout: 30000 });
  ok(await p.evaluate(() => window.__banter.voiceLog.join() === 'aa_battle_1,bb_battle_2'), 'then the reply\'s, once each: ' + await p.evaluate(() => window.__banter.voiceLog.join()));
  await p.evaluate(() => { const s = window.__spectator.view.session; s.paused = true; });
  await p.evaluate((t) => window.__spectator.view.session.seek(t), t0 + 0.4); await p.waitForFunction(() => /Test line one/.test((document.querySelector('.banter-plate .bn-text') || {}).textContent || ''));
  const txt = await p.evaluate(() => [document.querySelector('.banter-plate .bn-name').textContent, document.querySelector('.banter-plate .bn-text').textContent, document.querySelector('.banter-skip').hidden, window.__spectator.view.viewer.mode || window.__spectator.view.viewer.cam && window.__spectator.view.viewer.cam.mode]);
  ok(/Test line one/.test(txt[1]) && txt[0].length > 2 && txt[2] === false, 'intro plate shows the first speaker + caption, Skip intro is visible: ' + JSON.stringify(txt));
  ok(await p.evaluate(() => window.__spectator.view.viewer.mode === 'fighter' && window.__spectator.view.viewer.focus === 0), 'camera frames speaker 0');
  await shot(p, 's15_intro_1');
  await p.evaluate((t) => window.__spectator.view.session.seek(t), t0 + 4.5); await p.waitForFunction(() => /Test line two/.test((document.querySelector('.banter-plate .bn-text') || {}).textContent || ''));
  ok(await p.evaluate(() => window.__spectator.view.viewer.focus === 1), 'camera cuts to speaker 1 for the reply');
  await shot(p, 's15_intro_2');
  await p.click('.banter-skip');
  const afterSkip = await p.evaluate(() => ({ t: window.__spectator.view.session.clock, hidden: document.querySelector('.banter-plate').hidden, camOk: window.__spectator.view.viewer.mode === window.__spectator.view.cam }));
  ok(afterSkip.hidden && afterSkip.t > t0 + 6 && afterSkip.camOk, 'Skip intro seeks past the intro, plate gone, camera restored ' + JSON.stringify(afterSkip));
  await p.evaluate(() => { const s = window.__spectator.view.session; s.seek(s.t0 + 20); });
  await p.waitForFunction(() => true); ok(await p.evaluate(() => document.querySelector('.banter-plate').hidden), 'a seek past the intro shows no intro');
  await p.evaluate((t) => window.__spectator.view.session.seek(t), t0 + 0.2); await p.waitForSelector('.banter-plate:not([hidden])');
  ok(true, 'seek back to the start: the intro plays again');
  await p.close();
  // ---- tag team entrance line
  const q = await page(env, { w: 1280, h: 760 });
  await q.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '2d' })));
  await q.goto(env.url); await q.waitForSelector('.mcard');
  const repT = await q.evaluate(async () => { const l = await (await fetch('/api/matches?limit=80')).json(); const m = l.matches.find((x) => /tag2/.test(x.mode)) || l.matches[0]; return (await fetch('/api/matches/' + m.id + '/replay')).json(); });
  inject(repT, { enter: true });
  await q.evaluate(async (rep) => { const m = await import('/src/memory.js'), pr = await import('/src/protocol.js'); m.memory.file = { ...pr.parseReplay(rep), name: 'banter-tag' }; location.hash = '#/file'; }, repT);
  await q.waitForSelector('.stage[data-viewer]', { timeout: 60000 }); await q.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 700, null, { timeout: 60000 });
  await q.evaluate(() => { const s = window.__spectator.view.session; s.paused = true; s.seek(s.t0 + 600 / 30 + 0.5); });
  await q.waitForSelector('.banter-bubble:not([hidden])');
  const bub = await q.evaluate(() => { const b = document.querySelector('.banter-bubble'), r = b.getBoundingClientRect(), st = document.querySelector('.stage').getBoundingClientRect(); return { text: b.querySelector('.bn-text').textContent, inside: r.left >= st.left && r.right <= st.right && r.top >= st.top, plate: document.querySelector('.banter-plate').hidden }; });
  ok(/Test entrance line/.test(bub.text) && bub.inside && bub.plate, 'tag-in line: a small bubble in the stage, no intro plate ' + JSON.stringify(bub));
  await shot(q, 's15_tagin_bubble');
  await q.close();
  // ---- pre-roll: the stream starts after the intro (tag battles): the first frame carries lines that began 8 s / 5 s earlier -> playback starts before t0, the intro shows, Skip lands at t0
  const w = await page(env, { w: 1280, h: 760 });
  await w.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '2d' })));
  await w.goto(env.url); await w.waitForSelector('.mcard');
  const repP = await w.evaluate(async () => { const l = await (await fetch('/api/matches?limit=3&mode=duel')).json(); return (await fetch('/api/matches/' + l.matches[0].id + '/replay')).json(); });
  { const fr = repP.frames[0]; fr.e = (fr.e || []).concat([{ q: 0, t: fr.t, k: 'banter', a: 0, b: 0, v: 240, x: 'aa_battle_1' }, { q: 0, t: fr.t, k: 'banter_text', a: 0, b: 0, v: 240, x: 'Pre-roll line one.' },
    { q: 0, t: fr.t, k: 'banter', a: 1, b: 0, v: 150, x: 'bb_battle_2' }, { q: 0, t: fr.t, k: 'banter_text', a: 1, b: 0, v: 150, x: 'Pre-roll line two.' }]); }
  await w.evaluate(async (rep) => { const m = await import('/src/memory.js'), pr = await import('/src/protocol.js'); m.memory.file = { ...pr.parseReplay(rep), name: 'preroll' }; location.hash = '#/file'; }, repP);
  await w.waitForSelector('.stage[data-viewer]', { timeout: 60000 }); await w.waitForSelector('.banter-plate:not([hidden])', { timeout: 30000 });
  const pr = await w.evaluate(() => { const s = window.__spectator.view.session; return { lead: s.t0 - s.tMin, clockBeforeT0: s.clock < s.t0, text: document.querySelector('.banter-plate .bn-text').textContent }; });
  ok(Math.abs(pr.lead - 8) < 0.05 && pr.clockBeforeT0 && /Pre-roll line one/.test(pr.text), 'pre-roll: playback starts 8 s before the first frame with the first line showing ' + JSON.stringify(pr));
  await shot(w, 's15_preroll');
  await w.waitForFunction(() => /Pre-roll line two/.test((document.querySelector('.banter-plate .bn-text') || {}).textContent || ''), null, { timeout: 20000 });
  ok(true, 'the second line follows 3 s later');
  await w.click('.banter-skip');
  ok(await w.evaluate(() => window.__spectator.view.session.clock >= window.__spectator.view.session.t0 - 1e-6 && document.querySelector('.banter-plate').hidden), 'Skip intro lands on the first frame');
  await w.close();
  // ---- no banter events: nothing
  const r = await page(env, { w: 1000, h: 700 });
  await r.addInitScript(() => localStorage.setItem('dissidia-spectator-settings', JSON.stringify({ renderer: '2d' })));
  await r.goto(env.url); await r.waitForSelector('.mcard');
  const rep0 = await r.evaluate(async () => { const l = await (await fetch('/api/matches?limit=3')).json(); return (await fetch('/api/matches/' + l.matches[0].id + '/replay')).json(); });
  await r.evaluate(async (rep) => { const m = await import('/src/memory.js'), pr = await import('/src/protocol.js'); m.memory.file = { ...pr.parseReplay(rep), name: 'none' }; location.hash = '#/file'; }, rep0);
  await r.waitForSelector('.stage[data-viewer]', { timeout: 60000 }); await r.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100);
  ok(await r.evaluate(() => window.__banter.lines === 0 && document.querySelector('.banter-plate').hidden && document.querySelector('.banter-skip').hidden), 'a replay without banter events shows no intro');
  const errs = r.errs.filter((e) => !/403/.test(e)); ok(!errs.length, 'no page errors ' + errs.join('|'));
} finally { await env.stop(); }
console.log(fail ? 'FAILED ' + fail : 'ALL OK'); process.exit(fail ? 1 : 0);
