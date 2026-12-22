// App-wide live feed + "a new match started" alerts (chime, toast, optional system notification). One /ws/lobby
// subscription serves the whole app, so lobby cards update without a reload and alerts work from every page.
import { h, icon } from './ui/dom.js';
import { subscribeLobby, listLive, modeName, stageName } from './protocol.js';

const SOUND_KEY = 'dissidia-spectator-sound';
const subs = new Set();
export const feed = { list: null, on(f) { subs.add(f); if (this.list) f(this.list); return () => subs.delete(f); } };

const evSubs = new Set();
/** server push events of /ws/lobby besides the live list: {type:'history', match|reload}, {type:'players'}, {type:'reconnected'} (pages refetch) */
export const lobbyEvents = { on(f) { evSubs.add(f); return () => evSubs.delete(f); } };

export const alerts = { chimes: 0, toasts: 0, ctxCreated: 0, soundOn: true, unlocked: false };
try { alerts.soundOn = localStorage.getItem(SOUND_KEY) !== '0'; } catch (e) { /* private mode */ }

let ctx = null;
function audio() {
  if (!ctx) { const AC = window.AudioContext || window.webkitAudioContext; if (!AC) return null; ctx = new AC(); alerts.ctxCreated++; }
  return ctx;
}
/** Browsers block audio until a gesture: the first click / key / touch anywhere unlocks it. */
function unlock() { alerts.unlocked = true; const c = audio(); if (c && c.state === 'suspended') c.resume().catch(() => {}); }
['pointerdown', 'keydown', 'touchstart'].forEach((ev) => addEventListener(ev, unlock, { once: true, capture: true }));

/** A short crystal chime made of three sine partials (WebAudio, no sample files). */
export function chime() {
  if (!alerts.soundOn || !alerts.unlocked) return false;
  const c = audio(); if (!c) return false;
  if (c.state === 'suspended') c.resume().catch(() => {});
  const t0 = c.currentTime + 0.02, out = c.createGain(); out.gain.value = 0.18; out.connect(c.destination);
  [[880, 0], [1320, 0.09], [1760, 0.18]].forEach(([f, dt]) => {
    const o = c.createOscillator(), g = c.createGain(); o.type = 'sine'; o.frequency.value = f;
    g.gain.setValueAtTime(0.0001, t0 + dt); g.gain.exponentialRampToValueAtTime(1, t0 + dt + 0.01); g.gain.exponentialRampToValueAtTime(0.0001, t0 + dt + 0.7);
    o.connect(g); g.connect(out); o.start(t0 + dt); o.stop(t0 + dt + 0.75);
  });
  alerts.chimes++; return true;
}
export function setSound(on) { alerts.soundOn = on; try { localStorage.setItem(SOUND_KEY, on ? '1' : '0'); } catch (e) { /* ignore */ } if (on) { unlock(); } subsUi.forEach((f) => f()); }
const subsUi = new Set(); export const onSoundChange = (f) => { subsUi.add(f); return () => subsUi.delete(f); };

const canNotify = () => 'Notification' in window;
export const notifyState = () => (canNotify() ? Notification.permission : 'unsupported');
export async function askNotify() { if (!canNotify() || Notification.permission !== 'default') return notifyState(); try { await Notification.requestPermission(); } catch (e) { /* ignore */ } subsUi.forEach((f) => f()); return notifyState(); }

let box = null;
function toast(matches) {
  if (!box) { box = h('div', { class: 'toasts', 'aria-live': 'polite', role: 'status' }); document.body.append(box); }
  const first = matches[0];
  const title = matches.length > 1 ? `${matches.length} new live matches` : `New live match: ${modeName(first.mode)}`;
  const sub = matches.length > 1 ? 'Open the lobby to pick one.' : `${stageName(first.stage)} - ${first.fighters.length} fighters`;
  const href = matches.length > 1 ? '#/' : `#/live/${encodeURIComponent(first.id)}`;
  const el = h('div', { class: 'plate toast', 'data-match': first.id }, h('div', { class: 'plate-in' },
    h('div', { class: 'toast-t' }, h('span', { class: 'badge live' }, h('i'), 'Live'), h('b', null, title)), h('small', null, sub),
    h('div', { class: 'toast-b' }, h('a', { class: 'btn small primary', href }, 'Watch'),
      notifyState() === 'default' ? h('button', { class: 'btn small', type: 'button', onclick: async (e) => { await askNotify(); e.target.remove(); } }, 'Notify me') : null,
      h('button', { class: 'btn small', type: 'button', 'aria-label': 'Dismiss', onclick: () => el.remove() }, 'Close'))));
  el.querySelector('a').addEventListener('click', () => el.remove());
  box.append(el); while (box.children.length > 3) box.firstChild.remove();
  setTimeout(() => el.remove(), 10000); alerts.toasts++;
}
function systemNotify(matches) {
  if (notifyState() !== 'granted' || !document.hidden) return;
  const first = matches[0];
  try {
    const n = new Notification(matches.length > 1 ? `${matches.length} new live matches` : `New live match: ${modeName(first.mode)}`, { body: matches.length > 1 ? 'Dissidia 012 Spectator' : stageName(first.stage), tag: 'dissidia-new-match' });
    n.onclick = () => { focus(); location.hash = matches.length > 1 ? '#/' : `#/live/${encodeURIComponent(first.id)}`; n.close(); };
  } catch (e) { /* some mobile browsers only allow service-worker notifications */ }
}

let known = null, pending = [], timer = 0;
function onList(list) {
  feed.list = list; subs.forEach((f) => f(list));
  if (known === null) { known = new Set(list.map((m) => m.id)); return; }           // matches already live when the page loaded never alert
  for (const m of list) if (!known.has(m.id)) { known.add(m.id); pending.push(m); }
  if (pending.length && !timer) timer = setTimeout(() => { const p = pending; pending = []; timer = 0; chime(); toast(p); systemNotify(p); }, 1200);   // a burst = one alert
}
export function startFeed() {
  listLive().then((l) => { if (known === null) onList(l); }).catch(() => {});
  return subscribeLobby(onList, (e) => evSubs.forEach((f) => f(e)));
}
export function bellButton() {
  const b = h('button', { class: 'btn small', type: 'button', id: 'bell', title: 'Sound on / off: new-match chime and the match audio' }, h('span', { html: icon.bell }), h('span', { class: 'lbl' }, 'Sound'));
  const r = () => { b.setAttribute('aria-pressed', String(alerts.soundOn)); b.classList.toggle('off', !alerts.soundOn); b.setAttribute('aria-label', alerts.soundOn ? 'New-match sound on' : 'New-match sound off'); };
  b.addEventListener('click', () => setSound(!alerts.soundOn)); onSoundChange(r); r(); return b;
}
