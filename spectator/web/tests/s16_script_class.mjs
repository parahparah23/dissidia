// Attack-script classification (refs #179): one shared classifier (protocol.js attackKind / isAttackScript /
// scriptClass). Real streams: 10000-19999 attack (10070-10099 HP), 100-399 movement. Mock / demo streams (motion -1):
// 100-299 BRV, 300-399 HP.
// Fixture tests/fixtures/real_script_stream.json = anonymised script / motion changes + hit events of a real stored 2v2 match (first 120 s).   node tests/s16_script_class.mjs
import fs from 'node:fs';
import { attackKind, isAttackScript, isHpScript, scriptClass, isRealStream } from '../src/protocol.js';
import { MoveFxPlayer } from '../src/fx/movefx.js';
let bad = 0; const ok = (c, m) => { console.log(c ? 'ok  ' : 'FAIL', m); if (!c) bad++; };
// ---- table
ok([100, 101, 102, 103, 150, 200, 220, 250, 299, 300, 399].every((s) => attackKind(s, true) === null && !isAttackScript(s, true)), 'real: 100-399 (jump / fall / landing / dash) are not attacks');
ok(attackKind(10000, true) === 'brv' && attackKind(10069, true) === 'brv' && attackKind(10070, true) === 'hp' && attackKind(10099, true) === 'hp' && attackKind(10100, true) === 'brv' && attackKind(19999, true) === 'brv' && attackKind(20000, true) === null, 'real: 10000-19999 attacks, 10070-10099 HP');
ok(attackKind(150, false) === 'brv' && attackKind(299, false) === 'brv' && attackKind(300, false) === 'hp' && attackKind(399, false) === 'hp' && attackKind(10080, false) === 'hp' && attackKind(500, false) === null, 'mock / demo streams keep 100-299 BRV, 300-399 HP');
ok(isHpScript(10075, true) && !isHpScript(10000, true) && !isHpScript(10120, true), 'isHpScript');
ok(scriptClass(220, true) === 'move' && scriptClass(220) === 'attack' && scriptClass(10010) === 'attack' && scriptClass(2) === 'run' && scriptClass(450) === 'guard' && scriptClass(700) === 'hit', 'scriptClass');
ok(isRealStream({ motion: 12 }) && !isRealStream({ motion: -1 }) && !isRealStream({ motion: 65535 }) && !isRealStream({}), 'isRealStream');
// ---- real stream
const fx = JSON.parse(fs.readFileSync(new URL('./fixtures/real_script_stream.json', import.meta.url), 'utf8'));
const n = fx.chars.length, match = { fighters: fx.chars.map((c, i) => ({ charId: c, slot: i, team: i % 2 })) };
const end = Math.max(...fx.changes.flat().map((c) => c[0])) + 60, idx = new Array(n).fill(0), t0 = new Array(n).fill(0);
const player = new MoveFxPlayer(match); let cur = null;
const posOf = (i) => (cur ? { x: cur.fighters[i].x, y: cur.fighters[i].y, z: cur.fighters[i].z } : null);
const starts = [], prev = new Array(n).fill(null); let moveFrames = 0, moveOut = 0;
for (let t = 0; t <= end; t += 2) {   // one sample per 30 Hz tick (fixture ticks are the 30 Hz index * 2 of the 60 Hz timeline)
  const fighters = fx.changes.map((ch, i) => {
    while (idx[i] + 1 < ch.length && ch[idx[i] + 1][0] <= t) { idx[i]++; t0[i] = ch[idx[i]][0]; }
    const c = ch[idx[i]]; if (idx[i] === 0 && !t0[i]) t0[i] = c[0];
    return { x: fx.pos[i][0], y: fx.pos[i][1], z: fx.pos[i][2], yaw: 0, script: c[1], motion: c[2], mt: (t - t0[i]) / 2, target: (i + 1) % n, out: false, ko: false };
  });
  cur = { t: t / 60, fighters, ents: [] };
  const out = player.frame(cur, posOf, 'full', null);
  fighters.forEach((f, i) => { const inst = player.st[i].inst; if (inst && inst !== prev[i]) starts.push({ t: t / 60, i, script: f.script }); prev[i] = inst; });
  if (fighters.every((f) => attackKind(f.script, true) === null)) { moveFrames++; if (out.length) { moveOut++; } }
}
const attackChanges = fx.changes.flatMap((ch, i) => ch.filter((c, k) => attackKind(c[1], true) && (k === 0 || ch[k - 1][1] !== c[1]))).length;
const moveChanges = fx.changes.flatMap((ch) => ch.filter((c, k) => c[1] >= 100 && c[1] < 400 && (k === 0 || ch[k - 1][1] !== c[1]))).length;
console.log('fixture: attack script starts', attackChanges, 'movement (100-399) starts', moveChanges, 'fx starts', starts.length);
ok(moveChanges > 50, 'the fixture really contains jumps / dashes (' + moveChanges + ')');
ok(starts.length > 20 && starts.every((s) => s.script >= 10000 && s.script < 20000), 'effects start only on 10000-19999 scripts (' + starts.length + ' starts, none on 100-399)');
ok(Math.abs(starts.length - attackChanges) <= Math.max(3, attackChanges * 0.05), 'one effect per attack script start (' + starts.length + ' vs ' + attackChanges + ')');
ok(moveFrames > 200 && moveOut === 0, 'no effect primitive in any frame where every fighter is jumping / dashing / idle (' + moveFrames + ' frames)');
// every real hit / HP move event (wire: brv_hit / hp_hit a = victim b = attacker, hp_move a = attacker) is preceded by an effect start of its attacker
const evs = fx.events.map(([t, k, a, b]) => ({ t: t / 60, src: k === 'hp_move' ? a : b })), covered = evs.filter((h) => starts.some((s) => s.i === h.src && s.t >= h.t - 4 && s.t <= h.t + 0.3)).length;
console.log('events', evs.length, 'covered by an effect start of the attacker', covered);
ok(covered / evs.length > 0.85, 'hit / HP events line up with effect starts (' + covered + '/' + evs.length + ')');
process.exit(bad ? 1 : 0);
