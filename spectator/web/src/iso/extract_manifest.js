// What the viewer extracts from the disc into browser storage (OPFS) so browsers without file handles never keep the
// whole image. Each group lists disc files, a size estimate (MB) and eager or lazy extraction; add more with
// registerExtractGroup(). Bump EXTRACT_VERSION when a group's file list changes meaning, to rebuild the stored archive.
import { CHARS } from '../protocol.js';
import { STAGE_MAP } from '../stages.js';   // (not stagemodel.js: that pulls three.js into the front page)
import { banterStems } from '../banter/stems.js';
import { MENU_PACKS } from '../menuart.js';
import { GAMEDATA_FILES } from '../gamedata.js';

export const EXTRACT_VERSION = 1;
const groups = [];
/** group = { id, label, estMB, lazy?: bool, names: () => string[] }; lazy groups are stored on first read (isofs onRead hook), never up front */
export function registerExtractGroup(g) { const i = groups.findIndex((x) => x.id === g.id); if (i >= 0) groups[i] = g; else groups.push(g); }
export const extractGroups = () => groups.slice();

// character rigs: the model of costume 1 for every character (31 + assists use the same files) and each motion table; costumes 2 / 3 are fetched lazily when a match shows them
registerExtractGroup({ id: 'chars', label: 'Characters', estMB: 100, names: () => Object.values(CHARS).flatMap(([, code]) => [`obj/p_${code}_1p.gmo`, `obj/p_${code}.objx`, `obj/p_${code}_a.objx`].concat(code === 'for100' ? ['obj/p_for100_pal.gmo'] : [])) });
registerExtractGroup({ id: 'costumes', label: 'Other costumes', estMB: 160, lazy: true, names: () => Object.values(CHARS).flatMap(([, code]) => [`obj/p_${code}_2p.gmo`, `obj/p_${code}_3p.gmo`]) });
// the EX Burst's backdrops (view3d/burststage.js); an archive saved before this group and the next were listed has no 'effects' mark: it keeps working with the stand-ins and the page asks for the ISO to finish it (extract.js)
registerExtractGroup({ id: 'fx', label: 'EX Burst backdrops', estMB: 2, names: () => ['general_archive/field/field.bin'] });
// aeons and weapons that moves spawn (view3d/spawned.js): Yuna, Gilgamesh, Bartz
registerExtractGroup({ id: 'objects', label: 'Aeons and weapons', estMB: 8, names: () => [...[1, 2, 3, 4, 5].map((n) => 'w_ten11' + n), ...[1, 2, 3, 4, 5, 6, 7, 8].map((n) => 'w_fiv21' + n), ...[1, 2, 3, 4, 5, 6].map((n) => 'w_fiv10' + n)].flatMap((s) => [`obj/${s}.gmo`, `obj/${s}.objx`]) });
// the cameras of the EX Bursts' button prompts (view3d/burstcam.js)
registerExtractGroup({ id: 'cams', label: 'EX Burst cameras', estMB: 1, names: () => Object.values(CHARS).flatMap(([, code]) => [`obj/d_${code}.gmo`, `obj/d_${code}.objx`]) });
// the select screen's picture packs: portraits, face tiles, face strips and series logos (src/menuart.js)
registerExtractGroup({ id: 'menu', label: 'Menu pictures', estMB: 3.3, names: () => MENU_PACKS.slice() });
// match details: item / accessory names, help and stats, summonstone names, the customization icon sheet (src/gamedata.js)
registerExtractGroup({ id: 'gamedata', label: 'Item names and icons', estMB: 1.2, names: () => GAMEDATA_FILES.slice() });
// stage maps (the 3D stage and the 2D map render come from these)
registerExtractGroup({ id: 'stages', label: 'Stages', estMB: 11, names: () => [...new Set(Object.values(STAGE_MAP).filter(Boolean))].map((n) => `map/${n}.gmo`) });
// audio: the audio module's own list of disc files (src/audio/disc_files.js, AUDIO_DISC_FILES). Explicit PACKAGE.BIN paths and the per-character voice / per-stage banks are expanded here from the
// character codes and stage maps; music (loose DATA/BGM/*.AT3, 1-2 MB each) is never extracted up front: audiosrc.js stores a track under 'loose/<path>' the first time it is played.
import { AUDIO_DISC_FILES } from '../audio/disc_files.js';
const codes = () => Object.values(CHARS).map(([, c]) => c), maps = () => [...new Set(Object.values(STAGE_MAP).filter(Boolean))];
const expand = (f) => {
  if (f.kind !== 'pkg') return [];
  if (f.path) return [f.path];
  if (f.pattern === 'obj/p_*.objx') return [];                                    // already in the 'chars' group
  if (f.pattern === 'voice/en/battle/voice_p_*.scd') return codes().map((c) => `voice/en/battle/voice_p_${c}.scd`);
  if (f.pattern === 'map/maparc_*_2.mpk') return maps().map((m) => `map/maparc_${m}_2.mpk`);
  return [];
};
const aud = (id, label, pick, lazy, estMB) => registerExtractGroup({ id, label, lazy, estMB, names: () => AUDIO_DISC_FILES.filter(pick).flatMap(expand) });
aud('audio-core', 'Sound: music table + common sounds', (f) => !!f.path, false, 4);
aud('audio-voice', 'Sound: voices', (f) => /voice_p_/.test(f.pattern || ''), false, 10);
aud('audio-stage', 'Sound: stage banks', (f) => /maparc/.test(f.pattern || ''), true, 25);
// music: every DATA/BGM track (130 files, 146 MB on the US disc) is stored up front by extract.js (extractMusic); a track stored only 'when first played' was missing for a never-played one (match 6, track 98) when only the saved archive is loaded
registerExtractGroup({ id: 'audio-music', label: 'Music', lazy: false, estMB: 150, names: () => [] });
// banter voices: every character's battle lines voice/<lang>/battle/<abbr>_battle_NN.at3 (~2000 files, 34 MB on the US disc; a disc has only one of en / jp, the other name is simply not on it), up front,
// so the saved archive (Firefox / no file handle) can play them; extract.js marks the archive 'banter' when this group was stored, an older archive is topped up when the ISO is picked
registerExtractGroup({ id: 'banter', label: 'Voices: battle lines', lazy: false, estMB: 35, names: () => ['en', 'jp'].flatMap((l) => banterStems().map((s) => `voice/${l}/battle/${s}.at3`)) });
// face icons: the battle HUD portraits (1p / 2p / 3p), story-mode square faces and name strips, decoded at runtime for the HUD / 2D / log icons (charicon.js; ~100 small GIM files, a few MB)
import { iconPaths } from '../charicon.js';
registerExtractGroup({ id: 'icons', label: 'Face icons', lazy: false, estMB: 3, names: () => Object.values(CHARS).flatMap(([, code]) => iconPaths(code)) });
