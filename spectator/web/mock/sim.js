// Synthetic Dissidia match generator for developing the web app without a game. Isomorphic (browser + node).
// Produces the DRAFT wire objects of src/protocol.js: info (match) and frames. Deterministic from the seed.
import { CHARS } from '../src/protocol.js';

export const FPS = 15, DT = 1 / FPS, ARENA = 2600;   // cm radius
export function rng(seed) {
  let a = seed >>> 0;
  const r = () => { a |= 0; a = (a + 0x6D2B79F5) | 0; let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
  r.int = (n) => Math.floor(r() * n); r.pick = (arr) => arr[Math.floor(r() * arr.length)]; r.range = (a2, b) => a2 + r() * (b - a2);
  return r;
}
const IDS = Object.keys(CHARS).map(Number);
const NAMES = ['Aurora', 'Kasumi', 'Brigand', 'Moonlit', 'Zephyr', 'Valkyrie', 'Ironclad', 'Nocturne', 'Sable', 'Crimson', 'Lumen', 'Tarn', 'Orchid', 'Vesper', 'Halcyon', 'Rook', 'Ember', 'Sigrun', 'Quill', 'Mistral'];

const LAYOUTS = {
  duel: [[0], [1]], group: [[0, 0, 0], [1, 1, 1]], tag2: [[0, 0], [1, 1]], tag3: [[0, 0, 0], [1, 1, 1]],
  ffa: [[0], [1], [2], [3]], party: [[0, 0, 0, 0, 0], [1, 1, 1, 1, 1]],
};
const ACTIVE = { duel: 1, group: 1, tag2: 1, tag3: 1, ffa: 1, party: 2 };

/** opts: {id, seed, mode, teams:[team per fighter] (overrides layout), stage, length (seconds)} */
export function makeInfo(opts) {
  const r = rng(opts.seed), mode = opts.mode || 'duel';
  const teams = opts.teams || LAYOUTS[mode].flatMap((g, ti) => g.map(() => ti));
  const used = new Set(), fighters = [];
  teams.forEach((team, i) => {
    let c; do { c = r.pick(IDS); } while (used.has(c) && used.size < 28); used.add(c);
    const hpMax = 4500 + r.int(9) * 600, human = r() < 0.7;
    fighters.push({ name: human ? NAMES[(opts.seed + i * 7) % NAMES.length] + (r.int(90) + 10) : 'CPU', player: human ? NAMES[(opts.seed + i * 7) % NAMES.length] + (r.int(1) + 10) : '', team, char: c, costume: 1 + r.int(3), hpMax, brvMax: 1400 + r.int(8) * 250, human, order: i });
  });
  // tidy player names: stable per (seed, slot), so player pages have matches
  fighters.forEach((f, i) => { if (f.human) { f.name = NAMES[(opts.seed * 3 + i * 5) % NAMES.length]; f.player = f.name; } });
  return {
    id: opts.id, mode, stage: opts.stage ?? [0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 15, 16, 17, 18, 19, 20][opts.seed % 18], fighters,
    startedAt: opts.startedAt || Date.now(), live: !!opts.live, viewers: opts.viewers || 0, rules: { time: opts.length || 300, assist: r() < 0.5, ex: true }, active: ACTIVE[mode] || 1, fps: FPS, firstFrame: 0,
  };
}

export function createSim(info, seed) {
  const r = rng(seed ^ 0xA5A5), nf = info.fighters.length;
  const S = info.fighters.map((f, i) => ({
    i, team: f.team, hpMax: f.hpMax, brvMax: f.brvMax, hp: f.hpMax, brv: Math.round(f.brvMax * 0.7), ex: 0, assist: r() * 0.4,
    x: 0, y: 0, z: 0, yaw: 0, vx: 0, vz: 0, state: 'neutral', st: 0, script: 1, mt: 0, exMode: 0, broken: 0, air: false, out: true, ko: false, guard: 0,
    cd: r.range(0.4, 1.2), combo: 0, target: -1, chase: 0, rush: null, freeze: 0, kills: 0, dmg: 0, brvDealt: 0, breaks: 0, bravAtt: 0,
  }));
  // members per team in roster order; first `active` are on the field
  const teams = [...new Set(info.fighters.map((f) => f.team))];
  const roster = {}; teams.forEach((t) => { roster[t] = S.filter((s) => s.team === t).map((s) => s.i); });
  const field = (t) => roster[t].filter((i) => !S[i].out && !S[i].ko);
  const place = (s, k, n, ang0) => { const ang = ang0 + (k / n) * Math.PI * 2; s.x = Math.cos(ang) * 900; s.z = Math.sin(ang) * 900; s.yaw = ang + Math.PI; s.y = 0; s.out = false; };
  let frame = 0, timer = info.rules.time, over = false, result = null, started = false;
  teams.forEach((t, ti) => roster[t].slice(0, info.active).forEach((i, k) => place(S[i], ti, teams.length, 0)));
  S.forEach((s) => { if (!s.out) s.state = 'neutral'; });
  const evs = [];
  let bgmSent = false;   // audio events (mock ISO tests): the music starts with the first snapshot
  const emit = (e) => evs.push({ f: frame * 2, ...e });   // ticks are 30 Hz, the sim steps at 15 Hz (decimate 2)

  const enemiesOf = (s) => S.filter((o) => !o.out && !o.ko && o.team !== s.team);
  const dist = (a, b) => Math.hypot(a.x - b.x, a.z - b.z);
  const face = (s, o) => { s.yaw = Math.atan2(o.x - s.x, o.z - s.z); };
  function gainEx(s, v) { if (!info.rules.ex || s.exMode) return; s.ex = Math.min(1, s.ex + v); if (s.ex >= 1 && !s.exMode && r() < 0.5) { s.exMode = 14; s.ex = 1; emit({ k: 'exOn', src: s.i }); } }
  function koCheck(t, by) {
    if (t.hp > 0) return;
    t.hp = 0; t.ko = true; t.state = 'ko'; t.st = 0; t.script = 520; t.mt = 0; by.kills++;
    emit({ k: 'ko', src: by.i, dst: t.i });
    const nxt = roster[t.team].find((i) => !S[i].ko && S[i].out);
    if (nxt !== undefined) { t.pendingTag = nxt; }
  }
  function tagIn(idx, replacing) {
    const s = S[idx], ref = replacing ? S[replacing] : null;
    s.out = false; s.state = 'tagin'; s.st = 0; s.script = 1; s.x = ref ? ref.x : s.x; s.z = ref ? ref.z : s.z; s.y = 0; s.mt = 0;
    emit({ k: 'tagIn', src: idx, dst: replacing ?? -1 });
  }
  const MOVES = ['Gungnir', 'Cross Slash', 'Meteor Strike', 'Judgment Bolt', 'Blasting Zone', 'Climhazzard'];
  function hitFx(a, t, kind, amount) { emit({ k: 'snd', kind: 'se', src: a.i, cue: 100010 + r.int(2) }); if (r() < 0.5) emit({ k: 'snd', kind: 'voice', src: a.i, cue: 1810005 + r.int(2) }); if (kind === 'hp') emit({ k: 'hpMove', src: a.i, name: MOVES[r.int(MOVES.length)] }); emit({ k: 'hit', src: a.i, dst: t.i, kind, amount: Math.round(amount) }); }

  function strike(a, t) {
    if (a.state === 'hpattack') {
      const dmg = Math.max(60, a.brv) * (a.exMode ? 1.2 : 1);
      const burst = a.exMode && a.brv > 500 && r() < 0.55;
      t.hp -= dmg; a.dmg += dmg; hitFx(a, t, 'hp', dmg); gainEx(t, dmg / 4000); gainEx(a, 0.03);
      a.brv = 0; t.state = 'stun'; t.st = 0; t.script = 500; t.mt = 0; t.broken = 0;
      if (burst) { a.exMode = 0; a.ex = 0; emit({ k: 'exOff', src: a.i }); emit({ k: 'exBurst', src: a.i, dst: t.i }); a.freeze = 2.2; t.freeze = 2.2; a.script = 300; a.mt = 0; t.hp -= t.hpMax * 0.08; }
      else if (r() < 0.25) { emit({ k: 'wallRush', src: a.i, dst: t.i }); t.rush = { vx: Math.sin(a.yaw) * 2500, vz: Math.cos(a.yaw) * 2500, left: 0.7 }; }
      koCheck(t, a);
    } else {
      const dmg = 160 + r() * 200 + (a.exMode ? 120 : 0), real = Math.min(dmg, Math.max(t.brv, 0) + (t.broken ? 0 : 0));
      if (t.broken) { t.state = 'stun'; t.st = 0; t.script = 500; t.mt = 0; return; }
      t.brv -= dmg; a.brv = Math.min(a.brvMax * 1.5, a.brv + dmg * 0.7); a.brvDealt += dmg; a.bravAtt++;
      hitFx(a, t, 'brv', dmg); gainEx(t, dmg / 6000);
      t.state = 'stun'; t.st = 0; t.script = 500; t.mt = 0;
      if (r() < 0.2) { emit({ k: 'chase', src: a.i, dst: t.i }); a.chase = 1.1; }
      if (t.brv <= 0) {
        const bonus = Math.round(t.brvMax * 0.45); t.brv = 0; t.broken = 7; a.brv += bonus; a.breaks++;
        emit({ k: 'brvBreak', src: a.i, dst: t.i, amount: bonus });
      }
    }
  }

  function ai(s) {
    const foes = enemiesOf(s); if (!foes.length) return;
    const tgt = foes.reduce((b, o) => (dist(s, o) < dist(s, b) ? o : b)); s.target = tgt.i;
    const d = dist(s, tgt); face(s, tgt);
    if (s.cd > 0) s.cd -= DT;
    if (s.state === 'neutral') {
      if (d > 360) { const sp = (s.chase > 0 ? 1500 : 650) * (d > 900 ? 1.4 : 1); s.vx = Math.sin(s.yaw) * sp; s.vz = Math.cos(s.yaw) * sp; s.script = 2; s.air = d > 1100 && r() < 0.01; }
      else { s.vx = s.vz = 0; s.script = 1; if (s.cd <= 0) {
        const hpGo = (s.brv > 900 && r() < 0.5) || (tgt.broken && s.brv > 500);
        s.state = hpGo ? 'hpattack' : 'attack'; s.st = 0; s.combo = hpGo ? 0 : (s.combo + 1) % 4; s.script = hpGo ? 300 + (s.combo & 1) : 100 + s.combo; s.hit = false; s.mt = 0;
        s.cd = r.range(0.5, 1.3);
      } else if (r() < 0.04) { s.guard = 0.6; s.script = 400; s.mt = 0; } }
      if (s.assist >= 1 && info.rules.assist && r() < 0.05) { s.assist = 0; emit({ k: 'assist', src: s.i, dst: tgt.i }); }
      if (r() < 0.0035) { emit({ k: 'summon', src: s.i, summon: r.int(8) }); s.state = 'summon'; s.st = 0; s.script = 300; s.mt = 0; s.vx = s.vz = 0; }
      if (r() < 0.004) { emit({ k: 'exCore', src: s.i }); gainEx(s, 0.25); s.ex = Math.min(1, s.ex); }
    }
  }

  function stepFighter(s) {
    if (s.out) return;
    s.mt += 2; s.st += DT;
    if (s.freeze > 0) return;
    if (s.guard > 0) { s.guard -= DT; if (s.guard <= 0) s.script = 1; }
    switch (s.state) {
      case 'attack': case 'hpattack': {
        s.vx = s.vz = 0; const tg = S[s.target];
        if (tg) face(s, tg);
        if (!s.hit && s.st > 0.32) { s.hit = true; if (tg && !tg.out && !tg.ko && dist(s, tg) < 480 && !(tg.guard > 0 && r() < 0.6) && tg.state !== 'ko') strike(s, tg); }
        if (s.st > 0.65) { s.state = 'neutral'; s.st = 0; s.script = 1; }
        break;
      }
      case 'stun': s.vx *= 0.85; s.vz *= 0.85; if (s.st > 0.5) { s.state = 'neutral'; s.script = 1; } break;
      case 'summon': if (s.st > 1.6) { s.state = 'neutral'; s.script = 1; } break;
      case 'tagin': if (s.st > 0.9) { s.state = 'neutral'; s.script = 1; } break;
      case 'ko': s.vx = s.vz = 0; if (s.st > 2.2 && s.pendingTag !== undefined) { const n = s.pendingTag; s.pendingTag = undefined; s.out = true; tagIn(n, s.i); } break;
      default: ai(s);
    }
    if (s.rush) { s.vx = s.rush.vx; s.vz = s.rush.vz; s.rush.left -= DT; if (s.rush.left <= 0) s.rush = null; }
    if (s.chase > 0) s.chase -= DT;
    if (s.broken > 0) { s.broken -= DT; if (s.broken <= 0) s.brv = Math.round(s.brvMax * 0.5); }
    if (s.exMode > 0) { s.exMode -= DT; if (s.exMode <= 0) { s.exMode = 0; s.ex = 0; emit({ k: 'exOff', src: s.i }); } }
    s.x += s.vx * DT; s.z += s.vz * DT;
    const rr = Math.hypot(s.x, s.z); if (rr > ARENA) { s.x *= ARENA / rr; s.z *= ARENA / rr; }
    if (s.air) { s.y = Math.min(500, s.y + 700 * DT); if (s.st % 3 < DT && r() < 0.3) s.air = false; } else if (s.y > 0) s.y = Math.max(0, s.y - 900 * DT);
    if (!s.ko) { s.assist = Math.min(1, s.assist + DT / 25); if (s.brv < s.brvMax && !s.broken && s.state === 'neutral') s.brv = Math.min(s.brvMax, s.brv + 90 * DT); }
  }

  function separate() {
    const act = S.filter((s) => !s.out);
    for (let i = 0; i < act.length; i++) for (let j = i + 1; j < act.length; j++) {
      const a = act[i], b = act[j], d = dist(a, b);
      if (d < 140 && d > 0) { const push = (140 - d) / 2, nx = (a.x - b.x) / d, nz = (a.z - b.z) / d; a.x += nx * push; a.z += nz * push; b.x -= nx * push; b.z -= nz * push; }
    }
  }

  function snapshot() {
    if (!bgmSent || frame % 75 === 0) { bgmSent = true; emit({ k: 'snd', kind: 'bgm', cue: 83, on: true, src: -1, at: Math.floor(frame / 15) }); }   // the game repeats the music state every 5 s
    return {
      f: frame * 2, t: frame * 2 / 30, timer: Math.max(0, Math.ceil(timer)), ev: evs.splice(0),
      fighters: S.map((s) => ({ x: s.x / 100, y: s.y / 100, z: s.z / 100, yaw: s.yaw, script: s.script, motion: -1, mt: s.mt, hp: s.hp, brv: Math.max(0, s.brv), assist: info.rules.assist ? s.assist : -1, ex: s.ex,
        air: s.y > 20, down: s.ko, broken: s.broken > 0, exMode: s.exMode > 0, exBurst: s.freeze > 0 && s.state !== 'ko', summon: s.state === 'summon', assistOn: false, out: s.out, ko: s.ko, guard: s.guard > 0, frozen: s.freeze > 0, target: s.target })),
    };
  }
  function end(reason) {
    over = true;
    const alive = teams.filter((t) => roster[t].some((i) => !S[i].ko));
    let winner = alive.length === 1 ? alive[0] : teams.reduce((b, t) => (sum(t) > sum(b) ? t : b));
    function sum(t) { return roster[t].reduce((a, i) => a + S[i].hp, 0); }
    result = { winner, reason, duration: frame / FPS, stats: S.map((s) => ({ slot: s.i, kills: s.kills, damage: Math.round(s.dmg), brvDealt: Math.round(s.brvDealt), breaks: s.breaks, hp: Math.round(s.hp) })) };
    emit({ k: 'end', winner });
  }
  return {
    get over() { return over; }, get result() { return result; }, get frame() { return frame; },
    step() {
      frame++;
      if (!started) { started = true; }
      timer -= DT;
      S.forEach((s) => { if (s.freeze > 0) s.freeze -= DT; });
      S.forEach(stepFighter); separate();
      // team elimination: a team is out when every member KO'd
      const alive = teams.filter((t) => roster[t].some((i) => !S[i].ko));
      if (!over && S.every((s) => !(s.ko && s.st < 2.0) || true)) {
        if (alive.length <= 1 && S.filter((s) => s.ko).every((s) => s.st > 2.4 || s.pendingTag === undefined)) end('ko');
        else if (timer <= 0) end('time');
      }
      return snapshot();
    },
  };
}

/** Run a whole match headless -> {info, frames, result}. */
/** what the match can be filtered by in the history (the server's HISTORY_EVENTS) */
export function eventKinds(frames) {
  const K = { exBurst: 'exb_start', exOn: 'ex_mode_start', assist: 'assist_call', summon: 'summon', chase: 'chase', tagIn: 'tag_in', brvBreak: 'brv_break' }, out = new Set();
  for (const f of frames) for (const e of f.ev) if (K[e.k]) out.add(K[e.k]); return [...out];
}
export function simulate(opts, maxFrames = 20000) {
  const info = makeInfo(opts), sim = createSim(info, opts.seed), frames = [];
  while (!sim.over && frames.length < maxFrames) frames.push(sim.step());
  info.live = false; info.endedAt = info.startedAt + frames.length / FPS * 1000; info.duration = frames.length / FPS; info.result = sim.result; info.eventKinds = eventKinds(frames);
  return { info, frames, result: sim.result };
}

const MODE_CODE = { duel: 1, group: 2, tag2: 3, tag3: 4, ffa: 5, pve: 6, assist: 7, party: 8 };
/** Spec-shaped match header JSON (SPECTATOR_PROTOCOL 3.2 field names) for the browser side. */
export function header(info) {
  const seen = {}, players = [], fighters = info.fighters.map((f, i) => {
    seen[f.team] = (seen[f.team] || 0) + 1; let owner = 255;
    if (f.human) { owner = players.length; players.push({ pid: owner, name: f.player, team: f.team, rank: owner }); }
    const idx = seen[f.team] - 1;
    return { fid: i, team: f.team, owner, char_id: f.char, costume: f.costume, role: idx < info.active ? 0 : info.mode === 'party' ? 2 : 1, hp_max: f.hpMax, brv_base: f.brvMax, party_pos: idx };
  });
  const out = { id: info.id, mode: MODE_CODE[info.mode] || 9, stage_id: info.stage, team_count: Math.max(...info.fighters.map((f) => f.team)) + 1, rules: info.rules, fighters, players,
    start_unix: Math.floor(info.startedAt / 1000), live: info.live, viewers: info.viewers, event_kinds: info.eventKinds || [] };
  if (info.endedAt) out.duration = info.duration;
  // match details (ui/details.js): rules + Judgement, and a build per fighter from real item ids (the names come from the viewer's disc)
  { const n = (info.seed | 0) || info.id.length; out.details = { judgement: n % 5, rule_header: [0, 0, n % 5, 0], scalers: [100, 100, 100, 100, n % 3 ? 100 : 150, 100, 2, 100, 100, n % 2 ? 20 : 30, 25, 10, 100, 100, 100, 100, 100, 100, 100, 100, 5] };
    const SETS = [[0x19A, 0x224, 0x229, 0x232], [0xB1, 0x118, 0x138, 0x145], [0xB1, 0x118, 0x126, 0x146], [0x19A, 0xFFFF, 0x229, 0x232]];
    fighters.forEach((f, i) => { f.build = { level: 100 - ((n + i) % 3) * 10, set: 0, equip: SETS[(n + i) % 4], acc: [1, 3, 2, 10, 97].slice(0, 2 + ((n + i) % 4)), assist: [18, 14, 9, 255][(n + i) % 4], assist_costume: 1,
      stone: [3, 28, 0xFFFF, 12][(n + i) % 4], atk: 170 + i, def: 175 + i, hp: 9600 + 40 * i, brv: 1030 + 10 * i, job: [1, 9, 4, 14][(n + i) % 4], adv_jobs: i ? [] : [12] }; }); }
  if (info.result) out.result = { end_kind: info.result.reason === 'time' ? 2 : 1, winner_team: info.result.winner, end_tick: Math.round(info.result.duration * 30), fighters: info.result.stats.map((x) => ({ fid: x.slot, hp_left: x.hp, ko_count: x.kills, hp_damage_dealt: x.damage, brv_damage_dealt: x.brvDealt, breaks: x.breaks })) };
  return out;
}
