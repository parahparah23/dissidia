// Anonymous usage counts and load timings (15 Dec 2026). No cookies and no ids kept in this browser: the server counts a visitor with a hash
// of the address and browser that changes every day (spectate_server.py analytics), and stores no address. Off when the browser asks
// not to be tracked (Do Not Track / Global Privacy Control) or when the viewer turns it off in Settings ('dissidia-noanalytics').
// What is sent: the page kind (lobby, history, player, ...; never a name or match id), the referring site on the first view, screen size
// class, phone or not, whether a disc is loaded and how, and timings (first byte, first page content, disc restore, 3D figure ready).
import { apiUrl } from './protocol.js';

const OFF_KEY = 'dissidia-noanalytics';
export const analyticsOff = () => {
  try { if (localStorage.getItem(OFF_KEY) === '1') return true; } catch (e) { /* ignore */ }
  return navigator.doNotTrack === '1' || window.doNotTrack === '1' || navigator.globalPrivacyControl === true || (/HeadlessChrome/.test(navigator.userAgent) && !localStorage.getItem('dissidia-analytics-test'));   // test runs stay out unless a test asks
};
export function setAnalyticsOff(off) { try { if (off) localStorage.setItem(OFF_KEY, '1'); else localStorage.removeItem(OFF_KEY); } catch (e) { /* ignore */ } }

const queue = []; let timer = 0, first = true;
const T0 = performance.now();
const ms = (v) => Math.max(0, Math.round(v));
export function track(kind, data) {
  if (analyticsOff() || queue.length > 50) return;
  queue.push({ k: kind, t: Date.now(), ...data });
  clearTimeout(timer); timer = setTimeout(flush, 8000);
}
function flush() {
  clearTimeout(timer); if (!queue.length) return;
  const body = JSON.stringify({ v: 1, ev: queue.splice(0), w: screen.width, h: screen.height, mobile: matchMedia('(pointer: coarse)').matches });
  try { if (!navigator.sendBeacon || !navigator.sendBeacon(apiUrl('/api/beacon'), new Blob([body], { type: 'text/plain' }))) fetch(apiUrl('/api/beacon'), { method: 'POST', body, keepalive: true }).catch(() => {}); } catch (e) { /* ignore */ }
}
addEventListener('pagehide', flush);
addEventListener('visibilitychange', () => { if (document.visibilityState === 'hidden') flush(); });

/** the page kind of a hash, never its name / id part */
export const pageKind = (hash) => { const m = /^#\/?([a-z]*)/.exec(hash || '#/'); return m[1] || 'lobby'; };
/** a page was shown (route() calls it once the page has its content); the first one also carries the load timings */
export function pageView(hash, extra) {
  const d = { p: pageKind(hash), ...extra };
  if (first) {
    first = false;
    const nav = performance.getEntriesByType && performance.getEntriesByType('navigation')[0];
    if (nav) { d.ttfb = ms(nav.responseStart); if (nav.domContentLoadedEventEnd > 0) d.dcl = ms(nav.domContentLoadedEventEnd);
      // where the time to the first byte went: name lookup, connection, TLS, the server's answer (0 when a connection was reused)
      d.dns = ms(nav.domainLookupEnd - nav.domainLookupStart); d.conn = ms(nav.connectEnd - nav.connectStart); d.tls = nav.secureConnectionStart > 0 ? ms(nav.connectEnd - nav.secureConnectionStart) : 0; d.wait = ms(nav.responseStart - nav.requestStart); d.xfer = nav.transferSize | 0; d.cached = nav.transferSize === 0 ? 1 : 0; }
    d.page = ms(performance.now());   // first page content, from the start of the navigation
    try { const r = document.referrer && new URL(document.referrer); if (r && r.host !== location.host) d.ref = r.host; } catch (e) { /* ignore */ }
  }
  track('view', d);
}
/** a one-off timing (ms since the page started loading): 'disc' (saved disc restored), 'fig3d' (first 3D figure drawn) */
const once = new Set();
export function timing(name, extra) { if (once.has(name)) return; once.add(name); track('time', { n: name, ms: ms(performance.now()), ...extra }); }
export const sinceStart = () => performance.now() - T0;
