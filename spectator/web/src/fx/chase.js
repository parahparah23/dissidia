// Is a CHASE event plausible? Older stored replays fired on every blow-away. Shown / heard only when: both fighters
// valid and on opposite teams, the attacker is fast-moving (>= 3 units over the last 4 ticks), not out / KO, and no
// chase flash on the same victim within 3 s. `memo` = per-viewer last time per victim.
export function chasePlausible(session, match, e, memo) {
  const F = match.fighters, a = F[e.src], b = F[e.dst]; if (!a || !b || a.team === b.team) return false;
  const now = e.t != null ? e.t : session.clock, fr = session.frames, i = session.indexAt(now), j = Math.max(0, i - 4);
  const A = fr[i] && fr[i].fighters[e.src], B = fr[j] && fr[j].fighters[e.src], V = fr[i] && fr[i].fighters[e.dst];
  if (!A || !B || !V || A.out || A.ko || V.ko) return false;
  if (Math.hypot(A.x - B.x, A.z - B.z) < 3) return false;
  if (memo[e.dst] != null && Math.abs(now - memo[e.dst]) < 3) return false;
  memo[e.dst] = now; return true;
}
