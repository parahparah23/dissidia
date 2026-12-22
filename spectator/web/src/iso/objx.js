// Containers and records of the character files on the viewer's own disc: ARC sections, MPK members, move timelines, hit records. Ported from studio/retail.js.
export const DV = (d) => new DataView(d.buffer, d.byteOffset, d.byteLength);
const cstr = (u, o, max = 1e9) => { let s = ''; for (let i = o; i < o + max && u[i]; i++) s += String.fromCharCode(u[i]); return s; };
/** ARC (.objx, system.bin, battle.bin) -> [{type, tag, data}] ([] when it is not one) */
export function arcRead(u8) {
  if (cstr(u8, 0, 3) !== 'ARC') return [];
  const dv = DV(u8), n = dv.getUint32(4, true), out = [];
  for (let i = 0; i < n; i++) { const o = 16 + i * 16, off = dv.getUint32(o + 8, true); out.push({ type: dv.getUint32(o, true), tag: cstr(u8, o + 4, 4), data: u8.subarray(off, off + dv.getUint32(o + 12, true)) }); }
  return out;
}
/** MPK -> {member name: bytes} */
export function mpkNamed(u8) {
  const dv = DV(u8), n = dv.getUint32(8, true), out = {};
  for (let i = 0; i < n; i++) { const o = 16 + 16 * i, off = dv.getUint32(o + 4, true); out[cstr(u8, dv.getUint32(o, true))] = u8.subarray(off, off + dv.getUint32(o + 8, true)); }
  return out;
}
// an argument word: a small integer, a negative one, or a float
const _f = new DataView(new ArrayBuffer(4));
function word(v) {
  if (v < 0x10000) return v; if (v >= 0xFFFF0000) return v | 0;
  _f.setUint32(0, v, true); const f = _f.getFloat32(0, true); return isFinite(f) && Math.abs(f) > 1e-6 && Math.abs(f) < 1e7 ? f : v;
}
/** one timeline -> {motion, ranged: [{start, end, op, pad, x, args}], keyed: [{frame, op, x, args}]} or null when malformed */
export function evDecode(b) {
  const dv = DV(b), L = b.length, u16 = (o) => dv.getUint16(o, true), u32 = (o) => dv.getUint32(o, true);
  const argsAt = (p, n) => Array.from({ length: n }, (_, a) => word(u32(p + 4 * a)));
  const keyedAt = (p, n) => {
    const out = [];
    for (let k = 0; k < n; k++) { if (p + 8 > L) return null; const op = u16(p + 2), na = op >> 8; if (p + 8 + 4 * na > L) return null; out.push({ frame: u16(p), op, x: u32(p + 4), args: argsAt(p + 8, na) }); p += 8 + 4 * na; }
    return p === L ? out : null;
  };
  if (L < 8) return null;
  if (!(u16(2) & 0xFF)) { const keyed = u16(4) === 8 && u16(6) === L ? keyedAt(8, u16(2) >> 8) : null; return keyed && { motion: u16(0), ranged: [], keyed }; }
  const nR = (u16(2) & 0xFF) - 1, offK = u16(4); if (L < 20 || u16(6) !== L || offK > L) return null;
  const keyed = keyedAt(offK, u16(2) >> 8), n0 = u16(12) >> 8; if (!keyed || 20 + 4 * n0 > offK) return null;
  const ranged = [{ start: u16(8), end: u16(10), op: u16(12), pad: u16(14), x: u32(16), args: argsAt(20, n0) }]; let p = 20 + 4 * n0;
  for (let k = 0; k < nR; k++) { if (p + 12 > offK) return null; const op = u16(p + 4), na = op >> 8; if (p + 12 + 4 * na > offK) return null; ranged.push({ start: u16(p), end: u16(p + 2), op, pad: u16(p + 6), x: u32(p + 8), args: argsAt(p + 12, na) }); p += 12 + 4 * na; }
  return p === offK ? { motion: u16(0), ranged, keyed } : null;
}
/** the timelines of an .objx: Map(GMO motion -> timeline); the game takes the first one of a motion */
export function timelinesOf(entries) {
  const out = new Map(), e = entries.find((x) => x.type === 8); if (!e) return out;
  const d = e.data, dv = DV(d), n = dv.getUint32(4, true);
  for (let k = 0; k < n; k++) { const t = evDecode(d.subarray(dv.getUint32(8 + 4 * k, true), k + 1 < n ? dv.getUint32(12 + 4 * k, true) : d.length)); if (t && !out.has(t.motion)) out.set(t.motion, t); }
  return out;
}
/** hit records ('atkp'): Map(id -> {id, name, hit_effect_bit}) */
export function hitsOf(entries) {
  const out = new Map(), e = entries.find((x) => x.tag === 'atkp'); if (!e) return out;
  const d = e.data, dv = DV(d), n = dv.getUint32(4, true);
  for (let i = 0; i < n; i++) { const o = 8 + 68 * i, id = dv.getUint16(o, true); if (!out.has(id)) out.set(id, { id, name: cstr(d, o + 52, 16) || String(id), hit_effect_bit: d[o + 0x0C] }); }
  return out;
}
/** motion map rows: {map: Map(script -> GMO motion), phases: Map(script -> phase)} (first row of a script) */
export function motionMapOf(entries) {
  const map = new Map(), phases = new Map(), e = entries.find((x) => x.type === 7); if (!e) return { map, phases };
  const dv = DV(e.data), n = dv.getUint32(4, true);
  for (let i = 0; i < n; i++) { const o = 8 + 8 * i, s = dv.getUint16(o, true); if (!map.has(s)) { map.set(s, dv.getUint16(o + 2, true)); phases.set(s, dv.getUint32(o + 4, true) & 0xFF); } }
  return { map, phases };
}
