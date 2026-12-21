// Character face icons (refs #179). With the viewer's own disc: the game's battle HUD portrait
// (menu/jp/battle/chara_image/p_<code>_<1p|2p|3p>.gim, 128x128, per costume), decoded in the browser and kept in memory
// only (never stored, committed or uploaded; the saved-disc archive keeps the GIM files like the models).
import { CHARS } from './protocol.js';
import { charInitial } from './protocol.js';
import { ISO, isoHas, isoGet } from './iso/isofs.js';
import { isoState } from './iso/state.js';
import { faceURL, artImg } from './art.js';

const PATHS = (code, costume) => {
  const cs = ['1p', '1p', '2p', '3p'][costume] || '1p', out = [];
  for (const L of ['jp', 'en']) out.push(`menu/${L}/battle/chara_image/p_${code}_${cs}.gim`);
  if (cs !== '1p') for (const L of ['jp', 'en']) out.push(`menu/${L}/battle/chara_image/p_${code}_1p.gim`);
  for (const L of ['jp', 'en']) out.push(`menu/${L}/story_mode/chara2/p_${code}_1p.gim`);
  return out;
};
export const iconPaths = (code) => [...new Set([1, 2, 3].flatMap((c) => PATHS(code, c)).concat(['jp', 'en'].map((L) => `menu/${L}/common/chara_face_in_name/p_${code}_face_in_name.gim`)))];
const STRIP = (code) => ['jp', 'en'].map((L) => `menu/${L}/common/chara_face_in_name/p_${code}_face_in_name.gim`);

const disc = new Map(), bound = new Set(); let discGen = 0;
const mk = (w, h) => { const c = document.createElement('canvas'); c.width = w; c.height = h; return c; };

/** crop a portrait to its visible pixels (the HUD pictures are 128x128 with a lot of empty border) */
function trim(c) {
  const g = c.getContext('2d'), d = g.getImageData(0, 0, c.width, c.height).data; let x0 = c.width, y0 = c.height, x1 = -1, y1 = -1;
  for (let y = 0; y < c.height; y++) for (let x = 0; x < c.width; x++) if (d[(y * c.width + x) * 4 + 3] > 24) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
  if (x1 < x0) return c; const w = x1 - x0 + 1, h = y1 - y0 + 1, o = mk(w, h); o.getContext('2d').drawImage(c, x0, y0, w, h, 0, 0, w, h); return o;
}
async function loadDisc(charId, costume) {
  const code = CHARS[charId] && CHARS[charId][1]; if (!code) return null;
  const { decodeGIM } = await import('./iso/gmo.js');   // lazy: gmo.js pulls in three.js, which the front page must not wait for
  for (const p of PATHS(code, costume)) if (isoHas(p)) { const im = decodeGIM(await isoGet(p)); const c = mk(im.w, im.h); c.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(im.rgba), im.w, im.h), 0, 0); return trim(c); }
  for (const p of STRIP(code)) if (isoHas(p)) {   // the face strip: crop the face (left part) to a square
    const im = decodeGIM(await isoGet(p)), src = mk(im.w, im.h); src.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(im.rgba), im.w, im.h), 0, 0);
    const c = mk(64, 64); c.getContext('2d').drawImage(src, 6, 0, 36, 28, 0, 6, 64, 50); return c;
  }
  return null;
}
/** the disc's icon canvas for a character + costume, or null (no disc / not on it): callers fall back to initials */
export const iconFor = (charId, costume = 1) => disc.get(charId + ':' + (costume || 1)) || null;
export const iconSource = (charId, costume = 1) => (disc.has(charId + ':' + (costume || 1)) ? 'disc' : 'initials');
export const discIconsLoaded = () => disc.size;

/** decode the disc's icons for every character / costume (once per disc); refreshes every bound element */
export async function loadDiscIcons() {
  const gen = ++discGen; if (!isoState.ready) { disc.clear(); refreshIcons(); return 0; }
  const todo = []; for (const id of Object.keys(CHARS)) for (const cs of [1, 2, 3]) todo.push([+id, cs]);
  const got = new Map(); await Promise.all(todo.map(async ([id, cs]) => { try { const c = await loadDisc(id, cs); if (c) got.set(id + ':' + cs, c); } catch (e) { /* not on this disc */ } }));
  if (gen !== discGen) return 0; disc.clear(); got.forEach((v, k) => disc.set(k, v)); refreshIcons(); return disc.size;
}
let wired = false;
export function wireIsoIcons() { if (wired) return; wired = true; isoState.on(() => { const k = isoState.ready ? isoState.name : ''; if (k !== wireIsoIcons.k) { wireIsoIcons.k = k; loadDiscIcons(); } }); if (isoState.ready) loadDiscIcons(); }

/** a badge element showing the icon (a canvas) or, without one, `initials ? the character's initials : nothing`; `get()` -> [charId, costume] is re-read on refreshIcons() (tag-in, disc loaded) */
export function iconEl(get, cls = 'ci', initials = true) {
  wireIsoIcons(); const e = document.createElement('span'); e.className = cls; e._get = get; e._ini = initials; bound.add(e); paint(e); return e;
}
function paint(e) {
  const [id, cs] = e._get(), key = id + ':' + (cs || 1), src = iconFor(id, cs || 1), url = src || e._noArt === id ? null : faceURL(id), kind = src ? 'disc' : url ? 'hd' : 'initials';
  if (e._key === key + kind) return; e._key = key + kind; e.dataset.icon = kind; e.dataset.char = id;
  if (url) {   // without a disc: the HD pack's face; the initials come back if it cannot be loaded
    const img = artImg(url, 'ci-hd'); img.onerror = () => { if (e._key !== key + kind) return; e._noArt = id; paint(e); }; e.replaceChildren(img); return;
  }
  if (!src) { e.replaceChildren(); if (e._ini) e.textContent = charInitial(id); return; }
  const c = mk(64, 64), g = c.getContext('2d'), r = Math.min(64 / src.width, 64 / src.height); g.drawImage(src, (64 - src.width * r) / 2, (64 - src.height * r) / 2, src.width * r, src.height * r); e.replaceChildren(c);
}
export function refreshIcons() { for (const c of [...bound]) { if (!c.isConnected && c._seen) { bound.delete(c); continue; } c._seen = c.isConnected || c._seen; paint(c); } }
