import { h } from './dom.js';
import { listLive } from '../protocol.js';
import { feed } from '../alerts.js';
import { matchCard, emptyState, spinner } from './common.js';
import { idlePanel } from './idle.js';
import { backdrop } from '../art.js';

export function lobbyPage(root) {
  document.title = 'Live matches - Dissidia 012 Spectator';
  const count = h('span', { class: 'eyebrow', 'aria-live': 'polite' }, 'Connecting');
  const grid = h('div', { class: 'grid', 'aria-label': 'Live matches' }, spinner('Looking for matches'));
  const idle = idlePanel();
  root.append(h('div', { class: 'page-head' }, h('div', null, h('div', { class: 'eyebrow' }, 'Now playing'), h('h1', null, 'Live Battles'), h('p', null, 'Pick a match to watch it as it happens.')), count), h('div', { class: 'rule' }), grid, idle.el);
  backdrop(root).set([]);
  idle.show(true);   // the latest battles do not wait for the live list (hidden again only when matches are live)
  const cards = new Map(); let got = false;
  const apply = (list) => {
    got = true;
    count.textContent = list.length ? `${list.length} live ${list.length === 1 ? 'match' : 'matches'}` : 'No live matches';
    const sorted = [...list].sort((a, b) => b.viewers - a.viewers);
    idle.show(!sorted.length);
    if (!sorted.length) { const q = emptyState('The arena is quiet', 'No one is fighting right now. Watch a recent battle below, or open a replay file.'); q.classList.add('quiet'); grid.replaceChildren(q); cards.clear(); return; }
    if (grid.firstChild && !grid.firstChild.classList.contains('mcard')) grid.replaceChildren();
    const keep = new Set();
    sorted.forEach((m, i) => {
      keep.add(m.id); let c = cards.get(m.id);
      if (!c || c.n !== m.fighters.length) { if (c) c.el.remove(); c = matchCard(m); cards.set(m.id, c); }   // (a reserve joined: a new row)
      else c.update(m);
      if (grid.children[i] !== c.el) grid.insertBefore(c.el, grid.children[i] || null);
    });
    for (const [id, c] of cards) if (!keep.has(id)) { c.el.remove(); cards.delete(id); }
  };
  const poll = () => listLive().then(apply).catch((e) => { if (!got) { count.textContent = 'Offline'; grid.replaceChildren(emptyState('Cannot reach the server', e.message)); } });
  poll();
  const stop = feed.on(apply);
  const iv = setInterval(() => { if (!got) poll(); }, 4000);
  return () => { stop(); clearInterval(iv); idle.stop(); };
}
