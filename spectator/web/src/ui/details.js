// Match details on the match page (refs #179): the rules and Judgement the room played with, and each fighter's build (level, ATK / DEF / HP / BRV, equipment,
// accessories, summonstone, assist) as the game sends them (spectate.cpp put_details, schema.parse_details). Names, effects and icons come from the viewer's own disc
// (gamedata.js); without one the panel shows the numbers and the item ids. Hover, focus or tap an item for its popup (name, stats, the game's help text).
import { h } from './dom.js';
import { faceIcon } from './common.js';
import { charName, fighterColor } from '../protocol.js';
import { gameData, onGameData, wireGameData, SLOT_NAMES } from '../gamedata.js';
import { isoState } from '../iso/state.js';

const JUDGE = ['None', 'Cosmos', 'Chaos', 'Double', 'Random'];
/** the 21 rule scalers (referee.md "Global rule scalers"): menu label, Official default, unit */
const RULES = [['Initial Stage Bravery', 100, '%'], ['Stage Bravery Recovery Time', 100, '%'], ['Banish Trap Damage', 100, '%'], ['Warp Damage', 100, '%'], ['Critical Hit Rate', 100, '%'],
  ['Critical Damage', 100, '%'], ['EX Core Appearance Rate', 2, ''], ['EX Core Absorption', 100, '%'], ['EX Force Absorption', 100, '%'], ['EX Mode Duration', 20, ' s'], ['Wall Rush Damage', 25, '%'],
  ['Bravery Bonus', 10, ''], ['Stage Bravery', 100, '%'], ['Assist Break Rate', 100, '%'], ['EX Break Rate', 100, '%'], ['Assist Gauge Charge (Attack)', 100, '%'], ['Assist Gauge Charge (Hit)', 100, '%'],
  ['Assist Lock Duration', 100, '%'], ['Assist Gauge Depletion Rate', 100, '%'], ['EX Damage from Assist Attack', 100, '%'], ['EX Revenge Duration', 5, ' s']];
const CORE_RATE = ['None', 'Low', 'Normal', 'High', 'Very high'];
const EMPTY = 0xFFFF;
const fmt = (n) => (n > 0 ? '+' : '') + n.toLocaleString('en-US');

export const hasDetails = (match) => !!(match.details || match.fighters.some((f) => f.build));

export class DetailsPanel {
  constructor(match) {
    this.match = match; this.open = false;
    this.toggle = h('button', { class: 'lg-toggle', type: 'button', 'aria-expanded': 'false', 'aria-controls': 'md-body', onclick: () => this.setOpen(!this.open) },
      h('span', { class: 'lg-title' }, 'Rules & builds'), h('i', { class: 'lg-caret', 'aria-hidden': 'true' }));
    this.body = h('div', { class: 'lg-body md-body', id: 'md-body', hidden: true });
    this.tip = h('div', { class: 'md-tip', role: 'tooltip', id: 'md-tip', hidden: true });
    this.el = h('section', { class: 'plate lg md collapsed', 'aria-label': 'Rules and builds' }, h('div', { class: 'plate-in lg-in' }, this.toggle, this.body), this.tip);
    wireGameData();
    this.unsub = onGameData(() => this.render());
    this.unIso = isoState.on(() => { if (this.open && !gameData()) this.render(); });
    document.addEventListener('pointerdown', this._away = (e) => { if (this.pinned && !this.tip.contains(e.target) && !e.target.closest('.md-item')) this.hideTip(true); });
    this.render();
  }
  setOpen(o) { this.open = o; this.toggle.setAttribute('aria-expanded', String(o)); this.el.classList.toggle('collapsed', !o); this.body.hidden = !o; if (!o) this.hideTip(true); }
  dispose() { this.unsub(); this.unIso(); document.removeEventListener('pointerdown', this._away); }

