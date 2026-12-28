# Audio: reverb, 5.1, BGM and voices

Sound output, adding music tracks and working with character voice banks.

- [Reverb and 5.1 speakers](#reverb-and-51-speakers)
- [Extra BGM tracks](#extra-bgm-tracks)
- [Dissidia 012 voice banks](#dissidia-012-voice-banks)

## Reverb and 5.1 speakers

Settings > System: **Speakers** (`speakers=auto|2|6`, default auto) and **Reverb** (`reverb=1|0`, default on). Both change only what the
host plays (`host_mix` in `runtime/src/hle/psp_hle_sas.cpp`); the buffer the game gets back is the same, so rollback and replays are not affected.

- **Reverb** (`runtime/src/hle/psp_reverb.h`): the console's reverb, written from the public [PlayStation sound documentation](https://psx-spx.consoledev.net/soundprocessingunitspu/).
  The game's own choice does not fit the place: hall at full level in the menus, then the same large-space echo (type 5, level 0.2-0.25) on every
  stage, open or closed (`map_sound_param.bin` in `map/maparc_<stage>_3.mpk`: rows of 0x28 bytes, type at +0x20, level at +0x24). So `runtime/stage_echo.h`
  picks the type by stage: closed stages keep the game's echo, the Phantom Train gets a small room, open stages, menus and scenes have none. Level and
  each sound's share stay the game's. Test: `tests/test_stage_echo.cpp`.
- **Auto** opens six channels when the system's default output has six or more (`SDL_GetDefaultAudioInfo`), else two.
- **5.1**: music and sounds without a position stay in front left / right, sounds with a position go to the speakers around their direction
  (`psp_surround.h`), the bass channel gets the mix below 80 Hz, the rear pair also carries the reverb.
- **Directions** (`runtime/sound3d.cpp`): `FUN_088A3554(sound)` updates one sound per tick and reduces its place to left / right.
  Sound: position +0, flags +0x34 (0x20 = panned), source object +0x50 (vtable `0x089CAC90` = a mixer voice, its number at +8).
  Listener, at `*(0x089D6C88)`: position +0x14, velocity +0x20, right +0x2C, back +0x38, up +0x44 (the camera's axes).
- **Voice volumes** (`__sceSasSetVolume`): outside -0x1000..0x1000 the call is refused (0x80420018, `[SASVOL]`) and the voice keeps its
  volume, as on the console. The game asks for INT_MAX when a sound's direction is NaN (the camera is NaN for a few frames of a tag-in's
  rebuild, `[CAMNAN]`); accepted, the mix overflowed into full-scale static. `PSPRECOMP_SAS_VOL_OLD=1`: accepted.
- **Test:** `PSPRECOMP_AUDIO_DUMP=file` records what is played (six channels wide in 5.1, order FL FR FC LFE BL BR) with `mute_unfocused=0`;
  `PSPRECOMP_SOUND3D_LOG=1` logs each sound's direction.

## Extra BGM tracks

Data-only: no hooks. Works on the native build and the PSP ISO. Tool: `tools/bgm_extra.py`; list: `<mods>/bgm.txt`.

### Game side
- **Track table** `bgm_entry.bin` (MPK member of `general_archive/main/main.bin`, CRC 93307c1c): "BENT", count u32 at +8,
  then 44-byte entries: +0 s16 id (stored in settings/saves), +2 s16 name index, +4 4 x s16 unlock flags (-1 = none),
  +0xC u8 flags (bit 0/1 = BGM picker, bit 2 = DLC/edat), +0xD s8 volume %, +0xE s8 battle category (non-zero = offered
  in battle), +0x10 u64 stage/series random-pool mask (0 = never picked at random), +0x1C char[16] file in DATA/BGM.
  Retail: 131 entries. FUN_0889EE60 copies it into room for 256 (DLC slots); nothing hard-codes 131.
- **Names** `bgm_name.bin` (member of `general_archive/main/en/main_lang.bin`): plain mess_text table, 132 records;
  records 61 and 62 have start word 0 ("no text"), so the table is appended to, never rebuilt (`append_names`).
- **Playback**: FUN_0889F234 looks the id up and opens `DISC0:/PSP_GAME/USRDIR/DATA/BGM/<FILE>` (upper-cased by the
  game); `sceAtracSetDataAndGetID` picks the codec from the file, streamed through a 98000-byte ring
  (`runtime/tests/test_atrac_stream.cpp` reproduces the game's loop).
- **Lists**: BGM picker MENU FUN_08A55D54 (flags & 3, not DLC, unlocks met, max 128, retail ~67); battle list
  BATTLE FUN_08ADE4E0 (category != 0); random pools BATTLE FUN_08ADEBB4 (mask bit). The Museum player reads
  collection_param.bin table #7 instead (not extended).
- A save that selected a removed extra id finds no entry and plays silence.

### Files
Retail: ATRAC3plus 96 kbps (560-byte frames), RIFF fmt 0xFFFE + fact {samples, first-sample offset} + `smpl`
loop {start, end} in stream samples (first-sample offset included; end inclusive; the loop runs to the file end).
Extras are **ATRAC3 LP2 132 kbps** (open-source atracdenc; its ATRAC3plus is only full-band at 352 kbps), same chunk
layout, first-sample offset 1093 (sceAtrac skips it + 69 -> source sample 0). Encoder: `music/ffxv/tools/make_bgm.py`
(loop finding: `findloop.py` for pieces that repeat, `findjump.py` + a baked crossfade for ones that don't).
Volume: retail battle tracks play at ~-14.3 LUFS after their volume %; pick vol so the extras match.

### Install
- Native: copy the AT3s to `work/disc0/PSP_GAME/USRDIR/DATA/BGM/`, list them in `work/mods/bgm.txt`, run
  `bgm_extra.py work/disc0 work/mods` (idempotent). `roster_mainbin.py` calls it after rewriting main.bin, so
  roster rebuilds keep the tracks.
- ISO: run bgm_extra.py into an empty dir that has only bgm.txt (retail base), then `tools/build_iso.py SRC OUT
  --replace general_archive/main/main.bin=... --replace general_archive/main/en/main_lang.bin=...
  --add-loose /PSP_GAME/USRDIR/DATA/BGM/XV1.AT3=...` (the BGM directory grows to 5 sectors and moves to the image end).

## Dissidia 012 voice banks

`tools/voice_bank.py` dumps, rebuilds and aliases the voice files. Everything here was measured on the EU disc (ULES-01505; the US disc ULUS-10566 has identical data);
`tools/test_voice_bank.py` is a self-test on a synthetic bank (no game data).

### Files a character's voice is made of

| File (en) | What | Codec |
|---|---|---|
| `voice/en/battle/voice_p_<code>_00.scd` | battle bank: short clips (grunts, reactions), 35-70 slots, ~300 KB | SSCF, PlayStation ADPCM (VAG), mono, 14-22 kHz, played by the SAS |
| `voice/en/battle/voice_p_<code>_a_00.scd` | second set (the `_a` form), ~55 KB | same |
| `voice/en/battle/<abbr>_battle_NN.at3` | long streamed battle lines (attack shouts, quotes), 1-3 s each | RIFF ATRAC3, 66 kbps, 44.1 kHz stereo |
| `voice/en/event/<series>/NNN_<code>_NN.at3` | story/event dialogue | same |
| `voice/en/voice_load_parameter.mpk` | MPK of 32 `voice_load_p_<code>.bin` ("VOLD") cue tables (also stored as separate package entries) | - |

### SSCF container (`.scd`, and the type-14 `snd_` entry of every `obj/p_<code>.objx`)

```
0x00 "SSCF", 10 02 07 02 (version)
0x08 u32 total file size        0x0C u32 slot count
0x10 u16 1                      0x12 u16 bank id (fiv100 18100, its _a bank 18600, gst100 30100; 0 in some banks)
0x20 slot table: count x 32 bytes, then the clips back to back in slot order
```

Slot record (32 bytes):

| off | meaning |
|---|---|
| +02 | 0x20 = empty slot (everything else zero apart from the constant fields) |
| +03 | 0x10 = link: +04 holds another slot index, size field is 2, no data |
| +04 u32 / +08 u32 | offset / size of the ADPCM (16-byte aligned, offsets ascending in slot order) |
| +0C u16 | sample rate in Hz (16000, 14000, 22050 ... the SAS pitch comes from it) |
| +0E u8 | volume (0x14..0x64) |
| +10..+17 | constant `64 00 ff 00 ca 5f 00 00` |
| +18.. | per-bank parameter bytes (0xd2 in Bartz, 0x05 in Shantotto, 0xff in the `_a` bank; in objx banks a u16 that varies per clip) |

Slots may share data (two slots with the same offset and size, e.g. the same grunt at two volumes/pitches): `voice_bank.py` calls
them aliases. The ADPCM of a clip is framed: a silent lead block, the data blocks (the last carries flag 1), and a sentinel
block `00 07 77 77 ...` (flag 7 = end now in the SAS). The objx sound-effect banks additionally use loop flags (6 start, 2, 3 end).
`SSCF` banks in this game are all packed in slot order with no gaps except `sound/snd_menu.scd` (not supported).

`dump` -> `build` is byte-identical for Bartz's `_00` and `_a_00`, Shantotto's `_00` and Bartz's objx `snd_` bank (checked 17 Oct).
The decoder is the one in `runtime/src/hle/psp_hle_sas.cpp` (PPSSPP VagDecoder semantics; ffmpeg's `adpcm_psx` differs by a few LSB).

### VOLD cue table (`voice_load_p_<code>.bin`)

`"VOLD" 14 08 10 20, u32 count, u32 0`, then 24-byte records: `char name[16]`, `u32 cue` (low 16 bits sequential, bits 24+ = group 0/1/2),
`u8 kind`, `u8 0`, `u16 index`. Bartz has 80 records (`bu_battle_47` ...), Shantotto 65 (`sh_battle_41` ...); `name` is the streamed
`.at3` of the line (`bu_battle_49.at3` ...), `kind` 0/5/7/8 with a small index and kind 2 (index 1..32) are in-bank/streamed
variants, kind 6 with a large index refers to an event stream. Timeline ops 0x0303 reference cue numbers `1800000 + NN`
(0x1b7768 + ...: `1800050` is `bu_battle_50`, the attack shout of Bartz); 0x186aa-style ids (100010...) are snd_ effects.

### Tool

```
voice_bank.py dump  voice_p_fiv100_00.scd out/ [--vold voice_load_p_fiv100.bin]   # 000.wav/.vag ... manifest.json
voice_bank.py build out/ new.scd                      # edited WAVs are re-encoded, untouched clips keep their bytes
voice_bank.py build wavs/ new.scd --like retail.scd   # wavs named NNN[_name].wav on top of a retail bank
voice_bank.py alias <disc0> gst100 viv100 <mods> [--events]
voice_bank.py at3 line.wav 101_viv100_00.at3          # event line (needs atracdenc)
```

`build` without a manifest needs `--like`: slot count, header and per-slot parameter bytes come from it, slots without a WAV keep
`like`'s clip (`--fill empty` clears them). WAVs at any PCM rate are accepted (stored at their own rate, capped to 22050 by resampling;
`--rate` forces one); stereo is mixed down. ADPCM encoding is pure Python (per-block filter/shift search, ~60 dB on tones, ~20 dB on noise).
`--bank-id` sets the header id (a new character that shares a bank with its `like` probably wants its own).

#### External encoder (event lines and nothing else)

ffmpeg decodes ATRAC3 but cannot encode it. `at3` calls `atracdenc -e atrac3_lp4 --container riff` (github.com/dcherednik/atracdenc, needs
libsndfile and its `libgha` submodule: `git clone --recursive`, `cmake ../src`); its output headers match the retail event files
(fmt 0x270, 192-byte frames, fact chunk). Alternatively feed a pre-encoded `.at3` made with Sony's `at3tool -e -br 66`.

### Runtime verification (17 Oct)

- Method: `PSPRECOMP_AUDIO_DUMP` (mixed output to WAV) and `PSPRECOMP_SAS_TRACE` (`[SAS] SetVoice ... size=N`). The HLE's `SetVoice`
  size is the slot blob length minus 0x20, so a bank slot can be identified by size.
- Banks of 64 distinct tones were built for several codes and dropped in the mods directory. In a Quick Battle the tones were audible
  in the audio dump, and the `SetVoice` sizes matched the tone-bank slots exactly. A modified bank is therefore read, parsed and played
  by the unmodified runtime.
- An extra character does not reuse `like`'s battle bank; before 28 Oct it loaded **none** (see the next section). `roster.cpp`
  `voiceslot_hook` (`FUN_088A3C98`, called from the menu overlay only) still gives an extra `like`'s record in the 35-slot table
  that `FUN_088A3A94` fills from `voice_load_parameter.mpk`, so menu-side voice (character select) stays `like`'s.

### A character's own voice set (28 Oct)

The fighter loader `FUN_08845230` (one call per battle object: gmo, then cosx, exex, objx, voice) builds the voice paths from
the 8-byte code at chrp `+0x74` (`P_NOC100` for an extra, `roster_mainbin.py`): `voice/<L>/battle/voice_<code>_00.scd`
(`voice_<code>_a_00.scd` for an assist object, objentry flag 8) and, for a non-assist, `voice/<L>/voice_load_<code>.bin` (VOLD;
`prologus_voice_load_` in the prologue). It does so only when the object's costume has a `.cosx`: `FUN_08843460` keeps the cosx
data at obj+8 and `0x08845778` skips the whole voice step when that is 0 (the cosx, 68 bytes, also holds the `_00` suffix).
Retail fighters have `obj/p_<code>_{1p,2p,3p,zako}.cosx`; the extras had none, so the game read no voice bank for them
(load trace of a Noctis battle: Noctis gmo, objx; Lightning gmo, cosx, exex, objx, `voice_p_gst130_00.scd`,
`voice_load_p_gst130.bin`). Their voice events only played when the based-on character was in the same fight.

`charmod.py build` (`voice_set`, list `new_character.VOICE_SET`) now gives every extra the based-on character's cosx files
and voice banks under its own code, plus an **empty** VOLD (header, 0 records: the based-on character's would make it say
that character's streamed `<abbr>_battle_NN.at3` lines; `FUN_088A3914` / `FUN_088A39D4` just copy the file and point at its
records). A folder that lists its own file for any of these keeps it. The exex (EX-mode aura) is not added: it is not needed
for the voice and would change how EX Mode looks.

The bank keeps the based-on character's header id (Noctis: 18100) and its slots byte for byte; new lines are **appended**
(Move Studio, *Browse voices…*). In a mirror match both banks register the same id, the shared cues resolve to identical clips
and the appended cues (past the based-on bank's count) only fit the extra's bank, the same rule as the objx sound bank.
Not yet heard in game (28 Oct).

### Replacing every line of an added character (Dec 2026)

- **Voice event ids are `bank id * 100 + slot`** (`"voice": 3010039` = bank 30100, slot 39). An extra keeps its based-on
  character's bank id, so with changed clips the two characters in one fight speak each other's lines. Give the extra
  its own id (`voice_bank.py build ... --bank-id N`; retail uses 10100..35100 for the main banks, +500 for the assist
  banks; 36100 / 36600 are free) and rewrite every `voice` event in `moveset/p_<code>/timelines` and
  `moveset/p_<code>_a/timelines` (unpack the assist moveset into the folder for that).
- **Streamed lines:** copy the based-on VOLD, rename each record (`sh_battle_NN` -> `xx_battle_NN`, same length) and list
  `voice/en/battle/xx_battle_NN.at3` in `files`. Records of kind 6 point at an event stream by index (the based-on
  character's story line): set kind 0 / index 0 so they play the named file. Group 0 cues = intros (the low numbers are
  the opponent-specific ones), group 1 = wins, group 2 = losses.
- **Event lines:** the build also gives an extra the based-on character's `voice/en/event/<series>/NNN_<code>_NN.at3`;
  list your own files for them, or they stay the based-on character's voice.
- **ATRAC3plus works:** streamed lines may be ATRAC3plus stereo (fmt tag 0xFFFE, what community packs ship): the Atrac
  HLE decodes it (an added character's AT3+ intro line played in a harness fight, 4 Dec 2026). No encoder is needed then; bank (SSCF) clips are encoded from WAVs by
  `voice_bank.py`.
- Community voice packs sometimes number files by an outside tool's list: Shantotto's `NNNN` = `sh_battle_(NNNN-6182)`
  (checked by transcribing both). Transcribing with a small speech model (faster-whisper base.en) is the quick check.

### Slot roles (statistical, not per-action)

Slots 0-1 are the most frequently played short grunts (hit/damage); 2-9 are reaction clips; 10-37 are voiced lines, often longer
and at 14 kHz. VOLD kind-2 indices 1..32 correspond to in-bank slots, and cue `18000NN` corresponds to the streamed `<abbr>_battle_NN`.
No per-action attribution was made.


## Japanese voices (undub)

`tools/jp_audio.py --iso <undub.iso|cso> --work <install folder>` takes the voices of an undub (or Japanese) disc image and makes them an
option of the installed game (the installer wizard runs it when "Japanese voices (undub)" is switched on). It compares the undub disc's
`DATA/PACKAGE.BIN` with the installed one and extracts only audio that differs: the `voice/en/*` entries into `<work>/voice_jp/` (same
asset paths: the game asks for the English path and the loose-file layer serves the Japanese file), audio entries whose path is not in
`package_paths.txt` (RIFF / SSCF data) into `<work>/voice_jp/by_crc/<crc>.bin`, and for the `DATA/MOVIE/*.PMF` that differ, the
installed movie with the undub's sound spliced in, into `<work>/movie_jp/`. Menus, text and other languages stay as they are. Checked on the EU image with the USA undub: 5,663 voice files
(177 MB), 316 by-CRC audio entries and 34 movies (488 MB); a second run extracts nothing new.

In the game: Settings > System > Voice (appears once `voice_jp/` exists; `voice=jp|en` in settings.ini, `PSPRECOMP_VOICE=jp|en`), applied at the
next start. The runtime side is `games/dissidia/runtime/hooks_io.cpp` (`extra_dirs` voice pack in `PackageMods::build`, `remap_disc_path`
for movies). Built and linked 2026-11-10; **not yet heard in game**.

**Movies keep the player's picture** (since 18 November 2026, `splice_movie_audio`). The USA undub has another picture in six of its 34
differing movies (`END`, `UP_END`, `UP_GIL`, `UP_OPN`, `UP_PRI`, `DES01_010`), so a whole copy showed it with Japanese voices on. A PMF is
2,048-byte packs of whole PES packets; the sound is private stream 1 (`0xBD`): a 4-byte header (stream number, where the first frame
starts) then 752-byte ATRAC3plus frames, contiguous from the first sound byte on both discs. So the undub's sound byte n goes where the
installed movie's sound byte n is, and every header stays right. `DES01_010`'s undub sound is one frame longer: the last frame is left
out. A movie whose streams do not have that layout is copied whole, as before. Method from VCKing101's port
(https://github.com/VCKing101/Dissidia012-pc, `docs/port/japanese-voices.md`, "Movies"). Checked on the EU disc with the USA undub:
all 34 have the installed picture byte for byte and the undub's sound byte for byte.

**Story scenes are not fixed.** The undub disc changes only sound files: no `talkevent/*.evex` scene script differs from retail. Each
line of a scene waits a fixed time tuned to its own release's recording, and 302 voiced scenes have other scripts on the Japanese disc
(55 with other voice lists, 247 with other waits; VCKing101, same doc, "Story scenes"). On the undub, as on a PSP running it, Japanese
lines play on the English scripts: some are cut off, a few play under the wrong line (012 Chapter 2, Vaan and Terra), and 013's
narrations mix English-only recordings into the Japanese ones. Fixing that needs the Japanese disc (NPJH-50377) for its scripts.
