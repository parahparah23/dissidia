// Damage popups above the victim: HP = big amount + "Attacker -> Victim (move)", BRV = small number + move name. HP
// hits of one multi-hit attack (same victim, < 0.6 s apart) share one popup with a growing total; quick hits stack
// upward. Plain DOM, same in 3D and 2D; 'calm' (reduced motion) only fades.
import { h, fmtNum } from '../ui/dom.js';
import { charName, fighterColor } from '../protocol.js';
import { charAt } from '../chartrack.js';

const STACK_MS = 1000, MAX_PER_VICTIM = 4, LIFE = { hp: 1900, brv: 1100 }, MERGE_S = 0.6;   // MERGE_S: HP hits on one victim this close (stream time) are one multi-hit attack: one popup, total updated

/** the name line text for an HP hit: "Cloud -> Tidus" (+ move name). Exported for tests. */
export function popupWho(match, e, move) {
  const a = match.fighters[e.src], v = match.fighters[e.dst];
  const at = (f, i) => (f ? charName(e.t != null ? charAt(match, i, e.t).ch || f.charId : f.charId) : '');   // the character in the slot when the hit landed
  return { att: at(a, e.src), vic: at(v, e.dst), move: move || '' };
}

/** the amount line of a popup: "-2,345" and, for a multi-hit attack, a small "(3 hits)" */
export function setAmt(b, total, n) { b.textContent = '-' + fmtNum(total); if (n > 1) b.append(h('small', { class: 'd-n' }, ` (${n} hits)`)); }

export function spawnPop(fx, e, move) {
  const hp = e.kind === 'hp'; if (!e.amount || (!hp && fx.level === 'off')) return null;
  const pops = fx.pops || (fx.pops = new Map()), now = performance.now();
  const list = (pops.get(e.dst) || []).filter((p) => p.el.isConnected && now - p.t < STACK_MS * 1.2);
  const p = fx.pos(e.dst);
  while (list.length >= MAX_PER_VICTIM) { const o = list.shift(); o.el.remove(); fx.live.delete(o.el); }
  if (hp && e.t != null) {   // another stage / part of the same HP attack: update the live popup instead of a second one
    const q = list.find((x) => x.hp && x.el.isConnected && x.et != null && e.t >= x.et - 1e-6 && e.t - x.et <= MERGE_S);
    if (q) {
      q.total += e.amount; q.n++; q.et = e.t; q.t = now;
      const el = q.el; el.dataset.amount = String(Math.round(q.total)); el.dataset.hits = String(q.n);
      setAmt(el.querySelector('.d-amt'), q.total, q.n);
      const di = el.querySelector('.d-in'); di.style.animation = 'none'; void di.offsetWidth; di.style.animation = '';   // replay the pop so the changed total is noticed
      clearTimeout(q.timer); q.timer = setTimeout(() => { el.remove(); fx.live.delete(el); }, LIFE.hp + 80);
      layoutPops(fx); return el;
    }
  }
  const a = fx.match.fighters[e.src], v = fx.match.fighters[e.dst], w = popupWho(fx.match, e, move);
  const el = h('div', { class: 'fx-dmg ' + (hp ? 'hp' : 'brv'), 'data-kind': e.kind, 'data-dst': e.dst, 'data-src': e.src, 'data-amount': Math.round(e.amount), 'data-hits': 1,
    style: { left: Math.round(p.x) + 'px', top: Math.round(p.y - 34) + 'px', '--vc': v ? fighterColor(fx.match, v) : '#fff', '--ac': a ? fighterColor(fx.match, a) : '#fff', '--dur': LIFE[hp ? 'hp' : 'brv'] + 'ms' } },
    h('div', { class: 'd-in' }, h('b', { class: 'd-amt' }, '-' + fmtNum(e.amount)),
      hp ? h('span', { class: 'd-who' }, w.att ? [h('i', { class: 'd-a' }, w.att), h('s', { 'aria-hidden': 'true' }, '\u2192'), h('i', { class: 'd-v' }, w.vic)] : h('i', { class: 'd-v' }, w.vic)) : null,
      w.move ? h('em', { class: 'd-mv' }, w.move) : null));
  const life = LIFE[hp ? 'hp' : 'brv'], q = { el, t: now, life, hp, et: e.t, total: e.amount, n: 1, timer: 0 };
  if (hp) { fx.top.append(el); fx.live.add(el); q.timer = setTimeout(() => { el.remove(); fx.live.delete(el); }, life + 80); }   // (own timer: a merged hit extends it)
  else fx.add(el, life + 80);
  list.push(q); pops.set(e.dst, list);
  layoutPops(fx);
  return el;
}

