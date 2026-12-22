// Move effects for attacks that create no projectile object, ORIGINAL art only. From the stream's attacker, attack
// script (protocol.js attackKind), motion frame mt and HP move title, a per-character/move table picks a recipe of
// timed steps. A pure function of (script, mt) per fighter, so pause, seek and slow motion stay in step. Drawn by
// view3d/movefx3d.js and view2d/movefx2d.js.
import { E as ELEMENTS } from './entstyle.js';
import { attackKind, isAttackScript, isHpScript, isRealStream } from '../protocol.js';

export const EL = ELEMENTS;   // element name -> { col, core }
const rad = Math.PI / 180;

/* ---------------------------------------------------------------- recipes: steps are [kind, t, d, opts] in animation frames (30/s) from the start of the attack script */
const S = (k, t, d, o = {}) => ({ k, t, d, ...o });
const RECIPES = {
  light: (el) => [S('slash', 3, 7, { r: 1, tilt: -25, sweep: 1.3, el }), S('ring', 6, 8, { r: .7, at: 'tgt', bb: true, el })],
  combo: (el) => [S('slash', 5, 7, { r: 1.2, tilt: -30, sweep: 1.4, el }), S('slash', 12, 7, { r: 1.2, tilt: 35, sweep: -1.4, el }), S('slash', 19, 8, { r: 1.5, tilt: 90, sweep: 1.5, el }), S('ring', 21, 10, { r: 1.2, at: 'tgt', bb: true, el })],
  dashslash: (el) => [S('dash', 0, 9, { len: 5, el }), S('slash', 8, 8, { r: 1.5, tilt: -20, sweep: 1.5, el }), S('ring', 12, 10, { r: 1, at: 'tgt', bb: true, el })],
  thrust: (el) => [S('dash', 0, 7, { len: 5, el }), S('beam', 6, 7, { len: 3.2, w: .22, el, short: true }), S('ring', 9, 10, { r: 1, at: 'tgt', bb: true, el })],
  spin: (el) => [S('slash', 4, 6, { r: 1.5, tilt: 0, sweep: 2, el }), S('slash', 9, 6, { r: 1.5, tilt: 60, sweep: 2, el }), S('slash', 14, 6, { r: 1.5, tilt: 120, sweep: 2, el }), S('wave', 14, 14, { r: 5, at: 'self', el })],
  dive: (el) => [S('dash', 4, 12, { len: 7, el }), S('wave', 18, 14, { r: 5.5, at: 'tgt', el }), S('ring', 18, 10, { r: 1.4, at: 'tgt', bb: true, el }), S('burst', 18, 10, { r: 1.1, at: 'tgt', el })],
  burst: (el) => [S('charge', 0, 12, { r: .9, el }), S('burst', 10, 14, { r: 1.2, at: 'tgt', el }), S('ring', 12, 12, { r: 1.3, at: 'tgt', bb: true, el })],
  beam: (el) => [S('charge', 0, 10, { r: .9, el }), S('beam', 9, 18, { w: .3, el }), S('burst', 13, 14, { r: 1, at: 'tgt', el })],
  pillar: (el) => [S('wave', 3, 12, { r: 2.5, at: 'tgt', el }), S('pillar', 7, 18, { r: 1.1, h: 9, at: 'tgt', el }), S('burst', 9, 14, { r: 1.2, at: 'tgt', el })],
  wave: (el) => [S('wave', 5, 16, { r: 7, at: 'self', el }), S('wave', 9, 16, { r: 9, at: 'self', el }), S('ring', 20, 10, { r: 1.4, at: 'tgt', bb: true, el })],
  fists: (el) => [S('dash', 0, 6, { len: 4, el }), S('ring', 6, 8, { r: .9, at: 'tgt', bb: true, el }), S('ring', 11, 8, { r: 1.1, at: 'tgt', bb: true, el }), S('ring', 16, 9, { r: 1.5, at: 'tgt', bb: true, el }), S('wave', 16, 10, { r: 3, at: 'tgt', el })],
  rain: (el) => [S('charge', 0, 8, { r: .9, el }), S('burst', 8, 8, { r: .9, at: 'tgt', el }), S('burst', 14, 8, { r: 1, at: 'tgt', el }), S('burst', 20, 10, { r: 1.3, at: 'tgt', el }), S('pillar', 20, 10, { r: .8, h: 7, at: 'tgt', el })],
};
export const RECIPE_NAMES = Object.keys(RECIPES);

