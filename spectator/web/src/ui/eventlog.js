// Live / replay event log under the match viewer: LogModel turns session events into entries (pure, no DOM); EventLog
// is the panel. Hits, KOs and most entries are exact stream events; the HP move name is inferred by pairing the
// attacker's hpMove banner (<= 8 s earlier) with its HP hit, and "chase ends" is inferred.
import { h, fmtNum } from './dom.js';
import { charName, fighterColor } from '../protocol.js';
import { playerLabel, faceIcon } from './common.js';
import { playerBits } from '../art.js';
import { charAt } from '../chartrack.js';
import { SUMMONS } from '../fx/engine.js';

export const CATS = [['all', 'All'], ['hp', 'HP'], ['brv', 'BRV'], ['break', 'Breaks+KO'], ['ex', 'EX'], ['assist', 'Assist']];
const MERGE_BRV = 0.8, MERGE_HP = 0.6, MOVE_WINDOW = 8, BRV_MOVE_WINDOW = 3, CHASE_TIMEOUT = 5;
// the same stream event twice (old replays / saved files / a publisher resend): same kind + fighters within this many seconds is one row
const DUP_WINDOW = { exOn: 0.5, exOff: 0.5, exBurst: 1, exBurstEnd: 1, exCore: 0.5, assist: 0.5, summon: 0.5, tagIn: 0.5, ko: 3, brvBreak: 1, chase: 1.5, wallRush: 1, end: 5 };
const dupKey = (e) => `${e.k}|${e.src ?? ''}|${e.dst ?? ''}`;

export const fmtStamp = (s) => { s = Math.max(0, s); const m = Math.floor(s / 60), r = s - m * 60; return `${m}:${(Math.floor(r * 10) / 10).toFixed(1).padStart(4, '0')}`; };

