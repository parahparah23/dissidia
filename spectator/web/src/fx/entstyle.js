// Look of the non-fighter objects (projectiles, beams, summons, assists, cores): a hand-made table, generic by owner character and type. No game data: the stream only
// says "a bullet of magi record <type> owned by <fighter>". Known records use the shape, colour and size measured from the game's effect (fxstyle_data.js); for others the
// element comes from who fired it; characters with several elements cycle through them by type id.
import { HIDDEN, SHAPES } from './fxstyle_data.js';
const hidden = new Set(HIDDEN), known = new Map(Object.entries(SHAPES).flatMap(([shape, l]) => l.map(([id, col, r]) => [id, { name: shape, col: '#' + col, core: '#ffffff', shape, glow: .8, r }])));
export const EK = { BULLET: 1, BEAM: 2, SUMMON: 3, ASSIST: 4, CORE: 5, OBJECT: 6, STAGE: 7 };   // STAGE = a pseudo entity: `type` is the stage BRV pool (HUD only, never drawn)
export const E = {
  fire: { name: 'fire', col: '#ff7a2a', core: '#fff1b0', shape: 'orb', glow: 1.2 }, ice: { name: 'ice', col: '#8fdcff', core: '#ffffff', shape: 'crystal', glow: .9 },
  thunder: { name: 'thunder', col: '#ffe45c', core: '#ffffff', shape: 'bolt', glow: 1.3 }, dark: { name: 'dark', col: '#9a4cff', core: '#2a0a4a', shape: 'orb', glow: 1.1 },
  light: { name: 'light', col: '#fff3b0', core: '#ffffff', shape: 'orb', glow: 1.2 }, wind: { name: 'wind', col: '#9dffc8', core: '#e8fff2', shape: 'slash', glow: .8 },
  water: { name: 'water', col: '#4aa8ff', core: '#d8f0ff', shape: 'orb', glow: 1 }, earth: { name: 'earth', col: '#c4a06a', core: '#fff0cf', shape: 'crystal', glow: .6 },
  holy: { name: 'holy', col: '#ffe9a0', core: '#ffffff', shape: 'crystal', glow: 1.1 }, steel: { name: 'steel', col: '#cfe0ff', core: '#ffffff', shape: 'slash', glow: .7 },
  flare: { name: 'flare', col: '#ff5fa0', core: '#fff0f6', shape: 'orb', glow: 1.3 }, ultima: { name: 'ultima', col: '#e6c8ff', core: '#ffffff', shape: 'orb', glow: 1.5 },
};
// charId -> the elements of that character's ranged moves (cycled by type id)
const BY_CHAR = {
  1: ['light', 'holy'], 2: ['dark', 'fire'], 3: ['steel', 'fire', 'ice'], 4: ['dark', 'thunder', 'fire'], 5: ['steel', 'wind'], 6: ['dark', 'ultima'], 7: ['holy', 'dark'], 8: ['dark', 'earth'],
  9: ['fire', 'ice', 'thunder', 'wind'], 10: ['dark', 'flare', 'wind'], 11: ['fire', 'ice', 'thunder'], 12: ['flare', 'dark', 'fire', 'thunder'], 13: ['steel', 'fire'], 14: ['dark', 'steel'],
  15: ['steel', 'fire'], 16: ['ultima', 'dark', 'light'], 17: ['steel', 'wind'], 18: ['flare', 'dark', 'thunder'], 19: ['water', 'steel'], 20: ['fire', 'steel'], 21: ['fire', 'ice', 'thunder', 'water', 'wind', 'earth'],
  22: ['steel', 'thunder'], 24: ['steel', 'wind'], 25: ['steel', 'fire'], 26: ['steel', 'fire'], 27: ['steel', 'thunder'], 28: ['water', 'light', 'fire', 'thunder'], 29: ['light', 'steel'], 30: ['steel', 'wind'],
  31: ['thunder', 'fire', 'ice'], 32: ['dark', 'ultima'], 33: ['holy', 'wind', 'light'],
};
const SUMMON_COLS = ['fire', 'ice', 'thunder', 'earth', 'dark', 'flare', 'water', 'holy'];
/** a colour per character (assists): hand-picked for the main cast, the rest by id */
const CHAR_COL = { 1: '#e8e8ff', 2: '#7a3cc0', 3: '#c04040', 4: '#8a30d0', 5: '#4a90e0', 6: '#6a2a8a', 7: '#d8d8f0', 8: '#5a3a9a', 9: '#e0b040', 10: '#6a2a60', 11: '#40c070', 12: '#e060c0', 13: '#4a80d0', 14: '#808090', 15: '#c0a060', 16: '#a060d0', 17: '#e8c060', 18: '#b060c0', 19: '#40a0e0', 20: '#e07030', 21: '#c06090', 22: '#a0a0b0', 24: '#4050c0', 25: '#c09040', 26: '#e08080', 27: '#6090c0', 28: '#a0d0e0', 29: '#ffb060', 30: '#e0c070', 31: '#ff7aa0', 32: '#703070', 33: '#f08ab0' };
export const charColor = (id) => CHAR_COL[id] || ('hsl(' + ((id * 47) % 360) + ',60%,62%)');
/** -> {name, col, core, shape, glow, r?: metres}, or null for a hit area that shows nothing in the game */
export function entStyle(ent, ownerChar) {
  if (ent.kind === EK.BULLET || ent.kind === EK.BEAM) { if (hidden.has(ent.type)) return null; const k = known.get(ent.type); if (k) return k; }
  if (ent.kind === EK.ASSIST) { const c = charColor(ent.type); return { name: 'assist', col: c, core: '#ffffff', shape: 'assist', glow: 1 }; }
  if (ent.kind === EK.SUMMON) return { ...E[SUMMON_COLS[(ent.type || 0) % SUMMON_COLS.length]], shape: 'summon' };
  if (ent.kind === EK.CORE) return { name: 'core', col: '#7fe0ff', core: '#e8fbff', shape: 'core', glow: 1 };
  if (ent.kind === EK.OBJECT) return { name: 'object', col: '#b9c4e8', core: '#ffffff', shape: 'object', glow: .5 };
  const list = BY_CHAR[ownerChar] || ['light'];
  const st = E[list[(ent.type == null ? 0 : ent.type) % list.length]];
  return ent.kind === EK.BEAM ? { ...st, shape: 'beam' } : st;
}
/** world size (metres) of a projectile from its look and the wire scale byte (size * 32) */
export const entSize = (ent, st) => st && st.r ? st.r * (ent.scale || 32) / 32 : Math.max(.25, Math.min(1.1, (ent.scale || 32) / 32 * .42));
