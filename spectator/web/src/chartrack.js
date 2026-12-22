// Which character is on the field in a fighter slot at a given time. A slot keeps its fid when the game replaces its
// character, and the header lists only the last one, so ask here. Sources, best first: TAG_IN event value (v = in-char
// | out-char << 8 | hp_max << 16), the tag-in banter line, the header.

export function initChars(match) {
  if (match.charSwaps) return match;
  match.charSwaps = match.fighters.map(() => []); match.charIntro = match.fighters.map(() => 0); match.firstHp = match.fighters.map(() => 0);
  for (const f of match.fighters) { f.baseChar = f.charId; f.baseHp = f.hpMax; }
  return match;
}
const fromArr = (match, i) => (match.charSwaps && match.charSwaps[i]) || null;

/** feed one stream event (called once per event, in stream order, by Session.push) */
export function noteCharEvent(match, e) {
  if (!match.charSwaps) initChars(match);
  if (e.k === 'tagIn' && e.src >= 0 && e.src < match.fighters.length) {
    const L = fromArr(match, e.src); if (!L) return;
    const ex = L.find((s) => Math.abs(s.t - e.t) < 0.05);
    if (ex) { if (e.charTo && !ex.to) { ex.to = e.charTo; ex.from = e.charFrom || ex.from; ex.hp = e.hpTo || ex.hp; } return; }
    L.push({ t: e.t, from: e.charFrom || 0, to: e.charTo || 0, hp: e.hpTo || 0 }); L.sort((a, b) => a.t - b.t);
  } else if (e.k === 'banter' && e.charId > 0 && e.src >= 0 && e.src < match.fighters.length) {
    const L = fromArr(match, e.src); if (!L) return; const ts = e.t - (e.ago || 0) / 30;
    if (e.kindId === 0) { if (!match.charIntro[e.src]) match.charIntro[e.src] = e.charId; return; }
    for (let i = L.length - 1; i >= 0; i--) if (!L[i].to && ts >= L[i].t - 0.5 && ts - L[i].t < 8) { L[i].to = e.charId; return; }   // legacy stream: the entrance line names who came in
  }
}
/** the largest HP of a slot before its first swap (the pre-swap HP maximum when the header only knows the later character) */
export function noteFirstHp(match, i, hp) { if (match.firstHp && hp > match.firstHp[i] && !(match.charSwaps[i] && match.charSwaps[i].length)) match.firstHp[i] = hp; }   // (the largest HP seen before the slot's first swap: the first frame can be a placeholder)

/** { ch, hpMax, swapT } of slot `fid` at time `t` (swapT: when this character came in, -1 = the match start) */
export function charAt(match, fid, t) {
  const f = match.fighters[fid]; if (!f) return { ch: 0, hpMax: 0, swapT: -1 };
  const L = fromArr(match, fid); const base = f.baseChar != null ? f.baseChar : f.charId, baseHp = f.baseHp != null ? f.baseHp : f.hpMax;
  const done = L ? L.filter((s) => s.to > 0) : [];
  if (!done.length) return { ch: match.charIntro && match.charIntro[fid] ? match.charIntro[fid] : base, hpMax: baseHp, swapT: -1 };
  let cur = null; for (const s of done) { if (s.t <= t) cur = s; else break; }
  if (cur) return { ch: cur.to, hpMax: cur.hp || baseHp, swapT: cur.t };
  const first = done[0], ch = first.from || (match.charIntro && match.charIntro[fid]) || (done[1] && done[1].from === first.to ? first.to : base);   // (a tag-in that changed nothing, then a swap away from that same character)
  const hp = first.from && first.from !== base && match.firstHp && match.firstHp[fid] ? match.firstHp[fid] : baseHp;
  return { ch, hpMax: hp, swapT: -1 };
}
export const charIdAt = (match, fid, t) => charAt(match, fid, t).ch;
/** every character a slot ever shows (for preloading the models) */
export function charsOf(match, fid) {
  const f = match.fighters[fid], L = fromArr(match, fid), s = new Set(); if (f) s.add(f.baseChar != null ? f.baseChar : f.charId);
  if (L) for (const x of L) { if (x.from) s.add(x.from); if (x.to) s.add(x.to); }
  if (match.charIntro && match.charIntro[fid]) s.add(match.charIntro[fid]);
  return [...s];
}
/** fighters that joined a live match (a reserve was called in): `next` is the newer header. Returns the added fighters. */
export function growChars(match, next) {
  const add = next.fighters.slice(match.fighters.length);
  for (const f of add) { f.baseChar = f.charId; f.baseHp = f.hpMax; match.fighters.push(f); match.charSwaps.push([]); match.charIntro.push(0); match.firstHp.push(0); }
  while (match.teams.length < next.teams.length) match.teams.push(next.teams[match.teams.length]);
  return add;
}

/** make match.fighters[i].charId / hpMax the character on the field at time t; returns the slots that changed */
export function syncChars(match, t) {
  const out = []; if (!match.charSwaps) return out;
  match.fighters.forEach((f, i) => {
    const c = charAt(match, i, t); if (!c.ch) return;
    if (c.ch !== f.charId || (c.hpMax && c.hpMax !== f.hpMax)) { const was = f.charId; f.charId = c.ch; if (c.hpMax) f.hpMax = c.hpMax; if (was !== c.ch) out.push(i); }
  });
  return out;
}
