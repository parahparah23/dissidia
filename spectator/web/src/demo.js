// DEMO data for the Players page (#/players?demo=1): 25 made-up players kept in browser memory, with no server
// requests, so it is safe next to the live database. simulate() changes some ratings so the re-ordering animation can
// be watched.
import { CHARS } from './protocol.js';

const NAMES = ['Aurelia', 'Brynjar', 'Cassian', 'Dahlia', 'Emeric', 'Fenwick', 'Gwyneth', 'Hadrian', 'Isolde', 'Jorund', 'Kestrel', 'Lysander', 'Marisol', 'Nikolai', 'Orsolya', 'Peregrine', 'Quilla', 'Rowan', 'Sable', 'Thessaly', 'Ulric', 'Vesper', 'Wrenna', 'Xander', 'Yseult'];
const charIds = Object.keys(CHARS).map(Number);

function build() {
  let seed = 7; const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  const players = NAMES.map((name, i) => {
    const main = charIds[(i * 7 + 3) % charIds.length], second = charIds[(i * 11 + 5) % charIds.length], third = charIds[(i * 5 + 1) % charIds.length];
    const matches = 60 - i * 2 + Math.floor(rnd() * 6), wins = Math.round(matches * (0.78 - i * 0.021)), score = 31 - i * 0.9 + (rnd() - 0.5) * 0.3;
    return { id: 'demo-' + name.toLowerCase(), name, matches, wins, losses: matches - wins, draws: 0, rated: matches, ranked: true,
      rating: { mu: +(score + 6).toFixed(2), sigma: 2, score: +score.toFixed(2) }, last: Date.now() - Math.floor(rnd() * 86400000 * 3),
      top_costume: { char: main, costume: 1 + (i % 3) }, chars: { [main]: Math.round(matches * .55), [second]: Math.round(matches * .3), [third]: Math.round(matches * .15) } };
  });
  return players;
}
let players = build(), nClick = 0;
const ranked = () => { players.sort((a, b) => b.rating.score - a.rating.score); players.forEach((p, i) => { p.rank = i + 1; }); return players; };
ranked();

/** same shape as GET /api/players */
export function demoList({ q = '', sort = 'rank', limit } = {}) {
  let all = ranked().map((p) => ({ ...p, rating: { ...p.rating }, top_costume: { ...p.top_costume }, chars: { ...p.chars } }));
  const f = q.toLowerCase(); if (f) all = all.filter((p) => p.name.toLowerCase().includes(f));
  if (sort === 'matches') all.sort((a, b) => b.matches - a.matches); else if (sort === 'name') all.sort((a, b) => a.name.localeCompare(b.name)); else if (sort === 'recent') all.sort((a, b) => b.last - a.last);
  if (limit) all = all.slice(0, limit);
  return Promise.resolve({ players: all, total: all.length, ranked: players.length, min_rated: 5 });
}
/** move the player at rank `from` up to rank `to` (rating just above the one now there) */
function climb(from, to) {
  const list = ranked(), p = list[from - 1], above = list[to - 2], target = list[to - 1];
  p.rating.score = +((above ? (above.rating.score + target.rating.score) / 2 : target.rating.score + 1.5)).toFixed(2); p.wins += 2; p.matches += 2; p.last = Date.now();
}
export function demoSimulate() {
  const k = nClick++ % 3;
  if (k === 0) { climb(5, 1); climb(14, 6); }           // a new number one + a climber inside the list
  else if (k === 1) { climb(3, 2); climb(18, 8); climb(22, 15); }   // the podium swaps silver and bronze + two climbers
  else { climb(4, 3); climb(11, 4); }                       // someone enters the podium at bronze
  return ranked().map((p) => p.id);
}
export function demoReset() { players = build(); nClick = 0; ranked(); }
