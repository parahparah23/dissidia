// Multi-kill presentation (DOM + canvas particles; refs #179): "DOUBLE KO" / "TRIPLE KO" banner, victim lines, slow-mo
// and camera hint (view.koShot). Tier 2 is red/white, 3+ gold with a longer orbiting shot. 'calm' (reduced motion) only
// fades: no particles, shake, slow-mo or rays. Quality Low drops rays and link lines and uses fewer particles.
import { h } from '../ui/dom.js';
import { charName, fighterColor } from '../protocol.js';
import { monogram } from '../ui/common.js';
import { charAt } from '../chartrack.js';
import { knobs } from '../quality.js';

const NS = 'http://www.w3.org/2000/svg';
const who = (fx, slot, t) => { const f = fx.match.fighters[slot]; if (!f) return { name: '?', cid: 0, f: null }; const cid = (charAt(fx.match, slot, t) || {}).ch || f.charId; return { name: charName(cid), cid, f }; };

export function playMultiKo(fx, e) {
  const m = e.multi, n = m.n, tier = m.tier, full = fx.level === 'full', low = knobs().level >= 2;
  const ms = tier >= 3 ? 3800 : 2800, now = performance.now();
  const att = who(fx, m.att, e.t), vics = m.victims.map((v) => who(fx, v, e.t));
  fx.top.querySelectorAll('.fx-banner, .fx-mk').forEach((b) => { b.remove(); fx.live.delete(b); });
  fx.banner = { until: now + ms * 0.7, pri: 6 }; fx._koNext = now + ms * 0.7;
  const tc = att.f ? fighterColor(fx.match, att.f) : '#ffd86a';
  const row = h('div', { class: 'mk-who' }, vics.map((v) => h('span', { class: 'mk-v', style: { '--tc': v.f ? fighterColor(fx.match, v.f) : '#fff' } }, v.f ? monogram(v.f) : null, h('b', null, v.name))));
  const el = h('div', { class: `fx-mk t${tier} n${Math.min(n, 5)}${low ? ' low' : ''}`, 'data-n': String(n), style: { '--dur': ms + 'ms', '--tc': tc }, role: 'presentation' },
    h('div', { class: 'mk-flash' }), full && !low ? h('div', { class: 'mk-rays' }) : null,
    h('div', { class: 'mk-band' }, h('small', { class: 'mk-by' }, h('span', null, 'by '), att.f ? monogram(att.f) : null, h('b', null, att.name)), h('b', { class: 'mk-title' }, m.title), row));
  fx.add(el, ms);
  fx.vig.className = 'fx-vignette on gray'; clearTimeout(fx._vt); fx._vt = setTimeout(() => { fx.vig.className = 'fx-vignette'; }, ms);
  // slow motion (the session clock) and shake
  fx.slow(tier >= 3 ? 0.14 : 0.2, tier >= 3 ? 3000 : 2000);
  fx.shake(); if (full && tier >= 3) { fx._later(() => fx.shake(), 330); fx._later(() => fx.shake(), 700); }
  // per victim: ring + flash + particles + the viewer's shatter; the attacker gets a gold ring
  const cols = tier >= 3 ? ['#fff', '#ffe27a', '#ffb02e', '#fff6c8'] : ['#fff', '#ff8a8a', '#ffd0d0', '#ff5050'];
  m.victims.forEach((v, i) => {
    const p = fx.pos(v);
    fx._later(() => { fx.at('fx-ring', p, 900, { '--c': tier >= 3 ? '#ffd86a' : '#ff6a6a' }); fx.at('fx-flash', p, 500); fx.burst(p, tier >= 3 ? 52 : 36, { col: cols, speed: tier >= 3 ? 620 : 520, size: 8, life: 1.2, g: 250, type: 'shard', up: 120 }); if (fx.viewer.shatter && !(low && i > 0)) fx.viewer.shatter(v); }, i * 90);
  });
  { const p = fx.pos(m.att); fx.at('fx-ring', p, 1100, { '--c': '#ffd86a' }); if (tier >= 3) fx.at('fx-ring', p, 1400, { '--c': '#fff6c8', width: '16cqw', height: '16cqw', margin: '-8cqw' }); }
  // links from the attacker to every victim + the attacker's mark, re-projected every frame (fx.update -> updateMultiKo)
  const mk = { att: m.att, victims: m.victims.slice(), until: now + ms * 0.8, t0: now, tier, svg: null, lines: [], mark: null };
  if (!low) {
    const svg = document.createElementNS(NS, 'svg'); svg.setAttribute('class', 'fx-mk-links t' + tier); svg.setAttribute('width', fx.w); svg.setAttribute('height', fx.h);
    for (let i = 0; i < m.victims.length; i++) { const ln = document.createElementNS(NS, 'line'); svg.append(ln); mk.lines.push(ln); }
    fx.add(svg, ms * 0.8); mk.svg = svg;
  }
  mk.mark = fx.add(h('div', { class: 'fx-mk-mark t' + tier, style: { '--tc': tc } }, h('b', null, att.name)), ms * 0.8);
  fx.mk = mk; updateMultiKo(fx);
  // camera: the viewers frame the victims (positions of this moment) with the attacker, then orbit for triples
  if (fx.viewer.koShot && fx.level !== 'off') {
    fx.viewer.koShot({ slots: m.victims.slice(), att: m.att, tier, ms: ms * 0.85, n, calm: fx.level !== 'full' });   // (the viewer reads the victims' places from its own, ground-relative frame)
  }
}

/** per frame: keep the link lines and the attacker mark on the fighters */
export function updateMultiKo(fx) {
  const mk = fx.mk; if (!mk) return;
  if (performance.now() > mk.until) { fx.mk = null; return; }
  const A = fx.pos(mk.att);
  if (mk.svg) mk.victims.forEach((v, i) => { const P = fx.pos(v), ln = mk.lines[i]; ln.setAttribute('x1', A.x); ln.setAttribute('y1', A.y - 24); ln.setAttribute('x2', P.x); ln.setAttribute('y2', P.y - 24); });
  if (mk.mark) { const hw = (mk.mark.offsetWidth || 0) / 2 + 4; mk.mark.style.left = Math.round(Math.max(hw, Math.min(fx.w - hw, A.x))) + 'px'; mk.mark.style.top = Math.round(Math.max(18, Math.min(fx.h - 40, A.y + 6))) + 'px'; }
}
