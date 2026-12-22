// The banter layer of the match viewer (hooked from ui/matchview.js with one construct / dispose pair):
//  * the INTRO at the match start: the camera frames each speaker in turn, a nameplate + the caption (when the game sent its text), the voice line from the viewer's disc; skippable,
//    over by itself after the last line, never shown for a seek past it (the overlay is a function of the session clock);
//  * the ENTRANCE line when a partner tags in / is called in: voice + a small caption bubble near the incoming fighter.
//    In the 3D view the intro is a cinematic: a close-up of each speaker playing the intro pose, letterbox, HUD hidden,
//    then a pull back to the fight camera; tag-in lines get a picture-in-picture. Lines retail does not play
//    (`unplayed`) come first (lines.js layoutLines). Streams without BANTER events get nothing: no line is invented.
import { h } from '../ui/dom.js';
import { charName } from '../protocol.js';
import { collectLines, introOf, lineAt, lineLength, layoutLines, OPEN, PIP_MAX, INTRO_TAIL } from './lines.js';
import { loadLine } from './voice.js';
import { playPcm, audible, live } from '../audio/engine.js';
import { isoState, onDisc } from '../iso/state.js';

const BAR_TOP = .1, BAR_BOTTOM = .17;   // letterbox bars (fractions of the stage height; css .banter-bar)
export class BanterLayer {
  /** mv = the MatchView (session, match, stage, viewer, cam, focus, mode) */
  constructor(mv) {
    this.mv = mv; this.s = mv.session; this.disposed = false; this.lines = []; this.nev = -1; this.intro = null; this.skipped = false;
    this.started = new Set(); this.voice = null; this.lens = new Map(); this.camFid = -2; this.shownKey = ''; this.frozen = new Map(); this.warming = new Set(); this.raw = []; this.layKey = ''; this.shotKey = '';
    this.el = h('div', { class: 'banter-layer', 'aria-live': 'polite' });
    this.plate = h('div', { class: 'banter-plate', hidden: true }, h('b', { class: 'bn-name' }), h('span', { class: 'bn-text' }));
    this.bubble = h('div', { class: 'banter-bubble', hidden: true }, h('b', { class: 'bn-name' }), h('span', { class: 'bn-text' }));
    this.skip = h('button', { class: 'btn small banter-skip', type: 'button', hidden: true, onclick: () => this.skipIntro() }, 'Skip intro');
    this.barT = h('div', { class: 'banter-bar top' }); this.barB = h('div', { class: 'banter-bar bottom' }); this.vig = h('div', { class: 'banter-vig' });
    this.pip = h('div', { class: 'banter-pip', hidden: true });
    this.el.append(this.vig, this.barT, this.barB, this.pip, this.plate, this.bubble, this.skip); mv.stage.append(this.el);
    this.stats = { lines: 0, voices: 0, intro: false, shown: [], skips: 0 };
    if (typeof window !== 'undefined') window.__banter = this.stats;
    this.unSess = this.s.on((e) => { if (e.k === '_seek') this.onSeek(); });
    this.unIso = onDisc(() => { this.warming.clear(); this.nev = -1; this.layKey = ''; });   // a disc arrived: decode the intro lines now
    this.raf = requestAnimationFrame(() => this.frame());
  }
  refresh() {
    const n = this.s.eventLog.length, key = n + ':' + this.lens.size + ':' + (this.s.tMin == null ? '' : this.s.tMin.toFixed(2)); if (key === this.layKey) return;
    if (n !== this.nev) { this.nev = n; this.raw = collectLines(this.s.eventLog); this.stats.lines = this.raw.length; for (const l of this.raw) if (l.kindId === OPEN) this.warm(l); }
    this.layKey = key; this.lines = layoutLines(this.raw, this.lens, this.s.tMin == null ? -Infinity : this.s.tMin, this.frozen); this.intro = introOf(this.lines, this.s.tMin);
    this.stats.intro = !!this.intro; this.stats.order = this.lines.filter((l) => l.kindId === OPEN).map((l) => l.line + (l.unplayed ? '*' : ''));
  }
  /** decode the intro lines ahead (their real length packs the unplayed lines against the played one) */
  warm(l) {
    if (this.warming.has(l.line)) return; this.warming.add(l.line);
    loadLine(l.line).then((c) => { if (c && !this.disposed) this.lens.set(l.line, c.seconds); else if (!c) this.warming.delete(l.line); }).catch(() => this.warming.delete(l.line));
  }
  skipIntro() {
    const s = this.s, it = this.intro; if (!it) return; this.skipped = true; this.stats.skips++; this.stopVoice();
    this.restoreCam(); this.show(null, null);
    if (!s.live && s.clock < Math.max(it.end, s.t0)) s.seek(Math.min(Math.max(it.end, s.t0), s.duration));
  }
  onSeek() {
    this.stopVoice(); this.started.clear(); this.shownKey = '\0';   // (not '': the next frame must re-evaluate and hide what is stale)
    this.refresh(); if (this.intro && this.s.clock <= this.intro.start + 0.5) this.skipped = false;   // back to the start: the intro plays again
  }
  introOn(t) { const it = this.intro; return !!it && !this.skipped && t >= it.start - 0.05 && t < it.end; }
  stopVoice() { if (this.voice) { try { this.voice.stop(); } catch (e) { /* ended */ } this.voice = null; } this.voiceKey = ''; }
  restoreShot() { const v = this.mv.viewer; if (this.shotKey && v && v.setBanterShot) v.setBanterShot(null); this.shotKey = ''; this.el.classList.remove('cine3d'); this.mv.stage.classList.remove('banter-cine'); this.pip.hidden = true; this.bubble.classList.remove('under-pip'); }
  restoreCam() { this.restoreShot(); const mv = this.mv; if (this.camFid !== -2 && mv.viewer && mv.viewer.setCamera) { mv.viewer.setCamera(mv.cam, mv.focus); } this.camFid = -2; }
  who(fid, charId) { const f = this.mv.match.fighters[fid]; return { name: charId ? charName(charId) : f ? charName(f.charId) : '', team: f ? this.mv.match.teams[f.team] : null }; }   // (the line's own character: a tag-in's body keeps the header's slot character)
  show(line, kind) {
    const key = line ? line.line + '@' + line.ts.toFixed(2) + kind : ''; if (key === this.shownKey) return; this.shownKey = key;
    this.plate.hidden = this.bubble.hidden = true; this.el.classList.remove('intro-on');
    if (!line) return;
    const w = this.who(line.src, line.charId), box = kind === 'intro' ? this.plate : this.bubble;
    box.querySelector('.bn-name').textContent = w.name; box.querySelector('.bn-text').textContent = line.text || ''; box.style.setProperty('--c', w.team ? w.team.color : '#f6dc8c');
    box.classList.toggle('no-text', !line.text); box.hidden = false; if (kind === 'intro') this.el.classList.add('intro-on');
    this.stats.shown.push((kind === 'intro' ? 'intro:' : 'enter:') + w.name + ':' + (line.text || '')); if (this.stats.shown.length > 30) this.stats.shown.shift();
  }
  frame() {
    if (this.disposed) return; this.raf = requestAnimationFrame(() => this.frame());
    const s = this.s; if (!s.frames.length) return; this.refresh();
    const t = s.clock; if (!this.lines.length) { return; }
    for (const l of this.lines) { if (l.ts > t) break; if (l.unplayed) { const k = l.line + '@' + l.ts0.toFixed(2); if (!this.frozen.has(k)) this.frozen.set(k, l.ts); } }   // (a line that started keeps its place)
    const on = this.introOn(t), cur = lineAt(this.lines, t, this.lens), v = this.mv.viewer, is3d = !!(v && v.kind === '3d' && v.setBanterShot);
    // intro lines: nameplate + camera on the speaker; entrance lines: a bubble at the incoming fighter (3D: a picture-in-picture close-up)
    const introLine = on && cur && cur.kindId === OPEN ? cur : null, enter = cur && cur.kindId !== OPEN ? cur : null;
    this.skip.hidden = !on;
    // 3D: the close-up stays on the last speaker through a pause between lines and lets go during the tail after the last line
    let held = introLine; if (on && !held && this.intro && t < this.intro.end - INTRO_TAIL) for (const l of this.intro.lines) if (l.ts <= t) held = l;
    const cine = is3d && this.mv.cam !== 'free' && held && held.src >= 0, pipOn = is3d && enter && enter.src >= 0 && t - enter.ts < PIP_MAX && !on;
    if (cine) { this.shot3d(held, t, 'full'); this.show(introLine, 'intro'); } else if (pipOn) { this.shot3d(enter, t, 'pip'); this.show(enter, 'enter'); }
    else { this.restoreShot(); if (introLine) { this.show(introLine, 'intro'); if (!is3d || this.mv.cam === 'free') this.frameCam(introLine.src); } else if (enter && !is3d) { this.show(enter, 'enter'); this.placeBubble(enter.src); this.restoreCam(); } else { this.show(null, null); if (!on) this.restoreCam(); } }
    this.playDue(t);
  }
  /** hand the 3D viewer this frame's close-up (a function of the session clock only: pause / seek / replay just work) */
  shot3d(l, t, mode) {
    const v = this.mv.viewer, st = this.mv.stage, W = st.clientWidth || 800, H = st.clientHeight || 450, len = lineLength(l, this.lens.get(l.line));
    const shot = { fid: l.src, t: Math.max(0, t - l.ts), len, mode, cut: l.line + '@' + l.ts0.toFixed(2), side: l.src % 2 ? -1 : 1, vis: mode === 'full' ? 1 - BAR_TOP - BAR_BOTTOM : 1, anim: l.anim || null, rect: null };
    if (mode === 'pip') {
      const w = Math.round(Math.max(150, Math.min(W * .3, 320))), hp = Math.round(w * .8), x = 12, y = Math.round(Math.max(12, H * .1));; /* top left: the plates are at the bottom, the clock in the middle */ shot.rect = { x, y, w, h: hp };
      Object.assign(this.pip.style, { left: x + 'px', top: y + 'px', width: w + 'px', height: hp + 'px' }); const w0 = this.who(l.src, l.charId); this.pip.style.setProperty('--c', w0.team ? w0.team.color : '#f6dc8c'); this.pip.hidden = false;
      Object.assign(this.bubble.style, { left: x + w / 2 + 'px', top: y + hp - 6 + 'px', maxWidth: w - 12 + 'px' }); this.bubble.classList.add('under-pip');
    } else { this.pip.hidden = true; this.bubble.classList.remove('under-pip'); }
    v.setBanterShot(shot); const key = mode + l.src; if (this.shotKey !== key) { this.shotKey = key; this.stats.shots = (this.stats.shots || 0) + 1; }
    this.el.classList.toggle('cine3d', mode === 'full'); this.mv.stage.classList.toggle('banter-cine', mode === 'full'); this.stats.lastShot = { fid: shot.fid, mode, t: +shot.t.toFixed(2), anim: shot.anim };
  }
  frameCam(fid) {
    const mv = this.mv, v = mv.viewer; if (!v || !v.setCamera || fid < 0 || mv.cam === 'free') return;
    if (this.camFid !== fid) { v.setCamera('fighter', fid); this.camFid = fid; }
  }
  placeBubble(fid) {
    const v = this.mv.viewer, p = v && v.project ? v.project(fid) : null; if (!p) { this.bubble.style.left = '50%'; this.bubble.style.top = '30%'; return; }
    const st = this.mv.stage, w = st.clientWidth || 800; this.bubble.style.left = Math.max(110, Math.min(w - 110, p.x)) + 'px'; this.bubble.style.top = Math.max(34, p.y - 120) + 'px';
  }
  /** start the voice of every line whose time has come (and is still running) once per seek epoch; at 1x, not paused */
  playDue(t) {
    const s = this.s; if (s.paused || s.speed !== 1 || !live() || !audible('voice')) return;
    for (const l of this.lines) {
      if (l.ts > t) break; const key = l.line + '@' + l.ts0.toFixed(2); if (this.started.has(key)) continue;
      this.started.add(key);
      if (t - l.ts > 6 || (this.introSkipped(l))) continue;
      this.startLine(l, key);
    }
  }
  introSkipped(l) { return l.kindId === OPEN && this.skipped; }
  async startLine(l, key) {
    const clip = await loadLine(l.line); if (!clip || this.disposed) return;
    this.lens.set(l.line, clip.seconds);
    const s = this.s, off = s.clock - l.ts; if (off > clip.seconds - 0.05 || s.paused || s.speed !== 1 || !live() || !audible('voice')) return;
    this.stopVoice();
    const src = playPcm('voice', clip.channels, clip.rate, { offset: Math.max(0, off), gain: 1, speed: s.scale < 0.9 ? Math.max(0.5, s.scale) : 1, onend: () => { if (this.voice === src) this.voice = null; } });
    if (src) { this.voice = src; this.voiceKey = key; this.stats.voices++; (this.stats.voiceLog || (this.stats.voiceLog = [])).push(l.line); }
  }
  dispose() {
    this.disposed = true; cancelAnimationFrame(this.raf); this.unSess(); this.unIso(); this.stopVoice(); this.restoreCam(); this.el.remove();
  }
}
