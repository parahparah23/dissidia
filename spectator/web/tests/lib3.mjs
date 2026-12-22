// Shared by the s23 tests: open a replay file in the 3D view, with or without the viewer's disc, and seek by stream tick.
import { page } from './lib2.mjs';
export const wait = (p, ms) => p.evaluate((m) => new Promise((r) => setTimeout(r, m)), ms);
export async function loadIso(p, iso) {
  await p.evaluate(() => { if (!document.getElementById('__iso')) document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
  await p.setInputFiles('#__iso', iso);
  await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
  await p.waitForFunction(() => (document.querySelector('.stage') || { dataset: {} }).dataset.models === 'iso', null, { timeout: 240000 });
  await p.waitForFunction(() => ['on', 'failed', 'off', 'simple', 'nodisc'].includes((document.querySelector('.stage') || { dataset: {} }).dataset.realstage), null, { timeout: 240000 });
}
export async function openReplay(env, { replay, iso, w = 1280, h = 720, view = '3d', cam = 'follow', settings = {}, reduced = false, pre = null } = {}) {
  const p = await page(env, { w, h, reduced });
  await p.addInitScript((s) => { const { cam, ...st } = s; localStorage.setItem('dissidia-spectator-settings', JSON.stringify(st)); sessionStorage.setItem('dissidia-spectator-settings-camera', cam); }, { cam, fx: 'full', quality: 'high', renderer: view, stageDetail: 'lite', ...settings });
  if (pre) await pre(p); await p.goto(env.url); await p.waitForSelector('#replay-file', { state: 'attached' }); await p.setInputFiles('#replay-file', replay);
  await p.waitForSelector(`.stage[data-viewer="${view}"]`, { timeout: 120000 });
  await p.waitForFunction(() => window.__spectator.view && window.__spectator.view.session.frames.length > 100, null, { timeout: 120000 });
  if (iso) await loadIso(p, iso);
  await pause(p); return p;
}
export const pause = (p) => p.evaluate(() => { const v = window.__spectator.view; v.session.paused = true; v.syncPlay && v.syncPlay(); });
/** seek to stream tick `f` and wait until the view drew it */
export async function seekTick(p, f, ms = 500) {
  await p.evaluate((f) => { const s = window.__spectator.view.session, fr = s.frames.find((x) => x.f >= f) || s.frames[s.frames.length - 1]; s.paused = true; s.seek(fr.t + 1e-4); }, f); await wait(p, ms);
}
