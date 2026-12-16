// The ONLY module that knows the wire format. Everything else uses the normalised model below.
//
// Wire: psprecomp/docs/SPECTATOR_PROTOCOL.md (v1, branch spectator-client). The game talks UDP to the server; browsers get the server's
// re-serving, for which the spec suggests (section 9) one JSON object per tick:
//   {"m":"<match id>","t":<tick>,"f":[{"i":fid,"x":m,"y":m,"z":m,"yaw":rad,"s":script,"mo":motion|65535,"mt":timeline ticks (60/s),"hp","brv",
//     "ex":0..200,"as":0..200|255,"fl":flags u16,"tg":fid|255}],"e":[{"q":seq,"t":tick,"k":"brv_break","a":fid,"b":fid,"v":n}]}
// Everything beyond that (REST history, lobby, the match header JSON, the replay file) is not specified yet: the server agent's branch
// (spectator-server) defines it. The shapes below are my best reading of the spec; the REST/WS paths live in API and every `fromWire*`
// accepts both the spec's field names (stage_id, char_id, hp_max ...) and short aliases, so adapting to the real server is a change in
// this file only. The mock server (mock/server.mjs) speaks exactly what is described here.
//
// Normalised model (units: metres, seconds; y up; yaw 0 = +z, +x = +pi/2)
//   Match   { id, mode, stage, startedAt, endedAt?, live, viewers, rules, fighters:[Fighter], teams:[{id,name,color}], result?, limit (s, 0 none) }
//   Fighter { slot (= fid), name, player, team, charId, costume, role, hpMax, brvMax, human }
//   Frame   { f (tick), t (s = tick / 30), timer (s: time left, or elapsed when there is no limit), fighters:[FState], ev:[Event] }
//   FState  { x, y, z, yaw, script, motion (or -1), mt (animation frames = timeline ticks / 2), hp, brv, assist (0..1 | -1 none), ex (0..1),
//             air, down, broken, exMode, exBurst, summon, assistOn, out (tagged out), ko, guard, frozen, target }
//   Event   { k, f, t, src?, dst?, amount?, ... }   k: hit brvBreak ko exOn exOff exBurst summon assist tagIn wallRush chase exCore end

import { audioFromWire, audioToWire } from './audio/events.js';
export const TICK_HZ = 30;
export const MT_TO_ANIM = 0.5;           // mtime is in 60 Hz timeline ticks, animations run at 30 frames/s (2 ticks per frame)

export const CHARS = {
  1: ['Warrior of Light', 'one100'], 2: ['Garland', 'one200'], 3: ['Firion', 'two100'], 4: ['The Emperor', 'two200'],
  5: ['Onion Knight', 'thr100'], 6: ['Cloud of Darkness', 'thr200'], 7: ['Cecil', 'for100'], 8: ['Golbez', 'for200'],
  9: ['Bartz', 'fiv100'], 10: ['Exdeath', 'fiv200'], 11: ['Terra', 'six100'], 12: ['Kefka', 'six200'],
  13: ['Cloud', 'sev100'], 14: ['Sephiroth', 'sev200'], 15: ['Squall', 'eht100'], 16: ['Ultimecia', 'eht200'],
  17: ['Zidane', 'nin100'], 18: ['Kuja', 'nin200'], 19: ['Tidus', 'ten100'], 20: ['Jecht', 'ten200'],
  21: ['Shantotto', 'gst100'], 22: ['Gabranth', 'gst200'], 24: ['Kain', 'for110'], 25: ['Gilgamesh', 'fiv210'],
  26: ['Tifa', 'sev110'], 27: ['Laguna', 'eht110'], 28: ['Yuna', 'ten110'], 29: ['Prishe', 'gst110'], 30: ['Vaan', 'gst120'],
  31: ['Lightning', 'gst130'], 32: ['Feral Chaos', 'org210'], 33: ['Aerith', 'sev120'],
};
// mod characters (ids past the table): the name the game sent with a match seen on this page (fromWireMatch)
const modNames = new Map();
export const charName = (id) => (CHARS[id] ? CHARS[id][0] : modNames.get(id) || (id > 33 ? 'Modded fighter' : id ? 'Fighter ' + id : 'Unknown fighter'));   // 0: the game had not named it yet
export const charCode = (id) => (CHARS[id] ? CHARS[id][1] : null);
export const charInitial = (id) => charName(id).replace(/^(The|Warrior of) /, '').slice(0, 2);

import { STAGES, stageName } from './stages.js';
export { STAGES, stageName };