/* ---------------------------------------------------------------- title keywords: element words, then type words; the first match of each wins */
const ELEM_WORDS = [
  [/fire|flame|blaze|inferno|meltdown|burn|ifrit|scorch|heat|magma|ember/, 'fire'], [/flare|havoc|forsaken/, 'flare'], [/ultima|apocalypse|armageddon|ruin|requiem|terminus/, 'ultima'],
  [/ice|blizzard|frost|diamond|freez|shiva|glacier|cold/, 'ice'], [/thunder|bolt|lightning|ramuh|volt|spark|storm/, 'thunder'],
  [/dark|shadow|void|death|abyss|sorcer|night|demon|chaos|maelstrom|gravi|black|nihil|hell|gigantomachia|time/, 'dark'], [/holy|light|divine|aura|radiant|shining|sacred|angel|heaven|judg|grand cross|cure/, 'holy'],
  [/wind|aero|gale|tornado|cyclone|sonic|razor|zephyr/, 'wind'], [/water|flood|aqua|tide|rain|sphere|ocean|tsunami|valefor/, 'water'], [/earth|quake|stone|rock|gaia|titan|crush|tremor|meteor/, 'earth'],
];
const TYPE_WORDS = [
  [/beam|ray\b|laser|pulsar|blaster|cannon|particle|photon|spirit shot|machine gun|\bshot\b/, 'beam'], [/ultima|apocalypse|judg|havoc|requiem|grand cross|armageddon|meteor|terminus|forsaken|holy\b|heaven|flood|maelstrom|time/, 'pillar'],
  [/wave|shock|pulse|quake|tremor|crash|gale|blast/, 'wave'], [/dive|jump|drop|stomp|crushing|climhazzard|dragon|sky rave|lunge|impact/, 'dive'], [/spin|circle|whirl|dance|tornado|cyclone|wheel|storm/, 'spin'],
  [/rush|dash|charge|raid|glide|run\b|sprint|rave|divide|rough|step/, 'dashslash'], [/fist|punch|knuckle|kick|heaven\b|blow|palm|hundred|nullif/, 'fists'], [/thrust|pierce|stab|lance|spear|drive|revolver|solution|fang/, 'thrust'],
  [/rain|barrage|volley|salvo|shower|energy|stellar|star/, 'rain'], [/slash|blade|cut|edge|saber|sword|strike|omni|octa|finish|lethal|combo|flurry|cross|slice|dice/, 'combo'],
  [/fire|flare|thunder|blizzard|ice|aero|water|stone|bolt|firaga|blizzaga|thundaga|ultima|burst|flame|shot|gravity|graviga|holy|dark|ball/, 'burst'],
];

