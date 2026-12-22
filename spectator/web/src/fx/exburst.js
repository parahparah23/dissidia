// EX Burst presentation (DOM part): while the stream's burst window is open (sample.cine, see session.js) a cinematic
// overlay is shown: letterbox, burst name, hits and damage so far, and the end damage splash (a vignette too while the
// game's own backdrop is not there). It follows the sample, not
// timers, so pause, seek and slow motion stay consistent. Camera and effects are in the viewers.
import { h, fmtNum } from '../ui/dom.js';
import { charName, fighterColor } from '../protocol.js';
import { EL, charElement } from './movefx.js';

const ink = (el) => (el === EL.dark ? '#e2c8ff' : el.core);   // (the dark element's core is nearly black: unreadable as text on the bars)

export class ExBurstOverlay {
  constructor(fx) { this.fx = fx; this.el = null; this.last = null; this.splash = null; this.calm = false; }
  build(cine) {
    const f = this.fx.match.fighters[cine.a], v = this.fx.match.fighters[cine.b], el = EL[charElement(f ? f.charId : 0)] || EL.steel;
    this.title = h('b', { class: 'cx-title' }, 'EX BURST'); this.kicker = h('span', { class: 'cx-kick' }, `${f ? charName(f.charId) : ''}${v ? '  vs  ' + charName(v.charId) : ''}`);
    this.stats = h('div', { class: 'cx-stats' }); this.shownStats = null;
    this.el = h('div', { class: 'cine-ex', 'aria-hidden': 'true' },
      h('div', { class: 'cx-vig' }), h('div', { class: 'cx-bar t' }), h('div', { class: 'cx-bar b' }),
      h('div', { class: 'cx-head' }, this.kicker, this.title),
      this.stats,
      h('div', { class: 'cx-flash' }));
    const vars = { '--ec': el.col, '--ecore': ink(el), '--tc': f ? fighterColor(this.fx.match, f) : '#ffd86a', '--k': 0 }; for (const k in vars) this.el.style.setProperty(k, vars[k]);   // (custom properties need setProperty)
    this.fx.stage.append(this.el); this.shownTitle = '';
  }
  flash() { if (!this.el || this.fx.level !== 'full' || (this.fx.viewer && this.fx.viewer._own)) return; const f = this.el.querySelector('.cx-flash'); f.classList.remove('on'); void f.offsetWidth; f.classList.add('on'); }
  /** called every frame with the sample (null cine = no burst) */
  update(s) {
    const cine = s && s.cine, calm = this.fx.level !== 'full'; if (calm !== this.calm) { this.calm = calm; this.el && this.el.classList.toggle('calm', calm); }
    if (this.fx.level === 'off') { this.drop(); return; }
    if (cine) {
      if (!this.el) { this.build(cine); this.el.classList.toggle('calm', calm); }
      this.el.style.setProperty('--k', cine.k.toFixed(3)); this.fx.stage.style.setProperty('--bars', cine.k.toFixed(3)); this.last = cine;
      const real = !!(this.fx.viewer && this.fx.viewer._own), st = [cine.hits, cine.brv, Math.round(cine.dmg)], key = st.join(); this.el.classList.toggle('real', real);
      if (key !== this.shownStats) { this.shownStats = key; this.stats.replaceChildren(...[[st[0], st[0] === 1 ? 'hit' : 'hits'], [st[1], 'BRV', ' damage'], [st[2], 'HP', ' damage']].filter(([n]) => n > 0).map(([n, label, more]) => h('span', null, h('b', null, fmtNum(n)), ' ' + label, more ? h('i', null, more) : ''))); }
      if (cine.name && cine.name !== this.shownTitle) { this.shownTitle = cine.name; this.title.textContent = cine.name; this.title.classList.remove('pop'); void this.title.offsetWidth; this.title.classList.add('pop'); }
    } else if (this.el) {
      const done = this.last && this.last.w && this.last.w.t1 != null && !this.seeking; const last = this.last; this.drop();
      if (done && last && this.fx.level !== 'off') this.showSplash(last);
    }
    this.seeking = false;
  }
  drop() { if (this.el) { this.el.remove(); this.el = null; this.fx.stage.style.removeProperty('--bars'); } this.last = null; }
  /** a seek removes everything without the splash */
  reset() { this.seeking = true; this.drop(); if (this.splash) { this.splash.remove(); this.splash = null; } }
  showSplash(c) {
    const f = this.fx.match.fighters[c.a], v = this.fx.match.fighters[c.b], el = EL[charElement(f ? f.charId : 0)] || EL.steel, dmg = Math.round(c.dmg);
    if (this.splash) this.splash.remove();
    const num = h('b', { class: 'cx-dmg' }, '0');
    const sp = this.splash = h('div', { class: 'cx-splash' }, h('span', null, 'EX BURST'), c.name ? h('i', null, c.name) : null, num, h('small', null, `${v ? charName(v.charId) : ''}  -  damage`));
    sp.style.setProperty('--ec', el.col); sp.style.setProperty('--ecore', ink(el)); this.fx.stage.append(sp);
    const t0 = performance.now(), calm = this.fx.level !== 'full', step = (t) => { if (!sp.isConnected) return; const k = Math.min(1, (t - t0) / (calm ? 1 : 900)); num.textContent = fmtNum(Math.round(dmg * (1 - Math.pow(1 - k, 3)))); if (k < 1) requestAnimationFrame(step); }; requestAnimationFrame(step);
    setTimeout(() => { sp.remove(); if (this.splash === sp) this.splash = null; }, 2800);
  }
  dispose() { this.drop(); if (this.splash) this.splash.remove(); }
}