const HUD_SEL = '.hud .fplate, .hud .rp, .hud-clock, .cambar, .fs-bar, .fx-move, .wtag';
const GAP = 4;
/** Every frame: anchors each live popup to its victim's head (drifting up with age), stacks popups of one victim without overlap, then pushes popups out of the HUD
 *  plates, camera bar, name tags and out of each other (vertical push away from the obstacle), and clamps them into the stage. */
export function layoutPops(fx) {
  const pops = fx.pops; if (!pops || !pops.size) return;
  const all = []; for (const [dst, list] of pops) { const live = list.filter((p) => p.el.isConnected); if (live.length) pops.set(dst, live); else pops.delete(dst); all.push(...live.map((p) => ({ ...p, dst, ref: p }))); }
  if (!all.length) return;
  all.sort((a, b) => a.t - b.t);
  const sr = fx.stage.getBoundingClientRect(), W = fx.w || sr.width, H = fx.h || sr.height, now = performance.now(), frame = fx.stage.parentElement || fx.stage;
  const rel = (el) => { const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0 ? { l: r.left - sr.left, t: r.top - sr.top, r: r.right - sr.left, b: r.bottom - sr.top } : null; };
  const forb = []; for (const el of new Set([...frame.querySelectorAll(HUD_SEL), ...fx.stage.querySelectorAll(HUD_SEL)])) { if (el.classList.contains('out')) continue; const r = rel(el); if (r) forb.push(r); }
  const placed = [], stackTop = new Map();
  for (const p of all) {
    const el = p.el, w = el.offsetWidth, hgt = el.offsetHeight; if (!w) continue;
    const a = (fx.viewer && fx.viewer.tagAnchor ? fx.viewer.tagAnchor(p.dst) : null) || (() => { const q = fx.pos(p.dst); return { x: q.x, y: q.y - 30 }; })();
    const fs = parseFloat(getComputedStyle(el).fontSize) || 16, age = Math.min(1, (now - p.t) / p.life), drift = fx.level === 'full' ? age * fs * 1.6 : 0;
    const lift = stackTop.get(p.dst) || 0;
    let cx = a.x, bottom = a.y - 6 - drift - lift, top = bottom - hgt;
    let l = cx - w / 2, r = cx + w / 2;
    const clamp = () => { l = Math.max(2, Math.min(W - w - 2, l)); top = Math.max(2, Math.min(H - hgt - 2, top)); r = l + w; bottom = top + hgt; };
    clamp();
    // best free spot: the wanted one, else directly above / below any obstacle (vertical moves only), nearest to the wanted one that is clear and inside the stage
    const obs = forb.concat(placed), hits = (tp) => obs.some((o) => l < o.r + GAP && r > o.l - GAP && tp < o.b + GAP && tp + hgt > o.t - GAP);
    if (hits(top)) {
      const want = top; let best = null;
      for (const o of obs) for (const c of [o.t - GAP - hgt, o.b + GAP]) { if (c < 2 || c > H - hgt - 2 || hits(c)) continue; if (best == null || Math.abs(c - want) < Math.abs(best - want)) best = c; }
      if (best == null) {   // no clear spot at all (crowded HUD): at least keep clear of the other popups
        const po = placed, hp2 = (tp) => po.some((o) => l < o.r + GAP && r > o.l - GAP && tp < o.b + GAP && tp + hgt > o.t - GAP);
        for (const o of po) for (const c of [o.t - GAP - hgt, o.b + GAP]) { if (c < 2 || c > H - hgt - 2 || hp2(c)) continue; if (best == null || Math.abs(c - want) < Math.abs(best - want)) best = c; }
      }
      if (best != null) top = best;
    }
    bottom = top + hgt;
    el.style.left = Math.round(l + w / 2) + 'px'; el.style.top = Math.round(bottom) + 'px';
    placed.push({ l, t: top, r, b: bottom });
    stackTop.set(p.dst, lift + hgt + GAP);
  }
}
