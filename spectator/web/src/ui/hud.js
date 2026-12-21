// Battle HUD: crystal gauges and plates in the game's style. Pure DOM, updated every frame from a session sample.
import { h, fmtNum, fmtClock } from './dom.js';
import { charName, fighterColor, modeName, stageName } from '../protocol.js';
import { monogram, playerLabel } from './common.js';
import { playerBits } from '../art.js';
import { refreshIcons } from '../charicon.js';

/* One fighter's panel, drawn once and mirrored by CSS for the right-hand team (the markup is identical, `.mirror` only flips the order and the fill direction):
 *   [EX tube, vertical, fills bottom to top] [face + name / BRV number (BREAK sits over it) / HP number + thin segmented bar with a damage trail]
 * Lethal BRV (>= the HP of the lock target, or the nearest foe) turns the number purple and glowing, as the retail big panel. */
class Plate {  // (colour accent: see fighterColor)
  constructor(f, i, compact, mirror, accent) {
    this.accent = accent; this.f = f; this.i = i; this.compact = compact; this.shown = { hp: f.hpMax, brv: f.brvMax * 0.7, ex: 0 }; this.trailHp = f.hpMax; this.last = {};
    this.exFill = h('i', { class: 'rp-exfill' }); this.exEl = h('div', { class: 'rp-ex', role: 'img', 'aria-label': 'EX gauge' }, this.exFill);
    this.hpFill = h('i', { class: 'rp-hpfill' }); this.hpTrail = h('i', { class: 'rp-hptrail' });
    this.hpBar = h('div', { class: 'rp-bar' }, this.hpTrail, this.hpFill, h('i', { class: 'rp-frame' }));
    this.hpNum = h('b', { class: 'num hp-num' }, fmtNum(f.hpMax)); this.brvNum = h('b', { class: 'num brv-num' }, '0'); this.breakTag = h('span', { class: 'rp-break' }, 'BREAK');
    this.asFill = [h('b'), h('b')]; this.asDots = h('span', { class: 'assist', title: 'Assist gauge' }, h('i', { class: 'seg a1' }, this.asFill[0]), h('i', { class: 'seg a2' }, this.asFill[1]));
    this.flag = h('span', { class: 'fp-flag' });
    this.reserve = h('div', { class: 'reserve' }); this.ch = f.charId;
    this.baseCls = 'rp' + (mirror ? ' mirror' : '') + (compact ? ' compact' : '');
    this.el = h('div', { class: this.baseCls, style: { '--tc': this.accent || '#7fd8ff' }, 'data-slot': i, role: 'group', 'aria-label': `${charName(f.charId)}, ${playerLabel(f)}` },
      this.exEl,
      h('div', { class: 'rp-main' },
        h('div', { class: 'rp-head fp-id' }, this.mono = monogram(f), h('div', { class: 'fp-names' }, this.nameB = h('b', null, charName(f.charId)), h('small', null, ...(f.human && f.player ? playerBits(f) : ['CPU']))), this.flag),
        h('div', { class: 'rp-brv fp-brv' }, this.brvNum, this.breakTag),
        h('div', { class: 'rp-hp fp-hp' }, this.hpNum, h('small', { class: 'max' }, '/ ' + fmtNum(f.hpMax)), this.hpBar, this.asDots), this.reserve));
  }
  /** `lethal`: this fighter's BRV would KO its target with an HP attack */
  update(s, dt, lethal) {
    const f = this.f, k = Math.min(1, dt * 10);
    if (f.charId !== this.ch) {   // a tag-in / replacement put another character in this slot (session.syncChars): name, face, aria label and the bar scale follow
      this.ch = f.charId; this.nameB.textContent = charName(f.charId); this.mono.dataset.char = f.charId; refreshIcons();   // (the face badge repaints for the new character)
      this.el.setAttribute('aria-label', `${charName(f.charId)}, ${playerLabel(f)}`); this.el.dataset.char = f.charId; this.trailHp = Math.min(this.trailHp, f.hpMax);
      this.el.querySelector('.max').textContent = '/ ' + fmtNum(f.hpMax);
    }
    this.shown.hp += (s.hp - this.shown.hp) * k; this.shown.brv += (s.brv - this.shown.brv) * k; this.shown.ex += (s.ex - this.shown.ex) * k;
    if (this.trailHp > this.shown.hp) this.trailHp = Math.max(this.shown.hp, this.trailHp - f.hpMax * dt * 0.18); else this.trailHp = this.shown.hp;
    const pct = (v, m) => Math.max(0, Math.min(1, v / m)), hk = pct(this.shown.hp, f.hpMax);
    this.hpFill.style.transform = `scaleX(${hk})`; this.hpTrail.style.transform = `scaleX(${pct(this.trailHp, f.hpMax)})`;
    const hc = hk > 0.5 ? 'g' : hk > 0.25 ? 'y' : 'r'; if (hc !== this.last.hc) { this.hpBar.dataset.c = hc; this.last.hc = hc; }
    const exfull = !s.exMode && s.ex >= 0.995, exk = s.exMode ? 1 : pct(this.shown.ex, 1);
    this.exFill.style.transform = `scaleY(${exk})`; this.exEl.classList.toggle('full', exfull); this.exEl.classList.toggle('mode', !!s.exMode);
    const hp = Math.round(this.shown.hp), br = Math.round(this.shown.brv);
    if (hp !== this.last.hp) { this.hpNum.textContent = fmtNum(hp); this.last.hp = hp; }
    if (br !== this.last.br) { this.brvNum.textContent = fmtNum(br); this.last.br = br; }
    const out = s.out && !s.hidden, broken = !!s.broken && !s.out && !s.ko, leth = !!lethal && !broken && !s.ko && !s.out && br > 0;
    const cls = [s.ko ? 'ko' : '', out ? 'out' : '', s.exMode ? 'exmode' : '', broken ? 'broken' : '', leth ? 'lethal' : '', this.shown.brv > f.brvMax ? 'over' : ''].join(' ');
    if (cls !== this.last.cls) { this.el.className = this.baseCls + ' ' + cls; this.last.cls = cls; }
    this.asDots.style.visibility = s.assist < 0 ? 'hidden' : ''; { const a = Math.max(0, s.assist) * 2; this.asFill[0].style.transform = `scaleX(${Math.min(1, a)})`; this.asFill[1].style.transform = `scaleX(${Math.max(0, Math.min(1, a - 1))})`; } this.asDots.classList.toggle('ready', s.assist >= 1);
    const fl = s.ko ? 'K.O.' : out ? 'Reserve' : s.exMode ? 'EX' : '';
    if (fl !== this.last.fl) { this.flag.textContent = fl; this.last.fl = fl; }
  }
}

