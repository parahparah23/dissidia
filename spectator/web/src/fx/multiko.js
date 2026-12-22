// Multi-kills (refs #179): several KOs by the same attacker, each within MULTI_WINDOW seconds of game time of the
// previous one, form a DOUBLE / TRIPLE / QUADRA ... KO. Pure data helpers for the session, log, fx and audio; no DOM.
export const MULTI_WINDOW = 1.5;
const TITLES = ['', '', 'DOUBLE KO', 'TRIPLE KO', 'QUADRA KO', 'PENTA KO', 'HEXA KO', 'HEPTA KO', 'OCTA KO'];
export const multiTitle = (n) => TITLES[Math.min(n, TITLES.length - 1)] || '';
/** 2 = double (red), 3+ = triple and up (gold, bigger) */
export const multiTier = (n) => (n >= 3 ? 3 : n >= 2 ? 2 : 1);

/** Marks the KO events of one tick (`evs`, tick time `t`) against the KOs already in `log`:
 *  - the LAST KO of a group carries `multi = { n, victims:[slots, oldest first], att, tier, title }` (the presentation event; for a group inside one tick that is the last of the tick),
 *  - earlier KOs of the same tick and the same attacker get `member = true` (no banner of their own: the lead one presents everybody, their own effects still play),
 *  - a KO whose attacker is unknown (-1) never joins a group. Victims are counted once (a derived twin and the real event of one KO are one victim). */
export function annotateKos(evs, log, t) {
  const kos = evs.filter((e) => e.k === 'ko' && e.dst != null && e.dst >= 0);
  if (!kos.length) return;
  const past = [];   // KOs of the log, newest first
  for (let i = log.length - 1; i >= 0 && past.length < 40; i--) if (log[i].k === 'ko') past.push(log[i]);
  kos.forEach((e, i) => {
    const att = e.src;
    if (att == null || att < 0 || att === e.dst) return;
    if (past.some((x) => x.dst === e.dst && x.src === att && x.t != null && t - x.t >= 0 && t - x.t < 3)) return;   // a resend of a KO already seen: no new group
    const later = kos.slice(i + 1).some((x) => x.src === att && x.dst !== e.dst && x.dst !== att);
    if (later) { e.member = true; return; }
    const victims = [e.dst]; let tl = t;
    const take = (x, xt) => { if (x.src !== att || x.dst === att || victims.includes(x.dst) || tl - xt > MULTI_WINDOW + 1e-6) return false; victims.unshift(x.dst); tl = Math.min(tl, xt); return true; };
    // same tick, earlier in the list
    for (let j = i - 1; j >= 0; j--) take(kos[j], t);
    for (const x of past) { if (x.t == null) continue; if (!take(x, x.t) && tl - x.t > MULTI_WINDOW) break; }
    if (victims.length >= 2) e.multi = { n: victims.length, victims, att, tier: multiTier(victims.length), title: multiTitle(victims.length) };
  });
}
