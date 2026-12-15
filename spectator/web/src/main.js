import '@fontsource/cinzel/400.css'; import '@fontsource/cinzel/700.css'; import '@fontsource/cinzel/900.css';
import '@fontsource/eb-garamond/400.css'; import '@fontsource/eb-garamond/500.css'; import '@fontsource/eb-garamond/700.css';
import './style/theme.css'; import './style/match.css'; import './style/hud2.css'; import './style/hud_layout.css'; import './style/cine.css'; import './style/banter.css';
import { API } from './protocol.js';
import { buildShell } from './ui/shell.js';
import { useIsoFile, restoreIso, isoState, keepCopy } from './iso/state.js';
import * as persist from './iso/persist.js';
import { lobbyPage } from './ui/lobby.js';
import { historyPage } from './ui/history.js';
import { detailPage } from './ui/detail.js';
import { playersPage, playerPage } from './ui/players.js';
import { memory } from './memory.js';
import { mePage, finishDiscordLink } from './ui/me.js';
import { startFeed, alerts } from './alerts.js';
import { wantPerf, startPerfHud } from './perfhud.js';
import { discKnown } from './art.js';

// back from Discord's sign-in (#access_token=...): link the account, then show My matches
if (/^#access_token=|^#error=/.test(location.hash)) { const frag = location.hash; history.replaceState(null, '', location.pathname + location.search + '#/me'); finishDiscordLink(frag).then((res) => { location.hash = '#/me?discord=' + res; }); }
const q = new URLSearchParams(location.search);
if (q.get('api')) API.base = q.get('api');
const { main, mark } = buildShell(document.getElementById('app'), {
  onReplayFile: (rep, name) => { memory.file = { ...rep, name }; location.hash = '#/file'; },
});
// test hook only: lets the Playwright suite hand an ISO File to the viewer (nothing is bundled or committed)
window.__spectator = { useIsoFile, alerts, isoState, persist, keepCopy, restoreIso };
startFeed(); restoreIso();
if (wantPerf()) startPerfHud(); addEventListener('hashchange', () => { if (wantPerf()) startPerfHud(); });

const routes = [
  [/^#\/?$/, (m, r) => lobbyPage(r)],
  [/^#\/live\/(.+)$/, (m, r) => import('./ui/match.js').then((x) => x.livePage(r, decodeURIComponent(m[1])))],
  [/^#\/history(?:\?(.*))?$/, (m, r) => historyPage(r, new URLSearchParams(m[1] || ''))],
  [/^#\/match\/(.+)$/, (m, r) => detailPage(r, decodeURIComponent(m[1]))],
  [/^#\/players(?:\?(.*))?$/, (m, r) => playersPage(r, new URLSearchParams(m[1] || ''))],
  [/^#\/player\/(.+)$/, (m, r) => playerPage(r, decodeURIComponent(m[1]))],
  [/^#\/me(?:\?(.*))?$/, (m, r) => mePage(r, new URLSearchParams(m[1] || ''))],
  [/^#\/file$/, (m, r) => import('./ui/match.js').then((x) => x.filePage(r))],
  [/^#\/debug(?:\/([a-z]+))?(?:\?(.*))?$/, (m, r) => import('./debug/index.js').then((x) => x.debugPage(r, m[1], new URLSearchParams(m[2] || '')))],
];
let dispose = null, token = 0;
async function route() {
  const my = ++token;
  if (dispose) { try { dispose(); } catch (e) { console.error(e); } dispose = null; }
  main.replaceChildren(); mark();
  const hash = location.hash || '#/';
  for (const [re, fn] of routes) {
    const m = re.exec(hash); if (!m) continue;
    const d = await fn(m, main); if (my !== token) { if (d) d(); return; } dispose = d || null;
    if (!/^#\/(live|file)/.test(hash)) document.title = 'Dissidia 012 Spectator';
    return;
  }
  main.append('Not found.');
}
addEventListener('hashchange', route);
// a disc loaded or forgotten switches the game's pictures on or off (src/art.js): rebuild the page, except a match being watched (its viewer follows the disc itself)
{ let known = discKnown(); isoState.on(() => { const k = discKnown(); if (k === known) return; known = k; if (!/^#\/(live|file|match)/.test(location.hash)) route(); }); }
export { main };
route();
