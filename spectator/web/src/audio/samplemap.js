// Which bundled CC0 files stand in for which synth sound / music track (public/audio, credits in CREDITS.md). Pure
// data, no imports (tests read it in node). Names are the synth.js names; UI sounds stay synthesised. sfx: name -> {
// files, vol: level trim, pitch: random rate spread (+-), power: how much event power scales loudness and slows pitch }
export const SFX = {
  hit: { files: ['hit0', 'hit1', 'hit2', 'hit3', 'hit4'], vol: 0.9, pitch: 0.07, power: 1 },
  hitBrv: { files: ['hitBrv0', 'hitBrv1', 'hitBrv2', 'hitBrv3', 'hitBrv4', 'hitBrv5'], vol: 0.8, pitch: 0.08, power: 1 },
  break: { files: ['break1', 'break2', 'break3'], vol: 0.8, pitch: 0.06, power: 0 },
  ko: { files: ['ko0', 'ko1', 'ko2', 'ko3'], vol: 1, pitch: 0.05, power: 0 },
  ex: { files: ['ex0', 'ex1', 'ex2'], vol: 0.8, pitch: 0.04, power: 0 },
  exBurst: { files: ['exBurst0', 'exBurst1', 'exBurst2', 'exBurst3'], vol: 0.9, pitch: 0.04, power: 0 },
  summon: { files: ['summon1', 'summon2', 'summon5'], vol: 0.75, pitch: 0.03, power: 0 },
  assist: { files: ['assist0', 'assist1', 'assist2'], vol: 0.75, pitch: 0.05, power: 0 },
  tag: { files: ['tag0', 'tag1', 'tag2', 'tag3'], vol: 0.8, pitch: 0.08, power: 0 },
  chase: { files: ['chase0', 'chase1', 'chase2'], vol: 0.8, pitch: 0.07, power: 0 },
  wall: { files: ['wall1', 'wall2', 'wall3', 'wall4', 'wall5'], vol: 0.95, pitch: 0.06, power: 0 },
  end: { files: ['end0', 'end1'], vol: 0.8, pitch: 0.01, power: 0 },
  start: { files: ['start0', 'start1', 'start2'], vol: 0.8, pitch: 0.03, power: 0 },
};
/** synth names that deliberately have no sample */
export const SYNTH_ONLY = ['tick', 'confirm', 'multiko'];   // (multiko: the double / triple KO sting is original synthesis, no bundled file fits)
/** music: id -> { file stem in public/audio/music, intro: seconds of intro before the loop starts (0: the whole file loops), title } */
export const MUSIC = {
  witches: { file: 'witches', intro: 0, title: 'Encounter With The Witches' },
  army: { file: 'army', intro: 0, title: 'Army Approaching' },
  preparing: { file: 'preparing', intro: 0, title: 'Preparing For Battle' },
  rock: { file: 'rock', intro: 1.623946, title: 'JRPG Epic Rock Battle Theme #1' },
  battle16: { file: 'battle16', intro: 1.63839, title: '16-bit Battle Theme I' },
};
export const MUSIC_IDS = Object.keys(MUSIC);
/** the track for a match: stable for a match id + stage, so every viewer (and a replay) hears the same one */
export function trackFor(matchId, stage) {
  let h = 2166136261 >>> 0; const s = String(matchId ?? '') + ':' + (stage | 0);
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
  return MUSIC_IDS[h % MUSIC_IDS.length];
}