  render() {
    const m = this.match, gd = gameData();
    const kids = [];
    if (m.details) kids.push(this.rules(m.details));
    const built = m.fighters.filter((f) => f.build);
    if (built.length) kids.push(h('div', { class: 'md-builds' }, built.map((f) => this.fighter(f, gd))));
    if (!gd && built.length) kids.push(h('p', { class: 'md-note' }, isoState.ready ? 'Reading item names from your disc…' : 'Load your disc to see the item names, their effects and icons.'));
    this.body.replaceChildren(...kids.filter(Boolean));
  }
  rules(d) {
    const sc = d.scalers || [], changed = [];
    sc.forEach((v, i) => { const r = RULES[i]; if (r && v !== r[1]) changed.push([r[0], i === 6 ? CORE_RATE[v] || String(v) : v + r[2], i === 6 ? CORE_RATE[r[1]] : r[1] + r[2]]); });
    const all = sc.map((v, i) => RULES[i] && h('tr', { class: v !== RULES[i][1] ? 'chg' : null }, h('th', { scope: 'row' }, RULES[i][0]), h('td', null, i === 6 ? CORE_RATE[v] || String(v) : v + RULES[i][2])));
    return h('div', { class: 'md-rules' },
      h('div', { class: 'md-line' }, h('span', { class: 'md-k' }, 'Judgement'), h('b', null, JUDGE[d.judgement] || '?')),
      h('div', { class: 'md-line' }, h('span', { class: 'md-k' }, 'Rules'), changed.length ? h('b', null, `${changed.length} changed from Official`) : h('b', null, 'Official values')),
      changed.length ? h('ul', { class: 'md-chg' }, changed.map(([n, v, o]) => h('li', null, n, ': ', h('b', null, v), h('small', null, ` (Official ${o})`)))) : null,
      sc.length ? h('details', { class: 'md-all' }, h('summary', null, 'All rule values'), h('table', null, h('tbody', null, all))) : null);
  }
  fighter(f, gd) {
    const b = f.build, col = fighterColor(this.match, f);
    const stat = (k, v) => h('span', { class: 'md-stat' }, h('small', null, k), h('b', null, v.toLocaleString('en-US')));
    const equip = b.equip.map((id, s) => this.item(id === EMPTY ? null : this.equipInfo(id, s, gd), s));
    const accs = b.acc.filter((id) => id !== EMPTY).map((id) => this.item(this.accInfo(id, gd), 'acc'));
    const stone = b.stone !== EMPTY && b.stone !== 255 ? (gd && gd.stones.get(b.stone)) || `Summonstone ${b.stone}` : null;
    return h('article', { class: 'md-f', style: { '--tc': col } },
      h('header', null, faceIcon(f.charId, f.costume), h('div', null, h('b', { style: { color: col } }, charName(f.charId)), h('small', null, f.player || (f.human ? '' : 'CPU'))), h('span', { class: 'md-lv' }, 'Lv ', h('b', null, String(b.level)))),
      h('div', { class: 'md-stats' }, stat('HP', b.hp), stat('BRV', b.brv), stat('ATK', b.atk), stat('DEF', b.def)),
      h('div', { class: 'md-eq' }, equip),
      accs.length ? h('div', { class: 'md-acc' }, h('span', { class: 'md-k' }, `Accessories (${accs.length})`), h('div', { class: 'md-acc-list' }, accs)) : null,
      b.job != null ? h('div', { class: 'md-line md-job' }, h('span', { class: 'md-k' }, 'Job'), this.item(this.jobInfo(b.job, gd, false), 'job')) : null,
      b.adv_jobs && b.adv_jobs.length ? h('div', { class: 'md-line md-job' }, h('span', { class: 'md-k' }, 'Adv. jobs'), h('div', { class: 'md-acc-list' }, b.adv_jobs.map((j) => this.item(this.jobInfo(j, gd, true), 'job')))) : null,
      h('div', { class: 'md-line' }, h('span', { class: 'md-k' }, 'Summon'), h('b', null, stone || 'None')),
      h('div', { class: 'md-line' }, h('span', { class: 'md-k' }, 'Assist'), b.assist && b.assist !== 255 ? h('b', { class: 'md-assist' }, faceIcon(b.assist, b.assist_costume || 1), charName(b.assist)) : h('b', null, 'None')));
  }
  equipInfo(id, slot, gd) {
    const it = gd && gd.items.get(id);
    if (!it) return { name: `${SLOT_NAMES[slot]} #${id}`, lines: [], help: [], icon: gd && gd.icons[['weapon', 'arm', 'head', 'body'][slot]], slot: SLOT_NAMES[slot] };
    const main = ['ATK', 'DEF', 'BRV', 'HP'][it.slot] || 'ATK';   // the slot's own stat first (weapon ATK, arm DEF, head BRV, body HP)
    const lines = [['ATK', it.atk], ['DEF', it.def], ['HP', it.hp], ['BRV', it.brv]].filter(([, v]) => v).sort((a, b) => (b[0] === main) - (a[0] === main)).map(([k, v]) => `${k} ${fmt(v)}`);
    return { name: it.name, lines, help: it.help, icon: gd.icons[['weapon', 'arm', 'head', 'body'][it.slot] || 'weapon'], slot: SLOT_NAMES[slot], level: it.level };
  }
  jobInfo(j, gd, adv) {
    const jb = gd && gd.jobs && gd.jobs[j];
    return jb ? { name: jb.name, lines: [], help: jb.bonus, icon: null, slot: adv ? "Advanced job held by the team" : 'Job (party bonus)' } : { name: `Job ${j}`, lines: [], help: [], icon: null, slot: adv ? 'Advanced job' : 'Job' };
  }
  accInfo(id, gd) {
    const a = gd && gd.accs.get(id);
    if (!a) return { name: `Accessory #${id}`, lines: [], help: [], icon: null };
    return { name: a.name, lines: [], help: a.help, icon: gd.icons[a.cond ? 'cond' : 'ring'], slot: a.cond ? 'Conditional accessory' : 'Accessory' };
  }
  item(info, slot) {
    if (!info) return h('span', { class: 'md-item empty' }, h('i', { class: 'md-ic' }), h('span', null, `No ${SLOT_NAMES[slot] ? SLOT_NAMES[slot].toLowerCase() : 'item'}`));
    const short = info.lines.length ? info.lines[0] : '';
    const el = h('button', { class: 'md-item', type: 'button', 'aria-describedby': 'md-tip' },
      info.icon ? h('img', { class: 'md-ic', src: info.icon, alt: '' }) : h('i', { class: 'md-ic' }), h('span', { class: 'md-nm' }, info.name), short ? h('small', null, short) : null);
    const show = () => this.showTip(el, info); el.addEventListener('pointerenter', show); el.addEventListener('focus', show);
    el.addEventListener('pointerleave', () => { if (!this.pinned) this.hideTip(); }); el.addEventListener('blur', () => { if (!this.pinned) this.hideTip(); });
    el.addEventListener('click', () => { if (this.pinned === el) this.hideTip(true); else { this.showTip(el, info); this.pinned = el; } });
    return el;
  }
  showTip(el, info) {
    this.tip.replaceChildren(...[h('b', null, info.name), info.slot ? h('small', { class: 'md-tip-k' }, info.slot + (info.level > 1 ? ` · Lv ${info.level}` : '')) : null,
      info.lines.length ? h('div', { class: 'md-tip-st' }, info.lines.join(' · ')) : null, ...info.help.map((l) => h('div', null, l)),
      !gameData() ? h('div', { class: 'md-tip-k' }, 'Load your disc for the name and effect.') : null].filter(Boolean));
    this.tip.hidden = false;
    const host = this.el.getBoundingClientRect(), r = el.getBoundingClientRect(), tw = Math.min(280, host.width - 16);
    this.tip.style.width = tw + 'px';
    const x = Math.max(8, Math.min(host.width - tw - 8, r.left - host.left));
    const below = r.bottom - host.top + 6, th = this.tip.offsetHeight;
    this.tip.style.left = x + 'px'; this.tip.style.top = (r.bottom + th + 12 > innerHeight && r.top - th - 6 > 0 ? r.top - host.top - th - 6 : below) + 'px';
  }
  hideTip(unpin) { this.tip.hidden = true; if (unpin) this.pinned = null; }
}
