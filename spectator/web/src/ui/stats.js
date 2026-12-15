// #/stats: the site's anonymous usage counts and load timings (spectate_server analytics.py, GET /api/analytics). Admin key only: asked here
// once and kept in this browser ('dissidia-admin-key'). Not linked from the nav.
import { h, fmtNum } from './dom.js';
import { apiUrl } from '../protocol.js';
import { emptyState, spinner } from './common.js';

const KEY = 'dissidia-admin-key';
const getKey = () => { try { return localStorage.getItem(KEY) || ''; } catch (e) { return ''; } };
const ms = (v) => (v == null ? '-' : v >= 1000 ? (v / 1000).toFixed(1) + ' s' : v + ' ms');
const LOADS = [['page_shown', 'Page shown (all visits)'], ['page_shown_downloaded', 'Page shown, files downloaded'], ['page_shown_cached', 'Page shown, files from cache'],
  ['first_byte', 'First byte'], ['dns', '  of it: name lookup (DNS)'], ['connect', '  of it: connecting'], ['tls', '  of it: TLS'], ['server_wait', '  of it: server answer'], ['disc_restored', 'Saved disc ready'], ['figure_3d', '3D figure drawn']];

function table(head, rows, wide) {
  return h('div', { class: 'plate' + (wide ? '' : ' narrow'), style: { margin: '0 auto 18px', maxWidth: wide ? '820px' : null } }, h('div', { class: 'plate-in' }, h('table', { class: 'data' },
    h('thead', null, h('tr', null, head.map((t, i) => h('th', i ? { style: { textAlign: 'right' } } : null, t)))),
    h('tbody', null, rows.length ? rows.map((r) => h('tr', null, r.map((c, i) => h('td', i ? { class: 'num' } : null, c)))) : h('tr', null, h('td', { colspan: head.length }, 'Nothing yet'))))));
}
// daily visitors: one series, thin bars on a baseline, value on hover (title + focus), the table below carries the same numbers
function bars(perDay) {
  const max = Math.max(1, ...perDay.map((d) => d.visitors));
  return h('div', { class: 'plate', style: { maxWidth: '1040px', margin: '0 auto 18px' } }, h('div', { class: 'plate-in' },
    h('div', { class: 'eyebrow' }, 'Visitors per day'),
    h('div', { class: 'stat-bars', role: 'img', 'aria-label': 'Visitors per day, see the table below' },
      perDay.map((d) => h('div', { class: 'stat-bar', tabindex: '0', title: `${d.day}: ${d.visitors} visitors, ${d.views} page views` },
        h('i', { style: { height: Math.max(2, Math.round((d.visitors / max) * 100)) + '%' } })))),
    h('div', { class: 'stat-bars-axis' }, h('span', null, perDay.length ? perDay[0].day : ''), h('span', null, 'max ' + max), h('span', null, perDay.length ? perDay[perDay.length - 1].day : ''))));
}

// every day of the range, 0 where nobody came (the server lists only days with views)
function allDays(s) {
  const by = new Map(s.per_day.map((d) => [d.day, d])), out = [];
  for (let t = Date.parse(s.since + 'T00:00:00Z'), end = Date.now(); t <= end; t += 86400000) { const day = new Date(t).toISOString().slice(0, 10); out.push(by.get(day) || { day, views: 0, visitors: 0 }); }
  return out;
}

