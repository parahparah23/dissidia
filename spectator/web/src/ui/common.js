import { h, fmtClock, fmtAgo, fmtNum, icon } from './dom.js';
import { charName, charInitial, modeName, stageName, teamColor } from '../protocol.js';

import { iconEl } from '../charicon.js';
import { stageArt, playerIcon, seriesLogo, stripArt, playerBits } from '../art.js';
/** the face badge: the disc's HUD portrait or, without a disc, the initials (charicon.js), following the slot's current character */
export const monogram = (f) => h('span', { class: 'mono-c', style: { '--tc': teamColor(f.team) }, 'data-char': f.charId, 'aria-hidden': 'true' }, iconEl(() => [f.charId, f.costume], 'ci', true));
export const faceIcon = (charId, costume = 1) => iconEl(() => [charId, costume], 'ci ci-s', false);
export const playerLabel = (f) => f.human && f.player ? f.player : 'CPU';

/** the "versus" strip of a live card: the eyes of each side's first fighter, the later sides mirrored so that they face the first */
function versus(m) {
  const parts = sidesOf(m).slice(0, 4).map((s, i) => { const el = stripArt(s.fs[0].charId); if (el) { el.style.setProperty('--tc', teamColor(s.team)); if (i % 2) el.classList.add('flip'); } return el; });
  if (parts.length < 2 || !parts.some(Boolean)) return null;
  // two sides face each other across "VS"; three or four stand in a 2 x 2 block (in one row the strips would be too small to see)
  const many = parts.length > 2;
  return h('div', { class: 'mc-vs' + (many ? ' many' : ''), 'aria-hidden': 'true' }, parts.flatMap((p, i) => [i && !many ? h('b', null, 'VS') : null, p || h('span', { class: 'strip' })]));
}

/** Live match card for the lobby (updated in place by update()). */
export function matchCard(m) {
  const rows = m.fighters.map((f, i) => {
    const hpb = h('i'), brb = h('i'), hpn = h('span', { class: 'mc-n hp', 'data-k': 'hp' }, '-'), brn = h('span', { class: 'mc-n brv', 'data-k': 'brv' }, '-');
    const row = h('div', { class: 'mc-row', style: { '--tc': teamColor(f.team) } },
      h('span', { class: 'mc-tc' }),
      h('div', { class: 'mc-who' }, faceIcon(f.charId, f.costume), h('b', null, charName(f.charId)), h('small', null, playerIcon(f.picon), playerLabel(f))),
      h('div', { class: 'mini-g' }, h('div', { class: 'mini-bar', title: 'HP' }, hpb), h('div', { class: 'mini-bar b', title: 'BRV' }, brb)),
      h('div', { class: 'mc-nums' }, hpn, brn));
    return { row, hpb, brb, hpn, brn, f };
  });
  const clock = h('span', { class: 'mc-clock' }, '--:--');
  const viewers = h('span');
  const a = h('a', { class: 'plate link-plate mcard', href: `#/live/${encodeURIComponent(m.id)}`, 'aria-label': `Watch ${modeName(m.mode)} on ${stageName(m.stage)}` },
    h('div', { class: 'plate-in' },
      h('div', { class: 'mc-head' }, h('span', { class: 'badge live' }, h('i'), 'Live'), h('span', { class: 'badge' }, modeName(m.mode)), stageArt(m.stage), h('span', { class: 'mc-stage' }, stageName(m.stage)), clock),
      versus(m), h('div', { class: 'mc-body' }, rows.map((r) => r.row)),
      h('div', { class: 'mc-foot' }, h('span', { class: 'eye', html: icon.eye }, viewers), h('span', null, `${m.fighters.length} fighters`))));
  const update = (n) => {
    const ck = n.snap && n.snap.timer != null ? fmtClock(n.snap.timer) : '--:--'; if (clock.textContent !== ck) clock.textContent = ck;
    if (viewers.textContent !== String(n.viewers)) viewers.textContent = String(n.viewers);
    rows.forEach((r, i) => {
      const s = n.snap && n.snap.fighters[i]; if (!s) return;
      // diff, not rewrite: only values that changed touch the DOM (a bar is a compositor transform, never a layout)
      const hp = Math.round(s.hp), brv = Math.round(s.brv), key = hp + '|' + brv + '|' + (s.broken ? 1 : 0) + (s.ex ? 1 : 0) + (s.out ? 1 : 0) + (s.ko ? 1 : 0);
      if (r.key === key) return; r.key = key;
      r.hpb.style.transform = `scaleX(${Math.max(0, Math.min(1, s.hp / r.f.hpMax))})`;
      r.brb.style.transform = `scaleX(${Math.max(0, Math.min(1, s.brv / r.f.brvMax))})`;
      r.hpn.textContent = String(hp); r.brn.textContent = String(brv);
      r.row.classList.toggle('broken', !!s.broken); r.row.classList.toggle('ex', !!s.ex);
      r.row.classList.toggle('out', !!s.out && !s.ko); r.row.classList.toggle('ko', !!s.ko);
    });
  };
  update(m);
  return { el: a, update, n: m.fighters.length };
}

export function sidesOf(m) {
  const by = new Map();
  m.fighters.forEach((f) => { if (!by.has(f.team)) by.set(f.team, []); by.get(f.team).push(f); });
  return [...by.entries()].map(([team, fs]) => ({ team, fs, win: m.result && m.result.winner === team }));
}

/** History row. */
export function matchRow(m) {
  const sides = sidesOf(m);
  const el = h('a', { class: 'plate link-plate hrow', href: `#/match/${encodeURIComponent(m.id)}` },
    h('div', { class: 'plate-in' },
      h('div', { class: 'when' }, h('b', { style: { color: 'var(--gold-1)', fontFamily: 'var(--font-display)', letterSpacing: '.08em' } }, modeName(m.mode)), m.mode === 'group' && m.roomSize ? h('small', { class: 'room-n', title: m.watchers && m.watchers.length ? `Watching: ${m.watchers.join(', ')}` : '' }, ` · room of ${m.roomSize}`) : null, h('br'), fmtAgo(m.startedAt)),
      h('div', { class: 'when stage-cell' }, stageArt(m.stage), h('span', null, stageName(m.stage), h('br'), `${fmtClock(m.duration || 0)} ${m.result && m.result.reason === 'time' ? 'time up' : 'KO finish'}`)),
      h('div', { class: 'sides' }, sides.map((s) => h('span', { class: 'side' + (s.win ? ' win' : ''), style: { '--tc': teamColor(s.team) } },
        s.fs.map((f, i) => [i ? ' / ' : '', h('span', null, faceIcon(f.charId, f.costume), charName(f.charId), s.fs.length <= 3 ? seriesLogo(f.charId) : null), f.human ? h('small', { style: { color: 'var(--dim)' } }, ' ', ...playerBits(f)) : null]).flat()))),
      h('div', { class: 'when' }, `${m.fighters.length} fighters`),
      h('span', { class: 'btn small' }, h('span', { html: icon.play }), h('span', { class: 'lbl' }, 'Replay'))));
  return el;
}
export const emptyState = (title, text) => h('div', { class: 'plate' }, h('div', { class: 'plate-in empty' }, h('b', null, title), text));
export const spinner = (t = 'Loading') => h('div', { class: 'empty', role: 'status' }, h('b', null, t + '...'));
