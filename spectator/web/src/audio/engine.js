// Match audio engine: one AudioContext with master / sfx / voice / music buses, stored volumes, the "first gesture"
// rule and test counters. Muted (no AudioContext) until the first click / key / touch; the "Sound" toggle (alerts.js)
// mutes everything.
import { alerts } from '../alerts.js';

const KEY = 'dissidia-spectator-audio';
const defaults = { master: 0.8, sfx: 1, voice: 1, music: 0.6, distance: 1 };   // distance: 1 = "Distance volume" on (sounds nearer the camera are louder)
let prefs = { ...defaults };
try { prefs = { ...defaults, ...JSON.parse(localStorage.getItem(KEY) || '{}') }; } catch (e) { /* private mode */ }
const subs = new Set();
export const audioPrefs = () => prefs;
export function setAudioPref(patch) {
  prefs = { ...prefs, ...patch }; try { localStorage.setItem(KEY, JSON.stringify(prefs)); } catch (e) { /* ignore */ }
  applyGains(); subs.forEach((f) => f(prefs));
}
export const onAudioPrefs = (f) => { subs.add(f); return () => subs.delete(f); };

/** counters the tests read (window.__spectatorAudio): started nodes per kind, split by where the sound came from */
export const stats = { ctx: 0, unlocked: false, started: { se: 0, voice: 0, music: 0, ui: 0 }, iso: 0, synth: 0, sample: 0, skipped: 0, last: [], music: [] };
Object.defineProperty(stats, 'state', { get: () => (ctx ? ctx.state : 'none'), enumerable: false });
if (typeof window !== 'undefined') window.__spectatorAudio = stats;
export function note(kind, from, what) { stats.started[kind]++; stats[from]++; stats.last.push(`${kind}:${from}:${what}`); if (kind === 'music') stats.music.push(`${from}:${what}`); if (stats.last.length > 40) stats.last.shift(); }

let ctx = null, buses = null, unlocked = false;
const waiters = new Set();
export const isUnlocked = () => unlocked;
export const whenUnlocked = (f) => { if (ctx && unlocked) f(ctx); else waiters.add(f); };
function create() {
  const AC = window.AudioContext || window.webkitAudioContext; if (!AC) return null;
  ctx = new AC(); stats.ctx++;
  const master = ctx.createGain(), comp = ctx.createDynamicsCompressor(); comp.threshold.value = -10; comp.knee.value = 12; comp.ratio.value = 6; comp.attack.value = 0.004; comp.release.value = 0.2;
  master.connect(comp); comp.connect(ctx.destination);
  buses = { master };
  for (const k of ['sfx', 'voice', 'music']) { const g = ctx.createGain(); g.connect(master); buses[k] = g; }
  applyGains(); return ctx;
}
function unlock() {
  if (unlocked) return; unlocked = true; stats.unlocked = true;
  const c = ctx || create(); if (!c) return;
  if (c.state === 'suspended') c.resume().catch(() => {});
  waiters.forEach((f) => f(c)); waiters.clear();
}
if (typeof window !== 'undefined') ['pointerdown', 'keydown', 'touchstart'].forEach((ev) => addEventListener(ev, unlock, { once: true, capture: true }));
/** cut off everything still sounding or frozen mid-sound (a paused context holds its sounds and would finish them when resumed): every source plays into a bus, so the buses are replaced */
export function flushSounds() {
  if (!buses) return;
  for (const k of ['sfx', 'voice', 'music']) { buses[k].disconnect(); const g = ctx.createGain(); g.connect(buses.master); buses[k] = g; }
  applyGains(); stats.flushes = (stats.flushes || 0) + 1;
}
export function applyGains() {
  if (!buses) return; const on = alerts.soundOn ? 1 : 0, t = ctx.currentTime;
  buses.master.gain.setTargetAtTime(prefs.master * on, t, 0.03);
  buses.sfx.gain.setTargetAtTime(prefs.sfx, t, 0.03); buses.voice.gain.setTargetAtTime(prefs.voice, t, 0.03); buses.music.gain.setTargetAtTime(prefs.music, t, 0.05);
}
/** The context and buses, or null while nothing may sound (no gesture yet, sound toggle off, master 0). */
export function live() { return unlocked && ctx && alerts.soundOn && prefs.master > 0 ? { ctx, buses } : null; }
/** Distance volume: the gain of a sound `d` metres from the camera (inverse model, like WebAudio's PannerNode 'inverse': full volume inside REF, then ref / (ref + k (d - ref)), never below FLOOR).
 *  1 when the setting is off or the emitter is unknown (global sounds, music and UI never go through this). */
export const DIST = { ref: 12, k: 0.55, floor: 0.12 };
export function distanceGain(d) {
  if (!(prefs.distance > 0) || d == null || !isFinite(d)) return 1;
  const g = d <= DIST.ref ? 1 : DIST.ref / (DIST.ref + DIST.k * (d - DIST.ref));
  return Math.max(DIST.floor, Math.min(1, g));
}
export const audible = (kind) => !!live() && (prefs[kind] ?? 1) > 0;
export const contextOf = () => ctx;

/** play mono / stereo PCM on a bus; returns the source node (or null when muted). opts: pan -1..1, gain, offset (s), loop, onend */
export function playPcm(kind, pcm, rate, { pan = 0, gain = 1, offset = 0, loop = false, onend = null, bufRate = 0 } = {}) {
  const L = live(); if (!L || !(prefs[kind] > 0)) { stats.skipped++; return null; }
  const { ctx: c, buses: b } = L, chans = Array.isArray(pcm) ? pcm : [pcm];
  const buf = c.createBuffer(chans.length, chans[0].length, bufRate || rate); chans.forEach((d, i) => buf.copyToChannel(d, i));
  const src = c.createBufferSource(); src.buffer = buf; src.playbackRate.value = 1; src.loop = loop;   // always the original speed and pitch: slow motion never touches sound
  const g = c.createGain(); g.gain.value = gain; let tail = src;
  tail.connect(g); tail = g;
  if (c.createStereoPanner && pan) { const p = c.createStereoPanner(); p.pan.value = Math.max(-1, Math.min(1, pan)); tail.connect(p); tail = p; }
  tail.connect(b[kind]); src.onended = () => { try { tail.disconnect(); g.disconnect(); } catch (e) { /* gone */ } if (onend) onend(); };
  src.start(0, Math.max(0, offset)); src.__gain = g; return src;
}