export function statsPage(root, params) {
  document.title = 'Site statistics - Dissidia 012 Spectator';
  const days = Math.max(1, Math.min(400, +params.get('days') || 30));
  const body = h('div', null);
  root.append(h('div', { class: 'page-head' }, h('div', null, h('div', { class: 'eyebrow' }, 'Admin'), h('h1', null, 'Site statistics'),
    h('p', { class: 'sub' }, 'Anonymous counts: a visitor is a daily-changing hash, no cookies, no addresses kept. Visitors whose browser asks not to be tracked are not counted.'))), body);
  const ask = (msg) => {
    const inp = h('input', { type: 'password', placeholder: 'Admin key', autocomplete: 'off', style: { width: '260px' } });
    const go = h('button', { class: 'btn small primary', type: 'button' }, 'Show');
    go.addEventListener('click', () => { try { localStorage.setItem(KEY, inp.value.trim()); } catch (e) { /* ignore */ } load(); });
    body.replaceChildren(h('div', { class: 'plate narrow', style: { margin: '0 auto' } }, h('div', { class: 'plate-in', style: { display: 'grid', gap: '10px' } },
      msg ? h('p', null, msg) : null, h('label', { class: 'field' }, h('span', null, 'The server\'s admin key (kept in this browser)'), inp), go)));
  };
  const load = async () => {
    const k = getKey(); if (!k) { ask(''); return; }
    body.replaceChildren(spinner());
    let r;
    try { r = await fetch(apiUrl('/api/analytics?days=' + days), { headers: { Authorization: 'Bearer ' + k }, cache: 'no-store' }); } catch (e) { body.replaceChildren(emptyState('No answer', e.message)); return; }
    if (r.status === 401) { ask('That key was not accepted.'); return; }
    if (!r.ok) { body.replaceChildren(emptyState('No statistics', 'HTTP ' + r.status)); return; }
    const s = await r.json();
    const tile = (l, v) => h('div', { class: 'plate' }, h('div', { class: 'plate-in stat' }, h('b', null, v), h('span', null, l)));
    const ranges = h('div', { style: { display: 'flex', gap: '8px', justifyContent: 'center', margin: '0 0 14px' } },
      [7, 30, 90, 365].map((n) => h('a', { class: 'btn small' + (n === days ? ' primary' : ''), href: '#/stats?days=' + n }, n + ' days')));
    const p = s.load.page_shown;
    body.replaceChildren(
      ranges,
      h('div', { class: 'stat-grid' }, tile('Visitors', fmtNum(s.visitors)), tile('Page views', fmtNum(s.views)), tile('Typical load', ms(p && p.p50)), tile('Slow loads (>3 s)', p ? Math.round((p.slow / p.n) * 100) + '%' : '-')),
      bars(allDays(s)),
      h('h2', { class: 'sec-h', style: { margin: '10px auto 8px', maxWidth: '820px' } }, 'Load times'),
      table(['Measure', 'Visits', 'Median', '75%', '95%', 'Over 3 s'], LOADS.filter(([key]) => s.load[key]).map(([key, label]) => { const d = s.load[key]; return [label, fmtNum(d.n), ms(d.p50), ms(d.p75), ms(d.p95), fmtNum(d.slow)]; }), true),
      h('h2', { class: 'sec-h narrow', style: { margin: '10px auto 8px' } }, 'Pages'),
      table(['Page', 'Visitors', 'Views'], s.pages.map((x) => [x.page, fmtNum(x.visitors), fmtNum(x.views)])),
      h('h2', { class: 'sec-h narrow', style: { margin: '10px auto 8px' } }, 'Came from'),
      table(['Site', 'Views'], s.referrers.map((x) => [x.host, fmtNum(x.views)])),
      h('h2', { class: 'sec-h narrow', style: { margin: '10px auto 8px' } }, 'Screens'),
      table(['Screen', 'Visitors'], s.screens.map((x) => [x.screen + (x.mobile ? ' (touch)' : ''), fmtNum(x.visitors)])),
      h('h2', { class: 'sec-h narrow', style: { margin: '10px auto 8px' } }, 'Game disc'),
      table(['Disc', 'Visitors'], s.disc.map((x) => [{ handle: 'Remembered file (Chrome)', extract: 'Saved in the browser', opfs: 'Saved copy (old)', file: 'Opened this visit', 'no disc': 'No disc' }[x.disc] || x.disc, fmtNum(x.visitors)])),
      h('h2', { class: 'sec-h narrow', style: { margin: '10px auto 8px' } }, 'Per day'),
      table(['Day', 'Visitors', 'Views'], s.per_day.slice().reverse().map((x) => [x.day, fmtNum(x.visitors), fmtNum(x.views)])),
      h('p', { style: { textAlign: 'center' } }, h('button', { class: 'btn small', type: 'button', onclick: () => { try { localStorage.removeItem(KEY); } catch (e) { /* ignore */ } ask(''); } }, 'Forget the admin key')));
  };
  load();
  return () => {};
}
