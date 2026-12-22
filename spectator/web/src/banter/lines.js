// Pure helpers for the BANTER events (protocol 0x1D / 0x1E; docs/SPECTATOR_PROTOCOL.md): the lines of a session, the intro window, which line is on at a time.
// No DOM, no audio: unit-tested in node (tests/banter_check.mjs).
import { TICK_HZ } from '../protocol.js';

export const OPEN = 0, ENTER = 1;           // kindId: a start-of-battle (intro) line / a called-in or tagged-in fighter's entrance line
export const INTRO_TAIL = 1.0;              // seconds the intro stays up after its last line
export const MIN_LINE = 2.0, MAX_LINE = 6.0;
export const UNPLAYED_GAP = 0.5;            // seconds between a line that retail does not play and the line after it
export const PIP_MAX = 2.4;                 // seconds a tag-in close-up stays up (the voice line may be longer)

/** estimated length of a line before its audio is known: from the caption (about 15 characters per second) */
export function lineLength(l, known) {
  if (known > 0) return Math.min(MAX_LINE, Math.max(1, known));
  return Math.min(MAX_LINE, Math.max(MIN_LINE, 1 + (l.text || '').length / 15));
}
/** every BANTER event of a list (a session's eventLog), oldest line first, with `ts` = when the line started (event time minus `ago`) */
export function collectLines(events) {
  const out = [];
  for (const e of events) if (e.k === 'banter') out.push({ ...e, ts: e.t - (e.ago || 0) / TICK_HZ });
  out.sort((a, b) => a.ts - b.ts);
  // a stream resend can carry the same line twice
  return out.filter((l, i) => !(i && out[i - 1].line === l.line && out[i - 1].src === l.src && Math.abs(out[i - 1].ts - l.ts) < 0.1));
}
/** the lines of the intro and the window they span: { lines, start, end } or null when the stream has no opening line */
export function introOf(lines, t0 = -Infinity) {
  const op = lines.filter((l) => l.kindId === OPEN);
  if (!op.length) return null;
  const last = op[op.length - 1], end = last.ts + lineLength(last) + INTRO_TAIL;
  return { lines: op, start: Math.max(t0, op[0].ts), end };
}
/** the line being spoken at time t (a line lasts until the next of the same kind starts, at most MAX_LINE) or null */
export function lineAt(lines, t, lens = null) {
  let hit = null;
  for (let i = 0; i < lines.length; i++) {
    const l = lines[i]; if (t < l.ts) break;
    const nxt = lines.slice(i + 1).find((x) => x.kindId === l.kindId);
    const len = lineLength(l, lens && lens.get(l.line)), end = Math.min(l.ts + len, nxt ? Math.max(nxt.ts, l.ts + 1) : Infinity);
    if (t < end) hit = l;
  }
  return hit;
}

/** The order of the intro. Lines the game loaded but did not play (flag `unplayed`) come first, back to back, ending
 * UNPLAYED_GAP before the first line retail plays; everything else keeps its recorded start. `frozen` (key -> ts) pins
 * a line that already started, so a clip that is decoded while it plays does not move it. Never earlier than `tMin`. */
export function layoutLines(lines, lens = null, tMin = -Infinity, frozen = null) {
  const out = lines.map((l) => ({ ...l, ts0: l.ts })), ix = out.findIndex((l) => l.kindId === OPEN && !l.unplayed);
  if (ix < 0) return out;
  let at = out[ix].ts - UNPLAYED_GAP;
  for (let i = ix - 1; i >= 0; i--) {
    const l = out[i]; if (!l.unplayed || l.kindId !== OPEN) continue;
    const key = l.line + '@' + l.ts0.toFixed(2), fz = frozen && frozen.get(key);
    const ts = fz != null ? fz : Math.max(tMin, at - lineLength(l, lens && lens.get(l.line)));
    l.ts = ts; at = ts - UNPLAYED_GAP;
  }
  out.sort((a, b) => a.ts - b.ts);
  return out;
}
