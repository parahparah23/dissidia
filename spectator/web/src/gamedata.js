// Game data for the match details panel (ui/details.js), read from the viewer's OWN disc in the browser: equipment / accessory names, their help text and stats,
// summonstone names and the menu's equipment-slot and accessory icons. Nothing of it is uploaded, stored on the server or committed; without a disc the panel shows numbers only.
// Sources (docs: games/dissidia/docs/spectator.md "Match details"):
//   general_archive/main/main.bin (MPK) -> system.bin (ARC): 'item' = 104-byte records from +16 {u16 id, u16 name index, u16 help index, ..., +12 u8 slot (0 weapon,
//     1 arm, 2 head, 3 body), +14 u8 level, +60 s16 ATK, +62 DEF, +64 HP, +66 BRV}; 'acsr' = 68-byte records from +16 {u16 id, u16 name index, u16 help index, ..., +19 u8 condition
//     type (255 = a plain accessory)}.
//   general_archive/main/<lang>/main_lang.bin (MPK): item.bin / accessory.bin / party_command.bin (names, the mess text layout) and item_help.bin / accessory_help.bin ("UTF8" layout).
//   menu/en/menu_lpk_customize_gim_0.bin (menu pak) entry 6: the customization screen's icon sheet (slot icons, accessory rings).
//   text/en/mess_pk_party_setting_0.bin (mess pak): entry 2 = job names 0..15 (Freelancer .. Sage), entry 3 = each job's bonus line ("WR: ATK +3").
// Summonstones: the stone id's parameter record (FUN_088C6CA4, built at runtime) names its party_command.bin entry; STONE_NAME below is that id -> entry table (numbers only).
import { isoHas, isoGet } from './iso/isofs.js';
import { isoState, onDisc } from './iso/state.js';
import { decodeGIM } from './iso/gim.js';

const KEY = [0xED98, 0x90AB, 0x5E28, 0x8442, 0x32B1, 0x2DDA, 0xA657, 0xC8BF, 0x0033, 0x579A, 0xF227, 0x4B4C, 0x36A7, 0x927D, 0x739D, 0x84CE];
const MAIN = 'general_archive/main/main.bin', LANG = (l) => `general_archive/main/${l}/main_lang.bin`, ICONS = 'menu/en/menu_lpk_customize_gim_0.bin', JOBS = 'text/en/mess_pk_party_setting_0.bin';
export const GAMEDATA_FILES = [MAIN, LANG('en'), ICONS, JOBS];
/** summonstone id -> party_command.bin entry (the stone record's +4; read with PSPRECOMP_TAGTEAM_STONETAB). 0x00..0x0B are the AUTO stones. */
const STONE_NAME = { 0: 37, 1: 23, 2: 27, 3: 33, 4: 31, 5: 15, 6: 25, 7: 35, 8: 17, 9: 19, 10: 29, 11: 21, 12: 36, 13: 22, 14: 26, 15: 32, 16: 30, 17: 14, 18: 24, 19: 34, 20: 16,
  21: 18, 22: 28, 23: 20, 24: 50, 25: 51, 26: 61, 27: 52, 28: 49, 29: 46, 30: 47, 31: 48, 32: 57, 33: 55, 34: 58, 35: 54, 36: 53, 37: 56, 38: 59, 39: 60, 40: 38, 41: 39, 42: 40, 43: 41,
  44: 42, 45: 43, 46: 44, 47: 45, 48: 62, 49: 63, 50: 64, 53: 66, 54: 67, 55: 68, 56: 69, 57: 70, 58: 71, 59: 72, 61: 65 };
export const SLOT_NAMES = ['Weapon', 'Arm', 'Head', 'Body'];
/** icon sheet cells [x, y, w, h] (trimmed to their pixels when cut) */
const CELLS = { weapon: [4, 96, 26, 32], arm: [34, 96, 29, 32], head: [63, 96, 33, 32], body: [97, 96, 31, 32], ring: [30, 76, 23, 19], cond: [53, 76, 24, 19] };