/* ---------------------------------------------------------------- character profiles: element(s), the HP default and the BRV cycle (by script id). Hand made, no game data. */
const P = (el, hp, brv, melee = true) => ({ el, hp, brv, melee });
export const PROFILES = {
  1: P(['holy', 'steel'], 'pillar', ['combo', 'dashslash', 'wave']), 2: P(['dark', 'fire'], 'wave', ['combo', 'wave', 'burst']), 3: P(['steel', 'fire'], 'combo', ['dashslash', 'combo', 'thrust']),
  4: P(['dark', 'thunder', 'fire'], 'pillar', ['burst', 'beam', 'wave'], false), 5: P(['steel', 'wind'], 'combo', ['dashslash', 'spin', 'combo']), 6: P(['dark', 'ultima'], 'beam', ['burst', 'beam', 'wave'], false),
  7: P(['holy', 'dark'], 'pillar', ['combo', 'wave', 'dashslash']), 8: P(['dark', 'earth'], 'pillar', ['burst', 'wave', 'beam'], false), 9: P(['fire', 'ice', 'thunder', 'wind'], 'burst', ['combo', 'dashslash', 'burst']),
  10: P(['dark', 'flare', 'wind'], 'wave', ['burst', 'wave', 'combo']), 11: P(['fire', 'ice', 'thunder'], 'burst', ['burst', 'beam', 'burst'], false), 12: P(['flare', 'dark', 'fire'], 'beam', ['burst', 'beam', 'wave'], false),
  13: P(['steel', 'fire'], 'combo', ['combo', 'wave', 'dashslash']), 14: P(['dark', 'steel'], 'combo', ['combo', 'dashslash', 'burst']), 15: P(['steel', 'fire'], 'dashslash', ['combo', 'dashslash', 'thrust']),
  16: P(['ultima', 'dark', 'holy'], 'pillar', ['burst', 'wave', 'beam'], false), 17: P(['steel', 'wind'], 'dashslash', ['combo', 'dashslash', 'spin']), 18: P(['flare', 'dark', 'thunder'], 'pillar', ['burst', 'beam', 'wave'], false),
  19: P(['water', 'steel'], 'rain', ['combo', 'dashslash', 'spin']), 20: P(['fire', 'steel'], 'dive', ['combo', 'wave', 'dashslash']), 21: P(['fire', 'ice', 'thunder', 'water', 'wind', 'earth'], 'burst', ['burst', 'burst', 'beam'], false),
  22: P(['steel', 'thunder'], 'combo', ['combo', 'thrust', 'dashslash']), 24: P(['steel', 'wind'], 'dive', ['thrust', 'dashslash', 'combo']), 25: P(['steel', 'fire'], 'combo', ['combo', 'dashslash', 'spin']),
  26: P(['steel', 'fire'], 'fists', ['fists', 'dashslash', 'fists']), 27: P(['steel', 'thunder'], 'rain', ['thrust', 'combo', 'beam']), 28: P(['water', 'holy', 'fire', 'thunder'], 'pillar', ['burst', 'beam', 'wave'], false),
  29: P(['holy', 'steel'], 'fists', ['fists', 'dashslash', 'fists']), 30: P(['steel', 'wind'], 'dashslash', ['combo', 'dashslash', 'spin']), 31: P(['thunder', 'fire', 'ice'], 'dashslash', ['combo', 'dashslash', 'burst']),
  32: P(['dark', 'ultima'], 'wave', ['burst', 'wave', 'beam']), 33: P(['holy', 'wind'], 'pillar', ['burst', 'beam', 'wave'], false),
};
/** explicit titles (normalised: lower case letters / digits / single spaces): [recipe, element]. Everything else goes through the keywords. */
export const TITLES = {
  11: { 'flood': ['wave', 'water'], 'tornado': ['burst', 'wind'], 'ultima': ['pillar', 'ultima'] },
  16: { 'apocalypse': ['pillar', 'dark'], 'hell s judgement': ['pillar', 'holy'], 'shockwave pulsar': ['wave', 'ultima'], 'time compression': ['pillar', 'ultima'], 'sorceress heart': ['burst', 'dark'] },
  31: { 'lightning strike': ['dashslash', 'thunder'], 'razor gale': ['spin', 'wind'], 'crushing blow': ['dive', 'steel'], 'ruinblade': ['combo', 'steel'], 'ruin blade': ['combo', 'steel'] },
  24: { 'dragon s fang': ['thrust', 'wind'], 'sky rave': ['dive', 'wind'] },
  13: { 'omnislash': ['combo', 'steel'], 'climhazzard': ['dive', 'steel'], 'blade beam': ['beam', 'steel'], 'braver': ['dive', 'steel'], 'cross slash': ['combo', 'steel'] },
  14: { 'octaslash': ['combo', 'dark'], 'shadow flare': ['burst', 'dark'], 'heartless angel': ['dashslash', 'dark'], 'scintilla': ['burst', 'flare'] },
  15: { 'rough divide': ['dashslash', 'steel'], 'fated circle': ['spin', 'steel'], 'revolver drive': ['thrust', 'steel'], 'blasting zone': ['burst', 'fire'] },
  26: { 'final heaven': ['fists', 'fire'], 'somersault': ['dive', 'steel'], 'dolphin blow': ['dive', 'water'], 'meteor strike': ['dive', 'earth'] },
  17: { 'free energy': ['burst', 'thunder'], 'solution 9': ['thrust', 'steel'], 'grand lethal': ['combo', 'steel'], 'shift break': ['dashslash', 'steel'] },
  19: { 'blitz ace': ['burst', 'water'], 'energy rain': ['rain', 'water'], 'slice dice': ['combo', 'water'], 'sonic buster': ['dashslash', 'wind'] },
  12: { 'hyperdrive': ['beam', 'flare'], 'graviga': ['burst', 'dark'], 'havoc wing': ['pillar', 'flare'], 'forsaken': ['pillar', 'flare'] },
  18: { 'flare star': ['burst', 'flare'], 'ultima': ['pillar', 'ultima'], 'holy': ['pillar', 'holy'], 'wheel of fortune': ['burst', 'dark'] },
  8: { 'meteor': ['rain', 'earth'], 'lunar twilight': ['beam', 'dark'], 'black fang': ['wave', 'dark'] },
  10: { 'grand cross': ['pillar', 'holy'], 'gigantomachia': ['wave', 'dark'], 'maelstrom': ['spin', 'dark'], 'almagest': ['pillar', 'ultima'] },
  29: { 'nullifying dance': ['fists', 'holy'], 'knuckle kick': ['fists', 'steel'], 'hundred fists': ['fists', 'fire'] },
};
const norm = (s) => String(s || '').toLowerCase().replace(/[^a-z0-9]+/g, ' ').trim();
const hashI = (n) => ((n * 2654435761) >>> 0);
const pickEl = (words, prof, salt) => { for (const [re, el] of ELEM_WORDS) if (re.test(words)) return el; const l = prof ? prof.el : ['steel']; return l[salt % l.length]; };

