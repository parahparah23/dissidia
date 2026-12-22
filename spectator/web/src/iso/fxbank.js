// One character's effects from the viewer's own disc: effect package, projectile records, timelines and hits. Decoded in the browser, kept in memory only.
import { isoHas, isoGet } from './isofs.js';
import { charCode } from '../protocol.js';
import { arcRead, timelinesOf, hitsOf, motionMapOf } from './objx.js';
import { parseGlass } from '../view3d/glass.js';
import { loadEffects, parseMagi, loadResident, setResident, projVisuals } from '../fx/disc/fxcore.js';

const banks = new Map(); let resident = null;
/** the shared effect textures and models of main.bin; without them a few effects lose their picture */
const loadShared = () => (resident ||= isoGet('general_archive/main/main.bin').then((b) => setResident(loadResident(b))).catch((e) => { resident = null; console.warn('no shared effect library', e.message); }));
export async function loadBankFile(name) {
  await loadShared();
  const ents = arcRead(await isoGet(name)), effe = ents.find((e) => e.tag === 'effe'), magi = ents.find((e) => e.tag === 'magi'), glass = ents.find((e) => e.type === 9);
  const fx = effe ? loadEffects(effe.data) : null; if (fx) fx.magi = magi ? parseMagi(magi.data) : new Map();
  return { fx, magi: fx ? fx.magi : magi ? parseMagi(magi.data) : new Map(), timelines: timelinesOf(ents), hits: hitsOf(ents), glass: glass ? parseGlass(glass.data) : null, ...motionMapOf(ents) };
}
/** -> {fx, magi, timelines, hits, map, phases}, or null when the character is not on the disc; one load per character (assist = his assist file) */
export function loadFxBank(charId, assist = false) {
  const code = charCode(charId), name = `obj/p_${code}${assist ? '_a' : ''}.objx`; if (!code || !isoHas(name)) return Promise.resolve(null);
  if (!banks.has(name)) banks.set(name, loadBankFile(name).catch((e) => { console.warn('effect bank failed', name, e); return null; }));
  return banks.get(name);
}
/** what a projectile record shows: 'visible', 'hidden' (a hit volume without any effect in the game) or 'unknown' (no such record here) */
export function visualOf(bank, type) { const r = bank && bank.magi.get(type); return !r ? 'unknown' : bank.fx && projVisuals(bank.fx, r).length ? 'visible' : 'hidden'; }
