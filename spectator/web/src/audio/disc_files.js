// Everything the audio module reads from the viewer's disc, as ONE exported list. Sizes are estimates for the quota
// check. `pkg` = PACKAGE.BIN path (or a prefix / pattern), `loose` = ISO 9660 file.
export const AUDIO_DISC_FILES = [
  { kind: 'pkg', path: 'general_archive/main/main.bin', bytes: 4e6, why: 'bgm_entry.bin (track id -> file) and snd_common' },
  { kind: 'pkg', pattern: 'map/maparc_*_2.mpk', one: true, bytes: 1.2e6, why: 'snd_battle bank (common battle SE, identical on every stage) and the stage / floor banks' },
  { kind: 'pkg', pattern: 'obj/p_*.objx', bytes: 6e4 * 40, note: 'only the fighters in the match', why: 'per-fighter SE bank (ARC member snd_)' },
  { kind: 'pkg', pattern: 'voice/en/battle/voice_p_*.scd', bytes: 3e5 * 2, note: 'only the fighters in the match', why: 'voice banks' },
  { kind: 'loose', pattern: 'PSP_GAME/USRDIR/DATA/BGM/*.AT3', bytes: 2e6, note: 'only the track being played (~1-2 MB each)', why: 'battle music (ATRAC3plus)' },
];
