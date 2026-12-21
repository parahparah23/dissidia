// Doubled log rows / popups (refs #179): real stored matches (tests/fixtures/real_windows.json.gz, windows of the
// server's replay JSON around EX mode, EX burst, KO, BRV break and two-stage HP hits) must give no duplicate rows, also
// when the events come one frame late (what servers before this fix sent) and also when the stream is duplicated.
// total; BRV move names reach the rows; replays without names still read well.   node tests/s13_dedupe.mjs
import fs from 'fs'; import zlib from 'zlib';
import { parseReplay, fromWireEvent, toWireEvent } from '../src/protocol.js';
import { Session } from '../src/session.js';
import { LogModel, entryAmount } from '../src/ui/eventlog.js';
let fail = 0; const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
const wins = JSON.parse(zlib.gunzipSync(fs.readFileSync(new URL('./fixtures/real_windows.json.gz', import.meta.url))));
const REAL = ['exOn', 'exOff', 'exBurst', 'ko', 'brvBreak'];
const mk = (w, tf) => { const j = { format: 'dissidia-spectator-replay', version: 1, match: w.match, frames: tf ? tf(w.frames) : w.frames }; const r = parseReplay(j), s = new Session(r.match); s.load(r.frames); return { s, r }; };
const late = (frames) => frames.map((f, i) => ({ ...f, e: i ? frames[i - 1].e : undefined })).map((f) => (f.e ? f : { ...f, e: undefined }));   // old servers: a tick's events ride in the NEXT tick message
const twice = (frames) => frames.map((f) => (f.e ? { ...f, e: f.e.concat(f.e) } : f));                                                  // a resend: every event twice
/** rows of one kind closer than `gap` s with the same fighters */
const dupRows = (entries) => { const d = []; const gap = { exOn: 1, exOff: 1, exBurst: 1, ko: 3, break: 1, hp: 0.01 };
  for (let i = 0; i < entries.length; i++) for (let j = i + 1; j < entries.length; j++) { const a = entries[i], b = entries[j]; if (a.kind === b.kind && gap[a.kind] != null && a.src === b.src && a.dst === b.dst && b.t - a.t < gap[a.kind]) d.push(a.kind + '@' + a.t.toFixed(2)); } return d; };
