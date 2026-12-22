// Which weapon / prop parts of a real GMO model are drawn: timeline events 0x011B/0x011C and 0x010B/0x010C switch parts
// by draw bone (docs/moves-and-events.md). The rest set is derived: a part hidden for a whole normal-mode motion,
// unless moves also swap it in. WEAPON_REST overrides. No three.js.
const OPS = { 0x011B: ['show', 0], 0x011C: ['hide', 0], 0x010B: ['show', 1], 0x010C: ['hide', 1] };
const FULL = 65535;

/** the timeline blobs of an objx's type-8 section: Map motionIndex -> [{kind, once, start, end, bone, mode, phase}] (weapon events only) */
export function weaponTimelines(objx) {
  const dv = new DataView(objx.buffer, objx.byteOffset, objx.byteLength), out = new Map();
  if (String.fromCharCode(...objx.slice(0, 3)) !== 'ARC') return out;
  const n = dv.getUint32(4, true);
  for (let i = 0; i < n; i++) {
    const o = 16 + i * 16; if (dv.getUint32(o, true) !== 8) continue;
    const off = dv.getUint32(o + 8, true), size = dv.getUint32(o + 12, true), d = objx.subarray(off, off + size), v = new DataView(d.buffer, d.byteOffset, d.byteLength), cnt = v.getUint32(4, true);
    for (let t = 0; t < cnt; t++) {
      const s = v.getUint32(8 + 4 * t, true), e = t + 1 < cnt ? v.getUint32(8 + 4 * (t + 1), true) : d.length; if (e - s < 8) continue;
      const b = new DataView(d.buffer, d.byteOffset + s, e - s), motion = b.getUint16(0, true); if (out.has(motion)) continue;   // the game takes the first timeline of a motion
      const evs = [], push = (op, start, end, pad, x, arg) => { const k = OPS[op & 0xFFFF]; if (k) evs.push({ kind: k[0], once: !!k[1], start, end: k[1] ? FULL : end, bone: arg, phase: pad & 0xFF, mode: (pad >> 8) & 0xFF }); };
      try {
        if (!(b.getUint16(2, true) & 0xFF)) {   // no ranged events: keyed from +8
          const nk = b.getUint16(2, true) >> 8; let p = 8;
          for (let k = 0; k < nk && p + 8 <= b.byteLength; k++) { const fr = b.getUint16(p, true), op = b.getUint16(p + 2, true), x = b.getUint32(p + 4, true), na = op >> 8; if (OPS[op]) push(op, fr, FULL, x, x, b.getUint32(p + 8, true)); p += 8 + 4 * na; }
        } else if (b.byteLength >= 20) {
          const nr = (b.getUint16(2, true) & 0xFF) - 1, nk = b.getUint16(2, true) >> 8, offK = b.getUint16(4, true), n0 = b.getUint16(12, true) >> 8;
          push(b.getUint16(12, true), b.getUint16(8, true), b.getUint16(10, true), b.getUint16(14, true), 0, n0 ? b.getUint32(20, true) : 0);
          let p = 20 + 4 * n0;
          for (let k = 0; k < nr && p + 12 <= offK; k++) { const st = b.getUint16(p, true), en = b.getUint16(p + 2, true), op = b.getUint16(p + 4, true), pad = b.getUint16(p + 6, true), na = op >> 8; if (OPS[op]) push(op, st, en, pad, 0, b.getUint32(p + 12, true)); p += 12 + 4 * na; }
          p = offK;
          for (let k = 0; k < nk && p + 8 <= b.byteLength; k++) { const fr = b.getUint16(p, true), op = b.getUint16(p + 2, true), x = b.getUint32(p + 4, true), na = op >> 8; if (OPS[op]) push(op, fr, FULL, x, x, b.getUint32(p + 8, true)); p += 8 + 4 * na; }
        }
      } catch (err) { /* a malformed timeline: no weapon events */ }
      out.set(motion, evs);
    }
  }
  return out;
}

/** script -> phase from the type-7 motion map (rows {u16 script, u16 motion, u32 phase}) */
export function scriptPhases(objx) {
  const dv = new DataView(objx.buffer, objx.byteOffset, objx.byteLength), out = new Map();
  if (String.fromCharCode(...objx.slice(0, 3)) !== 'ARC') return out;
  const n = dv.getUint32(4, true);
  for (let i = 0; i < n; i++) {
    const o = 16 + i * 16; if (dv.getUint32(o, true) !== 7) continue;
    const off = dv.getUint32(o + 8, true), d = objx.subarray(off, off + dv.getUint32(o + 12, true)), v = new DataView(d.buffer, d.byteOffset, d.byteLength), cnt = v.getUint32(4, true);
    for (let k = 0; k < cnt; k++) { const sc = v.getUint16(8 + 8 * k, true); if (!out.has(sc)) out.set(sc, v.getUint32(12 + 8 * k, true) & 0xFF); }
    break;
  }
  return out;
}

/** Fighters whose rest weapon the timeline rule cannot decide (nothing hides / shows their parts): the model's part names to draw at rest, normal / EX Mode. Filled from tests/iso_weapon_sheet. */
export const WEAPON_REST = {
  3: { normal: ['wep0'] },                                                  // Firion: the sword (14 parts: spear, bow, axe, staff ... are only drawn by their moves)
  7: { normal: ['wep0'], ex: ['wep1'] },                                    // Cecil: the Dark Knight's blade; `ex` = the Paladin's (by form, not by EX Mode)
  9: { normal: ['wep0', 'wep17'] },                                         // Bartz: the sword and the red cape (his other weapons come with his moves)
  15: { normal: ['wep0'], ex: ['wep1'] },                                   // Squall: Revolver (silver); the blue-edged blade is the EX Mode form
  18: { normal: [] },                                                      // Kuja: his five parts are move effects, nothing is held at rest
  22: { normal: ['wep0', 'wep1'] },                                         // Gabranth: both blades (wep2 = the joined form for his moves)
  30: { normal: ['wep1', 'wep17'], ex: ['wep0', 'wep16'] },                 // Vaan: sword + shield; the gold set in EX Mode
};

