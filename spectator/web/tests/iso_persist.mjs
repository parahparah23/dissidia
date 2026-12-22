// Remembered disc: (1) Chromium file handle in IndexedDB (an OPFS handle stands in for a picked file), (2) browsers
// without handles: copy into the OPFS, (3) "Forget saved disc". The ISO is a tiny synthetic ISO 9660 image with the
// three paths the viewer looks up (no game data).
import { start, page, shot } from './lib2.mjs';
const SEC = 2048;
function mkIso() {
  const b = new Uint8Array(SEC * 24), dv = new DataView(b.buffer);
  const rec = (off, name, lba, size, dir) => { const nl = name.length, len = 33 + nl + ((33 + nl) % 2); b[off] = len; dv.setUint32(off + 2, lba, true); dv.setUint32(off + 10, size, true); b[off + 25] = dir ? 2 : 0; b[off + 32] = nl; for (let i = 0; i < nl; i++) b[off + 33 + i] = name.charCodeAt(i); return len; };
  b[16 * SEC] = 1; [...'CD001'].forEach((c, i) => { b[16 * SEC + 1 + i] = c.charCodeAt(0); }); rec(16 * SEC + 156, '\0', 17, SEC, true);
  rec(17 * SEC, 'PSP_GAME', 18, SEC, true); rec(18 * SEC, 'USRDIR', 19, SEC, true); rec(19 * SEC, 'DATA', 20, SEC, true);
  const n = rec(20 * SEC, 'PACKAGE.BIN;1', 22, SEC, false); rec(20 * SEC + n, 'PACKAGE_INFO.BIN;1', 21, SEC, false);
  [...'pack'].forEach((c, i) => { b[21 * SEC + 4 + i] = c.charCodeAt(0); });
  return Buffer.from(b).toString('base64');
}
const iso = mkIso();
const env = await start(); let fails = 0; const ok = (c, m) => { console.log((c ? 'PASS ' : 'FAIL ') + m); if (!c) fails++; };
const isoReady = (p) => p.waitForFunction(() => window.__spectator.isoState.ready, null, { timeout: 15000 });
try {
  // 1. handle path
  let p = await page(env); await p.goto(env.url); await p.waitForSelector('#bell');
  await p.evaluate(async (b64) => {
    const bytes = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0)), root = await navigator.storage.getDirectory(); await root.removeEntry('picked.iso').catch(() => {});
    const fh = await root.getFileHandle('picked.iso', { create: true }), w = await fh.createWritable(); await w.write(bytes); await w.close();
    await window.__spectator.useIsoFile(await fh.getFile()); await window.__spectator.persist.saveHandle(fh);
  }, iso);
  ok(await p.evaluate(() => window.__spectator.isoState.ready), 'disc loaded once');
  await p.reload(); await isoReady(p);
  ok(await p.evaluate(() => window.__spectator.isoState.via) === 'handle', 'after a reload the saved handle loads the disc without picking');
  ok(await p.$eval('#iso-btn .lbl', (e) => e.textContent) === 'Disc loaded from last visit', 'header says the disc was loaded from the last visit');
  await p.evaluate(async () => { const r = await navigator.storage.getDirectory(); await r.removeEntry('picked.iso'); });
  await p.click('.tools #iso-btn').catch(() => {});
  await p.context().close();
  // 2. no-handle path: copy into the OPFS, next visit loads from it
  p = await page(env); await p.addInitScript(() => { delete window.showOpenFilePicker; });
  await p.goto(env.url); await p.waitForSelector('#bell');
  await p.evaluate(async (b64) => {
    const file = new File([Uint8Array.from(atob(b64), (c) => c.charCodeAt(0))], 'Dissidia.iso');
    await window.__spectator.useIsoFile(file); await window.__spectator.keepCopy(file);
  }, iso);
  await p.reload(); await isoReady(p);
  ok(await p.evaluate(() => window.__spectator.isoState.via) === 'extract', 'without file handles the extracted archive loads the disc on the next visit (no prompt)');
  await p.click('#bell + * ').catch(() => {}); await p.click('button[aria-label=Settings]'); await shot(p, '14_forget_saved_disc');
  await p.click('#iso-forget'); await p.waitForFunction(() => !window.__spectator.isoState.via, null, { timeout: 5000 });
  await p.reload(); await p.waitForSelector('#bell'); await p.evaluate(() => new Promise((r) => setTimeout(r, 600)));
  ok(!(await p.evaluate(() => window.__spectator.isoState.ready)), 'Forget saved disc: nothing loads after a reload');
  await p.context().close();
  // 2b. a save that was cut short (page reloaded mid-save): the disc still loads, and the page says it is only partly saved
  p = await page(env); await p.addInitScript(() => { delete window.showOpenFilePicker; });
  await p.goto(env.url); await p.waitForSelector('#bell');
  await p.evaluate(async (b64) => {
    await window.__spectator.useIsoFile(new File([Uint8Array.from(atob(b64), (c) => c.charCodeAt(0))], 'Dissidia.iso')); await window.__spectator.keepCopy();
    const d = await (await navigator.storage.getDirectory()).getDirectoryHandle('extract_v1'), fh = await d.getFileHandle('meta.json'), m = JSON.parse(await (await fh.getFile()).text());
    m.complete = false; const w = await fh.createWritable(); await w.write(JSON.stringify(m)); await w.close();
  }, iso);
  await p.reload(); await isoReady(p);
  ok(/only partly saved/.test(await p.$eval('#iso-save', (e) => (e.hidden ? '' : e.textContent))), 'a cut-short save: loaded, and the page asks for the ISO again');
  await p.context().close();
  // 2c. an archive saved before the effect files were listed: loads, and the page asks for the ISO; picking it again finishes it
  p = await page(env); await p.addInitScript(() => { delete window.showOpenFilePicker; });
  await p.goto(env.url); await p.waitForSelector('#bell');
  await p.evaluate(async (b64) => {
    await window.__spectator.useIsoFile(new File([Uint8Array.from(atob(b64), (c) => c.charCodeAt(0))], 'Dissidia.iso')); await window.__spectator.keepCopy();
    const d = await (await navigator.storage.getDirectory()).getDirectoryHandle('extract_v1'), fh = await d.getFileHandle('meta.json'), m = JSON.parse(await (await fh.getFile()).text());
    delete m.effects; const w = await fh.createWritable(); await w.write(JSON.stringify(m)); await w.close();
  }, iso);
  await p.reload(); await isoReady(p);
  const bar = () => p.$eval('#iso-save', (e) => (e.hidden ? '' : e.textContent));
  ok(/Pick your ISO again/.test(await bar()), 'an archive without the effect files: loaded, and the page asks for the ISO');
  await p.evaluate(async (b64) => { await window.__spectator.useIsoFile(new File([Uint8Array.from(atob(b64), (c) => c.charCodeAt(0))], 'Dissidia.iso')); await window.__spectator.keepCopy(); }, iso);
  await p.reload(); await isoReady(p); ok(!/Pick your ISO again/.test(await bar()), 'picked again: complete');
  await p.context().close();
  // 3. a legacy whole-ISO copy in the OPFS is migrated (extracted, then the full copy is deleted)
  p = await page(env); await p.addInitScript(() => { delete window.showOpenFilePicker; });
  await p.goto(env.url); await p.waitForSelector('#bell');
  await p.evaluate(async (b64) => { const root = await navigator.storage.getDirectory(); const fh = await root.getFileHandle('disc.iso', { create: true }), w = await fh.createWritable(); await w.write(Uint8Array.from(atob(b64), (c) => c.charCodeAt(0))); await w.close(); }, iso);
  await p.reload(); await isoReady(p); await p.waitForFunction(() => window.__spectator.isoState.via === 'extract', null, { timeout: 15000 });
  ok(await p.evaluate(async () => { const r = await navigator.storage.getDirectory(); try { await r.getFileHandle('disc.iso'); return false; } catch { return true; } }), 'migration: the full copy was deleted after extracting');
  await p.reload(); await isoReady(p); ok(await p.evaluate(() => window.__spectator.isoState.via) === 'extract', 'after the migration the archive loads it');
  await p.context().close();
  // 4. Chromium handle whose permission is 'prompt': a one-click button, and the first click anywhere asks again
  p = await page(env); await p.goto(env.url); await p.waitForSelector('#bell');
  await p.evaluate(async (b64) => { const root = await navigator.storage.getDirectory(), fh = await root.getFileHandle('picked2.iso', { create: true }), w = await fh.createWritable(); await w.write(Uint8Array.from(atob(b64), (c) => c.charCodeAt(0))); await w.close(); await window.__spectator.persist.saveHandle(fh); }, iso);
  await p.addInitScript(() => { FileSystemFileHandle.prototype.queryPermission = async () => 'prompt'; FileSystemFileHandle.prototype.requestPermission = async () => { window.__asked = (window.__asked || 0) + 1; return 'granted'; }; });
  await p.reload(); await p.waitForSelector('#iso-saved:not([hidden])', { timeout: 10000 });
  ok(!(await p.evaluate(() => window.__spectator.isoState.ready)), 'prompt state: not loaded yet, one-click button shown');
  await p.mouse.click(300, 400); await isoReady(p);
  ok(await p.evaluate(() => window.__asked) === 1, 'the first click anywhere re-requested the permission and loaded the disc');
  await p.context().close();
} finally { await env.stop(); }
console.log(fails ? fails + ' FAILED' : 'ALL PASSED'); process.exit(fails ? 1 : 0);
