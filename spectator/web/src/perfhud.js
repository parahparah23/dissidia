// Debug overlay for measuring scroll smoothness on a phone: add ?perf=1 (or #/history?perf=1) to the address. Shows the
// frame rate, frame time p50 / p95 / max over the last 2 s, the count of slow frames (> 33 ms) and long tasks (> 50 ms,
// Chromium only; elsewhere the slow-frame count stands in), and the scroll speed.
export function wantPerf() { return /[?&]perf=1\b/.test(location.search + location.hash); }
export function startPerfHud() {
  if (document.getElementById('perfhud')) return;
  const el = document.createElement('div'); el.id = 'perfhud'; el.setAttribute('role', 'status');
  el.style.cssText = 'position:fixed;left:4px;bottom:4px;z-index:99999;font:11px/1.35 monospace;color:#bff;background:rgba(0,0,0,.82);padding:5px 7px;border:1px solid #4ad;white-space:pre;pointer-events:auto;max-width:92vw';
  const copy = document.createElement('button'); copy.textContent = 'Copy'; copy.style.cssText = 'float:right;margin-left:8px;font:10px monospace'; el.append(copy); const txt = document.createElement('span'); el.append(txt); document.body.append(el);
  let last = 0, win = [], slow = 0, longTasks = 0, longMax = 0, y0 = scrollY, ty = performance.now(), speed = 0, collapsed = false, report = '';
  el.addEventListener('click', (e) => { if (e.target === copy) { try { navigator.clipboard.writeText(report); } catch (x) { /* ignore */ } return; } collapsed = !collapsed; });
  try { new PerformanceObserver((l) => { for (const e of l.getEntries()) { longTasks++; longMax = Math.max(longMax, e.duration); } }).observe({ entryTypes: ['longtask'] }); } catch (e) { /* Firefox / Safari: no long task API */ }
  const q = (a, p) => a[Math.min(a.length - 1, Math.floor(a.length * p))] || 0;
  let n = 0;
  const tick = (t) => {
    if (last) { const d = t - last; win.push([t, d]); if (d > 33) slow++; } last = t;
    while (win.length && t - win[0][0] > 2000) win.shift();
    if (++n % 10 === 0) {
      const now = performance.now(); speed = Math.abs(scrollY - y0) / ((now - ty) / 1000); y0 = scrollY; ty = now;
      const f = win.map((x) => x[1]).sort((a, b) => a - b), fps = f.length / 2;
      report = `${location.hash || '/'} ${innerWidth}x${innerHeight} dpr${devicePixelRatio} | ${fps.toFixed(0)} fps | frame ms p50 ${q(f, .5).toFixed(1)} p95 ${q(f, .95).toFixed(1)} max ${(f[f.length - 1] || 0).toFixed(1)} | slow(>33ms) ${slow} | longtasks ${longTasks} (max ${longMax.toFixed(0)} ms) | scroll ${speed.toFixed(0)} px/s`;
      txt.textContent = collapsed ? `${fps.toFixed(0)} fps  p95 ${q(f, .95).toFixed(0)} ms` : report.split(' | ').join('\n');
      el.dataset.p95 = q(f, .95).toFixed(1); el.dataset.slow = String(slow); el.dataset.fps = fps.toFixed(0);
    }
    requestAnimationFrame(tick);
  };
  requestAnimationFrame(tick);
}
