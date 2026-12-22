// Debug: small replays built in this browser, played by the normal viewer: a character's EX Burst (its scripts in order), one move, one projectile.
import { fromWireMatch, blankState } from '../protocol.js';
import { RING } from '../fx/burstfx.js';
import { header, makeInfo } from '../../mock/sim.js';

const FPS = 30, HIT_OPS = [0x0200, 0x0743], HIT_KEY = 0x0108, FORM = 0x011E;
// the button presses pick the scripts (ex-assist.md 3.4): what a perfect player gets, where it is not simply "all but the weaker finishers 8501.."
const BEST = {
  5: { ninja: [8000, 8101, 8103, 8500, 8600], sage: [8001, 8102, 8104, 8501, 8600] },
  24: [8000, 8101, 8102, 8103, 8104, 8501, 8500, 8600], 25: [8000, 8101, 8102, 8103, 8104, 8105, 8106, 8107, 8108, 8109, 8110, 8111, 8501, 8500, 8600],
  26: [8000, 8101, 8102, 8103, 8104, 8105, 8106, 8502, 8501, 8500, 8600], 27: [8000, 8101, 8102, 8103, 8104, 8501, 8500, 8600], 29: [8000, 8101, 8102, 8103, 8102, 8104, 8102, 8105, 8102, 8106, 8102, 8107, 8109, 8110, 8111, 8500, 8600],
};
const best = (s) => s <= 8500 && s !== 8001 || s === 8600;
/** ways through a character's burst: [[key, label]], the first is the default */
export const VERSIONS = (charId) => [...(charId === 5 ? [['ninja', 'Ninja'], ['sage', 'Sage']] : [['best', 'Perfect play']]), ['all', 'Every script']];
// ticks the game stays in a script while it waits for the presses, or for what it threw
const HOLD = { 2: { 8101: 180 }, 5: { 8103: 180, 8104: 128 }, 6: { 8101: 140 }, 7: { 8101: 140 }, 8: { 8101: 140 }, 13: { 8101: 160 }, 14: { 8101: 160 } };
/** Squall's and Ultimecia's trigger presses, ticks of script 8102 */
const PRESSES = { 15: [40, 75, 110, 145, 180], 16: [40, 75, 110, 145, 180] };
/** the burst scripts of a bank: [{ script, len (ticks), hits: [tick] }] in id order, the exit last; without a bank a plain example */
export function burstScripts(bank, lenOf, charId, version = VERSIONS(charId)[0][0]) {
  let L = listScripts(bank, lenOf, charId); if (charId !== 32) { const w = version === 'all' ? null : BEST[charId] && (BEST[charId][version] || BEST[charId]); return !bank || version === 'all' ? L : w ? w.map((s) => L.find((x) => x.script === s)).filter(Boolean) : L.filter((s) => best(s.script)); }
  const cut = L.filter((s) => s.script !== 8501), first = (s) => s.script <= 8101 || s.script === 8502;   // Feral Chaos: Regnum Dei, normal fighting on his own field, Nexus Ultimus (8501 is 8502 for a human victim)
  return [...cut.filter(first), { script: 0, len: 480, hits: [], field: true }, ...cut.filter((s) => !first(s))];
}
function listScripts(bank, lenOf, charId) {
  if (!bank) return [[8000, 160], [8101, 150], [8102, 260], [8500, 260], [8600, 60]].map(([script, len]) => ({ script, len, hits: script === 8600 || script === 8101 ? [] : script === 8102 ? [60, 90, 120, 150, 180, 210] : [40] }));
  return [...bank.map].filter(([s, mi]) => s >= 8000 && s <= 8799 && lenOf(mi) > 0).sort((a, b) => (a[0] === 8600) - (b[0] === 8600) || a[0] - b[0]).map(([script, mi]) => ({ script, len: Math.min(900, Math.max(20, lenOf(mi), lastOf(bank, script, mi) + 10, (HOLD[charId] || {})[script] || 0)), hits: [...hitsOf(bank, script, mi), ...(script === 8102 && PRESSES[charId] || [])].sort((a, b) => a - b), forms: eventsOf(bank, script, mi).filter((e) => e.op === FORM).map((e) => [e.frame, e.args[0]]) }));
}
/** the keyed and ranged events of a script (those of its own phase) */
function eventsOf(bank, script, mi) { const tl = bank.timelines.get(mi), ph = bank.phases.get(script), ok = (e) => { const p = (e.x ?? e.pad ?? 0) & 0xFF; return !p || ph == null || p === ph; }; return tl ? [...tl.keyed, ...tl.ranged].filter(ok) : []; }
const lastOf = (bank, script, mi) => Math.max(0, ...eventsOf(bank, script, mi).filter((e) => HIT_OPS.includes(e.op) || e.op === HIT_KEY || e.op === FORM).map((e) => e.frame ?? e.start));
function hitsOf(bank, script, mi) {
  return [...new Set(eventsOf(bank, script, mi).filter((e) => HIT_OPS.includes(e.op) || e.op === HIT_KEY).map((e) => e.frame ?? e.start))].sort((a, b) => a - b);
}
function base(charId, foe, dist) {
  const info = makeInfo({ mode: 'duel', seed: 3, id: 'debug-burst', stage: 1 }); [charId, foe].forEach((c, i) => Object.assign(info.fighters[i], { char: c, costume: 1, human: false }));
  const match = fromWireMatch({ ...header(info), duration: 0 }), frames = [];
  const push = (a, b, ev = [], ents = []) => { const f = frames.length, t = f / FPS, st = (i, o) => ({ ...blankState(match.fighters[i]), out: false, z: i ? dist : 0, yaw: i ? Math.PI : 0, target: 1 - i, ...o });
    frames.push({ f, t, timer: 0, fighters: [st(0, a), st(1, b)], ev: ev.map((e) => ({ src: 0, dst: 1, ...e, f, t })), ents }); };
  const idle = (n) => { for (let i = 0; i < n; i++) push({}, {}); };
  return { match, frames, push, idle, done: (marks = []) => { match.duration = frames[frames.length - 1].t; return { match, frames, marks }; } };
}
/** where the prompt code puts Prishe and her victim: `n` = presses so far, `f` = 0..1 through the jump to the next point */
function prishePlace(script, n, f) {
  if (script < 8101 || script > 8500) return null; const on = script <= 8108, a = RING[Math.min(5, n)], b = RING[Math.min(5, n + 1)], w = script === 8102 ? f : 0, x = on ? a[0] + (b[0] - a[0]) * w : 0, z = on ? a[2] + (b[2] - a[2]) * w : 0;
  return { own: { x, y: 0, z, yaw: script === 8102 ? Math.atan2(b[0] - a[0], b[2] - a[2]) : on ? Math.atan2(-x, -z) : 0 }, foe: { x: 0, y: -1, z: 0 } };
}
/** the EX Burst of charId on foe: { match, frames, marks: [{ script, t, len (s) }] } */
export function burstReplay(charId, foe, scripts) {
  const B = base(charId, foe, 3), marks = []; let hp = B.match.fighters[1].hpMax, brv = 0, first = true, ended = false, form = false, presses = 0; B.idle(20);
  const last = scripts.filter((s) => s.script < 8600).length - 1;
  scripts.forEach((s, k) => {
    if (s.field) { marks.push({ script: 0, t: B.frames.length / FPS, len: s.len / 60 }); for (let i = 0; i < s.len / 2; i++) { const w = i / 40; B.push({ x: Math.sin(w) * 6, z: Math.cos(w) * 6, yaw: w + Math.PI, exMode: true }, { hp, x: -Math.sin(w) * 6, z: -Math.cos(w) * 6, yaw: w }, i ? [] : [{ k: 'exBurstEnd', done: true }]); } first = true; brv = 0; return; }
    if (s.script >= 8103 && s.script <= 8107) presses++; const back = s.script === 8600, n = Math.ceil(s.len / 2); marks.push({ script: s.script, t: B.frames.length / FPS, len: n / FPS });
    for (let i = 0; i < n; i++) {
      for (const [at, v] of s.forms || []) if (at >> 1 === i) form = !!v; const ev = []; if (first) { ev.push({ k: 'exBurst' }); first = false; } if (back && !ended) { ev.push({ k: 'exBurstEnd', done: true }); ended = true; }
      for (const h of s.hits) if (h >> 1 === i) { brv += 120; ev.push({ k: 'hit', kind: 'brv', amount: 120 }); }
      if (k === last && i === n - 4) { hp -= brv; ev.push({ k: 'hit', kind: 'hp', amount: brv }); }
      const hurt = s.hits.filter((h) => h >> 1 <= i).pop();
      const at = charId === 29 && prishePlace(s.script, presses, i / Math.max(1, n - 1));
      B.push(back ? { script: 8600, mt: i, exMode: true, form } : { script: s.script, mt: i, z: 0, y: s.script === 8000 ? 0 : 1, exMode: true, exBurst: true, brv, form, ...(at && at.own) }, back ? { hp } : { script: 700, mt: hurt == null ? 26 : Math.min(26, i - (hurt >> 1)), z: s.script === 8000 ? 1.7 : 0, air: true, hp, ...(at && at.foe) }, ev);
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