/** Builds entries { t, kind, cat, src, dst, parts:[{t, amount}], move, text:[...] } from session events, incrementally (sync() may be called every frame). */
export class LogModel {
  constructor(match) { this.match = match; this.reset(); }
  reset() { this.n = 0; this.entries = []; this.moves = {}; this.bmoves = {}; this.seen = new Map(); this.seenHits = new Set(); this.chase = null; this.src = null; this.streamEnds = false; }
  valid(i) { return i != null && i >= 0 && i < this.match.fighters.length; }
  sync(eventLog, nowT) {
    if (this.src !== eventLog || eventLog.length < this.n) { this.reset(); this.src = eventLog; }
    if (!this.n && !this.streamEnds) this.streamEnds = eventLog.some((e) => e.k === 'chaseEnd');   // a stream with real chase ends: nothing is inferred
    while (this.n < eventLog.length) this.add(eventLog[this.n++]);
    if (nowT != null) this.chaseTimeout(nowT);
    return this.entries;
  }
  push(en) { this.entries.push(en); return en; }
  chaseTimeout(t) { const c = this.chase; if (c && !this.streamEnds && t - c.t >= CHASE_TIMEOUT) { this.push({ t: c.t + CHASE_TIMEOUT, kind: 'chaseEnd', cat: 'other', src: c.a, dst: c.b }); this.chase = null; } }
  /** true when the same event (kind + fighters) was already logged a moment ago */
  isDup(e) {
    if (e.k === 'hit') {   // a stream resend: the identical hit (same tick, fighters, amount) twice is one hit; (real multi-hit attacks have distinct ticks)
      const key = `hit|${e.kind}|${e.src}|${e.dst}|${e.amount}|${e.t}`; if (this.seenHits.has(key)) return true;
      this.seenHits.add(key); if (this.seenHits.size > 400) this.seenHits.delete(this.seenHits.values().next().value); return false;
    }
    const w = DUP_WINDOW[e.k]; if (!w) return false;
    const key = dupKey(e), t0 = this.seen.get(key);
    this.seen.set(key, e.t);
    return t0 != null && e.t - t0 >= 0 && e.t - t0 < w;
  }
  add(e) {
    this.chaseTimeout(e.t);
    if (this.isDup(e)) return;
    switch (e.k) {
      case 'hpMove': if (this.valid(e.src) && e.name) this.moves[e.src] = { name: e.name, t: e.t }; break;
      case 'brvMove': if (this.valid(e.src) && e.name) this.bmoves[e.src] = { name: e.name, t: e.t, type: e.type | 0 }; break;
      case 'hit': {
        if (!this.valid(e.dst)) break;
        const hp = e.kind === 'hp', kind = hp ? 'hp' : 'brv', win = hp ? MERGE_HP : MERGE_BRV;
        const prev = this.recent(kind, e.src, e.dst, e.t, win);
        if (prev) { prev.parts.push({ t: e.t, amount: e.amount || 0 }); if (prev.src < 0 && this.valid(e.src)) prev.src = e.src; if (!prev.move) prev.move = this.moveFor(hp, e); }
        else this.push({ t: e.t, kind, cat: kind, src: this.valid(e.src) ? e.src : -1, dst: e.dst, parts: [{ t: e.t, amount: e.amount || 0 }], move: this.moveFor(hp, e) });
        const c = this.chase; if (c && !this.streamEnds && c.a === e.src && c.b === e.dst && e.t > c.t) { this.push({ t: e.t, kind: 'chaseEnd', cat: 'other', src: c.a, dst: c.b, hit: true }); this.chase = null; }
        break;
      }
      case 'brvBreak': this.push({ t: e.t, kind: 'break', cat: 'break', src: this.valid(e.src) ? e.src : -1, dst: e.dst, amount: e.amount || 0 }); break;
      case 'ko':
        this.push({ t: e.t, kind: 'ko', cat: 'break', src: this.valid(e.src) ? e.src : -1, dst: e.dst });
        if (e.multi) this.push({ t: e.t, kind: 'multiko', cat: 'break', src: e.multi.att, dst: e.dst, victims: e.multi.victims.slice(), n: e.multi.n, title: e.multi.title, tier: e.multi.tier });   // one summary row after the KO rows (fx/multiko.js)
        break;
      case 'exOn': this.push({ t: e.t, kind: 'exOn', cat: 'ex', src: e.src }); break;
      case 'exOff': this.push({ t: e.t, kind: 'exOff', cat: 'ex', src: e.src }); break;
      case 'exBurst': this.push({ t: e.t, kind: 'exBurst', cat: 'ex', src: e.src, dst: this.valid(e.dst) ? e.dst : -1 }); break;
      case 'exBurstEnd': this.push({ t: e.t, kind: 'exBurstEnd', cat: 'ex', src: e.src, done: !!e.done }); break;
      case 'exCore': this.push({ t: e.t, kind: 'exCore', cat: 'ex', src: e.src }); break;
      case 'assist': this.push({ t: e.t, kind: 'assist', cat: 'assist', src: e.src, assistChar: e.assistChar }); break;
      case 'summon': this.push({ t: e.t, kind: 'summon', cat: 'assist', src: e.src, summon: e.summon || 0 }); break;
      case 'tagIn': this.push({ t: e.t, kind: 'tagIn', cat: 'other', src: e.src, dst: this.valid(e.dst) ? e.dst : -1, charFrom: e.charFrom || 0 }); break;
      case 'wallRush': this.push({ t: e.t, kind: 'wall', cat: 'other', src: e.src, dst: e.dst }); break;
      case 'chase': {   // one row per chase: a repeat for the same pair while it is still running (older clients re-sent it every 0.2-0.4 s) only keeps it alive
        const c = this.chase; if (c && c.a === e.src && c.b === e.dst && e.t - c.t < CHASE_TIMEOUT) { c.t = e.t; break; }
        if (c && this.streamEnds) this.push({ t: e.t, kind: 'chaseEnd', cat: 'other', src: c.a, dst: c.b, why: 3 });   // (another chase starts: the earlier one is over)
        this.push({ t: e.t, kind: 'chase', cat: 'other', src: e.src, dst: e.dst }); this.chase = { a: e.src, b: e.dst, t: e.t }; break;
      }
      case 'chaseEnd': { this.streamEnds = true; const c = this.chase; if (c && c.a === e.src && c.b === e.dst) { this.push({ t: e.t, kind: 'chaseEnd', cat: 'other', src: c.a, dst: c.b, why: e.why | 0 }); this.chase = null; } break; }
      case 'end': this.push({ t: e.t, kind: 'end', cat: 'break', winner: e.winner }); break;
      default: break;
    }
  }
  /** the move name for a hit: HP = the attacker's banner title (<= 8 s before), else its attack-start event of type HP; BRV = its latest brave attack start (<= 3 s before) */
  moveFor(hp, e) {
    if (!this.valid(e.src)) return '';
    const ok = (m, w) => m && e.t >= m.t && e.t - m.t <= w;
    if (hp) { const mv = this.moves[e.src], bm = this.bmoves[e.src]; return ok(mv, MOVE_WINDOW) ? mv.name : ok(bm, MOVE_WINDOW) && bm.type === 1 ? bm.name : ''; }
    const bm = this.bmoves[e.src]; return ok(bm, BRV_MOVE_WINDOW) && bm.type !== 1 ? bm.name : '';
  }
  recent(kind, src, dst, t, win) {
    for (let i = this.entries.length - 1; i >= 0 && i >= this.entries.length - 6; i--) {
      const x = this.entries[i]; if (x.kind !== kind) continue;
      const lt = x.parts[x.parts.length - 1].t; if (t - lt > win) return null;
      // HP: the stages of one attack land on the same victim; the attacker of a later stage may be missing or guessed, so the victim decides
      if (x.dst === dst && (kind === 'hp' || x.src === (this.valid(src) ? src : -1))) return x;
    }
    return null;
  }
}

