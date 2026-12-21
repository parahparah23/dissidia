// Match 6 "has no music" (refs #179) + sound never follows slow motion.   node tests/s15_match6_music.mjs      (mock server + system Chrome, mock ISO; no real disc needed)
//  ROOT CAUSE: with only the saved disc data loaded (Firefox / no file handles: the OPFS archive, no ISO file) the
//  music tracks were stored "when first played", so a track never played before (match 6 = track 98, u_13last.at3, the
//  only bgm event of its 46) was not in the archive: loadBgm -> null, silence, while effects + voices (extracted up
//  front) played.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { start, page } from './lib2.mjs';
import { buildMockIso } from './mock_iso.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const fx = JSON.parse(fs.readFileSync(path.join(here, 'fixtures/match6_bgm.json'), 'utf8'));
let bad = 0; const ok = (c, m) => { console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) bad++; };
const env = await start();
const isoPath = path.join(os.tmpdir(), 'mock_dissidia_iso_s15_' + process.pid + '.iso'); fs.writeFileSync(isoPath, buildMockIso());
const patch = () => {
  window.__starts = []; const sb = AudioBufferSourceNode.prototype.start;
  AudioBufferSourceNode.prototype.start = function (...a) { window.__starts.push({ dur: this.buffer ? +this.buffer.duration.toFixed(3) : 0, rate: this.playbackRate.value, loop: this.loop, off: a[1] || 0 }); return sb.apply(this, a); };
};
async function open(ctxPage) {
  await ctxPage.addInitScript(patch); await ctxPage.addInitScript(() => { delete window.showOpenFilePicker; });
  await ctxPage.goto(env.url); await ctxPage.waitForSelector('#bell'); await ctxPage.mouse.click(5, 5);
}
const loadIso = async (p) => {
  await p.evaluate(() => { if (!document.getElementById('__iso')) document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
  await p.setInputFiles('#__iso', isoPath); await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
};
/** a fake session + MatchAudio in the page; window.__au = { s, a, step(clock, ev?) } */
const setup = (p, events) => p.evaluate(async (events) => {
  const { MatchAudio } = await import('/src/audio/player.js'), subs = new Set();
  const s = { clock: 13.5, speed: 1, paused: false, scale: 1, ended: false, frames: [{}], eventLog: events, on(f) { subs.add(f); return () => subs.delete(f); }, emit(e) { subs.forEach((f) => f(e)); } };
  const a = new MatchAudio({ session: s, match: { id: 6, stage: 16, fighters: [] }, mode: 'replay', viewer: () => null, stage: () => null });
  window.__au = { s, a }; return true;
}, events);
const sndOf = (e) => ({ k: 'snd', kind: 'bgm', src: -1, cue: e.v & 1023, at: e.v >>> 10, on: e.b === 1, t: e.t / 30 });
const events = fx.events.map(sndOf);

try {
  { // ---------------- A: the archive only
    const p = await page(env); await open(p); await loadIso(p);
    await p.evaluate(async () => { await window.__spectator.keepCopy(); });
    const has = await p.evaluate(async () => { const { ISO } = await import('/src/iso/isofs.js'); return ISO.store.has('loose/PSP_GAME/USRDIR/DATA/BGM/MOCK.AT3'); });
    ok(has, 'A: extraction stores the music up front (loose/.../BGM/MOCK.AT3 is in the archive)');
    await p.reload(); await p.waitForFunction(() => window.__spectator.isoState.ready && window.__spectator.isoState.via === 'extract', null, { timeout: 30000 });
    await p.mouse.click(5, 5);
    ok(await p.evaluate(async () => { const { ISO } = await import('/src/iso/isofs.js'); return ISO.file === null && !!ISO.store; }), 'A: only the saved disc data is loaded (no ISO file)');
    await setup(p, events);
    await p.evaluate(({ e0 }) => { const { s } = window.__au; s.clock = e0.t; s.emit(e0); }, { e0: events[0] });
    await p.waitForFunction(() => window.__au.a.bgm, null, { timeout: 60000 });
    ok(true, 'A: match 6 music (track 98) is playing after its first event');
    const first = await p.evaluate(() => { window.__src0 = window.__au.a.bgm; return window.__starts.filter((x) => x.loop).length; }); ok(first === 1, 'A: one looping source started');
    // the whole match: every real bgm event, speeds and slow motion in between
    const rows = await p.evaluate(async ({ events }) => {
      const { s, a } = window.__au, Eng = await import('/src/audio/engine.js'), out = []; let n = 0;
      for (const e of events) {
        n++; s.speed = n % 10 === 3 ? 0.5 : n % 10 === 6 ? 2 : n % 10 === 8 ? 4 : 1; s.scale = n % 7 === 0 ? 0.25 : 1;   // replay speeds + KO slow-mo
        s.clock = e.t; s.emit(e); a.poll();
        const L = Eng.live(); out.push({ t: e.t, same: a.bgm === window.__src0, gain: a.bgm && a.bgm.__gain ? a.bgm.__gain.gain.value : 0, bus: L ? L.buses.music.gain.value : 0, state: L ? L.ctx.state : 'none', speed: s.speed });
      }
      return out;
    }, { events });
    ok(rows.length === 46, 'A: replayed all ' + rows.length + ' bgm events of match 6');
    ok(rows.every((r) => r.same), 'A: the same music source plays after every event (never stopped or restarted), speeds ' + [...new Set(rows.map((r) => r.speed))].join('/'));
    ok(rows.every((r) => r.gain > 0 && r.bus > 0 && r.state === 'running'), 'A: gain > 0 on the track and the music bus, context running, whole match (' + rows[0].gain + ' / ' + rows[0].bus.toFixed(2) + ')');
    const st = await p.evaluate(() => ({ starts: window.__starts.filter((x) => x.loop), music: window.__spectatorAudio.started.music, skipped: window.__spectatorAudio.skipped, bad: window.__starts.filter((x) => x.rate !== 1).length }));
    ok(st.music === 1 && st.starts.length === 1, 'A: music started exactly once for the whole match ' + JSON.stringify(st));
    ok(st.bad === 0, 'A: every started node has playbackRate 1');
    ok(await p.evaluate(() => window.__au.a.wanted() && window.__au.a.wanted().id === 98), 'A: wanted() = track 98 at the end');
    const errs = p.errs.filter((e) => !/410/.test(e)); ok(errs.length === 0, 'A: no page errors ' + errs.join('|')); await p.context().close();
  }
  { // ---------------- B: an archive made before music was stored up front
    const p = await page(env); await open(p); await loadIso(p);
    await p.evaluate(async () => {   // an empty archive of the current version (what an old archive lacks: the music tracks)
      const Ex = await import('/src/iso/extract.js'), { ISO } = await import('/src/iso/isofs.js'); const st = await Ex.storeCreateEmpty({ name: 'old', size: 1, id: 'old' }); ISO.store = st; Ex.enableLazy();
      const { isoGet } = await import('/src/iso/isofs.js'); await Ex.storeAdd('general_archive/main/main.bin', await isoGet('general_archive/main/main.bin'));   // the music table, but no tracks
    });
    await p.reload(); await p.waitForFunction(() => window.__spectator.isoState.ready && window.__spectator.isoState.via === 'extract', null, { timeout: 30000 }); await p.mouse.click(5, 5);
    await setup(p, events);
    await p.evaluate(({ e0 }) => { const { s } = window.__au; s.clock = e0.t; s.emit(e0); }, { e0: events[0] });
    await p.waitForFunction(() => window.__spectator.isoState.musicMissing, null, { timeout: 30000 });
    const r = await p.evaluate(async ({ events }) => {
      const { s, a } = window.__au; for (const e of events.slice(1, 12)) { s.clock = e.t; s.emit(e); a.poll(); }
      return { music: window.__spectatorAudio.started.music, gen: a.bgmGen, failed: [...a.bgmFail], label: document.querySelector('#iso-btn .lbl') && document.querySelector('#iso-btn .lbl').textContent };
    }, { events });
    ok(r.music === 0 && r.failed.includes(98), 'B: archive without the track: no music, and it is remembered as unavailable ' + JSON.stringify(r));
    ok(r.gen < 10, 'B: no retry storm (generation ' + r.gen + ')');
    ok(/Music missing/.test(r.label || ''), 'B: the header says so: "' + r.label + '"');
    await loadIso(p);   // the user picks the ISO again: top up + play
    await p.evaluate(async () => { await window.__spectator.keepCopy(); const { a } = window.__au; a.resync(); });
    await p.waitForFunction(() => window.__au.a.bgm, null, { timeout: 60000 });
    ok(await p.evaluate(() => !window.__spectator.isoState.musicMissing && window.__spectatorAudio.started.music === 1), 'B: after picking the ISO the track is in the archive and the music plays');
    await p.context().close();
  }
  { // ---------------- C: slow motion / replay speed never touch the sound
    const p = await page(env); await open(p); await loadIso(p);
    const ses = [{ k: 'snd', kind: 'bgm', src: -1, cue: 98, at: 11, on: true, t: 13.5 }];
    await setup(p, ses);
    await p.evaluate(() => { const { s } = window.__au; s.clock = 13.5; s.emit(window.__au.s.eventLog[0]); });
    await p.waitForFunction(() => window.__au.a.bgm, null, { timeout: 60000 });
    const clipDur = await p.evaluate(async () => { const Ia = await import('/src/audio/isoaudio.js'); const c = await Ia.loadCue(1810005); return c.pcm.length / c.rate; });
    const run = (speed, scale, cue, kind) => p.evaluate(async ({ speed, scale, cue, kind }) => {
      const { s } = window.__au; s.speed = speed; s.scale = scale; s.scaleTarget = scale; const n0 = window.__starts.length; s.clock += 0.5;
      s.emit({ k: 'snd', kind, src: 0, cue, t: s.clock });
      await new Promise((r) => setTimeout(r, 400));   // the cue decodes (cached after the first) and starts
      return window.__starts.slice(n0).filter((x) => !x.loop);
    }, { speed, scale, cue, kind });
    await run(1, 1, 1810005, 'voice');   // warm the decode cache
    for (const [speed, scale, label] of [[1, 0.25, 'KO slow-mo (scale 0.25)'], [0.5, 1, 'replay 0.5x'], [0.25, 0.3, 'replay 0.25x + slow-mo'], [2, 1, 'replay 2x']]) {
      const v = await run(speed, scale, 1810005, 'voice'), se = await run(speed, scale, 100010, 'se');
      ok(v.length === 1 && v[0].rate === 1 && Math.abs(v[0].dur - clipDur) < 0.01, `C: ${label}: the KO voice plays at rate ${v[0] && v[0].rate} for its full ${v[0] && v[0].dur} s (clip ${clipDur.toFixed(3)} s)`);
      ok(se.length === 1 && se[0].rate === 1, `C: ${label}: sound effect at rate ${se[0] && se[0].rate}`);
    }
    const ff = await run(4, 1, 100010, 'se'), ffv = await run(4, 1, 1810005, 'voice');
    ok(ff.length === 0 && ffv.length === 0, 'C: above 2x effects and voices are skipped');
    ok(await p.evaluate(() => { const { a } = window.__au; a.poll(); return !!a.bgm && a.bgm.__gain.gain.value > 0; }), 'C: the music keeps playing through 4x and slow motion');
    ok(await p.evaluate(() => window.__starts.every((x) => x.rate === 1)), 'C: no node ever started with playbackRate != 1');
    const errs = p.errs.filter((e) => !/410/.test(e)); ok(errs.length === 0, 'C: no page errors ' + errs.join('|')); await p.context().close();
  }
} finally { await env.stop(); fs.rmSync(isoPath, { force: true }); }
console.log(bad ? 'FAILED ' + bad : 'ALL OK'); process.exit(bad ? 1 : 0);
