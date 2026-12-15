import { h, fmtNum, fmtAgo } from './dom.js';
import { listPlayers, getPlayer, charName, costumeLabel } from '../protocol.js';
import { matchRow, emptyState, spinner, faceIcon } from './common.js';
import { lobbyEvents } from '../alerts.js';
import { webglOK } from '../settings.js';
import { timing } from '../analytics.js';
import { isoState } from '../iso/state.js';
import { reducedMotion } from '../settings.js';
import { demoList, demoSimulate, demoReset } from '../demo.js';
import { playerIcon, backdrop, seriesLogo, rankLettering, artOn } from '../art.js';

/** a name with the player's friend-card icon in front of it */
/** the friend card's message and play time, under the name on the player's own page */
export const cardLine = (p) => (p.msg || p.play_s ? h('div', { class: 'pl-card' }, p.msg ? h('q', { class: 'pl-msg' }, p.msg) : null,
  p.play_s ? h('span', { class: 'pl-time' }, `Play time ${fmtPlay(p.play_s)}`) : null) : null);
const fmtPlay = (s) => (s >= 3600 ? `${fmtNum(Math.floor(s / 3600))} h ${Math.floor(s / 60) % 60} min` : `${Math.max(1, Math.floor(s / 60))} min`);
const named = (p) => [playerIcon(p.icon), p.name].filter(Boolean);
const favourites = (p) => (p.top_costume ? [p.top_costume.char] : []).concat(p.top_chars || []);

const winRate = (p) => (p.wins + p.losses ? Math.round(p.wins / (p.wins + p.losses) * 100) + '%' : '-');
const playsText = (p) => { const tc = p.top_costume; return tc ? [faceIcon(tc.char, tc.costume), `${charName(tc.char)} · ${costumeLabel(tc.costume)}`] : '-'; };
const rankText = (p) => (p.rank ? '#' + p.rank : 'Unranked');

/** One list row; update() writes only what changed (a live refresh never rebuilds the list). */
function playerRow(p, demo) {
  const rank = h('span', { class: 'pr-rank' }), name = h('b', { class: 'pr-name' }), plays = h('span', { class: 'pr-plays' }), rec = h('span', { class: 'pr-rec' }), rate = h('span', { class: 'pr-rate' }), seen = h('span', { class: 'pr-seen' });
  const el = h('a', { class: 'plate link-plate prow', href: demo ? '#/players?demo=1' : `#/player/${encodeURIComponent(p.id)}`, 'data-id': p.id }, h('div', { class: 'plate-in' }, rank, h('div', { class: 'pr-who' }, name, plays), rec, rate, seen));
  const set = (n, t) => { if (n.textContent !== t) n.textContent = t; };
  const update = (q) => {
    set(rank, rankText(q)); el.dataset.rank = q.rank || ''; el.classList.toggle('unranked', !q.rank); { const k = (q.icon || 0) + ':' + q.name; if (name.dataset.k !== k) { name.dataset.k = k; name.replaceChildren(...named(q)); } } { const tc = q.top_costume, k = tc ? tc.char + ':' + tc.costume : '-'; if (plays.dataset.k !== k) { plays.dataset.k = k; const t = playsText(q); plays.replaceChildren('Plays ', ...(Array.isArray(t) ? t : [t])); } }
    set(rec, `${fmtNum(q.matches)} matches · ${q.wins}W ${q.losses}L${q.draws ? ' ' + q.draws + 'D' : ''}`); set(rate, q.rank ? 'Rating ' + q.rating.score.toFixed(1) : `${q.rated}/${5} rated`); set(seen, fmtAgo(q.last));
    if (!demo) el.setAttribute('href', `#/player/${encodeURIComponent(q.id)}`);
  };
  update(p); return { el, update };
}