/** recipe for an HP attack: character + title (+ the attack script id as a tie breaker). Returns { name, el, steps }. */
export function recipeForHp(charId, title, script = 0) {
  const words = norm(title), prof = PROFILES[charId] || P(['steel'], 'burst', ['combo']), ex = TITLES[charId] && TITLES[charId][words];
  let kind, el;
  if (ex) { kind = ex[0]; el = ex[1]; }
  else {
    el = pickEl(words, prof, script); kind = null;
    for (const [re, k] of TYPE_WORDS) if (re.test(words)) { kind = k; break; }
    if (!kind) kind = prof.hp;
    if (kind === 'combo' && prof.melee === false) kind = 'burst';
  }
  return { name: words, el, kind, steps: RECIPES[kind](el) };
}
/** recipe for a BRV attack: character profile cycled by the script id (every character has a main BRV set by element / type) */
export function recipeForBrv(charId, script) {   // script: an attack script (isAttackScript); 100-399 only exist in mock streams
  const prof = PROFILES[charId] || P(['steel'], 'burst', ['combo']);
  const group = script >= 10000 ? script - 10000 : script, h = hashI(group * 7 + charId);
  const el = prof.el[h % prof.el.length];
  let kind;
  if (script < 10000) kind = prof.melee === false ? 'burst' : 'light';   // ground / air combo strings: one light hit each
  else kind = prof.brv[h % prof.brv.length];
  const steps = kind === 'light' && prof.melee === false ? [S('burst', 4, 8, { r: .8, at: 'tgt', el }), S('ring', 6, 8, { r: .7, at: 'tgt', bb: true, el })] : RECIPES[kind](el);
  return { name: 'brv', el, kind, steps };
}
export { isAttackScript, isHpScript };   // the one shared classifier (protocol.js): real streams 10000-19999, mock streams also 100-399
export const stepEnd = (steps) => steps.reduce((m, s) => Math.max(m, s.t + s.d), 0);

