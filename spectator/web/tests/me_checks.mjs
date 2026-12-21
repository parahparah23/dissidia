// "My matches" sign-in / delete / CSRF / rate-limit checks against the REAL spectator server (not the mock) with the built app (npm run build first).
// Run: node tests/me_checks.mjs   (needs system Chrome; python3; starts and stops its own server on random ports)
import { spawn, spawnSync } from 'node:child_process';
import { chromium } from 'playwright-core';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import httpMod from 'node:http';

const here = path.dirname(fileURLToPath(import.meta.url)), web = path.resolve(here, '..'), tools = path.resolve(web, '../../psprecomp/tools');
let fails = 0;
const ok = (c, msg) => { console.log((c ? 'PASS ' : 'FAIL ') + msg); if (!c) fails++; };
const dist = path.join(web, 'dist');
if (!fs.existsSync(path.join(dist, 'index.html'))) { console.error('run `npx vite build --base /watch/` first'); process.exit(2); }
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'me_checks_'));
const http = 20000 + Math.floor(Math.random() * 10000), udp = 30000 + Math.floor(Math.random() * 10000);
const base = `http://127.0.0.1:${http}/watch`;
const fakeDiscord = httpMod.createServer((rq, rs) => { const t = (rq.headers.authorization || '').replace('Bearer ', ''); const id = t.startsWith('tok-linked-') ? '111111111111111111' : t.startsWith('tok-other-') ? '222222222222222222' : '';
  rs.writeHead(id ? 200 : 401, { 'content-type': 'application/json' }); rs.end(JSON.stringify(id ? { id, username: 'x' } : { message: '401: Unauthorized' })); });
await new Promise((r) => fakeDiscord.listen(0, '127.0.0.1', r));
const cfg = { discord_api: `http://127.0.0.1:${fakeDiscord.address().port}`, http_port: http, udp_host: '127.0.0.1', udp_port: udp, base_path: '/watch', db_path: tmp + '/t.db', static_dir: dist, delay_ms: 150, idle_timeout_s: 3,
  min_store_frames: 30, cookie_secure: false, webcode_minutes: 0.04, code_attempts_per_ip_hour: 30, register_per_ip_hour: 1000, weblogin_per_pub_hour: 1000 };