export class Hud {
  constructor(match) {
    this.match = match; this.plates = match.fighters.map((f, i) => new Plate(f, i, match.fighters.length > 4, match.teams.length === 2 && f.team === 1, fighterColor(match, f)));
    this.clock = h('div', { class: 'hud-clock', role: 'timer', 'aria-label': match.limit ? 'Time left' : 'Time elapsed' }, h('b', null, '0:00'));
    this.sbrvNum = h('b', null, '0'); this.sbrv = h('div', { class: 'hud-sbrv', hidden: true, 'aria-label': 'Stage BRV' }, h('small', null, 'STAGE BRV'), this.sbrvNum);   // the stage's BRV pool (centre top, under the timer); shown when the stream carries it
    this.el = h('div', { class: 'hud' });
    const teams = match.teams.length;
    // clock + stage BRV share one block (BRV directly under the clock, never over a card). Two teams: left / right
    // columns, the block top centre. 3+ teams (FFA): one top row `[first half of the cards] [clock block] [second
    // half]`, so the cards never run under the clock block.
    this.mid = h('div', { class: 'hud-mid' }, this.clock, this.sbrv);
    this.cols = [];
    if (teams === 2) {
      for (const t of [0, 1]) { const c = h('div', { class: 'hud-col t' + t }); this.cols.push(c); this.el.append(c); }
      match.fighters.forEach((f, i) => this.cols[f.team].append(this.plates[i].el));
      this.el.append(this.mid);
    } else {
      const n = match.fighters.length, half = Math.ceil(n / 2);
      this.top = h('div', { class: 'hud-top' });
      for (const t of [0, 1]) { const c = h('div', { class: 'hud-col t' + t }); c.style.setProperty('--n', t ? n - half : half); this.cols.push(c); }
      this.plates.forEach((p, i) => this.cols[i < half ? 0 : 1].append(p.el));
      this.top.append(this.cols[0], this.mid, this.cols[1]); this.el.classList.add('hud-ffa'); this.el.append(this.top);
    }
    this.el.dataset.teams = teams;
  }
  update(sample, dt) {
    if (!sample) return;
    const sec = String(sample.timer);
    if (sec !== this._timer) { this.clock.firstChild.textContent = fmtClock(sample.timer); this._timer = sec; this.clock.classList.toggle('low', !!this.match.limit && sample.timer <= 30); }
    { const sb = (sample.ents || []).find((e) => e.kind === 7), v = sb ? sb.type : -1; if (v !== this._sb) { this._sb = v; this.sbrv.hidden = v < 0; if (v >= 0) this.sbrvNum.textContent = fmtNum(v); } }
    // within a team, only the active member shows full; others collapse to a thin chip
    const activeByTeam = new Map();
    this.plates.forEach((p, i) => { const s = sample.fighters[i]; p.update(s, dt, this.lethal(sample, i)); if (!s.out && !s.ko) activeByTeam.set(p.f.team, i); });
    this.plates.forEach((p, i) => { const s = sample.fighters[i]; const sameTeam = this.match.fighters.filter((f) => f.team === p.f.team).length > 1; p.el.classList.toggle('chip', sameTeam && s.out && !s.hidden && !s.ko); p.el.classList.toggle('gone', sameTeam && s.ko && activeByTeam.has(p.f.team) && activeByTeam.get(p.f.team) !== i); });
  }
  /** BRV >= the HP of the fighter's lock target (the published lock-on), else of its nearest living foe: an HP attack would KO */
  lethal(sample, i) {
    const F = sample.fighters, m = this.match.fighters, s = F[i]; if (!s || s.out || s.ko || s.brv <= 0) return false;
    let t = s.target >= 0 ? F[s.target] : null; const ok = (o, j) => o && !o.out && !o.ko && m[j] && m[j].team !== m[i].team;
    if (!ok(t, s.target)) { t = null; let bd = 1e12; F.forEach((o, j) => { if (j !== i && ok(o, j)) { const d = (o.x - s.x) ** 2 + (o.z - s.z) ** 2; if (d < bd) { bd = d; t = o; } } }); }
    return !!t && s.brv >= t.hp && t.hp > 0;
  }
  flash(slot, cls) { const p = this.plates[slot]; if (!p) return; p.el.classList.remove(cls); void p.el.offsetWidth; p.el.classList.add(cls); setTimeout(() => p.el.classList.remove(cls), 900); }
}
