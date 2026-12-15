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
import { loadCachedMenuArt, buildMenuArt, clearMenuArt, menuArtReady, menuArtCurrent, onMenuArt } from './menuart.js';
import { isoGet } from './iso/isofs.js';
import { pageView, timing } from './analytics.js';

// back from Discord's sign-in (#access_token=...): link the account, then show My matches
if (/^#access_token=|^#error=/.test(location.hash)) { const frag = location.hash; history.replaceState(null, '', location.pathname + location.search + '#/me'); finishDiscordLink(frag).then((res) => { location.hash = '#/me?discord=' + res; }); }
const q = new URLSearchParams(location.search);
if (q.get('api')) API.base = q.get('api');
const { main, mark } = buildShell(document.getElementById('app'), {
  onReplayFile: (rep, name) => { memory.file = { ...rep, name }; location.hash = '#/file'; },
});
// test hook only: lets the Playwright suite hand an ISO File to the viewer (nothing is bundled or committed)
window.__spectator = { useIsoFile, alerts, isoState, persist, keepCopy, restoreIso };
startFeed();
// the saved disc is opened once the first page is up (it can take a moment: a handle's permission, or ~300 MB of saved data), not before it
let restoring = null;
const restoreLater = () => { if (restoring) return; restoring = restoreIso().then(() => timing('disc', { via: isoState.ready ? isoState.via || 'file' : 'none' })); };
setTimeout(restoreLater, 3000);   // (a page that fails to render must not keep the disc away)
if (wantPerf()) startPerfHud(); addEventListener('hashchange', () => { if (wantPerf()) startPerfHud(); });

const routes = [
  [/^#\/?$/, (m, r) => lobbyPage(r)],
  [/^#\/live\/(.+)$/, (m, r) => import('./ui/match.js').then((x) => x.livePage(r, decodeURIComponent(m[1])))],
  [/^#\/history(?:\?(.*))?$/, (m, r) => historyPage(r, new URLSearchParams(m[1] || ''))],
  [/^#\/match\/(.+)$/, (m, r) => detailPage(r, decodeURIComponent(m[1]))],
  [/^#\/players(?:\?(.*))?$/, (m, r) => playersPage(r, new URLSearchParams(m[1] || ''))],
  [/^#\/player\/(.+)$/, (m, r) => playerPage(r, decodeURIComponent(m[1]))],
  [/^#\/me(?:\?(.*))?$/, (m, r) => mePage(r, new URLSearchParams(m[1] || ''))],
  [/^#\/stats(?:\?(.*))?$/, (m, r) => import('./ui/stats.js').then((x) => x.statsPage(r, new URLSearchParams(m[1] || '')))],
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
    pageView(hash, { disc: isoState.ready ? isoState.via || 'file' : '' });
    (window.requestIdleCallback || setTimeout)(restoreLater);
    return;
  }
  main.append('Not found.');
}
addEventListener('hashchange', route);
// a disc loaded or forgotten switches the game's pictures on or off (src/art.js): rebuild the page, except a match being watched (its viewer follows the disc itself)
const rebuild = () => { if (!/^#\/(live|file|match)/.test(location.hash)) route(); };
{ let known = discKnown(); isoState.on(() => { const k = discKnown(); if (k === known) return; known = k; if (!k) clearMenuArt(); rebuild(); }); }
// the select-screen pictures come from the viewer's own disc (src/menuart.js): from this browser's copy at once, and read from the disc when one is loaded (once per disc)
onMenuArt(rebuild);
{ let built = ''; const want = () => { const k = isoState.ready ? isoState.name : ''; if (!k || k === built || (!built && menuArtCurrent())) return; built = k;   // (a copy of the current set is already saved: not again on every visit)
  const go = (n) => buildMenuArt(isoGet).catch((e) => { if (n < 3) return new Promise((r) => setTimeout(r, 1500 * (n + 1))).then(() => go(n + 1)); console.warn('menu pictures not read from the disc', e); if (!menuArtReady()) built = ''; });
  go(0); };   // retried: a read can fail while the viewer is busy copying the disc into this browser
  loadCachedMenuArt().then(() => { isoState.on(want); want(); }); }
export { main };
route();