/** brief gold rise trail over a row that climbed, and its rank number counting down to the new rank */
function riseEffect(o, from, to) {
  const el = o.el, trail = h('span', { class: 'pr-trail', 'aria-hidden': 'true' }), chip = h('span', { class: 'pr-up', 'aria-hidden': 'true' }, `\u25b2 ${from - to}`);
  el.append(trail, chip); el.classList.add('rose');
  trail.animate([{ opacity: 0, transform: 'translateY(70%)' }, { opacity: 1, offset: .3 }, { opacity: 0, transform: 'translateY(-70%)' }], { duration: 1100, easing: 'ease-out' });
  chip.animate([{ opacity: 0, transform: 'translateY(8px)' }, { opacity: 1, offset: .25 }, { opacity: 1, offset: .75 }, { opacity: 0, transform: 'translateY(-6px)' }], { duration: 1500 });
  const t0 = performance.now(), D = 800, rankEl = el.querySelector('.pr-rank'), steps = from - to;
  const tick = (t) => { const k = Math.min(1, (t - t0) / D), n = Math.round(from - steps * (1 - Math.pow(1 - k, 2))); rankEl.textContent = '#' + n; if (k < 1) requestAnimationFrame(tick); else rankEl.textContent = '#' + to; };
  requestAnimationFrame(tick);
  setTimeout(() => { trail.remove(); chip.remove(); el.classList.remove('rose'); }, 1600);
}

