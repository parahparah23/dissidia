import { h } from './dom.js';
import { listHistory, CHARS, STAGES, MODES, charName } from '../protocol.js';
import { matchRow, emptyState, spinner } from './common.js';
import { lobbyEvents } from '../alerts.js';
import { backdrop } from '../art.js';

/** what a battle can be filtered by: the server's HISTORY_EVENTS (tools/spectate_server/schema.py) */
const EVENTS = [['exb_start', 'EX Burst'], ['ex_mode_start', 'EX Mode'], ['assist_call', 'Assist'], ['summon', 'Summon'], ['chase', 'Chase'], ['tag_in', 'Tag in'], ['brv_break', 'BRV Break']];

export function historyPage(root, params) {
  document.title = 'History - Dissidia 012 Spectator';
  const state = { mode: params.get('mode') || '', char: params.get('char') || '', stage: params.get('stage') || '', player: params.get('player') || '', event: params.get('event') || '', sort: params.get('sort') || '', offset: +(params.get('offset') || 0) };
  const LIM = 12;
  const opt = (v, l) => h('option', { value: v }, l);
  const sel = (key, label, opts) => { const s = h('select', { 'aria-label': label }, opts); s.value = state[key]; s.addEventListener('change', () => { state[key] = s.value; state.offset = 0; load(true); }); return h('label', { class: 'field' }, h('span', null, label), s); };
  const player = h('input', { type: 'search', placeholder: 'Any player', 'aria-label': 'Player', value: state.player });
  let t; player.addEventListener('input', () => { clearTimeout(t); t = setTimeout(() => { state.player = player.value; state.offset = 0; load(true); }, 250); });
  const list = h('div', { class: 'rows' }, spinner()), pill = h('button', { class: 'newpill', type: 'button', hidden: true, id: 'newpill' }), pager = h('div', { class: 'pager' });
  root.append(h('div', { class: 'page-head' }, h('div', null, h('div', { class: 'eyebrow' }, 'Chronicle'), h('h1', null, 'Match History'), h('p', null, 'Every finished battle, with a full replay.'))),
    h('div', { class: 'filters', role: 'search' },
      sel('mode', 'Mode', [opt('', 'All modes'), ...Object.entries(MODES).map(([k, v]) => opt(k, v.name))]),
      sel('char', 'Character', [opt('', 'Any character'), ...Object.keys(CHARS).map(Number).sort((a, b) => charName(a).localeCompare(charName(b))).map((i) => opt(i, charName(i)))]),
      sel('stage', 'Stage', [opt('', 'Any stage'), ...Object.entries(STAGES).map(([k, v]) => opt(k, v))]),
      sel('event', 'Event', [opt('', 'Any event'), ...EVENTS.map(([k, l]) => opt(k, l))]),
      sel('sort', 'Order', [opt('', 'Newest first'), opt('long', 'Longest first')]),
      h('label', { class: 'field' }, h('span', null, 'Player'), player)), pill, list, pager);
  const bg = backdrop(root);
  let alive = true, total = 0; const rowEls = new Map();      // match id -> row element: updates reuse rows (diff), never rebuild the whole list
  const q0 = () => { const q = {}; for (const [k, v] of Object.entries(state)) if (v && k !== 'offset') q[k] = v; return q; };
  const drawPager = () => {
    const pages = Math.ceil(total / LIM), cur = Math.floor(state.offset / LIM);
    const go = (d) => { state.offset = Math.max(0, state.offset + d * LIM); load(true); };
    pager.replaceChildren(h('button', { class: 'btn small', disabled: cur === 0, onclick: () => go(-1) }, 'Prev'), `${total} matches, page ${cur + 1} of ${Math.max(1, pages)}`, h('button', { class: 'btn small', disabled: cur + 1 >= pages, onclick: () => go(1) }, 'Next'));
  };
  const rowFor = (m) => { let el = rowEls.get(m.id); if (!el) { el = matchRow(m); rowEls.set(m.id, el); } return el; };
  const drawRows = (matches, filtered) => {
    if (!matches.length) { rowEls.clear(); list.replaceChildren(filtered ? emptyState('No battles match', 'Try removing a filter.') : h('div', { id: 'history-empty' }, emptyState('No finished battles yet', 'Matches show up here after they end.'))); return; }
    if (list.firstChild && !list.firstChild.classList.contains('hrow')) list.replaceChildren();
    const keep = new Set(matches.map((m) => m.id));
    for (const [id, el] of rowEls) if (!keep.has(id)) { el.remove(); rowEls.delete(id); }
    matches.forEach((m, i) => { const el = rowFor(m); if (list.children[i] !== el) list.insertBefore(el, list.children[i] || null); });
  };
  async function load(push, silent) {
    if (push) { held.length = 0; pill.hidden = true; }
    bg.set(state.char ? [+state.char] : []);   // the filtered fighter, else random ones
    const q = q0();
    if (push) history.replaceState(null, '', '#/history' + (Object.keys(q).length ? '?' + new URLSearchParams(q) : ''));
    q.offset = state.offset; q.limit = LIM;
    try {
      const r = await listHistory(q); if (!alive) return;
      const filtered = Object.keys(q).some((k) => k !== 'offset' && k !== 'limit');
      total = r.total; drawRows(r.matches, filtered); drawPager();
    } catch (e) { if (alive && !silent) { rowEls.clear(); list.replaceChildren(h('div', { id: 'history-error' }, emptyState('Cannot load history', e.message || 'The request failed.'), h('p', null, h('button', { class: 'btn primary', type: 'button', id: 'retry', onclick: () => { list.replaceChildren(spinner()); load(false); } }, 'Retry')))); pager.replaceChildren(); } }
  }
  // live: a finished match pushed over /ws/lobby is added at the top without a reload (when it passes the filters), the rest of the list is untouched
  const passes = (m) => (!state.mode || m.mode === state.mode) && (!state.char || m.fighters.some((f) => f.charId === +state.char)) && (!state.stage || m.stage === +state.stage)
    && (!state.player || m.fighters.some((f) => (f.player || '').toLowerCase().includes(state.player.toLowerCase()))) && (!state.event || m.eventKinds.includes(state.event));
  const stopEv = lobbyEvents.on((ev) => {
    if (!alive) return;
    if (ev.type === 'reconnected' || (ev.type === 'history' && (ev.reload || !ev.match))) { load(false, true); return; }
    if (ev.type !== 'history') return;
    const m = ev.match;
    if (rowEls.has(m.id)) { const old = rowEls.get(m.id), el = matchRow(m); old.replaceWith(el); rowEls.set(m.id, el); return; }
    if (!passes(m)) return;
    total++;
    if (state.offset === 0 && state.sort !== 'long') {
      // batching: a live insert never moves rows under a scrolling finger. At the top of the page it goes in at once; scrolled down it is held behind a "N new matches" pill
      if (scrollY > 60) { held.push(m); showPill(); } else insertNow(m);
    }
    drawPager();
  });
  const held = [];
  const showPill = () => { pill.hidden = false; pill.textContent = held.length === 1 ? '1 new match' : `${held.length} new matches`; };
  const insertNow = (m) => {
    if (!list.firstChild || !list.firstChild.classList.contains('hrow')) { list.replaceChildren(); rowEls.clear(); }
    if (rowEls.has(m.id)) return;
    const el = rowFor(m); el.classList.add('fresh'); list.insertBefore(el, list.firstChild);
    while (list.children.length > LIM) { const last = list.lastChild; for (const [id, e2] of rowEls) if (e2 === last) rowEls.delete(id); last.remove(); }
  };
  pill.addEventListener('click', () => { const ms = held.splice(0); pill.hidden = true; ms.forEach(insertNow); scrollTo({ top: 0, behavior: 'auto' }); });
  load(false);
  return () => { alive = false; stopEv(); };
}
