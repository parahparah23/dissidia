// Audio checks against the mock server (no sleeps: every step waits on a condition), counting real
// AudioScheduledSourceNode.start() calls. A: no ISO (muted until a gesture, synthesised sounds, ambient loop, volumes
// and toggle persist). B: mock ISO (the disc's SE, voice and ATRAC3plus music). C: replay (pause suspends, seek
// restarts the music).
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { start, page } from './lib2.mjs';
import { buildMockIso } from './mock_iso.mjs';

let bad = 0; const ok = (c, m) => { console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) bad++; };
const env = await start();
const isoPath = path.join(os.tmpdir(), 'mock_dissidia_iso_' + process.pid + '.iso'); fs.writeFileSync(isoPath, buildMockIso());
const patch = () => {
  window.__starts = 0; window.__pans = 0; const st = AudioScheduledSourceNode.prototype.start; AudioScheduledSourceNode.prototype.start = function (...a) { window.__starts++; return st.apply(this, a); };
  const sb = AudioBufferSourceNode.prototype.start; if (sb !== st) AudioBufferSourceNode.prototype.start = function (...a) { window.__starts++; return sb.apply(this, a); };   // (sample playback: an own start())
  const cp = AudioContext.prototype.createStereoPanner; AudioContext.prototype.createStereoPanner = function () { window.__pans++; return cp.call(this); };
};
async function openFirst(p, hash) {
  await p.goto(env.url + (hash || '')); await p.waitForSelector('.mcard');
  if (!hash) { const href = await p.$eval('.mcard', (e) => e.getAttribute('href')); await p.goto(env.url + href.replace(/^\//, '')); }   // (no click: a click is the audio gesture)
  await p.waitForSelector('.stage[data-viewer]', { timeout: 90000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 10, null, { timeout: 90000 });
}
async function loadIso(p) {
  await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
  await p.setInputFiles('#__iso', isoPath);
  await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
}
try {
  { // ---------------- A: no ISO
    const p = await page(env); await p.addInitScript(patch);
    await openFirst(p);
    await p.waitForFunction(() => window.__spectator.view.session.eventLog.length > 3, null, { timeout: 60000 });
    const pre = await p.evaluate(() => ({ ctx: window.__spectatorAudio.ctx, starts: window.__starts, unlocked: window.__spectatorAudio.unlocked }));
    ok(pre.ctx === 0 && pre.starts === 0, 'A: muted before the first gesture (no AudioContext, 0 nodes started) ' + JSON.stringify(pre));
    await p.mouse.click(5, 5);
    await p.waitForFunction(() => window.__spectatorAudio.started.se > 0 && window.__spectatorAudio.started.music > 0, null, { timeout: 60000 });
    const a = await p.evaluate(() => ({ ...window.__spectatorAudio, starts: window.__starts, pans: window.__pans }));
    ok(a.ctx === 1 && a.unlocked && a.synth + a.sample > 0 && a.iso === 0 && a.starts >= a.started.se, `A: sounds start on events (se ${a.started.se}, music ${a.started.music}, nodes ${a.starts}, panners ${a.pans}, from iso ${a.iso})`);
    ok(a.last.some((x) => /^se:(synth|sample):(hit|hitBrv|break|ko|ex|summon|tag|chase|wall|assist)/.test(x)), 'A: sound names ' + a.last.slice(-4).join(' '));
    // bundled CC0 samples + music: fetched after the gesture, decoded, played (music with a loopStart for intro tracks), no synth for them
    await p.waitForFunction(() => window.__spectatorAudio.samples && window.__spectatorAudio.samples.loaded > 40 && window.__spectatorAudio.sample > 0 && window.__spectatorAudio.music.some((x) => x.startsWith('sample:')), null, { timeout: 60000 });
    const sm = await p.evaluate(() => ({ s: window.__spectatorAudio.samples, last: window.__spectatorAudio.last.filter((x) => x.includes(':sample:')).slice(-3), music: window.__spectatorAudio.music.slice(), sample: window.__spectatorAudio.sample }));
    ok(sm.s.failed === 0 && sm.s.loaded > 40, 'A: bundled samples loaded ' + JSON.stringify(sm.s) + ' played ' + sm.sample + ' ' + sm.last.join(' '));
    ok(sm.music.some((x) => /^sample:(witches|army|preparing|rock|battle16)$/.test(x)), 'A: bundled battle music started ' + sm.music.join(' '));
    // volumes: Settings sliders, stored
    await p.click('button[aria-label=Settings]');
    await p.$eval('#vol-sfx', (el) => { el.value = 0; el.dispatchEvent(new Event('input', { bubbles: true })); });
    const n1 = await p.evaluate(() => window.__spectatorAudio.started.se);
    await p.waitForFunction((n) => window.__spectatorAudio.skipped > 0 || window.__spectator.view.session.eventLog.length > n, 0, { timeout: 30000 });
    await p.evaluate(() => new Promise((r) => { const s = window.__spectator.view.session, c = s.clock; const t = setInterval(() => { if (s.clock > c + 3) { clearInterval(t); r(); } }, 200); }));
    const n2 = await p.evaluate(() => window.__spectatorAudio.started.se);
    ok(n2 === n1 || n2 - n1 <= 1, `A: SFX volume 0 -> effects are not started (${n1} -> ${n2})`);
    const stored = await p.evaluate(() => JSON.parse(localStorage.getItem('dissidia-spectator-audio')));
    ok(stored.sfx === 0 && stored.master > 0, 'A: volumes stored ' + JSON.stringify(stored));
    await p.$eval('#vol-sfx', (el) => { el.value = 100; el.dispatchEvent(new Event('input', { bubbles: true })); });
    // Sound toggle off silences everything
    await p.click('#bell'); const off = await p.evaluate(() => window.__spectator.alerts.soundOn); ok(off === false, 'A: Sound toggle off');
    const m1 = await p.evaluate(() => window.__spectatorAudio.started.se);
    await p.evaluate(() => new Promise((r) => { const s = window.__spectator.view.session, c = s.clock; const t = setInterval(() => { if (s.clock > c + 3) { clearInterval(t); r(); } }, 200); }));
    const m2 = await p.evaluate(() => window.__spectatorAudio.started.se); ok(m2 === m1, `A: no effects while Sound is off (${m1} -> ${m2})`);
    await p.click('#bell');
    await p.reload(); await p.waitForSelector('.stage[data-viewer]', { timeout: 60000 }).catch(() => {});
    await p.click('button[aria-label=Settings]'); const v = await p.$eval('#vol-master', (el) => el.value); ok(v === '80', 'A: volume kept after reload (' + v + ')');
    ok(p.errs.length === 0, 'A: no page errors ' + p.errs.join('|')); await p.context().close();
  }
  { // ---------------- B: mock ISO
    const p = await page(env); await p.addInitScript(patch);
    await openFirst(p); await p.mouse.click(5, 5);
    await p.waitForFunction(() => window.__spectatorAudio.started.music > 0, null, { timeout: 30000 });   // ambient first
    await loadIso(p);
    await p.waitForFunction(() => { const a = window.__spectatorAudio; return a.started.se > 0 && a.started.voice > 0 && a.started.music > 1 && a.iso >= 3; }, null, { timeout: 60000 }).catch(async () => { console.log('B timeout', JSON.stringify(await p.evaluate(() => ({ ...window.__spectatorAudio, last: undefined, snd: window.__spectator.view.session.eventLog.filter((e) => e.k === 'snd').length, isoReady: window.__spectator.isoState.ready, au: (({ bgmWant, bgmLoading, bgmGen, sawSnd }) => ({ bgmWant, bgmLoading, bgmGen, sawSnd, bgm: !!window.__spectator.view.audio.bgm }))(window.__spectator.view.audio), clock: window.__spectator.view.session.clock, ended: window.__spectator.view.session.endSeen })), null, 1), p.errs); });
    const a = await p.evaluate(() => ({ ...window.__spectatorAudio, starts: window.__starts, pans: window.__pans }));
    const iso = a.last.filter((x) => x.includes(':iso:'));
    ok(iso.some((x) => /^se:iso:1000(10|11)$/.test(x)), 'B: disc sound effect started: ' + iso.filter((x) => x.startsWith('se')).slice(-2).join(' '));
    ok(iso.some((x) => /^voice:iso:18100(05|06)$/.test(x)), 'B: disc voice line started: ' + iso.filter((x) => x.startsWith('voice')).slice(-2).join(' '));
    ok(a.music.includes('iso:MOCK.AT3'), 'B: disc music (ATRAC3plus, decoded in a worker) started: ' + a.music.join(' '));
    ok(a.pans > 0, 'B: positional pan used (' + a.pans + ' panner nodes)');
    const errs = p.errs.filter((e) => !/410/.test(e)); ok(errs.length === 0, 'B: no page errors ' + errs.join('|')); await p.context().close();
  }
  { // ---------------- C: replay, pause / seek
    const p0 = await page(env); await p0.goto(env.url); await p0.waitForSelector('.mcard');
    const id = await p0.evaluate(async () => { const r = await (await fetch('/api/matches')).json(); return r.matches.length ? r.matches[0].id : null; });
    await p0.context().close();
    if (!id) console.log('SKIP C (the mock has no stored match)');
    else {
      const p = await page(env); await p.addInitScript(patch);
      await p.goto(env.url + '#/match/' + encodeURIComponent(id)); await p.waitForSelector('.stage[data-viewer]', { timeout: 90000 });
      await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 60, null, { timeout: 90000 });
      await p.mouse.click(5, 5); await loadIso(p);
      await p.waitForFunction(() => window.__spectatorAudio.started.music > 0 && window.__spectatorAudio.iso > 0, null, { timeout: 90000 });
      await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.syncPlay(); });
      await p.waitForFunction(() => window.__spectatorAudio.state === 'suspended', null, { timeout: 10000 });
      ok(true, 'C: pausing the replay suspends the audio context');
      const m0 = await p.evaluate(() => window.__spectatorAudio.started.music);
      await p.evaluate(() => { const v = window.__spectator.view; v.session.paused = false; v.syncPlay(); v.session.seek(v.session.t0 + 4); });
      await p.waitForFunction(() => window.__spectatorAudio.state === 'running', null, { timeout: 10000 });
      ok(true, 'C: playing again resumes it');
      await p.waitForFunction((n) => window.__spectatorAudio.started.music > n, m0, { timeout: 60000 });
      const mi = await p.evaluate(() => window.__spectatorAudio.music.filter((x) => x === 'iso:MOCK.AT3').length); ok(mi >= 2, 'C: seek restarted the disc music (starts: ' + mi + ')');
      const errs = p.errs.filter((e) => !/410/.test(e)); ok(errs.length === 0, 'C: no page errors ' + errs.join('|')); await p.context().close();
    }
  }
} finally { fs.rmSync(isoPath, { force: true }); await env.stop(); }
console.log(bad ? `${bad} FAILED` : 'audio_check: all ok'); process.exit(bad ? 1 : 0);
