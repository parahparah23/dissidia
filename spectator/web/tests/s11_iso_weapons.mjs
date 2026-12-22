// ISO-gated (skips without ISO=/path/to/Dissidia-012.iso; reads the disc in memory only, nothing is written or kept): which weapon parts the real models draw.
//   - every fighter's rest set is a subset of its weapon parts and never empty for fighters whose only weapon is a part; nobody draws more than a handful of parts at rest
//   - Lightning: the Blazefire gunblade (wep0) at rest, the EX Mode gunblade (wep7) in EX Mode, the combo's swap parts mid-motion, her HP form (wep5) during the HP move
//   - Cloud / Squall: the normal blade at rest, the blue / EX blade only in EX Mode
//   - a before / after list of every fighter whose all-parts model drew extra weapons
import fs from 'node:fs';
const ISO = process.env.ISO; if (!ISO) { console.log('skip: set ISO=/path/to/Dissidia-012.iso'); process.exit(0); }
const { isoOpen, isoGet, isoHas } = await import('../src/iso/isofs.js');
const { parseGMO } = await import('../src/iso/gmo.js');
const { CHARS, charCode } = await import('../src/protocol.js');
const W = await import('../src/iso/weaponvis.js');
const blob = await fs.openAsBlob(ISO); blob.name = 'disc.iso'; await isoOpen(blob);
let fail = 0; const ok = (c, m) => { if (!c) { fail++; console.log('FAIL', m); } else console.log('ok', m); };
const models = {};
for (const id of Object.keys(CHARS).map(Number)) {
  const code = charCode(id); if (!isoHas(`obj/p_${code}_1p.gmo`) || !isoHas(`obj/p_${code}.objx`)) continue;
  const gmo = parseGMO(await isoGet(`obj/p_${code}_1p.gmo`)), objx = await isoGet(`obj/p_${code}.objx`), tl = W.weaponTimelines(objx), ph = W.scriptPhases(objx), rest = W.restParts(gmo, tl, id);
  // script -> motion index
  const dv = new DataView(objx.buffer, objx.byteOffset, objx.byteLength), map = new Map(); const n = dv.getUint32(4, true);
  for (let i = 0; i < n; i++) { const o = 16 + i * 16; if (dv.getUint32(o, true) !== 7) continue; const off = dv.getUint32(o + 8, true), v = new DataView(objx.buffer, objx.byteOffset + off, dv.getUint32(o + 12, true)); for (let k = 0; k < v.getUint32(4, true); k++) { const sc = v.getUint16(8 + 8 * k, true); if (!map.has(sc)) map.set(sc, v.getUint16(10 + 8 * k, true)); } }
  models[id] = { gmo, tl, ph, rest, map, names: (set) => [...set].map((b) => gmo.bones[b].name).sort() };
}
const ids = Object.keys(models).map(Number); ok(ids.length >= 28, ids.length + ' fighters with a model + moveset on the disc');
const at = (id, script, f, opts = {}) => { const m = models[id], mi = m.map.get(script); return m.names(W.visibleBones(m.rest, m.tl, mi, f, { phase: m.ph.get(script) || 0, ...opts })); };
let bad = 0, list = [];
for (const id of ids) { const m = models[id], np = m.rest.parts.length, a = m.names(m.rest.normal), b = m.names(m.rest.ex);
  const sub = [...m.rest.normal, ...m.rest.ex].every((x) => m.rest.parts.some((p) => p.bone === x)); if (!sub) bad++;
  if (a.length > 3 || b.length > 3) bad++;
  if (np > a.length) list.push(`${id} ${CHARS[id][0]}: ${np} parts in the model, ${a.length ? a.join('+') : 'none'} drawn at rest${b.join() !== a.join() ? ' (EX: ' + (b.join('+') || 'none') + ')' : ''}`);
}
ok(bad === 0, 'every rest set is a subset of the model\'s parts and at most 3 parts');
console.log('fighters whose model carries extra weapon parts (previously all drawn at once):\n  ' + list.join('\n  '));
const L = 31; ok(at(L, 1, 0).join() === 'wep0', 'Lightning rest (normal): the gunblade wep0 only -> ' + at(L, 1, 0));
ok(at(L, 1, 0, { ex: true }).join() === 'wep7', 'Lightning rest in EX Mode: wep7 -> ' + at(L, 1, 0, { ex: true }));
ok(at(L, 10070, 20).join() === 'wep5', 'Lightning HP move draws her HP form wep5, not wep0 -> ' + at(L, 10070, 20));
ok(at(L, 10003, 20).join() === 'wep1', 'Lightning combo mid-motion swaps to wep1 -> ' + at(L, 10003, 20)); ok(at(L, 10003, 3).join() === 'wep2', 'combo start frames: wep2 -> ' + at(L, 10003, 3));
ok(at(L, 10003, 20, { ex: true }).join() === 'wep6', 'the same combo in EX Mode: wep6 -> ' + at(L, 10003, 20, { ex: true }));
ok(at(13, 1, 0).join() === 'wep0' && at(13, 1, 0, { ex: true }).join() === 'wep1', 'Cloud: Buster Sword at rest, EX blade in EX Mode');
ok(at(15, 1, 0).join() === 'wep0' && at(15, 1, 0, { ex: true }).join() === 'wep1', 'Squall: silver gunblade at rest, blue one in EX Mode');
ok(at(9, 1, 0).join() === 'wep0,wep17', 'Bartz: sword + cape at rest -> ' + at(9, 1, 0));
// the switches count 60 Hz ticks, a motion's frames are 30 Hz
ok(at(L, 10003, 32).join() === 'wep2', 'Lightning combo: tick 64 is back at wep2 -> ' + at(L, 10003, 32));
ok(at(9, 8101, 20).join() === 'wep0,wep11,wep12,wep13,wep15,wep17,wep2,wep4,wep6' && !at(9, 8101, 10).includes('wep2') && !at(9, 8101, 30).includes('wep2'), 'Bartz burst 8101: eight weapons from tick 32 to 56 -> ' + at(9, 8101, 20));
ok(models[27].rest.body !== 0 && models[27].gmo.bones.find((b) => b.drawPart === models[27].rest.body).name === 'p_eht110', 'Laguna: his body is not a weapon');
ok(ids.every((id) => id === 27 || models[id].rest.body === 0), 'everyone else: the body is part 0');
ok(at(27, 1, 0).join() === 'machinegun1' && at(27, 8000, 5).join() === 'missile_launcher1' && at(27, 8101, 5).join() === 'machinegun1', 'Laguna holds one weapon -> ' + [at(27, 1, 0), at(27, 8000, 5), at(27, 8101, 5)].join(' | '));
{ const m = models[30], b = (s) => at(30, s, 5, { ex: true, kept: W.keptSwitches(m.tl, m.map, s) }).join(); ok([8000, 8101, 8102, 8500].every((s) => b(s) === '') && b(1) === 'wep0,wep16', 'Vaan: empty hands from the lead-in to the end of the burst -> ' + [b(8000), b(8101), b(8500), b(1)].join(' | ')); }
if (fail) { console.log(fail + ' FAILED'); process.exit(1); } console.log('all ok');