/** Fighters who hold ONE weapon at a time and swap: the parts that stay drawn whatever they hold (cape, shield). When a move draws another weapon the rest weapon is put away
 *  (the timelines only hide it for some moves, which left two or three weapons drawn at once: Firion / Bartz / Vaan). */
export const WEAPON_SINGLE = { 3: [], 9: ['wep17'], 30: ['wep16', 'wep17'] };

/** the part that is the body: 0, except for a model that lists a weapon first (Laguna: his bazooka is part 0, `p_eht110` part 4) */
export function bodyPart(gmo) { const b = gmo.bones.find((b) => b.drawPart > 0 && b.name.startsWith('p_')); return b ? b.drawPart : 0; }

/** the controllable parts of a parsed GMO: [{ pi (part index), bone (draw bone index), name }] (the body is always drawn) */
export function weaponParts(gmo) {
  const body = bodyPart(gmo), out = []; gmo.bones.forEach((b, i) => { if (b.drawPart >= 0 && b.drawPart !== body) out.push({ pi: b.drawPart, bone: i, name: b.name }); }); return out;
}

/** the one-time switches of a burst's lead-in (8000 / 8001) last until the burst ends: the events to apply before script `script`'s own, null outside a burst (Vaan puts every weapon away) */
export function keptSwitches(tl, map, script) {
  if (!(script > 8001 && script < 9000)) return null; const evs = (tl.get(map.get(8000)) || []).filter((e) => e.once); return evs.length ? evs : null;
}

/** rest sets from the timelines: { normal: Set(bone), ex: Set(bone), parts } */
export function restParts(gmo, tl, charId) {
  const parts = weaponParts(gmo), bones = parts.map((p) => p.bone), len = (mi) => { const m = gmo.motions[mi]; return m ? m.end - m.start : FULL; };   // (frames against ticks: a hide over the first half of a motion counts as the whole; Cloud's rest blade needs that)
  const hide = { 0: new Set(), 1: new Set(), 2: new Set() }, swap = { 0: new Set(), 1: new Set(), 2: new Set() }, shownAny = new Set();
  for (const [mi, evs] of tl) for (const e of evs) {
    if (!bones.includes(e.bone)) continue; const m = e.mode > 2 ? 0 : e.mode;
    if (e.kind === 'hide' && e.start === 0 && e.end >= Math.min(FULL, len(mi))) hide[m].add(e.bone);
    if (e.kind === 'show') { shownAny.add(e.bone); if (e.start > 0 || e.once || e.end >= Math.min(FULL, len(mi))) swap[m].add(e.bone); }
  }
  const pick = (m) => { const h = new Set([...(hide[m].size ? hide[m] : hide[0])]); for (const b of swap[0]) h.delete(b); for (const b of swap[m]) h.delete(b); return h; };
  let normal = pick(1), ex = pick(2);
  if (!normal.size && !ex.size) { normal = new Set(bones.filter((b) => !shownAny.has(b))); ex = new Set(normal); }
  else { if (!normal.size) normal = new Set(ex); if (!ex.size) ex = new Set(normal); }
  const ov = WEAPON_REST[charId];
  if (ov) { const by = (names) => new Set(parts.filter((p) => names.includes(p.name)).map((p) => p.bone)); normal = by(ov.normal || []); ex = by(ov.ex || ov.normal || []); }
  const acc = new Set(WEAPON_SINGLE[charId] ? parts.filter((p) => WEAPON_SINGLE[charId].includes(p.name)).map((p) => p.bone) : []);
  return { normal, ex, parts, body: bodyPart(gmo), acc, single: !!WEAPON_SINGLE[charId] };
}

/** the draw bones visible for a motion at animation frame f: the rest set (`form`: the second one, normally with EX Mode), then `kept` (keptSwitches) and the motion's show / hide events in order; their times are 60 Hz ticks, two per frame */
export function visibleBones(rest, tl, mi, f, { ex = false, form = ex, phase = 0, kept = null } = {}) {
  const vis = new Set(form ? rest.ex : rest.normal), evs = tl.get(mi), drawn = new Set(), t = f * 2;
  if (kept) for (const e of kept) { if (e.kind === 'show') vis.add(e.bone); else vis.delete(e.bone); }
  if (evs) for (const e of evs) {
    if (e.mode === 1 && ex || e.mode === 2 && !ex || e.mode > 2) continue; if (e.phase && e.phase !== phase) continue;
    if (t < e.start || t > e.end) continue;
    if (e.kind === 'show') { vis.add(e.bone); drawn.add(e.bone); } else { vis.delete(e.bone); drawn.delete(e.bone); }
  }
  if (rest.single) {   // one weapon at a time: a move's own weapon replaces the rest one (the cape / shield stay), unless the move draws that one too
    let own = false; for (const b of vis) if (!rest.normal.has(b) && !rest.ex.has(b) && !rest.acc.has(b)) own = true;
    if (own) for (const b of [...vis]) if (!rest.acc.has(b) && !drawn.has(b) && (rest.normal.has(b) || rest.ex.has(b))) vis.delete(b);
  }
  return vis;
}