const u16 = (b, o) => b[o] | (b[o + 1] << 8), u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0, s16 = (b, o) => (u16(b, o) << 16) >> 16;
function mpk(b) {   // "MPK " archive -> Map(name -> bytes)
  if (String.fromCharCode(...b.subarray(0, 4)) !== 'MPK ') throw new Error('not an MPK');
  const out = new Map();
  for (let i = 0, n = u32(b, 8); i < n; i++) {
    const o = 0x10 + 16 * i, no = u32(b, o), d = u32(b, o + 4), sz = u32(b, o + 8); let e = no; while (b[e]) e++;
    out.set(String.fromCharCode(...b.subarray(no, e)), b.subarray(d, d + sz));
  }
  return out;
}
function arc(b) {   // "ARC" archive -> Map(tag -> bytes)
  const out = new Map();
  for (let i = 0, n = u32(b, 4); i < n; i++) { const o = 16 + 16 * i; out.set(String.fromCharCode(...b.subarray(o + 4, o + 8)), b.subarray(u32(b, o + 8), u32(b, o + 8) + u32(b, o + 12))); }
  return out;
}
/** the mess text layout: u16 count, u16 starts[count] (in words), records {u16 byte length, u16 words ^ KEY[(i + j) % 16]} */
function messRecords(b) {
  const n = u16(b, 0), out = [];
  for (let i = 0; i < n; i++) {
    const a = u16(b, 2 + 2 * i) * 2, len = u16(b, a); let s = '';
    for (let j = 0; j < len >> 1; j++) s += String.fromCharCode(u16(b, a + 2 + 2 * j) ^ KEY[(i + j) % 16]);
    out.push(s.replace(/\0+$/, ''));
  }
  return out;
}
/** the "UTF8" layout of the help files: "UTF8", u32 count, u16 starts[count]; record i = u16 length + words ^ KEY[(i + j) % 16], giving UTF-8 with the game's markup */
function utf8Records(b) {
  const n = u32(b, 4), out = [], dec = new TextDecoder();
  for (let i = 0; i < n; i++) {
    const a = u16(b, 8 + 2 * i) * 2, len = u16(b, a), raw = new Uint8Array(len + 1);
    for (let j = 0; j * 2 < len; j++) { const w = u16(b, a + 2 + 2 * j) ^ KEY[(i + j) % 16]; raw[2 * j] = w & 255; raw[2 * j + 1] = w >> 8; }
    out.push(raw.subarray(0, len));
  }
  return out.map((r) => cleanHelp(r, dec));
}
/** game markup -> plain lines: 0x10 + 5 bytes starts a coloured run, 0x1B 0x00 ends it (a label / value gap), 0x1E 0x00 + a u16 draws an icon glyph, NULs pad */
function cleanHelp(r, dec) {
  const o = [];
  for (let i = 0; i < r.length;) {
    if (r[i] === 0x10) { i += 6; continue; }
    if (r[i] === 0x1B) { o.push(1); i += 2; continue; }
    if (r[i] === 0x1E) { i += 4; continue; }
    if (r[i] === 0) { i++; continue; }
    o.push(r[i++]);
  }
  return dec.decode(new Uint8Array(o)).replace(/　/g, ' ').replace(/\u0001(?=\s*(\n|$))/g, '').replace(/\u0001/g, ' ').replace(/[ \t]+/g, ' ').split('\n').map((l) => l.trim()).filter(Boolean);
}
/** a name without the game's glyph tags (0x1E + one glyph char) */
const cleanName = (s) => cleanLines(s).join(' ');
/** UTF-16 mess text -> lines: 0x10 + 2 chars starts a coloured run, 0x1B ends it, 0x1E + 1 char is a glyph tag */
const cleanLines = (s) => (s || '').replace(/\u0010[\s\S]{2}/g, '').replace(/\u001e[\s\S]/g, '').replace(/\u3000/g, ' ').replace(/[\u0000-\u0009\u000b-\u001f]/g, '').split('\n').map((l) => l.trim()).filter(Boolean);

let data = null, loading = null; const subs = new Set();
export const gameData = () => data;
export const onGameData = (f) => { subs.add(f); return () => subs.delete(f); };
const emit = () => subs.forEach((f) => { try { f(data); } catch (e) { console.error(e); } });