/* ---------------------------------------------------------------- the player */
const flat = (a, b) => Math.hypot(b.x - a.x, b.z - a.z);
export class MoveFxPlayer {
  constructor(match) { this.match = match; this.st = match.fighters.map(() => ({ script: -1, lastMt: 0, inst: null })); this.imp = []; this.lastT = -1; this.hpq = []; }
  reset() { this.st.forEach((s) => { s.script = -1; s.inst = null; }); this.imp.length = 0; this.hpq.length = 0; }
  /** an hpMove event: replaces the recipe of a just-started HP attack, or waits for the attack script */
  hpMove(e, sample) {
    const f = this.match.fighters[e.src]; if (!f) return; const st = this.st[e.src]; if (!st) return;
    const inst = st.inst;
    if (inst && inst.hp && (!sample || sample.t - inst.t0 < 1.2)) { Object.assign(inst, { rec: recipeForHp(f.charId, e.name, inst.script), titled: true }); return; }
    this.hpq = this.hpq.filter((q) => q.src !== e.src); this.hpq.push({ src: e.src, name: e.name, t: sample ? sample.t : 0 });
  }
  /** impact burst during an EX Burst (time based: sample time) */
  impact(dst, src, el, big, t) { this.imp.push({ dst, src, el, big, t0: t }); if (this.imp.length > 12) this.imp.shift(); }
  /** one frame: sample (fighters with script / mt / x y z yaw target), a position callback (scene coordinates), level 'full'|'calm'|'off'. skip(i): the disc's own effects show fighter i. Returns primitives. */
  frame(s, posOf, level = 'full', recentHp = null, skip = null) {
    const out = []; if (level === 'off' || !s) return out;
    if (this.lastT >= 0 && (s.t < this.lastT - 0.05 || s.t > this.lastT + 1.5)) { this.reset(); }
    this.lastT = s.t;
    const projOwner = new Set(); for (const e of s.ents || []) if ((e.kind === 1 || e.kind === 2) && e.owner >= 0) projOwner.add(e.owner);
    s.fighters.forEach((f, i) => {
      const m = this.match.fighters[i]; if (!m) return; const st = this.st[i] || (this.st[i] = { script: -1, lastMt: 0, inst: null });   // (a fighter can join a live match)
      if (f.out || f.ko || s.cine) { st.script = f.script; st.inst = null; return; }
      if (f.script !== st.script || (st.inst && f.mt < st.lastMt - 3)) {
        st.script = f.script; st.inst = null;
        const real = isRealStream(f), kind = attackKind(f.script, real);
        if (kind) {
          let rec, titled = false;
          if (kind === 'hp') {
            const q = this.hpq.findIndex((x) => x.src === i && s.t - x.t < 1.6);
            let name = q >= 0 ? this.hpq[q].name : null; if (q >= 0) this.hpq.splice(q, 1);
            if (!name && recentHp && f.mt > 3) name = recentHp(i, s.t);
            rec = recipeForHp(m.charId, name || '', f.script); titled = !!name;
          } else rec = recipeForBrv(m.charId, f.script);
          st.inst = { script: f.script, rec, titled, t0: s.t, hp: kind === 'hp' };
        }
      }
      st.lastMt = f.mt;
      const inst = st.inst; if (!inst || (skip && skip(i))) return;
      const fr = f.mt; if (fr > stepEnd(inst.rec.steps) + 4) return;
      this.emit(out, inst.rec, fr, i, s, posOf, level, projOwner.has(i));
    });
    for (let k = this.imp.length - 1; k >= 0; k--) {
      const q = this.imp[k], age = s.t - q.t0; if (age < 0 || age > .6) { if (age > .6 || age < -.1) this.imp.splice(k, 1); continue; }
      const T = posOf(q.dst); if (!T) continue; const p = age / .6, el = EL[q.el] || EL.steel;
      out.push({ k: 'ring', x: T.x, y: T.y + 1, z: T.z, r: (q.big ? 1.9 : 1.1) * (.4 + p), p, a: (1 - p) * .55, bb: true, col: el.col, core: el.core, calm: level === 'calm' });
      out.push({ k: 'glow', x: T.x, y: T.y + 1, z: T.z, r: (q.big ? 1.3 : .8) * (.6 + p * .5), p, a: (1 - p) * .5, col: el.col, core: el.core });
    }
    return out;
  }
  emit(out, rec, fr, i, s, posOf, level, hasProj) {
    const A = posOf(i); if (!A) return; const f = s.fighters[i], yaw = f.yaw, fx = Math.sin(yaw), fz = Math.cos(yaw), calm = level === 'calm';
    const tg = s.fighters[f.target], hasT = tg && !tg.out && !tg.ko && f.target !== i && flat(f, tg) < 40, TP = hasT ? posOf(f.target) : null;
    const T = TP || { x: A.x + fx * 5, y: A.y, z: A.z + fz * 5 };
    for (const st of rec.steps) {
      if (fr < st.t || fr > st.t + st.d) continue;
      if (hasProj && (st.k === 'beam' || st.k === 'pillar' || st.k === 'burst')) continue;   // the move spawns its own object: it has its own look
      const p = (fr - st.t) / st.d, el = EL[st.el || rec.el] || EL.steel, base = { p, col: el.col, core: el.core, el: st.el || rec.el, calm }, env = Math.sin(Math.PI * p);
      const at = st.at === 'tgt' ? T : A, tgtOk = st.at !== 'tgt' || !!TP || true;
      switch (st.k) {
        case 'slash': if (!calm) out.push({ ...base, k: 'arc', x: A.x + fx * 1.05, y: A.y + 1.1, z: A.z + fz * 1.05, yaw, r: st.r || 1.2, tilt: (st.tilt || 0) * rad, sweep: st.sweep || 1.2, a: env * .8 }); else out.push({ ...base, k: 'glow', x: T.x, y: T.y + 1, z: T.z, r: .7, a: env * .35 }); break;
        case 'dash': if (!calm) for (let n = 0; n < 5; n++) { const off = (n - 2) * .22, ly = A.y + .5 + (n % 3) * .45; out.push({ ...base, k: 'streak', x: A.x - fx * .4 + fz * off, y: ly, z: A.z - fz * .4 - fx * off, yaw, len: (st.len || 4) * (.55 + ((n * 37) % 10) / 22), a: (1 - p) * .55 }); } break;
        case 'ring': out.push({ ...base, k: 'ring', x: at.x, y: at.y + (st.bb ? 1 : .08), z: at.z, r: (st.r || 1) * (calm ? 1 : .35 + p * .9), bb: !!st.bb, a: (1 - p) * .6 }); break;
        case 'wave': out.push({ ...base, k: 'ring', x: at.x, y: at.y + .08, z: at.z, r: calm ? (st.r || 4) * .6 : 1 + (st.r || 4) * p, bb: false, a: (1 - p) * .5 }); break;
        case 'beam': { const a0 = { x: A.x + fx * .8, y: A.y + 1.2, z: A.z + fz * .8 }, d = Math.min(st.len || 99, Math.max(2, flat(A, T))), reach = Math.min(1, p * 3.2);
          out.push({ ...base, k: 'beam', x: a0.x, y: a0.y, z: a0.z, x1: a0.x + (T.x - A.x) / Math.max(.01, flat(A, T)) * d * reach, y1: (hasT ? T.y + 1 : A.y + 1.2) * (reach > .99 ? 1 : 1) , z1: a0.z + (T.z - A.z) / Math.max(.01, flat(A, T)) * d * reach, w: st.w || .28, a: (1 - Math.max(0, p - .55) / .45) * .7 }); break; }
        case 'pillar': out.push({ ...base, k: 'pillar', x: T.x, y: T.y, z: T.z, r: st.r || 1, h: st.h || 8, a: env * .5 }); break;
        case 'burst': { const r = (st.r || 1) * (.6 + p * .6); out.push({ ...base, k: 'glow', x: at.x, y: at.y + 1, z: at.z, r, a: env * .55 }); out.push({ ...base, k: accentOf(st.el || rec.el), x: at.x, y: at.y, z: at.z, r: r * 1.15, a: env * .8, seed: i * 7 + (st.t | 0) }); break; }
        case 'charge': out.push({ ...base, k: calm ? 'glow' : 'swirl', x: A.x, y: A.y, z: A.z, r: st.r || .9, a: env * .6 }); break;
      }
      void tgtOk;
    }
  }
}
export const accentOf = (el) => ({ fire: 'flame', flare: 'flame', ice: 'shards', earth: 'shards', thunder: 'bolt', dark: 'void', holy: 'cross', steel: 'cross', ultima: 'cross', wind: 'swirl', water: 'swirl' }[el] || 'cross');

/** the element a character is themed by (EX Burst impacts, auras) */
export const charElement = (id) => (PROFILES[id] ? PROFILES[id].el[0] : 'steel');
