// Debug: small replays built in this browser, played by the normal viewer: a character's EX Burst (its scripts in order), one move, one projectile.
import { fromWireMatch, blankState } from '../protocol.js';
import { header, makeInfo } from '../../mock/sim.js';

const FPS = 30, HIT_OPS = [0x0200, 0x0743], HIT_KEY = 0x0108;
/** the burst scripts of a bank: [{ script, len (ticks), hits: [tick] }] in id order, the exit last; without a bank a plain example */
export function burstScripts(bank, lenOf, charId) {
  const L = listScripts(bank, lenOf); if (charId !== 32) return L;
  const cut = L.filter((s) => s.script !== 8501), first = (s) => s.script <= 8101 || s.script === 8502;   // Feral Chaos: Regnum Dei, normal fighting on his own field, Nexus Ultimus (8501 is 8502 for a human victim)
  return [...cut.filter(first), { script: 0, len: 480, hits: [], field: true }, ...cut.filter((s) => !first(s))];
}
function listScripts(bank, lenOf) {
  if (!bank) return [[8000, 160], [8101, 150], [8102, 260], [8500, 260], [8600, 60]].map(([script, len]) => ({ script, len, hits: script === 8600 || script === 8101 ? [] : script === 8102 ? [60, 90, 120, 150, 180, 210] : [40] }));
  return [...bank.map].filter(([s, mi]) => s >= 8000 && s <= 8799 && lenOf(mi) > 0).sort((a, b) => (a[0] === 8600) - (b[0] === 8600) || a[0] - b[0]).map(([script, mi]) => ({ script, len: Math.min(900, Math.max(20, lenOf(mi))), hits: hitsOf(bank, script, mi) }));
}
function hitsOf(bank, script, mi) {
  const tl = bank.timelines.get(mi), ph = bank.phases.get(script), ok = (e) => { const p = (e.x || 0) & 0xFF; return !p || ph == null || p === ph; }; if (!tl) return [];
  return [...new Set([...tl.ranged.filter((e) => HIT_OPS.includes(e.op) && ok(e)).map((e) => e.start), ...tl.keyed.filter((e) => e.op === HIT_KEY && ok(e)).map((e) => e.frame)])].sort((a, b) => a - b);
}
function base(charId, foe, dist) {
  const info = makeInfo({ mode: 'duel', seed: 3, id: 'debug-burst', stage: 1 }); [charId, foe].forEach((c, i) => Object.assign(info.fighters[i], { char: c, costume: 1, human: false }));
  const match = fromWireMatch({ ...header(info), duration: 0 }), frames = [];
  const push = (a, b, ev = [], ents = []) => { const f = frames.length, t = f / FPS, st = (i, o) => ({ ...blankState(match.fighters[i]), out: false, z: i ? dist : 0, yaw: i ? Math.PI : 0, target: 1 - i, ...o });
    frames.push({ f, t, timer: 0, fighters: [st(0, a), st(1, b)], ev: ev.map((e) => ({ src: 0, dst: 1, ...e, f, t })), ents }); };
  const idle = (n) => { for (let i = 0; i < n; i++) push({}, {}); };
  return { match, frames, push, idle, done: (marks = []) => { match.duration = frames[frames.length - 1].t; return { match, frames, marks }; } };
}
/** the EX Burst of charId on foe: { match, frames, marks: [{ script, t, len (s) }] } */
export function burstReplay(charId, foe, scripts) {
  const B = base(charId, foe, 3), marks = []; let hp = B.match.fighters[1].hpMax, brv = 0, first = true, ended = false; B.idle(20);
  const last = scripts.filter((s) => s.script < 8600).length - 1;
  scripts.forEach((s, k) => {
    if (s.field) { marks.push({ script: 0, t: B.frames.length / FPS, len: s.len / 60 }); for (let i = 0; i < s.len / 2; i++) { const w = i / 40; B.push({ x: Math.sin(w) * 6, z: Math.cos(w) * 6, yaw: w + Math.PI, exMode: true }, { hp, x: -Math.sin(w) * 6, z: -Math.cos(w) * 6, yaw: w }, i ? [] : [{ k: 'exBurstEnd', done: true }]); } first = true; brv = 0; return; }
    const back = s.script === 8600, n = Math.ceil(s.len / 2); marks.push({ script: s.script, t: B.frames.length / FPS, len: n / FPS });
    for (let i = 0; i < n; i++) {
      const ev = []; if (first) { ev.push({ k: 'exBurst' }); first = false; } if (back && !ended) { ev.push({ k: 'exBurstEnd', done: true }); ended = true; }
      for (const h of s.hits) if (h >> 1 === i) { brv += 120; ev.push({ k: 'hit', kind: 'brv', amount: 120 }); }
      if (k === last && i === n - 4) { hp -= brv; ev.push({ k: 'hit', kind: 'hp', amount: brv }); }
      const hurt = s.hits.filter((h) => h >> 1 <= i).pop();
      B.push(back ? { script: 8600, mt: i, exMode: true } : { script: s.script, mt: i, z: 0, y: s.script === 8000 ? 0 : 1, exMode: true, exBurst: true, brv }, back ? { hp } : { script: 700, mt: hurt == null ? 26 : Math.min(26, i - (hurt >> 1)), z: s.script === 8000 ? 1.7 : 0, air: true, hp }, ev);
    }
  });
  if (!ended) B.push({}, { hp }, [{ k: 'exBurstEnd', done: true }]); for (let i = 0; i < 45; i++) B.push({}, { hp }); return B.done(marks);
}
/** one script (len = ticks), three times */
export function moveReplay(charId, foe, script, len) {
  const B = base(charId, foe, 5), n = Math.max(10, Math.ceil(Math.min(600, len) / 2)), marks = []; for (let r = 0; r < 3; r++) { B.idle(15); marks.push({ script, t: B.frames.length / FPS, len: n / FPS }); for (let i = 0; i < n; i++) B.push({ script, mt: i }, {}); } B.idle(30); return B.done(marks);
}
/** one projectile record, thrown straight at the foe every 2 s (its real path comes from the game, not from the record) */
export function shotReplay(charId, foe, type) {
  const D = 14, B = base(charId, foe, D), marks = []; B.idle(20);
  for (let r = 0; r < 4; r++) { marks.push({ script: type, t: B.frames.length / FPS, len: 1.5 }); for (let i = 0; i < 60; i++) B.push({}, {}, [], i < 45 ? [{ id: 256 + r, slot: 1, owner: 0, kind: 1, type, x: 0, y: 1.2, z: 1 + (D - 1) * i / 45, yaw: 0, pitch: 0, state: 1, life: 45 - i, scale: 32 }] : []); }
  return B.done(marks);
}