function cutIcons(sheet) {
  const im = decodeGIM(sheet); if (!im) return {};
  const src = document.createElement('canvas'); src.width = im.w; src.height = im.h; src.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(im.rgba), im.w, im.h), 0, 0);
  const out = {};
  for (const [k, [x, y, w, h]] of Object.entries(CELLS)) {
    const d = src.getContext('2d').getImageData(x, y, w, h).data; let x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (let yy = 0; yy < h; yy++) for (let xx = 0; xx < w; xx++) if (d[(yy * w + xx) * 4 + 3] > 20) { x0 = Math.min(x0, xx); x1 = Math.max(x1, xx); y0 = Math.min(y0, yy); y1 = Math.max(y1, yy); }
    if (x1 < x0) continue;
    const c = document.createElement('canvas'); c.width = x1 - x0 + 1; c.height = y1 - y0 + 1; c.getContext('2d').drawImage(src, x + x0, y + y0, c.width, c.height, 0, 0, c.width, c.height);
    out[k] = c.toDataURL();
  }
  return out;
}

/** read everything from the loaded disc (once per disc); null when there is no disc or the files are missing */
export async function loadGameData() {
  if (!isoState.ready) { data = null; emit(); return null; }
  if (loading) return loading;
  loading = (async () => {
    try {
      if (!isoHas(MAIN) || !isoHas(LANG('en'))) return null;
      const sys = arc(mpk(await isoGet(MAIN)).get('system.bin')), lang = mpk(await isoGet(LANG('en')));
      const iname = messRecords(lang.get('item.bin')), aname = messRecords(lang.get('accessory.bin')), pcmd = messRecords(lang.get('party_command.bin'));
      const ihelp = utf8Records(lang.get('item_help.bin')), ahelp = utf8Records(lang.get('accessory_help.bin'));
      const items = new Map(), accs = new Map();
      { const t = sys.get('item'); for (let o = 16; o + 104 <= t.length; o += 104) items.set(u16(t, o), { name: cleanName(iname[u16(t, o + 2)]), help: ihelp[u16(t, o + 4)] || [], slot: t[o + 12], level: t[o + 14],
        atk: s16(t, o + 60), def: s16(t, o + 62), hp: s16(t, o + 64), brv: s16(t, o + 66) }); }
      { const t = sys.get('acsr'); for (let o = 16; o + 68 <= t.length; o += 68) accs.set(u16(t, o), { name: cleanName(aname[u16(t, o + 2)]), help: ahelp[u16(t, o + 4)] || [], cond: t[o + 19] !== 255 }); }
      const stones = new Map(Object.entries(STONE_NAME).map(([id, k]) => [+id, cleanName(pcmd[k])]));
      let icons = {}; try { if (isoHas(ICONS)) icons = cutIcons(menuEntry(await isoGet(ICONS), 6)); } catch (e) { console.warn('details icons:', e); }
      let jobs = []; try { if (isoHas(JOBS)) { const pk = await isoGet(JOBS), nm = messRecords(menuEntry(pk, 2)), bon = messRecords(menuEntry(pk, 3));
        jobs = Array.from({ length: 16 }, (_, i) => ({ name: cleanName(nm[i]), bonus: cleanLines(bon[i]).map((l, k) => (k ? l : l.replace(/^[A-Z]{2}: /, ''))) })); } } catch (e) { console.warn('details jobs:', e); }
      return { items, accs, stones, icons, jobs };
    } catch (e) { console.warn('match details: could not read the game data from the disc', e); return null; }
  })();
  const got = await loading; loading = null; data = got; emit(); return data;
}
function menuEntry(b, i) { const o = 0x10 + 8 * i, off = u32(b, o), sz = u32(b, o + 4); return b.subarray(off, off + sz); }

let wired = false;
/** follow the disc: load when one is ready, clear when it goes */
export function wireGameData() { if (wired) return; wired = true; onDisc(() => loadGameData()); if (isoState.ready) loadGameData(); }
export const _test = { messRecords, utf8Records, cleanName, mpk, arc };