/** amount shown for an entry at clock time t (merged hits count up as the clock reaches each part) */
export function entryAmount(en, t) { let a = 0, n = 0; for (const p of en.parts) if (p.t <= t) { a += p.amount; n++; } return { amount: a, n }; }
export function visibleCount(entries, t) { let lo = 0, hi = entries.length; while (lo < hi) { const m = (lo + hi) >> 1; if (entries[m].t <= t) lo = m + 1; else hi = m; } return lo; }

export class EventLog {
  constructor({ match, session, getMode, cap = 200 }) {
    this.match = match; this.session = session; this.getMode = getMode; this.cap = cap; this.model = new LogModel(match);
    this.filter = 'all'; this.shown = 0; this.rows = []; this.sig = ''; this.nowT = -1;
    this.list = h('ol', { class: 'lg-list', 'aria-label': 'Match event log', tabindex: '0' });
    this.chips = h('div', { class: 'lg-chips', role: 'group', 'aria-label': 'Log filter' }, CATS.map(([k, l]) => h('button', { class: 'lg-chip', type: 'button', 'data-f': k, 'aria-pressed': String(k === 'all'), onclick: () => this.setFilter(k) }, l)));
    this.count = h('span', { class: 'lg-count' }, '0');
    this.toggle = h('button', { class: 'lg-toggle', type: 'button', 'aria-expanded': 'true', 'aria-controls': 'lg-body', onclick: () => this.setOpen(!this.open) }, h('span', { class: 'lg-title' }, 'Match log'), this.count, h('i', { class: 'lg-caret', 'aria-hidden': 'true' }));
    this.body = h('div', { class: 'lg-body', id: 'lg-body' }, this.chips, this.list);
    this.empty = h('li', { class: 'lg-empty' }, 'Nothing yet. Attacks, breaks and KOs show up here.');
    this.el = h('section', { class: 'plate lg', 'data-filter': 'all', 'aria-label': 'Match log' }, h('div', { class: 'plate-in lg-in' }, this.toggle, this.body));
    this.open = true; this.autoCollapsed = false;
    this.list.addEventListener('click', (ev) => { const li = ev.target.closest('.lg-row'); if (li && this.getMode() === 'replay' && li.dataset.t) this.session.seek(+li.dataset.t - 1); });
    this.list.addEventListener('keydown', (ev) => { if (ev.key === 'Enter' || ev.key === ' ') { const li = ev.target.closest('.lg-row'); if (li && this.getMode() === 'replay') { ev.preventDefault(); this.session.seek(+li.dataset.t - 1); } } });
    this.applyViewport();
  }
  /** phones: start collapsed (once); the user's own toggle wins afterwards */
  applyViewport() { const narrow = matchMedia('(max-width: 700px)').matches; if (narrow && !this.autoCollapsed && !this.userSet) { this.autoCollapsed = true; this.setOpen(false, true); } }
  setOpen(o, auto) { this.open = o; if (!auto) this.userSet = true; this.body.hidden = !o; this.el.classList.toggle('collapsed', !o); this.toggle.setAttribute('aria-expanded', String(o)); }
  setFilter(k) {
    this.filter = k; this.el.dataset.filter = k;
    this.chips.querySelectorAll('.lg-chip').forEach((b) => b.setAttribute('aria-pressed', String(b.dataset.f === k)));
    this.list.scrollTop = 0; this.rebuild();
  }
  matches(en) { return this.filter === 'all' || en.cat === this.filter; }
  name(i, t, ch) {   // the character that stood in slot i AT THE ENTRY'S TIME (a tag-in changes it later)
    const f = this.match.fighters[i]; if (!f) return h('span', { class: 'lg-n' }, '?'); const cid = ch || (t != null ? charAt(this.match, i, t).ch : f.charId) || f.charId;
    const who = f.human && f.player ? [' (', ...playerBits(f), ')'] : null;
    return h('span', { class: 'lg-who' }, faceIcon(cid, f.costume), h('b', { class: 'lg-n', style: { color: fighterColor(this.match, f) } }, charName(cid)), who ? h('small', null, ...who) : null);
  }
  teamName(team) { return this.match.fighters.filter((f) => f.team === team).map((f) => charName(f.charId)).join(' / '); }   // (the end: whoever stands there at the end)
  /** the sentence of an entry as DOM nodes */
  words(en, t) {
    const N = (i, tt) => this.name(i, tt != null ? tt : en.t), s = en.src, d = en.dst, { amount, n } = en.parts ? entryAmount(en, t) : { amount: en.amount, n: 1 };
    switch (en.kind) {
      case 'hp': return [s >= 0 ? N(s) : h('span', null, 'Something'), ' ', h('em', { class: 'lg-mv' }, en.move ? en.move : 'HP attack'), ' hits ', N(d), ' ', h('b', { class: 'lg-amt hp' }, '-' + fmtNum(amount) + ' HP'), n > 1 ? h('small', { class: 'lg-x' }, ` (${n} hits)`) : null];
      case 'brv': return [s >= 0 ? N(s) : h('span', null, 'Something'), en.move ? [' ', h('em', { class: 'lg-mv' }, en.move)] : null, ' hits ', N(d), ' ', h('b', { class: 'lg-amt brv' }, '-' + fmtNum(amount) + ' BRV'), n > 1 ? h('small', { class: 'lg-x' }, ` x${n}`) : null];
      case 'break': return [h('b', { class: 'lg-tag brk' }, 'BREAK'), ' ', s >= 0 ? [N(s), ' breaks '] : [], N(d), en.amount ? h('small', { class: 'lg-x' }, ` +${fmtNum(en.amount)} BRV`) : null];
      case 'ko': return [h('b', { class: 'lg-tag ko' }, 'K.O.'), ' ', N(d), s >= 0 ? [' falls to ', N(s)] : ' falls'];
      case 'multiko': return [N(s), ' — ', h('b', { class: 'lg-tag mk t' + en.tier }, en.title), h('small', { class: 'lg-x' }, ' ' + en.victims.map((v) => { const f = this.match.fighters[v]; return f ? charName(charAt(this.match, v, en.t).ch || f.charId) : '?'; }).join(' + '))];
      case 'exOn': return [N(s), ' enters ', h('b', { class: 'lg-tag ex' }, 'EX Mode')];
      case 'exOff': return [N(s), "'s EX Mode ends"];
      case 'exBurst': return [N(s), ' unleashes ', h('b', { class: 'lg-tag ex' }, 'EX Burst'), d >= 0 ? [' on ', N(d)] : null];
      case 'exBurstEnd': return [N(s), "'s EX Burst ", en.done ? 'lands' : 'ends'];
      case 'exCore': return [N(s), ' picks up an EX Core'];
      case 'assist': return [N(s), ' calls an ', h('b', { class: 'lg-tag as' }, 'Assist'), en.assistChar != null && en.assistChar > 0 && en.assistChar < 40 ? h('small', { class: 'lg-x' }, ' ' + charName(en.assistChar)) : null];
      case 'summon': return [N(s), ' summons ', h('b', { class: 'lg-tag sm' }, SUMMONS[(en.summon || 0) % SUMMONS.length])];
      case 'tagIn': return [N(s, en.t + 0.3), ' tags in', d >= 0 ? [' for ', N(d, en.t - 0.001)] : en.charFrom && en.charFrom !== charAt(this.match, s, en.t + 0.3).ch ? [' for ', this.name(s, null, en.charFrom)] : null];
      case 'wall': return [N(s), ' wall rush on ', N(d)];
      case 'chase': return [N(s), ' starts a ', h('b', { class: 'lg-tag ch' }, 'Chase'), ' on ', N(d)];
      case 'chaseEnd': return ['Chase ', en.hit ? 'connects' : 'ends', ' (', N(en.src), ' → ', N(en.dst), en.why === 1 ? ', K.O.' : '', ')'];
      case 'end': return [h('b', { class: 'lg-tag end' }, 'Match over'), en.winner >= 0 ? [' ', h('b', { class: 'lg-win' }, this.teamName(en.winner)), ' win'] : ' no winner'];
      default: return [en.kind];
    }
  }
  makeRow(en, t) {
    const t0 = this.session.t0, li = h('li', { class: `lg-row k-${en.kind}`, 'data-t': en.t.toFixed(3), 'data-kind': en.kind, 'data-cat': en.cat, tabindex: this.getMode() === 'replay' ? '0' : null });
    li.append(h('time', { class: 'lg-t' }, fmtStamp(en.t - t0)), h('span', { class: 'lg-msg' }, this.words(en, t).flat(5)));
    li._en = en; li._sig = this.rowSig(en, t); return li;
  }
  rowSig(en, t) { return en.parts ? entryAmount(en, t).amount + ':' + entryAmount(en, t).n : ''; }
  rebuild() {
    this.list.replaceChildren(); this.rows = []; this.shown = 0;
    const ents = this.model.entries, vis = visibleCount(ents, this.nowT), keep = [];
    for (let i = vis - 1; i >= 0 && keep.length < this.cap; i--) if (this.matches(ents[i])) keep.push(i);
    for (const i of keep) { const li = this.makeRow(ents[i], this.nowT); this.list.append(li); this.rows.push(li); }
    this.shownIdx = keep.length ? keep[0] + 1 : 0; this.visAll = vis; this.syncEmpty();
  }
  syncEmpty() { if (!this.rows.length) { if (!this.empty.isConnected) this.list.append(this.empty); } else this.empty.remove(); }
  /** call every frame with the session clock; cheap when nothing changed */
  update() {
    const s = this.session, t = s.clock; this.applyViewport();
    this.model.sync(s.eventLog, s.duration);
    const ents = this.model.entries, vis = visibleCount(ents, t);
    if (t < this.nowT - 1e-6 || vis < this.visAll || (this.visAll == null)) { this.nowT = t; this.rebuild(); this.count.textContent = String(vis); return; }
    this.nowT = t;
    if (vis > this.visAll) {   // new entries: prepend newest first, keep the reader's scroll position if scrolled away from the top
      const before = this.list.scrollHeight, top = this.list.scrollTop, add = [];
      for (let i = this.visAll; i < vis; i++) if (this.matches(ents[i])) add.push(i);
      for (const i of add) { const li = this.makeRow(ents[i], t); this.list.prepend(li); this.rows.unshift(li); }
      this.visAll = vis;
      while (this.rows.length > this.cap) this.rows.pop().remove();
      if (add.length && top > 4) this.list.scrollTop = top + (this.list.scrollHeight - before);
      this.syncEmpty();
    }
    for (let i = 0; i < Math.min(6, this.rows.length); i++) {   // merged rows grow while their parts come due
      const li = this.rows[i], en = li._en; if (!en.parts) continue;
      const sg = this.rowSig(en, t); if (sg !== li._sig) { li._sig = sg; li.querySelector('.lg-msg').replaceChildren(...this.words(en, t).flat(5).filter((x) => x != null)); }
    }
    if (this.count.textContent !== String(vis)) this.count.textContent = String(vis);
  }
  /** replay -> live-style rows are not clickable; refresh the tabindex when the mode flips (live match saved as local replay) */
  modeChanged() { this.rows.forEach((li) => { if (this.getMode() === 'replay') li.setAttribute('tabindex', '0'); else li.removeAttribute('tabindex'); }); this.el.dataset.mode = this.getMode(); }
}