export const MODES = {
  duel: { name: '1 vs 1', short: '1v1' },
  group: { name: 'Group Battle', short: 'Group' },
  tag2: { name: 'Tag 2 vs 2', short: 'Tag 2v2' },
  tag3: { name: 'Tag 3 vs 3', short: 'Tag 3v3' },
  ffa: { name: 'Free for All', short: 'FFA' },
  party: { name: 'Party Battle', short: 'Party' },
  pve: { name: 'Tag vs CPU', short: 'PvE' },
  assist: { name: 'Assist Battle', short: 'Assist' },
  other: { name: 'Battle', short: 'Battle' },
};
const MODE_CODES = ['other', 'duel', 'group', 'tag2', 'tag3', 'ffa', 'pve', 'assist', 'party', 'other'];   // spec 3.2 mode table (0 unknown)
export const modeName = (m) => (MODES[m] ? MODES[m].name : String(m));

// Team colours follow the team model (index = team id). Chosen to stay legible on navy and for most colour vision types.
export const TEAM_COLORS = ['#4aa8ff', '#ff5f6d', '#5fe0a0', '#ffd04a', '#c58bff', '#ff9a4a', '#4ae3e3', '#f58bd0'];
export const teamColor = (t) => TEAM_COLORS[t % TEAM_COLORS.length];
/** Real teams = some team holds two or more fighters (tag 2v2 / 3v3, party modes, FFA with a team layout). In 1v1 and plain free-for-all every fighter is its own team: no red / blue
 *  "sides", each fighter gets a neutral per-player accent instead. Colour is only ever used on name tags, ground rings, HUD accents and silhouettes, never on the models. */
export const PLAYER_ACCENTS = ['#ffd04a', '#7fd8ff', '#e8eefc', '#c58bff', '#ff9a4a', '#5fe0a0', '#f58bd0', '#4ae3e3'];
export const hasRealTeams = (m) => { const n = new Map(); for (const f of m.fighters) n.set(f.team, (n.get(f.team) || 0) + 1); return [...n.values()].some((c) => c >= 2); };
export const fighterColor = (m, f) => (hasRealTeams(m) ? teamColor(f.team) : PLAYER_ACCENTS[f.slot % PLAYER_ACCENTS.length]);

// script id -> coarse action class. ONE source of truth for "is this script an attack" (stand-ins, move effects, rigs). Real streams (a motion index >= 0) and mock / demo streams (motion -1) number
// scripts differently:
//   real: idle < 100, 100-399 MOVEMENT (100 / 103 jump, 101 fall, 102 landing, 200-2xx air moves and dashes (220-259), 3xx more of the same: NOT attacks), evade / guard 400-471, hit-react 500-798
//         (blow-away 700 / 701 / 750 / 751), 10000-19999 attacks (10070-10099 = HP attacks, the rest bravery), 20000-29999 EX / summon / assist.
//   mock / demo (the spec's fallback list, section 8): 100-299 bravery attacks, 300-399 HP attacks (the character's own attack scripts), the rest as above.
// Used by the stand-in models and effects only: ISO rigs play the stream's motion index (or the moveset's script -> motion table).
/** does this fighter state come from a real game stream (it carries the p_se motion row)? */
export const isRealStream = (s) => s != null && s.motion != null && s.motion >= 0 && s.motion !== 65535;
/** 'hp' | 'brv' for an attack script, null for everything else (jumps, falls, landings, dashes, hit reactions, EX ...) */
export function attackKind(script, real) {
  if (script >= 10000 && script < 20000) return script >= 10070 && script < 10100 ? 'hp' : 'brv';
  if (!real && script >= 100 && script < 400) return script >= 300 ? 'hp' : 'brv';
  return null;
}
export const isAttackScript = (script, real) => attackKind(script, real) !== null;
export const isHpScript = (script, real) => attackKind(script, real) === 'hp';
export function scriptClass(s, real = false) {
  if (s < 100) return s === 2 ? 'run' : 'idle';
  if (s < 400) return real ? 'move' : 'attack';
  if (s <= 471) return 'guard';
  if (s >= 500 && s <= 798) return 'hit';
  if (s >= 10000 && s < 20000) return 'attack';   // ground / air bravery + HP attack scripts (the attacker's script at every hit in the stored matches)
  if (s >= 20000 && s < 30000) return 'special';   // EX / summon / assist scripts
  return 'other';
}

// spec 4.3 fighter flag bits
export const FL = { KO: 1, DOWN: 2, BROKEN: 4, EX: 8, EXB: 16, SUMMON: 32, ASSIST: 64, OUT: 128, SPEC: 256, AIR: 512, FROZEN: 1024, INVULN: 2048, LOCAL: 4096, CPU: 8192, FORM: 16384 };
export const EVENT_KINDS = ['hit', 'brvBreak', 'ko', 'exOn', 'exOff', 'exBurst', 'summon', 'assist', 'tagIn', 'wallRush', 'chase', 'exCore', 'end', 'hpMove', 'exBurstEnd', 'brvMove', 'chaseEnd'];

