// Read-only reader for the viewer's own Dissidia 012 ISO (PACKAGE.BIN by path hash). Ported from studio/retail.js.
// The file never leaves the browser: only Blob.slice reads on demand.
/* ---------------------------------------------------------------- ISO (PACKAGE.BIN by path hash) */
const CRC_T = (() => { const t = new Uint32Array(256); for (let i = 0; i < 256; i++) { let c = i; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; t[i] = c >>> 0; } return t; })();
function crc32(u8) { let c = 0xffffffff; for (let i = 0; i < u8.length; i++) c = CRC_T[(c ^ u8[i]) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; }
const REV8 = (() => { const t = new Uint8Array(256); for (let i = 0; i < 256; i++) { let r = 0; for (let k = 0; k < 8; k++) if (i & (1 << k)) r |= 1 << (7 - k); t[i] = r; } return t; })();
/** files whose real name is unknown (found by hash only): a made-up name stands in for the hash */
const ALIAS = { 'obj/p_for100_pal.gmo': 0x16d2ffa1 };   // Cecil's Paladin body (the cutscene model; the Dark Knight armour is its z_fo100 part)
export function dhash(path) {
  if (path in ALIAS) return ALIAS[path];
  const b = new TextEncoder().encode(path.toLowerCase()).map((x) => REV8[x]);
  const c = crc32(b); let r = 0;
  for (let k = 0; k < 32; k++) if (c & (1 << k)) r |= 1 << (31 - k);
  return r >>> 0;
}
export const ISO = { file: null, pkgLba: 0, index: null, name: '', store: null, onRead: null };   // store = the extracted-disc archive (iso/extract.js), onRead = lazy fill hook
async function isoRead(off, len) { return new Uint8Array(await ISO.file.slice(off, off + len).arrayBuffer()); }
async function isoFind(path) {
  const pvd = await isoRead(16 * 2048, 2048);
  if (String.fromCharCode(...pvd.slice(1, 6)) !== 'CD001') throw new Error('not an ISO 9660 image');
  let rec = pvd.slice(156, 190);
  for (const part of path.split('/').filter(Boolean)) {
    const dv = new DataView(rec.buffer, rec.byteOffset), lba = dv.getUint32(2, true), size = dv.getUint32(10, true);
    const d = await isoRead(lba * 2048, size); let i = 0, found = null;
    while (i < d.length) {
      const l = d[i]; if (!l) { i = (Math.floor(i / 2048) + 1) * 2048; continue; }
      const r = d.slice(i, i + l), nm = String.fromCharCode(...r.slice(33, 33 + r[32])).split(';')[0];
      if (nm.toUpperCase() === part.toUpperCase()) { found = r; break; }
      i += l;
    }
    if (!found) throw new Error(path + ' not found: is this Dissidia 012?');
    rec = found;
  }
  const dv = new DataView(rec.buffer, rec.byteOffset);
  return { lba: dv.getUint32(2, true), size: dv.getUint32(10, true) };
}
export async function isoOpen(file) {
  ISO.file = file; ISO.name = file.name;
  const pkg = await isoFind('PSP_GAME/USRDIR/DATA/PACKAGE.BIN'), inf = await isoFind('PSP_GAME/USRDIR/DATA/PACKAGE_INFO.BIN');
  const info = await isoRead(inf.lba * 2048, inf.size), dv = new DataView(info.buffer);
  if (String.fromCharCode(...info.slice(4, 8)) !== 'pack') throw new Error('PACKAGE_INFO.BIN is not in the expected format');
  const n = dv.getUint32(8, true), index = new Map();
  for (let i = 0; i < n; i++) { const o = 16 + i * 12; index.set(dv.getUint32(o, true), [dv.getUint32(o + 4, true), dv.getUint32(o + 8, true) & 0x0FFFFFFF]); }
  ISO.pkgLba = pkg.lba; ISO.index = index;
}
export const isoHas = (name) => !!((ISO.index && ISO.index.has(dhash(name))) || (ISO.store && ISO.store.has(name)));
export async function isoGet(name) {
  if (ISO.file && ISO.index && ISO.index.has(dhash(name))) { const [sec, size] = ISO.index.get(dhash(name)); const b = await isoRead((ISO.pkgLba + sec) * 2048, size); if (ISO.onRead) ISO.onRead(name, b); return b; }
  if (ISO.store && ISO.store.has(name)) return ISO.store.get(name);
  throw new Error(name + ' is not on the disc');
}
/** run without a disc image: only the extracted archive (an empty index keeps "a disc is loaded" checks true) */
export function isoOpenStore(store) { ISO.file = null; ISO.store = store; ISO.index = new Map(); ISO.name = (store.disc && store.disc.name) || 'saved disc'; }

