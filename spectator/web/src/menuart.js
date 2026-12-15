// Select-screen pictures from the viewer's OWN disc (refs #179): fighter portraits (256x256 slide-in art), face tiles, assist face strips and series logos, read from the free battle
// menu packs (menu/menu_pk_free_battle_gim_0..3.bin in PACKAGE.BIN) and decoded in the browser. Nothing is uploaded or stored on the server: the pictures are kept in this browser's
// IndexedDB ('dissidia-art', PNG blobs) so the homepage (deploy/homepage) and later visits show them without reading the disc again. Forgetting the disc clears them.
// Pack layout: tools/menu_pack.py; entry indices below were read off the US disc (same on EU / JP): portrait of fighter c = pack 0 entry 11+c (1-11), pack 1 entry c-12 (12-23),
// pack 2 entry c-24 (24-32); face tile = pack 2 entry 11+c; face strip = pack 3 entry 50+c. Aerith (33, DLC) has none of them.
import { decodeGIM } from './iso/gim.js';

const DB = 'dissidia-art', ST = 'img', PACK = (n) => `menu/menu_pk_free_battle_gim_${n}.bin`;
// series logo plates: white for Cosmos' fighters ('w'), black for Chaos' ('d', shown with mix-blend-mode: screen). Final Fantasy I's two are in the language pack (pack 4 below,
// entries 111 / 124); Dissidia 012 has only the black one. There is no black plate for XI and XIII (no Chaos fighter comes from them).
const LOGO_W = { 1: [4, 111], 2: [2, 77], 3: [2, 78], 4: [2, 79], 5: [2, 80], 6: [2, 81], 7: [2, 82], 8: [2, 83], 9: [2, 84], x: [2, 85], 11: [2, 86], 12: [2, 87], 13: [2, 88] };
const LOGO_D = { 1: [4, 124], 2: [2, 90], 3: [2, 91], 4: [3, 0], 5: [3, 1], 6: [3, 2], 7: [3, 3], 8: [3, 4], 9: [3, 5], x: [3, 6], 12: [3, 8], '012': [3, 9] };
const LANG_PACK = ['en', 'jp', 'fr', 'de', 'it', 'es'].map((L) => `menu/${L}/menu_lpk_free_battle_gim_0.bin`);
export const MENU_PACKS = [0, 1, 2, 3].map(PACK).concat(LANG_PACK[0]);
const portraitAt = (c) => (c <= 11 ? [0, 11 + c] : c <= 23 ? [1, c - 12] : c <= 32 ? [2, c - 24] : null);
export const FIGHTERS = Array.from({ length: 32 }, (_, i) => i + 1).filter((c) => c !== 23);

const urls = new Map(), subs = new Set();
export const menuURL = (key) => urls.get(key) || null;
export const menuArtReady = () => urls.size > 0;
/** the saved pictures are of the current set (bump CACHE_V when what buildMenuArt() makes changes: the next disc load rebuilds them) */
const CACHE_V = 'v/2';
export const menuArtCurrent = () => urls.has(CACHE_V);
export const onMenuArt = (f) => { subs.add(f); return () => subs.delete(f); };
const emit = () => subs.forEach((f) => { try { f(); } catch (e) { console.error(e); } });

const idb = () => new Promise((res, rej) => { const r = indexedDB.open(DB, 1); r.onupgradeneeded = () => r.result.createObjectStore(ST); r.onsuccess = () => res(r.result); r.onerror = () => rej(r.error); });
const tx = (db, mode, fn) => new Promise((res, rej) => { const t = db.transaction(ST, mode), s = t.objectStore(ST), out = fn(s); t.oncomplete = () => res(out && out.result); t.onerror = () => rej(t.error); });
function setAll(map) { for (const u of urls.values()) URL.revokeObjectURL(u); urls.clear(); for (const [k, b] of map) urls.set(k, URL.createObjectURL(b)); emit(); }

/** the pictures saved by an earlier visit (no disc needed) */
export async function loadCachedMenuArt() {
  try {
    const db = await idb(); const keys = await tx(db, 'readonly', (s) => s.getAllKeys()), vals = await tx(db, 'readonly', (s) => s.getAll()); db.close();
    if (keys && keys.length) setAll(new Map(keys.map((k, i) => [k, vals[i]])));
  } catch (e) { /* private mode / no IndexedDB: the pictures come back when the disc is read */ }
  return urls.size;
}
/** forget them (the disc was forgotten) */
export async function clearMenuArt() {
  setAll(new Map()); try { const db = await idb(); await tx(db, 'readwrite', (s) => s.clear()); db.close(); } catch (e) { /* ignore */ }
}

function parsePack(b) {
  const dv = new DataView(b.buffer, b.byteOffset, b.byteLength);
  if (String.fromCharCode(...b.subarray(0, 8)) !== 'menu pak') throw new Error('not a menu pak');
  const n = dv.getUint16(10, true); return (i) => { if (i >= n) return null; const o = dv.getUint32(0x10 + 8 * i, true), sz = dv.getUint32(0x14 + 8 * i, true); return sz ? b.subarray(o, o + sz) : null; };
}
async function png(g) {
  const im = decodeGIM(g), id = new ImageData(new Uint8ClampedArray(im.rgba), im.w, im.h);
  if (typeof document === 'undefined') { const c = new OffscreenCanvas(im.w, im.h); c.getContext('2d').putImageData(id, 0, 0); return c.convertToBlob({ type: 'image/png' }); }
  const c = document.createElement('canvas'); c.width = im.w; c.height = im.h; c.getContext('2d').putImageData(id, 0, 0); return new Promise((r) => c.toBlob(r, 'image/png'));
}
/** read the packs with `read(path) -> Uint8Array` (isofs isoGet), keep the pictures in this browser; resolves to how many */
export async function buildMenuArt(read) {
  const packs = []; for (const p of MENU_PACKS.slice(0, 4)) packs.push(parsePack(await read(p)));
  packs.push(() => null); for (const p of LANG_PACK) { try { packs[4] = parsePack(await read(p)); break; } catch (e) { /* not this language on this disc */ } }
  const want = []; const at = (key, pk, i) => want.push([key, pk, i]);
  for (const c of FIGHTERS) { const p = portraitAt(c); at('portrait/' + c, p[0], p[1]); at('face/' + c, 2, 11 + c); at('strip/' + c, 3, 50 + c); }
  for (const [s, [pk, i]] of Object.entries(LOGO_W)) at('logo/' + s + '/w', pk, i);
  for (const [s, [pk, i]] of Object.entries(LOGO_D)) at('logo/' + s + '/d', pk, i);
  const out = new Map([[CACHE_V, new Blob(['1'])]]);
  for (const [key, pk, i] of want) { const g = packs[pk](i); if (!g) continue; try { out.set(key, await png(g)); } catch (e) { console.warn('menu picture', key, e); } }
  try { const db = await idb(); await tx(db, 'readwrite', (s) => { s.clear(); for (const [k, b] of out) s.put(b, k); }); db.close(); } catch (e) { /* kept in memory only */ }
  setAll(out); return out.size;
}
