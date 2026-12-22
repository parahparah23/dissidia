// Debug: audio board. Bundled CC0 samples (each variant), the synthesised sounds, the bundled music, and (with a loaded
// disc) any sound-bank cue id and disc music by bgm id. Sound needs one click first and the header's sound toggle on.
import { h } from '../ui/dom.js';
import { SFX, MUSIC, MUSIC_IDS } from '../audio/samplemap.js';
import { synth, synthNames } from '../audio/synth.js';
import { playSample, preloadSfx } from '../audio/samples.js';
import { BattleMusic } from '../audio/music.js';
import { stats, live, playPcm } from '../audio/engine.js';
import { isoAudioAvailable, loadCue, bgmFiles, loadBgm } from '../audio/isoaudio.js';
import { alerts } from '../alerts.js';

export default {
  mount(el) {
    let music = null, pcmSrc = null;
    const status = h('p', { class: 'dbg-note', id: 'au-status' }), log = h('p', { class: 'dbg-note', id: 'au-log' });
    const say = (t) => { log.textContent = t; };
    const upd = () => { status.textContent = `Audio context: ${live() ? 'running' : 'locked or muted'} (click any button to unlock; sound toggle ${alerts.soundOn ? 'on' : 'OFF'}) · started se ${stats.started.se}, voice ${stats.started.voice}, music ${stats.started.music} · disc banks: ${isoAudioAvailable() ? 'available' : 'no disc'}`; };
    const stopAll = () => { if (music) { music.stop(); music = null; } if (pcmSrc) { try { pcmSrc.stop(); } catch (e) { /* done */ } pcmSrc = null; } };
    const btn = (label, fn, id) => h('button', { class: 'btn small', type: 'button', id, onclick: () => { preloadSfx(); fn(); setTimeout(upd, 50); } }, label);
    const cueIn = h('input', { type: 'number', id: 'au-cue', value: 100010, style: { width: '9em' } }), bgmList = h('div', { class: 'dbg-grid', id: 'au-bgm' });
    const playCue = async (c) => { const d = await loadCue(c); if (!d) return say(`cue ${c}: not in any loaded bank`); stopAll(); pcmSrc = playPcm('sfx', d.pcm, d.rate); say(`cue ${c}: bank ${d.bank}, group ${d.group}, slot ${d.slot}, ${(d.pcm.length / d.rate).toFixed(2)} s`); };
    el.append(status,
      h('h2', null, 'Samples (bundled, CC0)'), h('div', { class: 'dbg-grid', id: 'au-sfx' }, Object.keys(SFX).map((n) => btn(`${n} (${SFX[n].files.length})`, () => { if (!playSample(n, { power: 0.6 })) synth(n); say('sample ' + n); }, 'au-s-' + n))),
      h('h2', null, 'Synthesised'), h('div', { class: 'dbg-grid', id: 'au-synth' }, synthNames.map((n) => btn(n, () => { synth(n, { kind: 'ui' }); say('synth ' + n); }))),
      h('h2', null, 'Music (bundled)'), h('div', { class: 'dbg-grid', id: 'au-music' }, MUSIC_IDS.map((id) => btn(MUSIC[id].title, () => { stopAll(); music = new BattleMusic(null); music.id = id; music.start(); say('music ' + id); })), btn('Stop', stopAll, 'au-stop')),
      h('h2', null, 'Disc sound banks'), h('div', { class: 'dbg-row' }, h('label', null, 'Cue id ', cueIn), btn('Play cue', () => playCue(+cueIn.value)), btn('Next', () => { cueIn.value = +cueIn.value + 1; playCue(+cueIn.value); }), btn('Stop', stopAll)),
      h('p', { class: 'dbg-note' }, 'Common battle effects start at 100010, voices at 1810000 + character. Needs a loaded disc.'),
      h('div', { class: 'dbg-row' }, btn('List disc music', async () => { if (!isoAudioAvailable()) return say('no disc loaded'); const t = await bgmFiles(); bgmList.replaceChildren(...[...t].map(([id, f]) => btn(`${id} ${f}`, async () => { say('decoding ' + f + '...'); const d = await loadBgm(id); if (!d) return say('failed'); stopAll(); pcmSrc = playPcm('music', d.channels, d.rate); say(`${f}: ${d.seconds.toFixed(1)} s`); }))); })), bgmList, log);
    upd(); const iv = setInterval(upd, 1000);
    return () => { clearInterval(iv); stopAll(); };
  },
};
