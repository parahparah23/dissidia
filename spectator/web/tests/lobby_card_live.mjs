// Lobby card shows live HP/BRV + the match clock: local spectate server (static = vite build) fed by tools/spectate_fake_pub.py.
// usage: SPECTATOR_BASE=/ npx vite build --outDir /tmp/livecard_web && node tests/lobby_card_live.mjs   (CHROME=/usr/bin/google-chrome)
import { chromium } from 'playwright-core';
import { spawn } from 'node:child_process';
import fs from 'node:fs'; import os from 'node:os'; import path from 'node:path';
const tools = path.resolve(import.meta.dirname, '../../../psprecomp/tools'), web = process.env.WEB_DIR || '/tmp/livecard_web';
const HTTP = 18861, UDP = 18862, tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'lobbycard-'));
const cfg = path.join(tmp, 'c.json');
fs.writeFileSync(cfg, JSON.stringify({ http_host: '127.0.0.1', http_port: HTTP, udp_host: '127.0.0.1', udp_port: UDP, db_path: path.join(tmp, 'db'), static_dir: web, delay_ms: 300, admin_key: '', cookie_secure: false }));
const procs = []; let fails = 0;
const ok = (c, m) => { console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };
const srv = spawn('python3', [path.join(tools, 'spectate_server/spectate_server.py'), 'serve', '--config', cfg], { stdio: 'ignore' }); procs.push(srv);
await new Promise((r) => setTimeout(r, 1500));
const pub = spawn('python3', [path.join(tools, 'spectate_fake_pub.py'), '--server', `127.0.0.1:${UDP}`, '--http', `http://127.0.0.1:${HTTP}`, '--matches', '1', '--mode', '1', '--seconds', '60'], { stdio: 'ignore' }); procs.push(pub);
const browser = await chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome', headless: true, args: ['--no-sandbox'] });
try {
  const p = await (await browser.newContext({ viewport: { width: 1200, height: 800 } })).newPage(); const errs = [];
  p.on('pageerror', (e) => errs.push(e.message));
  await p.goto(`http://127.0.0.1:${HTTP}/`); await p.waitForSelector('.grid .mcard', { timeout: 60000 });   // (the latest battles panel shows at once now: its cards are .mcard too)
  const read = () => p.evaluate(() => ({ clock: document.querySelector('.mc-clock').textContent, n: [...document.querySelectorAll('.mc-row .mc-n')].map((e) => e.textContent), w: [...document.querySelectorAll('.mc-row .mini-bar i')].map((e) => parseFloat((/scaleX\(([^)]*)\)/.exec(e.style.transform) || [0, 0])[1]) * 100) }));
  await p.waitForFunction(() => /^\d+:\d\d$/.test(document.querySelector('.mc-clock').textContent), null, { timeout: 30000 });
  const a = await read(); await p.waitForTimeout(4500); const b = await read();
  console.log(JSON.stringify(a), JSON.stringify(b));
  ok(/^\d+:\d\d$/.test(a.clock) && a.clock !== '--:--', 'clock shows a time, not --:--');
  ok(a.clock !== b.clock, 'clock changes over 4.5 s');
  ok(a.n.every((x) => /^\d+$/.test(x)), 'HP/BRV numbers present');
  ok(a.w.some((x) => x > 0 && x <= 100), 'bars have width');
  ok(JSON.stringify(a.n) !== JSON.stringify(b.n) || JSON.stringify(a.w) !== JSON.stringify(b.w), 'bars/numbers move');
  await p.screenshot({ path: path.join(tmp, 'card.png'), clip: { x: 0, y: 0, width: 1200, height: 400 } }); console.log('shot', path.join(tmp, 'card.png'));
  ok(!errs.length, 'no page errors ' + errs.join('|'));
} finally { await browser.close(); for (const q of procs) q.kill(); }
process.exit(fails ? 1 : 0);