export function playersPage(root, params) {
  if (webglOK()) import('./podium.js').catch(() => {});   // the 3D code starts loading with the page, not after the list
  const demo = !!params && params.get('demo') === '1';
  const fetchPlayers = demo ? demoList : listPlayers;
  document.title = 'Players - Dissidia 012 Spectator';
  const body = h('div', { class: 'rows prows' }, spinner());
  const inp = h('input', { type: 'search', placeholder: 'Find a player', 'aria-label': 'Find a player' });
  const sortSel = h('select', { 'aria-label': 'Order' }, [['rank', 'Rank'], ['matches', 'Most matches'], ['recent', 'Last seen'], ['name', 'Name']].map(([v, l]) => h('option', { value: v }, l)));
  const info = h('p', { class: 'pr-info' });
  const demoBar = h('div', { class: 'demo-bar', id: 'demo-bar', hidden: !demo });
  const simBtn = h('button', { class: 'btn small primary', type: 'button', id: 'sim-rank', onclick: async () => { demoSimulate(); await load(true, true); } }, 'Simulate rank change');
  const resetBtn = h('button', { class: 'btn small', type: 'button', id: 'sim-reset', onclick: async () => { demoReset(); await load(true, true); } }, 'Reset');
  demoBar.append(h('span', null, 'DEMO: made-up players, kept in this browser only. Nothing is read from or written to the server.'), simBtn, resetBtn);
  const podium = h('section', { class: 'podium', id: 'podium', 'aria-label': 'Top three players', hidden: true });
  root.append(h('div', { class: 'page-head' }, h('div', null, h('div', { class: 'eyebrow' }, 'Roll of fighters'), h('h1', null, 'Players'), info)), demoBar, podium,
    h('div', { class: 'filters' }, h('label', { class: 'field' }, h('span', null, 'Name'), inp), h('label', { class: 'field' }, h('span', null, 'Order'), sortSel)), body);
  const bg = backdrop(root, { random: false });   // the 1st and 2nd place players' fighters (set once the ranking is in)
  let alive = true, t, timer = 0, pod = null, podLoading = false, podKey = ''; const rows = new Map();

  // ---- podium: DOM plates (always), 3D stage on top when WebGL works and the lazy chunk loaded
  const stage = h('div', { class: 'podium-stage', 'aria-hidden': 'true' });
  const plates = [1, 0, 2].map((i) => h('div', { class: 'pod-plate', 'data-place': i + 1 }));
  podium.append(stage, h('div', { class: 'pod-plates' }, plates));
  const fillPlate = (el, i, p) => {
    const medal = ['gold', 'silver', 'bronze'][i];
    const pid = p ? p.id : '', changed = el.dataset.pid !== undefined && el.dataset.pid !== pid; el.dataset.pid = pid;
    el.className = 'pod-plate ' + medal + (p ? '' : ' empty') + (changed && !reducedMotion() ? ' swap' : '');
    // (replaceChildren would print a null as the text "null": an empty place has only its medal and the invitation)
    el.replaceChildren(...[artOn() ? h('span', { class: 'pod-lt', 'aria-hidden': 'true' }, rankLettering(i + 1, String(i + 1))) : h('span', { class: 'pod-medal', 'aria-hidden': 'true' }, String(i + 1)),
      p ? h('a', { href: demo ? '#/players?demo=1' : `#/player/${encodeURIComponent(p.id)}`, class: 'pod-name' }, ...named(p)) : h('span', { class: 'pod-name' }, 'Awaiting a challenger'),
      p ? h('span', { class: 'pod-rate' }, `Rating ${p.rating.score.toFixed(1)}`) : null,
      p ? h('span', { class: 'pod-plays' }, ...[].concat(playsText(p))) : null,
      p ? h('span', { class: 'pod-rec' }, `${p.wins}W ${p.losses}L · ${fmtNum(p.matches)} matches`) : null].filter(Boolean));
  };
  async function drawPodium(top) {
    const three = top.slice(0, 3);
    podium.hidden = !three.length; if (!three.length) return;
    [1, 0, 2].forEach((i, k) => fillPlate(plates[k], i, three[i]));
    podium.dataset.count = three.length;
    if (!pod && !podLoading && webglOK() && three.length) {
      podLoading = true;
      try { const m = await import('./podium.js'); if (!alive) return; pod = m.createPodium(stage, { onReady: (i, iso) => { timing('fig3d', { models: iso ? 'iso' : 'standin' }); podium.dataset.mode = '3d'; podium.dataset.models = iso ? 'iso' : 'standin'; } }); podium.dataset.mode = '3d'; podium.dataset.still = pod.still ? '1' : '0'; }
      catch (e) { console.warn('3D podium unavailable', e); podium.dataset.mode = 'static'; } finally { podLoading = false; }
    } else if (!pod && !webglOK()) podium.dataset.mode = 'static';
    if (pod) pod.set(three);
  }
  const offIso = isoState.on(() => { if (pod && podKey) pod.refresh(JSON.parse(podKey)); });

  const load = async (silent, animate) => {
    try {
      const sort = sortSel.value, q = inp.value;
      const r = await fetchPlayers({ q, sort }); if (!alive) return;
      const top = (sort === 'rank' && !q ? r.players : (await fetchPlayers({ sort: 'rank', limit: 3 })).players).filter((p) => p.ranked).slice(0, 3);
      if (!alive) return;
      info.textContent = `${r.ranked} ranked · rated after ${r.min_rated} matches against other players · ordered by rating (mu - 3 sigma)`;
      podKey = JSON.stringify(top); drawPodium(top); bg.set(top.slice(0, 2).map((p) => p.top_costume && p.top_costume.char).filter(Boolean));
      if (!r.players.length) { rows.clear(); body.replaceChildren(emptyState('No players found', '')); return; }
      if (body.firstChild && !body.firstChild.classList.contains('prow')) body.replaceChildren();
      const keep = new Set(r.players.map((p) => p.id));
      for (const [id, o] of rows) if (!keep.has(id)) { o.el.remove(); rows.delete(id); }
      // FLIP: remember where every row (and its rank) is, reorder, then slide each moved row from its old place to the new one; climbers get the gold rise
      const flip = !reducedMotion() && rows.size > 0 && (animate || silent), first = new Map(), oldRank = new Map();
      if (flip) for (const [id, o] of rows) { first.set(id, o.el.getBoundingClientRect().top); oldRank.set(id, +o.el.dataset.rank || 0); }
      r.players.forEach((p, i) => { let o = rows.get(p.id); if (!o) { o = playerRow(p, demo); rows.set(p.id, o); } else o.update(p); if (body.children[i] !== o.el) body.insertBefore(o.el, body.children[i] || null); });
      if (flip) for (const p of r.players) {
        const o = rows.get(p.id), y0 = first.get(p.id); if (y0 === undefined) continue;
        const dy = y0 - o.el.getBoundingClientRect().top;
        if (Math.abs(dy) > 1) o.el.animate([{ transform: `translateY(${dy}px)` }, { transform: 'none' }], { duration: 750, easing: 'cubic-bezier(.2,.8,.2,1)' });
        const was = oldRank.get(p.id); if (p.rank && was && p.rank < was) riseEffect(o, was, p.rank);
      }
    } catch (e) { if (!silent) body.replaceChildren(emptyState('Cannot load players', e.message)); }
  };
  inp.addEventListener('input', () => { clearTimeout(t); t = setTimeout(() => load(), 250); });
  sortSel.addEventListener('change', () => load());
  // live: the server pushes {type:'players'} when a match was stored / identities changed; refetch (debounced) and diff
  const stop = lobbyEvents.on((ev) => { if (ev.type === 'players' || ev.type === 'reconnected' || (ev.type === 'history' && ev.reload)) { clearTimeout(timer); timer = setTimeout(() => load(true), 400); } });
  load();
  return () => { alive = false; stop(); offIso(); clearTimeout(t); clearTimeout(timer); if (pod) pod.dispose(); };
}