for (const mode of ['stored as is', 'events one frame late (old servers)', 'every event sent twice']) {
  const tf = mode.startsWith('events') ? late : mode.startsWith('every') ? twice : null; const seenKinds = new Set(); let bad = [], derivedReal = 0, rows = 0;
  for (const w of wins) {
    const { s, r } = mk(w, tf); const m = new LogModel(r.match); m.sync(s.eventLog, s.duration);
    bad.push(...dupRows(m.entries).map((x) => w.source + ' ' + x)); rows += m.entries.length;
    for (const e of s.eventLog) { if (REAL.includes(e.k)) seenKinds.add(e.k); if (e.derived && REAL.includes(e.k)) { derivedReal++; } }
    // a derived twin must never sit next to a real event
    for (const e of s.eventLog) if (e.derived && REAL.includes(e.k)) { const twin = s.eventLog.find((x) => !x.derived && x.k === e.k && (x.src === e.src || x.k === 'ko') && x.dst === e.dst && Math.abs(x.t - e.t) < 1); if (twin) bad.push('derived twin of ' + e.k + ' at ' + e.t.toFixed(2)); }
  }
  ok(bad.length === 0, `real windows, ${mode}: no duplicate rows over ${wins.length} windows / ${rows} rows ${bad.slice(0, 3)}`);
  ok(['exOn', 'exOff', 'exBurst', 'ko', 'brvBreak'].every((k) => seenKinds.has(k)), `real windows, ${mode}: the windows hold EX mode on / off, EX burst, KO and a BRV break (${[...seenKinds]})`);
}
// the real two-stage HP hit (stored match 3, tick 936 / 944): 1291 then 322 = one row of 1613 (2 hits)
{
  const w = wins.find((x) => x.what === 'two-stage HP hit'); const { s, r } = mk(w); const hp = s.eventLog.filter((e) => e.k === 'hit' && e.kind === 'hp');
  const m = new LogModel(r.match); m.sync(s.eventLog, s.duration); const rows = m.entries.filter((e) => e.kind === 'hp');
  ok(hp.length === 2 && rows.length === 1 && rows[0].parts.length === 2 && entryAmount(rows[0], 1e9).amount === hp[0].amount + hp[1].amount, `stored two-stage HP hit: ${hp.map((e) => e.amount)} -> one row, total ${rows[0] && entryAmount(rows[0], 1e9).amount}`);
  ok(hp[1].amount * 4 === hp[0].amount || Math.abs(hp[1].amount * 4 - hp[0].amount) < 8, `the second stage is 25 % of the first (${hp[1].amount} / ${hp[0].amount})`);
}
// ---- synthetic: multi-hit total, different attacker on a later stage, duplicated HP_HIT, BRV names, old replay without names
{
  const match = { fighters: [{ charId: 1, team: 0, human: true, player: 'Ann' }, { charId: 2, team: 1, human: false }, { charId: 3, team: 1, human: false }] };
  const run = (ev) => { const m = new LogModel(match); m.sync(ev.map((e) => ({ ...e })), 99); return m; };
  let m = run([{ k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 1000, t: 5 }, { k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 1000, t: 5.2 }, { k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 345, t: 5.4 }]);
  ok(m.entries.length === 1 && entryAmount(m.entries[0], 99).n === 3 && entryAmount(m.entries[0], 99).amount === 2345, 'three HP hits 0.2 s apart = one row, total 2,345, 3 hits');
  ok(entryAmount(m.entries[0], 5.1).amount === 1000 && entryAmount(m.entries[0], 5.3).amount === 2000, 'the row total grows as the clock reaches each hit');
  m = run([{ k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 265, t: 5 }, { k: 'hit', kind: 'hp', src: 2, dst: 1, amount: 66, t: 5.07 }]);
  ok(m.entries.length === 1 && m.entries[0].parts.length === 2, 'a later stage credited to another fighter is still the same HP attack (same victim)');
  m = run([{ k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 700, t: 5 }, { k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 700, t: 9 }]);
  ok(m.entries.length === 2, 'two HP attacks 4 s apart stay two rows');
  m = run([{ k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 700, t: 5 }, { k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 700, t: 5 }]);
  ok(m.entries.length === 1 && entryAmount(m.entries[0], 99).amount === 700, 'the identical HP_HIT twice (a resend) counts once');
  for (const k of ['exOn', 'exOff', 'ko']) { m = run([{ k, src: 0, dst: 1, t: 4 }, { k, src: 0, dst: 1, t: 4.03 }]); ok(m.entries.length === 1, k + ' twice within a frame is one row'); }
  m = run([{ k: 'exOn', src: 0, t: 4 }, { k: 'exOn', src: 1, t: 4.03 }]); ok(m.entries.length === 2, 'EX mode of two different fighters stays two rows');
  // BRV names
  m = run([{ k: 'brvMove', src: 0, name: 'Beat Fang', ability: 0xF05, type: 0, t: 1 }, { k: 'hit', kind: 'brv', src: 0, dst: 1, amount: 100, t: 1.3 }, { k: 'hit', kind: 'brv', src: 0, dst: 1, amount: 120, t: 1.6 }, { k: 'brvMove', src: 0, name: 'Rough Divide', ability: 0xF00, type: 0, t: 6 }, { k: 'hit', kind: 'brv', src: 0, dst: 2, amount: 90, t: 6.4 }]);
  ok(m.entries.length === 2 && m.entries[0].move === 'Beat Fang' && m.entries[0].parts.length === 2 && m.entries[1].move === 'Rough Divide', 'BRV rows carry the attack-start name (a flurry is one row)');
  m = run([{ k: 'brvMove', src: 0, name: 'Beat Fang', ability: 0xF05, type: 0, t: 1 }, { k: 'hit', kind: 'brv', src: 0, dst: 1, amount: 100, t: 9 }]);
  ok(m.entries[0].move === '', 'a BRV hit long after the attack start (> 3 s) gets no stale name');
  m = run([{ k: 'brvMove', src: 0, name: 'Blasting Zone', ability: 0xF0A, type: 1, t: 1 }, { k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 900, t: 2 }, { k: 'hit', kind: 'brv', src: 0, dst: 1, amount: 50, t: 2.5 }]);
  ok(m.entries[0].move === 'Blasting Zone' && m.entries[1].move === '', 'an HP attack start names the HP hit (no banner needed) and never a BRV hit');
  m = run([{ k: 'hpMove', src: 0, name: 'Gungnir', t: 1 }, { k: 'brvMove', src: 0, name: 'Blasting Zone', type: 1, t: 1 }, { k: 'hit', kind: 'hp', src: 0, dst: 1, amount: 900, t: 2 }]);
  ok(m.entries[0].move === 'Gungnir', 'the HP banner title wins over the attack-start name');
  m = run([{ k: 'hit', kind: 'brv', src: 0, dst: 1, amount: 100, t: 1 }]); ok(m.entries.length === 1 && m.entries[0].move === '', 'old replay without names: rows as before');
  // wire round trip of the new event
  const w = toWireEvent({ k: 'brvMove', src: 1, name: 'Jecht Rush', ability: 0x1400, type: 0, f: 100 }), e = fromWireEvent({ ...w, k: 'brv_move' });
  ok(e && e.k === 'brvMove' && e.name === 'Jecht Rush' && e.ability === 0x1400 && e.src === 1 && e.type === 0, 'brv_move wire event round-trips');
  ok(fromWireEvent({ t: 1, k: 'brv_move', a: 0, b: 255, v: 5 }) === null, 'a brv_move without a name is ignored (old clients never send one)');
}
console.log(fail ? 'FAILED ' + fail : 'ALL OK'); process.exit(fail ? 1 : 0);