/* ---------------------------------------------------------------- wire -> model */
const pick = (o, ...keys) => { for (const k of keys) if (o[k] !== undefined && o[k] !== null) return o[k]; return undefined; };
const RESULT_KIND = { 1: 'ko', 2: 'time', 3: 'forfeit', 4: 'draw', 5: 'aborted' };
export function fromWireMatch(w) {
  const modeRaw = pick(w, 'mode');
  const mode = typeof modeRaw === 'number' ? MODE_CODES[modeRaw] || 'other' : (MODES[modeRaw] ? modeRaw : 'other');
  const players = w.players || [];
  const rules = Array.isArray(w.rules) ? { time: w.rules[0] === 255 ? 0 : w.rules[0] * 60, assist: w.rules[2] === 1 } : (w.rules || {});
  const fighters = (w.fighters || []).map((p, i) => {
    const owner = pick(p, 'owner', 'pid'); const pl = owner != null && owner !== 255 ? players.find((x) => x.pid === owner) : null;
    const human = pick(p, 'human') ?? (owner != null ? owner !== 255 : true);
    const name = p.char_name || '';
    { const id = pick(p, 'char_id', 'char', 'charId') | 0; if (name && !CHARS[id]) modNames.set(id, name); }
    return {
      slot: pick(p, 'fid') ?? i, name: p.name || (pl && pl.name) || '', player: p.player || (pl && pl.name) || (human ? p.name || '' : ''), team: pick(p, 'team') | 0,
      charId: pick(p, 'char_id', 'char', 'charId') | 0, costume: pick(p, 'costume') ?? 1, role: p.role | 0, charName: name,
      hpMax: pick(p, 'hp_max', 'hpMax') || 1000, brvMax: pick(p, 'brv_base', 'brvMax') || 1000, human: !!human, order: pick(p, 'party_pos', 'order') | 0, picon: (pl && pl.icon) || p.picon || 0,
      build: p.build || null,   // level, stats, equipment, accessories, summonstone, assist (ui/details.js)
    };
  });
  fighters.sort((a, b) => a.slot - b.slot);
  const nteams = Math.max(1, ...fighters.map((f) => f.team + 1), w.team_count | 0);
  const teams = Array.from({ length: nteams }, (_, id) => ({ id, name: (w.teamNames && w.teamNames[id]) || `Team ${id + 1}`, color: teamColor(id) }));
  const startedAt = pick(w, 'startedAt', 'start_ms') ?? (w.start ? w.start * 1000 : (w.start_unix || 0) * 1000);
  const dur = pick(w, 'duration') ?? 0;
  return {
    id: String(pick(w, 'id', 'match_id', 'm')), mode, stage: pick(w, 'stage', 'stage_id') | 0, startedAt, endedAt: pick(w, 'endedAt') || (startedAt && dur ? startedAt + dur * 1000 : 0),
    live: !!w.live, viewers: w.viewers | 0, rules, limit: rules.time || 0, fighters, teams, result: normResult(w.result, fighters), summary: w.summary || null,
    active: w.active || 1, duration: dur, fps: TICK_HZ, snap: w.snap || null, mySlot: w.my_slot, others: w.others, link: w.link || null,
    // the room's members who drove no fighter (a Group Battle's watchers): named on the match page and the cards
    details: w.details || null,   // rules + Judgement (ui/details.js)
    watchers: players.filter((p) => p.name && !(w.fighters || []).some((f) => pick(f, 'owner', 'pid') === p.pid)).map((p) => p.name), roomSize: players.length,
  };
}
export function normResult(r, fighters = []) {
  if (!r) return null;
  const winner = pick(r, 'winner', 'winner_team'), kind = pick(r, 'reason', 'end_kind');
  const list = r.stats || r.fighters || [];
  let reason = typeof kind === 'number' ? RESULT_KIND[kind] || 'ko' : kind || 'ko';
  // a 'time up' where only the winner's team has HP left was a KO (older game builds counted a 0-HP fighter without the KO flag as alive: match 46)
  if (reason === 'time' && winner != null && winner !== 255 && fighters.length) {
    const left = new Map();
    list.forEach((x, i) => { const f = fighters.find((q) => q.slot === (pick(x, 'slot', 'fid') ?? i)); if (f) left.set(f.team, (left.get(f.team) || 0) + (pick(x, 'hp', 'hp_left') ?? 0)); });
    if (left.size > 1 && [...left].every(([t, hp]) => t === winner ? hp > 0 : hp <= 0)) reason = 'ko';
  }
  return {
    winner: winner === 255 || winner == null ? -1 : winner, reason,
    duration: r.duration ?? (r.end_tick != null ? r.end_tick / TICK_HZ : 0),
    stats: list.map((x, i) => ({ slot: pick(x, 'slot', 'fid') ?? i, kills: pick(x, 'kills', 'ko_count') ?? 0, damage: pick(x, 'damage', 'hp_damage_dealt') ?? 0, brvDealt: pick(x, 'brvDealt', 'brv_damage_dealt') ?? 0, breaks: x.breaks ?? 0, hp: pick(x, 'hp', 'hp_left') ?? 0, started: x.started !== false, tagged: !!(x.tagged_in || x.tagged) })),
    planned: (r.planned || []).map((q) => ({ slot: q.fid ?? q.slot, charId: q.char_id ?? q.charId })),   // planned partners that never entered (optional RESULT trailer)
  };
}
const EVENT_NAMES = { 1: 'brv_break', 2: 'brv_hit', 3: 'hp_hit', 4: 'ko', 5: 'ex_mode_start', 6: 'ex_mode_end', 7: 'exb_start', 8: 'exb_end', 9: 'summon', 10: 'assist_call', 11: 'tag_in', 12: 'tag_out', 13: 'wall_rush', 14: 'chase', 15: 'ex_core_pickup', 16: 'stage_trap', 17: 'player_left', 18: 'pause', 19: 'low_hp', 20: 'lock_on', 21: 'match_start', 22: 'match_end', 23: 'hp_move', 27: 'brv_move', 28: 'chase_end', 29: 'banter', 30: 'banter_text', 31: 'banter_anim' };
const fid = (v) => (v == null || v === 255 || v === 0xFF ? -1 : v);
export function fromWireEvent(e) {
  const k = typeof e.k === 'number' ? EVENT_NAMES[e.k] : e.k, f = e.t ?? e.f ?? 0, a = fid(e.a), b = fid(e.b), v = e.v ?? 0;
  const base = { f, t: f / TICK_HZ, seq: e.q };
  switch (k) {
    case 'brv_break': return { ...base, k: 'brvBreak', dst: a, src: b, amount: v };
    case 'brv_hit': return { ...base, k: 'hit', kind: 'brv', dst: a, src: b, amount: v };
    case 'hp_hit': return { ...base, k: 'hit', kind: 'hp', dst: a, src: b, amount: v };
    case 'ko': return { ...base, k: 'ko', dst: a, src: b, left: v };
    case 'ex_mode_start': return { ...base, k: 'exOn', src: a };
    case 'ex_mode_end': return { ...base, k: 'exOff', src: a };
    case 'exb_start': return { ...base, k: 'exBurst', src: a, dst: b };
    case 'summon': return { ...base, k: 'summon', src: a, summon: v === 0xFFFF ? 0 : v };
    case 'assist_call': return { ...base, k: 'assist', src: a, assistChar: v };
    case 'tag_in': return { ...base, k: 'tagIn', src: a, dst: b, charTo: v & 0xFF, charFrom: (v >> 8) & 0xFF, hpTo: (v >>> 16) & 0x7FFF };   // v (newer clients): the incoming character | the outgoing one << 8 | the incoming hp_max << 16 (0 = unknown)
    case 'wall_rush': return { ...base, k: 'wallRush', src: a, dst: b };
    case 'chase': return v === 0 ? { ...base, k: 'chase', src: a, dst: b } : null;
    case 'ex_core_pickup': return { ...base, k: 'exCore', src: a };
    case 'match_end': return { ...base, k: 'end', winner: e.a === 255 ? -1 : e.a };
    case 'hp_move': { const name = typeof e.x === 'string' ? e.x.trim().slice(0, 32) : ''; return name ? { ...base, k: 'hpMove', src: a, name } : null; }   // no name, no banner
    case 'brv_move': { const name = typeof e.x === 'string' ? e.x.trim().slice(0, 32) : ''; return name ? { ...base, k: 'brvMove', src: a, name, ability: v & 0xFFFF, type: (v >>> 16) & 0xFF } : null; }   // attack start: the move's name from the player's own game data (type 0 brave, 1 HP)
    case 'chase_end': return { ...base, k: 'chaseEnd', src: a, dst: b, why: v | 0 };   // the chase of a -> b is over (0 petered out, 1 victim KO, 2 attacker KO / out, 3 another attacker took over); optional, newer clients
    case 'exb_end': return { ...base, k: 'exBurstEnd', src: a, dst: b, done: v === 1 };
    case 'banter': return typeof e.x === 'string' && e.x ? { ...base, k: 'banter', src: a, kindId: e.b & 1, charId: (e.b >> 1) & 63, unplayed: !!(e.b & 128), line: e.x.trim().slice(0, 32), ago: Math.max(0, v | 0), text: '' } : null;   // a streamed intro / tag-in voice line (optional, newer clients); `ago` ticks before the event's tick
    case 'banter_text': return typeof e.x === 'string' ? { ...base, k: 'banterText', src: a, idx: e.b | 0, ago: Math.max(0, v | 0), part: e.x } : null;   // a chunk (<= 32 bytes) of the line's caption; merged into the banter event by mergeBanter
    case 'banter_anim': { const m = typeof e.x === 'string' ? e.x.split(',').map((n) => parseInt(n, 10)) : []; return Number.isFinite(m[0]) ? { ...base, k: 'banterAnim', src: a, ago: Math.max(0, v | 0), script: m[0], motion: Number.isFinite(m[1]) ? m[1] : -1 } : null; }   // the speaker's intro pose (game script id, motion id) when the line began (optional, newer clients); merged into the banter event
    default: return audioFromWire(k, e, base, a, b, v);   // se / voice / bgm (audio/events.js); tag_out, exb_end, lock_on, pause, low_hp ... are not effects here
  }
}
/** One tick message -> Frame. `prev` supplies the state of fighters absent from the message (the server may send changes only). */
export function fromWireTick(w, match, prev) {
  const n = match.fighters.length, byId = new Map((w.f || []).map((x) => [x.i, x]));
  const fighters = [];
  for (let i = 0; i < n; i++) {
    const slot = match.fighters[i].slot, a = byId.get(slot);
    if (!a) { fighters.push(prev && prev.fighters[i] ? { ...prev.fighters[i] } : blankState(match.fighters[i])); continue; }
    const fl = a.fl | 0, hpMax = match.fighters[i].hpMax;
    fighters.push({
      x: a.x, y: a.y, z: a.z, yaw: a.yaw, script: a.s, motion: a.mo == null || a.mo === 0xFFFF ? -1 : a.mo, mt: (a.mt || 0) * MT_TO_ANIM,
      hp: Math.max(0, a.hp), brv: Math.max(0, a.brv), assist: a.as == null || a.as === 255 ? -1 : Math.min(1, a.as / 200), ex: Math.min(1, (a.ex || 0) / 200),
      air: !!(fl & FL.AIR), down: !!(fl & FL.DOWN), broken: !!(fl & FL.BROKEN), exMode: !!(fl & FL.EX), form: !!(fl & FL.FORM), exBurst: !!(fl & FL.EXB), summon: !!(fl & FL.SUMMON),
      assistOn: !!(fl & FL.ASSIST), out: !!(fl & FL.OUT), ko: !!(fl & FL.KO) || a.hp <= 0, guard: false, frozen: !!(fl & FL.FROZEN), target: fid(a.tg),
    });
    void hpMax;
  }
  const tick = w.t, clock = tick / TICK_HZ;
  // objects (projectiles, summons, assists, cores): [slot, owner, kind, type, gen, x, y, z, yaw, pitch, state, life, scale] (protocol doc 4.4); absent = none
  const ents = (w.o || []).map((o) => ({ id: o[0] * 256 + o[4], slot: o[0], owner: o[1] === 255 ? -1 : o[1], kind: o[2], type: o[3], x: o[5], y: o[6], z: o[7], yaw: o[8], pitch: o[9] * Math.PI / 128, state: o[10], life: o[11], scale: o[12] }));
  return { ents, f: tick, t: clock, timer: match.limit ? Math.max(0, Math.ceil(match.limit - clock)) : Math.floor(clock), fighters, ev: mergeBanter((w.e || []).map(fromWireEvent).filter(Boolean)) };
}
/** BANTER_TEXT chunks of a tick -> the `text` of the BANTER event of the same speaker and age (the chunk events are dropped) */
export function mergeBanter(evs) {
  if (!evs.some((e) => e.k === 'banterText' || e.k === 'banterAnim')) return evs;
  const parts = new Map(), anim = new Map();
  for (const e of evs) { const k = e.src + ':' + e.ago; if (e.k === 'banterText') (parts.get(k) || parts.set(k, []).get(k))[e.idx] = e.part; else if (e.k === 'banterAnim') anim.set(k, { script: e.script, motion: e.motion }); }
  return evs.filter((e) => {
    if (e.k === 'banter') { const k = e.src + ':' + e.ago, p = parts.get(k), a = anim.get(k); if (p) e.text = p.map((x) => x || '').join('').trim(); if (a) e.anim = a; }
    return e.k !== 'banterText' && e.k !== 'banterAnim';
  });
}
export const blankState = (f) => ({ x: 0, y: 0, z: 0, yaw: 0, script: 1, motion: -1, mt: 0, hp: f.hpMax, brv: f.brvMax, assist: -1, ex: 0, air: false, down: false, broken: false, exMode: false, form: false, exBurst: false, summon: false, assistOn: false, out: true, ko: false, guard: false, frozen: false, target: -1 });
const rnd = (v, d) => +v.toFixed(d);
export function toWireTick(fr, match, matchId) {
  const ev = (fr.ev || []).filter((e) => !e.derived).flatMap((e) => [].concat(toWireEvent(e))).filter(Boolean);
  return {
    m: matchId, t: fr.f,
    f: fr.fighters.map((s, i) => ({ i: match.fighters[i].slot, x: rnd(s.x, 2), y: rnd(s.y, 2), z: rnd(s.z, 2), yaw: rnd(s.yaw, 3), s: s.script, mo: s.motion >= 0 ? s.motion : 65535, mt: Math.round(s.mt / MT_TO_ANIM), hp: Math.round(s.hp), brv: Math.round(s.brv),
      ex: Math.round(s.ex * 200), as: s.assist < 0 ? 255 : Math.round(s.assist * 200),
      fl: (s.ko ? FL.KO : 0) | (s.down ? FL.DOWN : 0) | (s.broken ? FL.BROKEN : 0) | (s.exMode ? FL.EX : 0) | (s.form ? FL.FORM : 0) | (s.exBurst ? FL.EXB : 0) | (s.summon ? FL.SUMMON : 0) | (s.assistOn ? FL.ASSIST : 0) | (s.out ? FL.OUT : 0) | (s.air ? FL.AIR : 0) | (s.frozen ? FL.FROZEN : 0),
      tg: s.target < 0 ? 255 : s.target })),
    e: ev.length ? ev : undefined,
    o: fr.ents && fr.ents.length ? fr.ents.map((e) => [e.slot, e.owner < 0 ? 255 : e.owner, e.kind, e.type, e.id & 255, rnd(e.x, 2), rnd(e.y, 2), rnd(e.z, 2), rnd(e.yaw, 3), Math.round(e.pitch * 128 / Math.PI), e.state, e.life, e.scale]) : undefined,
  };
}
const toId = (v) => (v == null || v < 0 ? 255 : v);
export function toWireEvent(e) {
  const t = e.f, o = (k, a, b, v = 0) => ({ q: e.seq || 0, t, k, a: toId(a), b: toId(b), v });
  switch (e.k) {
    case 'brvBreak': return o('brv_break', e.dst, e.src, e.amount);
    case 'hit': return o(e.kind === 'hp' ? 'hp_hit' : 'brv_hit', e.dst, e.src, e.amount);
    case 'ko': return o('ko', e.dst, e.src, e.left || 0);
    case 'exOn': return o('ex_mode_start', e.src, -1);
    case 'exOff': return o('ex_mode_end', e.src, -1);
    case 'exBurst': return o('exb_start', e.src, e.dst);
    case 'summon': return o('summon', e.src, -1, e.summon || 0);
    case 'assist': return o('assist_call', e.src, -1, e.assistChar || 0);
    case 'tagIn': return o('tag_in', e.src, e.dst, (e.charTo || 0) | ((e.charFrom || 0) << 8) | ((e.hpTo || 0) << 16));
    case 'wallRush': return o('wall_rush', e.src, e.dst);
    case 'chase': return o('chase', e.src, e.dst, 0);
    case 'exCore': return o('ex_core_pickup', e.src, -1, 1);
    case 'end': return o('match_end', e.winner, -1);
    case 'hpMove': return { ...o('hp_move', e.src, -1), x: e.name };
    case 'banter': { const t8 = new TextEncoder().encode(e.text || ''), out = [{ ...o('banter', e.src, (e.kindId & 1) | ((e.charId & 63) << 1) | (e.unplayed ? 128 : 0), e.ago || 0), x: e.line }]; for (let i = 0, k = 0; i < t8.length && k < 4; i += 32, k++) out.push({ ...o('banter_text', e.src, k, e.ago || 0), x: new TextDecoder().decode(t8.slice(i, i + 32)) }); if (e.anim) out.push({ ...o('banter_anim', e.src, 0, e.ago || 0), x: e.anim.script + ',' + e.anim.motion }); return out; }
    case 'brvMove': return { ...o('brv_move', e.src, -1, (e.ability || 0) | ((e.type || 0) << 16)), x: e.name };
    case 'chaseEnd': return o('chase_end', e.src, e.dst, e.why | 0);
    case 'exBurstEnd': return o('exb_end', e.src, e.dst, e.done ? 1 : 0);
    default: return audioToWire(e, o);
  }
}