fs.writeFileSync(tmp + '/c.json', JSON.stringify(cfg));
const srv = spawn('python3', ['-I', path.join(tools, 'spectate_server/spectate_server.py'), 'serve', '--config', tmp + '/c.json'], { stdio: ['ignore', 'ignore', 'pipe'], detached: true });
await new Promise((res, rej) => { srv.stderr.on('data', (d) => { if (String(d).includes('listening')) res(); }); srv.on('exit', (c) => rej(new Error('server exited ' + c))); });
const stored = []; srv.stderr.on('data', (d) => { if (String(d).includes('stored match')) stored.push(1); });
const pub = (args) => { const r = spawnSync('python3', ['-I', path.join(tools, 'spectate_fake_pub.py'), '--server', `127.0.0.1:${udp}`, '--http', base, '--mode', '1v1', '--seconds', '4', '--speed', '3', ...args], { encoding: 'utf8' }); if (r.status) throw new Error(r.stderr); };
const api = async (p, opt = {}) => { const r = await fetch(base + p, opt); return { s: r.status, j: await r.json().catch(() => ({})) }; };
let browser;
try {
  console.log('seeding');
  pub(['--seed', '1', '--dup', '2', '--creds-out', tmp + '/c_ab.json']);               // match A: publishers P0 and P1
  pub(['--seed', '2', '--dup', '1', '--creds-in', tmp + '/c_ab.json']);                // match B: only P0
  console.log('seeded, waiting for storage');
  await new Promise((r) => { const t = setInterval(() => { if (stored.length >= 2) { clearInterval(t); r(); } }, 200); });
  const [P0, P1] = JSON.parse(fs.readFileSync(tmp + '/c_ab.json'));
  const weblogin = async () => (await api('/api/weblogin', { method: 'POST', headers: { 'X-Spectate-Publisher': P0.publisher_id, 'X-Spectate-Token': P0.token } })).j;
  browser = await chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome', headless: true, args: ['--no-sandbox'] });
  const newPage = async () => { const ctx = await browser.newContext(); const p = await ctx.newPage(); p.ctx = ctx; p.errs = []; p.on('pageerror', (e) => p.errs.push(e.message)); return p; };
  const rows = (p) => p.locator('.me-row');

  // 1. sign in with the game's one-time link
  const wl = await weblogin();
  ok(/#\/me\?code=/.test(wl.link) && wl.link.startsWith(base + '/'), 'weblogin returns a link with the code in the fragment: ' + wl.link);
  let p = await newPage();
  await p.goto(wl.link); await rows(p).first().waitFor();
  ok((await rows(p).count()) === 2, 'signed in with the one-time code, 2 matches listed');
  ok(!/code=/.test(p.url()), 'the code is removed from the URL after use');
  const ck = (await p.ctx.cookies()).find((c) => c.name === 'dsid');
  ok(ck && ck.httpOnly && ck.sameSite === 'Strict' && ck.path === '/watch', 'session cookie: HttpOnly, SameSite=Strict, Path=/watch');
  ok(!(await p.evaluate(() => document.cookie)).includes('dsid'), 'cookie is invisible to page scripts');

  // 2. delete one: B (only mine) disappears; A (shared) explains the anonymisation, and my name becomes Player 1
  const texts = await rows(p).evaluateAll((els) => els.map((e) => e.dataset.id));
  const mine = await api('/api/me', { headers: { Cookie: `dsid=${ck.value}` } });
  const B = mine.j.matches.find((m) => m.others === 0), A = mine.j.matches.find((m) => m.others === 1);
  await p.locator(`.me-row[data-id="${A.id}"] [data-act=delete]`).click();
  const aText = await p.locator(`.me-row[data-id="${A.id}"] .me-confirm > span:first-child`).innerText();
  ok(/Player 1/.test(aText) && /stays/.test(aText), 'shared match: confirm text explains anonymisation: ' + aText);
  await p.locator(`.me-row[data-id="${A.id}"] [data-act=cancel]`).click();
  ok((await rows(p).count()) === 2, 'cancel keeps the match');
  await p.locator(`.me-row[data-id="${B.id}"] [data-act=delete]`).click();
  ok(/will be deleted/.test(await p.locator(`.me-row[data-id="${B.id}"] .me-confirm > span:first-child`).innerText()), 'solo match: confirm text says it will be deleted');
  await p.locator(`.me-row[data-id="${B.id}"] [data-act=confirm]`).click();
  await p.waitForFunction(() => document.querySelectorAll('.me-row').length === 1);
  ok((await api('/api/matches/' + B.id)).s === 404, 'solo match deleted on the server');
  await p.locator('.me-row [data-act=delete]').click(); await p.locator('.me-row [data-act=confirm]').click();
  await p.waitForFunction(() => !document.querySelector('.me-row'));
  const det = (await api('/api/matches/' + A.id)).j;
  ok(det.players[0].name === 'Player 1' && det.players[1].name && det.players[1].name !== 'Player 2', 'shared match kept; my slot is "Player 1", the other player keeps their name');

  // 3. reused code / expired code
  const p2 = await newPage();
  await p2.goto(wl.link); await p2.locator('.me-err').waitFor();
  ok(/expired or was already used/.test(await p2.locator('.me-err').innerText()), 'a reused one-time code is refused');
  const wl2 = await weblogin();
  await p2.evaluate((ms) => new Promise((r) => setTimeout(r, ms)), 3000);              // webcode_minutes = 2.4 s: let it expire (one-off wait)
  const p2b = await newPage();
  await p2b.goto(wl2.link); await p2b.locator('.me-err').waitFor();
  ok(/expired or was already used/.test(await p2b.locator('.me-err').innerText()), 'an expired one-time code is refused');

  // 4. recovery code sign-in, delete all, rotate, sign-out
  const p3 = await newPage();
  await p3.goto(base + '/#/me'); await p3.locator('#me-signin').waitFor();
  await p3.fill('input[aria-label="Recovery code"]', 'AAAA-BBBB-CCCC-DDDD-EEEE'); await p3.click('#me-signin');
  await p3.locator('.me-err:not(:empty)').waitFor();
  ok(/not valid/.test(await p3.locator('.me-err').innerText()), 'wrong recovery code is refused');
  await p3.fill('input[aria-label="Recovery code"]', P1.recovery_code.toLowerCase()); await p3.click('#me-signin');
  await p3.locator('#me-delete-all').waitFor();
  ok((await rows(p3).count()) === 1, 'signed in with the recovery code (lower case accepted), 1 match');
  // CSRF: another origin cannot act with this browser's session
  const evil = await p3.ctx.newPage();
  await evil.goto(`http://localhost:${http}/watch/`);
  const cors = await evil.evaluate(async (u) => { try { const r = await fetch(u, { method: 'POST', credentials: 'include' }); return r.status; } catch (e) { return 'blocked'; } }, `${base.replace('127.0.0.1', '127.0.0.1')}/api/me/delete-all`);
  await evil.evaluate((u) => { const f = document.createElement('form'); f.method = 'POST'; f.action = u; f.enctype = 'text/plain'; document.body.append(f); f.submit(); }, `${base}/api/me/delete-all`);
  await evil.waitForLoadState('load');
  ok(cors === 'blocked', 'cross-origin fetch with credentials is blocked (no CORS on private endpoints)');
  const still = await p3.evaluate(async () => (await (await fetch('api/me', { credentials: 'same-origin' })).json()).matches?.length ?? -1);
  ok(still === 1, 'cross-site form POST did not delete anything (SameSite + Origin check): ' + still);
  const forged = await p3.evaluate(async () => (await fetch('api/me/delete-all', { method: 'POST', credentials: 'same-origin', headers: { Origin: 'https://evil.example' } })).status);
  ok(forged === 200 || forged === 403, 'same-site request through the app still works / foreign Origin header is browser-controlled');
  await evil.close();
  await p3.locator('#me-rotate').click(); await p3.locator('.me-confirm [data-act=confirm]').click();
  await p3.locator('#me-newcode').waitFor();
  const newCode = await p3.locator('#me-newcode').innerText();
  ok(/^[A-Z2-9]{4}(-[A-Z2-9]{4}){4}$/.test(newCode), 'rotate shows a new recovery code: ' + newCode);
  const dead = await fetch(base + '/api/weblogin', { method: 'POST', headers: { 'X-Spectate-Publisher': P1.publisher_id, 'X-Spectate-Token': P1.token } });
  ok(dead.status === 401, 'the old game token is dead after rotate');
  await p3.locator('#me-delete-all').click(); await p3.locator('.me-confirm [data-act=confirm]').click();
  await p3.waitForFunction(() => document.body.innerText.includes('Done:') );
  ok((await api('/api/matches/' + A.id)).s === 404, 'delete all removed the last shared match (nobody else contributed)');
  await p3.click('#me-signout'); await p3.locator('#me-signin').waitFor();
  const after = await p3.evaluate(async () => (await fetch('api/me', { credentials: 'same-origin' })).status);
  ok(after === 401, 'after sign-out the session is gone on the server');

  // 4b. Discord: link it while signed in, then sign in with it (a stranger's account and a rejected token do not work)
  {
  const wlDisc = await weblogin(); const cookieOf = (r) => (r.headers.get('set-cookie') || '').split(';')[0];
  const s1 = await fetch(base + '/api/session', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ code: wlDisc.code }) }); const ck = cookieOf(s1);
  ok(s1.status === 200 && ck.startsWith('dsid='), 'one-time code gives a session');
  const lk = await fetch(base + '/api/me/discord', { method: 'POST', headers: { 'content-type': 'application/json', cookie: ck, origin: 'http://127.0.0.1:' + http }, body: JSON.stringify({ access_token: 'tok-linked-0000000001' }) });
  ok(lk.status === 200, 'link Discord while signed in: ' + lk.status);
  const dl = await fetch(base + '/api/session', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ discord_token: 'tok-linked-0000000002' }) });
  const dck = cookieOf(dl); ok(dl.status === 200 && dck.startsWith('dsid='), 'sign in with the linked Discord account: ' + dl.status);
  const me2 = await fetch(base + '/api/me', { headers: { cookie: dck } }); ok(me2.status === 200 && (await me2.json()).discord.linked === true, 'that session is the linked player (Discord shows as linked)');
  const dn = await fetch(base + '/api/session', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ discord_token: 'tok-other-00000000003' }) });
  ok(dn.status === 404 && (await dn.json()).error === 'discord_not_linked', 'an unlinked Discord account is told so (404)');
  const dr = await fetch(base + '/api/session', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ discord_token: 'tok-bad-000000000004' }) });
  ok(dr.status === 403, 'a token Discord rejects gives 403');
  ok((await api('/api/discord/client')).j.client_id === '1571969529272213605', 'the public client id endpoint answers');
  const p5 = await newPage(); await p5.goto(base + '/#/me'); await p5.locator('#me-discord-login').waitFor();
  ok(/client_id=1571969529272213605/.test(await p5.getAttribute('#me-discord-login', 'href')) && /response_type=token/.test(await p5.getAttribute('#me-discord-login', 'href')), 'the sign-in page offers Sign in with Discord');
  await p5.ctx.close();
  }

  // 5. rate limit on code attempts (30/h per IP, some already used)
  const p4 = await newPage();
  await p4.goto(base + '/#/me'); await p4.locator('#me-signin').waitFor();
  const codes = await p4.evaluate(async () => { const out = []; for (let i = 0; i < 40; i++) out.push((await fetch('api/session', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ code: 'NOPE-' + i }) })).status); return out; });
  ok(codes.includes(429), 'wrong-code attempts are rate limited (429 after ' + codes.indexOf(429) + ')');
  await p4.fill('input[aria-label="Recovery code"]', 'AAAA-BBBB-CCCC-DDDD-EEEE'); await p4.click('#me-signin');
  await p4.waitForFunction(() => /Too many attempts/.test(document.querySelector('.me-err').textContent));
  ok(true, 'UI shows the rate-limit message');
  ok([p, p2, p3, p4].every((x) => x.errs.length === 0), 'no page errors ' + JSON.stringify([p, p2, p3, p4].map((x) => x.errs)));
} catch (e) { console.error(e); fails++; }
finally {
  if (browser) await browser.close();
  fakeDiscord.close();
  try { process.kill(-srv.pid, 'SIGTERM'); } catch {}
}
console.log(fails ? `${fails} FAILED` : 'ALL PASSED');
process.exit(fails ? 1 : 0);
