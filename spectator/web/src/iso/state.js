// Global state of the viewer's own ISO (never uploaded; read with Blob.slice).
// Remembering it between visits (all inside this browser):
//  - Chromium: the FileSystemFileHandle (IndexedDB). Reload: queryPermission() 'granted' -> silent; 'prompt' -> a one-click button, and the first click / tap anywhere asks again by itself.
//  - Browsers without handles: only what the viewer needs is extracted into the OPFS (iso/extract.js,
//    iso/extract_manifest.js; ~70 MB instead of 1.7 GB) and read from there with no prompt; missing pieces (other
//    costumes, music) are fetched lazily while a disc is loaded.
//  - localStorage 'dissidia-disc' = { name, size, id } of the last disc (shown in the status; the extracted archive carries the same record).
import { isoOpen, ISO, isoOpenStore } from './isofs.js';
import { saveHandle, loadHandle, opfsFile, opfsAvailable, forgetSaved } from './persist.js';
import { storeOpen, extractAll, enableLazy, storeClear, storeSize, extractSupported } from './extract.js';
const subs = new Set(), LS = 'dissidia-disc';
export const isoState = {
  ready: false, restored: false, busy: false, name: '', error: '', saved: null, progress: -1, via: '', lastVisit: false, musicMissing: false, banterMissing: false, extractBytes: 0, extractStatus: '', partial: false,   // saved = { name, kind: 'handle' } when a remembered disc exists but is not loaded
  on(f) { subs.add(f); return () => subs.delete(f); },
  emit() { subs.forEach((f) => f(this)); },
};
/** changes only when the disc itself does (not on the many progress notices of a save): for listeners that reload or rebuild something */
export const discKey = () => `${isoState.ready}:${isoState.busy}:${isoState.name}`;
/** fn runs when discKey() changes -> unsubscribe */
export function onDisc(fn) { let k = discKey(); return isoState.on(() => { const n = discKey(); if (n !== k) { k = n; fn(); } }); }
export const isoSupported = () => 'showOpenFilePicker' in window;
const lsGet = () => { try { return JSON.parse(localStorage.getItem(LS)); } catch { return null; } };
const lsSet = (d) => { try { localStorage.setItem(LS, JSON.stringify(d)); } catch { /* private mode */ } };
async function discId(file) {   // a short id: size + a hash of the volume descriptor sector
  const b = new Uint8Array(await file.slice(16 * 2048, 17 * 2048).arrayBuffer()); let h = 2166136261; for (const x of b) { h ^= x; h = Math.imul(h, 16777619) >>> 0; }
  return file.size.toString(16) + '-' + h.toString(16);
}
export async function useIsoFile(file) {
  isoState.busy = true; isoState.error = ''; isoState.musicMissing = false; isoState.banterMissing = false; isoState.emit();
  try { await isoOpen(file); isoState.ready = true; isoState.name = file.name; isoState.lastVisit = false; lsSet({ name: file.name, size: file.size, id: await discId(file) }); }
  catch (e) { isoState.ready = false; isoState.error = e.message; throw e; }
  finally { isoState.busy = false; isoState.emit(); }
}
/** extract what the viewer needs from the OPEN disc into the OPFS (no-handle browsers; also the explicit "keep" call) */
export async function extractNow() {
  if (!ISO.file || !extractSupported()) return null;
  isoState.progress = 0; isoState.extractStatus = 'Saving disc data'; isoState.emit();
  try {
    const d = lsGet() || { name: ISO.name, size: ISO.file.size, id: await discId(ISO.file) };
    let shown = '';
    const st = await extractAll(d, (p, label) => { isoState.progress = p; isoState.extractStatus = label ? `Saving disc data: ${label}` : ''; const k = Math.floor(p * 100) + label; if (k !== shown) { shown = k; isoState.emit(); } });
    isoState.partial = false;
    ISO.store = st; enableLazy(); isoState.via = 'extract'; isoState.extractBytes = storeSize(); return st;
  } finally { isoState.progress = -1; isoState.extractStatus = ''; isoState.emit(); }
}
export const keepCopy = () => extractNow();
/** Picker: File System Access API where present (Chromium; the handle is remembered, nothing is copied), otherwise an <input type=file> and Blob.slice (Firefox / Safari / phones: the needed data is extracted). */
export async function pickIso() {
  let file, handle = null;
  if (isoSupported()) { const [hd] = await showOpenFilePicker({ types: [{ description: 'PSP disc image', accept: { 'application/x-iso9660-image': ['.iso'] } }] }); handle = hd; file = await hd.getFile(); }
  else file = await new Promise((res, rej) => { const i = document.createElement('input'); i.type = 'file'; i.accept = '.iso'; i.onchange = () => (i.files[0] ? res(i.files[0]) : rej(new DOMException('cancelled', 'AbortError'))); i.click(); });
  await useIsoFile(file);
  if (handle) { await saveHandle(handle); isoState.via = 'handle'; isoState.emit(); }
  else if (extractSupported()) extractNow().catch((e) => { isoState.error = e.message; isoState.emit(); });
  return { file, remembered: !!handle };
}
export const canKeepCopy = () => !isoSupported() && extractSupported();
export const storedBytes = () => isoState.extractBytes;
let clickHook = null;
function armFirstClick() {   // permission prompts need a user gesture: the first click / tap anywhere asks for the saved handle
  if (clickHook) return; clickHook = () => { removeEventListener('click', clickHook, true); clickHook = null; useSavedDisc().catch(() => {}); };
  addEventListener('click', clickHook, true);
}
/** next visit */
export async function restoreIso() {
  try { await restoreIso1(); } finally { isoState.restored = true; isoState.emit(); }
}
async function restoreIso1() {
  try {
    const hd = await loadHandle().catch(() => null);
    if (hd) {
      const perm = hd.queryPermission ? await hd.queryPermission({ mode: 'read' }) : 'prompt';
      if (perm === 'granted') { await useIsoFile(await hd.getFile()); isoState.via = 'handle'; isoState.lastVisit = true; isoState.emit(); return; }
      isoState.saved = { name: hd.name, kind: 'handle', hd }; isoState.emit(); armFirstClick(); return;
    }
    // the extracted archive: no prompt at all
    let st = await storeOpen();
    if (st) { isoOpenStore(st); ISO.store = st; isoState.ready = true; isoState.name = st.disc && st.disc.name || 'saved disc'; isoState.via = 'extract'; isoState.lastVisit = true; isoState.extractBytes = storeSize(); isoState.partial = !st.complete; isoState.emit(); return; }
    // a legacy whole-ISO copy: extract what is needed, then delete the copy
    const f = await opfsFile();
    if (f) {
      await useIsoFile(f); isoState.lastVisit = true; isoState.via = 'opfs'; isoState.emit();
      try { await extractNow(); await (await navigator.storage.getDirectory()).removeEntry('disc.iso').catch(() => {}); } catch (e) { console.warn('migration of the stored disc failed (the full copy is kept)', e); }
    }
  } catch (e) { console.warn('saved disc not usable', e); isoState.error = 'The saved disc data could not be read (' + e.message + ').'; }
}
/** the one-click button (also the first click anywhere): needs a user gesture for requestPermission */
export async function useSavedDisc() {
  const sv = isoState.saved; if (!sv || !sv.hd) return;
  if ((await sv.hd.requestPermission({ mode: 'read' })) !== 'granted') return;
  await useIsoFile(await sv.hd.getFile()); isoState.saved = null; isoState.via = 'handle'; isoState.lastVisit = true; isoState.emit();
}
export async function forgetDisc() {
  await forgetSaved(); await storeClear(); isoState.partial = false; try { localStorage.removeItem(LS); } catch { /* ok */ }
  isoState.saved = null; isoState.via = ''; isoState.extractBytes = 0; isoState.lastVisit = false; isoState.emit();
}