/* ---------------------------------------------------------------- REST / WS endpoints (draft: the server agent decides) */
// unlisted debug view (/watch/?debug=1): shows only matches published by automated test runs (PSPRECOMP_SPECTATE_DEBUG), which the normal site never lists
const DBG = typeof location !== 'undefined' && /[?&]debug=1(&|$)/.test(location.search || '');
const dq = (p) => (DBG ? p + (p.includes('?') ? '&' : '?') + 'debug=1' : p);
export const API = {
  base: '',                                   // same origin by default; ?api=http://host:port overrides
  live: () => dq('/api/live'),
  history: (q) => dq('/api/matches?' + new URLSearchParams(q)),
  match: (id) => `/api/matches/${encodeURIComponent(id)}`,
  replay: (id) => `/api/matches/${encodeURIComponent(id)}/replay`,
  player: (name) => `/api/players/${encodeURIComponent(name)}`,
  players: (q) => '/api/players?' + new URLSearchParams(q),
  liveState: (id) => `/api/live/${encodeURIComponent(id)}`,
  ws: (id) => `/ws/live/${encodeURIComponent(id)}`,   // by key: debug matches are reachable, just unlisted
  wsLobby: () => dq('/ws/lobby'),
};
// site base path (vite `base`, '/watch/' in production): API and WS URLs live under it, never at the host root
const ROOT = (typeof import.meta !== 'undefined' && import.meta.env && /^\//.test(import.meta.env.BASE_URL || '') ? import.meta.env.BASE_URL : '/').replace(/\/$/, '');
const abs = (p) => (API.base || ROOT) + p;
export const apiUrl = abs;   // (analytics.js: the same origin / ?api= server as the other calls)
const wsUrl = (p) => (API.base ? API.base.replace(/^http/, 'ws') + p : (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + ROOT + p);
const inflight = new Map();   // the same GET asked twice at once (the lobby, its idle panel and the feed all ask) goes out once
function getJSON(p) { let q = inflight.get(p); if (!q) { q = getJSON1(p).finally(() => inflight.delete(p)); inflight.set(p, q); } return q; }
async function getJSON1(p) {
  const ctl = new AbortController(), t = setTimeout(() => ctl.abort(), 15000);          // never hang forever
  try {
    const r = await fetch(abs(p), { headers: { accept: 'application/json' }, signal: ctl.signal });
    if (!r.ok) throw new Error(`The server answered HTTP ${r.status}`);
    return await r.json();
  } catch (e) { throw e.name === 'AbortError' ? new Error('The server did not answer in time') : e; } finally { clearTimeout(t); }
}
/** JSON call with the session cookie (same origin). Throws {status, message}. */
export async function apiJSON(p, { method = 'GET', body } = {}) {
  const r = await fetch(abs(p), { method, credentials: 'same-origin', cache: 'no-store', headers: { accept: 'application/json', ...(body ? { 'content-type': 'application/json' } : {}) }, body: body ? JSON.stringify(body) : undefined });
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw Object.assign(new Error(j.error || `HTTP ${r.status}`), { status: r.status });
  return j;
}
/** state of a live-match id: {state:'live'|'finished'|'ended'|'unknown', id?, match?} ('finished' = stored, 'ended' = ended and not saved); throws when the server cannot be reached */
export async function liveState(id) {
  const ctl = new AbortController(), t = setTimeout(() => ctl.abort(), 8000);
  try {
    const r = await fetch(abs(API.liveState(id)), { headers: { accept: 'application/json' }, signal: ctl.signal, cache: 'no-store' });   // no-store: a 410 (ended, not saved yet) is cacheable and would hide the stored match for good
    const j = await r.json().catch(() => ({}));
    if (r.status >= 500) throw new Error(`HTTP ${r.status}`);
    return { ...j, state: j.state || (r.status === 410 ? 'ended' : r.status === 404 ? 'unknown' : 'error'), match: j.match ? fromWireMatch(j.match) : null };
  } finally { clearTimeout(t); }
}
export const listLive = async () => (await getJSON(API.live())).matches.map(fromWireMatch);
export const listHistory = async (q = {}) => { const r = await getJSON(API.history(q)); return { total: r.total, matches: r.matches.map(fromWireMatch) }; };
export const getMatch = async (id) => fromWireMatch(await getJSON(API.match(id)));
export const getPlayer = async (name) => { const r = await getJSON(API.player(name)); return { ...r, recent: (r.recent || []).map(fromWireMatch) }; };
export const listPlayers = async (q = {}) => getJSON(API.players(q));          // {players, total, ranked, min_rated}
export const costumeLabel = (c) => (c === 0 ? 'Manikin' : 'Style ' + c);
export async function getReplay(id) { return parseReplay(await getJSON(API.replay(id))); }

/* A replay is {format, version, match: header JSON, frames: [tick message]} (what "Save" writes, what a local file loads, and what
   the server's replay endpoint returns). */
export const REPLAY_FORMAT = 'dissidia-spectator-replay';
export function parseReplay(j) {
  if (!j || j.format !== REPLAY_FORMAT) throw new Error('Not a Dissidia spectator replay file');
  const match = fromWireMatch(j.match), frames = []; let prev = null;
  for (const w of j.frames) { const fr = fromWireTick(w, match, prev); frames.push(fr); prev = fr; }
  return { match, frames };
}
export function serialiseReplay(match, frames) {
  const hdr = { ...match, mode: match.mode, stage_id: match.stage, fighters: match.fighters.map((f) => ({ fid: f.slot, team: f.team, owner: f.human ? 0 : 255, char_id: f.charId, costume: f.costume, role: f.role, hp_max: f.hpMax, brv_base: f.brvMax, party_pos: f.order, name: f.player, char_name: f.charName, picon: f.picon || undefined })), players: [{ pid: 0, name: '' }], teams: undefined, snap: undefined };
  hdr.fighters.forEach((f, i) => { f.owner = match.fighters[i].human ? i : 255; });
  hdr.players = match.fighters.map((f, i) => ({ pid: i, name: f.player || f.name || '' }));
  hdr.result = match.result ? { winner: match.result.winner, reason: match.result.reason, duration: match.result.duration, stats: match.result.stats } : null;
  return JSON.stringify({ format: REPLAY_FORMAT, version: 1, match: hdr, frames: frames.map((f) => toWireTick(f, match, match.id)) });
}
export async function readReplayFile(file) {
  let stream = file.stream();
  if (/\.gz$/i.test(file.name) && 'DecompressionStream' in window) stream = stream.pipeThrough(new DecompressionStream('gzip'));
  return parseReplay(JSON.parse(await new Response(stream).text()));
}

/* ---------------------------------------------------------------- live subscription */
// cb({type:'info', match}), cb({type:'frame', frame}), cb({type:'end', result}), cb({type:'viewers', n}), cb({type:'status', state})
// Server messages: {type:'info', match} first, then tick messages (spec section 9), {type:'end', result}, {type:'viewers', n}.
export function subscribeLive(id, cb) {
  let ws, closed = false, retry = 0, match = null, prev = null;
  const open = () => {
    if (closed) return;
    ws = new WebSocket(wsUrl(API.ws(id)));
    ws.onopen = () => { retry = 0; cb({ type: 'status', state: 'open' }); };
    ws.onmessage = (e) => {
      const m = JSON.parse(e.data);
      if (m.type === 'info') { match = fromWireMatch(m.match); cb({ type: 'info', match }); }
      else if (m.type === 'end') cb({ type: 'end', result: normResult(m.result) });
      else if (m.type === 'viewers') cb({ type: 'viewers', n: m.n });
      else if (match && m.f) { prev = fromWireTick(m, match, prev); cb({ type: 'frame', frame: prev }); }
    };
    ws.onclose = () => {
      if (closed) return;
      cb({ type: 'status', state: 'reconnecting' });
      setTimeout(open, Math.min(8000, 500 * 2 ** retry++));
    };
    ws.onerror = () => ws.close();
  };
  open();
  return () => { closed = true; if (ws) ws.close(); };
}
export function subscribeLobby(cb, onEvent) {
  let ws, closed = false, retry = 0, first = false;
  const open = () => {
    ws = new WebSocket(wsUrl(API.wsLobby()));
    ws.onmessage = (e) => {
      const m = JSON.parse(e.data);
      if (m.type === 'lobby') cb(m.matches.map(fromWireMatch));
      else if (m.type === 'history' && onEvent) onEvent({ type: 'history', match: m.match ? fromWireMatch(m.match) : null, reload: !!m.reload });   // a finished match was stored / history changed
      else if (m.type === 'players' && onEvent) onEvent({ type: 'players' });                                                                          // ratings changed
    };
    ws.onopen = () => { if (retry === 0 && !first) { first = true; } else if (onEvent) onEvent({ type: 'reconnected' }); retry = 0; };
    ws.onclose = () => { if (!closed) setTimeout(open, Math.min(8000, 500 * 2 ** retry++)); };
    ws.onerror = () => ws.close();
  };
  open();
  return () => { closed = true; if (ws) ws.close(); };
}
