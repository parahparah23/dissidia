// EX Burst effects that no script event names: the game's button-prompt code starts them by id (psprecomp/games/dissidia/docs/battle-engine/ex-assist.md 3.4 "Effects the code starts").
// The stream has no button presses, so what depends on their count comes at the pace of a good player.
const each = (from, step, n, id) => Array.from({ length: n }, (_, k) => [from + step * k, id, { to: from + step * (k + 1) }]);
const stay = { until: 'finish' }, foe = { foe: true };
const won = (seen) => seen.includes(8103);   // shortcut: a third stage that failed looks like a good one, the stream shows it only later (8502)
const ids = (a, b) => Array.from({ length: b - a + 1 }, (_, k) => a + k);
/** Prishe's prompt stage (FUN_08A48E88): she starts at the first point and jumps to the next one with every press; the victim hangs in the middle */
export const RING = [[0, 0, -5.19], [3.75, 0, -5.19], [6.09, 0, 1.99], [0, 0, 6.4], [-6.09, 0, 1.99], [-3.75, 0, -5.19]];
/** orb k (0..4), T ticks after the stage began: it comes down to its point in a spiral */
export function orbAt(k, T) {
  const [x, y, z] = RING[k + 1], g = (1 - Math.min(1, Math.max(0, T / 58))) ** 2, r = Math.hypot(x, z), a = 120 * g * Math.PI / 180, d = (r + (2 - r) * g) / r;
  return { x: (x * Math.cos(a) + z * Math.sin(a)) * d, y: y + 10 * g, z: (z * Math.cos(a) - x * Math.sin(a)) * d };
}
/** the spear an orb turns into, T ticks after it left: 6 ticks to the middle, where it stays */
export function spearAt(k, T) { const [x, y, z] = RING[k + 1], f = 1 - Math.min(1, Math.max(0, T / 6)); return { x: x * f, y: y * f, z: z * f, yaw: Math.atan2(-x, -z) }; }
const RISE = [[.2, .5], [-.3, -.1], [-.3, .3], [-.2, -.1], [.4, .1]], still = (x, y, z) => () => ({ x, y, z }), five = [0, 1, 2, 3, 4];
/** weapons the code puts in a burster's hands: character -> script -> [[bone, row of the spawn table]]. Gilgamesh's eight swords, one of them the real Excalibur */
const SWORDS = [[23, 16], [49, 16], [61, 16], [53, 16], [51, 16], [25, 16], [27, 16], [37, 15]];
/** the same for his burst's later scripts: the sword he picked, in the right hand; `next` / `prev` = the scripts around this one. A third entry = the height it hangs at, tick -> metres (the wrong one comes down on the victim's head) */
export function codeHeld(char, script, { prev, next } = {}) {
  if (char !== 25) return []; if (script === 8101 || script === 8102) return SWORDS;
  if (script === 8502) return [[61, 16, (T) => (T < 6 ? 7 + 2.7 * T : T < 146 ? 23.3 : Math.max(3, 23.3 - 3.55 * (T - 146)))]];
  const real = [8105, 8107, 8109, 8111, 8500, 8501].includes(script) || (script === 8103 && next !== 8104) || (script === 8600 && prev === 8500), fake = [8103, 8104, 8106, 8108, 8110, 8503].includes(script);
  return real ? [[61, 15]] : fake ? [[61, 16]] : [];
}
/** character -> script -> [[tick since the script began, effect id, {to: end tick | until: 'finish' (the finisher begins); until: [scripts] (the first of them begins); late: ticks after that; at: tick -> place on the burst's own floor; foe: on the victim; when: (scripts so far) -> whether it comes at all; sky: a flat sky stuck to the camera: behind every other effect, twice as large as its record so that it fills wide pictures, gone at its end without a fade}]]; without an end they last as long as the script */
export const CODE_FX = {
  1: Object.fromEntries(ids(0, 9).map((k) => [8102 + k, [[0, 49 + k, { ...foe, ...stay }]]])),   // Warrior of Light: one blade of light per round
  2: { 8101: [...each(0, 10, 15, 51), [40, 52, {}], [80, 52, {}], [115, 52, {}], [40, 53, { to: 80 }], ...ids(54, 56).map((x) => [80, x, { to: 115 }]), ...ids(57, 61).map((x) => [115, x, { to: 145 }]), ...ids(62, 69).map((x) => [145, x, {}])] },
  6: { 8101: [[0, 46, {}], [10, 45, {}]] },
  7: { 8101: [[20, 74, {}], [30, 90, {}], [65, 91, {}], [100, 92, {}]], 8103: [[40, 75, {}]], 8500: [[158, 74, {}]], 8501: [[12, 75, {}]] },
  8: { 8101: [[30, 90, {}], [65, 91, {}], [100, 92, {}]] },
  9: { ...Object.fromEntries(ids(8101, 8105).map((s) => [s, [[0, 61, {}], [0, 85, {}]]])), 8106: [[0, 78, {}], [0, 81, stay], [0, 82, stay], [0, 83, stay], [0, 84, stay]] },
  13: { 8101: [[40, 50, { to: 80 }], [80, 51, { to: 115 }], [115, 52, {}]] },
  14: { 8101: [[40, 36, {}], [80, 37, {}], [115, 38, {}]], 8102: [[0, 41, {}]], 8501: [[0, 60, {}]], 8502: [[0, 60, {}]], 8503: [[0, 60, {}]] },
  20: { 8102: [[0, 39, {}]], 8103: [[0, 48, {}]], 8104: [[0, 48, {}]], 8503: [[0, 46, {}]] },
  24: { 8101: [[0, 107, { ...stay, sky: true }], [0, 101, { until: [8104] }]], 8104: [[0, 100, { ...stay, when: won }], [0, 113, { ...stay, when: won }], [0, 112, { ...stay, when: (seen) => !won(seen) }]] },   // Kain: the sky of his three stages, then the clouds
  25: { ...Object.fromEntries([8105, 8107, 8109, 8111].map((s) => [s, [[0, 80, {}]]])), ...Object.fromEntries([8104, 8106, 8108, 8110].map((s) => [s, [[0, 55, {}]]])), 8502: [[0, 81, foe], [0, 96, foe]] },
  27: { 8104: each(10, 10, 22, 110) },
  29: {
    8000: five.map((k) => [70 + 2 * k, 102, { at: (T) => ({ x: RISE[k][0], y: 1 + .01 * T + .005 * T * T, z: RISE[k][1] }) }]),
    8101: [...five.map((k) => [0, 102, { until: [8103 + k, 8109], at: (T) => orbAt(k, T) }]), [58, 124, { until: [8109], at: still(0, 0, 0) }]],
    ...Object.fromEntries(five.map((k) => [8103 + k, [[0, 105, { until: [8109], at: still(...RING[k + 1]) }], [24, 104, { until: [8109], at: (T) => spearAt(k, T) }], [24, 125, { until: [8109], at: (T) => spearAt(k, T) }]]])),
    8109: five.map((k) => [0, 110 + k, { until: [8500], late: 62, at: still(0, 0, 0) }]), 8500: [[22, 108, { at: still(0, 0, 0) }]],
  },
  31: { 8000: [[76, 86, {}]] },
  32: { 8101: [[36, 81, foe]] },
};
/** played on the victim with every hit of the prompt stage: Squall's and Ultimecia's trigger presses */
export const PRESS_FX = { 15: 78, 16: 78 };
export const pressStage = (script) => script === 8101 || script === 8102;
/** what follows a burst back on the stage, by the finisher it ended with: on the burster, and where the victim stood before the burst; null = nothing */
export function afterIds(char, finisher) {
  if (finisher < 8500 || finisher > 8700 || (char === 32 && finisher !== 8500)) return null;
  return { self: [9000, 9001], foe: finisher === 8500 || finisher === 8700 ? [9002, 9003] : [9004, 9005] };
}