export function playerPage(root, name) {
  if (webglOK()) import('./podium.js').catch(() => {});   // the 3D code starts loading with the page, not after the player's data
  document.title = `${name} - Dissidia 012 Spectator`;
  const body = h('div', null, spinner());
  root.append(h('a', { class: 'btn small', href: '#/players' }, 'All players'), body);
  let alive = true, pod = null, player = null;
  const bg = backdrop(root);
  // the player's most played character in the costume they use most, on a pedestal (needs WebGL; the lazy 3D chunk)
  const stage = h('div', { class: 'podium-stage hero-stage', 'aria-hidden': 'true' }), caption = h('p', { class: 'hero-caption' });
  const hero = h('section', { class: 'podium hero', id: 'hero', hidden: true }, stage, caption);
  const offIso = isoState.on(() => { if (pod && player) pod.refresh([player]); });
  const drawHero = async (p) => {
    const tc = p.top_costume; if (!tc || !webglOK()) return;
    hero.hidden = false; caption.replaceChildren(`Plays ${charName(tc.char)} · ${costumeLabel(tc.costume)}`);
    try {
      const m = await import('./podium.js'); if (!alive) return;
      pod = m.createPodium(stage, { solo: true, onReady: (i, iso) => { timing('fig3d', { models: iso ? 'iso' : 'standin' }); hero.dataset.models = iso ? 'iso' : 'standin'; caption.replaceChildren(`Plays ${charName(tc.char)} · ${costumeLabel(tc.costume)}` + (iso ? '' : ' (placeholder figure: load your own game ISO to see the real outfit)')); } }); pod.set([p]);
    } catch (e) { console.warn('3D figure unavailable', e); hero.hidden = true; }
  };
  getPlayer(name).then((p) => {
    if (!alive) return;
    player = p; const tc = p.top_costume;
    const chars = Object.entries(p.chars).sort((a, b) => b[1] - a[1]);
    document.title = `${p.name} - Dissidia 012 Spectator`;
    body.replaceChildren(
      h('div', { class: 'page-head', style: { marginTop: '14px' } }, h('div', null, h('div', { class: 'eyebrow' }, p.rank ? `Rank #${p.rank}` : 'Unranked'), h('h1', { class: 'pl-title' }, playerIcon(p.icon, 'picon big'), p.name), cardLine(p))),
      hero,
      h('div', { class: 'stat-grid' }, ...[['Rating', p.rank ? p.rating.score.toFixed(1) : '-'], ['Matches', p.matches], ['Wins', p.wins], ['Losses', p.losses ?? p.matches - p.wins], ['Win rate', winRate(p)]].map(([l, v]) => h('div', { class: 'plate' }, h('div', { class: 'plate-in stat' }, h('b', null, v), h('span', null, l))))),
      h('h2', { class: 'sec-h narrow', style: { margin: '18px auto 8px' } }, 'Most played'),
      h('div', { class: 'plate narrow' }, h('div', { class: 'plate-in' }, h('table', { class: 'data' }, h('thead', null, h('tr', null, h('th', null, 'Character'), h('th', { style: { textAlign: 'right' } }, 'Matches'))),
        h('tbody', null, chars.slice(0, 6).map(([c, n]) => h('tr', null, h('td', null, faceIcon(+c, tc && tc.char === +c ? tc.costume : 1), charName(+c), seriesLogo(+c)), h('td', { class: 'num' }, fmtNum(n)))))))),
      h('h2', { class: 'sec-h', style: { margin: '22px auto 10px' } }, 'Recent battles'), h('div', { class: 'rows' }, (p.recent || []).map(matchRow)));
    drawHero(p); bg.set(favourites(p));
  }).catch((e) => body.replaceChildren(emptyState('Player not found', e.message)));
  return () => { alive = false; offIso(); if (pod) pod.dispose(); };
}
