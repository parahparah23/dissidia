// The extracted-disc store: files copied from the viewer's own ISO into the Origin Private File System under
// extract_v<N>/, plus meta.json. Nothing leaves the browser. isofs.js reads from it when no ISO is open (ISO.store)
// and, while one is open, fills in missing pieces lazily (ISO.onRead).
import { ISO, isoHas, isoGet } from './isofs.js';
import { EXTRACT_VERSION, extractGroups } from './extract_manifest.js';
import { opfsAvailable } from './persist.js';
import { bgmFiles, readLooseIso } from '../audio/isoaudio.js';
export const musicKey = (f) => 'loose/PSP_GAME/USRDIR/DATA/BGM/' + f;

const DIR = 'extract_v' + EXTRACT_VERSION, safe = (n) => n.replace(/[^A-Za-z0-9._-]+/g, '_');
let meta = null, dirH = null, deferMeta = false, chain = Promise.resolve(), metaAt = 0;
/** during a long save: record what is written every couple of seconds, so a page that is reloaded or closed keeps it */
async function checkpoint() { if (Date.now() - metaAt < 2000) return; metaAt = Date.now(); await saveMeta(); }
async function dir(create = false) { if (!opfsAvailable()) return null; const root = await navigator.storage.getDirectory(); try { return await root.getDirectoryHandle(DIR, { create }); } catch { return null; } }
export const extractSupported = opfsAvailable;
async function saveMeta() { const f = await (await dirH.getFileHandle('meta.json', { create: true })).createWritable(); await f.write(JSON.stringify(meta)); await f.close(); }
/** open an existing archive of this version: -> store ({ has, get, size, disc }) or null */
export async function storeOpen() {
  dirH = await dir(false); if (!dirH) return null;
  try { meta = JSON.parse(await (await (await dirH.getFileHandle('meta.json')).getFile()).text()); } catch { return null; }
  if (meta.version !== EXTRACT_VERSION) return null;
  return storeObj();
}
function storeObj() {
  return {
    has: (n) => !!(meta && meta.entries[n]), disc: meta.disc, complete: meta.complete !== false && meta.effects === EFFECTS, count: () => Object.keys(meta.entries).length,
    size: () => Object.values(meta.entries).reduce((a, b) => a + b, 0),
    async get(n) { const f = await (await dirH.getFileHandle(safe(n))).getFile(); return new Uint8Array(await f.arrayBuffer()); },
  };
}
/** does the open archive hold the banter voice lines (made / topped up after they were added to the manifest)? */
export const storeHasBanter = () => !!(meta && meta.banter);
export const storeSize = () => (meta ? Object.values(meta.entries).reduce((a, b) => a + b, 0) : 0);
/** write one file (serialised: writes never overlap) and record it */
export function storeAdd(name, bytes) {
  return (chain = chain.then(async () => {
    if (!dirH || !meta) return; if (meta.entries[name]) return;
    const w = await (await dirH.getFileHandle(safe(name), { create: true })).createWritable(); await w.write(bytes); await w.close();
    meta.entries[name] = bytes.length; if (!deferMeta) await saveMeta();
  }).catch((e) => console.warn('extract store write failed', name, e)));
}
async function quotaCheck(estBytes) { const e = navigator.storage.estimate ? await navigator.storage.estimate() : null; if (e && e.quota && e.quota - (e.usage || 0) < estBytes * 1.1) throw new Error(`Not enough browser storage for the disc data (${(estBytes / 1048576).toFixed(0)} MB needed).`); }
const EFFECTS = 2;   // 2: with the prompt cameras
/** extract every non-lazy group from the OPEN ISO. onProgress(0..1, label). disc = { name, size, id } stored with it. Returns the store. */
export async function extractAll(disc, onProgress = () => {}) {
  if (!ISO.index || !ISO.file) throw new Error('no disc open');
  dirH = await dir(true); if (!dirH) throw new Error('This browser cannot keep files for this site.');
  if (!meta || meta.version !== EXTRACT_VERSION) meta = { version: EXTRACT_VERSION, entries: {}, disc, made: Date.now() }; else meta.disc = disc;
  const groups = extractGroups().filter((g) => !g.lazy), todo = []; let est = 0;
  for (const g of groups) { for (const n of g.names()) if (isoHas(n) && !meta.entries[n]) todo.push([n, g.label]); est += g.estMB * 1048576; }
  await quotaCheck(Math.min(est, 600 * 1048576));
  meta.complete = false; await saveMeta(); metaAt = Date.now();
  let i = 0; deferMeta = true;   // meta.json is not rewritten per file (2000+ voice files: that would be quadratic), only at checkpoints
  try {
    for (const [n, label] of todo) { await storeAdd(n, await isoGet(n)); onProgress(++i / todo.length, label); await checkpoint(); }
    await extractMusic(onProgress);
  } finally { deferMeta = false; }
  meta.banter = true;   // the 'banter' group above was stored (an archive made before has no such flag: loadLine asks for the ISO again)
  meta.effects = EFFECTS;   // the groups 'fx', 'objects' and 'cams' were stored (an archive made before has no such mark and counts as incomplete)
  meta.complete = true; await saveMeta(); onProgress(1, ''); return storeObj();
}
/** every battle track (loose DATA/BGM/*.AT3) the music table names, from the OPEN ISO, missing ones only; also the top-up for archives made before music was stored up front */
export async function extractMusic(onProgress = () => {}) {
  if (!ISO.file || !dirH || !meta) return 0;
  let table; try { table = await bgmFiles(); } catch (e) { console.warn('no music table on the disc', e.message); return 0; }   // the rest of the disc data is still saved
  const files = [...new Set(table.values())].filter((f) => !meta.entries[musicKey(f)]); let i = 0;
  for (const f of files) { try { await storeAdd(musicKey(f), await readLooseIso('PSP_GAME/USRDIR/DATA/BGM/' + f)); } catch (e) { console.warn('music not on the disc', f, e.message); } onProgress(++i / files.length, 'Music'); await checkpoint(); }
  return files.length;
}
/** lazy fill while an ISO is open and the store is in use: every read from the disc of a file the store lacks is kept */
export function enableLazy() { ISO.onRead = (name, bytes) => { if (meta && !meta.entries[name]) storeAdd(name, bytes.slice()); }; }
export async function storeClear() { meta = null; dirH = null; ISO.store = null; ISO.onRead = null; if (!opfsAvailable()) return; const root = await navigator.storage.getDirectory(); await root.removeEntry(DIR, { recursive: true }).catch(() => {}); }
export async function storeCreateEmpty(disc) { dirH = await dir(true); meta = { version: EXTRACT_VERSION, entries: {}, disc, made: Date.now() }; await saveMeta(); return storeObj(); }
